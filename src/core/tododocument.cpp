#include "tododocument.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>

#include <vxcore/vxcore.h>

using namespace vnotex;

namespace {

QString trDiag(const char *p_text) { return QCoreApplication::translate("TodoDocument", p_text); }

QHash<QString, QString> parseKeyMap(const QJsonObject &p_obj) {
  QHash<QString, QString> map;
  map.reserve(p_obj.size());
  for (auto it = p_obj.constBegin(); it != p_obj.constEnd(); ++it) {
    map.insert(it.key(), it.value().toString());
  }
  return map;
}

} // namespace

QString TodoDocument::translateDiagnostic(const QString &p_code, const QString &p_fallback) {
  if (p_code == QLatin1String("invalid_utf8")) {
    return trDiag("Source contains an unpaired UTF-16 surrogate.");
  }
  if (p_code == QLatin1String("cmark_failed")) {
    return trDiag("Markdown parsing failed.");
  }
  if (p_code == QLatin1String("list_description_order")) {
    return trDiag("A list allows one description blockquote before its tasks.");
  }
  if (p_code == QLatin1String("unsupported_block")) {
    return trDiag(
        "Unsupported document block; use H1 groups, H2 lists, and checkbox tasks under H2.");
  }
  if (p_code == QLatin1String("unowned_source")) {
    return trDiag("Unowned source text (including reference definitions) is not supported.");
  }
  if (p_code == QLatin1String("invalid_utf8_boundary")) {
    return trDiag("Markdown source positions must lie on UTF-8 codepoint boundaries.");
  }
  if (p_code == QLatin1String("inline_metadata")) {
    return trDiag("Owned metadata must occupy its own line immediately after its owner.");
  }
  if (p_code == QLatin1String("raw_html_block")) {
    return trDiag("Only opaque HTML comments, not raw HTML blocks, are supported.");
  }
  if (p_code == QLatin1String("unterminated_comment")) {
    return trDiag("Unterminated HTML comment.");
  }
  if (p_code == QLatin1String("multiline_metadata")) {
    return trDiag("Owned metadata must be a single whole-line comment.");
  }
  if (p_code == QLatin1String("invalid_metadata_json")) {
    return trDiag("Metadata must contain a valid JSON object.");
  }
  if (p_code == QLatin1String("invalid_version")) {
    return trDiag("The TODO format version must be the integer 1.");
  }
  if (p_code == QLatin1String("invalid_owner_id")) {
    return trDiag("An owner ID must be a nonempty string.");
  }
  if (p_code == QLatin1String("invalid_group_default")) {
    return trDiag("Group default must be a boolean.");
  }
  if (p_code == QLatin1String("invalid_list_icon")) {
    return trDiag("List icon must be a string.");
  }
  if (p_code == QLatin1String("invalid_task_important")) {
    return trDiag("Task importance must be a boolean.");
  }
  if (p_code == QLatin1String("invalid_task_date")) {
    return trDiag("Task dates must be valid calendar dates in YYYY-MM-DD form.");
  }
  if (p_code == QLatin1String("invalid_created_at")) {
    return trDiag("Task creation timestamps must be valid ISO 8601 dates and times with an "
                  "explicit UTC or numeric offset.");
  }
  if (p_code == QLatin1String("invalid_completed_at")) {
    return trDiag("Task completion timestamps must be valid ISO 8601 dates and times with an "
                  "explicit UTC or numeric offset.");
  }
  if (p_code == QLatin1String("invalid_task_tags")) {
    return trDiag("Task tags must be an array of nonempty strings.");
  }
  if (p_code == QLatin1String("invalid_heading_positions")) {
    return trDiag("Invalid heading source positions.");
  }
  if (p_code == QLatin1String("multiline_heading")) {
    return trDiag("Group and list titles must occupy one logical line.");
  }
  if (p_code == QLatin1String("reference_before_heading")) {
    return trDiag("Reference definitions cannot precede a group or list title.");
  }
  if (p_code == QLatin1String("group_metadata_slot")) {
    return trDiag("Group metadata must immediately follow its H1 and occur only once.");
  }
  if (p_code == QLatin1String("list_metadata_slot")) {
    return trDiag("List metadata must immediately follow its H2 and occur only once.");
  }
  if (p_code == QLatin1String("metadata_slot")) {
    return trDiag("Owned metadata is duplicated or in the wrong structural slot.");
  }
  if (p_code == QLatin1String("non_checkbox_item")) {
    return trDiag("Every task or step list entry must be a checkbox item.");
  }
  if (p_code == QLatin1String("multiline_task_title")) {
    return trDiag("Task and step titles must occupy only their opening line; quote body prose.");
  }
  if (p_code == QLatin1String("task_metadata_indent")) {
    return trDiag("Task metadata must use the bullet's continuation indentation.");
  }
  if (p_code == QLatin1String("task_metadata_slot")) {
    return trDiag("Task metadata must immediately follow its title and occur only once.");
  }
  if (p_code == QLatin1String("multiple_task_notes")) {
    return trDiag("A task allows only one direct note blockquote.");
  }
  if (p_code == QLatin1String("ordered_steps")) {
    return trDiag("Steps must be unordered checkbox items.");
  }
  if (p_code == QLatin1String("step_extra_blocks")) {
    return trDiag("Steps contain only a title and checkbox, not body blocks or deeper steps.");
  }
  if (p_code == QLatin1String("unsupported_task_body")) {
    return trDiag(
        "Task body prose must be quoted; only metadata, one note, and steps are supported.");
  }
  if (p_code == QLatin1String("duplicate_id")) {
    return trDiag("Group, list, and task IDs must be unique in this file.");
  }
  if (p_code == QLatin1String("multiple_default_groups")) {
    return trDiag("Only one Default group is permitted, including leading ungrouped lists.");
  }
  return p_fallback;
}

