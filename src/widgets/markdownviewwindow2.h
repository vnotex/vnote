#ifndef MARKDOWNVIEWWINDOW2_H
#define MARKDOWNVIEWWINDOW2_H

#include "markdownimagetracker.h"
#include "viewwindow2.h"

#include <QColor>
#include <QList>
#include <QPointer>
#include <QScopedPointer>
#include <QSharedPointer>
#include <QVector>

#include <optional>

#include <controllers/legacyimagemigrationcontroller.h>
#include <core/fileopensettings.h>
#include <core/markdowneditorconfig.h>

#include "outlineprovider.h"

class QNetworkAccessManager;
class QNetworkReply;
class QSplitter;
class QTimer;
class QPrinter;
class QAction;
class QMenu;

namespace vte {
class MarkdownDocument;
}

namespace vnotex {
class MarkdownComments;
class MarkdownEditor;
class ImageViewer;
class MarkdownViewer;
class WebViewer;
class MarkdownViewerAdapter;
class OutlineProvider;
class PreviewHelper;
class MarkdownEditorController;
class MarkdownViewWindowController;
class MarkdownWebJobController;
class MarkdownRenderController;
struct MarkdownHtmlOptions;
class MarkdownWebJobHost;
class ImageHostController;
class EditorStatusBarBinder;
class LegacyImageMigrationBar;
class PresentationToolBarEffect;
class NoteLinkController;
struct NoteLinkRepairPlan;

// Concrete ViewWindow2 subclass for Markdown files.
// Supports dual-mode (Edit/Read) with lazy-initialized editor and viewer,
// mode switching with position sync, debounced editor-to-viewer preview,
// and a full formatting toolbar.
//
// Uses ServiceLocator + Buffer2 (new architecture).
class MarkdownViewWindow2 : public ViewWindow2 {
  Q_OBJECT
public:
  friend class TextViewWindowHelper;
  friend class MarkdownComments;
  friend class MarkdownViewerPool;

  explicit MarkdownViewWindow2(ServiceLocator &p_services, const Buffer2 &p_buffer,
                               QWidget *p_parent = nullptr,
                               ViewWindowMode p_initialMode = ViewWindowMode::Read);

  ~MarkdownViewWindow2();

  QString getLatestContent() const Q_DECL_OVERRIDE;

  bool isEncodingSupported() const Q_DECL_OVERRIDE { return true; }

  bool supportsBufferReplacement() const override { return true; }

  void setMode(ViewWindowMode p_mode) Q_DECL_OVERRIDE;

  bool navigateToSourcePosition(const SourcePosition &p_position) override;

  void setVisible(bool p_visible) override;

  void fetchNavigationTargets(NavigationTargetsCallback p_callback) override;

  int getCursorPosition() const Q_DECL_OVERRIDE;

  int getScrollPosition() const Q_DECL_OVERRIDE;

  ViewPositionState capturePositionState() const override;

  void restorePositionState(const ViewPositionState &p_state) override;

  QJsonObject capturePersistentViewStates() const override;
  void restorePersistentViewStates(const QJsonObject &p_states) override;

  QSharedPointer<OutlineProvider> getOutlineProvider() const Q_DECL_OVERRIDE;

  bool isCommentsSupported() const override;
  QSharedPointer<CommentProvider> getCommentProvider() const override;
  void handleNodeRetargeted(const NodeIdentifier &p_newNodeId) override;

  OutlineSourceSnapshot outlineSourceSnapshot() const override;
  QSharedPointer<OutlineSourceEditReceipt> applyOutlineSourceEdit(const OutlineSourceEdit &p_edit,
                                                                  bool p_focus) override;
  bool isOutlineSourceEditBusy() const override;

public slots:
  void handleEditorConfigChange() Q_DECL_OVERRIDE;

  void applySnippet(const QString &p_name) Q_DECL_OVERRIDE;

  void applySnippet() Q_DECL_OVERRIDE;

  void clearHighlights() Q_DECL_OVERRIDE;

  void applyFileOpenSettings(const FileOpenSettings &p_settings) override;

protected slots:
  void setModified(bool p_modified) Q_DECL_OVERRIDE;

  void handleFindTextChanged(const QString &p_text, FindOptions p_options) Q_DECL_OVERRIDE;

  void handleFindNext(const QStringList &p_texts, FindOptions p_options) Q_DECL_OVERRIDE;

  void handleReplace(const QString &p_text, FindOptions p_options,
                     const QString &p_replaceText) Q_DECL_OVERRIDE;

  void handleReplaceAll(const QString &p_text, FindOptions p_options,
                        const QString &p_replaceText) Q_DECL_OVERRIDE;

