#ifndef ASCIIDOCVIEWWINDOW_H
#define ASCIIDOCVIEWWINDOW_H

#include "viewwindow2.h"

#include <vtextedit/asciidocdocument.h>

class QActionGroup;
class QContextMenuEvent;
class QPrinter;
class QSplitter;

namespace vte {
class AsciiDocEditorConfig;
class VAsciiDocEditor;
} // namespace vte

namespace vnotex {
class AsciiDocPreviewHelper;
class AsciiDocRenderController;
class AsciiDocResourceController;
class AsciiDocViewWindowController;
class EditorStatusBarBinder;
class MarkdownComments;
class ImageViewer;
class RenderedDocumentViewer;

class AsciiDocViewWindow : public ViewWindow2 {
  Q_OBJECT
public:
  friend class TextViewWindowHelper;
  friend class MarkdownComments;
  AsciiDocViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                     QWidget *p_parent = nullptr,
                     ViewWindowMode p_initialMode = ViewWindowMode::Read);
  ~AsciiDocViewWindow() override;

  QString getLatestContent() const override;
  bool isEncodingSupported() const override { return true; }
  bool supportsBufferReplacement() const override { return true; }
  void setMode(ViewWindowMode p_mode) override;
  bool isLivePreviewEnabled() const;
  void setLivePreviewEnabled(bool p_enabled);
  bool isInplacePreviewEnabled() const;
  void setInplacePreviewEnabled(bool p_enabled);
  void handleNodeRetargeted(const NodeIdentifier &p_newNodeId) override;
  QSharedPointer<OutlineProvider> getOutlineProvider() const override { return m_outline; }
  bool isCommentsSupported() const override;
  QSharedPointer<CommentProvider> getCommentProvider() const override;
  bool navigateToSourcePosition(const SourcePosition &p_position) override;
  void fetchNavigationTargets(NavigationTargetsCallback p_callback) override;
  int getCursorPosition() const override;
  int getScrollPosition() const override;
  ViewPositionState capturePositionState() const override;
  void restorePositionState(const ViewPositionState &p_state) override;
  QJsonObject capturePersistentViewStates() const override;
  void restorePersistentViewStates(const QJsonObject &p_states) override;
  bool aboutToClose(bool p_force) override;

public slots:
  void applyFileOpenSettings(const FileOpenSettings &p_settings) override;
  void handleEditorConfigChange() override;
  void handleThemeChanged() override;
  void applySnippet(const QString &p_name) override;
  void applySnippet() override;
  void clearHighlights() override;

protected:
  bool acceptsBufferReplacement(const Buffer2 &p_buffer) const override;
  bool hasPendingEdits() const override;
  bool flushPendingEdits() override;
  void setModified(bool p_modified) override;
  void syncEditorFromBuffer() override;
  void bindBufferResources() override;
  void releaseBufferResources() override;
  void handleTypeAction(int p_action) override;
  void addAdditionalRightToolBarActions(QToolBar *p_bar) override;
  void addAdditionalMenuActions(QMenu *p_menu) override;
  void handlePrint() override;
  void printDocument(const QSharedPointer<QPrinter> &p_printer);
  void scrollUp() override;
  void scrollDown() override;
  void zoom(bool p_zoomIn) override;
  void resetZoom() override;
  void applyReadableWidth() override;
  QString selectedText() const override;
  QPoint getFloatingWidgetPosition() override;
  void handleFindTextChanged(const QString &p_text, FindOptions p_options) override;
  void handleFindNext(const QStringList &p_texts, FindOptions p_options) override;
  void handleReplace(const QString &p_text, FindOptions p_options,
                     const QString &p_replace) override;
  void handleReplaceAll(const QString &p_text, FindOptions p_options,
                        const QString &p_replace) override;
  void handleFindAndReplaceWidgetOpened() override;
  void handleFindAndReplaceWidgetClosed() override;
  void showEvent(QShowEvent *p_event) override;
  void hideEvent(QHideEvent *p_event) override;
  bool eventFilter(QObject *p_watched, QEvent *p_event) override;
  ViewPositionHistory::Entry captureHistoryPosition() const override;
  bool restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) override;

private slots:
  void onBufferPublicationChanged(const QString &p_id);

private:
  void setupToolBar();
  void clearBufferResources();
  void bindPreviewResources();
  void ensureEditor();
  void extendEditorMenu(QMenu *p_menu, QContextMenuEvent *p_event);
  void pastePlainText();
  void viewImageTarget(const QString &p_target);
  void viewReaderImage(const QString &p_url, const QString &p_background);
  void ensureImageViewer(bool p_fromReader);
  void showImage(const QImage &p_image);
  void showImageData(const QByteArray &p_data, const QColor &p_background, bool p_fromReader);
  void updateImageOverlayGeometry();
  void closeImage();
  bool ensureViewer();
  void retireViewer();
  void refreshLayout();
  void loadEditor();
  void configureEditor();
  void refreshConcealmentActions();
  QSharedPointer<vte::AsciiDocEditorConfig> editorConfig() const;
  void refreshPresentation();
  void requestRender();
  void invalidateRender();
  void renderDocument(const vte::AsciiDocDocumentPtr &p_doc);
  void readerReady();
  bool wantsReader() const;
  bool readerCurrent() const;
  bool writable() const;
  QString editorSource() const;
  void publishHeadings(const QVector<vte::adoc::HeadingInfo> &p_headings);
  void updateCurrentHeading();
  void scrollReader(int p_line, const QString &p_anchor = {});
  void navigateAnchor(const QString &p_anchor);
  void openLink(const QString &p_link, bool p_contextMenu);
  void syncScroll();
  void scroll(bool p_up);
  void setZoom(int p_steps);
  void insertTable(const QSize &p_size);

  AsciiDocViewWindowController *m_controller = nullptr;
  AsciiDocRenderController *m_render = nullptr;
  AsciiDocResourceController *m_resources = nullptr;
  AsciiDocPreviewHelper *m_preview = nullptr;
  QSplitter *m_splitter = nullptr;
  vte::VAsciiDocEditor *m_editor = nullptr;
  RenderedDocumentViewer *m_viewer = nullptr;
  EditorStatusBarBinder *m_statusBinder = nullptr;
  MarkdownComments *m_comments = nullptr;
  QPointer<ImageViewer> m_imageViewer;
  QPointer<QWidget> m_imageOriginFocus;
  QPointer<QDialog> m_resizeDialog;
  QAction *m_editRead = nullptr;
  QAction *m_undo = nullptr;
  QAction *m_redo = nullptr;
  QAction *m_live = nullptr;
  QAction *m_inplace = nullptr;
  QActionGroup *m_concealmentActions = nullptr;
  bool m_editorConfigPending = false;
  QSharedPointer<OutlineProvider> m_outline;
  QVector<int> m_headingLines;
  QStringList m_headingIds;
  vte::AsciiDocDocumentPtr m_document;
  vte::AsciiDocHtmlOptions m_options;
  QString m_token;
  quint64 m_sourceEpoch = 0;
  bool m_loading = false;
  bool m_sourceAvailable = false;
  bool m_suspended = false;
  bool m_waitingForDocument = false;
  int m_documentCharacters = 0;
  bool m_documentReset = false;
  int m_pendingLine = -1;
  int m_persistentLine = -1;
  QString m_pendingAnchor;
  SearchHighlightContext m_pendingFind;
  QSharedPointer<QPrinter> m_pendingPrinter;
  quint64 m_activeHistoryReplayId = 0;
  bool m_recordNextTopLineAsJump = false;
};
} // namespace vnotex

#endif // ASCIIDOCVIEWWINDOW_H
