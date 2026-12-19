#ifndef CONTENTMEDIAUTILS_H
#define CONTENTMEDIAUTILS_H

#include <QString>
#include <QStringList>

namespace vnotex {
class INotebookBackend;

// Utils to operate on the media files from a file's content.
class ContentMediaUtils {
public:
  ContentMediaUtils() = delete;

  // @p_filePath: the file path to read the content for parse.
  static void copyMediaFiles(const QString &p_filePath, INotebookBackend *p_backend,
                             const QString &p_destFilePath);

  // Copy every local image referenced by @p_content next to @p_destFilePath,
  // rewriting the note when a name collision forces a rename.
  //
  // Public so the export behaviour can be tested directly: reaching it through
  // copyMediaFiles() would drag in FileTypeHelper's singleton and the whole
  // file-type registry to prove something about image links. Same seam
  // rationale as LinkInsertUtils and ImageLinkLookup.
  static void copyMarkdownMediaFiles(const QString &p_content, const QString &p_basePath,
                                     INotebookBackend *p_backend, const QString &p_destFilePath);

  // Return an existing file only if every ancestor stays under the resource root.
  static QString resolveRelativeImageFile(const QString &p_decodedPath, const QString &p_basePath);

  // A reader can restrict image content. Empty bytes skip the image with a warning;
  // otherwise the exact bytes returned are published without reopening the source.
  using ImageReader = QByteArray (*)(const QString &p_path);

  // Copy decoded, filesystem-relative image paths without changing source references.
  // Missing/non-file and escaping paths warn and are skipped. Filesystem failures or
  // collisions (including the reserved source output itself) fail without overwriting.
  // No URL decoding is performed; callers classify source-language URLs beforehand.
  static bool copyRelativeImageFiles(const QStringList &p_decodedPaths, const QString &p_basePath,
                                     const QString &p_destFilePath,
                                     QStringList *p_warnings = nullptr,
                                     ImageReader p_reader = nullptr);
};
} // namespace vnotex

#endif // CONTENTMEDIAUTILS_H
