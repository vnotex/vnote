#ifndef NOTELINKEXTRACTORS_H
#define NOTELINKEXTRACTORS_H

#include <QByteArray>
#include <QString>
#include <QVector>

#include <cstddef>
#include <limits>

#include <vxcore/vxcore_types.h>

namespace vnotex {

class NotebookCoreService;

struct ExtractedNoteLink {
  QString m_url;
  size_t m_sourceStart = std::numeric_limits<size_t>::max();
  size_t m_sourceEnd = std::numeric_limits<size_t>::max();
  size_t m_destinationStart = std::numeric_limits<size_t>::max();
  size_t m_destinationEnd = std::numeric_limits<size_t>::max();
  int m_lineNumber = 0;
  bool m_isImage = false;
  bool m_isReference = false;
  QString m_nodeId;
  QString m_context;
};

// Stateless, thread-safe extractor interface for non-Markdown file types.
class INoteLinkExtractor {
public:
  virtual ~INoteLinkExtractor() = default;

  virtual QString fileTypeName() const = 0;
  virtual VxCoreError extract(const QByteArray &p_utf8,
                              QVector<ExtractedNoteLink> &p_outLinks) const = 0;
};

// Registers application-level format link extractors (MindMap via m3, Typst via VTextEdit,
// TODO via TodoDocument + vxcore Markdown parser) onto the vxcore context without coupling
// core_services or vxcore to those format libraries.
void registerNoteLinkExtractors(NotebookCoreService &p_notebooks);

} // namespace vnotex

#endif // NOTELINKEXTRACTORS_H
