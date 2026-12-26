#include "rendereddocumentadapter.h"

#include <QByteArrayView>
#include <QDateTime>
#include <QPointer>
#include <QStringView>
#include <QUrl>

#include <array>
#include <cmath>
#include <utility>

#include <core/logging.h>
#include <core/servicelocator.h>
#include <vtextedit/typstfragmentrenderer.h>
#include <vtextedit/typstruntime.h>

using namespace vnotex;

namespace {
constexpr qsizetype c_maxTypstSource = 64 * 1024;
constexpr qsizetype c_maxTypstQueuedSource = 2 * 1024 * 1024;
constexpr qsizetype c_maxTypstWaiting = 32;
constexpr qsizetype c_maxTypstSvg = 8 * 1024 * 1024;
constexpr qsizetype c_maxTypstError = 64 * 1024;
constexpr qreal c_maxTypstDimension = 16384;

// Count without an intermediate UTF-8 allocation, rejecting ill-formed Unicode and NUL.
qsizetype typstUtf8Size(const QString &p_text, qsizetype p_limit) {
  qsizetype bytes = 0;
  for (qsizetype idx = 0; idx < p_text.size(); ++idx) {
    const auto ch = p_text.at(idx);
    if (ch.isNull()) {
      return -1;
    }
    if (ch.isHighSurrogate() && idx + 1 < p_text.size() && p_text.at(idx + 1).isLowSurrogate()) {
      bytes += 4;
      ++idx;
    } else if (ch.isSurrogate()) {
      return -1;
    } else {
      const auto code = ch.unicode();
      bytes += code < 0x80 ? 1 : code < 0x800 ? 2 : 3;
    }
    if (bytes > p_limit) {
      return -1;
    }
  }
  return bytes;
}

QColor typstForeground(const QString &p_text) {
  if (p_text.size() != 9 || p_text.at(0) != QLatin1Char('#')) {
    return {};
  }
  quint32 rgba = 0;
  for (qsizetype idx = 1; idx < p_text.size(); ++idx) {
    const auto ch = p_text.at(idx).unicode();
    int digit = -1;
    if (ch >= '0' && ch <= '9') {
      digit = ch - '0';
    } else if (ch >= 'A' && ch <= 'F') {
      digit = ch - 'A' + 10;
    } else if (ch >= 'a' && ch <= 'f') {
      digit = ch - 'a' + 10;
    }
    if (digit < 0) {
      return {};
    }
    rgba = (rgba << 4) | static_cast<quint32>(digit);
  }
  // Web RGBA is not QColor's eight-digit ARGB string format.
  return QColor((rgba >> 24) & 0xff, (rgba >> 16) & 0xff, (rgba >> 8) & 0xff, rgba & 0xff);
}

QJsonObject typstFailure(const QString &p_error) {
  return {{QStringLiteral("svg"), QString()}, {QStringLiteral("widthPt"), 0},
          {QStringLiteral("heightPt"), 0},    {QStringLiteral("baselinePt"), 0},
          {QStringLiteral("pageCount"), 0},   {QStringLiteral("error"), p_error}};
}

QJsonObject typstResult(const vte::TypstFragmentRenderer::Result &p_result) {
  if (!p_result.isSuccess() && typstUtf8Size(p_result.m_error, c_maxTypstError) > 0) {
    return typstFailure(p_result.m_error);
  }
  const auto width = p_result.m_sizePt.width();
  const auto height = p_result.m_sizePt.height();
  const QByteArrayView svg(p_result.m_svg);
  if (!p_result.isSuccess() || svg.isEmpty() || svg.size() > c_maxTypstSvg || !svg.isValidUtf8() ||
      svg.contains('\0') || !std::isfinite(width) || !std::isfinite(height) ||
      !std::isfinite(p_result.m_baselinePt) || width <= 0 || height <= 0 ||
      width > c_maxTypstDimension || height > c_maxTypstDimension || p_result.m_pageCount <= 0) {
    return typstFailure(RenderedDocumentAdapter::tr("Typst returned an invalid result."));
  }
  return {{QStringLiteral("svg"), QString::fromUtf8(p_result.m_svg)},
          {QStringLiteral("widthPt"), width},
          {QStringLiteral("heightPt"), height},
          {QStringLiteral("baselinePt"), p_result.m_baselinePt},
          {QStringLiteral("pageCount"), p_result.m_pageCount},
          {QStringLiteral("error"), QString()}};
}

QString imageDataUrl(const QByteArray &p_data, const QString &p_mime) {
  if (p_data.isEmpty() || p_mime.isEmpty())
    return {};
  return QStringLiteral("data:%1;base64,%2").arg(p_mime, QString::fromLatin1(p_data.toBase64()));
}
} // namespace

RenderedDocumentAdapter::Position::Position(int p_lineNumber, const QString &p_anchor)
    : m_lineNumber(p_lineNumber), m_anchor(p_anchor) {}

