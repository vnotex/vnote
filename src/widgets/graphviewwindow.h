#ifndef GRAPHVIEWWINDOW_H
#define GRAPHVIEWWINDOW_H

#include "viewwindow2.h"

class QLabel;
class QPushButton;
class QShowEvent;
class QHideEvent;

namespace vnotex {
class GraphViewEditor;
class GraphViewWindowController;
class InlineBanner;
class ZoomToolBar;

class GraphViewWindow : public ViewWindow2 {
  Q_OBJECT
public:
  GraphViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer, QWidget *p_parent = nullptr);
  void setRefreshNotebookId(const QString &p_id);
  QString getName() const override;
  void setMode(ViewWindowMode p_mode) override;
  QString getLatestContent() const override;
  bool isModified() const override { return false; }
  bool isSaveSupported() const override { return false; }
  void handleEditorConfigChange() override;
  void handleThemeChanged() override;

public slots:
  void clearHighlights() override;

signals:
  void sourceNoteRequested();

protected:
  void addAdditionalViewToolBarActions(QToolBar *p_toolBar) override;
  void handleFindTextChanged(const QString &p_text, FindOptions p_options) override;
  void handleFindNext(const QStringList &p_texts, FindOptions p_options) override;
  void handleFindAndReplaceWidgetOpened() override;
  void handleFindAndReplaceWidgetClosed() override;
  void showEvent(QShowEvent *p_event) override;
  void hideEvent(QHideEvent *p_event) override;
  bool isPrintSupported() const override { return false; }
  void syncEditorFromBuffer() override;
  void setModified(bool p_modified) override;
  void scrollUp() override;
  void scrollDown() override;
  void zoom(bool p_zoomIn) override;
  void resetZoom() override;
  QString selectedText() const override;
  ViewPositionHistory::Entry captureHistoryPosition() const override;
  bool restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) override;

private:
  enum class BannerKind { None, Action, UnavailableSummary, UnavailableAction };

  void setupToolBar();
  void syncZoomControls();
  void findText(const QString &p_text, FindOptions p_options, bool p_incremental);
  void applyGraph();
  void syncOccurrenceSelection();
  void updateActions();
  void activateNode(const QString &p_id);
  void confirmRefresh();
  void syncUnavailableTargetsBanner();
  void dismissBanner();
  void showUnavailableTargetsDialog();

  GraphViewWindowController *m_controller = nullptr;
  GraphViewEditor *m_editor = nullptr;
  ZoomToolBar *m_zoomToolBar = nullptr;
  QLabel *m_queryError = nullptr;
  InlineBanner *m_banner = nullptr;
  QPushButton *m_bannerDetailsButton = nullptr;
  QPushButton *m_bannerCloseButton = nullptr;
  QAction *m_refreshAction = nullptr;
  QAction *m_resumeAction = nullptr;
  QByteArray m_descriptor;
  QString m_lastUnavailableKey;
  QString m_dismissedUnavailableKey;
  BannerKind m_bannerKind = BannerKind::None;
  bool m_loading = false;
  bool m_contentLoaded = false;
};
} // namespace vnotex
#endif // GRAPHVIEWWINDOW_H
