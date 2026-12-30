#ifndef MARKDOWNEDITOR_H
#define MARKDOWNEDITOR_H

#include <functional>

#include <QHash>
#include <QPoint>
#include <QScopedPointer>

#include <vtextedit/markdownhighlighter.h>
#include <vtextedit/vmarkdowneditor.h>

#include <core/editorconfig.h>
#include <core/global.h>
#include <core/nodeidentifier.h>
#include <imagehost/imagehosttypes.h>
#include <widgets/navigationmode.h>

class QMimeData;
class QMenu;
class QTimer;
class QMouseEvent;

namespace vte {
class MarkdownEditorConfig;
}

namespace vnotex {
class PreviewHelper;
class Buffer2;
class MarkdownEditorConfig;
class MarkdownTableHelper;
class MarkdownTagCompleter;
class ImageInsertDialog;
class ImageHostController;
class ServiceLocator;

class MarkdownEditor : public vte::VMarkdownEditor {
  Q_OBJECT
public:
  struct Heading {
    Heading() = default;

    Heading(const QString &p_name, int p_level, int p_blockNumber = -1,
            const QString &p_anchor = QString(), int p_startPos = -1, int p_endPos = -1);

    QString m_name;

    int m_level = -1;

    bool m_isPlaceholder = false;

    int m_blockNumber = -1;

    QString m_anchor;

    int m_startPos = -1;

    int m_endPos = -1;
  };

  struct PlaceholderInfo {
    QString placeholderMarkdown;
    QString destFileName;
    QString title;
    QString altText;
    quint64 requestId = 0;

    // Declared size to spell once the real URL arrives. The PLACEHOLDER itself
    // is always Markdown, whatever the final form is.
    int width = 0;
    int height = 0;

    // The uploaded bytes, handed to the preview manager once the real URL is
    // known so that the in-place preview does not fetch back what we just sent.
    QByteArray data;
  };

  // Resolves the final clipboard link for the heading on 0-based line
  // @lineNumber of @text. Installed by MarkdownViewWindow2, which owns both
  // the buffer path and the native render controller. The completion callback is invoked
  // with ok == false when the heading could not be resolved.
  using HeadingLinkResolver =
      std::function<void(const QString & /*text*/, int /*lineNumber*/,
                         std::function<void(bool /*ok*/, const QString & /*link*/)>)>;

  MarkdownEditor(ServiceLocator &p_services, const MarkdownEditorConfig &p_config,
                 const QSharedPointer<vte::MarkdownEditorConfig> &p_editorConfig,
                 const QSharedPointer<vte::TextEditorParameters> &p_editorParas,
                 QWidget *p_parent = nullptr);

  virtual ~MarkdownEditor();

  void setPreviewHelper(PreviewHelper *p_helper);

  // Re-publish the code/math block data to the preview helper.
  void refreshPreviewHighlight();

  // Set Buffer2 handle for asset/attachment operations (new architecture).
  void setBuffer2(Buffer2 *p_buffer);

  // Revoke before closing a protected view; the reader remains deny-all.
  // Does not discard unsaved text when locking is subsequently cancelled.
  void revokeProtectedResources();

  // Set content path for relative link resolution.
  // Used instead of Buffer's getContentPath().
  void setContentPath(const QString &p_contentPath);

  // @p_level: [0, 6], 0 for none.
  void typeHeading(int p_level);

  void typeBold();

  void typeItalic();

  void typeStrikethrough();

  void typeMark();

  void typeUnorderedList();

  void typeOrderedList();

  void typeTodoList(bool p_checked);

  void typeCode();

  void typeCodeBlock();

  void typeMath();

  void typeMathBlock();

  void typeQuote();

  void typeLink();

  void typeImage();

  void typeTable();

  // Unaligned quick insertion; body rows exclude the header and delimiter.
  void typeTable(int p_bodyRows, int p_columns);

  const QVector<MarkdownEditor::Heading> &getHeadings() const;
  bool getHeadingsHaveSectionNumber() const;
  int getCurrentHeadingIndex() const;

  void scrollToHeading(int p_idx);

  void updateFromConfig(bool p_initialized = true);

  void setImageHostController(ImageHostController *p_controller);

  void setHeadingLinkResolver(HeadingLinkResolver p_resolver);

  // Visible source-link occurrences and realized preview widgets, in visual order.
  QVector<NavigationTarget> getNavigationTargets();

  // Static helpers for placeholder generation and replacement (testable).
  static QString generatePlaceholder(int p_token, const QString &p_fileName);
  static QString replacePlaceholder(const QString &p_content, int p_token, const QString &p_realUrl,
                                    const QString &p_title, int p_width = 0, int p_height = 0);
  static QString removePlaceholder(const QString &p_content, int p_token);

  // Sole authority for absolute-path -> markdown URL conversion. Applies the
  // prependDotInRelativeLink config, so callers outside the editor MUST route
  // through this rather than re-deriving relative-link formatting.
  QString getRelativeLink(const QString &p_path);

public slots:
  void handleHtmlToMarkdownData(quint64 p_id, TimeStamp p_timeStamp, const QString &p_text);

signals:
  void headingsChanged();