QJsonObject RenderedDocumentAdapter::Position::toJson() const {
  QJsonObject obj;
  obj["lineNumber"] = m_lineNumber;
  obj["anchor"] = m_anchor;
  return obj;
}

RenderedDocumentAdapter::RenderedDocumentAdapter(ServiceLocator *p_services, QObject *p_parent)
    : WebViewAdapter(p_parent), m_services(p_services) {
  // Replay the current epoch once the page's WebChannel subscriptions are established.
  connect(this, &WebViewAdapter::ready, this,
          [this]() { emit imageViewInvalidated(m_imageViewEpoch); });
}

RenderedDocumentAdapter::~RenderedDocumentAdapter() {
  m_retiringTypst = true;
  m_contentRequested = false;
  m_typstActive.reset();
  m_typstQueue.clear();
  m_typstIds.clear();
  // Facade destruction suppresses callbacks and releases native work without waiting.
  delete m_typstRenderer;
}

void RenderedDocumentAdapter::setAsciiDoc(const QString &p_token,
                                          const vte::AsciiDocDocumentPtr &p_document,
                                          const vte::AsciiDocHtmlResult &p_result,
                                          int p_lineNumber) {
  if (!m_strictDocument || p_token.isEmpty() || !documentCurrent())
    return;
  if (!p_document || p_result.m_html.isNull() ||
      p_result.m_headingIds.size() != p_document->headings().size()) {
    const QPointer<RenderedDocumentAdapter> guard(this);
    invalidateDocument();
    if (guard && m_generation.isEmpty())
      emit workFailed(tr("AsciiDoc rendering failed."));
    return;
  }
  if (m_generation == p_token) {
    scrollToPosition({p_lineNumber, {}});
    return;
  }
  m_pendingCss = p_result.m_styleSheet;
  m_pendingHeadings = {};
  m_pendingDiagrams = {};
  m_headingIds.clear();
  m_currentHeadingAnchor.clear();
  const auto &headings = p_document->headings();
  for (qsizetype i = 0; i < headings.size(); ++i) {
    const auto &id = p_result.m_headingIds.at(i);
    if (id.isEmpty())
      continue;
    const auto &heading = headings.at(i);
    m_headingIds.insert(id);
    m_pendingHeadings.append(
        QJsonObject{{QStringLiteral("id"), id},
                    {QStringLiteral("line"), heading.m_line},
                    {QStringLiteral("level"), heading.m_documentTitle ? 1 : heading.m_level + 1}});
  }
  m_nativeBodies.clear();
  const auto &source = p_document->source();
  m_sourceLength = source.count(QLatin1Char('\n'));
  for (const auto &block : p_document->blocks()) {
    if (block.m_kind != vte::adoc::BlockKind::Source || block.m_language.isEmpty() ||
        block.m_bodyStart < block.m_start || block.m_bodyEnd <= block.m_bodyStart ||
        block.m_bodyEnd > block.m_end || block.m_bodyEnd > source.size())
      continue;
    const auto language = block.m_language.trimmed().toLower();
    if (!m_diagramLanguages.contains(language))
      continue;
    const bool plantUml =
        language == QStringLiteral("plantuml") || language == QStringLiteral("puml");
    if (plantUml && !m_requestPlantUml)
      continue;
    const auto body = source.sliced(block.m_bodyStart, block.m_bodyEnd - block.m_bodyStart);
    if (plantUml || language == QStringLiteral("typst"))
      ++m_nativeBodies[language][body];
    m_pendingDiagrams.append(QJsonObject{{QStringLiteral("language"), language},
                                         {QStringLiteral("line"), block.m_firstLine},
                                         {QStringLiteral("body"), body}});
  }
  setCommentRuns(p_token, p_result.m_commentRuns);
  publish(p_token, p_result.m_html, p_lineNumber);
}

bool RenderedDocumentAdapter::takeNativeBody(const QString &p_language, const QString &p_body) {
  auto bodies = m_nativeBodies.find(p_language);
  if (bodies == m_nativeBodies.end())
    return false;
  auto count = bodies->find(p_body);
  if (count == bodies->end())
    return false;
  if (--count.value() == 0)
    bodies->erase(count);
  return true;
}

void RenderedDocumentAdapter::requestDocumentImage(const QString &p_generation, const QString &p_id,
                                                   const QString &p_url) {
  if (!m_strictDocument || !acceptsWork(p_generation) || p_id.isEmpty() || !m_requestImage)
    return;
  const QPointer<RenderedDocumentAdapter> guard(this);
  const auto page = getResetGeneration();
  m_requestImage(
      p_url, [guard, page, p_generation, p_id](const QByteArray &p_data, const QString &p_mime) {
        if (guard && page == guard->getResetGeneration() && guard->acceptsWork(p_generation))
          emit guard->documentImageReady(p_generation, p_id, imageDataUrl(p_data, p_mime));
      });
}

