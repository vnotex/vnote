#include "markdownvieweradapter.h"

#include <QByteArrayView>
#include <QDateTime>
#include <QMap>
#include <QPointer>
#include <QStringView>
#include <QUrl>

#include <array>
#include <charconv>
#include <cmath>
#include <utility>

#include "../outlineprovider.h"
#include "graphvizhelper.h"
#include "plantumlhelper.h"
#include <controllers/codeblockhighlightcontroller.h>
#include <core/fileopensettings.h>
#include <core/logging.h>
#include <core/servicelocator.h>
#include <gui/services/themeservice.h>
#include <gui/utils/imageutils.h>
#include <utils/sectionnumberutils.h>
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
    return typstFailure(MarkdownViewerAdapter::tr("Typst returned an invalid result."));
  }
  return {{QStringLiteral("svg"), QString::fromUtf8(p_result.m_svg)},
          {QStringLiteral("widthPt"), width},
          {QStringLiteral("heightPt"), height},
          {QStringLiteral("baselinePt"), p_result.m_baselinePt},
          {QStringLiteral("pageCount"), p_result.m_pageCount},
          {QStringLiteral("error"), QString()}};
}
} // namespace

MarkdownViewerAdapter::Position::Position(int p_lineNumber, const QString &p_anchor)
    : m_lineNumber(p_lineNumber), m_anchor(p_anchor) {}

QJsonObject MarkdownViewerAdapter::Position::toJson() const {
  QJsonObject obj;
  obj["lineNumber"] = m_lineNumber;
  obj["anchor"] = m_anchor;
  return obj;
}

MarkdownViewerAdapter::Heading::Heading(const QString &p_name, int p_level, const QString &p_anchor)
    : m_name(p_name), m_level(p_level), m_anchor(p_anchor) {}

MarkdownViewerAdapter::Heading MarkdownViewerAdapter::Heading::fromJson(const QJsonObject &p_obj) {
  return Heading(p_obj.value(QStringLiteral("name")).toString(),
                 p_obj.value(QStringLiteral("level")).toInt(),
                 p_obj.value(QStringLiteral("anchor")).toString());
}

MarkdownViewerAdapter::MarkdownViewerAdapter(QObject *p_parent) : WebViewAdapter(p_parent) {
  initializeSyntaxHighlighting();
}

MarkdownViewerAdapter::MarkdownViewerAdapter(ServiceLocator &p_services, QObject *p_parent)
    : WebViewAdapter(p_parent), m_services(&p_services) {
  initializeSyntaxHighlighting();
}

MarkdownViewerAdapter::~MarkdownViewerAdapter() {
  m_retiringTypst = true;
  m_contentRequested = false;
  delete m_codeHighlightController;
  m_typstActive.reset();
  m_typstQueue.clear();
  m_typstIds.clear();
  // Facade destruction suppresses callbacks and releases native work without waiting.
  delete m_typstRenderer;
}

void MarkdownViewerAdapter::setProtectedView(bool p_protected) {
  if (m_protectedView == p_protected) {
    return;
  }
  m_protectedView = p_protected;
  m_source.clear();
  m_finishedGeneration.clear();
  retireComments();
  // A protection transition never carries formulas or authorization into another mode.
  const QPointer<MarkdownViewerAdapter> guard(this);
  m_codeHighlightController->setProtectedView(p_protected);
  if (!guard)
    return;
  revokeProtectedTypst();
  if (guard)
    retireSavedContent();
}

void MarkdownViewerAdapter::setProtectedTypstAuthorization(std::function<bool()> p_authorize) {
  if (!m_protectedView || m_retiringTypst) {
    return;
  }
  const QPointer<MarkdownViewerAdapter> guard(this);
  revokeProtectedTypst();
  if (guard && m_protectedView) {
    m_protectedTypstAuthorization = std::move(p_authorize);
  }
}

void MarkdownViewerAdapter::revokeProtectedTypst() {
  m_protectedTypstAuthorization = {};
  const bool retiring = std::exchange(m_retiringTypst, true);
  const QPointer<MarkdownViewerAdapter> guard(this);
  retireTypst();
  if (guard) {
    m_retiringTypst = retiring;
  }
}

bool MarkdownViewerAdapter::isTypstAuthorized() const {
  return !m_protectedView || (m_protectedTypstAuthorization && m_protectedTypstAuthorization());
}

