#ifndef FILEOUTLINEEXTRACTOR_H
#define FILEOUTLINEEXTRACTOR_H

#include <QByteArray>
#include <QString>
#include <QVector>

namespace vnotex {

class FileTypeCoreService;

struct FileOutlineItem {
  QString title;
  QString anchor; // Decoded fragment without leading '#'.
  int level = 1;

  bool operator==(const FileOutlineItem &p_other) const {
    return title == p_other.title && anchor == p_other.anchor && level == p_other.level;
  }
};

// Stateless, worker-safe outline extractor for Markdown and MindMap documents,
// plus format detection and shared Typst heading-to-anchor conversion.
class FileOutlineExtractor {
public:
  enum class Format { Unsupported, Markdown, MindMap, Typst };

  static constexpr qint64 kMaxFileSizeBytes = 16 * 1024 * 1024;

  FileOutlineExtractor() = delete;

  // Detect outline format from explicit editor type (for open/memory-backed buffers)
  // or from file path via FileTypeCoreService (with suffix fallback when unavailable).
  static Format detectFormat(const QString &p_filePath,
                             const FileTypeCoreService *p_fileTypeSvc = nullptr,
                             const QString &p_editorType = QString());

  static Format formatFromTypeName(const QString &p_typeName);

  // Extract outline from UTF-8 bytes for synchronous/worker-safe formats (Markdown, MindMap).
  // Typst requires asynchronous evaluated compilation via vte::TypstCompiler::compileHeadings().
  static QVector<FileOutlineItem> extractFromBytes(Format p_format, const QByteArray &p_utf8,
                                                   QString *p_error = nullptr);

  // Read file (enforcing kMaxFileSizeBytes) and extract outline for Markdown or MindMap.
  static QVector<FileOutlineItem> extractFromFile(const QString &p_filePath, Format p_format,
                                                  QString *p_error = nullptr);
};

} // namespace vnotex

#endif // FILEOUTLINEEXTRACTOR_H
