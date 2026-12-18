#ifndef ASCIIDOCRENDERCONTROLLER_H
#define ASCIIDOCRENDERCONTROLLER_H

#include <QObject>

#include <memory>
#include <optional>

#include <vtextedit/asciidocdocument.h>

namespace vnotex {
class Buffer2;
class BufferService;
template <typename Request> class DocumentRenderQueue;
class ServiceLocator;

// One ordinary buffer binding. Only immutable snapshots cross to the shared pool.
class AsciiDocRenderController : public QObject {
  Q_OBJECT
public:
  AsciiDocRenderController(ServiceLocator &p_services, const Buffer2 &p_buffer,
                           QObject *p_parent = nullptr);
  ~AsciiDocRenderController() override;

  // Supply a tree-backed documentReady snapshot for Edit, or omit it for direct Read.
  QString render(const QString &p_source, const vte::AsciiDocHtmlOptions &p_options,
                 const vte::AsciiDocDocumentPtr &p_document = {});
  void invalidate();
  bool isCurrent(const QString &p_token) const;

  // Preserve literal diagram bodies for the host. This does not authorize any renderer.
  static QStringList diagramLanguages();

signals:
  // A null document or null HTML signals failure; non-null empty HTML clears the reader.
  void rendered(const QString &p_token, const vte::AsciiDocDocumentPtr &p_document,
                const vte::AsciiDocHtmlResult &p_result);

private:
  struct PreviewRequest;
  std::optional<int> bindingRevision() const;
  void startPreview();

  const BufferService *m_buffers;
  const QString m_bufferId;
  const quint64 m_bufferEpoch;
  int m_revision = 0;
  std::unique_ptr<DocumentRenderQueue<PreviewRequest>> m_preview;
};

} // namespace vnotex

#endif // ASCIIDOCRENDERCONTROLLER_H
