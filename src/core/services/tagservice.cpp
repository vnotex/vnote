#include "tagservice.h"

#include <QtGlobal>

#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookiogate.h>

using namespace vnotex;

TagService::TagService(VxCoreContextHandle p_context, HookManager *p_hookMgr, QObject *p_parent)
    : TagCoreService(p_context, p_parent), m_hookMgr(p_hookMgr) {
  Q_ASSERT(m_hookMgr);
}

TagService::~TagService() {}

QObject *TagService::asQObject() { return this; }

VxCoreError TagService::editTagChecked(const TagEdit &p_edit, NotebookIoGate &p_gate,
                                       const EditGuard &p_guard) {
  if (!p_guard)
    return VXCORE_ERR_INVALID_PARAM;
  return applyEdit(p_edit, &p_gate, p_guard);
}

VxCoreError TagService::applyEdit(const TagEdit &p_edit, NotebookIoGate *p_gate,
                                  const EditGuard &p_guard) {
  using Kind = TagEdit::Kind;
  const auto &book = p_edit.notebookId;
  const auto &name = p_edit.name;
  const auto commit = [&]() -> VxCoreError {
    if (p_gate) {
      NotebookIoGate::ScopedTryLock lock(*p_gate, book, 250);
      if (!lock.isLocked())
        return VXCORE_ERR_BUSY;
      QStringList busy;
      const auto error = p_guard(busy);
      return error == VXCORE_OK ? TagCoreService::editTagChecked(p_edit, busy) : error;
    }

    // Interactive callers already own their editor state and use path-based edits.
    bool ok = false;
    switch (p_edit.kind) {
    case Kind::Create:
      ok = TagCoreService::createTags(book, {name});
      break;
    case Kind::Delete:
      ok = TagCoreService::deleteTag(book, name);
      break;
    case Kind::Add:
      ok = TagCoreService::tagFile(book, p_edit.filePath, name);
      break;
    case Kind::Remove:
      ok = TagCoreService::untagFile(book, p_edit.filePath, name);
      break;
    }
    return ok ? VXCORE_OK : VXCORE_ERR_UNKNOWN;
  };

  const auto run = [&](const auto &event, const QString &before, const QString &after) {
    HookContext context;
    const auto args = event.toVariantMap();
    if (m_hookMgr->doAction(before, args, &context) || (p_gate && context.hasFailed()))
      return VXCORE_ERR_CANCELLED;
    auto error = commit();
    if (error == VXCORE_OK) {
      m_hookMgr->doAction(after, args, &context);
      if (p_gate && context.hasFailed())
        error = VXCORE_ERR_MUTATION_RECOVERY_REQUIRED;
    }
    if (error == VXCORE_OK || error == VXCORE_ERR_MUTATION_RECOVERY_REQUIRED)
      emit tagsChanged(book);
    return error;
  };
  if (p_edit.kind == Kind::Create || p_edit.kind == Kind::Delete) {
    const bool create = p_edit.kind == Kind::Create;
    const TagOperationEvent event{
        book, name, {}, create ? QStringLiteral("create") : QStringLiteral("delete")};
    return run(event, create ? HookNames::TagBeforeCreate : HookNames::TagBeforeDelete,
               create ? HookNames::TagAfterCreate : HookNames::TagAfterDelete);
  }
  const bool add = p_edit.kind == Kind::Add;
  const FileTagEvent event{
      book, p_edit.filePath, name, {}, add ? QStringLiteral("tag") : QStringLiteral("untag")};
  return run(event, add ? HookNames::FileBeforeTag : HookNames::FileBeforeUntag,
             add ? HookNames::FileAfterTag : HookNames::FileAfterUntag);
}

// ============ Tag Lifecycle (with hooks) ============

bool TagService::createTag(const QString &p_notebookId, const QString &p_tagName) {
  return applyEdit({TagEdit::Kind::Create, p_notebookId, p_tagName, {}, {}}) == VXCORE_OK;
}

