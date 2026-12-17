#include "markdownviewer.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QScopedPointer>
#include <QUrl>
#include <QUuid>
#include <QWebChannel>
#include <QWebEngineContextMenuRequest>
#include <QWebEngineSettings>

#include <cmath>
#include <limits>
#include <utility>

#include <controllers/markdownviewwindowcontroller.h>

#include "../viewwindow2.h"
#include "../webpage.h"
#include "../widgetsfactory.h"
#include "markdownvieweradapter.h"
#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/editorconfig.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <gui/services/webengineprofileservice.h>
#include <gui/services/webviewjobs.h>
#include <gui/utils/imageutils.h>
#include <utils/clipboardutils.h>
#include <utils/utils.h>
#include <utils/widgetutils.h>

using namespace vnotex;

// We set the property of the clipboard to mark that the URL copied in the
// clipboard has been altered.
static const char *c_propertyImageUrlAltered = "CopiedImageUrlAltered";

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
    : WebViewer(p_services.get<ConfigMgr2>(), p_background, p_zoomFactor, p_parent,
                resolveProfile(p_services, p_viewWindow2, p_profile)),
      m_protectedView(p_viewWindow2 && p_viewWindow2->getBuffer().isEncrypted()),
      m_adapter(p_adapter), m_viewWindow2(p_viewWindow2), m_services(p_services) {

  m_adapter->setParent(this);
  if (m_protectedView) {
    m_adapter->setProtectedView(true);
  }

  auto channel = new QWebChannel(this);
  channel->registerObject(QStringLiteral("vxAdapter"), m_adapter);

  page()->setWebChannel(channel);
  m_jobSession = new WebViewJobSession(page(), channel, this);
  m_jobSession->setProperty("markdownJobProtected", m_protectedView);
  if (m_viewWindow2) {
    m_jobSession->setProperty("markdownJobBufferId", m_viewWindow2->getBuffer().id());
  }

  connect(page(), &QWebEnginePage::loadStarted, this, &MarkdownViewer::invalidateNavigationTargets);
  connect(page(), &QWebEnginePage::loadStarted, this, [this]() {
    // A request queued before the initial load starts belongs to that first page.
    // Later navigation/reload must invalidate requests from the previous page.
    if (!m_pageLoadStarted) {
      m_pageLoadStarted = true;
      return;
    }
    if (m_adapter->isReady()) {
      m_adapter->reset();
    } else {
      m_adapter->cancelImageView();
    }
  });
  connect(page(), &QWebEnginePage::loadFinished, this, [this](bool p_ok) {
    if (!p_ok) {
      m_adapter->cancelImageView();
    }
  });
  connect(page(), &QWebEnginePage::renderProcessTerminated, m_adapter,
          &MarkdownViewerAdapter::cancelImageView);
  connect(m_adapter, &MarkdownViewerAdapter::htmlUpdated, this,
          &MarkdownViewer::invalidateNavigationTargets);

  connect(QApplication::clipboard(), &QClipboard::changed, this,
          &MarkdownViewer::handleClipboardChanged);

  connect(m_adapter, &MarkdownViewerAdapter::keyPressed, this, &MarkdownViewer::handleWebKeyPress);

  connect(m_adapter, &MarkdownViewerAdapter::zoomed, this,
          [this](bool p_zoomIn) { p_zoomIn ? zoomIn() : zoomOut(); });

  connect(m_adapter, &MarkdownViewerAdapter::crossCopyReady, this,
          [](quint64 p_id, quint64 p_timeStamp, const QString &p_html) {
            Q_UNUSED(p_id);
            Q_UNUSED(p_timeStamp);
            std::unique_ptr<QMimeData> mimeData(new QMimeData());
            mimeData->setHtml(p_html);
            ClipboardUtils::setMimeDataToClipboard(QApplication::clipboard(), mimeData.release());
          });

  connect(this, &WebViewer::localFileOpenRequested, this, [](const QUrl &p_url) {
    Q_UNUSED(p_url);
    // File open handling is done by the owning MarkdownViewWindow2.
  });

  settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, !m_protectedView);
  settings()->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, false);
  settings()->setAttribute(QWebEngineSettings::HyperlinkAuditingEnabled, false);
  settings()->setAttribute(QWebEngineSettings::AllowRunningInsecureContent, false);
  if (m_protectedView) {
    settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls, false);
    settings()->setAttribute(QWebEngineSettings::JavascriptCanAccessClipboard, false);
  }
}

