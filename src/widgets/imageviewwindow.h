#ifndef IMAGEVIEWWINDOW_H
#define IMAGEVIEWWINDOW_H

#include "imageviewer.h"
#include "viewwindow2.h"

namespace vnotex {

// Read-only image viewer (static and animated). The camera never modifies the buffer.
class ImageViewWindow : public ViewWindow2 {
  Q_OBJECT

public:
  explicit ImageViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                           QWidget *p_parent = nullptr);
  QString getLatestContent() const override;
  void setMode(ViewWindowMode p_mode) override;
  bool isSaveSupported() const override { return false; }
  bool supportsBufferReplacement() const override { return true; }
  void handleThemeChanged() override;
  QJsonObject capturePersistentViewStates() const override;
  void restorePersistentViewStates(const QJsonObject &p_states) override;

protected:
  void releaseBufferResources() override;
  void syncEditorFromBuffer() override;
  void setModified(bool p_modified) override;
  void scrollUp() override;
  void scrollDown() override;
  void zoom(bool p_zoomIn) override;
  void resetZoom() override;
  bool isPrintSupported() const override { return false; }
  ViewPositionHistory::Entry captureHistoryPosition() const override;
  bool restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) override;

private:
  void applyPendingCamera();
  std::optional<ImageViewer::Camera> m_pendingCamera;
  ImageViewer *m_viewer = nullptr;
};

} // namespace vnotex

#endif // IMAGEVIEWWINDOW_H