void RenderedDocumentAdapter::requestDocumentPlantUml(const QString &p_generation,
                                                      const QString &p_id,
                                                      const QString &p_language,
                                                      const QString &p_body) {
  if (!m_strictDocument || !acceptsWork(p_generation) || p_id.isEmpty())
    return;
  if (!m_requestPlantUml ||
      (p_language != QStringLiteral("plantuml") && p_language != QStringLiteral("puml")) ||
      !takeNativeBody(p_language, p_body)) {
    emit documentPlantUmlReady(p_generation, p_id, {});
    return;
  }
  const QPointer<RenderedDocumentAdapter> guard(this);
  const auto page = getResetGeneration();
  const auto epoch = m_plantUmlEpoch;
  m_requestPlantUml(p_body, [guard, page, epoch, p_generation, p_id](const QByteArray &p_data,
                                                                     const QString &p_mime) {
    if (guard && page == guard->getResetGeneration() && guard->acceptsWork(p_generation))
      emit guard->documentPlantUmlReady(
          p_generation, p_id,
          epoch == guard->m_plantUmlEpoch ? imageDataUrl(p_data, p_mime) : QString());
  });
}

void RenderedDocumentAdapter::setDocumentHeading(const QString &p_generation,
                                                 const QString &p_anchor) {
  if (!m_strictDocument || !isInstalled(p_generation) || m_currentHeadingAnchor == p_anchor ||
      (!p_anchor.isEmpty() && !m_headingIds.contains(p_anchor)))
    return;
  m_currentHeadingAnchor = p_anchor;
  emit currentHeadingChanged();
}

void RenderedDocumentAdapter::activateLink(const QString &p_generation, const QString &p_url) {
  if (!isDocumentReady() || p_generation != m_generation) {
    return;
  }
  const QUrl url(p_url);
  if (m_protectedView) {
    if (url.isRelative() && !p_url.startsWith(QLatin1Char('/')) &&
        !p_url.startsWith(QLatin1Char('\\'))) {
      emit linkRequested(p_url);
    }
  } else {
    emit linkRequested(p_url);
  }
}

void RenderedDocumentAdapter::openImageView(const QString &p_generation, const QString &p_url,
                                            const QString &p_background, qint64 p_epoch) {
  if (!isDocumentReady() || p_generation != m_generation || p_url.isEmpty()) {
    return;
  }
  if (p_epoch >= 0 && static_cast<quint64>(p_epoch) != m_imageViewEpoch) {
    return;
  }
  emit imageViewRequested(p_url, p_background);
}

void RenderedDocumentAdapter::publish(QString p_generation, const QString &p_html,
                                      int p_lineNumber) {
  const bool cancelContent = std::exchange(m_contentRequested, false);
  m_generation = p_generation;
  m_finishedGeneration.clear();
  m_settledGeneration.clear();
  m_installedGeneration.clear();
  m_topLineNumber = -1;
  m_activeHistoryReplayId = 0;
  m_pendingHtml = p_html;
  m_pendingPosition = Position(p_lineNumber, {});
  m_hasPendingHtml = true;
  const auto resetGeneration = getResetGeneration();
  const QPointer<RenderedDocumentAdapter> guard(this);
  if (cancelContent) {
    emit contentReady(QString(), QString(), QString(), QString());
    if (!guard || guard->getResetGeneration() != resetGeneration) {
      return;
    }
  }
  if (p_generation != m_generation) {
    return;
  }
  if (!prepareDocument(p_generation) || !guard || guard->getResetGeneration() != resetGeneration ||
      p_generation != m_generation)
    return;
  retireTypst(QString(), true);
  if (!guard || guard->getResetGeneration() != resetGeneration || p_generation != m_generation) {
    return;
  }
  if (isReady() && !m_dispatchingHtml) {
    dispatchHtml(p_generation);
  } else if (!isReady() && !m_htmlActionPending) {
    // Bound readiness work to one action; only the latest fragment owns plaintext.
    m_htmlActionPending = true;
    pendAction([this]() {
      m_htmlActionPending = false;
      dispatchHtml(m_generation);
    });
  }
}

bool RenderedDocumentAdapter::prepareDocument(const QString &) {
  m_pageEpoch = getResetGeneration();
  return documentCurrent();
}

