#ifndef RICHTEXTVIEWWINDOWCONTROLLER_H
#define RICHTEXTVIEWWINDOWCONTROLLER_H

#include <QColor>
#include <QImage>
#include <QList>
#include <QObject>
#include <QSharedPointer>
#include <QString>
#include <QTextCursor>
#include <QUrl>
#include <QVariant>
#include <QVector>

#include <core/fileopensettings.h>
#include <core/nodeidentifier.h>
#include <core/services/buffer2.h>

class QTextDocument;

namespace vte {
class RichTextEditorConfig;
} // namespace vte

namespace vnotex {

class EditorConfig;
class NoteLinkController;
class RichTextEditorConfig;
class ServiceLocator;
struct FileOpenSettings;
// MVC Controller for RichTextViewWindow (QObject only, zero QWidget dependencies).
// Owns:
// - Config revision tracking and vte::RichTextEditorConfig translation.
// - Buffer state preparation, UTF-8 encoding enforcement, and encrypted-note refusal.
// - Session zoom delta persistence.
// - Image asset import/rollback via Buffer2.
// - Authoritative fail-closed image resource loading (containment + bounded decode).
// - Link target classification (relative/internal vs external).
class RichTextViewWindowController : public QObject {
  Q_OBJECT
public:
  explicit RichTextViewWindowController(ServiceLocator &p_services, QObject *p_parent = nullptr);

  struct BufferState {
    QString html;
    bool readOnly = false;
    bool modified = false;
    bool valid = false;
    bool encrypted = false;
    int revision = 0;
  };

  struct EditorConfigSnapshot {
    int zoomDelta = 0;
    QString shortcutLeaderKey;
  };

  enum class LinkAction {
    Ignore,
    ScrollToAnchor,
    OpenInternalFile,
    OpenExternalUrl,
  };

  struct ResolvedLink {
    LinkAction action = LinkAction::Ignore;
    QString targetPath; // Absolute path for OpenInternalFile
    QString fragment;   // Decoded fragment for ScrollToAnchor / OpenInternalFile
    QUrl externalUrl;   // Valid URL for OpenExternalUrl
  };

  struct OutlineHeading {
    QString name;
    int level = 1; // 1..6
    int blockNumber = -1;
    int startPos = -1;
    int endPos = -1;
    bool inRootFrame = true;
    // Deletion-aware identity attached to the heading QTextBlock's TextBlockData.
    // Destroyed automatically by Qt when the block is deleted or merged into its predecessor.
    quint64 anchorId = 0;
  };

  struct RichTextHeadingEditResult {
    bool changed = false;
    int cursorPosition = -1;
    int cursorAnchor = -1;
    int selectionStart = -1;
    int selectionEnd = -1;
    // Updated start positions in input heading order, with inserted heading appended for Insert.
    QVector<int> headingPositions;
  };

  // Snapshot of QMimeData captured synchronously before any modal dialog or event-pumping call.
  struct MimeSnapshot {
    QList<QUrl> urls;
    QImage image;
    bool hasImage = false;
    QString html;
    bool hasHtml = false;
    QString text;
    bool hasText = false;
  };

  enum class MimeKind {
    NotHandled,
    HtmlImage,
    ImagePixels,
    SingleUrl,
    MultipleUrls,
  };

  struct MimeClassification {
    MimeKind kind = MimeKind::NotHandled;
    QString htmlImageSrc;
    bool hasImagePixels = false;
    QList<QUrl> urls;
  };

  // Original buffer/note identity captured before entering nested event loops or batch work.
  struct InsertionIdentity {
    quint64 epoch = 0;
    QString bufferId;
    NodeIdentifier nodeId;
    QString resolvedPath;
    QString resourceBasePath;
    QString attachmentsFolder;
    Buffer2 bufferSnapshot;
  };

  // ============ Config Revision Tracking ============

  bool checkAndUpdateConfigRevision();

  // ============ Config Building ============

  static QSharedPointer<vte::RichTextEditorConfig> buildRichTextEditorConfigFromContent(
      const EditorConfig &p_editorConfig, const RichTextEditorConfig &p_richTextConfig,
      const QString &p_themeContent, const QString &p_syntaxTheme = QString(),
      int p_maxContentWidth = 0);
  EditorConfigSnapshot currentEditorConfig() const;

