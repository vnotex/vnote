#include "management.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>

#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/syncworkqueuemanager.h>
#include <core/services/tagservice.h>
#include <vxcore/notebook_json_keys.h>

namespace vnotex::owneripc {
namespace {
ApiResult tagError(VxCoreError p_error) {
  switch (p_error) {
  case VXCORE_ERR_FILE_CHANGED_OUTSIDE:
    return managementError(412, "precondition_failed");
  case VXCORE_ERR_ENCRYPTION_LOCKED:
  case VXCORE_ERR_ENCRYPTION_FORMAT:
    return managementError(422, "protected_note_unavailable");
  case VXCORE_ERR_CANCELLED:
    return managementError(503, "cancelled");
  case VXCORE_ERR_MUTATION_RECOVERY_REQUIRED: {
    auto result = managementError(409, "recovery_required");
    result.committed = true;
    result.data.insert("recoveryRequired", true);
    return result;
  }
  default:
    return storageError(p_error);
  }
}

// A cascade may touch files in many folders, including files not yet in the tag
// index. Supply editor paths and bundled comment-owner UUIDs to the native walk.
void collectConflicts(ServiceLocator &p_services, const QString &p_book, const QString &p_root,
                      QStringList &p_busy) {
  if (auto *buffers = p_services.get<BufferService>()) {
    for (const auto &entry : buffers->listBuffers()) {
      const auto buffer = entry.toObject();
      auto path = buffer.value("filePath").toString();
      if (QDir::isAbsolutePath(path))
        path = QDir(p_root).relativeFilePath(path);
      else if (buffer.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString() != p_book)
        continue;
      if (!path.isEmpty())
        p_busy.append(QDir::cleanPath(path));
    }
  }
  if (auto *comments = p_services.get<CommentService>()) {
    for (const auto &store : comments->syncProtectedPaths(p_book))
      p_busy.append(QFileInfo(store).dir().dirName());
  }
}
} // namespace

ApiResult manageTags(const ManagementContext &p_context, const ManagementRequest &p_command) {
  auto &services = p_context.services;
  const auto &book = p_command.notebookId;
  auto *notebooks = services.get<NotebookCoreService>();
  auto *tags = services.get<TagService>();
  if (!notebooks || !tags)
    return managementError(503, "unavailable");

  using Action = ManagementAction;
  if (p_command.action == Action::ListTags) {
    VxCoreError error;
    const auto definitions = tags->listTags(book, &error);
    if (error != VXCORE_OK)
      return storageError(error);
    QJsonArray items;
    for (const auto &tag : definitions)
      items.append(QJsonObject{{QLatin1String(vxcore::kJsonKeyName), tag.m_name},
                               {QLatin1String(vxcore::kJsonKeyParent), tag.m_parent}});
    ApiResult result;
    result.data.insert("items", items);
    return result;
  }

  auto *gate = services.get<NotebookIoGate>();
  auto *queue = services.get<SyncWorkQueueManager>();
  if (!gate || !queue ||
      (!p_context.offline && (!services.has<BufferService>() || !services.has<CommentService>())))
    return managementError(503, "unavailable");
  auto maintenance = queue->tryAcquireMaintenance({book});
  if (!maintenance)
    return managementError(503, "resource_busy");

  const auto root = notebooks->buildAbsolutePath(book, {});
  if (root.isEmpty() || notebooks->isNotebookReadOnly(book))
    return managementError(403, "read_only");
  TagEdit edit{TagEdit::Kind::Create, book, p_command.name, {}, p_command.nodeId};
  switch (p_command.action) {
  case Action::CreateTag:
    break;
  case Action::DeleteTag:
    edit.kind = TagEdit::Kind::Delete;
    break;
  case Action::AddTag:
  case Action::RemoveTag: {
    edit.kind = p_command.action == Action::AddTag ? TagEdit::Kind::Add : TagEdit::Kind::Remove;
    const auto node = p_context.resolve(book, edit.fileId, false);
    if (node.error.status)
      return node;
    edit.filePath = node.data.value("path").toString();
    break;
  }
  default:
    return managementError(400, "invalid_request");
  }

  ApiResult validation;
  const auto error = tags->editTagChecked(edit, *gate, [&](QStringList &busy) {
    if (!p_context.active())
      return VXCORE_ERR_CANCELLED;
    if (notebooks->buildAbsolutePath(book, {}) != root || !safeBook(p_context, root, book))
      return VXCORE_ERR_FILE_CHANGED_OUTSIDE;
    if (notebooks->checkTransferState(book) != VXCORE_OK)
      return VXCORE_ERR_INVALID_STATE;
    if (!edit.fileId.isEmpty()) {
      validation = p_context.resolve(book, edit.fileId, false);
      if (validation.error.status || validation.data.value("path").toString() != edit.filePath)
        return VXCORE_ERR_FILE_CHANGED_OUTSIDE;
      if (validation.data.value(QLatin1String(vxcore::kJsonKeyReadOnly)).toBool())
        return VXCORE_ERR_READ_ONLY;
      auto *comments = services.get<CommentService>();
      if (comments && comments->isBusy({book, edit.filePath}))
        return VXCORE_ERR_BUSY;
    }
    if (edit.kind != TagEdit::Kind::Create)
      collectConflicts(services, book, root, busy);
    return VXCORE_OK;
  });
  if (validation.error.status)
    return validation;
  if (error != VXCORE_OK)
    return tagError(error);
  return managementSuccess(book, edit.fileId.isEmpty() ? book : edit.fileId);
}
} // namespace vnotex::owneripc
