#include "richtextviewer.h"

#include <QContextMenuEvent>
#include <QMenu>
#include <QWebChannel>
#include <QWebEnginePage>

#include "richtextvieweradapter.h"

#include <core/configmgr2.h>
#include <core/servicelocator.h>

using namespace vnotex;

RichTextViewer::RichTextViewer(RichTextViewerAdapter *p_adapter, ServiceLocator &p_services,
                               const QColor &p_background, qreal p_zoomFactor, QWidget *p_parent,
                               QWebEngineProfile *p_profile)
    : WebViewer(p_services.get<ConfigMgr2>(), p_background, p_zoomFactor, p_parent, p_profile),
      m_adapter(p_adapter) {
  Q_ASSERT(m_adapter);
  m_adapter->setParent(this);

  auto *channel = new QWebChannel(this);
  channel->registerObject(QStringLiteral("vxAdapter"), m_adapter);
  page()->setWebChannel(channel);

  hideUnusedActions();
}

void RichTextViewer::hideUnusedActions() {
  const QWebEnginePage::WebAction hidden[] = {
      QWebEnginePage::Back,
      QWebEnginePage::Forward,
      QWebEnginePage::Reload,
      QWebEnginePage::Stop,
      QWebEnginePage::SavePage,
      QWebEnginePage::ViewSource,
      QWebEnginePage::OpenLinkInThisWindow,
      QWebEnginePage::OpenLinkInNewWindow,
      QWebEnginePage::OpenLinkInNewTab,
      QWebEnginePage::OpenLinkInNewBackgroundTab,
      QWebEnginePage::DownloadLinkToDisk,
      QWebEnginePage::DownloadImageToDisk,
      QWebEnginePage::DownloadMediaToDisk,
  };
  for (auto act : hidden) {
    if (auto *qact = pageAction(act)) {
      qact->setVisible(false);
    }
  }
}

void RichTextViewer::contextMenuEvent(QContextMenuEvent *p_event) {
  QMenu *menu = createStandardContextMenu();
  if (!menu) {
    return;
  }
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->popup(p_event->globalPos());
}

void RichTextViewer::zoomIn() {
  const qreal factor = qMin(zoomFactor() + 0.1, 3.0);
  setZoomFactor(factor);
  emit zoomFactorChanged(factor);
}

void RichTextViewer::zoomOut() {
  const qreal factor = qMax(zoomFactor() - 0.1, 0.25);
  setZoomFactor(factor);
  emit zoomFactorChanged(factor);
}

void RichTextViewer::restoreZoom() {
  setZoomFactor(1.0);
  emit zoomFactorChanged(1.0);
}
