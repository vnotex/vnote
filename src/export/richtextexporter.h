#ifndef RICHTEXTEXPORTER_H
#define RICHTEXTEXPORTER_H

#include "exportrenderer.h"

namespace vnotex {
class RichTextExporter final : public ExportRenderer {
  Q_OBJECT
public:
  using ExportRenderer::ExportRenderer;

  bool renderSource(const ExportInput &p_input, ExportFormat p_format,
                    const QString &p_outputFile) override;
  bool renderHtml(const ExportInput &p_input, const ExportHtmlRequest &p_request,
                  const QString &p_outputFile) override;
  void stop() override { m_stopped = true; }

private:
  bool render(const ExportInput &p_input, const QString &p_outputFile, bool p_markdown);

  bool m_stopped = false;
};
} // namespace vnotex

#endif // RICHTEXTEXPORTER_H