TodoDocument TodoDocument::fromJson(const QString &p_source, const QJsonObject &p_json) {
  TodoDocument doc;
  doc.m_source = p_source;
  const QString le = p_json.value(QStringLiteral("lineEnding")).toString();
  if (!le.isEmpty()) {
    doc.m_lineEnding = le;
  }
  doc.m_properties = p_json.value(QStringLiteral("properties")).toObject();

  const QJsonArray diags = p_json.value(QStringLiteral("diagnostics")).toArray();
  doc.m_diagnostics.reserve(diags.size());
  for (const auto &v : diags) {
    const QJsonObject obj = v.toObject();
    const QString code = obj.value(QStringLiteral("code")).toString();
    const QString msg = translateDiagnostic(code, obj.value(QStringLiteral("message")).toString());
    doc.m_diagnostics.append({obj.value(QStringLiteral("line")).toInt(1), code, msg});
  }

  const QJsonArray groups = p_json.value(QStringLiteral("groups")).toArray();
  doc.m_groups.reserve(groups.size());
  for (const auto &v : groups) {
    const QJsonObject obj = v.toObject();
    TodoGroup g;
    g.m_key = obj.value(QStringLiteral("key")).toString();
    g.m_id = obj.value(QStringLiteral("id")).toString();
    g.m_title = obj.value(QStringLiteral("title")).toString();
    g.m_properties = obj.value(QStringLiteral("properties")).toObject();
    g.m_endLine = obj.value(QStringLiteral("endLine")).toInt(g.m_line);
    g.m_firstList = obj.value(QStringLiteral("firstList")).toInt();
    g.m_listCount = obj.value(QStringLiteral("listCount")).toInt();
    g.m_setext = obj.value(QStringLiteral("setext")).toBool();
    g.m_implicit = obj.value(QStringLiteral("implicit")).toBool();
    g.m_isDefault = obj.value(QStringLiteral("isDefault")).toBool();
    g.m_line = obj.value(QStringLiteral("line")).toInt(1);
    doc.m_groups.append(std::move(g));
  }

  const QJsonArray lists = p_json.value(QStringLiteral("lists")).toArray();
  doc.m_lists.reserve(lists.size());
  for (const auto &v : lists) {
    const QJsonObject obj = v.toObject();
    TodoList l;
    l.m_key = obj.value(QStringLiteral("key")).toString();
    l.m_id = obj.value(QStringLiteral("id")).toString();
    l.m_title = obj.value(QStringLiteral("title")).toString();
    l.m_endLine = obj.value(QStringLiteral("endLine")).toInt(l.m_line);
    l.m_description = obj.value(QStringLiteral("description")).toString();
    l.m_properties = obj.value(QStringLiteral("properties")).toObject();
    l.m_groupIndex = obj.value(QStringLiteral("groupIndex")).toInt(-1);
    l.m_setext = obj.value(QStringLiteral("setext")).toBool();
    l.m_line = obj.value(QStringLiteral("line")).toInt(1);

    const QJsonArray items = obj.value(QStringLiteral("items")).toArray();
    l.m_items.reserve(items.size());
    for (const auto &iv : items) {
      const QJsonObject iobj = iv.toObject();
      TodoItem it;
      it.m_key = iobj.value(QStringLiteral("key")).toString();
      it.m_id = iobj.value(QStringLiteral("id")).toString();
      it.m_anchor = iobj.value(QStringLiteral("anchor")).toString();
      it.m_listKey = iobj.value(QStringLiteral("listKey")).toString();
      it.m_fields.m_title = iobj.value(QStringLiteral("title")).toString();
      it.m_fields.m_checked = iobj.value(QStringLiteral("checked")).toBool();
      it.m_fields.m_important = iobj.value(QStringLiteral("important")).toBool();
      const QString due = iobj.value(QStringLiteral("due")).toString();
      if (!due.isEmpty()) {
        it.m_fields.m_due = QDate::fromString(due, Qt::ISODate);
      }
      const QString myDay = iobj.value(QStringLiteral("myDay")).toString();
      if (!myDay.isEmpty()) {
        it.m_fields.m_myDay = QDate::fromString(myDay, Qt::ISODate);
      }
      for (const auto &tv : iobj.value(QStringLiteral("tags")).toArray()) {
        it.m_fields.m_tags.append(tv.toString());
      }
      it.m_fields.m_note = iobj.value(QStringLiteral("note")).toString();
      const QString createdAt = iobj.value(QStringLiteral("createdAt")).toString();
      if (!createdAt.isEmpty()) {
        it.m_createdAt = QDateTime::fromString(createdAt, Qt::ISODateWithMs);
      }
      it.m_endLine = iobj.value(QStringLiteral("endLine")).toInt(it.m_line);
      const QString completedAt = iobj.value(QStringLiteral("completedAt")).toString();
      if (!completedAt.isEmpty()) {
        it.m_completedAt = QDateTime::fromString(completedAt, Qt::ISODateWithMs);
      }
      it.m_properties = iobj.value(QStringLiteral("properties")).toObject();
      it.m_line = iobj.value(QStringLiteral("line")).toInt(1);

      const QJsonArray steps = iobj.value(QStringLiteral("steps")).toArray();
      it.m_steps.reserve(steps.size());
      for (const auto &sv : steps) {
        const QJsonObject sobj = sv.toObject();
        it.m_steps.append({sobj.value(QStringLiteral("title")).toString(),
                           sobj.value(QStringLiteral("checked")).toBool()});
      }
      l.m_items.append(std::move(it));
    }
    doc.m_lists.append(std::move(l));
  }
  return doc;
}

