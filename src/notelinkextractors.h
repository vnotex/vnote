#ifndef NOTELINKEXTRACTORS_H
#define NOTELINKEXTRACTORS_H

#include <QByteArray>
#include <QCryptographicHash>
#include <QString>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QVector>

#include <cstddef>
#include <limits>

#include <vxcore/vxcore_types.h>
namespace vnotex {

class NotebookCoreService;

struct ExtractedNoteLink {
  QString m_url;
  size_t m_sourceStart = std::numeric_limits<size_t>::max();
  size_t m_sourceEnd = std::numeric_limits<size_t>::max();
  size_t m_destinationStart = std::numeric_limits<size_t>::max();
  size_t m_destinationEnd = std::numeric_limits<size_t>::max();
  int m_lineNumber = 0;
  bool m_isImage = false;
  bool m_isReference = false;
  QString m_nodeId;
  QString m_context;
};

// Stateless, thread-safe extractor interface for non-Markdown file types.
class INoteLinkExtractor {
public:
  virtual ~INoteLinkExtractor() = default;

  virtual QString fileTypeName() const = 0;
  virtual VxCoreError extract(const QByteArray &p_utf8,
                              QVector<ExtractedNoteLink> &p_outLinks) const = 0;
};

// Registers application-level format link extractors (MindMap via m3, Typst via VTextEdit,
// TODO via TodoDocument + vxcore Markdown parser) onto the vxcore context without coupling
// core_services or vxcore to those format libraries.
void registerNoteLinkExtractors(NotebookCoreService &p_notebooks);

// Reject incomplete HTML tokens before either extracting links or exporting a snapshot.
bool validateRichTextHtml(const QByteArray &p_utf8);

// Shared SSOT for RichText (.vhtml) link-run identity between RichTextNoteLinkExtractor
// and RichTextViewWindowController::navigateToLinkAnchor().
struct RichTextLinkRun {
  QString m_href;
  QString m_normalizedText;
  QString m_anchor;
  int m_start = -1;
  int m_end = -1;
};

inline QString normalizeRichTextLinkText(QString p_text) {
  p_text.replace(QChar::ObjectReplacementCharacter, QLatin1Char(' '));
  p_text.replace(QChar::LineSeparator, QLatin1Char(' '));
  p_text.replace(QChar(0x00A0), QLatin1Char(' '));
  return p_text.simplified();
}

inline QString makeRichTextLinkAnchor(int p_runIndex, const QString &p_href,
                                      const QString &p_normalizedText) {
  QByteArray payload = p_href.toUtf8();
  payload.append('\n');
  payload.append(p_normalizedText.toUtf8());
  const QByteArray digest =
      QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex().left(16);
  return QStringLiteral("vhtml-link:%1:%2").arg(p_runIndex).arg(QString::fromLatin1(digest));
}

inline QVector<RichTextLinkRun> extractRichTextLinkRuns(const QTextDocument *p_document) {
  QVector<RichTextLinkRun> runs;
  if (!p_document) {
    return runs;
  }
  int runIndex = 0;
  for (QTextBlock block = p_document->firstBlock(); block.isValid(); block = block.next()) {
    bool hasRun = false;
    QString runHref;
    QString runText;
    int runStart = -1;
    int runEnd = -1;

    auto flushRun = [&]() {
      if (!hasRun) {
        return;
      }
      const QString normText = normalizeRichTextLinkText(runText);
      RichTextLinkRun run;
      run.m_href = runHref;
      run.m_normalizedText = normText;
      run.m_anchor = makeRichTextLinkAnchor(runIndex++, runHref, normText);
      run.m_start = runStart;
      run.m_end = runEnd;
      runs.append(std::move(run));
      hasRun = false;
      runHref.clear();
      runText.clear();
      runStart = -1;
      runEnd = -1;
    };

    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment frag = it.fragment();
      if (!frag.isValid() || frag.length() <= 0) {
        continue;
      }
      const QTextCharFormat fmt = frag.charFormat();
      const QString href = fmt.isAnchor() ? fmt.anchorHref().trimmed() : QString();
      if (href.isEmpty()) {
        flushRun();
        continue;
      }
      if (hasRun && runHref != href) {
        flushRun();
      }
      if (!hasRun) {
        hasRun = true;
        runHref = href;
        runStart = frag.position();
      }
      runEnd = frag.position() + frag.length();
      runText.append(frag.text());
    }
    flushRun();
  }
  return runs;
}

} // namespace vnotex

#endif // NOTELINKEXTRACTORS_H
