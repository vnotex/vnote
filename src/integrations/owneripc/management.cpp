#include "management.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>

#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/configcoreservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/searchservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <integrations/httpapi/vnoteapibackend.h>
#include <vxcore/notebook_json_keys.h>

namespace vnotex::owneripc {
ApiResult storageError(int p_error) {
  switch (p_error) {
  case VXCORE_ERR_BUSY:
  case VXCORE_ERR_SYNC_IN_PROGRESS:
    return managementError(503, "resource_busy");
  case VXCORE_ERR_ALREADY_EXISTS:
    return managementError(409, "name_conflict");
  case VXCORE_ERR_NOT_FOUND:
  case VXCORE_ERR_NODE_NOT_EXISTS:
    return managementError(404, "not_found");
  case VXCORE_ERR_READ_ONLY:
  case VXCORE_ERR_PERMISSION_DENIED:
    return managementError(403, "read_only");
  case VXCORE_ERR_UNSUPPORTED:
    return managementError(422, "unsupported_operation");
  case VXCORE_ERR_INVALID_PARAM:
    return managementError(400, "invalid_request");
  case VXCORE_ERR_INVALID_STATE:
  case VXCORE_ERR_SYNC_CONFLICT:
  case VXCORE_ERR_ENCRYPTION_RECOVERY_REQUIRED:
  case VXCORE_ERR_NOTE_LINK_RECOVERY_REQUIRED:
  case VXCORE_ERR_INTENT_RECOVERY_REQUIRED:
    return managementError(409, "recovery_required");
  default:
    return managementError(500, "operation_failed");
  }
}
namespace {
using Action = ManagementAction;

// A raw registration must not turn VNote's installation, tokens or session
// into editable notes. Check both directions, also for a not-yet-created leaf.
bool overlaps(const QString &p_a, const QString &p_b) {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
  constexpr auto sensitivity = Qt::CaseInsensitive;
#else
  constexpr auto sensitivity = Qt::CaseSensitive;
#endif
  const auto a = QDir::cleanPath(p_a) + '/';
  const auto b = QDir::cleanPath(p_b) + '/';
  return a.startsWith(b, sensitivity) || b.startsWith(a, sensitivity);
}

QString physicalRoot(const QString &p_path) {
  if (p_path.isEmpty() || !QDir::isAbsolutePath(p_path))
    return {};
  QFileInfo info(p_path);
  QStringList missing;
  while (!info.exists()) {
    if (info.isSymLink() || info.isJunction() || info.fileName().isEmpty())
      return {};
    missing.prepend(info.fileName());
    const auto parent = info.absolutePath();
    if (parent == info.absoluteFilePath())
      return {};
    info.setFile(parent);
  }
  const auto path = info.canonicalFilePath();
  if (path.isEmpty() || !info.isDir())
    return {};
  return missing.isEmpty() ? path : QDir(path).filePath(missing.join('/'));
}
} // namespace

bool safeBook(const ManagementContext &p_context, const QString &p_root, const QString &p_id) {
  auto *config = p_context.services.get<ConfigCoreService>();
  const auto root = physicalRoot(p_root);
  if (!config || root.isEmpty() || QDir(root).isRoot())
    return false;
  for (const auto &path :
       {QCoreApplication::applicationDirPath(), config->getDataPath(DataLocation::App),
        config->getDataPath(DataLocation::Local)}) {
    const auto reserved = physicalRoot(path);
    if (reserved.isEmpty() || overlaps(root, reserved))
      return false;
  }
  // Native owner admission also covers unavailable/aliased session records.
  // Check the desktop's currently registered set independently of the command.
  const auto disjoint = [&](const QJsonArray &records) {
    for (const auto &entry : records) {
      const auto record = entry.toObject();
      const auto other =
          physicalRoot(record.value(QLatin1String(vxcore::kJsonKeyRootFolder)).toString());
      if (other.isEmpty())
        return false;
      if (!p_id.isEmpty() && record.value(QLatin1String(vxcore::kJsonKeyId)) == p_id &&
          other == root)
        continue;
      if (overlaps(root, other))
        return false;
    }
    return true;
  };
  return disjoint(config->getSessionConfig().value("notebooks").toArray()) &&
         disjoint(p_context.services.get<NotebookCoreService>()->listNotebooks());
}

namespace {
ApiResult registrationHookFailure(const QString &p_id) {
  auto result = managementSuccess(p_id, p_id);
  result.error = {500, "after_hook_failed", "Registration changed but notification failed"};
  return result;
}

ApiResult registerBook(const ManagementContext &p_context, NotebookCoreService &p_core,
                       const ManagementRequest &p_command) {
  if (!safeBook(p_context, p_command.root, {}))
    return managementError(409, "registration_conflict");
  const bool create = p_command.action == Action::CreateNotebook;
  const auto type = p_command.type == "raw" ? NotebookType::Raw : NotebookType::Bundled;
  const auto name = create ? p_command.name : QFileInfo(p_command.root).fileName();
  bool created = false;
  QString id;
  if (!p_context.active())
    return managementError(503, "cancelled");
  const auto error = p_core.registerOwnerNotebook(p_command.root, name, type, create, id, created);
  if (error == VXCORE_OK)
    return managementSuccess(id, id);
  if (error == VXCORE_ERR_MUTATION_RECOVERY_REQUIRED && !id.isEmpty())
    return registrationHookFailure(id);
  auto result = storageError(error);
  if (created) {
    // The directory may contain a complete notebook even if registration
    // failed. Never erase that tree or report a retryable clean failure.
    result.committed = true;
    result.data.insert("recoveryRequired", true);
  }
  return result;
}

ApiResult closeBook(const ManagementContext &p_context, NotebookCoreService &p_core,
                    const QString &p_id) {
  auto *buffers = p_context.services.get<BufferService>();
  auto *comments = p_context.services.get<CommentService>();
  auto *queues = p_context.services.get<SyncWorkQueueManager>();
  if (!buffers || !comments || !queues)
    return managementError(503, "unavailable");
  const auto idle = [&] {
    if (!p_context.active() || !comments->syncProtectedPaths(p_id).isEmpty() ||
        queues->hasPending(p_id))
      return false;
    for (const auto &buffer : buffers->listBuffers()) {
      if (buffer.toObject().value(QLatin1String(vxcore::kJsonKeyNotebookId)) == p_id)
        return false;
    }
    return true;
  };
  auto lease = queues->tryAcquireMaintenance({p_id});
  if (!lease || !idle())
    return managementError(503, "resource_busy");
  auto error = p_core.checkOwnerClose(p_id);
  if (error != VXCORE_OK)
    return storageError(error);
  const auto guard = [&] {
    error = idle() ? p_core.checkOwnerClose(p_id) : VXCORE_ERR_BUSY;
    return error == VXCORE_OK;
  };
  VxCoreError commit = VXCORE_OK;
  if (!p_core.closeNotebook(p_id, nullptr, guard, &commit)) {
    if (error != VXCORE_OK)
      return storageError(error);
    if (commit == VXCORE_ERR_MUTATION_RECOVERY_REQUIRED)
      return registrationHookFailure(p_id);
    return commit == VXCORE_OK ? managementError(409, "close_refused") : storageError(commit);
  }
  return managementSuccess(p_id, p_id);
}
} // namespace

ApiResult managementError(int p_status, const char *p_code) {
  return {{}, {p_status, QString::fromLatin1(p_code), QStringLiteral("Notebook operation failed")}};
}

ApiResult managementSuccess(const QString &p_notebookId, const QString &p_id) {
  return {{{QLatin1String(vxcore::kJsonKeyNotebookId), p_notebookId},
           {QLatin1String(vxcore::kJsonKeyId), p_id}},
          {},
          true,
          true};
}

bool ManagementContext::active() const {
  return request.authorized && request.authorized() &&
         (!request.cancelled || !request.cancelled->load());
}

ApiResult ManagementContext::resolve(const QString &p_book, const QString &p_id, bool p_folder,
                                     const QString &p_version) const {
  return backend.resolveOwnerNode(request, p_book, p_id, p_folder, p_version);
}

ApiResult manage(const ManagementContext &p_context, const ManagementRequest &p_command) {
  const auto &principal = p_context.request.principal;
  if (principal.tokenId != QLatin1String("local-owner"))
    return managementError(403, "permission_denied");
  if (!p_context.active())
    return managementError(503, "cancelled");
  auto *core = p_context.services.get<NotebookCoreService>();
  auto *search = p_context.services.get<SearchService>();
  if (!core || (search && search->isSearching()))
    return managementError(503, "resource_busy");
  if (p_command.action == Action::CreateNotebook || p_command.action == Action::OpenNotebook)
    return registerBook(p_context, *core, p_command);

  const auto &book = p_command.notebookId;
  const auto &destination = p_command.destinationNotebookId;
  QStringList books{book};
  if (!destination.isEmpty() && destination != book)
    books.append(destination);
  const bool tag = p_command.action == Action::ListTags || p_command.action == Action::CreateTag ||
                   p_command.action == Action::DeleteTag || p_command.action == Action::AddTag ||
                   p_command.action == Action::RemoveTag;
  for (const auto &id : books) {
    if (!principal.notebookIds.contains(id))
      return managementError(404, "not_found");
    const auto config = core->getNotebookConfig(id);
    if (config.isEmpty())
      return managementError(404, "not_found");
    if (!safeBook(p_context, config.value(QLatin1String(vxcore::kJsonKeyRootFolder)).toString(),
                  id))
      return managementError(409, "registration_conflict");
    if (p_command.action == Action::CloseNotebook)
      return closeBook(p_context, *core, id);
    if ((tag || books.size() > 1) &&
        config.value(QLatin1String(vxcore::kJsonKeyType)) != QLatin1String("bundled"))
      return managementError(422, "unsupported_operation");
    if (p_command.mutates() && core->isNotebookReadOnly(id))
      return managementError(403, "read_only");
  }
  if (p_context.offline && p_command.mutates()) {
    auto *gate = p_context.services.get<NotebookIoGate>();
    if (!gate)
      return managementError(503, "unavailable");
    for (const auto &id : books) {
      NotebookIoGate::ScopedTryLock lock(*gate, id, 0);
      if (!lock.isLocked() || !p_context.active())
        return managementError(503, "resource_busy");
      const auto error = core->prepareOwnerMutation(id);
      if (error != VXCORE_OK)
        return storageError(error);
    }
  }
  switch (p_command.action) {
  case Action::CreateFolder:
  case Action::RenameFolder:
  case Action::MoveFolder:
  case Action::MoveNote: {
    auto result = manageNodes(p_context, p_command);
    if (result.committed || result.data.value("recoveryRequired").toBool()) {
      for (const auto &id : books)
        emit core->ownerTreeChanged(id);
    }
    return result;
  }
  case Action::ListTags:
  case Action::CreateTag:
  case Action::AddTag:
  case Action::RemoveTag:
  case Action::DeleteTag:
    return manageTags(p_context, p_command);
  default:
    return managementError(400, "invalid_request");
  }
}
} // namespace vnotex::owneripc
