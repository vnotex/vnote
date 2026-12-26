#ifndef IMAGEVIEWER_H
#define IMAGEVIEWER_H

#include <QByteArray>
#include <QColor>
#include <QPoint>
#include <QSizeF>
#include <QWidget>

#include <optional>

class QAction;
class QBuffer;
class QGraphicsPixmapItem;
class QGraphicsView;
class QImage;
class QMovie;
class QPixmap;
class QKeySequence;
class QLabel;
class QToolBar;
class QToolButton;

namespace vnotex {
class ServiceLocator;

// Shared read-only camera for already-decoded images.
class ImageViewer : public QWidget {
  Q_OBJECT

public:
  enum class Mode { Embedded, Overlay };
  struct Camera {
    QPointF center{0.5, 0.5}; // Normalized image coordinates.
    qreal scale = 1.0;
    bool fit = true;
  };
  explicit ImageViewer(ServiceLocator &p_services, QWidget *p_parent = nullptr,
                       Mode p_mode = Mode::Embedded);
  ~ImageViewer() override;
  bool setImageData(const QByteArray &p_data, const QByteArray &p_format = QByteArray(),
                    const QColor &p_background = QColor());
  void setImage(const QImage &p_image);
  std::optional<Camera> getCamera() const;
  // False until the viewport has completed its initial layout and fit.
  bool restoreCamera(const Camera &p_camera);
  void zoom(bool p_zoomIn);
  void resetZoom();
  void scrollUp();
  void scrollDown();
  void handleThemeChanged();

  // Display only; empty sequences remove tips. The caller owns shortcut bindings.
  void setShortcutTips(const QKeySequence &p_zoomIn, const QKeySequence &p_zoomOut,
                       const QKeySequence &p_reset);

signals:
  void closeRequested();
  void cameraReady();
  void cameraChanged();

protected:
  bool eventFilter(QObject *p_obj, QEvent *p_event) override;

private:
  void clearMovie();
  void resetDisplay();
  bool installFirstFrame(const QPixmap &p_pixmap);
  qreal fitScale() const;
  void setScale(qreal p_scale, const QPointF &p_center);
  void fitImage();
  void scheduleFit();
  void updateControls();
  void positionOverlay();
  void cancelDrag();

  ServiceLocator &m_services;
  QGraphicsView *m_view = nullptr;
  QGraphicsPixmapItem *m_image = nullptr;
  QLabel *m_error = nullptr;
  QToolBar *m_controls = nullptr;
  QAction *m_zoomIn = nullptr;
  QAction *m_zoomOut = nullptr;
  QAction *m_reset = nullptr;
  QToolButton *m_close = nullptr;
  QPoint m_backdropPress;
  bool m_backdropPressed = false;
  QSizeF m_imageSize;
  qreal m_scale = 1.0;
  bool m_fitMode = true;
  bool m_fitPending = false;
  bool m_restoringCamera = false;
  QByteArray m_movieData;
  QBuffer *m_movieBuffer = nullptr;
  QMovie *m_movie = nullptr;
};

} // namespace vnotex

#endif // IMAGEVIEWER_H