void RenderedDocumentAdapter::dispatchHtml(QString p_generation) {
  if (p_generation.isEmpty() || p_generation != m_generation || !isReady() || !m_hasPendingHtml ||
      m_dispatchingHtml) {
    return;
  }
  const auto html = std::exchange(m_pendingHtml, QString());
  const auto position = std::exchange(m_pendingPosition, {});
  m_hasPendingHtml = false;
  m_dispatchingHtml = true;
  const auto resetGeneration = getResetGeneration();
  const QPointer<RenderedDocumentAdapter> guard(this);
  qCDebug(lcPerfPreview) << "adapter HTML dispatched generation=" << p_generation
                         << "chars=" << html.size()
                         << "atMs=" << QDateTime::currentMSecsSinceEpoch();
  m_installedGeneration = p_generation;
  sendFragment(html, p_generation);
  if (!guard) {
    return;
  }
  if (guard->getResetGeneration() == resetGeneration && p_generation == m_generation) {
    scrollToPosition(position);
  }
  if (!guard) {
    return;
  }
  // Reset must not admit nested HTML while this signal is still being delivered.
  // Even after a reset, drain any fresh fragment queued by its receivers.
  m_dispatchingHtml = false;
  if (m_hasPendingHtml && isReady()) {
    const auto next = m_generation;
    QMetaObject::invokeMethod(this, [this, next]() { dispatchHtml(next); }, Qt::QueuedConnection);
  }
}

void RenderedDocumentAdapter::sendFragment(const QString &p_html, const QString &p_generation) {
  const auto css = std::exchange(m_pendingCss, {});
  const auto headings = std::exchange(m_pendingHeadings, {});
  const auto diagrams = std::exchange(m_pendingDiagrams, {});
  emit asciiDocUpdated(p_html, p_generation, css, headings, diagrams);
}

void RenderedDocumentAdapter::scrollToPosition(const Position &p_position) {
  if (p_position.m_lineNumber < 0 && p_position.m_anchor.isEmpty())
    return;
  if (m_strictDocument && m_hasPendingHtml) {
    m_pendingPosition = p_position;
    return;
  }
  dispatchPosition(p_position);
}

void RenderedDocumentAdapter::dispatchPosition(const Position &p_position) {
  if (!isInstalled(m_generation))
    return;
  const auto generation = m_generation;
  emit documentScrollRequested(generation, p_position.m_lineNumber, p_position.m_anchor);
}

void RenderedDocumentAdapter::setTopLineNumber(int p_lineNumber, const QString &p_generation) {
  if (isInstalled(p_generation) && p_lineNumber >= 0 && p_lineNumber <= m_sourceLength) {
    const bool changed = (m_topLineNumber != p_lineNumber);
    m_topLineNumber = p_lineNumber;
    if (changed && m_activeHistoryReplayId == 0) {
      emit topLineNumberChanged(m_topLineNumber);
    }
  }
}

quint64 RenderedDocumentAdapter::replayHistoryLine(int p_lineNumber) {
  if (p_lineNumber < 0 || !isDocumentReady()) {
    return 0;
  }
  m_activeHistoryReplayId = ++m_historyReplaySequence;
  emit historyReplayRequested(m_generation, m_activeHistoryReplayId, p_lineNumber);
  return m_activeHistoryReplayId;
}

void RenderedDocumentAdapter::acknowledgeHistoryReplay(const QString &p_generation,
                                                       quint64 p_requestId, int p_lineNumber) {
  if (!isInstalled(p_generation) || p_requestId == 0 || p_requestId != m_activeHistoryReplayId) {
    return;
  }
  m_activeHistoryReplayId = 0;
  if (p_lineNumber >= 0 && p_lineNumber <= m_sourceLength) {
    m_topLineNumber = p_lineNumber;
  }
  emit historyReplayCompleted(p_requestId, m_topLineNumber);
}

void RenderedDocumentAdapter::restorePersistentLine(int p_lineNumber) {
  if (p_lineNumber < 0 || !isDocumentReady()) {
    return;
  }
  // Do not save the provisional first viewport while Chromium maps the saved source line.
  m_topLineNumber = -1;
  if (m_strictDocument)
    scrollToPosition({p_lineNumber, {}});
  else
    emit persistentLineRequested(m_generation, p_lineNumber);
}

int RenderedDocumentAdapter::getTopLineNumber() const { return m_topLineNumber; }

void RenderedDocumentAdapter::scroll(bool p_up) { emit scrollRequested(p_up); }

void RenderedDocumentAdapter::setKeyPress(int p_key, bool p_ctrl, bool p_shift, bool p_meta) {
  emit keyPressed(p_key, p_ctrl, p_shift, p_meta);
}

void RenderedDocumentAdapter::zoom(bool p_zoomIn) { emit zoomed(p_zoomIn); }

bool RenderedDocumentAdapter::isInstalled(const QString &p_generation) const {
  return isReady() && m_pageEpoch == getResetGeneration() && !p_generation.isEmpty() &&
         p_generation == m_generation && p_generation == m_installedGeneration &&
         (!m_strictDocument || documentCurrent());
}

bool RenderedDocumentAdapter::acceptsWork(const QString &p_generation) const {
  return isInstalled(p_generation) && p_generation != m_settledGeneration;
}

bool RenderedDocumentAdapter::documentCurrent() const { return m_authorized && m_authorized(); }