void MarkdownViewerAdapter::initializeSyntaxHighlighting() {
  auto *themes = m_services ? m_services->get<ThemeService>() : nullptr;
  const auto theme = vte::SyntaxHighlighting::resolveTheme(
      themes ? themes->getMarkdownEditorHighlightTheme() : QString(),
      themes && themes->getBaseBackground().lightness() < 128);
  m_codeHighlightController = new CodeBlockHighlightController(m_services, theme, this);
  connect(m_codeHighlightController, &CodeBlockHighlightController::highlighted, this,
          [this](const QString &p_id, const QString &p_generation, const QJsonObject &p_result) {
            if (!isReady() || m_syntaxPageEpoch != getResetGeneration())
              return;
            // Old-generation cancellations must drain the still-live browser round;
            // source/token-bearing replies may only reach the installed current document.
            if (p_result.value(QStringLiteral("status")) != QStringLiteral("cancelled") &&
                (p_generation != m_generation || p_generation != m_installedGeneration))
              return;
            emit codeBlocksHighlighted(p_id, p_generation, p_result);
          });
}

void MarkdownViewerAdapter::setSyntaxHighlightTheme(
    const vte::SyntaxHighlighting::ThemeSnapshot &p_theme) {
  m_finishedGeneration.clear();
  const QPointer<MarkdownViewerAdapter> guard(this);
  m_codeHighlightController->setTheme(p_theme);
  if (guard)
    retireSavedContent();
}

QString MarkdownViewerAdapter::syntaxStyleSheet() const {
  return m_codeHighlightController->styleSheet();
}

void MarkdownViewerAdapter::setProtectedSyntaxContext(const Buffer2 &p_buffer,
                                                      std::function<bool()> p_authorize) {
  if (!m_protectedView)
    return;
  m_finishedGeneration.clear();
  const QPointer<MarkdownViewerAdapter> guard(this);
  m_codeHighlightController->setProtectedContext(p_buffer, std::move(p_authorize));
  if (guard)
    retireSavedContent();
}

void MarkdownViewerAdapter::revokeProtectedSyntax() {
  if (!m_protectedView)
    return;
  m_finishedGeneration.clear();
  const QPointer<MarkdownViewerAdapter> guard(this);
  m_codeHighlightController->revokeProtected();
  if (guard)
    retireSavedContent();
}

void MarkdownViewerAdapter::highlightCodeBlocks(const QString &p_requestId,
                                                const QString &p_generation,
                                                const QJsonArray &p_blocks) {
  if (!isReady() || m_syntaxPageEpoch != getResetGeneration())
    return;
  if (p_generation.isEmpty() || p_generation != m_generation ||
      p_generation != m_installedGeneration || p_generation == m_settledGeneration) {
    emit codeBlocksHighlighted(p_requestId, p_generation,
                               {{QStringLiteral("status"), QStringLiteral("cancelled")},
                                {QStringLiteral("blocks"), QJsonArray()},
                                {QStringLiteral("themeClass"), QString()},
                                {QStringLiteral("css"), QString()},
                                {QStringLiteral("error"), QString()}});
    return;
  }
  m_codeHighlightController->highlight(p_requestId, p_generation, p_blocks);
}

QString MarkdownViewerAdapter::protectedImageUrl(const QString &p_url) {
  if (!m_protectedView || p_url.size() > 32 * 1024 * 1024 ||
      !p_url.startsWith(QLatin1String("data:image/"), Qt::CaseInsensitive)) {
    return QString();
  }
  const int comma = p_url.indexOf(QLatin1Char(','));
  if (comma < 0) {
    return QString();
  }
  const auto header = p_url.left(comma);
  const auto encoded = p_url.mid(comma + 1).toLatin1();
  auto input = header.endsWith(QLatin1String(";base64"), Qt::CaseInsensitive)
                   ? QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors)
                   : QByteArray::fromPercentEncoding(encoded);
  QByteArray data;
  QByteArray mime;
  const bool valid = ImageUtils::protectedImageData(input, data, mime);
  input.fill(0);
  if (!valid) {
    return QString();
  }
  const auto result = QStringLiteral("data:%1;base64,%2")
                          .arg(QString::fromLatin1(mime), QString::fromLatin1(data.toBase64()));
  data.fill(0);
  return result;
}

