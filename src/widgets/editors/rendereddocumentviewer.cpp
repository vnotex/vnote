#include "rendereddocumentviewer.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QUrl>
#include <QWebChannel>
#include <QWebEngineContextMenuRequest>
#include <QWebEngineProfile>
#include <QWebEngineSettings>

#include <cmath>
#include <limits>
#include <utility>

#include "../webpage.h"
#include "asciidocpreviewhelper.h"
#include "rendereddocumentadapter.h"
#include <controllers/asciidocrendercontroller.h>
#include <controllers/asciidocresourcecontroller.h>
#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/editorconfig.h>
#include <core/servicelocator.h>
#include <core/services/htmltemplateservice.h>
#include <gui/services/themeservice.h>
#include <gui/services/webengineprofileservice.h>
#include <gui/services/webviewjobs.h>
#include <gui/utils/imageutils.h>
#include <utils/clipboardutils.h>
#include <utils/widgetutils.h>

using namespace vnotex;

// We set the property of the clipboard to mark that the URL copied in the
// clipboard has been altered.
static const char *c_propertyImageUrlAltered = "CopiedImageUrlAltered";

RenderedDocumentViewer::RenderedDocumentViewer(RenderedDocumentAdapter *p_adapter,
                                               ServiceLocator &p_services,
                                               const QColor &p_background, qreal p_zoomFactor,
                                               QWidget *p_parent, QWebEngineProfile *p_profile,
                                               Policy p_policy)
    : WebViewer(p_services.get<ConfigMgr2>(), p_background, p_zoomFactor, p_parent, p_profile),
      m_policy(p_policy), m_services(p_services), m_adapter(p_adapter) {
  m_adapter->setParent(this);
  auto channel = new QWebChannel(this);
  channel->registerObject(QStringLiteral("vxAdapter"), m_adapter);

  page()->setWebChannel(channel);
  m_jobSession = new WebViewJobSession(page(), channel, this);
  connect(page(), &QWebEnginePage::loadStarted, this,
          &RenderedDocumentViewer::invalidateNavigationTargets);
  connect(QApplication::clipboard(), &QClipboard::changed, this,
          &RenderedDocumentViewer::handleClipboardChanged);

  connect(m_adapter, &RenderedDocumentAdapter::keyPressed, this,
          &RenderedDocumentViewer::handleWebKeyPress);

  connect(m_adapter, &RenderedDocumentAdapter::zoomed, this,
          [this](bool p_zoomIn) { p_zoomIn ? zoomIn() : zoomOut(); });
  settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls,
                           m_policy == Policy::Ordinary);
  settings()->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, false);
  settings()->setAttribute(QWebEngineSettings::HyperlinkAuditingEnabled, false);
  settings()->setAttribute(QWebEngineSettings::AllowRunningInsecureContent, false);
  if (m_policy != Policy::Ordinary) {
    settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls, false);
    settings()->setAttribute(QWebEngineSettings::JavascriptCanAccessClipboard, false);
  }
}

RenderedDocumentViewer::~RenderedDocumentViewer() {
  if (m_documentProfile) {
    if (m_profiles) {
      disconnect(m_profiles, nullptr, this, nullptr);
      m_profiles->revokeDocumentProfile(m_documentProfile);
    }
    cancelPlantUml();
    delete m_jobSession;
    // Detaching may itself destroy a page parented to this view. Never rely on
    // QObject child order for the page-before-profile lifetime contract.
    QPointer<QWebEnginePage> ownedPage(page());
    setPage(nullptr);
    delete ownedPage.data();
    delete m_documentProfile.data();
  }
}

