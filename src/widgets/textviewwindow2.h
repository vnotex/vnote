#ifndef TEXTVIEWWINDOW2_H
#define TEXTVIEWWINDOW2_H

#include "viewwindow2.h"

#include <QColor>

namespace vnotex {
class TextEditor;
class TextViewWindowController;
class EditorStatusBarBinder;
class PresentationToolBarEffect;

// Concrete ViewWindow2 subclass for plain text files.
// Provides a text editor (TextEditor) for viewing/editing text files
// in the new architecture (ServiceLocator + Buffer2).
//
// This is an edit-only window (ViewWindowMode::Edit).
// Mode switching is not supported for plain text files.
class TextViewWindow2 : public ViewWindow2 {
  Q_OBJECT
public:
  friend class TextViewWindowHelper;

  explicit TextViewWindow2(ServiceLocator &p_services, const Buffer2 &p_buffer,
                           QWidget *p_parent = nullptr);

  ~TextViewWindow2() override;

  QString getLatestContent() const Q_DECL_OVERRIDE;

  bool isEncodingSupported() const Q_DECL_OVERRIDE { return true; }

  bool supportsBufferReplacement() const override { return true; }

  void setMode(ViewWindowMode p_mode) Q_DECL_OVERRIDE;

  bool navigateToSourcePosition(const SourcePosition &p_position) override;

  int getCursorPosition() const Q_DECL_OVERRIDE;

  int getScrollPosition() const Q_DECL_OVERRIDE;

  ViewPositionState capturePositionState() const override;

  void restorePositionState(const ViewPositionState &p_state) override;
  QJsonObject capturePersistentViewStates() const override;
  void restorePersistentViewStates(const QJsonObject &p_states) override;

public slots:
  void handleEditorConfigChange() Q_DECL_OVERRIDE;

  void handleThemeChanged() override;

  void applySnippet(const QString &p_name) override;

  void applySnippet() override;

  void clearHighlights() override;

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

protected:
  ViewPositionHistory::Entry captureHistoryPosition() const override;
  bool restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) override;

  void addAdditionalViewToolBarActions(QToolBar *p_toolBar) override;

  void paintEvent(QPaintEvent *p_event) override;

  void syncEditorFromBuffer() Q_DECL_OVERRIDE;

  void applyReadableWidth() override;

  void handlePrint() Q_DECL_OVERRIDE;

  void scrollUp() Q_DECL_OVERRIDE;

  void scrollDown() Q_DECL_OVERRIDE;

  void zoom(bool p_zoomIn) Q_DECL_OVERRIDE;

  void resetZoom() Q_DECL_OVERRIDE;

  QPoint getFloatingWidgetPosition() Q_DECL_OVERRIDE;

  QString selectedText() const Q_DECL_OVERRIDE;

  void fetchWordCountInfo(const std::function<void(const WordCountInfo &)> &p_callback) const
      Q_DECL_OVERRIDE;

private:
  void setupUI();

  void setupToolBar();

  void connectEditorSignals();

  void promoteSelectionAsAttachment();
  void addSelectionAsTodo();

  void updateEditorFromConfig();

  int getEditorMaxContentWidth() const;

  // Managed by QObject parent (this).
  TextViewWindowController *m_controller = nullptr;

  // Managed by QObject.
  TextEditor *m_editor = nullptr;

  // Builds and binds the status bar columns to the editor. Managed by QObject.
  EditorStatusBarBinder *m_statusBinder = nullptr;

  QAction *m_presentationAction = nullptr;
  PresentationToolBarEffect *m_presentationEffect = nullptr;
  QColor m_presentationBackground;

  // Whether to propagate editor state changes to the buffer.
  bool m_propagateEditorToBuffer = false;
  bool m_sourceAvailable = false;
};
} // namespace vnotex

#endif // TEXTVIEWWINDOW2_H