bool TagService::createTags(const QString &p_notebookId, const QStringList &p_names) {
  TagOperationEvent event;
  event.notebookId = p_notebookId;
  event.operation = QStringLiteral("create");
  for (const auto &name : p_names) {
    event.tagName = name;
    if (m_hookMgr->doAction(HookNames::TagBeforeCreate, event))
      return false;
  }
  if (!TagCoreService::createTags(p_notebookId, p_names))
    return false;
  for (const auto &name : p_names) {
    event.tagName = name;
    m_hookMgr->doAction(HookNames::TagAfterCreate, event);
  }
  emit tagsChanged(p_notebookId);
  return true;
}

bool TagService::deleteTag(const QString &p_notebookId, const QString &p_tagName) {
  return applyEdit({TagEdit::Kind::Delete, p_notebookId, p_tagName, {}, {}}) == VXCORE_OK;
}

bool TagService::moveTag(const QString &p_notebookId, const QString &p_tagName,
                         const QString &p_parentTag) {
  TagOperationEvent event;
  event.notebookId = p_notebookId;
  event.tagName = p_tagName;
  event.parentTag = p_parentTag;
  event.operation = QStringLiteral("move");
  if (m_hookMgr->doAction(HookNames::TagBeforeMove, event)) {
    return false; // Cancelled by plugin.
  }

  bool ok = TagCoreService::moveTag(p_notebookId, p_tagName, p_parentTag);

  if (ok) {
    m_hookMgr->doAction(HookNames::TagAfterMove, event);
    emit tagsChanged(p_notebookId);
  }
  return ok;
}

// ============ File-Tag Operations (with hooks) ============

bool TagService::tagFile(const QString &p_notebookId, const QString &p_filePath,
                         const QString &p_tagName) {
  return applyEdit({TagEdit::Kind::Add, p_notebookId, p_tagName, p_filePath, {}}) == VXCORE_OK;
}

bool TagService::untagFile(const QString &p_notebookId, const QString &p_filePath,
                           const QString &p_tagName) {
  return applyEdit({TagEdit::Kind::Remove, p_notebookId, p_tagName, p_filePath, {}}) == VXCORE_OK;
}

bool TagService::updateFileTags(const QString &p_notebookId, const QString &p_filePath,
                                const QString &p_tagsJson) {
  FileTagEvent event;
  event.notebookId = p_notebookId;
  event.filePath = p_filePath;
  event.tagsJson = p_tagsJson;
  event.operation = QStringLiteral("update_tags");
  if (m_hookMgr->doAction(HookNames::FileBeforeTag, event)) {
    return false; // Cancelled by plugin.
  }

  bool ok = TagCoreService::updateFileTags(p_notebookId, p_filePath, p_tagsJson);

  if (ok) {
    m_hookMgr->doAction(HookNames::FileAfterTag, event);
    emit tagsChanged(p_notebookId);
  }
  return ok;
}

// ============ Pass-through (no hooks) ============

bool TagService::createTagPath(const QString &p_notebookId, const QString &p_tagPath) {
  bool ok = TagCoreService::createTagPath(p_notebookId, p_tagPath);
  if (ok) {
    emit tagsChanged(p_notebookId);
  }
  return ok;
}

QVector<TagRecord> TagService::listTags(const QString &p_notebookId, VxCoreError *p_error) const {
  return TagCoreService::listTags(p_notebookId, p_error);
}

QVector<TagCountRecord> TagService::countFilesByTag(const QString &p_notebookId) const {
  return TagCoreService::countFilesByTag(p_notebookId);
}

SearchResult TagService::searchByTags(const QString &p_notebookId, const QStringList &p_tags) {
  return TagCoreService::searchByTags(p_notebookId, p_tags);
}

QVector<TagFileMatch> TagService::findFilesByTags(const QString &p_notebookId,
                                                  const QStringList &p_tags, const QString &p_op) {
  return TagCoreService::findFilesByTags(p_notebookId, p_tags, p_op);
}