bool RenderedDocumentAdapter::isDocumentReady() const {
  return isInstalled(m_generation) && m_finishedGeneration == m_generation && documentCurrent();
}

void RenderedDocumentAdapter::setWorkFinished(const QString &p_generation) {
  if (!acceptsWork(p_generation))
    return;
  if (!documentCurrent()) {
    setWorkCancelled(p_generation);
    return;
  }
  m_settledGeneration = p_generation;
  m_finishedGeneration = p_generation;
  finishDocument();
}

void RenderedDocumentAdapter::finishDocument() {
  m_nativeBodies.clear();
  if (m_commentGeneration == m_generation) {
    const QPointer<RenderedDocumentAdapter> guard(this);
    const auto generation = m_generation;
    const auto runs = m_commentRuns;
    emit commentRunsUpdated(generation, runs);
    if (!guard || !isDocumentReady() || generation != m_generation)
      return;
  }
  emit workFinished();
}

void RenderedDocumentAdapter::setWorkFailed(const QString &p_generation, const QString &p_error) {
  terminateWork(p_generation, p_error, false);
}

void RenderedDocumentAdapter::setWorkCancelled(const QString &p_generation) {
  terminateWork(p_generation, {}, true);
}

void RenderedDocumentAdapter::terminateWork(const QString &p_generation, const QString &p_error,
                                            bool p_cancelled) {
  if (!acceptsWork(p_generation))
    return;
  m_settledGeneration = p_generation;
  m_finishedGeneration.clear();
  const bool cancelContent = std::exchange(m_contentRequested, false);
  const auto epoch = getResetGeneration();
  const QPointer<RenderedDocumentAdapter> guard(this);
  cancelDocumentWork();
  if (!guard || epoch != getResetGeneration() || p_generation != m_generation)
    return;
  if (p_cancelled)
    emit workCancelled();
  else
    emit workFailed(p_error.isEmpty() ? tr("Document rendering failed.") : p_error);
  if (cancelContent && guard && epoch == getResetGeneration())
    emit contentReady(QString(), QString(), QString(), QString());
}

void RenderedDocumentAdapter::retireSavedContent() {
  if (std::exchange(m_contentRequested, false))
    emit contentReady(QString(), QString(), QString(), QString());
}

void RenderedDocumentAdapter::cancelDocumentWork() {
  m_nativeBodies.clear();
  retireTypst({}, true);
}

void RenderedDocumentAdapter::saveContent() {
  if (!isDocumentReady()) {
    emit contentReady(QString(), QString(), QString(), QString());
    return;
  }
  m_contentRequested = true;
  const auto generation = m_generation;
  emit contentRequested(generation);
}

void RenderedDocumentAdapter::setSavedContent(const QString &p_generation,
                                              const QString &p_headContent,
                                              const QString &p_styleContent,
                                              const QString &p_content,
                                              const QString &p_bodyClassList) {
  if (!m_contentRequested || !isDocumentReady() || p_generation != m_generation) {
    return;
  }
  m_contentRequested = false;
  emit contentReady(p_headContent, p_styleContent, p_content, p_bodyClassList);
}

void RenderedDocumentAdapter::onPdfRenderReady() { emit pdfRenderReady(); }

void RenderedDocumentAdapter::clearDocument() {
  m_activeHistoryReplayId = 0;
  m_generation.clear();
  m_finishedGeneration.clear();
  m_settledGeneration.clear();
  m_installedGeneration.clear();
  m_pendingHtml.clear();
  m_pendingPosition = {};
  m_sourceLength = 0;
  m_hasPendingHtml = false;
  m_topLineNumber = -1;
  m_pendingCss.clear();
  m_pendingHeadings = {};
  m_pendingDiagrams = {};
  m_headingIds.clear();
  m_currentHeadingAnchor.clear();
  m_nativeBodies.clear();
  retireComments();
}

void RenderedDocumentAdapter::invalidateDocument() {
  if (m_generation.isEmpty())
    return;
  const auto generation = m_generation;
  const auto page = getResetGeneration();
  const bool cancelContent = std::exchange(m_contentRequested, false);
  clearDocument();
  const QPointer<RenderedDocumentAdapter> guard(this);
  cancelDocumentWork();
  if (!guard || page != getResetGeneration())
    return;
  emit documentInvalidated(generation);
  if (guard && cancelContent && page == getResetGeneration())
    emit contentReady({}, {}, {}, {});
}

void RenderedDocumentAdapter::pageReset() {
  m_activeHistoryReplayId = 0;
  m_previewScope.clear();
  m_previewBody.clear();
}