  void currentHeadingChanged();

  void htmlToMarkdownRequested(quint64 p_id, TimeStamp p_timeStamp, const QString &p_html);

  void readRequested();

  void applySnippetRequested();

  // Emitted when the editor wants to display a short status message.
  // Caller connects to status bar or equivalent.
  void statusMessageRequested(const QString &p_message);

  // Parser-cleaned Markdown destination, before resource/path resolution.
  // Shared by click, context-menu and keyboard activation.
  void openFileRequested(const QString &p_destination, bool p_fromContextMenu);

  void createdLinkInserted(const QString &p_sourceBufferId, const NodeIdentifier &p_target);

  // Web-loadable URL; protected images have already passed the resource validator.
  void imageViewRequested(const QString &p_url);

  // Emitted when an image is inserted into the buffer (new architecture).
  // Allows view windows to track inserted images for cleanup.
  void imageInserted(const QString &p_imagePath, const QString &p_urlInLink);

protected:
  bool eventFilter(QObject *p_obj, QEvent *p_event) Q_DECL_OVERRIDE;

private slots:
  void handleCanInsertFromMimeData(const QMimeData *p_source, bool *p_handled, bool *p_allowed);

  void handleInsertFromMimeData(const QMimeData *p_source, bool *p_handled);

  void handleContextMenuEvent(QContextMenuEvent *p_event, bool *p_handled,
                              QScopedPointer<QMenu> *p_menu);

  void handleMouseReleased(QMouseEvent *p_event);

  void altPaste();

  void parseToMarkdownAndPaste();
  void promoteSelectionAsAttachment();
  void addSelectionAsTodo();

  void onUploadFinished(int p_token, const ImageHostAsyncResult &p_result);

  void onProtectedLockingChanged(bool p_locking);

private:
  void showImageInsertDialog(quint64 p_requestId = 0, const QString &p_selectedText = QString());

  // @p_requestId: captured table target, or zero for ordinary source insertion.
  // @p_insertText: whether insert text into the buffer after inserting image file.
  // @p_urlInLink: store the url in link if not null.
  // @p_width/@p_height: optional declared size in pixels. 0 means unspecified;
  //   any nonzero value makes the emitted reference an HTML `<img>` instead of
  //   a Markdown link, since Markdown has no portable way to spell a size.
  bool insertImageToBufferFromLocalFile(const QString &p_title, const QString &p_altText,
                                        const QString &p_srcImagePath, bool p_insertText = true,
                                        QString *p_urlInLink = nullptr, int p_width = 0,
                                        int p_height = 0, quint64 p_requestId = 0);

  bool insertImageToBufferFromData(const QString &p_title, const QString &p_altText,
                                   const QByteArray &p_data, int p_width = 0, int p_height = 0,
                                   quint64 p_requestId = 0);

  void insertImageFromDialog(const ImageInsertDialog &p_dialog, quint64 p_requestId = 0);
  bool insertImageAsBase64(const QString &p_title, const QString &p_altText,
                           const QByteArray &p_data, int p_width = 0, int p_height = 0,
                           quint64 p_requestId = 0);

  bool insertImageLink(const QString &p_title, const QString &p_altText,
                       const QString &p_destImagePath, bool p_insertText = true,
                       QString *p_urlInLink = nullptr, int p_width = 0, int p_height = 0,
                       quint64 p_requestId = 0);
  QString formatTableImageSource(quint64 p_requestId, const QString &p_title, const QString &p_url,
                                 const QString &p_altText, int p_width = 0, int p_height = 0) const;

  // Ask for a new declared size for the image reference @p_link and apply it.
  //
  // Never regenerates an HTML tag it did not author: an existing `<img>` has its
  // `width` / `height` attributes edited IN PLACE, so `class`, `style`, `data-*`
  // and anything else the user wrote survive. Converting HTML back to Markdown
  // is gated on a verified round trip, not on a character blacklist.
  void setImageSize(const vte::md::ImageLinkInfo &p_link);
  void setTableImageSize(const vte::TableImageContext &p_context);
  QSize resolveImageSize(const vte::md::ImageLinkInfo &p_link,
                         const QSize &p_fallbackPreviewSize) const;

  // Return true if it is processed.
  bool processHtmlFromMimeData(const QMimeData *p_source);

  // Return true if it is processed.
  bool processImageFromMimeData(const QMimeData *p_source, quint64 p_tableRequestId = 0);

  // Return true if it is processed.
  bool processUrlFromMimeData(const QMimeData *p_source, quint64 p_tableRequestId = 0);

  // Return true if it is processed.
  bool processMultipleUrlsFromMimeData(const QMimeData *p_source);

  // Return true if it is processed.
  bool processRelativeImagesFromMimeData(const QMimeData *p_source);

  void insertImageFromMimeData(const QMimeData *p_source, bool p_base64,
                               quint64 p_tableRequestId = 0);

