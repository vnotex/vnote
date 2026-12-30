#ifndef RICHTEXTVIEWWINDOW_H
#define RICHTEXTVIEWWINDOW_H

#include "viewwindow2.h"

#include <QColor>
#include <QPointer>
#include <QSharedPointer>
#include <QVector>

#include <controllers/richtextviewwindowcontroller.h>

class QMimeData;
class QAction;
class QTimer;
class QToolBar;

namespace vnotex {

class EditorStatusBarBinder;
class ImageInsertDialog;
class ImageViewer;
class PresentationToolBarEffect;
class RichTextEditor;
class RichTextViewWindowController;

// Concrete ViewWindow2 subclass for RichText (.vhtml) files.
// Pure MVC View hosting RichTextEditor (vte::VRichTextEditor) and delegating
// config translation, UTF-8/resource policy, asset import, and link resolution
// to RichTextViewWindowController.
class RichTextViewWindow : public ViewWindow2 {
  Q_OBJECT
public:
  friend class TextViewWindowHelper;

  explicit RichTextViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                              QWidget *p_parent = nullptr);
  ~RichTextViewWindow() override;

  QString getLatestContent() const override;

  QSharedPointer<OutlineProvider> getOutlineProvider() const override;

  bool activateOutlineHeading(int p_index) override;

  OutlineSourceSnapshot outlineSourceSnapshot() const override;

  QSharedPointer<OutlineSourceEditReceipt> applyOutlineSourceEdit(const OutlineSourceEdit &p_edit,
                                                                  bool p_focus) override;

  bool isOutlineSourceEditBusy() const override {
    return m_applyingOutlineSourceEdit || m_applyingSectionNumbers;
  }

  bool isEncodingSupported() const override { return false; }

  bool supportsBufferReplacement() const override { return true; }

  bool save() override;

  bool aboutToClose(bool p_force) override;

  void setMode(ViewWindowMode p_mode) override;

  int getCursorPosition() const override;

  int getScrollPosition() const override;

  ViewPositionState capturePositionState() const override;

  void restorePositionState(const ViewPositionState &p_state) override;
  QJsonObject capturePersistentViewStates() const override;
  void restorePersistentViewStates(const QJsonObject &p_states) override;

  void handleNodeRetargeted(const NodeIdentifier &p_newNodeId) override;

public slots:
  void handleEditorConfigChange() override;

  void handleThemeChanged() override;

  void applySnippet(const QString &p_name) override;

  void applySnippet() override;

  void clearHighlights() override;

  void applyFileOpenSettings(const FileOpenSettings &p_settings) override;

private slots:
  void onBufferContentSynced(const QString &p_bufferId);

protected slots:
  void setModified(bool p_modified) override;

  void handleFindTextChanged(const QString &p_text, FindOptions p_options) override;

  void handleFindNext(const QStringList &p_texts, FindOptions p_options) override;

  void handleReplace(const QString &p_text, FindOptions p_options,
                     const QString &p_replaceText) override;

  void handleReplaceAll(const QString &p_text, FindOptions p_options,
                        const QString &p_replaceText) override;

  void handleFindAndReplaceWidgetClosed() override;

protected:
  ViewPositionHistory::Entry captureHistoryPosition() const override;
  bool restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) override;

  std::optional<QStringList> getAttachmentScanExcludedPaths() const override;

  void addAdditionalRightToolBarActions(QToolBar *p_toolBar) override;

  void addAdditionalViewToolBarActions(QToolBar *p_toolBar) override;

  void paintEvent(QPaintEvent *p_event) override;
  bool eventFilter(QObject *p_watched, QEvent *p_event) override;

  void syncEditorFromBuffer() override;
  void releaseBufferResources() override;

  void applyReadableWidth() override;

  void handlePrint() override;

  void scrollUp() override;

  void scrollDown() override;

  void zoom(bool p_zoomIn) override;

  void resetZoom() override;

  QPoint getFloatingWidgetPosition() override;

  QString selectedText() const override;

  void
  fetchWordCountInfo(const std::function<void(const WordCountInfo &)> &p_callback) const override;