MarkdownViewerAdapter *MarkdownViewer::adapter() const { return m_adapter; }

WebViewJobSession *MarkdownViewer::jobSession() const { return m_jobSession; }

void MarkdownViewer::setController(MarkdownViewWindowController *p_controller) {
  m_controller = p_controller;
}

void MarkdownViewer::setViewWindow(const ViewWindow2 *p_viewWindow2) {
  Q_ASSERT(!m_protectedView);
  m_viewWindow2 = p_viewWindow2;
  if (m_jobSession) {
    m_jobSession->setProperty("markdownJobBufferId",
                              p_viewWindow2 ? p_viewWindow2->getBuffer().id() : QString());
  }
}

MarkdownViewerContextInfo MarkdownViewer::populateContextInfo() const {
  MarkdownViewerContextInfo info;
  info.hasSelection = hasSelection();
  info.inReadMode = m_viewWindow2 && m_viewWindow2->getMode() == ViewWindowMode::Read;
  const auto &targets = m_adapter->getCrossCopyTargets();
  for (const auto &t : targets) {
    info.crossCopyTargets.append(t);
    info.crossCopyDisplayNames.append(m_adapter->getCrossCopyTargetDisplayName(t));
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

void MarkdownViewer::invalidateNavigationTargets() { ++m_navigationGeneration; }

void MarkdownViewer::fetchNavigationTargets(NavigationTargetsCallback p_callback) {
  invalidateNavigationTargets();
  if (!p_callback) {
    return;
  }
  const QPointer<MarkdownViewer> viewer(this);
  const QPointer<QWebEnginePage> viewerPage(page());
  const auto generation = m_navigationGeneration;
  const auto viewerSize = size();
  const auto zoom = zoomFactor();
  const auto current = [viewer, viewerPage, generation, viewerSize, zoom]() {
    return viewer && viewerPage && viewer->m_navigationGeneration == generation &&
           viewer->page() == viewerPage.data() && viewer->isVisible() &&
           viewer->m_adapter->isReady() && viewer->size() == viewerSize && !viewerSize.isEmpty() &&
           std::isfinite(zoom) && zoom > 0 && viewer->zoomFactor() == zoom;
  };
  if (!current()) {
    p_callback({});
    return;
  }
  viewerPage->runJavaScript(
      QStringLiteral("window.vxcore && typeof window.vxcore.getNavigationTargets === 'function'"
                     " ? window.vxcore.getNavigationTargets() : null"),
      [viewer, current, zoom, p_callback = std::move(p_callback)](const QVariant &p_result) {
        if (!current()) {
          p_callback({});
          return;
        }
        const auto result = QJsonValue::fromVariant(p_result);
        const auto object = result.toObject();
        const auto snapshotValue = object.value(QStringLiteral("snapshot"));
        const auto snapshotNumber = snapshotValue.toDouble();
        // JavaScript's exact integer range, not the larger quint64 range.
        if (!result.isObject() || !snapshotValue.isDouble() || !std::isfinite(snapshotNumber) ||
            snapshotNumber <= 0 || snapshotNumber > 9007199254740991.0 ||
            std::floor(snapshotNumber) != snapshotNumber ||
            !object.value(QStringLiteral("targets")).isArray()) {
          p_callback({});
          return;
        }
        const auto snapshot = static_cast<quint64>(snapshotNumber);
        const auto entries = object.value(QStringLiteral("targets")).toArray();
        QVector<NavigationTarget> targets;
        targets.reserve(entries.size());
        for (const auto &entry : entries) {
          const auto target = entry.toObject();
          bool valid = entry.isObject();
          for (const auto *key : {"index", "x", "y", "width", "height"}) {
            const auto value = target.value(QLatin1String(key));
            valid = valid && value.isDouble() && std::isfinite(value.toDouble());
          }
          if (!valid) {
            continue;
          }
          const auto indexNumber = target.value(QStringLiteral("index")).toDouble();
          const auto x = target.value(QStringLiteral("x")).toDouble() * zoom;
          const auto y = target.value(QStringLiteral("y")).toDouble() * zoom;
          const auto width = target.value(QStringLiteral("width")).toDouble() * zoom;
          const auto height = target.value(QStringLiteral("height")).toDouble() * zoom;
          if (indexNumber < 0 || indexNumber > std::numeric_limits<int>::max() ||
              std::floor(indexNumber) != indexNumber || width <= 0 || height <= 0 ||
              !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) ||
              !std::isfinite(height) || !std::isfinite(x + width) || !std::isfinite(y + height)) {
            continue;
          }
          // Clip in floating point before integer conversion to avoid overflow on invalid input.
          const auto rect = QRectF(x, y, width, height)
                                .intersected(QRectF(viewer->rect()))
                                .toAlignedRect()
                                .intersected(viewer->rect());
          if (rect.isEmpty()) {
            continue;
          }
          const auto index = static_cast<int>(indexNumber);
          targets.append({viewer.data(), rect, [viewer, current, snapshot, index]() {
                            if (current()) {
                              viewer->activateNavigationTarget(snapshot, index);
                            }
                          }});
        }
        p_callback(std::move(targets));
      });
}

void MarkdownViewer::activateNavigationTarget(quint64 p_snapshot, int p_index) {
  const QPointer<MarkdownViewer> viewer(this);
  const QPointer<QWebEnginePage> viewerPage(page());
  const auto generation = m_navigationGeneration;
  const auto viewerSize = size();
  const auto zoom = zoomFactor();
  const auto current = [viewer, viewerPage, generation, viewerSize, zoom]() {
    return viewer && viewerPage && viewer->m_navigationGeneration == generation &&
           viewer->page() == viewerPage.data() && viewer->isVisible() &&
           viewer->m_adapter->isReady() && viewer->size() == viewerSize && !viewerSize.isEmpty() &&
           std::isfinite(zoom) && zoom > 0 && viewer->zoomFactor() == zoom;
  };
  if (!current()) {
    return;
  }
  viewerPage->runJavaScript(
      QStringLiteral("window.vxcore && typeof window.vxcore.resolveNavigationTarget === 'function'"
                     " ? window.vxcore.resolveNavigationTarget(%1, %2) : null")
          .arg(p_snapshot)
          .arg(p_index),
      [viewer, current](const QVariant &p_result) {
        // The mode/page may change while the resolver is in flight, after the outer callback.
        if (!current()) {
          return;
        }
        const auto result = QJsonValue::fromVariant(p_result);
        const auto object = result.toObject();
        const auto hrefValue = object.value(QStringLiteral("href"));
        const auto urlValue = object.value(QStringLiteral("url"));
        if (!result.isObject() || !hrefValue.isString() || !urlValue.isString()) {
          return;
        }
        const auto href = hrefValue.toString();
        const QUrl url(urlValue.toString());
        if (href.isEmpty() || url.isEmpty() || !url.isValid()) {
          return;
        }
        if (href.startsWith(QLatin1Char('#'))) {
          viewer->adapter()->scrollToPosition(
              MarkdownViewerAdapter::Position(-1, QUrl(href).fragment(QUrl::FullyDecoded)));
        } else if (viewer->m_protectedView && QUrl(href).isRelative()) {
          viewer->adapter()->activateLink(viewer->adapter()->documentGeneration(), href);
        } else if (!viewer->m_protectedView || url.scheme() == QStringLiteral("http") ||
                   url.scheme() == QStringLiteral("https")) {
          emit viewer->linkOpenRequested(href);
        }
      });
}

void MarkdownViewer::contextMenuEvent(QContextMenuEvent *p_event) {
  QMenu *menu(createStandardContextMenu());
  const auto *request = lastContextMenuRequest();
  const bool onLink = request && !request->linkUrl().isEmpty();
  const bool onImage =
      request && request->mediaType() == QWebEngineContextMenuRequest::MediaTypeImage;
  if (onLink) {
    // Detach shared page actions without changing their visibility for later menus.
    for (auto *action : menu->actions()) {
      menu->removeAction(action);
    }
    auto *copyLinkAction = pageAction(QWebEnginePage::CopyLinkToClipboard);
    copyLinkAction->setText(tr("Copy Link"));
    menu->addAction(copyLinkAction);

    // Native open actions bypass the owning view's link policy and stay hidden.
    auto *openLinkAction = new QAction(tr("Open Link"), menu);
    openLinkAction->setObjectName(QStringLiteral("openContextLinkAction"));
    openLinkAction->setEnabled(false);
    menu->insertAction(copyLinkAction, openLinkAction);

    const QPointer<QMenu> guardedMenu(menu);
    const QPointer<QAction> guardedAction(openLinkAction);
    const QPointer<MarkdownViewer> viewer(this);
    const QPointer<QWebEnginePage> viewerPage(page());
    const auto generation = m_navigationGeneration;
    const auto viewerSize = size();
    const auto zoom = zoomFactor();
    const auto current = [guardedMenu, viewer, viewerPage, generation, viewerSize, zoom]() {
      return guardedMenu && viewer && viewerPage && viewer->m_navigationGeneration == generation &&
             viewer->page() == viewerPage.data() && viewer->isVisible() &&
             viewer->m_adapter->isReady() && viewer->size() == viewerSize &&
             !viewerSize.isEmpty() && std::isfinite(zoom) && zoom > 0 &&
             viewer->zoomFactor() == zoom;
    };
    if (current()) {
      const QPointF position = QPointF(p_event->pos()) / zoom;
      viewerPage->runJavaScript(
          QStringLiteral("window.vxcore && typeof window.vxcore.resolveContextLink === 'function'"
                         " ? window.vxcore.resolveContextLink(%1, %2) : null")
              .arg(QString::number(position.x(), 'g', 17), QString::number(position.y(), 'g', 17)),
          [viewer, guardedAction, current](const QVariant &p_result) {
            if (!current() || !guardedAction) {
              return;
            }
            const auto result = QJsonValue::fromVariant(p_result);
            const auto object = result.toObject();
            const auto hrefValue = object.value(QStringLiteral("href"));
            const auto urlValue = object.value(QStringLiteral("url"));
            if (!result.isObject() || !hrefValue.isString() || !urlValue.isString()) {
              return;
            }
            const auto href = hrefValue.toString();
            const QUrl url(urlValue.toString());
            if (href.isEmpty() || url.isEmpty() || !url.isValid()) {
              return;
            }
            const auto link = href;
            connect(guardedAction.data(), &QAction::triggered, viewer.data(),
                    [viewer, current, link]() {
                      if (current()) {
                        emit viewer->contextLinkOpenRequested(link);
                      }
                    });
            guardedAction->setEnabled(true);
          });
    }

    p_event->accept();
    // Return from Chromium's context request so the asynchronous hit test can complete.
    menu->popup(p_event->globalPos());
    return;
  }

  auto *selectAllAct = pageAction(QWebEnginePage::SelectAll);
  if (!menu->actions().contains(selectAllAct)) {
    menu->addAction(selectAllAct);
  }

  const QList<QAction *> actions = menu->actions();

#if defined(Q_OS_WIN)
  if (!m_copyImageUrlActionHooked) {
    // "Copy Image URL" action will put the encoded URL to the clipboard as text
    // and the URL as URLs. If the URL contains Chinese, OneNote or Word could not
    // recognize it.
    // We need to change it to only-space-encoded text.
    QAction *copyImageUrlAct = pageAction(QWebEnginePage::CopyImageUrlToClipboard);
    if (actions.contains(copyImageUrlAct)) {
      connect(copyImageUrlAct, &QAction::triggered, this,
              &MarkdownViewer::handleCopyImageUrlAction);
      m_copyImageUrlActionHooked = true;
    }
  }
#endif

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
        [this, imageUrl]() { m_adapter->requestImageView(imageUrl.toString(QUrl::FullyEncoded)); },
        [this]() { emit exportRequested(); });
  } else {
    // Fallback: inline logic for when no controller is set (e.g., WebViewExporter).
    if (!hasSelection() && !onImage) {
      bool inReadMode = false;
      if (m_viewWindow2) {
        inReadMode = m_viewWindow2->getMode() == ViewWindowMode::Read;
      }
      if (inReadMode) {
        auto firstAct = actions.isEmpty() ? nullptr : actions[0];
        auto editAct = new QAction(tr("&Edit"), menu);
        WidgetUtils::addActionShortcutText(
            editAct, getEditorConfig().getShortcut(EditorConfig::Shortcut::EditRead));
        connect(editAct, &QAction::triggered, this, &MarkdownViewer::editRequested);
        menu->insertAction(firstAct, editAct);
        if (firstAct) {
          menu->insertSeparator(firstAct);
        }
      }
    }

    // We need to replace the "Copy Image" action:
    // - the default one use the fully-encoded URL to fetch the image while
    // Windows seems to not recognize it.
    // - We need to remove the html to let it be recognized by some web pages.
    {
      auto defaultCopyImageAct = pageAction(QWebEnginePage::CopyImageToClipboard);
      if (actions.contains(defaultCopyImageAct)) {
        QAction *copyImageAct = new QAction(tr("Copy Ima&ge"), menu);
        copyImageAct->setToolTip(defaultCopyImageAct->toolTip());
        connect(copyImageAct, &QAction::triggered, this, &MarkdownViewer::copyImage);
        menu->insertAction(defaultCopyImageAct, copyImageAct);
        defaultCopyImageAct->setVisible(false);
      }
    }

    {
      auto copyAct = pageAction(QWebEnginePage::Copy);
      if (actions.contains(copyAct)) {
        setupCrossCopyMenu(menu, copyAct);
      }
    }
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
             viewer->m_adapter->isReady() && viewer->size() == viewerSize &&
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

  // Override "Copy image address" text from Qt's default to title case.
  {
    auto *copyImageUrlAct = pageAction(QWebEnginePage::CopyImageUrlToClipboard);
    if (actions.contains(copyImageUrlAct)) {
      copyImageUrlAct->setText(tr("Copy Image Address"));
    }
  }

  hideUnusedActions();
  if (hasSelection()) {
    emit selectionMenuRequested(menu);
  }

  p_event->accept();

  bool valid = false;
  for (auto act : menu->actions()) {
    // There may be one action visible with text being empty.
    if (act->isVisible() && !act->text().isEmpty()) {
      valid = true;
      break;
    }
  }

  if (valid) {
    menu->popup(p_event->globalPos());
  }

  // The menu is set with WA_DeleteOnClose.
}