  // ============ Buffer State & UTF-8 Enforcement ============

  // Prepare buffer state for the view. Normalizes non-UTF-8 encoding overrides back
  // to UTF-8 so saved bytes always match <meta charset="utf-8">.
  // Encrypted buffers are explicitly rejected (valid = false, encrypted = true).
  static BufferState prepareBufferState(Buffer2 &p_buffer);

  // ============ Zoom ============

  int persistZoomDelta(int p_delta);

  // ============ Image Assets & Resource Loading ============

  // Copy local image file into buffer's assets folder. Returns relative asset path or empty on
  // error.
  static QString importImageFile(Buffer2 &p_buffer, const QString &p_sourcePath,
                                 QString *p_error = nullptr);

  // Store raw image bytes into buffer's assets folder. Returns relative asset path or empty on
  // error.
  static QString importImageData(Buffer2 &p_buffer, const QByteArray &p_data,
                                 const QString &p_suggestedName, QString *p_error = nullptr);

  // Roll back a previously imported asset by its original relative path.

  // Build a validated passive raster data URI (base64) for embedded image insertion.
  // Rejects SVG/SVGZ and oversized/invalid payloads.
  static QString buildImageDataUri(const QByteArray &p_data, QString *p_error = nullptr);
  static QString buildImageDataUriFromFile(const QString &p_sourcePath, QString *p_error = nullptr);
  static bool rollbackImportedAsset(Buffer2 &p_buffer, const QString &p_relativePath);

  // Read and validate passive raster image bytes from a local file, data:image/ URL, or
  // http(s) URL (bounded to <= 32 MiB and <= 16384x16384; SVG/SVGZ rejected).
  // Note: http(s) downloads use NetworkAccess::request(), which pumps events and buffers the
  // transport response before this function enforces the 32 MiB passive-raster limit.
  static bool readImageData(const QString &p_source, QByteArray &p_outBytes,
                            QByteArray *p_outFormat = nullptr, QString *p_error = nullptr);

  // Identity-checked rollback: deletes an asset only when the live buffer handle still matches
  // p_id's original node/path/resourceBasePath and is writable.
  static bool rollbackAssetIfCurrent(ServiceLocator *p_services, const InsertionIdentity &p_id,
                                     const QString &p_relativePath);

  // Import a local file as a note attachment; returns the attachment filename (and optional
  // absolute path in p_outAbsPath) or empty on error.
  static QString importAttachment(Buffer2 &p_buffer, const QString &p_sourcePath,
                                  QString *p_outAbsPath = nullptr, QString *p_error = nullptr);

  // Identity-checked attachment rollback: deletes only when the live buffer handle still matches
  // p_id's original node/path/attachmentsFolder and is writable.
  static bool rollbackAttachmentIfCurrent(ServiceLocator *p_services, const InsertionIdentity &p_id,
                                          const QString &p_filename);

  // Compute an encoded forward-slash relative link from p_resourceBasePath to p_targetPath.
  static QString getRelativeLink(const QString &p_resourceBasePath, const QString &p_targetPath);

  // Whether p_filePath refers to the same on-disk file as p_buffer.
  static bool isCurrentFile(const Buffer2 &p_buffer, const QString &p_filePath);

  // Return the single <img src="..."> URL if p_html contains exclusively one <img> element with
  // no surrounding text or other content elements; otherwise empty string.
  static QString extractSingleImageFromHtml(const QString &p_html);

  // Shared MIME classification for both drag/drop acceptance and paste/drop dispatch.
  // Preserves general HTML (formatted hyperlinks, mixed text+images, multiple images) as
  // MimeKind::NotHandled so native QTextEdit rich paste/drop stays intact.
  static MimeClassification classifyMimeData(const MimeSnapshot &p_snapshot);

  // Authoritative fail-closed resource loader for VRichTextEditor::setResourceLoader().
  // Accepts ONLY QTextDocument::ImageResource with scheme "vxnote://note/<relative-path>"
  // strictly contained inside p_resourceBasePath, bounded to <= 32 MiB.
  static QVariant loadImageResource(const QString &p_resourceBasePath, bool p_encrypted, int p_type,
                                    const QUrl &p_url);

  // Convenience overload bound to a Buffer2 snapshot.
  static QVariant loadImageResource(const Buffer2 &p_buffer, int p_type, const QUrl &p_url);

