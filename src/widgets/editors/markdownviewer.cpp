#include "markdownviewer.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QJsonObject>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QWebEngineContextMenuRequest>

#include <cmath>
#include <memory>

#include <controllers/markdownviewwindowcontroller.h>

#include "../viewwindow2.h"
#include "../widgetsfactory.h"
#include "markdownvieweradapter.h"
#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/editorconfig.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <gui/services/webengineprofileservice.h>
#include <gui/services/webviewjobs.h>
#include <utils/clipboardutils.h>

using namespace vnotex;

// Indicate whether this clipboard change is triggered by cross copy.
static const char *c_propertyCrossCopy = "CrossCopy";

namespace {
// Resolve the shared web engine profile, if the service is registered.
QWebEngineProfile *resolveProfile(ServiceLocator &p_services, const ViewWindow2 *p_window,
                                  QWebEngineProfile *p_protectedProfile) {
  if (p_window && p_window->getBuffer().isEncrypted()) {
    if (!p_protectedProfile) {
      qFatal("A protected Markdown viewer requires its isolated profile");
    }
    return p_protectedProfile;
  }
  auto *svc = p_services.get<WebEngineProfileService>();
  return svc ? svc->profile() : nullptr;
}
} // namespace

MarkdownViewer::MarkdownViewer(MarkdownViewerAdapter *p_adapter, ServiceLocator &p_services,
                               const QColor &p_background, qreal p_zoomFactor, QWidget *p_parent)
    : MarkdownViewer(p_adapter, static_cast<const ViewWindow2 *>(nullptr), p_services, p_background,
                     p_zoomFactor, p_parent) {}

MarkdownViewer::MarkdownViewer(MarkdownViewerAdapter *p_adapter, const ViewWindow2 *p_viewWindow2,
                               ServiceLocator &p_services, const QColor &p_background,
                               qreal p_zoomFactor, QWidget *p_parent, QWebEngineProfile *p_profile)
    : RenderedDocumentViewer(p_adapter, p_services, p_background, p_zoomFactor, p_parent,
                             resolveProfile(p_services, p_viewWindow2, p_profile),
                             p_viewWindow2 && p_viewWindow2->getBuffer().isEncrypted()
                                 ? Policy::Protected
                                 : Policy::Ordinary),
      m_viewWindow2(p_viewWindow2) {
  if (m_policy == Policy::Protected)
    p_adapter->setProtectedView(true);
  jobSession()->setProperty("markdownJobProtected", m_policy == Policy::Protected);
  if (m_viewWindow2)
    jobSession()->setProperty("markdownJobBufferId", m_viewWindow2->getBuffer().id());

  connect(page(), &QWebEnginePage::loadStarted, this, [this]() {
    // A request queued before the initial load starts belongs to that first page.
    // Later navigation/reload must invalidate requests from the previous page.
    if (!m_pageLoadStarted) {
      m_pageLoadStarted = true;
      return;
    }
    if (adapter()->isReady()) {
      adapter()->reset();
    } else {
      adapter()->cancelImageView();
    }
  });
  connect(page(), &QWebEnginePage::loadFinished, this, [this](bool p_ok) {
    if (!p_ok) {
      adapter()->cancelImageView();
    } else {
      // A cold page may create its rendering widget after the first show.
      configureReaderSceneGraph();
    }
  });
  connect(page(), &QWebEnginePage::renderProcessTerminated, p_adapter,
          &MarkdownViewerAdapter::cancelImageView);
  connect(p_adapter, &MarkdownViewerAdapter::htmlUpdated, this,
          &MarkdownViewer::invalidateNavigationTargets);

  connect(QApplication::clipboard(), &QClipboard::changed, this, &MarkdownViewer::handleCrossCopy);

  connect(p_adapter, &MarkdownViewerAdapter::crossCopyReady, this,
          [](quint64 p_id, quint64 p_timeStamp, const QString &p_html) {
            Q_UNUSED(p_id);
            Q_UNUSED(p_timeStamp);
            std::unique_ptr<QMimeData> mimeData(new QMimeData());
            mimeData->setHtml(p_html);
            ClipboardUtils::setMimeDataToClipboard(QApplication::clipboard(), mimeData.release());
          });
}

void MarkdownViewer::showEvent(QShowEvent *p_event) {
  // Moving a tab to another window can replace the Quick window without reloading the page.
  configureReaderSceneGraph();
  RenderedDocumentViewer::showEvent(p_event);
}