void MarkdownViewer::handleCopyImageUrlAction() {
  // To avoid failure of setting clipboard mime data.
  QCoreApplication::processEvents();

  QClipboard *clipboard = QApplication::clipboard();
  const QMimeData *mimeData = clipboard->mimeData();
  clipboard->setProperty(c_propertyImageUrlAltered, false);
  if (clipboard->ownsClipboard() && mimeData->hasText() && mimeData->hasUrls()) {
    QString text = mimeData->text();
    QList<QUrl> urls = mimeData->urls();
    if (urls.size() == 1 && urls[0].isLocalFile() && urls[0].toEncoded() == text) {
      QString spaceOnlyText = urls[0].toString(QUrl::EncodeSpaces);
      if (spaceOnlyText != text) {
        // Set new mime data.
        QMimeData *data = new QMimeData();
        data->setUrls(urls);
        data->setText(spaceOnlyText);
        ClipboardUtils::setMimeDataToClipboard(clipboard, data, QClipboard::Clipboard);
        clipboard->setProperty(c_propertyImageUrlAltered, true);
        qDebug() << "clipboard copy image URL altered" << spaceOnlyText;
      }
    }
  }
}

void MarkdownViewer::copyImage() {
  if (m_protectedView) {
    m_copyImageTriggered = true;
    triggerPageAction(QWebEnginePage::CopyImageToClipboard);
    return;
  }
#if defined(Q_OS_WIN)
  Q_ASSERT(m_copyImageUrlActionHooked);
  // triggerPageAction(QWebEnginePage::CopyImageUrlToClipboard) will not really
  // trigger the corresponding action. It just do the stuff directly.
  QAction *copyImageUrlAct = pageAction(QWebEnginePage::CopyImageUrlToClipboard);
  copyImageUrlAct->trigger();

  QCoreApplication::processEvents();

  QClipboard *clipboard = QApplication::clipboard();
  if (clipboard->property(c_propertyImageUrlAltered).toBool()) {
    const QMimeData *mimeData = clipboard->mimeData();
    QString imgPath;
    if (mimeData->hasUrls()) {
      QList<QUrl> urls = mimeData->urls();
      if (!urls.isEmpty() && urls[0].isLocalFile()) {
        imgPath = urls[0].toLocalFile();
      }
    }

    if (!imgPath.isEmpty()) {
      QImage img = ImageUtils::imageFromFile(imgPath);
      if (!img.isNull()) {
        m_copyImageTriggered = false;
        ClipboardUtils::setImageToClipboard(clipboard, img, QClipboard::Clipboard);
        return;
      }
    }
  }
#endif

  m_copyImageTriggered = true;

  // Fall back.
  triggerPageAction(QWebEnginePage::CopyImageToClipboard);
}