void MarkdownViewerAdapter::activateLink(const QString &p_generation, const QString &p_url) {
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

void MarkdownViewerAdapter::setBaseUrl(const QString &p_baseUrl) {
  if (p_baseUrl.isEmpty()) {
    return;
  }
  if (isReady()) {
    emit baseUrlUpdated(p_baseUrl);
  } else {
    pendAction([this, p_baseUrl]() { emit baseUrlUpdated(p_baseUrl); });
  }
}

void MarkdownViewerAdapter::pushSectionNumberOptions() {
  if (isReady()) {
    emit sectionNumberOptionsPushed(getSectionNumberOptions());
  } else {
    pendAction([this]() { emit sectionNumberOptionsPushed(getSectionNumberOptions()); });
  }
}

void MarkdownViewerAdapter::retireComments() {
  m_commentGeneration.clear();
  m_commentRuns = {};
  m_commentIds.clear();
  m_commentRequest.clear();
  m_commentReattachId.clear();
  m_commentCaptureEnabled = false;
}

void MarkdownViewerAdapter::setCommentRuns(const QString &p_generation, const QJsonArray &p_runs) {
  if (p_generation == m_generation)
    return;
  retireComments();
  if (!m_protectedView && !p_generation.isEmpty() && !p_runs.isEmpty()) {
    m_commentGeneration = p_generation;
    m_commentRuns = p_runs;
  }
}

void MarkdownViewerAdapter::showCommentHighlights(const QJsonArray &p_ranges,
                                                  const QString &p_scrollId) {
  if (!isDocumentReady() || m_commentGeneration != m_generation)
    return;
  m_commentIds.clear();
  for (const auto &range : p_ranges)
    m_commentIds.insert(range.toObject().value(QStringLiteral("id")).toString());
  const auto generation = m_generation;
  emit commentHighlightsUpdated(generation, p_ranges, p_scrollId);
}

void MarkdownViewerAdapter::requestCommentSelection(const QString &p_reattachId) {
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

void MarkdownViewerAdapter::reportCommentSelection(const QString &p_generation,
                                                   const QString &p_requestId, int p_start,
                                                   int p_end) {
  if (!isDocumentReady() || p_generation != m_generation || p_generation != m_commentGeneration ||
      p_requestId.isEmpty() || p_requestId != m_commentRequest)
    return;
  m_commentRequest.clear();
  const auto reattachId = std::exchange(m_commentReattachId, QString());
  deliverCommentSelection(p_generation, p_start, p_end, reattachId);
}

void MarkdownViewerAdapter::setCommentCaptureEnabled(bool p_enabled) {
  if (m_commentCaptureEnabled == p_enabled || !isDocumentReady() ||
      m_generation != m_commentGeneration || m_protectedView) {
    return;
  }
  m_commentCaptureEnabled = p_enabled;
  emit commentCaptureChanged(m_generation, p_enabled);
}

void MarkdownViewerAdapter::reportCommentGesture(const QString &p_generation, int p_start,
                                                 int p_end) {
  if (m_commentCaptureEnabled && isDocumentReady() && p_generation == m_generation &&
      p_generation == m_commentGeneration && !m_protectedView) {
    deliverCommentSelection(p_generation, p_start, p_end, {});
  }
}

void MarkdownViewerAdapter::deliverCommentSelection(const QString &p_generation, int p_start,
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

void MarkdownViewerAdapter::activateComment(const QString &p_generation, const QString &p_id) {
  if (isDocumentReady() && p_generation == m_generation && p_generation == m_commentGeneration &&
      !p_id.isEmpty() && m_commentIds.contains(p_id))
    emit commentActivated(p_generation, p_id);
}

void MarkdownViewerAdapter::setRenderedHtml(QString p_generation, const QString &p_html,
                                            int p_lineNumber, const QByteArray &p_source) {
  if (p_generation.isEmpty()) {
    return;
  }
  if (p_generation == m_generation) {
    scrollToPosition(Position(p_lineNumber, QString()));
    return;
  }
  const bool cancelContent = std::exchange(m_contentRequested, false);
  m_generation = p_generation;
  if (m_commentGeneration != p_generation)
    retireComments();
  m_finishedGeneration.clear();
  m_settledGeneration.clear();
  m_installedGeneration.clear();
  m_topLineNumber = -1;
  m_pendingHtml = p_html;
  m_source = p_source;
  m_pendingLineNumber = p_lineNumber;
  m_hasPendingHtml = true;
  const auto resetGeneration = getResetGeneration();
  const QPointer<MarkdownViewerAdapter> guard(this);
  if (cancelContent) {
    emit contentReady(QString(), QString(), QString(), QString());
    if (!guard || guard->getResetGeneration() != resetGeneration) {
      return;
    }
  }
  if (p_generation != m_generation) {
    return;
  }
  if (m_syntaxPageEpoch != resetGeneration) {
    m_codeHighlightController->resetPage();
    m_syntaxPageEpoch = resetGeneration;
  }
  m_codeHighlightController->setDocument(p_generation);
  if (!guard || guard->getResetGeneration() != resetGeneration || p_generation != m_generation)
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

void MarkdownViewerAdapter::dispatchHtml(QString p_generation) {
  if (p_generation.isEmpty() || p_generation != m_generation || !isReady() || !m_hasPendingHtml ||
      m_dispatchingHtml) {
    return;
  }
  const auto html = std::exchange(m_pendingHtml, QString());
  const auto line = std::exchange(m_pendingLineNumber, -1);
  m_hasPendingHtml = false;
  m_dispatchingHtml = true;
  const auto resetGeneration = getResetGeneration();
  const QPointer<MarkdownViewerAdapter> guard(this);
  qCDebug(lcPerfPreview) << "adapter HTML dispatched generation=" << p_generation
                         << "chars=" << html.size()
                         << "atMs=" << QDateTime::currentMSecsSinceEpoch();
  m_installedGeneration = p_generation;
  emit htmlUpdated(html, p_generation);
  if (!guard) {
    return;
  }
  if (guard->getResetGeneration() == resetGeneration && p_generation == m_generation) {
    scrollToPosition(Position(line, QString()));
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

void MarkdownViewerAdapter::scrollToLine(int p_lineNumber) {
  if (p_lineNumber == -1) {
    return;
  }

  if (isReady()) {
    m_topLineNumber = p_lineNumber;
    emit editLineNumberUpdated(p_lineNumber);
  } else {
    pendAction(std::bind(&MarkdownViewerAdapter::scrollToLine, this, p_lineNumber));
  }
}

void MarkdownViewerAdapter::setTopLineNumber(int p_lineNumber, const QString &p_generation) {
  if (!isReady() || p_generation.isEmpty() || p_generation != m_generation ||
      p_generation != m_installedGeneration || p_lineNumber < 0 || p_lineNumber > m_source.size()) {
    return;
  }
  m_topLineNumber = p_lineNumber;
}

void MarkdownViewerAdapter::restorePersistentLine(int p_lineNumber) {
  if (p_lineNumber < 0 || !isDocumentReady()) {
    return;
  }
  // Do not save the provisional first viewport while Chromium maps the saved source line.
  m_topLineNumber = -1;
  emit persistentLineRequested(m_generation, p_lineNumber);
}

void MarkdownViewerAdapter::scrollToPosition(const Position &p_pos) {
  if (p_pos.m_lineNumber >= 0) {
    scrollToLine(p_pos.m_lineNumber);
  } else {
    // Anchor.
    scrollToAnchor(p_pos.m_anchor);
  }
}

bool MarkdownViewerAdapter::navigateToSourcePosition(const SourcePosition &p_position) {
  if (!isDocumentReady() || !p_position.isValid() || m_source.isNull()) {
    return false;
  }

  // Canonical offsets exclude one BOM and count each line ending once. Columns
  // still address the original UTF-8 bytes retained with this rendered generation.
  const auto *bytes = reinterpret_cast<const unsigned char *>(m_source.constData());
  const auto size = m_source.size();
  qsizetype index = size >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf ? 3 : 0;
  qsizetype offset = 0;
  qsizetype line = 1;
  qsizetype column = index + 1;
  qsizetype startLine = 0;
  qsizetype startColumn = 0;
  qsizetype endLine = 0;
  qsizetype endColumn = 0;
  for (;;) {
    if (offset == p_position.m_start) {
      startLine = line;
      startColumn = column;
    }
    if (offset == p_position.m_end) {
      break;
    }
    if (index == size) {
      return false;
    }

    const auto first = bytes[index];
    int byteCount = 1;
    int units = 1;
    const bool newline = first == '\r' || first == '\n';
    if (first == '\r' && index + 1 < size && bytes[index + 1] == '\n') {
      byteCount = 2;
    } else if (first >= 0x80) {
      uint scalar;
      if (first >= 0xc2 && first <= 0xdf) {
        byteCount = 2;
        scalar = first & 0x1f;
      } else if (first >= 0xe0 && first <= 0xef) {
        byteCount = 3;
        scalar = first & 0x0f;
      } else if (first >= 0xf0 && first <= 0xf4) {
        byteCount = 4;
        scalar = first & 0x07;
      } else {
        return false;
      }
      if (size - index < byteCount) {
        return false;
      }
      for (int part = 1; part < byteCount; ++part) {
        const auto next = bytes[index + part];
        if ((next & 0xc0) != 0x80) {
          return false;
        }
        scalar = (scalar << 6) | (next & 0x3f);
      }
      if ((byteCount == 3 && scalar < 0x800) || (byteCount == 4 && scalar < 0x10000) ||
          (scalar >= 0xd800 && scalar <= 0xdfff) || scalar > 0x10ffff) {
        return false;
      }
      units = scalar > 0xffff ? 2 : 1;
    }
    if (offset + units > p_position.m_end) {
      return false;
    }
    endLine = line;
    endColumn = column + byteCount - 1;
    index += byteCount;
    offset += units;
    if (newline) {
      ++line;
      column = 1;
    } else {
      column += byteCount;
    }
  }
  // A skipped start is the middle of a UTF-16 surrogate pair.
  if (startLine == 0) {
    return false;
  }
  QString sourcepos;
  if (p_position.m_start != p_position.m_end) {
    // Four signed 64-bit coordinates and separators fit without a terminator.
    std::array<char, 80> coordinates;
    auto *out = coordinates.data();
    auto *const end = coordinates.data() + coordinates.size();
    out = std::to_chars(out, end, startLine).ptr;
    *out++ = ':';
    out = std::to_chars(out, end, startColumn).ptr;
    *out++ = '-';
    out = std::to_chars(out, end, endLine).ptr;
    *out++ = ':';
    out = std::to_chars(out, end, endColumn).ptr;
    sourcepos = QString::fromLatin1(coordinates.data(), out - coordinates.data());
  }
  // Signal delivery may retire or delete the adapter; retain no references into it.
  const auto generation = m_generation;
  emit sourcePositionRequested(generation, sourcepos, static_cast<int>(startLine - 1));
  return true;
}

int MarkdownViewerAdapter::getTopLineNumber() const { return m_topLineNumber; }

void MarkdownViewerAdapter::setHeadings(const QJsonArray &p_headings, bool p_hasSectionNumber) {
  QVector<Heading> headings;
  headings.reserve(p_headings.size());
  for (auto const &arr : p_headings) {
    headings.push_back(MarkdownViewerAdapter::Heading::fromJson(arr.toObject()));
  }

  OutlineProvider::makePerfectHeadings(headings, m_headings);
  m_headingsHaveSectionNumber = !m_headings.isEmpty() && p_hasSectionNumber;
  m_currentHeadingIndex = -1;

  emit headingsChanged();
}

void MarkdownViewerAdapter::setCurrentHeadingAnchor(int p_index, const QString &p_anchor) {
  m_currentHeadingIndex = -1;
  if (p_index > -1) {
    for (int i = p_index; i < m_headings.size(); ++i) {
      if (m_headings[i].m_anchor == p_anchor) {
        m_currentHeadingIndex = i;
        break;
      }
    }
  }

  emit currentHeadingChanged();
}

const QVector<MarkdownViewerAdapter::Heading> &MarkdownViewerAdapter::getHeadings() const {
  return m_headings;
}

int MarkdownViewerAdapter::getCurrentHeadingIndex() const { return m_currentHeadingIndex; }

QJsonObject MarkdownViewerAdapter::getSectionNumberOptions() const {
  return {{QStringLiteral("enabled"), m_autoSectionNumberEnabled},
          {QStringLiteral("pattern"), m_sectionNumberPattern},
          {QStringLiteral("detectHeading1ForSectionNumber"), m_detectHeading1ForSectionNumber}};
}

void MarkdownViewerAdapter::setSectionNumberOptions(bool p_enabled, const QString &p_pattern,
                                                    bool p_detectHeading1ForSectionNumber) {
  const auto pattern = SectionNumberUtils::normalizePattern(p_pattern);
  if (m_autoSectionNumberEnabled == p_enabled && m_sectionNumberPattern == pattern &&
      m_detectHeading1ForSectionNumber == p_detectHeading1ForSectionNumber) {
    return;
  }
  m_autoSectionNumberEnabled = p_enabled;
  m_sectionNumberPattern = pattern;
  m_detectHeading1ForSectionNumber = p_detectHeading1ForSectionNumber;
  emit sectionNumberOptionsChanged();
}

bool MarkdownViewerAdapter::getHeadingsHaveSectionNumber() const {
  return m_headingsHaveSectionNumber;
}

void MarkdownViewerAdapter::scrollToHeading(int p_idx) {
  if (p_idx < 0 || p_idx >= m_headings.size()) {
    return;
  }

  if (m_headings[p_idx].m_anchor.isEmpty()) {
    return;
  }

  scrollToPosition(Position(-1, m_headings[p_idx].m_anchor));
}

void MarkdownViewerAdapter::scrollToAnchor(const QString &p_anchor) {
  if (p_anchor.isEmpty()) {
    return;
  }
  Q_ASSERT(isReady());
  m_currentHeadingIndex = -1;
  emit anchorScrollRequested(p_anchor);
}

void MarkdownViewerAdapter::scroll(bool p_up) { emit scrollRequested(p_up); }

void MarkdownViewerAdapter::setKeyPress(int p_key, bool p_ctrl, bool p_shift, bool p_meta) {
  emit keyPressed(p_key, p_ctrl, p_shift, p_meta);
}

void MarkdownViewerAdapter::zoom(bool p_zoomIn) { emit zoomed(p_zoomIn); }

void MarkdownViewerAdapter::setCrossCopyTargets(const QJsonArray &p_targets) {
  m_crossCopyTargets.clear();
  for (const auto &target : p_targets) {
    m_crossCopyTargets << target.toString();
  }
}

const QStringList &MarkdownViewerAdapter::getCrossCopyTargets() const { return m_crossCopyTargets; }

QString MarkdownViewerAdapter::getCrossCopyTargetDisplayName(const QString &p_target) const {
  static QMap<QString, QString> maps;
  if (maps.isEmpty()) {
    maps.insert("No Background", tr("No Background"));
    maps.insert("Evernote", tr("Evernote"));
    maps.insert("OneNote", tr("OneNote"));
    maps.insert("Microsoft Word", tr("Microsoft Word"));
    maps.insert("WeChat Public Account Editor", tr("WeChat Public Account Editor"));
    maps.insert("Raw HTML", tr("Raw HTML"));
  }

  auto it = maps.find(p_target);
  if (it != maps.end()) {
    return *it;
  }
  qWarning() << "missing cross copy target" << p_target;
  return p_target;
}

void MarkdownViewerAdapter::setCrossCopyResult(quint64 p_id, quint64 p_timeStamp,
                                               const QString &p_html) {
  emit crossCopyReady(p_id, p_timeStamp, p_html);
}

bool MarkdownViewerAdapter::isDocumentReady() const {
  return isReady() && m_syntaxPageEpoch == getResetGeneration() && !m_generation.isEmpty() &&
         m_finishedGeneration == m_generation && m_codeHighlightController->isCurrent(m_generation);
}

void MarkdownViewerAdapter::setWorkFinished(const QString &p_generation) {
  if (!isReady() || m_syntaxPageEpoch != getResetGeneration() || p_generation.isEmpty() ||
      p_generation != m_generation || p_generation != m_installedGeneration ||
      p_generation == m_settledGeneration)
    return;
  if (!m_codeHighlightController->isCurrent(p_generation)) {
    setWorkCancelled(p_generation);
    return;
  }
  m_settledGeneration = p_generation;
  m_finishedGeneration = p_generation;
  if (m_commentGeneration == p_generation) {
    const QPointer<MarkdownViewerAdapter> guard(this);
    const auto generation = p_generation;
    const auto runs = m_commentRuns;
    emit commentRunsUpdated(generation, runs);
    if (!guard || !isDocumentReady() || generation != m_generation)
      return;
  }
  emit workFinished();
}

void MarkdownViewerAdapter::setWorkFailed(const QString &p_generation, const QString &p_error) {
  terminateWork(p_generation, p_error, false);
}

void MarkdownViewerAdapter::setWorkCancelled(const QString &p_generation) {
  terminateWork(p_generation, {}, true);
}

void MarkdownViewerAdapter::terminateWork(const QString &p_generation, const QString &p_error,
                                          bool p_cancelled) {
  if (!isReady() || m_syntaxPageEpoch != getResetGeneration() || p_generation.isEmpty() ||
      p_generation != m_generation || p_generation != m_installedGeneration ||
      p_generation == m_settledGeneration)
    return;
  m_settledGeneration = p_generation;
  m_finishedGeneration.clear();
  const bool cancelContent = std::exchange(m_contentRequested, false);
  const auto epoch = getResetGeneration();
  const QPointer<MarkdownViewerAdapter> guard(this);
  m_codeHighlightController->cancel();
  if (!guard || epoch != getResetGeneration() || p_generation != m_generation)
    return;
  if (p_cancelled)
    emit workCancelled();
  else
    emit workFailed(p_error.isEmpty() ? tr("Markdown rendering failed.") : p_error);
  if (cancelContent && guard && epoch == getResetGeneration())
    emit contentReady(QString(), QString(), QString(), QString());
}

void MarkdownViewerAdapter::retireSavedContent() {
  if (std::exchange(m_contentRequested, false))
    emit contentReady(QString(), QString(), QString(), QString());
}

void MarkdownViewerAdapter::setPresentationMode(bool p_active, bool p_darkTheme) {
  emit presentationModeRequested(p_active, p_darkTheme);
}

void MarkdownViewerAdapter::setPresentationState(bool p_active, const QString &p_error) {
  emit presentationStateChanged(p_active, p_error);
}

quint64 MarkdownViewerAdapter::requestImageView(const QString &p_url,
                                                const QSizeF &p_viewportHint) {
  const auto resetGeneration = getResetGeneration();
  const QPointer<MarkdownViewerAdapter> guard(this);
  cancelImageView();
  if (!guard || guard->getResetGeneration() != resetGeneration) {
    return 0;
  }
  const auto id = ++m_imageViewSequence;
  m_imageViewRequest = id;
  m_pendingImageViewUrl = p_url;
  const auto dispatch = [this, id, p_viewportHint]() {
    if (id == m_imageViewRequest) {
      const auto url = std::move(m_pendingImageViewUrl);
      emit imageViewRequested(id, url, p_viewportHint.width(), p_viewportHint.height());
    }
  };
  if (isReady()) {
    dispatch();
  } else {
    // The queued closure retains only identity/geometry, not protected image bytes.
    pendAction(dispatch);
  }
  return id;
}

void MarkdownViewerAdapter::cancelImageView() {
  const auto id = m_imageViewRequest;
  m_imageViewRequest = 0;
  m_pendingImageViewUrl.clear();
  if (id) {
    const QPointer<MarkdownViewerAdapter> guard(this);
    emit imageViewCancelRequested(id);
    if (guard) {
      emit imageViewCancelled(id);
    }
  }
}

void MarkdownViewerAdapter::setImageViewState(quint64 p_id, bool p_opened) {
  if (!p_id || p_id != m_imageViewRequest) {
    return;
  }
  if (!p_opened) {
    m_imageViewRequest = 0;
    m_pendingImageViewUrl.clear();
  }
  emit imageViewStateChanged(p_id, p_opened);
}

void MarkdownViewerAdapter::saveContent() {
  if (!isDocumentReady()) {
    emit contentReady(QString(), QString(), QString(), QString());
    return;
  }
  m_contentRequested = true;
  const auto generation = m_generation;
  emit contentRequested(generation);
}

void MarkdownViewerAdapter::setSavedContent(const QString &p_generation,
                                            const QString &p_headContent,
                                            const QString &p_styleContent, const QString &p_content,
                                            const QString &p_bodyClassList) {
  if (!m_contentRequested || !isDocumentReady() || p_generation != m_generation) {
    return;
  }
  m_contentRequested = false;
  emit contentReady(p_headContent, p_styleContent, p_content, p_bodyClassList);
}

void MarkdownViewerAdapter::reset() {
  // Block admission through all cancellation signals, including nested resets/unprotects.
  const bool retiring = std::exchange(m_retiringTypst, true);
  const bool cancelContent = std::exchange(m_contentRequested, false);
  m_generation.clear();
  m_finishedGeneration.clear();
  m_settledGeneration.clear();
  m_installedGeneration.clear();
  m_pendingHtml.clear();
  m_source.clear();
  retireComments();
  m_pendingLineNumber = -1;
  m_hasPendingHtml = false;
  // Base reset clears pending actions even if the page was already unready.
  m_htmlActionPending = false;
  m_topLineNumber = -1;
  m_headings.clear();
  m_headingsHaveSectionNumber = false;
  m_currentHeadingIndex = -1;
  m_crossCopyTargets.clear();
  m_codeHighlightController->resetPage();
  setReady(false);
  m_syntaxPageEpoch = getResetGeneration();

  // Finish retiring state before cancellation receivers can publish a new document.
  const auto resetGeneration = getResetGeneration();
  const QPointer<MarkdownViewerAdapter> guard(this);
  cancelImageView();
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

void MarkdownViewerAdapter::renderGraph(quint64 p_id, quint64 p_index, const QString &p_format,
                                        const QString &p_lang, const QString &p_text,
                                        int p_imageIndex) {
  // Per-diagram: keep this behind a logging category. An ungated qInfo() here costs a
  // synchronous formatted write for every diagram in a document.
  qCDebug(lcUi) << "MarkdownViewerAdapter::renderGraph id=" << p_id << "index=" << p_index
                << "format=" << p_format << "lang=" << p_lang << "textLen=" << p_text.size();
  if (m_protectedView || p_text.isEmpty() || p_imageIndex < 0) {
    emit graphRenderDataReady(p_id, p_index, p_format, QString(), false);
    return;
  }

  // TODO(deferred): PlantUmlHelper/GraphvizHelper singletons will be replaced
  // by services passed through PreviewHelper pipeline in a future migration.
  // For now, both legacy and new-architecture paths use the singleton directly.
  const auto graphvizEngine = GraphvizHelper::getEngineForLanguage(p_lang);
  const auto resetGeneration = getResetGeneration();
  const auto generation = m_generation;
  const QPointer<MarkdownViewerAdapter> guard(this);
  if (p_lang == QStringLiteral("puml")) {
    PlantUmlHelper::getInst().process(
        p_id, p_index, p_format, p_text, this,
        [guard, resetGeneration, generation](quint64 id, TimeStamp timeStamp, const QString &format,
                                             const QString &data, bool success) {
          if (guard && guard->getResetGeneration() == resetGeneration &&
              guard->m_generation == generation) {
            emit guard->graphRenderDataReady(id, timeStamp, format, data, success);
          }
        },
        p_imageIndex);
  } else if (!graphvizEngine.isEmpty()) {
    GraphvizHelper::getInst().process(
        p_id, p_index, p_format, p_text, this,
        [guard, resetGeneration, generation](quint64 id, TimeStamp timeStamp, const QString &format,
                                             const QString &data, bool success) {
          if (guard && guard->getResetGeneration() == resetGeneration &&
              guard->m_generation == generation) {
            emit guard->graphRenderDataReady(id, timeStamp, format, data, success);
          }
        },
        0, graphvizEngine);
  } else {
    qWarning() << "MarkdownViewerAdapter::renderGraph unhandled lang=" << p_lang << "id=" << p_id
               << "index=" << p_index;
    Q_ASSERT(false);
  }
}

void MarkdownViewerAdapter::renderTypstMath(const QString &p_id, const QString &p_scope,
                                            const QString &p_source, bool p_display,
                                            const QString &p_foreground) {
  enqueueTypst(p_id, p_scope, p_source, p_display, p_foreground, false);
}

void MarkdownViewerAdapter::renderTypstBlock(const QString &p_id, const QString &p_scope,
                                             const QString &p_source, const QString &p_foreground) {
  enqueueTypst(p_id, p_scope, p_source, false, p_foreground, true);
}

void MarkdownViewerAdapter::enqueueTypst(const QString &p_id, const QString &p_scope,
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
              const QPointer<MarkdownViewerAdapter> guard(this);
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

void MarkdownViewerAdapter::startNextTypst() {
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
      const QPointer<MarkdownViewerAdapter> guard(this);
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
                                                             m_protectedView)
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

void MarkdownViewerAdapter::cancelTypst(const QString &p_scope) {
  if (!p_scope.isEmpty() && p_scope.size() <= 256) {
    retireTypst(p_scope);
  }
}

void MarkdownViewerAdapter::retireTypst(const QString &p_scope, bool p_readersOnly) {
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
  const QPointer<MarkdownViewerAdapter> guard(this);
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

void MarkdownViewerAdapter::onPdfRenderReady() { emit pdfRenderReady(); }

void MarkdownViewerAdapter::toggleTaskListItem(const QString &p_generation, int p_lineNumber,
                                               bool p_checked) {
  if (p_lineNumber < 0 || p_generation.isEmpty() || p_generation != m_generation) {
    emitTaskListToggleRejected(p_generation, p_lineNumber);
    return;
  }
  emit taskListItemToggleRequested(p_generation, p_lineNumber, p_checked);
}

void MarkdownViewerAdapter::emitTaskListToggleRejected(const QString &p_generation,
                                                       int p_lineNumber) {
  emit taskListToggleRejected(p_generation, p_lineNumber);
}