void MarkdownViewer::configureReaderSceneGraph() {
  if (!m_viewWindow2 || m_policy != Policy::Ordinary) {
    return;
  }

  // Let Qt release the rendering surface on hide without discarding the live page.
  // WebEngine's use of a Quick widget is not guaranteed across Qt versions.
  auto *quick = findChild<QQuickWidget *>(Qt::FindDirectChildrenOnly);
  if (auto *window = quick ? quick->quickWindow() : nullptr) {
    window->setPersistentSceneGraph(false);
  }
}

MarkdownViewerAdapter *MarkdownViewer::adapter() const {
  return static_cast<MarkdownViewerAdapter *>(RenderedDocumentViewer::adapter());
}

void MarkdownViewer::setController(MarkdownViewWindowController *p_controller) {
  m_controller = p_controller;
}

void MarkdownViewer::setViewWindow(const ViewWindow2 *p_viewWindow2) {
  Q_ASSERT(m_policy != Policy::Protected);
  m_viewWindow2 = p_viewWindow2;
  jobSession()->setProperty("markdownJobBufferId",
                            p_viewWindow2 ? p_viewWindow2->getBuffer().id() : QString());
}

MarkdownViewerContextInfo MarkdownViewer::populateContextInfo() const {
  MarkdownViewerContextInfo info;
  info.hasSelection = hasSelection();
  info.inReadMode = m_viewWindow2 && m_viewWindow2->getMode() == ViewWindowMode::Read;
  const auto &targets = adapter()->getCrossCopyTargets();
  for (const auto &t : targets) {
    info.crossCopyTargets.append(t);
    info.crossCopyDisplayNames.append(adapter()->getCrossCopyTargetDisplayName(t));
  }
  info.editShortcutText = getEditorConfig().getShortcut(EditorConfig::Shortcut::EditRead);
  info.exportShortcutText =
      m_services.get<ConfigMgr2>()->getCoreConfig().getShortcut(CoreConfig::Shortcut::Export);
  info.copyAction = pageAction(QWebEnginePage::Copy);
  info.defaultCopyImageAction = pageAction(QWebEnginePage::CopyImageToClipboard);
  if (auto *req = lastContextMenuRequest()) {
    info.hasImage = req->mediaType() == QWebEngineContextMenuRequest::MediaTypeImage;
    if (info.hasImage) {
      info.imageUrl = req->mediaUrl();
    }
  }
  return info;
}