void MarkdownViewer::handleClipboardChanged(QClipboard::Mode p_mode) {
  if (!hasFocus() || p_mode != QClipboard::Clipboard) {
    return;
  }

  QClipboard *clipboard = QApplication::clipboard();
  if (!clipboard->ownsClipboard()) {
    return;
  }

  const QMimeData *mimeData = clipboard->mimeData();
  if (m_copyImageTriggered) {
    m_copyImageTriggered = false;
    removeHtmlFromImageData(clipboard, mimeData);
    return;
  }

  if (clipboard->property(c_propertyCrossCopy).toBool()) {
    clipboard->setProperty(c_propertyCrossCopy, false);
    if (mimeData->hasHtml() && !mimeData->hasImage() && !m_crossCopyTarget.isEmpty()) {
      crossCopy(m_crossCopyTarget, url().toString(), mimeData->html());
    }
  }
}

void MarkdownViewer::removeHtmlFromImageData(QClipboard *p_clipboard, const QMimeData *p_mimeData) {
  if (!p_mimeData->hasImage()) {
    return;
  }

  if (p_mimeData->hasHtml()) {
    if (!m_protectedView) {
      qDebug() << "remove HTML from image QMimeData" << p_mimeData->html();
    }
    QMimeData *data = new QMimeData();
    data->setImageData(p_mimeData->imageData());
    ClipboardUtils::setMimeDataToClipboard(p_clipboard, data, QClipboard::Clipboard);
  }
}

