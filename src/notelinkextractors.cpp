#include "notelinkextractors.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <cstring>
#include <memory>
#include <string>

#include <m3/m3.h>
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
  static const TypstNoteLinkExtractor c_typstExtractor;
  static const TodoNoteLinkExtractor c_todoExtractor;
  registerExtractor(p_notebooks, c_mindMapExtractor);
  registerExtractor(p_notebooks, c_typstExtractor);
  registerExtractor(p_notebooks, c_todoExtractor);
}
