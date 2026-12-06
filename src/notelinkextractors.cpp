#include "notelinkextractors.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <limits>
#include <memory>
#include <string>

#include <m3/m3.h>
#include <vtextedit/typstcompiler.h>
#include <vxcore/vxcore_results.h>

#include <core/services/notebookcoreservice.h>

using namespace vnotex;

namespace {
bool isWhitespaceOnly(const char *p_data, size_t p_size) {
  // Match m3's JSON/editor empty-document predicate: only space, tab, CR, and LF.
  for (size_t i = 0; i < p_size; ++i) {
    const char c = p_data[i];
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
      return false;
    }
  }
  return true;
}

VxCoreError mindMapLinkExtractor(const char *p_utf8, size_t p_size, VxCoreNoteLinkEmitFn p_emit,
                                 void *p_emitCtx, void *) noexcept {
  try {
    if (!p_emit || (!p_utf8 && p_size > 0)) {
      return VXCORE_ERR_INVALID_PARAM;
    }
    if (p_size == 0 || isWhitespaceOnly(p_utf8, p_size)) {
      return VXCORE_OK;
    }
    const std::string input(p_utf8, p_size);
    if (input.find('\0') != std::string::npos) {
      return VXCORE_ERR_JSON_PARSE;
    }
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
    for (const auto &entryValue : entries) {
      if (!entryValue.isObject()) {
        return VXCORE_ERR_JSON_PARSE;
      }
      const auto obj = entryValue.toObject();
      const auto url = obj.value(QStringLiteral("url")).toString().toUtf8();
      const auto nodeId = obj.value(QStringLiteral("nodeId")).toString().toUtf8();
      const auto topic = obj.value(QStringLiteral("topic")).toString().toUtf8();
      if (url.isEmpty()) {
        continue;
      }
      VxCoreNoteLinkExtractedSpan span{};
      span.url = url.constData();
      span.url_size = static_cast<size_t>(url.size());
      span.source_start = std::numeric_limits<size_t>::max();
      span.source_end = std::numeric_limits<size_t>::max();
      span.destination_start = std::numeric_limits<size_t>::max();
      span.destination_end = std::numeric_limits<size_t>::max();
      span.line_number = 0;
      span.is_image = 0;
      span.is_reference = 0;
      span.node_id = nodeId.isEmpty() ? nullptr : nodeId.constData();
      span.node_id_size = static_cast<size_t>(nodeId.size());
      span.context = topic.isEmpty() ? nullptr : topic.constData();
      span.context_size = static_cast<size_t>(topic.size());
      const auto err = p_emit(p_emitCtx, &span);
      if (err != VXCORE_OK) {
        return err;
      }
    }
    return VXCORE_OK;
  } catch (...) {
    return VXCORE_ERR_INVALID_STATE;
  }
}

VxCoreError typstLinkExtractor(const char *p_utf8, size_t p_size, VxCoreNoteLinkEmitFn p_emit,
                               void *p_emitCtx, void *) noexcept {
  try {
    if (!p_emit || (!p_utf8 && p_size > 0)) {
      return VXCORE_ERR_INVALID_PARAM;
    }
    if (p_size == 0) {
      return VXCORE_OK;
    }
    QString error;
    const QByteArray bytes(p_utf8, static_cast<qsizetype>(p_size));
    const auto links = vte::TypstCompiler::collectLinkReferences(bytes, &error);
    if (!error.isEmpty()) {
      return VXCORE_ERR_INVALID_STATE;
    }
    for (const auto &link : links) {
      const auto url = link.m_url.toUtf8();
      if (url.isEmpty()) {
        continue;
      }
      VxCoreNoteLinkExtractedSpan span{};
      span.url = url.constData();
      span.url_size = static_cast<size_t>(url.size());
      span.source_start = link.m_sourceStart;
      span.source_end = link.m_sourceEnd;
      span.destination_start = link.m_destinationStart;
      span.destination_end = link.m_destinationEnd;
      span.line_number = link.m_lineNumber;
      span.is_image = 0;
      span.is_reference = 0;
      span.node_id = nullptr;
      span.node_id_size = 0;
      span.context = nullptr;
      span.context_size = 0;
      const auto err = p_emit(p_emitCtx, &span);
      if (err != VXCORE_OK) {
        return err;
      }
    }
    return VXCORE_OK;
  } catch (...) {
    return VXCORE_ERR_INVALID_STATE;
  }
}

} // namespace

void vnotex::registerNoteLinkExtractors(NotebookCoreService &p_notebooks) {
  p_notebooks.registerNoteLinkExtractor(QStringLiteral("MindMap"), &mindMapLinkExtractor, nullptr);
  p_notebooks.registerNoteLinkExtractor(QStringLiteral("Typst"), &typstLinkExtractor, nullptr);
}