RenderedDocumentViewer *RenderedDocumentViewer::createAsciiDoc(
    ServiceLocator &p_services, AsciiDocResourceController *p_resources, const QColor &p_background,
    qreal p_zoomFactor, QWidget *p_parent) {
  auto *profiles = p_services.get<WebEngineProfileService>();
  auto *templates = p_services.get<HtmlTemplateService>();
  auto *theme = p_services.get<ThemeService>();
  if (!profiles || !templates || !theme || !p_resources || !p_services.get<ConfigMgr2>())
    return nullptr;
  auto shell = profiles->createDocumentProfile();
  if (!shell.profile)
    return nullptr;
  QHash<QString, QByteArray> resources;
  const auto background = p_background.isValid() ? p_background : theme->getBaseBackground();
  const auto html =
      templates->asciiDocViewerTemplate(shell.token, shell.nonce, theme->getCurrentTheme().name(),
                                        qGray(background.rgb()) < 128, resources);
  if (html.isEmpty() || !profiles->setDocumentShell(shell.profile, html, resources) ||
      !shell.isAuthorized || !shell.isAuthorized()) {
    profiles->revokeDocumentProfile(shell.profile);
    delete shell.profile;
    return nullptr;
  }

  auto *adapter = new RenderedDocumentAdapter(&p_services);
  adapter->m_strictDocument = true;
  adapter->m_authorized = std::move(shell.isAuthorized);
  adapter->m_diagramLanguages = AsciiDocRenderController::diagramLanguages();
  adapter->m_requestImage = [resolver = QPointer<AsciiDocResourceController>(p_resources)](
                                const QString &p_url,
                                RenderedDocumentAdapter::ImageCallback p_done) {
    if (resolver)
      resolver->requestImage(p_url, std::move(p_done));
    else
      p_done({}, {});
  };
  auto *viewer = new RenderedDocumentViewer(adapter, p_services, background, p_zoomFactor, p_parent,
                                            shell.profile, Policy::StrictDocument);
  viewer->m_profiles = profiles;
  viewer->m_documentProfile = shell.profile;
  shell.profile->setParent(viewer);
  auto *page = static_cast<WebPage *>(viewer->page());
  page->setProtectedDocumentUrl(shell.url);
  // All link activations, including HTTPS, require a current bridge token.
  // Never invoke WebViewer's default desktop handler from a browser navigation.
  disconnect(page, &WebPage::externalLinkRequested, viewer, nullptr);
  auto *session = viewer->jobSession();
  session->setProperty("asciiDocResources", QVariant::fromValue<QObject *>(p_resources));
  viewer->bindPreviewSession();
  viewer->bindPlantUml();
  connect(p_resources, &QObject::destroyed, viewer, [viewer]() {
    viewer->jobSession()->setProperty("asciiDocResources", {});
    if (viewer->m_profiles)
      viewer->m_profiles->revokeDocumentProfile(viewer->m_documentProfile);
  });
  connect(profiles, &WebEngineProfileService::documentProfileRevoked, viewer,
          [viewer, profile = shell.profile](QWebEngineProfile *p_profile) {
            if (p_profile != profile)
              return;
            viewer->cancelPlantUml();
            const QPointer<RenderedDocumentAdapter> guard(viewer->adapter());
            viewer->jobSession()->invalidate();
            if (guard)
              guard->failPage();
          });
  connect(
      page, &QWebEnginePage::loadFinished, adapter,
      [adapter](bool p_ok) {
        if (!p_ok)
          adapter->failPage();
      },
      Qt::SingleShotConnection);
  connect(page, &QWebEnginePage::renderProcessTerminated, adapter,
          &RenderedDocumentAdapter::failPage);
  const auto retire = [viewer]() {
    viewer->invalidateNavigationTargets();
    viewer->cancelPlantUml();
  };
  connect(adapter, &RenderedDocumentAdapter::asciiDocUpdated, viewer, retire);
  connect(adapter, &RenderedDocumentAdapter::documentInvalidated, viewer, retire);
  connect(adapter, &RenderedDocumentAdapter::workFailed, viewer, retire);
  connect(adapter, &RenderedDocumentAdapter::workCancelled, viewer, retire);
  page->load(shell.url);
  return viewer;
}

void RenderedDocumentViewer::bindPreviewSession() {
  // Only native submissions to this serial session confer a single-use grant.
  // Reader HTML cannot choose an arbitrary source by inventing a preview scope.
  connect(m_jobSession, &WebViewJobSession::jobRequested, m_adapter,
          [this](const QString &, const QString &p_operation, const QJsonObject &p_args) {
            const auto scope = p_args.value(QStringLiteral("scope")).toString();
            if (p_operation == QStringLiteral("markdown.previewGraph") &&
                p_args.value(QStringLiteral("language")).toString() == QStringLiteral("typst") &&
                m_adapter->m_diagramLanguages.contains(QStringLiteral("typst")) &&
                scope.startsWith(QStringLiteral("asciidoc:") + m_jobSession->generation() + ':')) {
              m_adapter->setPreviewJob(QStringLiteral("preview:") + scope,
                                       p_args.value(QStringLiteral("source")).toString());
            } else {
              m_adapter->setPreviewJob({}, {});
            }
          });
  const auto retire = [adapter = m_adapter]() { adapter->setPreviewJob({}, {}); };
  connect(m_jobSession, &WebViewJobSession::jobCancelled, m_adapter, retire);
  connect(m_jobSession, &WebViewJobSession::generationChanged, m_adapter, retire);
  connect(m_jobSession, &WebViewJobSession::idleChanged, m_adapter, [retire](bool p_idle) {
    if (p_idle)
      retire();
  });
}

