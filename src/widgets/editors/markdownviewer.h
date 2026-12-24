#ifndef MARKDOWNVIEWER_H
#define MARKDOWNVIEWER_H

#include "rendereddocumentviewer.h"

#include <controllers/markdownviewwindowcontroller.h>

class QMenu;

namespace vnotex {
class MarkdownViewerAdapter;
class MarkdownViewWindowController;
class ServiceLocator;
class ViewWindow2;

class MarkdownViewer : public RenderedDocumentViewer {
  Q_OBJECT
public:
  // @p_adapter will be managed by MarkdownViewer.
  MarkdownViewer(MarkdownViewerAdapter *p_adapter, ServiceLocator &p_services,
                 const QColor &p_background, qreal p_zoomFactor, QWidget *p_parent = nullptr);

  MarkdownViewer(MarkdownViewerAdapter *p_adapter, const ViewWindow2 *p_viewWindow2,
                 ServiceLocator &p_services, const QColor &p_background, qreal p_zoomFactor,
                 QWidget *p_parent = nullptr, QWebEngineProfile *p_profile = nullptr);

  MarkdownViewerAdapter *adapter() const;

  void setController(MarkdownViewWindowController *p_controller);

  void setViewWindow(const ViewWindow2 *p_viewWindow2);

  MarkdownViewerContextInfo populateContextInfo() const;

private:
  void showEvent(QShowEvent *p_event) override;
  void configureReaderSceneGraph();

  void addContextActions(QMenu *p_menu, QContextMenuEvent *p_event, bool p_onImage) override;
  void handleCrossCopy(QClipboard::Mode p_mode);

  void setupCrossCopyMenu(QMenu *p_menu, QAction *p_copyAct);

  // @p_baseUrl: if it is a folder, please end it with '/'. It is not used now in web side.
  void crossCopy(const QString &p_target, const QString &p_baseUrl, const QString &p_html);

  bool m_pageLoadStarted = false;

  // Nullable.
  const ViewWindow2 *m_viewWindow2 = nullptr;

  // Target name of cross copy going to execute.
  QString m_crossCopyTarget;

  MarkdownViewWindowController *m_controller = nullptr;
};
} // namespace vnotex

#endif // MARKDOWNVIEWER_H
