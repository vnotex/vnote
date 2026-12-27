#include "markdownviewerpool.h"

#include <QRegularExpression>
#include <QWebEngineLoadingInfo>
#include <QWebEnginePage>
#include <QWebEngineSettings>

#include "../markdownviewwindow2.h"
#include "../viewwindow2.h"
#include "markdownviewer.h"
#include "markdownvieweradapter.h"
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/markdowneditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/htmltemplateservice.h>
#include <core/sessionconfig.h>
#include <gui/services/themeservice.h>
#include <gui/services/webengineprofileservice.h>
#include <utils/pathutils.h>

using namespace vnotex;

namespace {

QString insertInertBaseTag(QString p_html) {
  static const QRegularExpression head(QStringLiteral("<head\\b[^>]*>"),
                                       QRegularExpression::CaseInsensitiveOption);
  const auto match = head.match(p_html);
  int insertion = match.hasMatch() ? match.capturedEnd() : 0;
  if (!match.hasMatch()) {
    static const QRegularExpression doctype(QStringLiteral("^\\s*<!doctype\\b[^>]*>"),
                                            QRegularExpression::CaseInsensitiveOption);
    const auto declaration = doctype.match(p_html);
    insertion = declaration.hasMatch() ? declaration.capturedEnd() : 0;
  }
  p_html.insert(insertion, QStringLiteral("\n<base href=\"about:blank\">"));
  return p_html;
}

} // namespace