void RenderedDocumentViewer::cancelPlantUml() {
  ++m_adapter->m_plantUmlEpoch;
  delete std::exchange(m_plantUmlManager, nullptr);
}

void RenderedDocumentViewer::bindPlantUml() {
  const auto endpoint = AsciiDocPreviewHelper::plantUmlEndpoint(m_services);
  if (endpoint.isEmpty())
    return;
  m_adapter->m_requestPlantUml = [this, endpoint](const QString &p_body,
                                                  RenderedDocumentAdapter::ImageCallback p_done) {
    if (AsciiDocPreviewHelper::plantUmlEndpoint(m_services) != endpoint) {
      p_done({}, {});
      return;
    }
    if (!m_plantUmlManager)
      m_plantUmlManager = new QNetworkAccessManager(this);
    AsciiDocPreviewHelper::requestPlantUml(
        endpoint, p_body, m_plantUmlManager,
        [this, endpoint, done = std::move(p_done)](const QByteArray &p_png) {
          if (AsciiDocPreviewHelper::plantUmlEndpoint(m_services) == endpoint)
            done(p_png, QStringLiteral("image/png"));
          else
            done({}, {});
        });
  };
}

bool RenderedDocumentViewer::navigationReady() const {
  return m_policy == Policy::StrictDocument ? m_adapter->isDocumentReady() : m_adapter->isReady();
}

void RenderedDocumentViewer::invalidateNavigationTargets() { ++m_navigationGeneration; }

void RenderedDocumentViewer::setReadMode(bool p_read) {
  if (m_readMode != p_read) {
    m_readMode = p_read;
    invalidateNavigationTargets();
  }
}

