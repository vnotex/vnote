#ifndef VNOTEX_TODOVIEWWINDOW_H
#define VNOTEX_TODOVIEWWINDOW_H

#include "markdownimagetracker.h"
#include "viewwindow2.h"

#include <QJsonObject>
#include <vtextedit/global.h>

class QAction;
class QToolBar;
class QTextDocument;
class QTimer;
class QUrl;

namespace vnotex {
class BufferService;
class InlineBanner;
class NoteLinkController;
class TodoEditor;
class TodoViewWindowController;

// Tasks edit an internal Markdown document; ViewWindow2 owns persistence and writer handoff.
class TodoViewWindow : public ViewWindow2 {
  Q_OBJECT
public:
  explicit TodoViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                          QWidget *p_parent = nullptr,
                          ViewWindowMode p_mode = ViewWindowMode::Edit);
  ~TodoViewWindow() override;

  TodoViewWindowController *getController() const { return m_controller; }
  QTextDocument *getSourceDocument() const { return m_sourceDocument; }
  TodoEditor *getTodoEditor() const { return m_todoEditor; }

  void setMode(ViewWindowMode p_mode) override;
  bool aboutToClose(bool p_force) override;
  bool navigateToSourcePosition(const SourcePosition &p_position) override;
  void fetchNavigationTargets(NavigationTargetsCallback p_callback) override;
  QString getLatestContent() const override;
  bool supportsBufferReplacement() const override { return true; }
  bool isPrintSupported() const override { return false; }
  int getCursorPosition() const override;
  int getScrollPosition() const override;
  ViewPositionState capturePositionState() const override;
  void restorePositionState(const ViewPositionState &p_state) override;
  QJsonObject capturePersistentViewStates() const override;
  void restorePersistentViewStates(const QJsonObject &p_states) override;

public slots:
  void undo();
  void redo();
  void applyFileOpenSettings(const FileOpenSettings &p_settings) override;

protected:
  void syncEditorFromBuffer() override;
  void setModified(bool p_modified) override;
  void scrollUp() override;
  void scrollDown() override;
  void zoom(bool p_zoomIn) override;
  QString selectedText() const override;
  void showFindAndReplaceWidget() override;
  void handleFindNext(const QStringList &p_texts, FindOptions p_options) override;
  void handleReplace(const QString &p_text, FindOptions p_options,
                     const QString &p_replaceText) override;
  void handleReplaceAll(const QString &p_text, FindOptions p_options,
                        const QString &p_replaceText) override;
  BufferCleanup prepareBufferCleanup(bool p_force, bool p_discard) override;
  std::optional<QStringList> getAttachmentScanExcludedPaths() const override;
  void prepareBufferReplacement() override;
  void releaseBufferResources() override;
  void bindBufferResources() override;
  void handleNodeRetargeted(const NodeIdentifier &p_newNodeId) override;
  bool eventFilter(QObject *p_object, QEvent *p_event) override;
  void showEvent(QShowEvent *p_event) override;
  void hideEvent(QHideEvent *p_event) override;
  void changeEvent(QEvent *p_event) override;
  ViewPositionHistory::Entry captureHistoryPosition() const override;
  bool restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) override;

private slots:
  void handleBufferPublicationChanged(const QString &p_bufferId);

private:
  void updateEditability();
  void updateDiagnostics();
  void updateToday();
  bool canEditSource() const;
  void updateNoteDocumentContext();
  bool admitMutation();
  bool reconcileBufferRevision() const;
  void registerSnapshotWriter();
  void requestSourceRefresh() const;
  bool ownsWidget(const QWidget *p_widget) const;
  bool navigateToSourceOffset(int p_position);
  void handleOpenLink(const QString &p_url, bool p_fromContextMenu);
  void confirmAndOpenExternalUrl(const QUrl &p_url);
  void setupToolBar();
  void updateToolBarState();
  void clearPendingAnchor();
  bool applyPendingAnchor();
  bool applyPersistentPosition(const QJsonObject &p_position);
  void scheduleTaskScroll();

  MarkdownImageTracker m_images;
  BufferService *m_buffers = nullptr;
  TodoViewWindowController *m_controller = nullptr;
  NoteLinkController *m_noteLinkController = nullptr;
  QTextDocument *m_sourceDocument = nullptr;
  TodoEditor *m_todoEditor = nullptr;
  InlineBanner *m_diagnosticBanner = nullptr;
  QToolBar *m_todoToolBar = nullptr;
  QAction *m_todoAttachmentAction = nullptr;
  QAction *m_todoToolBarSpacer = nullptr;
  QAction *m_todoGraphAction = nullptr;
  QTimer *m_dayTimer = nullptr;
  QString m_boundBufferId;
  quint64 m_boundGeneration = 0;
  QString m_pendingAnchor;
  QString m_pendingAnchorBufferId;
  quint64 m_pendingAnchorGeneration = 0;
  bool m_pendingAnchorApplied = false;
  QJsonObject m_pendingPersistentPosition;
  ViewPositionState m_pendingTaskScroll;
  QString m_originalSource;
  QString m_originalNormalizedSource;
  quint64 m_snapshotWriterToken = 0;
  quint64 m_bufferEpoch = 0;
  mutable int m_sourceBufferRevision = 0;
  mutable quint64 m_sourceWriterToken = 0;
  vte::LineEnding m_lineEnding = vte::LineEnding::LF;
  bool m_sourceAvailable = false;
  bool m_waitingForSource = false;
  mutable bool m_refreshPending = false;
  mutable bool m_refreshQueued = false;
  bool m_bindingBuffer = false;
  bool m_loading = true;
  bool m_updatingEditability = false;
  bool m_externalLinkConfirmationActive = false;
};
} // namespace vnotex

#endif // VNOTEX_TODOVIEWWINDOW_H