TodoDocument TodoDocument::parse(const QString &p_source) {
  if (!p_source.isValidUtf16()) {
    TodoDocument doc;
    doc.m_source = p_source;
    doc.m_diagnostics.append({1, QStringLiteral("invalid_utf8"),
                              trDiag("Source contains an unpaired UTF-16 surrogate.")});
    return doc;
  }
  const QByteArray utf8 = p_source.toUtf8();
  char *outJson = nullptr;
  const VxCoreError err =
      vxcore_todo_parse(utf8.constData(), static_cast<size_t>(utf8.size()), &outJson);
  if (err != VXCORE_OK || !outJson) {
    TodoDocument doc;
    doc.m_source = p_source;
    doc.m_diagnostics.append(
        {1, QStringLiteral("cmark_failed"), trDiag("Markdown parsing failed.")});
    return doc;
  }
  QJsonParseError jsonErr;
  const QJsonDocument jdoc = QJsonDocument::fromJson(QByteArray(outJson), &jsonErr);
  vxcore_string_free(outJson);
  if (jsonErr.error != QJsonParseError::NoError || !jdoc.isObject()) {
    TodoDocument doc;
    doc.m_source = p_source;
    doc.m_diagnostics.append(
        {1, QStringLiteral("cmark_failed"), trDiag("Markdown parsing failed.")});
    return doc;
  }
  return fromJson(p_source, jdoc.object());
}

QString TodoDocument::encodeMetadata(const QString &p_kind, const QJsonObject &p_properties) {
  const QByteArray kindUtf8 = p_kind.toUtf8();
  const QByteArray propsUtf8 = QJsonDocument(p_properties).toJson(QJsonDocument::Compact);
  char *out = nullptr;
  const VxCoreError err = vxcore_todo_encode_metadata(kindUtf8.constData(), propsUtf8.constData(),
                                                      static_cast<size_t>(propsUtf8.size()), &out);
  if (err != VXCORE_OK || !out) {
    return {};
  }
  const QString result = QString::fromUtf8(out);
  vxcore_string_free(out);
  return result;
}

