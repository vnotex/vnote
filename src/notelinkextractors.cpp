#include "notelinkextractors.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTextDocument>
#include <QUrl>
#include <QVariant>

#include <cstring>
#include <memory>
#include <string>

#include <m3/m3.h>
#include <vtextedit/asciidocdocument.h>
#include <vtextedit/typstcompiler.h>
#include <vxcore/vxcore_results.h>

#include <core/services/notebookcoreservice.h>
#include <core/tododocument.h>
using namespace vnotex;

namespace {

bool isWhitespaceOnly(const QByteArray &p_data) {
  // Match m3's JSON/editor empty-document predicate: only space, tab, CR, and LF.
  for (const char c : p_data) {
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
      return false;
    }
  }
  return true;
}

class MindMapNoteLinkExtractor final : public INoteLinkExtractor {
public:
  QString fileTypeName() const override { return QStringLiteral("MindMap"); }

  VxCoreError extract(const QByteArray &p_utf8,
                      QVector<ExtractedNoteLink> &p_outLinks) const override {
    if (p_utf8.isEmpty() || isWhitespaceOnly(p_utf8)) {
      return VXCORE_OK;
    }
    if (p_utf8.contains('\0')) {
      return VXCORE_ERR_JSON_PARSE;
    }
    const std::string input(p_utf8.constData(), static_cast<size_t>(p_utf8.size()));
    char *raw = nullptr;
    const M3Status status = m3_mindmap_collect_link_references(input.c_str(), &raw);
    const std::unique_ptr<char, decltype(&m3_string_free)> owner(raw, m3_string_free);
    if (status != M3_OK || !raw) {
      return VXCORE_ERR_JSON_PARSE;
    }
    QJsonParseError parseError;
    const auto doc = QJsonDocument::fromJson(QByteArray(raw), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isArray()) {
      return VXCORE_ERR_JSON_PARSE;
    }
    const auto entries = doc.array();
    p_outLinks.reserve(entries.size());
    for (const auto &entryValue : entries) {
      if (!entryValue.isObject()) {
        return VXCORE_ERR_JSON_PARSE;
      }
      const auto obj = entryValue.toObject();
      const auto url = obj.value(QStringLiteral("url")).toString();
      if (url.isEmpty()) {
        continue;
      }
      ExtractedNoteLink link;
      link.m_url = url;
      link.m_nodeId = obj.value(QStringLiteral("nodeId")).toString();
      link.m_context = obj.value(QStringLiteral("topic")).toString();
      p_outLinks.append(std::move(link));
    }
    return VXCORE_OK;
  }
};

class AsciiDocNoteLinkExtractor final : public INoteLinkExtractor {
public:
  QString fileTypeName() const override { return QStringLiteral("AsciiDoc"); }

  VxCoreError extract(const QByteArray &p_utf8,
                      QVector<ExtractedNoteLink> &p_outLinks) const override {
    if (p_utf8.isEmpty()) {
      return VXCORE_OK;
    }
    if (p_utf8.contains('\0') || !p_utf8.isValidUtf8()) {
      return VXCORE_ERR_INVALID_STATE;
    }
    const auto document = vte::AsciiDocDocument::parse(QString::fromUtf8(p_utf8));
    if (!document) {
      return VXCORE_ERR_INVALID_STATE;
    }

    // VTextEdit publishes ordered UTF-16 ranges in LF-normalized text. The core
    // expects byte offsets in the original input, including any BOM and CRLF.
    qsizetype byte = p_utf8.startsWith("\xef\xbb\xbf") ? 3 : 0;
    int position = 0;
    int line = 1;
    const auto advance = [&](int p_to) {
      while (position < p_to && byte < p_utf8.size()) {
        const auto lead = static_cast<unsigned char>(p_utf8.at(byte));
        if (lead == '\r' || lead == '\n') {
          ++line;
          if (lead == '\r' && byte + 1 < p_utf8.size() && p_utf8.at(byte + 1) == '\n') {
            ++byte;
          }
        }
        byte += lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        position += lead >= 0xf0 ? 2 : 1;
      }
      return position == p_to;
    };

    using Kind = vte::adoc::InlineKind;
    for (const auto &span : document->inlines()) {
      // A bare xref names a local anchor, not a file with the same name.
      if ((span.m_kind != Kind::Link && span.m_kind != Kind::Xref) || span.m_target.isEmpty() ||
          span.m_target.startsWith('#') ||
          (span.m_kind == Kind::Xref && !span.m_target.contains('#'))) {
        continue;
      }
      if (!advance(span.m_start)) {
        return VXCORE_ERR_INVALID_STATE;
      }
      auto &link = p_outLinks.emplaceBack();
      link.m_url = span.m_target;
      link.m_sourceStart = static_cast<size_t>(byte);
      link.m_lineNumber = line;
      if (!advance(span.m_end)) {
        return VXCORE_ERR_INVALID_STATE;
      }
      link.m_sourceEnd = static_cast<size_t>(byte);
      // No editable destination: an expanded target can belong to an attribute,
      // and the Markdown repair serializer cannot rewrite an AsciiDoc macro.
    }
    return VXCORE_OK;
  }
};