  void handleFindAndReplaceWidgetClosed() Q_DECL_OVERRIDE;

  void handleFindAndReplaceWidgetOpened() Q_DECL_OVERRIDE;

  void onNativeProtectedLockingChanged(bool p_locking);

protected:
  std::optional<QStringList> getAttachmentScanExcludedPaths() const override;

  void handleThemeChanged() override;

  void addAdditionalRightToolBarActions(QToolBar *p_toolBar) Q_DECL_OVERRIDE;

  void addAdditionalViewToolBarActions(QToolBar *p_toolBar) override;

  void paintEvent(QPaintEvent *p_event) override;

  void showEvent(QShowEvent *p_event) override;

  void addAdditionalMenuActions(QMenu *p_menu) Q_DECL_OVERRIDE;

  void syncEditorFromBuffer() Q_DECL_OVERRIDE;

  BufferCleanup prepareBufferCleanup(bool p_force, bool p_discard) override;

  void releaseBufferResources() override;

  void bindBufferResources() override;

  void handlePrint() Q_DECL_OVERRIDE;

  // Print the current mode's document, including to a caller-supplied PDF printer.
  void printDocument(const QSharedPointer<QPrinter> &p_printer);

  bool aboutToClose(bool p_force) Q_DECL_OVERRIDE;

  bool eventFilter(QObject *p_obj, QEvent *p_event) Q_DECL_OVERRIDE;

  void scrollUp() Q_DECL_OVERRIDE;

  void scrollDown() Q_DECL_OVERRIDE;

  void zoom(bool p_zoomIn) Q_DECL_OVERRIDE;

  void resetZoom() Q_DECL_OVERRIDE;

  QString selectedText() const Q_DECL_OVERRIDE;

  QPoint getFloatingWidgetPosition() Q_DECL_OVERRIDE;

  void applyReadableWidth() Q_DECL_OVERRIDE;
  ViewPositionHistory::Entry captureHistoryPosition() const override;
  bool restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) override;

private:
  void confirmMarkdownEditorConcealment();

  void setupUI();

  void setupToolBar();

  void setupTextEditor();

protected:
  bool setupViewer();
  void initializeViewerPage();

private:
  void connectViewerSignals();

  void retireReader();
  void handleViewerReady();

  void bindWarmViewerToBuffer();

  MarkdownHtmlOptions nativeRenderOptions() const;
  void updateNativeDocumentRetention();
  void invalidateNativeRender(bool p_suspend = false);
  void requestNativeRender(const QString &p_text, int p_lineNumber = -1);
  void requestEditorNativeRender(int p_lineNumber = -1);
  void renderNativeDocument(const QSharedPointer<const vte::MarkdownDocument> &p_document);
  bool nativeRenderSourceIsCurrent() const;
  bool pendingSourcePositionIsCurrent() const;
  bool readerDocumentCurrent() const;
  bool reuseReaderForBuffer(const QString &p_content, int p_revision);
  bool canCaptureReadPosition() const;
  void applyPendingPersistentLine();

  void updateJobRenderContext();

  void invalidateWebJobs(bool p_suspend = false);

  bool canSuspendReader() const;
  bool canEvictForCapacity() const;
  void scheduleReaderTrim();
  void stopInactiveReaderTimer();
  void updateInactiveReaderTimer(bool p_restart = false, bool p_recent = false);
  void resetPrinter();

  void unloadInactiveReader();

  bool resumeInactiveReader();

  void refreshEditorWebJobs();

  bool reloadProtectedViewer();

  void requestImageView(const QString &p_url, const QString &p_background = QString(),
                        bool p_fromReader = false);
  void showImageOverlayData(const QByteArray &p_data, const QByteArray &p_format,
                            const QColor &p_background);
  void updateImageOverlayGeometry();
  void closeImageOverlay(bool p_restoreFocus = false);

  void setPresentationMode(bool p_on);

  void requestPresentationWhenReady();

  void handlePresentationStateChanged(bool p_active, const QString &p_error);

  void updatePresentationUi();

  void setDebugVisible(bool p_visible);

  void releaseProtectedView();

  void updateSectionNumberOptions();
  void updateEditSectionNumberOptions(bool p_activate);
  void removeSessionHeadingSectionNumbers();

  void setupPreviewHelper();

  void setupOutlineProvider();

  bool outlineSourceWriterCurrent() const;
  void publishSourceOutline();
  void publishReaderOutline();
  void reconcileOutlineSourceEdit();
  void invalidateOutlineSourceHistory();
  bool replayOutlineSourceEdit(const QSharedPointer<OutlineSourceEditReceipt> &p_receipt,
                               bool p_undo, const QString &p_bufferId, quint64 p_bufferGeneration,
                               quint64 p_historyEpoch);