QString TodoDocument::quoteMarkdown(const QString &p_markdown, const QString &p_indent,
                                    const QString &p_lineEnding) {
  if (p_markdown.isEmpty()) {
    return {};
  }
  const QByteArray mdUtf8 = p_markdown.toUtf8();
  const QByteArray indUtf8 = p_indent.toUtf8();
  const QByteArray leUtf8 = p_lineEnding.toUtf8();
  char *out = nullptr;
  const VxCoreError err =
      vxcore_todo_quote_markdown(mdUtf8.constData(), static_cast<size_t>(mdUtf8.size()),
                                 indUtf8.constData(), leUtf8.constData(), &out);
  if (err != VXCORE_OK || !out) {
    return {};
  }
  const QString result = QString::fromUtf8(out);
  vxcore_string_free(out);
  return result;
}

TodoOperationResult TodoDocument::applyOperation(const QString &p_source, const QJsonObject &p_op) {
  TodoOperationResult res;
  if (!p_source.isValidUtf16()) {
    res.m_errorCode = QStringLiteral("invalid_utf8");
    res.m_errorMessage = trDiag("Source contains an unpaired UTF-16 surrogate.");
    return res;
  }
  const QByteArray srcUtf8 = p_source.toUtf8();
  const QByteArray opUtf8 = QJsonDocument(p_op).toJson(QJsonDocument::Compact);
  char *outJson = nullptr;
  const VxCoreError err =
      vxcore_todo_apply_operation(srcUtf8.constData(), static_cast<size_t>(srcUtf8.size()),
                                  opUtf8.constData(), static_cast<size_t>(opUtf8.size()), &outJson);
  if (err != VXCORE_OK || !outJson) {
    res.m_errorCode = QStringLiteral("invalid_operation");
    res.m_errorMessage = QStringLiteral("Failed to execute TODO operation.");
    return res;
  }
  QJsonParseError jsonErr;
  const QJsonDocument jdoc = QJsonDocument::fromJson(QByteArray(outJson), &jsonErr);
  vxcore_string_free(outJson);
  if (jsonErr.error != QJsonParseError::NoError || !jdoc.isObject()) {
    res.m_errorCode = QStringLiteral("invalid_operation");
    res.m_errorMessage = QStringLiteral("Failed to decode TODO operation result.");
    return res;
  }
  const QJsonObject obj = jdoc.object();
  res.m_ok = obj.value(QStringLiteral("ok")).toBool();
  if (res.m_ok) {
    res.m_changed = obj.value(QStringLiteral("changed")).toBool();
    res.m_content = obj.value(QStringLiteral("content")).toString();
    res.m_createdKey = obj.value(QStringLiteral("createdKey")).toString();
    res.m_selectKey = obj.value(QStringLiteral("selectKey")).toString();
    res.m_expandGroupKey = obj.value(QStringLiteral("expandGroupKey")).toString();
    res.m_typing = obj.value(QStringLiteral("typing")).toBool();
    res.m_keyMap = parseKeyMap(obj.value(QStringLiteral("keyMap")).toObject());
    res.m_documentJson = obj.value(QStringLiteral("document")).toObject();
  } else {
    res.m_errorCode = obj.value(QStringLiteral("errorCode")).toString();
    res.m_errorMessage = obj.value(QStringLiteral("error")).toString();
    res.m_diagnosticLine = obj.value(QStringLiteral("diagnosticLine")).toInt();
    res.m_diagnosticCode = obj.value(QStringLiteral("diagnosticCode")).toString();
    res.m_diagnosticMessage = translateDiagnostic(
        res.m_diagnosticCode, obj.value(QStringLiteral("diagnosticMessage")).toString());
  }
  return res;
}

