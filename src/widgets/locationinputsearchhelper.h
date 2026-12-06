#ifndef LOCATIONINPUTSEARCHHELPER_H
#define LOCATIONINPUTSEARCHHELPER_H

#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

namespace vnotex {

struct LocationInputNotebook {
  QString id;
  QString name;
};

struct LocationInputParsedQuery {
  enum class Mode {
    Usage,            // Empty / whitespace-only
    PassThrough,      // Direct path, relative path, anchor, or URL scheme — no candidate search
    NotebookSelect,   // Starts with '@', no resolved notebook yet (e.g. "@", "@abc")
    AttachmentSearch, // Starts with '!', search/create attachment for current note
    NodeSearch // Search files/folders in target notebook (default or "@<notebook> <keyword>")
  };

  Mode mode = Mode::PassThrough;
  QString notebookFilter; // Mode::NotebookSelect: text after '@'
  QString notebookId;     // Mode::NodeSearch: resolved notebook ID (empty => default/current)
  QString notebookName;   // Mode::NodeSearch: resolved notebook display name when '@' was used
  QString keyword;        // Mode::NodeSearch / Mode::AttachmentSearch: search keyword
};

class LocationInputSearchHelper {
public:
  LocationInputSearchHelper() = delete;

  static bool isDirectLocation(const QString &p_text);

  static LocationInputParsedQuery parse(const QString &p_text,
                                        const QVector<LocationInputNotebook> &p_notebooks,
                                        const QString &p_pinnedNotebookId = QString(),
                                        const QString &p_pinnedNotebookName = QString());

  static QVector<LocationInputNotebook>
  filterNotebooks(const QVector<LocationInputNotebook> &p_notebooks, const QString &p_filter);

  static QStringList filterAttachments(const QStringList &p_attachments, const QString &p_filter);

  static bool isValidAttachmentFileName(const QString &p_name);

  static QString normalizeAndValidateNotePath(const QString &p_rawPath,
                                              QString *p_parentFolderPath = nullptr,
                                              QString *p_fileName = nullptr);

  static QString normalizeAndValidateFolderPrefix(const QString &p_rawPath);

  static QString buildFileSearchQueryJson(const QString &p_keyword, bool p_includeFiles,
                                          bool p_includeFolders, int p_maxResults = 50);

  static QString toRelativeLinkUrl(const QUrl &p_localFileUrl, const QString &p_baseDir,
                                   bool p_prependDot);
};

} // namespace vnotex

#endif // LOCATIONINPUTSEARCHHELPER_H