void RenderedDocumentAdapter::reset() {
  // Block admission through all cancellation signals, including nested resets/unprotects.
  const bool retiring = std::exchange(m_retiringTypst, true);
  const bool cancelContent = std::exchange(m_contentRequested, false);
  clearDocument();
  // Base reset clears pending actions even if the page was already unready.
  m_htmlActionPending = false;
  setReady(false);
  m_pageEpoch = getResetGeneration();

  // Finish retiring state before cancellation receivers can publish a new document.
  const auto resetGeneration = getResetGeneration();
  const QPointer<RenderedDocumentAdapter> guard(this);
  pageReset();
  if (cancelContent && guard && guard->getResetGeneration() == resetGeneration) {
    emit contentReady(QString(), QString(), QString(), QString());
  }
  if (!guard) {
    return;
  }
  retireTypst();
  if (guard) {
    m_retiringTypst = retiring;
  }
}

void RenderedDocumentAdapter::failPage() {
  const QPointer<RenderedDocumentAdapter> guard(this);
  reset();
  if (guard)
    emit workFailed(tr("The document viewer is unavailable."));
}
void RenderedDocumentAdapter::retireComments(const QString &p_keepGeneration) {
  if (!p_keepGeneration.isEmpty() && m_commentGeneration == p_keepGeneration)
    return;
  m_commentGeneration.clear();
  m_commentRuns = {};
  m_commentIds.clear();
  m_commentRequest.clear();
  m_commentReattachId.clear();
  m_commentCaptureEnabled = false;
}

void RenderedDocumentAdapter::setCommentRuns(const QString &p_generation,
                                             const QJsonArray &p_runs) {
  if (p_generation == m_generation)
    return;
  retireComments();
  if (!m_protectedView && !p_generation.isEmpty() && !p_runs.isEmpty()) {
    m_commentGeneration = p_generation;
    m_commentRuns = p_runs;
  }
}

void RenderedDocumentAdapter::showCommentHighlights(const QJsonArray &p_ranges,
                                                    const QString &p_scrollId) {
  if (!isDocumentReady() || m_commentGeneration != m_generation)
    return;
  m_commentIds.clear();
  for (const auto &range : p_ranges)
    m_commentIds.insert(range.toObject().value(QStringLiteral("id")).toString());
  const auto generation = m_generation;
  emit commentHighlightsUpdated(generation, p_ranges, p_scrollId);
}

void RenderedDocumentAdapter::requestCommentSelection(const QString &p_reattachId) {
  if (!isDocumentReady() || m_protectedView)
    return;
  const auto generation = m_generation;
  if (m_commentGeneration != generation) {
    emit commentSelectionReady(generation, -1, -1, p_reattachId);
    return;
  }
  const auto request = QString::number(++m_commentSequence);
  m_commentRequest = request;
  m_commentReattachId = p_reattachId;
  emit commentSelectionRequested(generation, request);
}

void RenderedDocumentAdapter::reportCommentSelection(const QString &p_generation,
                                                     const QString &p_requestId, int p_start,
                                                     int p_end) {
  if (!isDocumentReady() || p_generation != m_generation || p_generation != m_commentGeneration ||
      p_requestId.isEmpty() || p_requestId != m_commentRequest)
    return;
  m_commentRequest.clear();
  const auto reattachId = std::exchange(m_commentReattachId, QString());
  deliverCommentSelection(p_generation, p_start, p_end, reattachId);
}

void RenderedDocumentAdapter::setCommentCaptureEnabled(bool p_enabled) {
  if (m_commentCaptureEnabled == p_enabled || !isDocumentReady() ||
      m_generation != m_commentGeneration || m_protectedView) {
    return;
  }
  m_commentCaptureEnabled = p_enabled;
  emit commentCaptureChanged(m_generation, p_enabled);
}

void RenderedDocumentAdapter::reportCommentGesture(const QString &p_generation, int p_start,
                                                   int p_end) {
  if (m_commentCaptureEnabled && isDocumentReady() && p_generation == m_generation &&
      p_generation == m_commentGeneration && !m_protectedView) {
    deliverCommentSelection(p_generation, p_start, p_end, {});
  }
}

void RenderedDocumentAdapter::deliverCommentSelection(const QString &p_generation, int p_start,
                                                      int p_end, const QString &p_reattachId) {
  // Treat page coordinates as untrusted. Both endpoints must be authored text boundaries,
  // not a delimiter, a surrogate midpoint or the middle of an encoded character.
  bool startValid = false;
  bool endValid = false;
  if (p_start >= 0 && p_start < p_end) {
    for (const auto &value : std::as_const(m_commentRuns)) {
      const auto run = value.toArray();
      const auto start = run.at(1).toInt();
      const auto end = run.at(2).toInt();
      if (end <= p_start || start >= p_end)
        continue;
      const auto boundary = [&](int p_offset) {
        if (run.at(4).isArray())
          return run.at(4).toArray().contains(p_offset);
        const auto text = run.at(3).toString();
        return p_offset == end || !text.at(p_offset - start).isLowSurrogate();
      };
      if (p_start >= start)
        startValid = boundary(p_start);
      if (p_end <= end)
        endValid = boundary(p_end);
      if (startValid && endValid)
        break;
    }
  }
  if (!startValid || !endValid)
    p_start = p_end = -1;
  emit commentSelectionReady(p_generation, p_start, p_end, p_reattachId);
}