void RenderedDocumentViewer::fetchNavigationTargets(NavigationTargetsCallback p_callback) {
  invalidateNavigationTargets();
  if (!p_callback) {
    return;
  }
  const QPointer<RenderedDocumentViewer> viewer(this);
  const QPointer<QWebEnginePage> viewerPage(page());
  const auto generation = m_navigationGeneration;
  const auto viewerSize = size();
  const auto zoom = zoomFactor();
  const auto current = [viewer, viewerPage, generation, viewerSize, zoom]() {
    return viewer && viewerPage && viewer->m_navigationGeneration == generation &&
           viewer->page() == viewerPage.data() && viewer->isVisible() &&
           viewer->navigationReady() && viewer->size() == viewerSize && !viewerSize.isEmpty() &&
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

void RenderedDocumentViewer::activateNavigationTarget(quint64 p_snapshot, int p_index) {
  const QPointer<RenderedDocumentViewer> viewer(this);
  const QPointer<QWebEnginePage> viewerPage(page());
  const auto generation = m_navigationGeneration;
  const auto viewerSize = size();
  const auto zoom = zoomFactor();
  const auto current = [viewer, viewerPage, generation, viewerSize, zoom]() {
    return viewer && viewerPage && viewer->m_navigationGeneration == generation &&
           viewer->page() == viewerPage.data() && viewer->isVisible() &&
           viewer->navigationReady() && viewer->size() == viewerSize && !viewerSize.isEmpty() &&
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
        if (viewer->m_policy == Policy::StrictDocument) {
          emit viewer->linkOpenRequested(href);
        } else if (href.startsWith(QLatin1Char('#'))) {
          viewer->adapter()->scrollToPosition(
              RenderedDocumentAdapter::Position(-1, QUrl(href).fragment(QUrl::FullyDecoded)));
        } else if (viewer->m_policy == Policy::Protected && QUrl(href).isRelative()) {
          viewer->adapter()->activateLink(viewer->adapter()->documentGeneration(), href);
        } else if (viewer->m_policy == Policy::Ordinary || url.scheme() == QStringLiteral("http") ||
                   url.scheme() == QStringLiteral("https")) {
          emit viewer->linkOpenRequested(href);
        }
      });
}

void RenderedDocumentViewer::contextMenuEvent(QContextMenuEvent *p_event) {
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
    if (m_policy == Policy::StrictDocument) {
      // A relative URL resolved by Chromium contains the private shell host.
      // Only allow copying the raw href from the same guarded hit as Open.
      copyLinkAction = new QAction(menu);
      copyLinkAction->setEnabled(false);
    }
    copyLinkAction->setText(tr("Copy Link"));
    menu->addAction(copyLinkAction);

    // Native open actions bypass the owning view's link policy and stay hidden.
    auto *openLinkAction = new QAction(tr("Open Link"), menu);
    openLinkAction->setObjectName(QStringLiteral("openContextLinkAction"));
    openLinkAction->setEnabled(false);
    menu->insertAction(copyLinkAction, openLinkAction);

    const QPointer<QMenu> guardedMenu(menu);
    const QPointer<QAction> guardedAction(openLinkAction);
    const QPointer<QAction> guardedCopy(copyLinkAction);
    const QPointer<RenderedDocumentViewer> viewer(this);
    const QPointer<QWebEnginePage> viewerPage(page());
    const auto generation = m_navigationGeneration;
    const auto viewerSize = size();
    const auto zoom = zoomFactor();
    const auto current = [guardedMenu, viewer, viewerPage, generation, viewerSize, zoom]() {
      return guardedMenu && viewer && viewerPage && viewer->m_navigationGeneration == generation &&
             viewer->page() == viewerPage.data() && viewer->isVisible() &&
             viewer->navigationReady() && viewer->size() == viewerSize && !viewerSize.isEmpty() &&
             std::isfinite(zoom) && zoom > 0 && viewer->zoomFactor() == zoom;
    };
    if (current()) {
      const QPointF position = QPointF(p_event->pos()) / zoom;
      viewerPage->runJavaScript(
          QStringLiteral("window.vxcore && typeof window.vxcore.resolveContextLink === 'function'"
                         " ? window.vxcore.resolveContextLink(%1, %2) : null")
              .arg(QString::number(position.x(), 'g', 17), QString::number(position.y(), 'g', 17)),
          [viewer, guardedAction, guardedCopy, current](const QVariant &p_result) {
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
            if (viewer->m_policy == Policy::StrictDocument && guardedCopy) {
              connect(guardedCopy.data(), &QAction::triggered, viewer.data(), [current, link]() {
                if (current())
                  QApplication::clipboard()->setText(link);
              });
              guardedCopy->setEnabled(true);
            }
          });
    }

    emit contextMenuAboutToShow(menu);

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
  if (m_policy != Policy::StrictDocument && !m_copyImageUrlActionHooked) {
    // "Copy Image URL" action will put the encoded URL to the clipboard as text
    // and the URL as URLs. If the URL contains Chinese, OneNote or Word could not
    // recognize it.
    // We need to change it to only-space-encoded text.
    QAction *copyImageUrlAct = pageAction(QWebEnginePage::CopyImageUrlToClipboard);
    if (actions.contains(copyImageUrlAct)) {
      connect(copyImageUrlAct, &QAction::triggered, this,
              &RenderedDocumentViewer::handleCopyImageUrlAction);
      m_copyImageUrlActionHooked = true;
    }
  }
#endif

  addContextActions(menu, p_event, onImage);
  emit contextMenuAboutToShow(menu);
  // Override "Copy image address" text from Qt's default to title case.
  {
    auto *copyImageUrlAct = pageAction(QWebEnginePage::CopyImageUrlToClipboard);
    if (actions.contains(copyImageUrlAct)) {
      copyImageUrlAct->setText(tr("Copy Image Address"));
    }
  }

  hideUnusedActions();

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

void RenderedDocumentViewer::crossCopySelection(int p_id, const QString &p_target) {
  const auto token = adapter()->documentGeneration();
  const auto revision = ++m_copyRevision;
  const auto generation = m_navigationGeneration;
  jobSession()->submit(
      QStringLiteral("asciidoc.crossCopy"),
      {{QStringLiteral("generation"), token},
       {QStringLiteral("id"), p_id},
       {QStringLiteral("target"), p_target}},
      this, [this, token, generation, revision](const WebViewJobResult &p_copy) {
        if (!isVisible() || !m_readMode || m_copyRevision != revision || !navigationReady() ||
            m_navigationGeneration != generation || adapter()->documentGeneration() != token ||
            p_copy.status != WebViewJobResult::Status::Success || !p_copy.value.isString()) {
          return;
        }
        auto *mime = new QMimeData;
        mime->setHtml(p_copy.value.toString());
        ClipboardUtils::setMimeDataToClipboard(QApplication::clipboard(), mime);
      });
}

void RenderedDocumentViewer::addContextActions(QMenu *p_menu, QContextMenuEvent *p_event,
                                               bool p_onImage) {
  const bool selection = hasSelection();
  const bool plain = m_readMode && !selection && !p_onImage;
  const QPointer<QAction> first = p_menu->actions().value(0);
  addStandardActions(p_menu, plain, plain);
  if (!m_readMode || !navigationReady()) {
    return;
  }

  const QPointer<QMenu> menu(p_menu);
  const QPointer<RenderedDocumentViewer> viewer(this);
  const QPointer<QWebEnginePage> viewerPage(page());
  const auto generation = m_navigationGeneration;
  const auto zoom = zoomFactor();
  const auto viewerSize = size();
  const auto current = [viewer, viewerPage, generation, viewerSize, zoom, selection] {
    return viewer && viewerPage && viewer->page() == viewerPage && viewer->isVisible() &&
           viewer->m_readMode && viewer->m_navigationGeneration == generation &&
           viewer->navigationReady() && viewer->hasSelection() == selection &&
           viewer->size() == viewerSize && viewer->zoomFactor() == zoom;
  };
  if (!current() || !std::isfinite(zoom) || zoom <= 0 || viewerSize.isEmpty()) {
    return;
  }
  const QPointF pos = QPointF(p_event->pos()) / zoom;
  viewerPage->runJavaScript(
      QStringLiteral("window.vxcore?.getWorker('document')?.resolveReaderContext(%1,%2,%3)")
          .arg(QString::number(pos.x(), 'g', 17), QString::number(pos.y(), 'g', 17),
               selection ? QStringLiteral("true") : QStringLiteral("false")),
      [viewer, viewerPage, current, menu, first, selection, p_onImage](const QVariant &p_result) {
        if (!menu || !menu->isVisible() || !current()) {
          return;
        }
        const auto result = p_result.toMap();
        const int id = result.value(QStringLiteral("id")).toInt();
        if (id <= 0) {
          return;
        }
        if (selection) {
          auto *copy = viewer->pageAction(QWebEnginePage::Copy);
          const auto targets = result.value(QStringLiteral("targets")).toStringList();
          if (targets.isEmpty() || !menu->actions().contains(copy)) {
            return;
          }
          auto *sub = new QMenu(tr("Cross Copy"), menu);
          for (const auto &target : targets) {
            auto *action = sub->addAction(QCoreApplication::translate(
                "vnotex::MarkdownViewerAdapter", target.toUtf8().constData()));
            action->setData(target);
          }
          connect(sub, &QMenu::triggered, viewer, [viewer, current, id](QAction *p_action) {
            if (current()) {
              viewer->crossCopySelection(id, p_action->data().toString());
            }
          });
          WidgetUtils::insertActionAfter(menu, copy, sub->menuAction());
          return;
        }
        const auto activate = [current, viewerPage, id] {
          if (current()) {
            viewerPage->runJavaScript(
                QStringLiteral("window.vxcore?.getWorker('document')?.activateReaderContext(%1)")
                    .arg(id));
          }
        };
        if (p_onImage && result.value(QStringLiteral("image")).toBool()) {
          auto *view = new QAction(tr("&View Image"), menu);
          connect(view, &QAction::triggered, viewer, activate);
          menu->insertAction(menu->actions().value(0), view);
          const auto address = result.value(QStringLiteral("address")).toString();
          if (!address.isEmpty()) {
            auto *copy = new QAction(tr("Copy Image Address"), menu);
            connect(copy, &QAction::triggered, viewer, [current, address] {
              if (current()) {
                QApplication::clipboard()->setText(address);
              }
            });
            menu->insertAction(viewer->pageAction(QWebEnginePage::CopyImageUrlToClipboard), copy);
          }
        } else if (!p_onImage && result.contains(QStringLiteral("collapsed"))) {
          auto *toggle = new QAction(
              result.value(QStringLiteral("collapsed")).toBool() ? tr("Expand") : tr("Collapse"),
              menu);
          connect(toggle, &QAction::triggered, viewer, activate);
          menu->insertAction(first, toggle);
          menu->insertSeparator(first);
        }
      });
}

void RenderedDocumentViewer::addStandardActions(QMenu *p_menu, bool p_edit, bool p_export) {
  auto *first = p_menu->actions().value(0);
  if (p_edit) {
    auto *edit = new QAction(tr("&Edit"), p_menu);
    WidgetUtils::addActionShortcutText(
        edit, getEditorConfig().getShortcut(EditorConfig::Shortcut::EditRead));
    connect(edit, &QAction::triggered, this, &RenderedDocumentViewer::editRequested);
    p_menu->insertAction(first, edit);
  }
  if (p_export) {
    auto *exportAction = new QAction(tr("E&xport"), p_menu);
    WidgetUtils::addActionShortcutText(
        exportAction,
        m_services.get<ConfigMgr2>()->getCoreConfig().getShortcut(CoreConfig::Shortcut::Export));
    connect(exportAction, &QAction::triggered, this, &RenderedDocumentViewer::exportRequested);
    p_menu->insertAction(first, exportAction);
  }
  if (first && (p_edit || p_export))
    p_menu->insertSeparator(first);

  auto *copy = pageAction(QWebEnginePage::CopyImageToClipboard);
  if (p_menu->actions().contains(copy)) {
    auto *image = new QAction(tr("Copy Ima&ge"), p_menu);
    image->setToolTip(copy->toolTip());
    connect(image, &QAction::triggered, this, &RenderedDocumentViewer::copyImage);
    p_menu->insertAction(copy, image);
    copy->setVisible(false);
  }
}

void RenderedDocumentViewer::handleCopyImageUrlAction() {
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

void RenderedDocumentViewer::copyImage() {
  if (m_policy != Policy::Ordinary) {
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

void RenderedDocumentViewer::handleClipboardChanged(QClipboard::Mode p_mode) {
  if (p_mode == QClipboard::Clipboard && m_policy == Policy::StrictDocument) {
    ++m_copyRevision;
  }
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
}

void RenderedDocumentViewer::removeHtmlFromImageData(QClipboard *p_clipboard,
                                                     const QMimeData *p_mimeData) {
  if (!p_mimeData->hasImage()) {
    return;
  }

  if (p_mimeData->hasHtml()) {
    if (m_policy == Policy::Ordinary) {
      qDebug() << "remove HTML from image QMimeData" << p_mimeData->html();
    }
    QMimeData *data = new QMimeData();
    data->setImageData(p_mimeData->imageData());
    ClipboardUtils::setMimeDataToClipboard(p_clipboard, data, QClipboard::Clipboard);
  }
}

void RenderedDocumentViewer::hideUnusedActions() {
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

  if (m_policy != Policy::Ordinary) {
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

void RenderedDocumentViewer::handleWebKeyPress(int p_key, bool p_ctrl, bool p_shift, bool p_meta) {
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

void RenderedDocumentViewer::zoomOut() {
  qreal factor = zoomFactor();
  if (factor > 0.1) {
    factor -= 0.1;
    setZoomFactor(factor);
    emit zoomFactorChanged(factor);
  }
}

void RenderedDocumentViewer::zoomIn() {
  qreal factor = zoomFactor();
  factor += 0.1;
  setZoomFactor(factor);
  emit zoomFactorChanged(factor);
}

void RenderedDocumentViewer::restoreZoom() {
  setZoomFactor(1);
  emit zoomFactorChanged(1);
}

void RenderedDocumentViewer::saveContent(
    const std::function<void(const QString &p_content)> &p_callback) {
  if (!m_adapter->isDocumentReady()) {
    p_callback(QString());
    return;
  }
  const auto generation = m_adapter->documentGeneration();
  const QPointer<RenderedDocumentViewer> self(this);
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

EditorConfig &RenderedDocumentViewer::getEditorConfig() const {
  return m_services.get<ConfigMgr2>()->getEditorConfig();
}
