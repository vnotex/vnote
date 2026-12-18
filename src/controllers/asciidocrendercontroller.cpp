#include "asciidocrendercontroller.h"

#include <QtConcurrent/QtConcurrentRun>

#include <utility>

#include "documentrenderqueue.h"

#include <core/servicelocator.h>
#include <core/services/bufferservice.h>

using namespace vnotex;

namespace {
struct PreviewResult {
  vte::AsciiDocDocumentPtr document;
  vte::AsciiDocHtmlResult html;
};
} // namespace

struct AsciiDocRenderController::PreviewRequest {
  QString source;
  vte::AsciiDocHtmlOptions options;
  vte::AsciiDocDocumentPtr document;

  QFuture<PreviewResult> run(DocumentRenderCancellation p_cancellation) && {
    return QtConcurrent::run(
        [](PreviewRequest p_input, const DocumentRenderCancellation &p_cancelled) -> PreviewResult {
          if (p_cancelled->load(std::memory_order_relaxed))
            return {};
          try {
            auto &tree = p_input.document;
            if (!tree || tree->source() != p_input.source)
              tree = vte::AsciiDocDocument::parse(std::move(p_input.source));
            if (!tree || p_cancelled->load(std::memory_order_relaxed))
              return {};
            auto html = tree->renderHtml(p_input.options);
            if (p_cancelled->load(std::memory_order_relaxed))
              return {};
            return {std::move(tree), std::move(html)};
          } catch (...) {
            return {};
          }
        },
        std::move(*this), std::move(p_cancellation));
  }
};

AsciiDocRenderController::AsciiDocRenderController(ServiceLocator &p_services,
                                                   const Buffer2 &p_buffer, QObject *p_parent)
    : QObject(p_parent), m_buffers(p_services.get<BufferService>()),
      m_bufferId(p_buffer.isEncrypted() ? QString() : p_buffer.id()),
      m_bufferEpoch(m_buffers && !m_bufferId.isEmpty()
                        ? m_buffers->snapshotPublication(m_bufferId).bufferEpoch
                        : 0),
      m_preview(std::make_unique<DocumentRenderQueue<PreviewRequest>>()) {}

AsciiDocRenderController::~AsciiDocRenderController() = default;

std::optional<int> AsciiDocRenderController::bindingRevision() const {
  if (!m_buffers || m_bufferId.isEmpty())
    return {};
  // Buffer2::isValid() alone survives a close. Use the publication lifetime and
  // save-safe revision, not a read of the core buffer while a save owns it.
  const auto publication = m_buffers->snapshotPublication(m_bufferId);
  if (publication.bufferEpoch != m_bufferEpoch)
    return {};
  if (!publication.live && !m_buffers->isVirtualBuffer(m_bufferId))
    return {};
  return publication.coreRevision;
}

QString AsciiDocRenderController::render(const QString &p_source,
                                         const vte::AsciiDocHtmlOptions &p_options,
                                         const vte::AsciiDocDocumentPtr &p_document) {
  const auto revision = bindingRevision();
  if (!revision) {
    invalidate();
    return {};
  }
  m_revision = *revision;
  const auto token = m_preview->submit({p_source, p_options, p_document});
  if (m_preview->ready())
    startPreview();
  return token;
}

void AsciiDocRenderController::startPreview() {
  m_preview->start(this, [this](const QString &p_token, PreviewResult p_output) {
    if (isCurrent(p_token)) {
      emit rendered(p_token, p_output.document, p_output.html);
      return; // A slot may have destroyed us or submitted another request.
    }
    if (!m_preview->ready())
      return;
    if (bindingRevision() != m_revision) {
      invalidate();
      return;
    }
    startPreview();
  });
}

void AsciiDocRenderController::invalidate() { m_preview->invalidate(); }

bool AsciiDocRenderController::isCurrent(const QString &p_token) const {
  return m_preview->isCurrent(p_token) && bindingRevision() == m_revision;
}

QStringList AsciiDocRenderController::diagramLanguages() {
  // Match the bundled workers, not VTextEdit's generic defaults. In particular,
  // Viz.js cannot run sfdp, and TeX STEM is separate from mathjax source listings.
  static const QStringList languages = {
      QStringLiteral("mermaid"),  QStringLiteral("flow"),     QStringLiteral("flowchart"),
      QStringLiteral("wavedrom"), QStringLiteral("wave"),     QStringLiteral("graphviz"),
      QStringLiteral("dot"),      QStringLiteral("neato"),    QStringLiteral("twopi"),
      QStringLiteral("circo"),    QStringLiteral("fdp"),      QStringLiteral("patchwork"),
      QStringLiteral("osage"),    QStringLiteral("plantuml"), QStringLiteral("puml"),
      QStringLiteral("typst"),    QStringLiteral("mathjax")};
  return languages;
}