  void insertImageFromUrl(const QString &p_url, bool p_quiet, bool p_base64,
                          quint64 p_tableRequestId = 0);

  void installProtectedResourceReader();
  bool readProtectedImage(const QString &p_url, QByteArray &p_data,
                          QByteArray *p_mime = nullptr) const;
  void openLink(const QString &p_url, bool p_fromContextMenu = false);

  // Update headings outline.
  void updateHeadings(const QVector<vte::md::HeadingInfo> &p_headings, bool p_hasSectionNumber);

  int getHeadingIndexByBlockNumber(int p_blockNumber) const;

  void setupShortcuts();

  // Common constructor initialization.
  void init();

  // Route EditorConfig access to ConfigMgr2 via ServiceLocator.
  EditorConfig &getEditorConfig() const;

  void fetchImagesToLocalAndReplace(QString &p_text);

  void setupTableHelper();
  void updateTagCompletion();

  void insertTable(int p_bodyRows, int p_columns, Alignment p_alignment);

  // Return the asynchronous upload token, or -1 on failure.
  int saveToImageHost(const QByteArray &p_imageData, const QString &p_destFileName,
                      const QString &p_title, const QString &p_altText, int p_width = 0,
                      int p_height = 0, quint64 p_requestId = 0);

  void clearPendingImageUploads(bool p_tableOnly = false);

  void insertContextSensitiveMenu(QMenu *p_menu, QContextMenuEvent *p_event, QAction *p_before);

  void viewImage(const QString &p_destination);
  bool prependImageMenu(QMenu *p_menu, QAction *p_before, int p_cursorPos,
                        const QTextBlock &p_block, const QPoint &p_viewportPos);
  void handleTableImageContextMenu(QMenu *p_menu, QAction *p_before,
                                   const vte::TableImageContext &p_context);
  void
  populateImageMenuActions(QMenu *p_menu, QAction *p_before, const vte::md::ImageLinkInfo &p_link,
                           bool p_canResize, const std::function<void()> &p_resizeCallback,
                           const std::function<void()> &p_importCallback,
                           const std::function<void(QMenu *, QAction *)> &p_inPlacePreviewFallback);

  bool prependInPlacePreviewMenu(QMenu *p_menu, QAction *p_before, int p_cursorPos,
                                 const QTextBlock &p_block, const QPoint &p_viewportPos);

  bool prependLinkMenu(QMenu *p_menu, QAction *p_before, int p_cursorPos);

  // Offer a "Copy Link" action for the ATX heading on @p_block. The anchor is
  // resolved asynchronously on trigger via the installed HeadingLinkResolver.
  bool prependHeaderMenu(QMenu *p_menu, QAction *p_before, int p_cursorPos,
                         const QTextBlock &p_block);

  // Resolve the Markdown link URL at the given document cursor position.
  // Returns an empty string when there is no link at the position.
  QString resolveLinkUrlAt(int p_cursorPos) const;
  QString resolveLinkUrl(const QString &p_linkText) const;
  QRect visibleLinkRect(const QTextBlock &p_block, int p_start, int p_end) const;

  // Whether @p_filePath is the file this editor is currently editing.
  // Returns false when the editor has no buffer or @p_filePath is empty.
  bool isCurrentFile(const QString &p_filePath) const;

  static QString generateImageFileNameToInsertAs(const QString &p_title, const QString &p_suffix);

  const MarkdownEditorConfig &m_config;

  Buffer2 *m_buffer2 = nullptr;
  QScopedPointer<MarkdownTagCompleter> m_tagCompleter;
  bool m_protectedBuffer = false;
  bool m_protectedResourcesRevoked = false;
  quint64 m_protectedResourceGeneration = 0;
  QMetaObject::Connection m_protectedLockConnection;

  QVector<Heading> m_headings;
  bool m_headingsHaveSectionNumber = false;

  // TimeStamp used as sequence number to interact with Web side.
  TimeStamp m_timeStamp = 0;

  QTimer *m_headingTimer = nullptr;

  QPoint m_linkPressPosition;
  bool m_linkPressActive = false;
  bool m_linkSelectionDrag = false;

  // Managed by QObject.
  MarkdownTableHelper *m_tableHelper = nullptr;

  ImageHostController *m_imageHostController = nullptr;

  HeadingLinkResolver m_headingLinkResolver;

  QHash<int, PlaceholderInfo> m_pendingUploads;
  // Invalidates modal workflows across buffer detach/rebind and protected locking.
  quint64 m_imageInsertionGeneration = 0;

  ServiceLocator &m_services;
  QString m_contentPath;

  bool m_shouldTriggerRichPaste = false;

  bool m_richPasteAsked = false;

  bool m_plainTextPasteAsked = false;

  // Results from last "Paste with Linked Images" operation (for info dialog).
  QStringList m_lastPastedImagesCopied;
  QStringList m_lastPastedImagesSkipped;
};
} // namespace vnotex

#endif // MARKDOWNEDITOR_H