void RenderedDocumentAdapter::activateComment(const QString &p_generation, const QString &p_id) {
  if (isDocumentReady() && p_generation == m_generation && p_generation == m_commentGeneration &&
      !p_id.isEmpty() && m_commentIds.contains(p_id))
    emit commentActivated(p_generation, p_id);
}

bool RenderedDocumentAdapter::isTypstAuthorized() const {
  if (m_strictDocument)
    return isReady() && m_pageEpoch == getResetGeneration() && documentCurrent();
  return !m_protectedView || (m_protectedTypstAuthorization && m_protectedTypstAuthorization());
}

void RenderedDocumentAdapter::setPreviewJob(const QString &p_scope, const QString &p_body) {
  const auto retired = std::exchange(m_previewScope, p_scope);
  m_previewBody = p_body;
  if (!retired.isEmpty())
    retireTypst(retired);
}

void RenderedDocumentAdapter::renderTypstBlock(const QString &p_id, const QString &p_scope,
                                               const QString &p_source,
                                               const QString &p_foreground) {
  enqueueTypst(p_id, p_scope, p_source, false, p_foreground, true);
}

void RenderedDocumentAdapter::enqueueTypst(const QString &p_id, const QString &p_scope,
                                           const QString &p_source, bool p_display,
                                           const QString &p_foreground, bool p_markup) {
  // A rejection with a duplicate ID would steal the original request's completion.
  if (m_typstIds.contains(p_id)) {
    return;
  }
  if (m_retiringTypst || !isTypstAuthorized()) {
    emit typstReady(p_id, typstFailure(tr("Typst is unavailable in this view.")));
    return;
  }
  const bool readerScope = p_scope.startsWith(QLatin1String("reader:")) &&
                           !m_generation.isEmpty() &&
                           QStringView(p_scope).mid(7) == QStringView(m_generation);
  const bool previewScope = p_scope.startsWith(QLatin1String("preview:")) && p_scope.size() > 8;
  if (p_id.isEmpty() || p_id.size() > 128 || p_scope.isEmpty() || p_scope.size() > 256 ||
      (!readerScope && !previewScope)) {
    emit typstReady(p_id, typstFailure(tr("Invalid Typst request identity or scope.")));
    return;
  }
  if (m_strictDocument) {
    const bool authorized =
        readerScope
            ? acceptsWork(m_generation) && takeNativeBody(QStringLiteral("typst"), p_source)
            : p_scope == m_previewScope && !m_previewBody.isEmpty() && m_previewBody == p_source;
    if (!authorized) {
      emit typstReady(p_id, typstFailure(tr("Typst is unavailable in this view.")));
      return;
    }
    if (previewScope)
      m_previewBody.clear();
  }
  const auto foreground = typstForeground(p_foreground);
  if (!foreground.isValid()) {
    emit typstReady(p_id, typstFailure(tr("Invalid Typst foreground.")));
    return;
  }
  // CRLF can occupy twice the normalized library bound; do not copy unbounded input.
  if (p_source.size() > 2 * c_maxTypstSource) {
    emit typstReady(p_id, typstFailure(tr("Invalid or oversized Typst source.")));
    return;
  }
  auto source = p_source;
  source.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  source.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  const auto sourceBytes = typstUtf8Size(source, c_maxTypstSource);
  if (sourceBytes <= 0 || QStringView(source).trimmed().isEmpty()) {
    emit typstReady(p_id, typstFailure(tr("Invalid or oversized Typst source.")));
    return;
  }
  if (!m_typstRenderer) {
    auto *runtime = m_services ? m_services->get<vte::TypstRuntime>() : nullptr;
    if (!runtime || !runtime->isAvailable()) {
      emit typstReady(p_id, typstFailure(tr("Typst runtime is unavailable.")));
      return;
    }
    m_typstRenderer = new vte::TypstFragmentRenderer(runtime, this);
    connect(m_typstRenderer, &vte::TypstFragmentRenderer::finished, this,
            [this](const vte::TypstFragmentRenderer::Result &p_result) {
              m_typstInFlight = false;
              auto request = std::exchange(m_typstActive, std::nullopt);
              const QPointer<RenderedDocumentAdapter> guard(this);
              // Always drain, even if cancellation already removed the active owner.
              // Reserve its ID until publication so a nested signal cannot steal it.
              startNextTypst();
              if (!guard || !request) {
                return;
              }
              const bool currentReader =
                  !request->m_scope.startsWith(QLatin1String("reader:")) ||
                  QStringView(request->m_scope).mid(7) == QStringView(m_generation);
              const auto result = request->m_resetGeneration == getResetGeneration() &&
                                          currentReader && !m_retiringTypst && isTypstAuthorized()
                                      ? typstResult(p_result)
                                      : typstFailure(tr("Typst rendering was cancelled."));
              m_typstIds.remove(request->m_id);
              emit typstReady(request->m_id, result);
            });
  }
  if (m_typstQueue.size() >= c_maxTypstWaiting ||
      sourceBytes > c_maxTypstQueuedSource - m_typstQueuedBytes) {
    emit typstReady(p_id, typstFailure(tr("Typst render queue is full.")));
    return;
  }
  TypstRequest request;
  request.m_id = p_id;
  request.m_scope = p_scope;
  request.m_source = std::move(source);
  request.m_foreground = foreground;
  request.m_resetGeneration = getResetGeneration();
  request.m_sourceBytes = sourceBytes;
  request.m_display = p_display;
  request.m_markup = p_markup;
  m_typstIds.insert(p_id);
  m_typstQueuedBytes += sourceBytes;
  m_typstQueue.append(std::move(request));
  startNextTypst();
}

