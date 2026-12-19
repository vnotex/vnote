#ifndef VNOTEX_ASCIIDOCRESOURCECONTROLLER_H
#define VNOTEX_ASCIIDOCRESOURCECONTROLLER_H

#include <QByteArray>
#include <QObject>

#include <functional>
#include <memory>

class QMimeData;
class QWidget;

namespace vte {
class VAsciiDocEditor;
}

namespace vnotex {
class Buffer2;
class ServiceLocator;

// One document binding. Never share remote grants between notes, including on retarget.
class AsciiDocResourceController final : public QObject {
  Q_OBJECT
public:
  AsciiDocResourceController(ServiceLocator &p_services, const Buffer2 &p_buffer,
                             QWidget *p_parent);
  // Non-interactive export. The base and optional notebook root come from the export source,
  // never from the rendered document. No network permissions are inherited.
  AsciiDocResourceController(ServiceLocator &p_services, const QString &p_baseDirectory,
                             QWidget *p_parent, const QString &p_notebookRoot = {});
  ~AsciiDocResourceController() override;

  using ImageCallback = std::function<void(const QByteArray &, const QString &)>;
  // The native renderer already applied attribute and imagesdir substitutions. Empty data
  // means denied, unavailable or invalidated. Successful results are always passive raster.
  void requestImage(const QString &p_target, ImageCallback p_callback);
  // Source bundles only accept local images below the note directory.
  static QString sourceImagePath(const QString &p_target, const QString &p_baseDirectory);
  static QByteArray readSourceImage(const QString &p_path);
  // Source changes cancel presentation requests, not an explicit import or prior consent.
  // Invalidate additionally retires any insertion dialog and its pending operation.
  void cancelImageRequests();
  void invalidate();

  void insertImage(vte::VAsciiDocEditor *p_editor, const QMimeData *p_mime = nullptr);
  // True also consumes cancellation. Ordinary text falls through to the native editor.
  bool insertMimeData(vte::VAsciiDocEditor *p_editor, const QMimeData *p_mime);

signals:
  void message(const QString &p_message);

private:
  struct State;
  const std::unique_ptr<State> m_state;
};
} // namespace vnotex

#endif // VNOTEX_ASCIIDOCRESOURCECONTROLLER_H
