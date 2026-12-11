#ifndef RICHTEXTVIEWER_H
#define RICHTEXTVIEWER_H

#include "../webviewer.h"

class QContextMenuEvent;
class QWebEngineProfile;

namespace vnotex {
class RichTextViewerAdapter;
class ServiceLocator;

class RichTextViewer : public WebViewer {
  Q_OBJECT
public:
  // @p_adapter is owned by RichTextViewer.
  RichTextViewer(RichTextViewerAdapter *p_adapter, ServiceLocator &p_services,
                 const QColor &p_background, qreal p_zoomFactor, QWidget *p_parent = nullptr,
                 QWebEngineProfile *p_profile = nullptr);

  ~RichTextViewer() override = default;

  RichTextViewerAdapter *adapter() const { return m_adapter; }

  void zoomIn();
  void zoomOut();
  void restoreZoom();

signals:
  void zoomFactorChanged(qreal p_factor);

protected:
  void contextMenuEvent(QContextMenuEvent *p_event) override;

private:
  void hideUnusedActions();

  RichTextViewerAdapter *m_adapter = nullptr;
};

} // namespace vnotex

#endif // RICHTEXTVIEWER_H
