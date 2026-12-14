#ifndef RICHTEXTVIEWWINDOWCONTROLLER_H
#define RICHTEXTVIEWWINDOWCONTROLLER_H

#include <QColor>
#include <QObject>
#include <QSharedPointer>
#include <QString>
#include <QTextCursor>
#include <QUrl>
#include <QVariant>
#include <QVector>

#include <core/fileopensettings.h>

class QTextDocument;

namespace vte {
class RichTextEditorConfig;
} // namespace vte

namespace vnotex {

class Buffer2;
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

  // Authoritative fail-closed resource loader for VRichTextEditor::setResourceLoader().
  // Accepts ONLY QTextDocument::ImageResource with scheme "vxnote://note/<relative-path>"
  // strictly contained inside p_resourceBasePath, bounded to <= 32 MiB.
  static QVariant loadImageResource(const QString &p_resourceBasePath, bool p_encrypted, int p_type,
                                    const QUrl &p_url);

  // Convenience overload bound to a Buffer2 snapshot.
  static QVariant loadImageResource(const Buffer2 &p_buffer, int p_type, const QUrl &p_url);
  // Open an internal file through BufferService (keeps service calls in Controller, not View).
  bool openInternalFile(const QString &p_filePath, const QString &p_anchor = QString(),
                        const FileOpenSettings &p_settings = {}) const;

  // Attempt to open a registered note link by durable target UUID before path fallback.
  // Returns true if the URL is registered (opened or reported statusMessage); false if
  // unregistered.
  bool openRegisteredLink(const Buffer2 &p_buffer, const QString &p_href,
                          const FileOpenSettings &p_settings = {});

  // ============ Link Resolution & Anchor Navigation ============

  static ResolvedLink resolveLink(const QString &p_href, const QString &p_resourceBasePath);

  // Resolve a "vhtml-link:<index>:<digest>" anchor to its exact [start, end) range in p_document.
  static bool navigateToLinkAnchor(const QTextDocument *p_document, const QString &p_anchor,
                                   int *p_outStart, int *p_outEnd);
  // ============ Outline Extraction & Source Editing ============

  static QVector<OutlineHeading> extractOutlineHeadings(QTextDocument *p_document,
                                                        quint64 *p_nextAnchorId = nullptr);
  static int findCurrentHeadingIndex(const QVector<OutlineHeading> &p_headings,
                                     int p_cursorBlockNumber);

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