  // Authoritative fail-closed raw image byte loader for animated overlay viewing.
  // Accepts passive raster data:image/ URIs or note-relative paths strictly contained
  // inside p_resourceBasePath (<= 32 MiB, <= 16384x16384, no SVG/SVGZ).
  static bool loadImageResourceBytes(const QString &p_resourceBasePath, bool p_encrypted,
                                     const QString &p_src, QByteArray &p_outBytes);
  static bool loadImageResourceBytes(const Buffer2 &p_buffer, const QString &p_src,
                                     QByteArray &p_outBytes);

  // Convert a raw Buffer2::insertAsset/insertAssetRaw return value into the note-relative image
  // URL to store in <img src="..."> (handles subfolder notes whose insertAssetRaw returns a
  // notebook-root-relative path such as "sub/vx_assets/<uuid>/file.png").
  static QString assetUrlForBuffer(const Buffer2 &p_buffer, const QString &p_assetRelPath);
  bool openInternalFile(const QString &p_filePath, const QString &p_anchor = QString(),
                        const FileOpenSettings &p_settings = {}) const;

  // Attempt to open a registered note link by durable target UUID before path fallback.
  // Returns true if the URL is registered (opened or reported statusMessage); false if
  // unregistered.
  bool openRegisteredLink(const Buffer2 &p_buffer, const QString &p_href,
                          const FileOpenSettings &p_settings = {});

  // ============ Link Resolution & Anchor Navigation ============

  static ResolvedLink resolveLink(const QString &p_href, const QString &p_resourceBasePath);

  // Format the full address shown in the status bar when hovering a link.
  // Resolves relative note/file links against p_resourceBasePath to a full file URL (preserving
  // any #fragment), keeps external URLs and in-document #anchors intact, and returns empty for
  // empty input.
  static QString formatLinkHoverText(const QString &p_href, const QString &p_resourceBasePath);

  // Resolve a "vhtml-link:<index>:<digest>" anchor to its exact [start, end) range in p_document.
  static bool navigateToLinkAnchor(const QTextDocument *p_document, const QString &p_anchor,
                                   int *p_outStart, int *p_outEnd);
  // ============ Outline Extraction & Source Editing ============

  static QVector<OutlineHeading> extractOutlineHeadings(QTextDocument *p_document,
                                                        quint64 *p_nextAnchorId = nullptr);
  static int findCurrentHeadingIndex(const QVector<OutlineHeading> &p_headings,
                                     int p_cursorBlockNumber);

  // Apply only to a current extraction of this document. Join an outline command when requested.
  static bool numberHeadings(QTextDocument *p_document, const QVector<OutlineHeading> &p_headings,
                             const EditorConfig &p_config, bool p_joinPrevious);
  static bool headingsHaveSectionNumbers(const QVector<OutlineHeading> &p_headings,
                                         bool p_detectHeading1);

  static RichTextHeadingEditResult
  renameOutlineHeading(QTextDocument *p_document, const QVector<OutlineHeading> &p_headings,
                       int p_headingIndex, const QString &p_topic, int p_cursorPosition,
                       int p_cursorAnchor, int p_selectionStart = -1, int p_selectionEnd = -1);

  static RichTextHeadingEditResult
  insertOutlineHeading(QTextDocument *p_document, const QVector<OutlineHeading> &p_headings,
                       int p_beforeHeadingIndex, int p_parentHeadingIndex, int p_level,
                       const QString &p_topic, int p_cursorPosition, int p_cursorAnchor,
                       int p_selectionStart = -1, int p_selectionEnd = -1);

  static RichTextHeadingEditResult
  moveOutlineHeadingSection(QTextDocument *p_document, const QVector<OutlineHeading> &p_headings,
                            int p_sourceHeadingIndex, int p_beforeHeadingIndex, int p_targetLevel,
                            int p_cursorPosition, int p_cursorAnchor, int p_selectionStart = -1,
                            int p_selectionEnd = -1);

signals:
  void statusMessage(const QString &p_message);

private:
  ServiceLocator &m_services;
  NoteLinkController *m_noteLinkController = nullptr;
  int m_editorConfigRevision = 0;
  int m_richTextEditorConfigRevision = 0;
  int m_richTextZoomDelta = 0;
};

} // namespace vnotex

#endif // RICHTEXTVIEWWINDOWCONTROLLER_H
