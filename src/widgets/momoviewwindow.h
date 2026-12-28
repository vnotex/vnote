#ifndef VNOTEX_MOMOVIEWWINDOW_H
#define VNOTEX_MOMOVIEWWINDOW_H

#include "markdownimagetracker.h"
#include "viewwindow2.h"

class QAction;
class QLabel;
class QPushButton;
class QToolBar;
class QUrl;

namespace vnotex {

class BufferService;
class MomoViewWindowController;
class NoteLinkController;
class SimpleMarkdownEditor;

// View window for Momo (.momo) Markdown-backed quick memo files.
// Centers a SimpleMarkdownEditor composer for fast memo capture, persists
// unfinished composer text as a validated trailing draft, and appends
// finalized memos without parsing historical entries in advance.
class MomoViewWindow : public ViewWindow2 {
  Q_OBJECT
public:
  explicit MomoViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                          QWidget *p_parent = nullptr,
                          ViewWindowMode p_mode = ViewWindowMode::Edit);
  ~MomoViewWindow() override;

  MomoViewWindowController *getController() const { return m_controller; }
  SimpleMarkdownEditor *getComposerEditor() const { return m_editor; }
  QPushButton *getSubmitButton() const { return m_submitButton; }

  void setMode(ViewWindowMode p_mode) override;
  bool aboutToClose(bool p_force) override;
  QString getLatestContent() const override;
  bool supportsBufferReplacement() const override { return true; }
  bool isPrintSupported() const override { return false; }

public slots:
  void submitMemo();

protected:
  void syncEditorFromBuffer() override;
  void setModified(bool p_modified) override;
  void scrollUp() override;
  void scrollDown() override;
  void zoom(bool p_zoomIn) override;
  QString selectedText() const override;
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

private slots:
  void handleBufferPublicationChanged(const QString &p_bufferId);
  void handleComposerTextChanged();

private:
  void setupUi();
  void setupToolBar();
  void updateToolBarState();
  void updateEditability();
  void updateComposerActions();
  void updateNoteDocumentContext();
  bool canEditSource() const;
  void registerSnapshotWriter();
  bool reconcileBufferRevision() const;
  void requestSourceRefresh() const;
  void handleOpenLink(const QString &p_url, bool p_fromContextMenu);
  void confirmAndOpenExternalUrl(const QUrl &p_url);

  MarkdownImageTracker m_images;
  BufferService *m_buffers = nullptr;
  MomoViewWindowController *m_controller = nullptr;
  NoteLinkController *m_noteLinkController = nullptr;
  SimpleMarkdownEditor *m_editor = nullptr;
  QLabel *m_draftLabel = nullptr;
  QPushButton *m_submitButton = nullptr;
  QToolBar *m_momoToolBar = nullptr;
  QAction *m_momoAttachmentAction = nullptr;
  QAction *m_momoToolBarSpacer = nullptr;
  QAction *m_momoGraphAction = nullptr;

  QString m_boundBufferId;
  quint64 m_boundGeneration = 0;
  quint64 m_snapshotWriterToken = 0;
  quint64 m_bufferEpoch = 0;
  mutable int m_sourceBufferRevision = 0;
  mutable quint64 m_sourceWriterToken = 0;
  bool m_sourceAvailable = false;
  bool m_waitingForSource = false;
  mutable bool m_refreshPending = false;
  mutable bool m_refreshQueued = false;
  bool m_loading = true;
  bool m_submitting = false;
  bool m_updatingEditability = false;
  bool m_externalLinkConfirmationActive = false;
  QString m_lastComposerText;
};

} // namespace vnotex

#endif // VNOTEX_MOMOVIEWWINDOW_H