  void connectEditorSignals();

  template <class T> QSharedPointer<Outline> headingsToOutline(const QVector<T> &p_headings);

  void focusEditor();

  void setModeInternal(ViewWindowMode p_mode, bool p_syncBuffer);

  void syncTextEditorFromBuffer(bool p_syncPositionFromReadMode);

  void syncViewerFromBuffer(bool p_syncPositionFromEditMode);

  void syncEditorContentsToPreview();

  void syncEditorPositionToPreview();

  void updateEditorFromConfig();

  void updatePreviewHelperFromConfig(const MarkdownEditorConfig &p_mdConfig);

  void updateWebViewerConfig();

  void setEditViewMode(MarkdownEditorConfig::EditViewMode p_mode);
  void tryDistributePendingSplitter();

  void handleTypeAction(int p_action) Q_DECL_OVERRIDE;

  void fetchWordCountInfo(const std::function<void(const WordCountInfo &)> &p_callback) const
      Q_DECL_OVERRIDE;

  MarkdownViewerAdapter *adapter() const;

  void onPrintFinished(bool p_succeeded);

  int getEditLineNumber() const;

  int getReadLineNumber() const;

  bool isReadMode() const;

  void finalizeBufferImages();

  // Legacy (vx_images / _v_images) image migration. Runs at most once per
  // bound document; originals are removed by the accepted-close/replacement gate.
  void scheduleLegacyImageCheck();

  void runLegacyImageCheck();

  void applyLegacyImageMigration();

  void handleOpenFileRequest(const QString &p_filePath, bool p_fromContextMenu = false);
  void handleAnchorJump(const QString &p_anchor);
  void checkNoteLinksOnForeground();
  bool applyNoteLinkRepair(const NoteLinkRepairPlan &p_plan);
  void registerNoteLinkHistory();
  void scheduleNoteLinkHistory();

  void handleImageHostChanged(const QString &p_providerName);
  void updateImageHostMenu();

  // Apply a task list checkbox toggle requested from the preview.
  // @p_lineNumber: 0-based source line of the task list item.
  void onTaskListItemToggleRequested(const QString &p_generation, int p_lineNumber, bool p_checked);
  void setHtmlToMarkdownPending(bool p_pending, TimeStamp p_timeStamp = 0);
  void clearHtmlToMarkdownPending();

  // Controllers (owned via QObject parent).
  MarkdownComments *m_comments = nullptr;
  MarkdownEditorController *m_editorController = nullptr;
  MarkdownViewWindowController *m_windowController = nullptr;
  NoteLinkController *m_noteLinkController = nullptr;
  quint64 m_noteLinkEditSerial = 0;
  bool m_noteLinkHistoryQueued = false;
  MarkdownWebJobController *m_webJobs = nullptr;
  MarkdownRenderController *m_nativeRender = nullptr;
  MarkdownWebJobHost *m_webJobHost = nullptr;
  ImageHostController *m_imageHostController = nullptr;

  // Widgets (managed by QObject/layout).
  QSplitter *m_mainSplitter = nullptr;
  QSplitter *m_splitter = nullptr;
  MarkdownEditor *m_editor = nullptr; // Lazily created.
  MarkdownViewer *m_viewer = nullptr; // Lazily created.
  WebViewer *m_debugViewer = nullptr; // Lazily created.
  QAction *m_undoAction = nullptr;
  QAction *m_redoAction = nullptr;
  QAction *m_debugAction = nullptr;
  QAction *m_presentationAction = nullptr;
  PresentationToolBarEffect *m_presentationEffect = nullptr;
  QColor m_presentationBackground;
  struct ProtectedView;
  QScopedPointer<ProtectedView> m_protectedView;
  PreviewHelper *m_previewHelper = nullptr;
  QMenu *m_imageHostMenu = nullptr;

  // Column-based status bar glue (built eagerly in setupUI, attached to the
  // editor once it exists). Managed by QObject (this).
  EditorStatusBarBinder *m_statusBinder = nullptr;
  int m_htmlToMarkdownStatusColumn = -1;
  bool m_htmlToMarkdownPending = false;
  TimeStamp m_htmlToMarkdownTimeStamp = 0;

