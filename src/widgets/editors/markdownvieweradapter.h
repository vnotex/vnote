#ifndef MARKDOWNVIEWERADAPTER_H
#define MARKDOWNVIEWERADAPTER_H

#include "rendereddocumentadapter.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QSize>
#include <QString>

#include <vtextedit/syntaxhighlighting.h>

namespace vnotex {
class Buffer2;
class CodeBlockHighlightController;
class ServiceLocator;
struct SourcePosition;

// Adapter and interface between CPP and JS.
class MarkdownViewerAdapter : public RenderedDocumentAdapter {
  Q_OBJECT
  Q_PROPERTY(QJsonObject sectionNumberOptions READ getSectionNumberOptions NOTIFY
                 sectionNumberOptionsChanged)
public:
  struct Heading {
    Heading() = default;

    Heading(const QString &p_name, int p_level, const QString &p_anchor = QString());

    static Heading fromJson(const QJsonObject &p_obj);

    QString m_name;

    int m_level = -1;

    bool m_isPlaceholder = false;

    QString m_anchor;
  };

  explicit MarkdownViewerAdapter(QObject *p_parent = nullptr);

  // ServiceLocator-aware constructor for new architecture.
  explicit MarkdownViewerAdapter(ServiceLocator &p_services, QObject *p_parent = nullptr);

  ~MarkdownViewerAdapter() override;

  void setProtectedView(bool p_protected);

  // Native-only capability binding. The GUI-thread predicate must not emit signals
  // or process events. Missing/revoked authorization denies protected native Typst rendering.
  void setProtectedTypstAuthorization(std::function<bool()> p_authorize);
  void revokeProtectedTypst();

  // Native-only syntax policy: the page cannot choose a theme, buffer or profile.
  void setSyntaxHighlightTheme(const vte::SyntaxHighlighting::ThemeSnapshot &p_theme);
  QString syntaxStyleSheet() const;
  void setProtectedSyntaxContext(const Buffer2 &p_buffer, std::function<bool()> p_authorize);
  void revokeProtectedSyntax();

  // Native render token and the exact UTF-8 source parsed for this HTML.
  void setRenderedHtml(QString p_generation, const QString &p_html, int p_lineNumber = -1,
                       const QByteArray &p_source = QByteArray());

  // Stage the immutable source map immediately before publishing the matching HTML.
  void setCommentRuns(const QString &p_generation, const QJsonArray &p_runs);
  void showCommentHighlights(const QJsonArray &p_ranges, const QString &p_scrollId = {});
  void requestCommentSelection(const QString &p_reattachId = {});
  void setCommentCaptureEnabled(bool p_enabled);

  // Update <base href> on a warm viewer shell before HTML dispatch (ordered via pending actions).
  void setBaseUrl(const QString &p_baseUrl);

  // Push section-number options immediately via signal (bypasses QWebChannel's 50ms property
  // batching).
  void pushSectionNumberOptions();

  bool navigateToSourcePosition(const SourcePosition &p_position);

  const QVector<MarkdownViewerAdapter::Heading> &getHeadings() const;
  int getCurrentHeadingIndex() const;

  QJsonObject getSectionNumberOptions() const;
  void setSectionNumberOptions(bool p_enabled, const QString &p_pattern,
                               bool p_detectHeading1ForSectionNumber);
  bool getHeadingsHaveSectionNumber() const;

  void scrollToHeading(int p_idx);

  const QStringList &getCrossCopyTargets() const;

  QString getCrossCopyTargetDisplayName(const QString &p_target) const;

  void setPresentationMode(bool p_active, bool p_darkTheme);

  quint64 requestImageView(const QString &p_url, const QSizeF &p_viewportHint = QSizeF());
  void cancelImageView();

  // Tell the web side that the toggle of the task list item at 0-based source
  // line @p_lineNumber was rejected.
  void emitTaskListToggleRejected(const QString &p_generation, int p_lineNumber);

  // Functions to be called from web side.
public slots:
  // Returns only a validated passive image data URL, or an empty string.
  QString protectedImageUrl(const QString &p_url);

  void reportCommentSelection(const QString &p_generation, const QString &p_requestId, int p_start,
                              int p_end);
  void activateComment(const QString &p_generation, const QString &p_id);
  void reportCommentGesture(const QString &p_generation, int p_start, int p_end);

  void highlightCodeBlocks(const QString &p_requestId, const QString &p_generation,
                           const QJsonArray &p_blocks);

  void setPresentationState(bool p_active, const QString &p_error);

  void setImageViewState(quint64 p_id, bool p_opened);

  // Set the headings.
  void setHeadings(const QJsonArray &p_headings, bool p_hasSectionNumber);

  // Set current heading anchor.
  void setCurrentHeadingAnchor(int p_index, const QString &p_anchor);

  void setCrossCopyTargets(const QJsonArray &p_targets);

  void setCrossCopyResult(quint64 p_id, quint64 p_timeStamp, const QString &p_html);