void RenderedDocumentAdapter::startNextTypst() {
  if (m_typstInFlight || m_retiringTypst) {
    return;
  }
  while (!m_typstQueue.isEmpty()) {
    auto request = m_typstQueue.takeFirst();
    m_typstQueuedBytes -= request.m_sourceBytes;
    const bool staleReader = request.m_scope.startsWith(QLatin1String("reader:")) &&
                             QStringView(request.m_scope).mid(7) != QStringView(m_generation);
    if (request.m_resetGeneration != getResetGeneration() || staleReader || !isTypstAuthorized()) {
      m_typstIds.remove(request.m_id);
      const QPointer<RenderedDocumentAdapter> guard(this);
      emit typstReady(request.m_id, typstFailure(tr("Typst rendering was cancelled.")));
      if (!guard || m_typstInFlight || m_retiringTypst) {
        return;
      }
      continue;
    }
    m_typstActive = std::move(request);
    m_typstInFlight = true;
    const auto &active = *m_typstActive;
    const bool accepted =
        active.m_markup ? m_typstRenderer->renderMarkupToSvg(active.m_source, active.m_foreground,
                                                             m_protectedView || m_strictDocument)
                        : m_typstRenderer->renderMathToSvg(active.m_source, active.m_display,
                                                           active.m_foreground, m_protectedView);
    if (accepted) {
      // Only native work needs the source now; retain identity, not another source copy.
      m_typstActive->m_source.clear();
      return;
    }
    // Busy accepts nothing. Its existing callback still owns the flight barrier,
    // never this rejected ID, and will drain any remaining queued work.
    const auto id = std::move(m_typstActive->m_id);
    m_typstActive.reset();
    m_typstIds.remove(id);
    emit typstReady(id, typstFailure(tr("Typst renderer is busy.")));
    return;
  }
}

void RenderedDocumentAdapter::cancelTypst(const QString &p_scope) {
  if (!p_scope.isEmpty() && p_scope.size() <= 256) {
    retireTypst(p_scope);
  }
}

void RenderedDocumentAdapter::retireTypst(const QString &p_scope, bool p_readersOnly) {
  if (!m_typstActive && m_typstQueue.isEmpty()) {
    return;
  }
  const auto matches = [&p_scope, p_readersOnly](const TypstRequest &p_request) {
    return p_readersOnly ? p_request.m_scope.startsWith(QLatin1String("reader:"))
                         : p_scope.isEmpty() || p_request.m_scope == p_scope;
  };
  std::array<QString, c_maxTypstWaiting + 1> ids;
  qsizetype count = 0;
  const bool cancelActive = m_typstActive && matches(*m_typstActive);
  if (cancelActive) {
    ids[count++] = std::move(m_typstActive->m_id);
    m_typstActive.reset();
  }
  for (auto it = m_typstQueue.begin(); it != m_typstQueue.end();) {
    if (matches(*it)) {
      m_typstQueuedBytes -= it->m_sourceBytes;
      ids[count++] = std::move(it->m_id);
      it = m_typstQueue.erase(it);
    } else {
      ++it;
    }
  }
  const QPointer<RenderedDocumentAdapter> guard(this);
  if (cancelActive) {
    // Clear ownership first and cancel before signals can submit replacement work.
    // Keep m_typstInFlight until the facade's asynchronous terminal callback.
    m_typstRenderer->cancel();
  }
  const auto result = typstFailure(tr("Typst rendering was cancelled."));
  for (qsizetype idx = 0; idx < count; ++idx) {
    const auto &id = ids[idx];
    m_typstIds.remove(id);
    emit typstReady(id, result);
    if (!guard) {
      return;
    }
  }
  startNextTypst();
}