  // State.
  bool m_propagateEditorToBuffer = false;
  bool m_rebindingBuffer = false;
  bool m_resetTextEditorForNewBuffer = false;
  bool m_sourceAvailable = true;
  QString m_nativeRenderToken;
  quint64 m_renderBufferGeneration = 0;
  quint64 m_renderEditorGeneration = 0;
  int m_renderBufferRevision = -1;
  int m_nativeRenderLineNumber = -1;
  bool m_renderUsesEditor = false;
  bool m_waitingNativeDocument = false;
  bool m_editorWebRefreshPending = false;
  bool m_nativeLocking = false;
  bool m_applyingTaskToggle = false;
  bool m_editSectionNumberEnabled = false;
  QString m_editSectionNumberPattern = QStringLiteral("1.1.");
  bool m_editDetectHeading1ForSectionNumber = true;
  bool m_switchingMode = false; // Reentrancy guard.
  bool m_removingHeadingSectionNumbers = false;
  quint64 m_navigationGeneration = 0;
  int m_textEditorBufferRevision = 0;
  int m_viewerBufferRevision = 0;
  ViewWindowMode m_previousMode = ViewWindowMode::Invalid;
  bool m_viewerReady = false;
  bool m_viewerPageInitialized = false;
  bool m_printPending = false;
  quint64 m_printBufferGeneration = 0;
  QPointer<ImageViewer> m_imageOverlay;
  QNetworkAccessManager *m_imageNetwork = nullptr;
  QPointer<QNetworkReply> m_imageReply;
  QTimer *m_imageReplyTimer = nullptr;
  quint64 m_imageOverlayGeneration = 0;
  QPointer<QWidget> m_imageOriginalFocus;
  // Intent, dispatch and web confirmation are distinct while the page/deck initializes.
  bool m_presentationRequested = false;
  bool m_presentationRequestSent = false;
  bool m_presentationActive = false;
  bool m_preparingPresentation = false;
  quint64 m_presentationGeneration = 0;
  QString m_pendingAnchor;
  int m_pendingPersistentLine = -1;
  SourcePosition m_pendingSourcePosition;
  quint64 m_sourcePositionBufferGeneration = 0;
  int m_sourcePositionBufferRevision = -1;
  quint64 m_sourcePositionEditorGeneration = 0;
  MarkdownEditorConfig::EditViewMode m_editViewMode = MarkdownEditorConfig::EditViewMode::EditOnly;

  // Persisted on/off for in-place preview (toolbar toggle).
  bool m_inplacePreviewEnabled = true;
  QAction *m_livePreviewAction = nullptr;
  QAction *m_inplacePreviewAction = nullptr;
  bool m_pendingDistributeSplitter = false;
  QTimer *m_syncPreviewTimer = nullptr;
  QTimer *m_inactiveReaderTimer = nullptr;
  int m_pendingHeadingLinks = 0;
  int m_inactiveReaderTimeoutMinutes = -1;
  bool m_shownAsCurrent = false;
  bool m_readerResourcesSuspended = false;
  bool m_readerLifecycleClosing = false;
  struct InactiveReaderState {
    int m_topLineNumber = -1;
    int m_persistentReadRevision = -1;
    qreal m_zoomFactor = 1.0;
    QList<int> m_splitterSizes;
  };
  InactiveReaderState m_inactiveReaderState;
  bool m_restoreReaderStatePending = false;
  std::optional<FileOpenSettings> m_inactiveReaderFileOpenSettings;
  QSharedPointer<QPrinter> m_printer;

  // Outline provider: bridges heading changes from editor/viewer to OutlinePopup.
  QSharedPointer<OutlineProvider> m_outlineProvider;

  quint64 m_outlineContentGeneration = 0;
  quint64 m_outlinePublishedGeneration = 0;
  quint64 m_outlineHistoryEpoch = 0;
  int m_outlinePublishedRevision = -1;
  int m_outlineDocumentCharacters = 1;
  bool m_outlineDocumentReset = false;
  bool m_applyingOutlineSourceEdit = false;
  QSharedPointer<OutlineSourceEditReceipt> m_pendingOutlineSourceEdit;

  MarkdownImageTracker m_images;

  // Legacy image migration state. The check runs at most once per bound document;
  // rewrites are consumed by accepted close or replacement.
  bool m_legacyImageCheckDone = false;
  // Managed by QObject/layout.
  LegacyImageMigrationBar *m_legacyImageBar = nullptr;
  // Lazily created, this-parented.
  LegacyImageMigrationController *m_legacyImageController = nullptr;
  QVector<LegacyImageRewrite> m_pendingLegacyMigration;
  quint64 m_activeHistoryReplayId = 0;
  bool m_recordNextTopLineAsJump = false;
};

} // namespace vnotex

#endif // MARKDOWNVIEWWINDOW2_H
