#include "imageviewwindow.h"

#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QJsonObject>

#include <limits>

using namespace vnotex;

ImageViewWindow::ImageViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                                 QWidget *p_parent)
    : ViewWindow2(p_services, p_buffer, p_parent) {
  setLayoutMode(ViewWindowLayoutMode::FullWidth);
  m_viewer = new ImageViewer(p_services, this);
  connect(m_viewer, &ImageViewer::cameraReady, this, [this]() {
    applyPendingCamera();
    recordPositionHistory();
  });
  connect(m_viewer, &ImageViewer::cameraChanged, this, [this]() { recordPositionHistory(true); });
  setCentralWidget(m_viewer);
  setFocusProxy(m_viewer);
  auto *toolBar = createToolBar(this);
  addGraphToolBarAction(toolBar);
  addToolBar(toolBar);
  handleThemeChanged();
  syncEditorFromBuffer();
}

QString ImageViewWindow::getLatestContent() const { return QString(); }

void ImageViewWindow::setMode(ViewWindowMode p_mode) {
  Q_UNUSED(p_mode);
  m_mode = ViewWindowMode::Read;
}

void ImageViewWindow::setModified(bool p_modified) { Q_UNUSED(p_modified); }

QJsonObject ImageViewWindow::capturePersistentViewStates() const {
  if (m_pendingCamera && persistentRestoreAllowed()) {
    return {};
  }
  const auto camera = m_viewer->getCamera();
  if (!camera) {
    return {};
  }
  QJsonObject state{{QStringLiteral("fit"), camera->fit}};
  if (!camera->fit) {
    state.insert(QStringLiteral("scale"), camera->scale);
    state.insert(QStringLiteral("centerX"), camera->center.x());
    state.insert(QStringLiteral("centerY"), camera->center.y());
  }
  return {{QStringLiteral("image"), state}};
}

void ImageViewWindow::restorePersistentViewStates(const QJsonObject &p_states) {
  const auto state = p_states.value(QStringLiteral("image")).toObject();
  const auto fit = state.value(QStringLiteral("fit"));
  if (!fit.isBool()) {
    return;
  }
  ImageViewer::Camera camera;
  camera.fit = fit.toBool();
  if (!camera.fit) {
    camera.scale = state.value(QStringLiteral("scale")).toDouble(-1);
    const auto x = state.value(QStringLiteral("centerX")).toDouble(-1);
    const auto y = state.value(QStringLiteral("centerY")).toDouble(-1);
    if (!qIsFinite(camera.scale) || camera.scale <= 0 || !(x >= 0 && x <= 1 && y >= 0 && y <= 1)) {
      return;
    }
    camera.center = QPointF(x, y);
  }
  m_pendingCamera = camera;
  applyPendingCamera();
}

void ImageViewWindow::applyPendingCamera() {
  if (m_pendingCamera &&
      (!persistentRestoreAllowed() || m_viewer->restoreCamera(*m_pendingCamera))) {
    m_pendingCamera.reset();
  }
}

ViewPositionHistory::Entry ImageViewWindow::captureHistoryPosition() const {
  if (!m_viewer) {
    return {};
  }
  const auto camera = m_viewer->getCamera();
  if (!camera) {
    return {};
  }
  QJsonObject state{{QStringLiteral("fit"), camera->fit}};
  if (!camera->fit) {
    state.insert(QStringLiteral("scale"), camera->scale);
    state.insert(QStringLiteral("centerX"), camera->center.x());
    state.insert(QStringLiteral("centerY"), camera->center.y());
  }
  ViewPositionHistory::Entry entry;
  entry.m_mode = m_mode;
  entry.m_anchorKey = camera->fit ? QStringLiteral("fit")
                                  : QStringLiteral("%1:%2:%3")
                                        .arg(qRound(camera->scale * 100))
                                        .arg(qRound(camera->center.x() * 100))
                                        .arg(qRound(camera->center.y() * 100));
  entry.m_customState = state;
  return entry;
}

bool ImageViewWindow::restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) {
  if (!m_viewer || !p_entry.hasCustomState()) {
    return false;
  }
  const auto fit = p_entry.m_customState.value(QStringLiteral("fit"));
  if (!fit.isBool()) {
    return false;
  }
  ImageViewer::Camera camera;
  camera.fit = fit.toBool();
  if (!camera.fit) {
    camera.scale = p_entry.m_customState.value(QStringLiteral("scale")).toDouble(-1);
    const auto x = p_entry.m_customState.value(QStringLiteral("centerX")).toDouble(-1);
    const auto y = p_entry.m_customState.value(QStringLiteral("centerY")).toDouble(-1);
    if (!qIsFinite(camera.scale) || camera.scale <= 0 || !(x >= 0 && x <= 1 && y >= 0 && y <= 1)) {
      return false;
    }
    camera.center = QPointF(x, y);
  }
  m_pendingCamera.reset();
  return m_viewer->restoreCamera(camera);
}

void ImageViewWindow::releaseBufferResources() {
  m_pendingCamera.reset();
  if (m_viewer) {
    m_viewer->setImage(QImage());
  }
}

void ImageViewWindow::syncEditorFromBuffer() {
  m_pendingCamera.reset();
  m_viewer->setImage(QImage());

  if (!getBuffer().isValid()) {
    return;
  }
  VxCoreError error = VXCORE_OK;
  const auto raw = getBuffer().peekContentRaw(&error);
  if (error != VXCORE_OK || raw.isEmpty() || raw.size() > std::numeric_limits<int>::max()) {
    return;
  }
  // Both the borrowed QByteArray and its reader die before any buffer mutation.
  auto bytes = QByteArray::fromRawData(raw.data(), static_cast<int>(raw.size()));
  QBuffer device(&bytes);
  device.open(QIODevice::ReadOnly);
  QImageReader reader(&device);
  reader.setDecideFormatFromContent(true);
  reader.setAutoTransform(true);
  if (reader.supportsAnimation() && (reader.imageCount() > 1 || reader.imageCount() == 0)) {
    device.close();
    if (m_viewer->setImageData(bytes)) {
      return;
    }
    if (!device.open(QIODevice::ReadOnly)) {
      return;
    }
    reader.setDevice(&device);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
  }
  m_viewer->setImage(reader.read());
}

void ImageViewWindow::scrollUp() { m_viewer->scrollUp(); }

void ImageViewWindow::scrollDown() { m_viewer->scrollDown(); }

void ImageViewWindow::zoom(bool p_zoomIn) { m_viewer->zoom(p_zoomIn); }

void ImageViewWindow::resetZoom() { m_viewer->resetZoom(); }

void ImageViewWindow::handleThemeChanged() {
  ViewWindow2::handleThemeChanged();
  m_viewer->handleThemeChanged();
}