class TypstNoteLinkExtractor final : public INoteLinkExtractor {
public:
  QString fileTypeName() const override { return QStringLiteral("Typst"); }

  VxCoreError extract(const QByteArray &p_utf8,
                      QVector<ExtractedNoteLink> &p_outLinks) const override {
    if (p_utf8.isEmpty()) {
      return VXCORE_OK;
    }
    QString error;
    const auto links = vte::TypstCompiler::collectLinkReferences(p_utf8, &error);
    if (!error.isEmpty()) {
      return VXCORE_ERR_INVALID_STATE;
    }
    p_outLinks.reserve(links.size());
    for (const auto &entry : links) {
      if (entry.m_url.isEmpty()) {
        continue;
      }
      ExtractedNoteLink link;
      link.m_url = entry.m_url;
      link.m_sourceStart = entry.m_sourceStart;
      link.m_sourceEnd = entry.m_sourceEnd;
      link.m_destinationStart = entry.m_destinationStart;
      link.m_destinationEnd = entry.m_destinationEnd;
      link.m_lineNumber = entry.m_lineNumber;
      p_outLinks.append(std::move(link));
    }
    return VXCORE_OK;
  }
};

class TodoNoteLinkExtractor final : public INoteLinkExtractor {
public:
  QString fileTypeName() const override { return QStringLiteral("TODO"); }

  VxCoreError extract(const QByteArray &p_utf8,
                      QVector<ExtractedNoteLink> &p_outLinks) const override {
    if (p_utf8.isEmpty()) {
      return VXCORE_OK;
    }
    if (p_utf8.contains('\0')) {
      return VXCORE_ERR_INVALID_STATE;
    }
    QString source = QString::fromUtf8(p_utf8);
    source.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    source.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    const auto doc = TodoDocument::parse(source);
    if (!doc.isValid()) {
      return VXCORE_ERR_INVALID_STATE;
    }
    for (const auto &list : doc.m_lists) {
      for (const auto &item : list.m_items) {
        if (item.m_fields.m_note.isEmpty()) {
          continue;
        }
        const auto noteUtf8 = item.m_fields.m_note.toUtf8();
        VxCoreNoteLinkParseResult *raw = nullptr;
        const auto err = vxcore_note_links_parse(noteUtf8.constData(),
                                                 static_cast<size_t>(noteUtf8.size()), &raw);
        const std::unique_ptr<VxCoreNoteLinkParseResult,
                              decltype(&vxcore_note_link_parse_result_free)>
            owner(raw, vxcore_note_link_parse_result_free);
        if (err != VXCORE_OK) {
          return err;
        }
        const auto *view = vxcore_note_link_parse_result_view(raw);
        if (!view || view->count == 0) {
          continue;
        }
        const QString anchor = TodoDocument::taskLinkAnchor(doc, item);
        QSet<QString> seenUrls;
        for (size_t i = 0; i < view->count; ++i) {
          const auto &span = view->spans[i];
          if (span.is_image != 0 || !span.url.data || span.url.size == 0) {
            continue;
          }
          const QString url =
              QString::fromUtf8(span.url.data, static_cast<qsizetype>(span.url.size));
          if (seenUrls.contains(url)) {
            continue;
          }
          seenUrls.insert(url);
          ExtractedNoteLink link;
          link.m_url = url;
          link.m_isReference = span.is_reference != 0;
          link.m_nodeId = anchor;
          link.m_context = item.m_fields.m_title;
          p_outLinks.append(std::move(link));
        }
      }
    }
    return VXCORE_OK;
  }
};

