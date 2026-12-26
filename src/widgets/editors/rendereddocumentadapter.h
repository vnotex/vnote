#ifndef RENDEREDDOCUMENTADAPTER_H
#define RENDEREDDOCUMENTADAPTER_H

#include "webviewadapter.h"

#include <QColor>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>

#include <functional>
#include <optional>

#include <vtextedit/asciidocdocument.h>

namespace vte {
class TypstFragmentRenderer;
}

namespace vnotex {
class RenderedDocumentViewer;
class ServiceLocator;

// One bridge per page. The page epoch and document token are independent:
// a reader replacement must not retire the page's in-place preview session.
class RenderedDocumentAdapter : public WebViewAdapter {
  Q_OBJECT
  Q_PROPERTY(quint64 imageViewEpoch READ imageViewEpoch CONSTANT)
public:
  struct Position {
    Position() = default;

    Position(int p_lineNumber, const QString &p_anchor);

    QJsonObject toJson() const;

    int m_lineNumber = -1;

    QString m_anchor;
  };

  ~RenderedDocumentAdapter() override;

  void setAsciiDoc(const QString &p_token, const vte::AsciiDocDocumentPtr &p_document,
                   const vte::AsciiDocHtmlResult &p_result, int p_lineNumber = -1);
  void invalidateDocument();
  void reset();
  quint64 imageViewEpoch() const { return m_imageViewEpoch; }
  void invalidateImageView() {
    ++m_imageViewEpoch;
    emit imageViewInvalidated(m_imageViewEpoch);
  }
  const QString &documentGeneration() const { return m_generation; }
  bool isDocumentReady() const;
  const QString &currentHeadingAnchor() const { return m_currentHeadingAnchor; }

  void scrollToPosition(const Position &p_pos);
  int getTopLineNumber() const;
  void restorePersistentLine(int p_lineNumber);
  quint64 replayHistoryLine(int p_lineNumber);
  void scroll(bool p_up);
  void saveContent();

  // Stage the immutable source map immediately before publishing the matching HTML.
  void setCommentRuns(const QString &p_generation, const QJsonArray &p_runs);
  void showCommentHighlights(const QJsonArray &p_ranges, const QString &p_scrollId = {});
  void requestCommentSelection(const QString &p_reattachId = {});
  void setCommentCaptureEnabled(bool p_enabled);

public slots:
  void activateLink(const QString &p_generation, const QString &p_url);
  void openImageView(const QString &p_generation, const QString &p_url,
                     const QString &p_background = QString(), qint64 p_epoch = -1);
  void setWorkFinished(const QString &p_generation);
  void setWorkFailed(const QString &p_generation, const QString &p_error);
  void setWorkCancelled(const QString &p_generation);
  void setTopLineNumber(int p_lineNumber, const QString &p_generation);
  void acknowledgeHistoryReplay(const QString &p_generation, quint64 p_requestId, int p_lineNumber);
  void requestDocumentPlantUml(const QString &p_generation, const QString &p_id,
                               const QString &p_language, const QString &p_body);
  void setDocumentHeading(const QString &p_generation, const QString &p_anchor);
  void requestDocumentImage(const QString &p_generation, const QString &p_id, const QString &p_url);
  void setKeyPress(int p_key, bool p_ctrl, bool p_shift, bool p_meta);

  void zoom(bool p_zoomIn);
  void setSavedContent(const QString &p_generation, const QString &p_headContent,
                       const QString &p_styleContent, const QString &p_content,
                       const QString &p_bodyClassList);

  void onPdfRenderReady();
  void renderTypstBlock(const QString &p_id, const QString &p_scope, const QString &p_source,
                        const QString &p_foreground);

  void cancelTypst(const QString &p_scope);

  void reportCommentSelection(const QString &p_generation, const QString &p_requestId, int p_start,
                              int p_end);
  void activateComment(const QString &p_generation, const QString &p_id);
  void reportCommentGesture(const QString &p_generation, int p_start, int p_end);

signals:
  void asciiDocUpdated(const QString &p_html, const QString &p_generation, const QString &p_css,
                       const QJsonArray &p_headings, const QJsonArray &p_diagrams);
  void documentInvalidated(const QString &p_generation);
  void documentPlantUmlReady(const QString &p_generation, const QString &p_id,
                             const QString &p_dataUrl);
  void documentImageReady(const QString &p_generation, const QString &p_id,
                          const QString &p_dataUrl);
  void documentScrollRequested(const QString &p_generation, int p_lineNumber,
                               const QString &p_anchor);
  void scrollRequested(bool p_up);
  void persistentLineRequested(const QString &p_generation, int p_lineNumber);
  void contentRequested(const QString &p_generation);
  void typstReady(const QString &p_id, const QJsonObject &p_result);

  // All rendering work has finished.
  void workFinished();
  void workFailed(const QString &p_error);
  void workCancelled();
  void currentHeadingChanged();

  void keyPressed(int p_key, bool p_ctrl, bool p_shift, bool p_meta);

  void zoomed(bool p_zoomIn);
  void contentReady(const QString &p_headContent, const QString &p_styleContent,
                    const QString &p_content, const QString &p_bodyClassList);

  void pdfRenderReady();
  void linkRequested(const QString &p_url);
  void imageViewRequested(const QString &p_url, const QString &p_background);
  void imageViewInvalidated(quint64 p_epoch);