  // Call local CPP code to render graph.
  void renderGraph(quint64 p_id, quint64 p_index, const QString &p_format, const QString &p_lang,
                   const QString &p_text, int p_imageIndex);

  void renderTypstMath(const QString &p_id, const QString &p_scope, const QString &p_source,
                       bool p_display, const QString &p_foreground);

  // Web side requests to toggle the task list item at 0-based source line
  // @p_lineNumber to @p_checked.
  void toggleTaskListItem(const QString &p_generation, int p_lineNumber, bool p_checked);

  // Signals to be connected at web side.
signals:
  void sectionNumberOptionsChanged();

  void presentationModeRequested(bool p_active, bool p_darkTheme);

  void imageViewRequested(quint64 p_id, const QString &p_url, qreal p_width, qreal p_height);
  void imageViewCancelRequested(quint64 p_id);

  // A native HTML fragment is ready for the current page.
  void htmlUpdated(const QString &p_html, const QString &p_generation);

  void commentRunsUpdated(const QString &p_generation, const QJsonArray &p_runs);
  void commentHighlightsUpdated(const QString &p_generation, const QJsonArray &p_ranges,
                                const QString &p_scrollId);
  void commentSelectionRequested(const QString &p_generation, const QString &p_requestId);
  void commentCaptureChanged(const QString &p_generation, bool p_enabled);

  // Current editor line number is updated.
  void editLineNumberUpdated(int p_lineNumber);

  void anchorScrollRequested(const QString &p_anchor);

  void sourcePositionRequested(const QString &p_generation, const QString &p_sourcepos,
                               int p_lineNumber);

  void crossCopyRequested(quint64 p_id, quint64 p_timeStamp, const QString &p_target,
                          const QString &p_baseUrl, const QString &p_html);

  void graphRenderDataReady(quint64 p_id, quint64 p_index, const QString &p_format,
                            const QString &p_data, bool p_success);

  void codeBlocksHighlighted(const QString &p_requestId, const QString &p_generation,
                             const QJsonObject &p_result);

  // The toggle of the task list item at 0-based source line @p_lineNumber was
  // rejected; the web side should restore the checkbox state.
  void taskListToggleRejected(const QString &p_generation, int p_lineNumber);

  void baseUrlUpdated(const QString &p_baseUrl);

  void sectionNumberOptionsPushed(const QJsonObject &p_options);

  // Signals to be connected at cpp side.
signals:
  void presentationStateChanged(bool p_active, const QString &p_error);

  void imageViewStateChanged(quint64 p_id, bool p_opened);
  void imageViewCancelled(quint64 p_id);

  void headingsChanged();

  void crossCopyReady(quint64 p_id, quint64 p_timeStamp, const QString &p_html);

  // Web side requested to toggle a task list item.
  void taskListItemToggleRequested(const QString &p_generation, int p_lineNumber, bool p_checked);

  void commentSelectionReady(const QString &p_generation, int p_start, int p_end,
                             const QString &p_reattachId);
  void commentActivated(const QString &p_generation, const QString &p_id);

private:
  void deliverCommentSelection(const QString &p_generation, int p_start, int p_end,
                               const QString &p_reattachId);

  bool prepareDocument(const QString &p_generation) override;
  bool documentCurrent() const override;
  void sendFragment(const QString &p_html, const QString &p_generation) override;
  void finishDocument() override;
  void cancelDocumentWork() override;
  void clearDocument() override;
  void pageReset() override;
  void dispatchPosition(const Position &p_position) override;

  void retireComments();

  void initializeSyntaxHighlighting();

  void scrollToLine(int p_lineNumber);

  void scrollToAnchor(const QString &p_anchor);

  // Never reset the sequence on page reload; delayed web replies must stay obsolete.
  quint64 m_imageViewSequence = 0;
  quint64 m_imageViewRequest = 0;
  QString m_pendingImageViewUrl;

  QByteArray m_source;

  QString m_commentGeneration;
  QJsonArray m_commentRuns;
  QSet<QString> m_commentIds;
  // An opaque, single-use request token crosses the channel, never the reattach intent.
  quint64 m_commentSequence = 0;
  QString m_commentRequest;
  QString m_commentReattachId;
  bool m_commentCaptureEnabled = false;

  // Headings from web side.
  QVector<Heading> m_headings;
  bool m_headingsHaveSectionNumber = false;

  // Per-view options survive document resets and page reloads.
  bool m_autoSectionNumberEnabled = false;
  QString m_sectionNumberPattern = QStringLiteral("1.1.");
  bool m_detectHeading1ForSectionNumber = true;

  int m_currentHeadingIndex = -1;

  // Targets supported by cross copy. Set by web.
  QStringList m_crossCopyTargets;

  CodeBlockHighlightController *m_codeHighlightController = nullptr;
};
} // namespace vnotex

#endif // MARKDOWNVIEWERADAPTER_H