MarkdownViewerPool::MarkdownViewerPool(ServiceLocator &p_services, QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {
  m_warmUpTimer.setSingleShot(true);
  connect(&m_warmUpTimer, &QTimer::timeout, this, &MarkdownViewerPool::warmUpNow);
}

MarkdownViewerPool::~MarkdownViewerPool() {
  m_destroying = true;
  invalidate(false);
}

void MarkdownViewerPool::trackHiddenReader(MarkdownViewWindow2 *p_window, bool p_recent) {
  if (!m_hiddenReaders.contains(p_window)) {
    // Background opens must not displace a reader the user just visited.
    if (p_recent) {
      m_hiddenReaders.append(p_window);
    } else {
      m_hiddenReaders.prepend(p_window);
    }
  }
  scheduleTrim();
}

void MarkdownViewerPool::forgetHiddenReader(MarkdownViewWindow2 *p_window) {
  m_hiddenReaders.removeOne(p_window);
}

void MarkdownViewerPool::scheduleTrim() {
  if (m_trimScheduled || m_hiddenReaders.size() <= c_maxHiddenReaders) {
    return;
  }
  // A tab switch hides the outgoing view before showing the incoming one. Wait for both,
  // and never delete a viewer synchronously from its own signal stack.
  m_trimScheduled = true;
  QMetaObject::invokeMethod(this, &MarkdownViewerPool::trimHiddenReaders, Qt::QueuedConnection);
}

void MarkdownViewerPool::trimHiddenReaders() {
  // Keep recency while Never is selected, so enabling unloading doesn't use settings fan-out
  // order. Recheck the live setting and the list after every potentially reentrant teardown.
  const auto &config = m_services.get<ConfigMgr2>()->getEditorConfig().getMarkdownEditorConfig();
  while (m_hiddenReaders.size() > c_maxHiddenReaders &&
         config.getInactiveReaderTimeoutMinutes() > 0) {
    m_hiddenReaders.removeIf(
        [](const auto &window) { return !window || !window->canSuspendReader(); });
    int victim = 0;
    const auto excess = m_hiddenReaders.size() - c_maxHiddenReaders;
    while (victim < excess && !m_hiddenReaders.at(victim)->canEvictForCapacity()) {
      ++victim;
    }
    if (victim >= excess) {
      break; // Busy views reschedule on completion, without evicting either recent reader.
    }
    auto window = m_hiddenReaders.takeAt(victim);
    window->unloadInactiveReader();
  }
  m_trimScheduled = false;
}

void MarkdownViewerPool::scheduleWarmUp(int p_delayMs) {
  if (m_destroying || m_spare) {
    return;
  }
  m_warmUpTimer.start(qMax(0, p_delayMs));
}

void MarkdownViewerPool::invalidate(bool p_reschedule) {
  m_warmUpTimer.stop();
  auto spare = std::move(m_spare);
  m_templateRevision = -1;
  m_themeName.clear();
  if (spare) {
    disconnect(spare->page(), nullptr, this, nullptr);
    spare->hide();
    spare.reset();
  }
  if (m_destroying) {
    const auto retiring = std::exchange(m_retiring, {});
    for (auto *viewer : retiring) {
      delete viewer;
    }
  }
  if (p_reschedule && !m_destroying) {
    scheduleWarmUp();
  }
}

void MarkdownViewerPool::retireSpareDeferred(MarkdownViewer *p_viewer) {
  if (m_spare.get() != p_viewer) {
    return;
  }
  auto *retired = m_spare.release();
  m_templateRevision = -1;
  m_themeName.clear();
  disconnect(retired->page(), nullptr, this, nullptr);
  retired->hide();
  m_retiring.append(retired);
  // Destroy outside the WebEngine signal stack (renderProcessTerminated / loadingChanged),
  // while keeping ownership in m_retiring so ~MarkdownViewerPool destroys it before the profile.
  QTimer::singleShot(0, this, [this, retired]() {
    if (m_retiring.removeOne(retired)) {
      delete retired;
    }
  });
}
bool MarkdownViewerPool::hasSpare() const { return m_spare != nullptr; }

bool MarkdownViewerPool::isSpareReady() const {
  return m_spare && m_spare->adapter() && m_spare->adapter()->isReady();
}

void MarkdownViewerPool::warmUpNow() {
  if (m_destroying || m_spare) {
    return;
  }
  auto *configMgr = m_services.get<ConfigMgr2>();
  auto *htmlTemplateService = m_services.get<HtmlTemplateService>();
  auto *themeService = m_services.get<ThemeService>();
  auto *profileService = m_services.get<WebEngineProfileService>();
  if (!configMgr || !htmlTemplateService || !themeService || !profileService ||
      !profileService->profile()) {
    return;
  }

  const auto &mdConfig = configMgr->getEditorConfig().getMarkdownEditorConfig();
  htmlTemplateService->updateMarkdownViewerTemplate(mdConfig, themeService->fetchWebStyleSheet());
  const auto &rawHtml = htmlTemplateService->getMarkdownViewerTemplate();
  if (rawHtml.isEmpty()) {
    return;
  }

  const auto bgColor = themeService->getBaseBackground();
  const auto zoomFactor = configMgr->getSessionConfig().getMarkdownZoomFactorInReadMode();

  auto *adapterObj = new MarkdownViewerAdapter(m_services);
  auto viewer =
      std::make_unique<MarkdownViewer>(adapterObj, static_cast<const ViewWindow2 *>(nullptr),
                                       m_services, bgColor, zoomFactor, nullptr, nullptr);
  viewer->setAttribute(Qt::WA_DontShowOnScreen, true);
  viewer->setAttribute(Qt::WA_ShowWithoutActivating, true);
  viewer->setFocusPolicy(Qt::NoFocus);
  // Keep the off-screen surface small (its backing cost scales with physical pixels),
  // while leaving enough room for theme body padding (e.g. latex themes' 7.5em vertical
  // padding plus zoom) so the empty template does not overflow during adoption before
  // Chromium paints at the splitter's viewport size.
  viewer->resize(256, 256);
  viewer->settings()->setAttribute(QWebEngineSettings::ShowScrollBars, false);

  auto *rawViewer = viewer.get();
  connect(rawViewer->page(), &QWebEnginePage::renderProcessTerminated, this,
          [this, rawViewer]() { retireSpareDeferred(rawViewer); });
  connect(rawViewer->page(), &QWebEnginePage::loadingChanged, this,
          [this, rawViewer](const QWebEngineLoadingInfo &p_info) {
            if (p_info.status() == QWebEngineLoadingInfo::LoadFailedStatus) {
              retireSpareDeferred(rawViewer);
            }
          });

  // Realize the off-screen surface so Chromium initializes the renderer process and
  // loads the template shell before any tab requests it.
  viewer->show();

  const auto &resource = mdConfig.getViewerResource();
  const auto templateUrl =
      PathUtils::pathToUrl(configMgr->getFileFromConfigFolder(resource.m_template));
  viewer->setHtml(insertInertBaseTag(rawHtml), templateUrl);

  m_templateRevision = mdConfig.revision();
  m_themeName = themeService->getCurrentTheme().name();
  m_spare = std::move(viewer);
}

MarkdownViewer *MarkdownViewerPool::take(const ViewWindow2 *p_owner, const QColor &p_background,
                                         qreal p_zoomFactor) {
  if (m_destroying || !m_spare || !p_owner || p_owner->getBuffer().isEncrypted()) {
    return nullptr;
  }

  auto *configMgr = m_services.get<ConfigMgr2>();
  auto *themeService = m_services.get<ThemeService>();
  if (configMgr &&
      configMgr->getEditorConfig().getMarkdownEditorConfig().revision() != m_templateRevision) {
    invalidate(true);
    return nullptr;
  }
  if (themeService && themeService->getCurrentTheme().name() != m_themeName) {
    invalidate(true);
    return nullptr;
  }

  auto spare = std::move(m_spare);
  m_templateRevision = -1;
  m_themeName.clear();

  disconnect(spare->page(), nullptr, this, nullptr);
  // Hide before clearing off-screen attributes so the owning splitter/window controls
  // visibility cleanly on reparent.
  spare->hide();
  spare->settings()->resetAttribute(QWebEngineSettings::ShowScrollBars);
  spare->setAttribute(Qt::WA_DontShowOnScreen, false);
  spare->setAttribute(Qt::WA_ShowWithoutActivating, false);
  spare->setFocusPolicy(Qt::StrongFocus);

  if (p_background.isValid()) {
    spare->page()->setBackgroundColor(p_background);
  }
  spare->setZoomFactor(p_zoomFactor);
  spare->setViewWindow(p_owner);

  scheduleWarmUp();
  return spare.release();
}