// Fail-closed QTextDocument that NEVER loads local files, stylesheets, or network resources
// during HTML parsing (overrides loadResource() directly AND sets a no-op resource provider
// so neither the default file loader nor any global provider can be invoked).
class SealedRichTextDocument final : public QTextDocument {
public:
  SealedRichTextDocument() {
    setUndoRedoEnabled(false);
    setResourceProvider([](const QUrl &) -> QVariant { return {}; });
  }

protected:
  QVariant loadResource(int p_type, const QUrl &p_name) override {
    Q_UNUSED(p_type);
    Q_UNUSED(p_name);
    return {};
  }
};

bool isAsciiSpace(char p_ch) {
  return p_ch == ' ' || p_ch == '\t' || p_ch == '\r' || p_ch == '\n' || p_ch == '\f';
}

char toAsciiLower(char p_ch) {
  return (p_ch >= 'A' && p_ch <= 'Z') ? static_cast<char>(p_ch - 'A' + 'a') : p_ch;
}

} // namespace

// Strictly forward, quote-aware HTML tokenizer for fail-closed validation.
// Rejects NUL bytes, unterminated tags/quotes, unterminated comments/CDATA/declarations/PIs,
// and unterminated raw-text elements (<script>, <style>, <title>, <textarea>).
bool vnotex::validateRichTextHtml(const QByteArray &p_utf8) {
  if (p_utf8.contains('\0')) {
    return false;
  }
  const char *data = p_utf8.constData();
  const qsizetype len = p_utf8.size();
  qsizetype pos = 0;

  auto startsWithIgnoreCase = [&](qsizetype p_at, const char *p_lit, qsizetype p_litLen) -> bool {
    if (p_at + p_litLen > len) {
      return false;
    }
    for (qsizetype i = 0; i < p_litLen; ++i) {
      if (toAsciiLower(data[p_at + i]) != p_lit[i]) {
        return false;
      }
    }
    return true;
  };

  while (pos < len) {
    if (data[pos] != '<') {
      ++pos;
      continue;
    }
    // Comment: <!-- ... -->
    if (pos + 4 <= len && std::memcmp(data + pos, "<!--", 4) == 0) {
      const qsizetype end = p_utf8.indexOf("-->", pos + 4);
      if (end < 0) {
        return false;
      }
      pos = end + 3;
      continue;
    }
    // CDATA: <![CDATA[ ... ]]>
    if (startsWithIgnoreCase(pos, "<![cdata[", 9)) {
      const qsizetype end = p_utf8.indexOf("]]>", pos + 9);
      if (end < 0) {
        return false;
      }
      pos = end + 3;
      continue;
    }
    // Processing instruction: <? ... ?>
    if (pos + 2 <= len && data[pos + 1] == '?') {
      const qsizetype end = p_utf8.indexOf("?>", pos + 2);
      if (end < 0) {
        return false;
      }
      pos = end + 2;
      continue;
    }
    // Declaration: <! ... > (quote-aware)
    if (pos + 2 <= len && data[pos + 1] == '!') {
      qsizetype i = pos + 2;
      char quote = '\0';
      bool closed = false;
      while (i < len) {
        const char ch = data[i++];
        if (quote != '\0') {
          if (ch == quote) {
            quote = '\0';
          }
        } else if (ch == '"' || ch == '\'') {
          quote = ch;
        } else if (ch == '>') {
          closed = true;
          break;
        }
      }
      if (!closed) {
        return false;
      }
      pos = i;
      continue;
    }

    // Ordinary opening/closing tag: consume quote-aware to '>'.
    qsizetype i = pos + 1;
    bool isClosing = false;
    if (i < len && data[i] == '/') {
      isClosing = true;
      ++i;
    }
    const qsizetype nameStart = i;
    while (i < len && !isAsciiSpace(data[i]) && data[i] != '>' && data[i] != '/') {
      ++i;
    }
    const qsizetype nameLen = i - nameStart;
    if (nameLen == 0) {
      // Bare '<' not starting a tag (e.g. text like "a < b" or stray '<').
      // Fail closed if it is literally at EOF or followed by '/' without a tag name.
      if (isClosing || pos + 1 >= len) {
        return false;
      }
      ++pos;
      continue;
    }

    std::string tagName;
    tagName.reserve(static_cast<size_t>(nameLen));
    for (qsizetype k = 0; k < nameLen; ++k) {
      tagName.push_back(toAsciiLower(data[nameStart + k]));
    }

    char quote = '\0';
    bool closed = false;
    char lastNonSpace = '\0';
    while (i < len) {
      const char ch = data[i++];
      if (quote != '\0') {
        if (ch == quote) {
          quote = '\0';
        }
      } else if (ch == '"' || ch == '\'') {
        quote = ch;
        lastNonSpace = ch;
      } else if (ch == '>') {
        closed = true;
        break;
      } else if (!isAsciiSpace(ch)) {
        lastNonSpace = ch;
      }
    }
    if (!closed || quote != '\0') {
      return false;
    }
    const bool selfClosing = !isClosing && lastNonSpace == '/';
    pos = i;

    // Raw-text elements: scan forward monotonically for matching closing tag </tagName[space|>].
    if (!isClosing && !selfClosing &&
        (tagName == "script" || tagName == "style" || tagName == "title" ||
         tagName == "textarea")) {
      const std::string closePrefix = "</" + tagName;
      const qsizetype prefixLen = static_cast<qsizetype>(closePrefix.size());
      bool foundClose = false;
      while (pos < len) {
        if (data[pos] == '<' && startsWithIgnoreCase(pos, closePrefix.c_str(), prefixLen)) {
          qsizetype j = pos + prefixLen;
          if (j < len && (isAsciiSpace(data[j]) || data[j] == '>')) {
            char closeQuote = '\0';
            bool closeTerminated = false;
            while (j < len) {
              const char ch = data[j++];
              if (closeQuote != '\0') {
                if (ch == closeQuote) {
                  closeQuote = '\0';
                }
              } else if (ch == '"' || ch == '\'') {
                closeQuote = ch;
              } else if (ch == '>') {
                closeTerminated = true;
                break;
              }
            }
            if (!closeTerminated || closeQuote != '\0') {
              // Reached EOF (or unterminated quote) without closing '>': fail immediately in O(n).
              return false;
            }
            pos = j;
            foundClose = true;
            break;
          }
        }
        ++pos;
      }
      if (!foundClose) {
        return false;
      }
    }
  }
  return true;
}