TodoArchiveResult TodoDocument::buildCompletedTaskArchive(const QString &p_source) {
  TodoArchiveResult res;
  if (!p_source.isValidUtf16()) {
    res.m_errorCode = QStringLiteral("invalid_utf8");
    res.m_errorMessage = trDiag("Source contains an unpaired UTF-16 surrogate.");
    return res;
  }
  const QByteArray srcUtf8 = p_source.toUtf8();
  char *outJson = nullptr;
  const VxCoreError err =
      vxcore_todo_build_archive(srcUtf8.constData(), static_cast<size_t>(srcUtf8.size()), &outJson);
  if (err != VXCORE_OK || !outJson) {
    res.m_errorCode = QStringLiteral("invalid_archive");
    res.m_errorMessage = QStringLiteral("Failed to build TODO archive.");
    return res;
  }
  QJsonParseError jsonErr;
  const QJsonDocument jdoc = QJsonDocument::fromJson(QByteArray(outJson), &jsonErr);
  vxcore_string_free(outJson);
  if (jsonErr.error != QJsonParseError::NoError || !jdoc.isObject()) {
    res.m_errorCode = QStringLiteral("invalid_archive");
    res.m_errorMessage = QStringLiteral("Failed to decode TODO archive result.");
    return res;
  }
  const QJsonObject obj = jdoc.object();
  res.m_ok = obj.value(QStringLiteral("ok")).toBool();
  if (res.m_ok) {
    res.m_hasCompleted = obj.value(QStringLiteral("hasCompleted")).toBool();
    res.m_archiveContent = obj.value(QStringLiteral("archiveContent")).toString();
    res.m_remainingContent = obj.value(QStringLiteral("remainingContent")).toString();
    res.m_keyMap = parseKeyMap(obj.value(QStringLiteral("keyMap")).toObject());
    res.m_documentJson = obj.value(QStringLiteral("document")).toObject();
  } else {
    res.m_errorCode = obj.value(QStringLiteral("errorCode")).toString();
    res.m_errorMessage = obj.value(QStringLiteral("error")).toString();
  }
  return res;
}

int TodoDocument::getCompletedTaskCount() const {
  int count = 0;
  for (const auto &list : m_lists) {
    for (const auto &item : list.m_items) {
      count += item.m_fields.m_checked;
    }
  }
  return count;
}

const TodoGroup *TodoDocument::findGroup(const QString &p_key) const {
  for (const auto &group : m_groups) {
    if (group.m_key == p_key) {
      return &group;
    }
  }
  return nullptr;
}

const TodoGroup *TodoDocument::defaultGroup() const {
  for (const auto &group : m_groups) {
    if (group.m_isDefault) {
      return &group;
    }
  }
  return nullptr;
}

const TodoGroup *TodoDocument::groupForList(const TodoList &p_list) const {
  return p_list.m_groupIndex >= 0 && p_list.m_groupIndex < m_groups.size()
             ? &m_groups[p_list.m_groupIndex]
             : nullptr;
}

const TodoList *TodoDocument::findList(const QString &p_key) const {
  for (const auto &list : m_lists) {
    if (list.m_key == p_key) {
      return &list;
    }
  }
  return nullptr;
}

const TodoList *TodoDocument::defaultTaskList() const {
  for (const auto &list : m_lists) {
    if (list.m_properties.value(QStringLiteral("default")).toBool()) {
      return &list;
    }
  }
  return nullptr;
}

const TodoItem *TodoDocument::findItem(const QString &p_key, const TodoList **p_list) const {
  if (p_list) {
    *p_list = nullptr;
  }
  for (const auto &list : m_lists) {
    for (const auto &item : list.m_items) {
      if (item.m_key == p_key) {
        if (p_list) {
          *p_list = &list;
        }
        return &item;
      }
    }
  }
  return nullptr;
}

QString TodoDocument::taskLinkAnchor(const TodoDocument &p_document, const TodoItem &p_item) {
  Q_UNUSED(p_document);
  return p_item.m_anchor.isEmpty() ? p_item.m_key : p_item.m_anchor;
}

const TodoItem *TodoDocument::findItemByAnchor(const QString &p_anchor,
                                               const TodoList **p_list) const {
  if (p_list) {
    *p_list = nullptr;
  }
  if (p_anchor.isEmpty()) {
    return nullptr;
  }
  static constexpr QLatin1StringView c_sourcePrefix{"source:"};
  if (p_anchor.startsWith(c_sourcePrefix)) {
    const int secondColon = int(p_anchor.indexOf(QLatin1Char(':'), c_sourcePrefix.size()));
    if (secondColon > c_sourcePrefix.size()) {
      const QString key = p_anchor.left(secondColon);
      const TodoList *list = nullptr;
      const TodoItem *item = findItem(key, &list);
      if (!item || !item->m_id.isEmpty() || item->m_anchor != p_anchor) {
        return nullptr;
      }
      if (p_list) {
        *p_list = list;
      }
      return item;
    }
  }
  return findItem(p_anchor, p_list);
}