  void commentRunsUpdated(const QString &p_generation, const QJsonArray &p_runs);
  void commentHighlightsUpdated(const QString &p_generation, const QJsonArray &p_ranges,
                                const QString &p_scrollId);
  void commentSelectionRequested(const QString &p_generation, const QString &p_requestId);
  void commentCaptureChanged(const QString &p_generation, bool p_enabled);
  void commentSelectionReady(const QString &p_generation, int p_start, int p_end,
                             const QString &p_reattachId);
  void commentActivated(const QString &p_generation, const QString &p_id);
  void topLineNumberChanged(int p_lineNumber);
  void historyReplayRequested(const QString &p_generation, quint64 p_requestId, int p_lineNumber);
  void historyReplayCompleted(quint64 p_requestId, int p_lineNumber);

protected:
  explicit RenderedDocumentAdapter(ServiceLocator *p_services, QObject *p_parent = nullptr);

  void publish(QString p_generation, const QString &p_html, int p_lineNumber);
  virtual bool prepareDocument(const QString &p_generation);
  virtual bool documentCurrent() const;
  virtual void sendFragment(const QString &p_html, const QString &p_generation);
  virtual void finishDocument();
  virtual void cancelDocumentWork();
  virtual void clearDocument();
  virtual void pageReset();
  virtual void dispatchPosition(const Position &p_position);
  void retireSavedContent();
  void retireComments(const QString &p_keepGeneration = {});

  void enqueueTypst(const QString &p_id, const QString &p_scope, const QString &p_source,
                    bool p_display, const QString &p_foreground, bool p_markup);
  // Empty scope retires all work, or only reader work when p_readersOnly is true.
  void retireTypst(const QString &p_scope = QString(), bool p_readersOnly = false);

  ServiceLocator *m_services = nullptr;
  bool m_protectedView = false;
  std::function<bool()> m_protectedTypstAuthorization;
  bool m_retiringTypst = false;
  QString m_generation;
  QString m_finishedGeneration;
  QString m_settledGeneration;
  QString m_installedGeneration;
  quint64 m_imageViewEpoch = 0;
  quint64 m_pageEpoch = 0;
  qsizetype m_sourceLength = 0;
  // Source line number of the top element node at web side.
  int m_topLineNumber = -1;

private:
  friend class RenderedDocumentViewer;
  using ImageCallback = std::function<void(const QByteArray &, const QString &)>;
  using ImageRequest = std::function<void(const QString &, ImageCallback)>;
  void failPage();
  bool acceptsWork(const QString &p_generation) const;
  bool isInstalled(const QString &p_generation) const;
  void dispatchHtml(QString p_generation);
  void terminateWork(const QString &p_generation, const QString &p_error, bool p_cancelled);
  bool isTypstAuthorized() const;
  void startNextTypst();
  void setPreviewJob(const QString &p_scope, const QString &p_body);

  // Only the AsciiDoc factory binds these native capabilities. A channel
  // caller cannot select a profile, source language or resource resolver.
  bool m_strictDocument = false;
  std::function<bool()> m_authorized;
  ImageRequest m_requestImage;
  QStringList m_diagramLanguages;
  QSet<QString> m_headingIds;
  QString m_currentHeadingAnchor;
  QJsonArray m_pendingHeadings;
  QJsonArray m_pendingDiagrams;
  QString m_pendingCss;
  // Consume one grant per native listing; neither role classes nor caller
  // supplied metadata confer native execution/network authority.
  QHash<QString, QHash<QString, int>> m_nativeBodies;
  bool takeNativeBody(const QString &p_language, const QString &p_body);
  ImageRequest m_requestPlantUml;
  quint64 m_plantUmlEpoch = 0;
  QString m_previewScope;
  QString m_previewBody;

  QString m_pendingHtml;
  Position m_pendingPosition;
  bool m_contentRequested = false;
  bool m_htmlActionPending = false;
  bool m_hasPendingHtml = false;
  // Owned by dispatchHtml(), including across reentrant document resets.
  bool m_dispatchingHtml = false;

  struct TypstRequest {
    QString m_id;
    QString m_scope;
    QString m_source;
    QColor m_foreground;
    quint64 m_resetGeneration = 0;
    qsizetype m_sourceBytes = 0;
    bool m_display = false;
    bool m_markup = false;
  };
  vte::TypstFragmentRenderer *m_typstRenderer = nullptr;
  std::optional<TypstRequest> m_typstActive;
  QList<TypstRequest> m_typstQueue;
  // Includes detached cancellations until each one's terminal signal is emitted.
  QSet<QString> m_typstIds;
  qsizetype m_typstQueuedBytes = 0;
  // A cancelled owner can be gone while the facade still owes its terminal callback.
  bool m_typstInFlight = false;

  void deliverCommentSelection(const QString &p_generation, int p_start, int p_end,
                               const QString &p_reattachId);
  QString m_commentGeneration;
  QJsonArray m_commentRuns;
  QSet<QString> m_commentIds;
  // An opaque, single-use request token crosses the channel, never the reattach intent.
  quint64 m_commentSequence = 0;
  QString m_commentRequest;
  QString m_commentReattachId;
  bool m_commentCaptureEnabled = false;
  quint64 m_historyReplaySequence = 0;
  quint64 m_activeHistoryReplayId = 0;
};
} // namespace vnotex

#endif // RENDEREDDOCUMENTADAPTER_H