namespace {
class RichTextNoteLinkExtractor final : public INoteLinkExtractor {
public:
  QString fileTypeName() const override { return QStringLiteral("RichText"); }

  VxCoreError extract(const QByteArray &p_utf8,
                      QVector<ExtractedNoteLink> &p_outLinks) const override {
    if (p_utf8.isEmpty()) {
      return VXCORE_OK;
    }
    if (!validateRichTextHtml(p_utf8)) {
      return VXCORE_ERR_INVALID_STATE;
    }
    // QTextDocument HTML parsing accesses QFontDatabase for <pre>/<code>; require a live
    // QGuiApplication (never QCoreApplication::instance() alone) and fail closed otherwise.
    if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
      return VXCORE_ERR_INVALID_STATE;
    }

    SealedRichTextDocument doc;
    doc.setHtml(QString::fromUtf8(p_utf8));

    const auto runs = extractRichTextLinkRuns(&doc);
    p_outLinks.reserve(runs.size());
    for (const auto &run : runs) {
      if (run.m_href.isEmpty()) {
        continue;
      }
      ExtractedNoteLink link;
      link.m_url = run.m_href;
      link.m_nodeId = run.m_anchor;
      link.m_context = run.m_normalizedText.isEmpty() ? run.m_href : run.m_normalizedText;
      p_outLinks.append(std::move(link));
    }
    return VXCORE_OK;
  }
};

