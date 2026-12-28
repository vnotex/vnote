#ifndef VNOTEX_TODODOCUMENT_H
#define VNOTEX_TODODOCUMENT_H

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace vnotex {

struct TodoDiagnostic {
  int m_line = 1;
  QString m_code;
  QString m_message;
};

struct TodoTaskFields {
  QString m_title;
  bool m_checked = false;
  bool m_important = false;
  QDate m_due;
  QDate m_myDay;
  QStringList m_tags;
  QString m_note;
};

struct TodoStep {
  QString m_title;
  bool m_checked = false;
};

struct TodoItem {
  QString m_key;    // id:<persisted ID> or source:<utf16 offset>; never serialize this key.
  QString m_id;     // Empty only when the metadata has no id key.
  QString m_anchor; // Persisted "id:<id>" or content-validated "source:<offset>:<sha256>".
  QString m_listKey;
  TodoTaskFields m_fields;
  QDateTime m_createdAt;   // Immutable creation instant; invalid for legacy tasks without one.
  QDateTime m_completedAt; // Completion instant; invalid when incomplete or for legacy tasks.
  QJsonObject m_properties;
  QVector<TodoStep> m_steps;
  int m_endLine = 1;
  int m_line = 1;
};

struct TodoGroup {
  static QString defaultTitle() { return QStringLiteral("Default"); }

  QString m_key;
  QString m_id;
  QString m_title;
  QJsonObject m_properties;
  int m_firstList = 0;
  int m_listCount = 0;
  bool m_setext = false;
  bool m_implicit = false;
  bool m_isDefault = false;
  int m_endLine = 1;
  int m_line = 1;
};

struct TodoList {
  QString m_key;
  QString m_id;
  QString m_title;
  QString m_description;
  QJsonObject m_properties;
  QVector<TodoItem> m_items;
  int m_groupIndex = -1; // Snapshot-local index in TodoDocument::m_groups.
  bool m_setext = false;
  int m_line = 1;
  int m_endLine = 1;
};

class TodoDocument;

struct TodoOperationResult {
  bool m_ok = false;
  bool m_changed = false;
  QString m_content;
  QString m_createdKey;
  QString m_selectKey;
  QString m_expandGroupKey;
  bool m_typing = false;
  QHash<QString, QString> m_keyMap;
  QJsonObject m_documentJson;
  QString m_errorCode;
  QString m_errorMessage;
  int m_diagnosticLine = 0;
  QString m_diagnosticCode;
  QString m_diagnosticMessage;
};

struct TodoArchiveResult {
  bool m_ok = false;
  bool m_hasCompleted = false;
  QString m_archiveContent;
  QString m_remainingContent;
  QHash<QString, QString> m_keyMap;
  QJsonObject m_documentJson;
  QString m_errorCode;
  QString m_errorMessage;
};

class TodoDocument {
public:
  static TodoDocument parse(const QString &p_source);
  static TodoDocument fromJson(const QString &p_source, const QJsonObject &p_json);
  static QString encodeMetadata(const QString &p_kind, const QJsonObject &p_properties);
  // Adds one outer blockquote level. Nonempty output ends in p_lineEnding;
  // input line endings are normalized; empty input removes the quote block.
  static QString quoteMarkdown(const QString &p_markdown, const QString &p_indent = {},
                               const QString &p_lineEnding = QStringLiteral("\n"));
  static TodoOperationResult applyOperation(const QString &p_source, const QJsonObject &p_op);
  static TodoArchiveResult buildCompletedTaskArchive(const QString &p_source);
  static QString translateDiagnostic(const QString &p_code, const QString &p_fallback);

  bool isValid() const { return m_diagnostics.isEmpty(); }
  int getCompletedTaskCount() const;
  const TodoGroup *findGroup(const QString &p_key) const;
  const TodoGroup *defaultGroup() const;
  const TodoGroup *groupForList(const TodoList &p_list) const;
  const TodoList *findList(const QString &p_key) const;
  // Default task storage is identified by metadata, never by its display title.
  const TodoList *defaultTaskList() const;
  const TodoItem *findItem(const QString &p_key, const TodoList **p_list = nullptr) const;
  // Stable graph anchor: persisted "id:<id>", or content-validated "source:<offset>:<sha256>".
  static QString taskLinkAnchor(const TodoDocument &p_document, const TodoItem &p_item);
  const TodoItem *findItemByAnchor(const QString &p_anchor,
                                   const TodoList **p_list = nullptr) const;

  QString m_source;
  QString m_lineEnding = QStringLiteral("\n");
  QVector<TodoGroup> m_groups;
  QVector<TodoList> m_lists;
  QVector<TodoDiagnostic> m_diagnostics;
  QJsonObject m_properties;
};

} // namespace vnotex

#endif // VNOTEX_TODODOCUMENT_H