void MarkdownViewer::hideUnusedActions() {
  QList<QAction *> unusedActions;

  QVector<QWebEnginePage::WebAction> pageActions = {QWebEnginePage::SavePage,
                                                    QWebEnginePage::ViewSource,
                                                    QWebEnginePage::DownloadImageToDisk,
                                                    QWebEnginePage::DownloadLinkToDisk,
                                                    QWebEnginePage::OpenLinkInThisWindow,
                                                    QWebEnginePage::OpenLinkInNewBackgroundTab,
                                                    QWebEnginePage::OpenLinkInNewTab,
                                                    QWebEnginePage::OpenLinkInNewWindow,
                                                    QWebEnginePage::Forward,
                                                    QWebEnginePage::Back,
                                                    QWebEnginePage::Reload};

  if (m_protectedView) {
    pageActions.append(QWebEnginePage::CopyImageUrlToClipboard);
    pageActions.append(QWebEnginePage::InspectElement);
  }
  for (auto pageAct : pageActions) {
    auto act = pageAction(pageAct);
    unusedActions.append(act);
  }

  for (auto it : unusedActions) {
    if (it) {
      it->setVisible(false);
    }
  }
}

void MarkdownViewer::handleWebKeyPress(int p_key, bool p_ctrl, bool p_shift, bool p_meta) {
  Q_UNUSED(p_shift);
  Q_UNUSED(p_meta);
  switch (p_key) {
  // Esc
  case 27:
    break;

  // Dash
  case 189:
    if (p_ctrl) {
      // Zoom out.
      zoomOut();
    }
    break;

  // Equal
  case 187:
    if (p_ctrl) {
      // Zoom in.
      zoomIn();
    }
    break;

  // 0
  case 48:
    if (p_ctrl) {
      // Recover zoom.
      restoreZoom();
    }
    break;

  default:
    break;
  }
}