VxCoreError extractWithAdapter(const char *p_utf8, size_t p_size, VxCoreNoteLinkEmitFn p_emit,
                               void *p_emitCtx, void *p_userData) noexcept {
  try {
    const auto *extractor = static_cast<const INoteLinkExtractor *>(p_userData);
    if (!extractor || !p_emit || (!p_utf8 && p_size > 0)) {
      return VXCORE_ERR_INVALID_PARAM;
    }
    const QByteArray bytes =
        p_size > 0 ? QByteArray::fromRawData(p_utf8, static_cast<qsizetype>(p_size)) : QByteArray();
    QVector<ExtractedNoteLink> links;
    const auto extractErr = extractor->extract(bytes, links);
    if (extractErr != VXCORE_OK) {
      return extractErr;
    }
    for (const auto &link : links) {
      const auto url = link.m_url.toUtf8();
      if (url.isEmpty()) {
        continue;
      }
      const auto nodeId = link.m_nodeId.toUtf8();
      const auto context = link.m_context.toUtf8();
      VxCoreNoteLinkExtractedSpan span{};
      span.url = url.constData();
      span.url_size = static_cast<size_t>(url.size());
      span.source_start = link.m_sourceStart;
      span.source_end = link.m_sourceEnd;
      span.destination_start = link.m_destinationStart;
      span.destination_end = link.m_destinationEnd;
      span.line_number = link.m_lineNumber;
      span.is_image = link.m_isImage ? 1 : 0;
      span.is_reference = link.m_isReference ? 1 : 0;
      span.node_id = nodeId.isEmpty() ? nullptr : nodeId.constData();
      span.node_id_size = static_cast<size_t>(nodeId.size());
      span.context = context.isEmpty() ? nullptr : context.constData();
      span.context_size = static_cast<size_t>(context.size());
      const auto emitErr = p_emit(p_emitCtx, &span);
      if (emitErr != VXCORE_OK) {
        return emitErr;
      }
    }
    return VXCORE_OK;
  } catch (...) {
    return VXCORE_ERR_INVALID_STATE;
  }
}

void registerExtractor(NotebookCoreService &p_notebooks, const INoteLinkExtractor &p_extractor) {
  p_notebooks.registerNoteLinkExtractor(p_extractor.fileTypeName(), &extractWithAdapter,
                                        const_cast<INoteLinkExtractor *>(&p_extractor));
}

} // namespace

void vnotex::registerNoteLinkExtractors(NotebookCoreService &p_notebooks) {
  static const MindMapNoteLinkExtractor c_mindMapExtractor;
  static const AsciiDocNoteLinkExtractor c_asciiDocExtractor;
  static const TypstNoteLinkExtractor c_typstExtractor;
  static const TodoNoteLinkExtractor c_todoExtractor;
  static const RichTextNoteLinkExtractor c_richTextExtractor;
  registerExtractor(p_notebooks, c_mindMapExtractor);
  registerExtractor(p_notebooks, c_asciiDocExtractor);
  registerExtractor(p_notebooks, c_typstExtractor);
  registerExtractor(p_notebooks, c_todoExtractor);
  registerExtractor(p_notebooks, c_richTextExtractor);
}