void MarkdownViewer::addContextActions(QMenu *menu, QContextMenuEvent *p_event, bool onImage) {
  const auto actions = menu->actions();
  if (m_controller) {
    auto info = populateContextInfo();
    const QUrl imageUrl = info.imageUrl;
    m_controller->createContextMenu(
        info, menu, [this]() { copyImage(); }, [this]() { emit editRequested(); },
        [this](const QString &target) {
          m_crossCopyTarget = target;
          auto *clipboard = QApplication::clipboard();
          clipboard->setProperty(c_propertyCrossCopy, true);
          triggerPageAction(QWebEnginePage::Copy);
        },
        [this, imageUrl]() { adapter()->requestImageView(imageUrl.toString(QUrl::FullyEncoded)); },
        [this]() { emit exportRequested(); });
  } else {
    addStandardActions(menu,
                       !hasSelection() && !onImage && m_viewWindow2 &&
                           m_viewWindow2->getMode() == ViewWindowMode::Read,
                       false);
    auto *copy = pageAction(QWebEnginePage::Copy);
    if (actions.contains(copy))
      setupCrossCopyMenu(menu, copy);
  }

  if (!hasSelection() && m_viewWindow2 && m_viewWindow2->getMode() == ViewWindowMode::Read) {
    const QPointer<QMenu> guardedMenu(menu);
    const QPointer<QAction> firstStandardAction(actions.isEmpty() ? nullptr : actions[0]);
    const QPointer<MarkdownViewer> viewer(this);
    const QPointer<QWebEnginePage> viewerPage(page());
    const auto generation = m_navigationGeneration;
    const auto viewerSize = size();
    const auto zoom = zoomFactor();
    const auto current = [guardedMenu, viewer, viewerPage, generation, viewerSize, zoom]() {
      return guardedMenu && viewer && viewerPage && viewer->m_navigationGeneration == generation &&
             viewer->page() == viewerPage.data() && viewer->isVisible() && viewer->m_viewWindow2 &&
             !viewer->hasSelection() && viewer->m_viewWindow2->getMode() == ViewWindowMode::Read &&
             viewer->adapter()->isReady() && viewer->size() == viewerSize &&
             !viewerSize.isEmpty() && std::isfinite(zoom) && zoom > 0 &&
             viewer->zoomFactor() == zoom;
    };
    if (current()) {
      const QPointF position = QPointF(p_event->pos()) / zoom;
      viewerPage->runJavaScript(
          QStringLiteral("(() => { const worker = window.vxcore?.getWorker('codeblockactions');"
                         " return worker?.resolveContextAction(%1, %2) ?? null; })()")
              .arg(QString::number(position.x(), 'g', 17), QString::number(position.y(), 'g', 17)),
          [guardedMenu, firstStandardAction, viewer, viewerPage,
           current](const QVariant &p_result) {
            if (!current()) {
              return;
            }
            const auto object = QJsonValue::fromVariant(p_result).toObject();
            const auto idValue = object.value(QStringLiteral("id"));
            const auto collapsedValue = object.value(QStringLiteral("collapsed"));
            const auto id = idValue.toDouble();
            if (!idValue.isDouble() || !std::isfinite(id) || id < 1 || std::floor(id) != id ||
                !collapsedValue.isBool()) {
              return;
            }
            auto *action = new QAction(collapsedValue.toBool() ? tr("Expand") : tr("Collapse"),
                                       guardedMenu.data());
            // The controller has already separated Edit/Export from these standard actions.
            guardedMenu->insertAction(firstStandardAction.data(), action);
            guardedMenu->insertSeparator(firstStandardAction.data());
            connect(action, &QAction::triggered, viewer.data(), [viewerPage, current, id]() {
              if (current()) {
                // Dispatch before the menu closes; the worker retains the original DOM target.
                viewerPage->runJavaScript(
                    QStringLiteral("window.vxcore?.getWorker('codeblockactions')"
                                   "?.activateContextAction(%1)")
                        .arg(QString::number(id, 'f', 0)));
              }
            });
          });
    }
  }
}

void MarkdownViewer::handleCrossCopy(QClipboard::Mode p_mode) {
  if (!hasFocus() || p_mode != QClipboard::Clipboard) {
    return;
  }

  QClipboard *clipboard = QApplication::clipboard();
  if (!clipboard->ownsClipboard()) {
    return;
  }

  const QMimeData *mimeData = clipboard->mimeData();
  if (clipboard->property(c_propertyCrossCopy).toBool()) {
    clipboard->setProperty(c_propertyCrossCopy, false);
    if (mimeData->hasHtml() && !mimeData->hasImage() && !m_crossCopyTarget.isEmpty()) {
      crossCopy(m_crossCopyTarget, url().toString(), mimeData->html());
    }
  }
}

void MarkdownViewer::setupCrossCopyMenu(QMenu *p_menu, QAction *p_copyAct) {
  const auto &targets = adapter()->getCrossCopyTargets();
  if (targets.isEmpty()) {
    return;
  }

  auto subMenu = WidgetsFactory::createMenu(tr("Cross Copy"), p_menu);

  for (const auto &target : targets) {
    auto act = subMenu->addAction(adapter()->getCrossCopyTargetDisplayName(target));
    act->setData(target);
  }

  connect(subMenu, &QMenu::triggered, this, [this](QAction *p_act) {
    // selectedText() will return a plain text, so we trigger the Copy action here.
    m_crossCopyTarget = p_act->data().toString();

    QClipboard *clipboard = QApplication::clipboard();
    clipboard->setProperty(c_propertyCrossCopy, true);
    // Will handle the remaining logics in handleClipboardChanged().
    triggerPageAction(QWebEnginePage::Copy);
  });

  auto menuAct = p_menu->insertMenu(p_copyAct, subMenu);
  p_menu->removeAction(p_copyAct);
  p_menu->insertAction(menuAct, p_copyAct);
}

void MarkdownViewer::crossCopy(const QString &p_target, const QString &p_baseUrl,
                               const QString &p_html) {
  emit adapter() -> crossCopyRequested(0, 0, p_target, p_baseUrl, p_html);
}