void MarkdownViewer::zoomOut() {
  qreal factor = zoomFactor();
  if (factor > 0.1) {
    factor -= 0.1;
    setZoomFactor(factor);
    emit zoomFactorChanged(factor);
  }
}

void MarkdownViewer::zoomIn() {
  qreal factor = zoomFactor();
  factor += 0.1;
  setZoomFactor(factor);
  emit zoomFactorChanged(factor);
}

void MarkdownViewer::restoreZoom() {
  setZoomFactor(1);
  emit zoomFactorChanged(1);
}

void MarkdownViewer::setupCrossCopyMenu(QMenu *p_menu, QAction *p_copyAct) {
  const auto &targets = m_adapter->getCrossCopyTargets();
  if (targets.isEmpty()) {
    return;
  }

  auto subMenu = WidgetsFactory::createMenu(tr("Cross Copy"), p_menu);

  for (const auto &target : targets) {
    auto act = subMenu->addAction(m_adapter->getCrossCopyTargetDisplayName(target));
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
  emit m_adapter->crossCopyRequested(0, 0, p_target, p_baseUrl, p_html);
}

void MarkdownViewer::saveContent(const std::function<void(const QString &p_content)> &p_callback) {
  if (!m_adapter->isDocumentReady()) {
    p_callback(QString());
    return;
  }
  const auto generation = m_adapter->documentGeneration();
  const QPointer<MarkdownViewer> self(this);
  page()->runJavaScript(QStringLiteral(R"JS((() => {
    const core = window.vxcore;
    if (!core || !core.initialized || !core.contentContainer || core.numOfOngoingWorkers > 0
        || core.pendingData.document !== null) return null;
    return { generation: core.documentGeneration, text: core.contentContainer.textContent };
  })())JS"),
                        [self, generation, p_callback](const QVariant &p_value) {
                          const auto result = p_value.toMap();
                          if (!self || !self->m_adapter->isDocumentReady() ||
                              self->m_adapter->documentGeneration() != generation ||
                              result.value(QStringLiteral("generation")).toString() != generation ||
                              result.value(QStringLiteral("text")).metaType().id() !=
                                  QMetaType::QString) {
                            p_callback(QString());
                            return;
                          }
                          const auto text = result.value(QStringLiteral("text")).toString();
                          p_callback(text.isNull() ? QStringLiteral("") : text);
                        });
}

EditorConfig &MarkdownViewer::getEditorConfig() const {
  return m_services.get<ConfigMgr2>()->getEditorConfig();
}
