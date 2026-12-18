#include "markdownvieweradapter.h"

#include <QMap>
#include <QPointer>
#include <QStringView>
#include <QUrl>

#include <array>
#include <charconv>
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

using namespace vnotex;

MarkdownViewerAdapter::Heading::Heading(const QString &p_name, int p_level, const QString &p_anchor)
    : m_name(p_name), m_level(p_level), m_anchor(p_anchor) {}

MarkdownViewerAdapter::Heading MarkdownViewerAdapter::Heading::fromJson(const QJsonObject &p_obj) {
  return Heading(p_obj.value(QStringLiteral("name")).toString(),
                 p_obj.value(QStringLiteral("level")).toInt(),
                 p_obj.value(QStringLiteral("anchor")).toString());
}

MarkdownViewerAdapter::MarkdownViewerAdapter(QObject *p_parent)
    : RenderedDocumentAdapter(nullptr, p_parent) {
  initializeSyntaxHighlighting();
}

MarkdownViewerAdapter::MarkdownViewerAdapter(ServiceLocator &p_services, QObject *p_parent)
    : RenderedDocumentAdapter(&p_services, p_parent) {
  initializeSyntaxHighlighting();
}

MarkdownViewerAdapter::~MarkdownViewerAdapter() {
  m_retiringTypst = true;
  delete m_codeHighlightController;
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

void MarkdownViewerAdapter::initializeSyntaxHighlighting() {
  auto *themes = m_services ? m_services->get<ThemeService>() : nullptr;
  const auto theme = vte::SyntaxHighlighting::resolveTheme(
      themes ? themes->getMarkdownEditorHighlightTheme() : QString(),
      themes && themes->getBaseBackground().lightness() < 128);
  m_codeHighlightController = new CodeBlockHighlightController(m_services, theme, this);
  connect(m_codeHighlightController, &CodeBlockHighlightController::highlighted, this,
          [this](const QString &p_id, const QString &p_generation, const QJsonObject &p_result) {
            if (!isReady() || m_pageEpoch != getResetGeneration())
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
  if (!isReady() || m_pageEpoch != getResetGeneration())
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
  m_source = p_source;
  m_sourceLength = p_source.size();
  if (m_commentGeneration != p_generation)
    retireComments();
  publish(std::move(p_generation), p_html, p_lineNumber);
}

bool MarkdownViewerAdapter::prepareDocument(const QString &p_generation) {
  const auto epoch = getResetGeneration();
  const QPointer<MarkdownViewerAdapter> guard(this);
  if (m_pageEpoch != epoch) {
    m_codeHighlightController->resetPage();
    m_pageEpoch = epoch;
  }
  m_codeHighlightController->setDocument(p_generation);
  return guard && epoch == getResetGeneration() && p_generation == m_generation;
}

void MarkdownViewerAdapter::sendFragment(const QString &p_html, const QString &p_generation) {
  emit htmlUpdated(p_html, p_generation);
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

void MarkdownViewerAdapter::dispatchPosition(const Position &p_pos) {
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

bool MarkdownViewerAdapter::documentCurrent() const {
  return m_codeHighlightController->isCurrent(m_generation);
}

void MarkdownViewerAdapter::finishDocument() {
  if (m_commentGeneration == m_generation) {
    const QPointer<MarkdownViewerAdapter> guard(this);
    const auto generation = m_generation;
    const auto runs = m_commentRuns;
    emit commentRunsUpdated(generation, runs);
    if (!guard || !isDocumentReady() || generation != m_generation)
      return;
  }
  emit workFinished();
}

void MarkdownViewerAdapter::cancelDocumentWork() { m_codeHighlightController->cancel(); }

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

void MarkdownViewerAdapter::clearDocument() {
  RenderedDocumentAdapter::clearDocument();
  m_source.clear();
  retireComments();
  m_headings.clear();
  m_headingsHaveSectionNumber = false;
  m_currentHeadingIndex = -1;
  m_crossCopyTargets.clear();
  m_codeHighlightController->resetPage();
}

void MarkdownViewerAdapter::pageReset() { cancelImageView(); }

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