private:
  void setupUI();
  void setupToolBar();
  void setupOutlineProvider();
  void clearOutlineAnchors();
  void scheduleSectionNumbers();
  void applySectionNumbers(bool p_joinPrevious = false);
  void addHeadingLinkAction(QContextMenuEvent *p_event, QMenu *p_menu);
  void addPastePlainTextAction(QMenu *p_menu);
  void pastePlainText(quint64 p_epoch);
  void showImage(const QImage &p_image, const QString &p_src = QString());
  void closeImage();
  void updateOutline();
  void updateCurrentOutlineHeading();
  bool navigateToOutlineHeading(int p_index, bool p_focus);
  bool navigateToAnchor(const QString &p_anchor);
  bool outlineSourceWriterCurrent() const;
  void invalidateOutlineSourceHistory();
  void reconcileOutlineSourceEdit();
  bool replayOutlineSourceEdit(const QSharedPointer<OutlineSourceEditReceipt> &p_receipt,
                               bool p_undo, const QString &p_bufferId, quint64 p_bufferGeneration,
                               quint64 p_historyEpoch);
  void connectEditorSignals();
  void updateEditorFromConfig();
  void rebindResourceLoader();
  bool canFormatText() const;
  void syncToolBarState();
  void handleFonts();
  void handleTypeLink();
  void handleTypeImage();
  enum class MimeOrigin { Clipboard, Drop };
  enum class MimeInsertionResult { NotHandled, Inserted, Cancelled };

  RichTextViewWindowController::InsertionIdentity captureInsertionIdentity() const;
  bool isOperationCurrent(const RichTextViewWindowController::InsertionIdentity &p_op) const;
  void insertLinkAtCursor(const QString &p_url, const QString &p_text);
  void addPromoteAttachmentAction(QMenu *p_menu);
  void promoteSelectionAsAttachment();
  void addSelectionAsTodo();
  bool openLinkInsertDialog(const QString &p_title, const QString &p_initialText,
                            const QString &p_initialUrl, bool p_allowRelativeBaseDir,
                            bool p_editExistingLink,
                            const RichTextViewWindowController::InsertionIdentity &p_op,
                            bool p_initialTextAutoGenerated = false);
  bool insertImageFromDialog(const ImageInsertDialog &p_dialog,
                             const RichTextViewWindowController::InsertionIdentity &p_op);
  bool insertImageFromPixels(const QImage &p_image, bool p_base64,
                             const RichTextViewWindowController::InsertionIdentity &p_op);
  bool insertImageFromUrl(const QString &p_url, bool p_quiet, bool p_base64,
                          const RichTextViewWindowController::InsertionIdentity &p_op);
  void handleCanInsertFromMimeData(const QMimeData *p_source, bool *p_handled, bool *p_allowed);
  void handleInsertFromMimeData(const QMimeData *p_source, bool *p_handled);
  MimeInsertionResult handleMimeInsertion(const RichTextViewWindowController::MimeSnapshot &p_snap,
                                          MimeOrigin p_origin);
  bool handleHtmlImageMime(const RichTextViewWindowController::MimeSnapshot &p_snap,
                           const QString &p_imgSrc, bool p_hasPixels, MimeOrigin p_origin,
                           const RichTextViewWindowController::InsertionIdentity &p_op);
  bool handleImagePixelsMime(const RichTextViewWindowController::MimeSnapshot &p_snap,
                             MimeOrigin p_origin,
                             const RichTextViewWindowController::InsertionIdentity &p_op);
  bool handleSingleUrlMime(const RichTextViewWindowController::MimeSnapshot &p_snap,
                           const QUrl &p_url, MimeOrigin p_origin,
                           const RichTextViewWindowController::InsertionIdentity &p_op);
  bool handleMultipleUrlsMime(const QList<QUrl> &p_urls, MimeOrigin p_origin,
                              const RichTextViewWindowController::InsertionIdentity &p_op);
  void handleInsertTable(int p_bodyRows, int p_columns);
  void handleInsertTableDialog();
  void handleLinkActivated(const QString &p_href, bool p_fromContextMenu = false);
  bool canMutateForEpoch(quint64 p_epoch) const;
  int getEditorMaxContentWidth() const;

  RichTextViewWindowController *m_controller = nullptr;
  RichTextEditor *m_editor = nullptr;
  EditorStatusBarBinder *m_statusBinder = nullptr;
  QPointer<ImageViewer> m_imageViewer;
  QSharedPointer<OutlineProvider> m_outlineProvider;
  QVector<RichTextViewWindowController::OutlineHeading> m_outlineHeadings;
  QTimer *m_outlineTimer = nullptr;
  QTimer *m_sectionNumberTimer = nullptr;
  bool m_applyingSectionNumbers = false;
  bool m_sectionNumbersUndone = false;
  QString m_sectionNumberPattern;
  bool m_detectHeading1 = false;
  // Distinct high-bit range so outline anchor IDs never collide with BlockFloatingWidgetMgr IDs.
  quint64 m_nextOutlineAnchorId = (quint64(1) << 62) + 1;
  quint64 m_outlineContentGeneration = 0;
  quint64 m_outlinePublishedGeneration = 0;
  int m_outlinePublishedRevision = -1;
  quint64 m_outlineHistoryEpoch = 0;
  bool m_applyingOutlineSourceEdit = false;
  QSharedPointer<OutlineSourceEditReceipt> m_pendingOutlineSourceEdit;

  QAction *m_headingAction = nullptr;
  QVector<QAction *> m_headingLevelActions;
  QAction *m_fontsAction = nullptr;
  QAction *m_boldAction = nullptr;
  QAction *m_italicAction = nullptr;
  QAction *m_underlineAction = nullptr;
  QAction *m_strikeAction = nullptr;
  QAction *m_markAction = nullptr;
  QAction *m_textColorAction = nullptr;
  QAction *m_backgroundColorAction = nullptr;
  QAction *m_clearFormattingAction = nullptr;
  quint64 m_colorMenuEpoch = 0;
  QAction *m_unorderedListAction = nullptr;
  QAction *m_orderedListAction = nullptr;
  QAction *m_taskListAction = nullptr;
  QAction *m_checkedTaskListAction = nullptr;
  QAction *m_codeAction = nullptr;
  QAction *m_codeBlockAction = nullptr;
  QAction *m_quoteAction = nullptr;
  QAction *m_linkAction = nullptr;
  QAction *m_imageAction = nullptr;
  QAction *m_tableAction = nullptr;
  QAction *m_horizontalRuleAction = nullptr;

  QAction *m_presentationAction = nullptr;
  PresentationToolBarEffect *m_presentationEffect = nullptr;
  QColor m_presentationBackground;

  bool m_propagateEditorToBuffer = false;
  bool m_sourceAvailable = false;

  // Monotonic epoch incremented on buffer load/replacement AND node retargeting
  // so modal dialogs detect rename/move/reload before mutating or committing assets.
  bool m_mimeInsertionActive = false;
  bool m_nativeInternalDrop = false;
  quint64 m_operationEpoch = 0;
};

} // namespace vnotex

#endif // RICHTEXTVIEWWINDOW_H
