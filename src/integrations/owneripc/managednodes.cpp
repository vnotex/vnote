#include "management.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/hookmanager.h>
#include <core/services/nodetransferservice.h>
#include <core/services/searchservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <filesystem>
#include <vxcore/notebook_json_keys.h>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace vnotex::owneripc {
namespace {
using Action = ManagementAction;
namespace fs = std::filesystem;

ApiResult busy() { return managementError(503, "resource_busy"); }
ApiResult conflict() { return managementError(409, "name_conflict"); }
ApiResult changed() { return managementError(412, "precondition_failed"); }
ApiResult unsafe() { return managementError(403, "permission_denied"); }
ApiResult protectedNote() { return managementError(422, "protected_note_unavailable"); }

ApiResult partial(const QString &book, const QString &id, bool retained = false) {
  auto result = managementError(409, retained ? "source_retained" : "recovery_required");
  result.committed = true;
  result.data.insert(QLatin1String(vxcore::kJsonKeyNotebookId), book);
  if (!id.isEmpty())
    result.data.insert("id", id);
  result.data.insert(retained ? "sourceRetained" : "recoveryRequired", true);
  return result;
}

ApiResult failed(VxCoreError error) {
  switch (error) {
  case VXCORE_ERR_INVALID_STATE:
  case VXCORE_ERR_FILE_CHANGED_OUTSIDE:
    return changed();
  case VXCORE_ERR_CANCELLED:
    return managementError(409, "cancelled");
  case VXCORE_ERR_ENCRYPTION_LOCKED:
  case VXCORE_ERR_ENCRYPTION_FORMAT:
    return protectedNote();
  default:
    return storageError(error);
  }
}

QString join(const QString &folder, const QString &name) {
  return folder.isEmpty() ? name : folder + '/' + name;
}
QString parentOf(const QString &path) {
  const auto slash = path.lastIndexOf('/');
  return slash < 0 ? QString() : path.left(slash);
}

bool within(const QString &path, const QString &scope) {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
  constexpr auto sensitivity = Qt::CaseInsensitive;
#else
  constexpr auto sensitivity = Qt::CaseSensitive;
#endif
  return !scope.isEmpty() &&
         (path.compare(scope, sensitivity) == 0 || path.startsWith(scope + '/', sensitivity));
}

// A broken link, an inaccessible entry or an unexpected device is never a free name.
enum class Entry { Missing, File, Directory, Unsafe };
Entry inspect(const fs::path &path) {
  std::error_code ec;
  const auto status = fs::symlink_status(path, ec);
  if (status.type() == fs::file_type::not_found)
    return Entry::Missing;
  if (ec || fs::is_symlink(status))
    return Entry::Unsafe;
#ifdef Q_OS_WIN
  const auto attrs = GetFileAttributesW(path.c_str());
  if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
    return Entry::Unsafe;
#endif
  if (fs::is_directory(status))
    return Entry::Directory;
  return fs::is_regular_file(status) && fs::hard_link_count(path, ec) == 1 && !ec ? Entry::File
                                                                                  : Entry::Unsafe;
}
Entry inspect(const QString &path) { return inspect(QFileInfo(path).filesystemFilePath()); }

bool ordinary(const QString &name) {
  return !name.isEmpty() && !name.startsWith('.') && !name.endsWith('.') && !name.endsWith(' ') &&
         !name.contains(':') && !name.contains('\\') && !name.contains('/') &&
         !name.contains(QChar::Null) && name.compare("vx_notebook", Qt::CaseInsensitive) != 0;
}

bool protectedRecord(const QJsonObject &record) {
  const auto marker = record.value("metadata").toObject().value("encrypted");
  return record.value("name").toString().endsWith(".vne", Qt::CaseInsensitive) ||
         (!marker.isUndefined() && marker.toBool(true));
}

QJsonObject readIndex(const QString &path) {
  QFile file(path);
  if (inspect(path) != Entry::File || !file.open(QIODevice::ReadOnly))
    return {};
  constexpr qint64 maxIndexBytes = 16 * 1024 * 1024;
  if (file.size() > maxIndexBytes)
    return {};
  const auto bytes = file.read(maxIndexBytes + 1);
  if (bytes.size() > maxIndexBytes || !file.atEnd())
    return {};
  const auto config = QJsonDocument::fromJson(bytes).object();
  if (file.error() != QFile::NoError || !config.value("files").isArray() ||
      !config.value("folders").isArray() || config.value("id").toString().isEmpty())
    return {};
  return config;
}

// The content rename carries *everything* below the folder, including unindexed files.
// The parallel bundled tree may also contain protected records missing from the disk.
ApiResult checkTree(const QString &root, bool metadata = false) {
  std::error_code ec;
  const auto path = QFileInfo(root).filesystemFilePath();
  if (inspect(path) != Entry::Directory)
    return unsafe();
  for (fs::recursive_directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
    const auto entry = inspect(it->path());
    const QFileInfo info(it->path());
    const auto name = info.fileName();
    if ((entry != Entry::File && entry != Entry::Directory) || !ordinary(name))
      return unsafe();
    if (name.endsWith(".vswp", Qt::CaseInsensitive))
      return conflict();
    if (name.endsWith(".vne", Qt::CaseInsensitive))
      return protectedNote();
    if (metadata && name == QLatin1String("vx.json")) {
      const auto config = readIndex(info.filePath());
      if (config.isEmpty())
        return unsafe();
      for (const auto &record : config.value("files").toArray()) {
        const auto file = record.toObject();
        if (!ordinary(file.value("name").toString()) || !ordinary(file.value("id").toString()))
          return unsafe();
        if (protectedRecord(file))
          return protectedNote();
      }
      for (const auto &folder : config.value("folders").toArray()) {
        if (!ordinary(folder.toString()))
          return unsafe();
      }
    }
  }
  return ec ? unsafe() : ApiResult{};
}

struct Book {
  QString id, root, assets, recycle;
  bool raw = false;

  bool allows(const QString &path) const {
    const auto absolute = join(root, path);
    if (within(absolute, recycle) || within(recycle, absolute) ||
        path.endsWith(CommentService::siblingSuffix(), Qt::CaseInsensitive))
      return false;
    const auto parts = path.split('/');
    const auto assetsRoot = assets.section('/', 0, 0);
    for (const auto &part : parts) {
      if (!ordinary(part) || part.compare(assetsRoot, Qt::CaseInsensitive) == 0 ||
          part.compare("vx_assets", Qt::CaseInsensitive) == 0 ||
          part.endsWith(".vswp", Qt::CaseInsensitive) || part.endsWith(".vne", Qt::CaseInsensitive))
        return false;
    }
    return true;
  }
};

Book bookInfo(NotebookCoreService &core, const QString &id) {
  const auto config = core.getNotebookConfig(id);
  const auto root = QDir::fromNativeSeparators(config.value(vxcore::kJsonKeyRootFolder).toString());
  const auto recycle = config.value(vxcore::kJsonKeyRecycleBinFolder).toString();
  return {id, root, config.value(vxcore::kJsonKeyAssetsFolder).toString(),
          recycle.isEmpty() ? QString() : QDir::cleanPath(QDir(root).absoluteFilePath(recycle)),
          config.value(vxcore::kJsonKeyType).toString() == QLatin1String("raw")};
}

// A reentrant hook can change the on-disk index without touching the warmed
// metadata cache. The import-path resolver proves the whole ancestor chain;
// check the authoritative leaf against the identity about to be mutated too.
ApiResult folderIndex(NotebookCoreService &core, const Book &book, const QString &path,
                      const QString &id, QString &directory) {
  directory = join(book.root, QStringLiteral("vx_notebook"));
  if (inspect(directory) != Entry::Directory)
    return unsafe();
  for (const auto &part : join(QStringLiteral("contents"), path).split('/', Qt::SkipEmptyParts)) {
    directory = join(directory, part);
    if (inspect(directory) != Entry::Directory ||
        inspect(join(directory, "vx.json")) != Entry::File)
      return unsafe();
  }
  const auto paths = core.getFolderImportPaths(book.id, path);
  if (!paths.isValid())
    return failed(paths.m_error);
  const auto disk = readIndex(join(directory, "vx.json"));
  const auto live = core.getFolderConfig(book.id, path);
  if (disk.isEmpty() || live.value("id") != disk.value("id") ||
      (!id.isEmpty() && disk.value("id").toString() != id) ||
      live.value("folders") != disk.value("folders"))
    return changed();
  const auto files = disk.value("files").toArray();
  const auto cached = live.value("files").toArray();
  if (files.size() != cached.size())
    return changed();
  for (qsizetype i = 0; i < files.size(); ++i) {
    const auto file = files.at(i).toObject();
    const auto previous = cached.at(i).toObject();
    if (file.value("id") != previous.value("id") || file.value("name") != previous.value("name") ||
        protectedRecord(file) != protectedRecord(previous))
      return changed();
  }
  return {};
}

struct Scope {
  QString path, assets, sibling;
  bool hasAssets = false, hasSibling = false;

  bool includes(const QString &candidate) const {
    return within(candidate, path) || within(candidate, assets) || within(candidate, sibling);
  }
};

ApiResult checkScope(const Book &book, const Scope &scope, BufferService &buffers,
                     CommentService &comments) {
  for (const auto &value : buffers.listBuffers()) {
    const auto buffer = value.toObject();
    const auto path = QDir::fromNativeSeparators(buffer.value("filePath").toString());
    if (path.isEmpty())
      continue;
    if (QDir::isAbsolutePath(path)) {
      if (scope.includes(QDir::cleanPath(path)) ||
          scope.includes(QFileInfo(path).canonicalFilePath()))
        return busy();
    } else if (buffer.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString() == book.id &&
               scope.includes(QDir(book.root).absoluteFilePath(path))) {
      return busy();
    }
  }
  for (const auto &path : comments.syncProtectedPaths(book.id)) {
    if (scope.includes(QDir(book.root).absoluteFilePath(path)))
      return busy();
  }
  return {};
}

struct Selection {
  QString source, parent, parentId, target;
  Scope from, to;
};

// Resolve the same command before hooks and again immediately before the commit. No
// callback, comment flush or plugin notification may run from the second invocation.
ApiResult selectNodes(const ManagementContext &context, const ManagementRequest &command,
                      const Book &source, const Book &destination, Selection &out) {
  auto &core = *context.services.get<NotebookCoreService>();
  auto &buffers = *context.services.get<BufferService>();
  auto &comments = *context.services.get<CommentService>();
  const bool create = command.action == Action::CreateFolder;
  const bool rename = command.action == Action::RenameFolder;
  const bool folder = command.action != Action::MoveNote;
  const bool cross = source.id != destination.id;
  if (!context.active())
    return managementError(503, "cancelled");
  if (auto *search = context.services.get<SearchService>(); search && search->isSearching())
    return busy();
  if (cross && (source.raw || destination.raw))
    return managementError(422, "unsupported_operation");
  for (const auto *book : {&source, &destination}) {
    if (book == &destination && !cross)
      break;
    const auto current = bookInfo(core, book->id);
    if (current.root != book->root || current.assets != book->assets || current.raw != book->raw ||
        current.recycle != book->recycle || inspect(book->root) != Entry::Directory ||
        !safeBook(context, book->root, book->id))
      return changed();
    if (core.isNotebookReadOnly(book->id))
      return managementError(403, "read_only");
    if (core.checkTransferState(book->id) != VXCORE_OK)
      return managementError(409, "recovery_required");
    if (!book->raw) {
      const auto control = join(book->root, QStringLiteral("vx_notebook"));
      if (inspect(control) != Entry::Directory ||
          inspect(join(control, "config.json")) != Entry::File)
        return unsafe();
      if (cross) {
        const auto staging = inspect(join(control, "vx_transfer"));
        if ((staging != Entry::Directory && staging != Entry::Missing) ||
            inspect(join(control, "config.json.transfer.tmp")) != Entry::Missing)
          return unsafe();
      }
    }
    if (!create) {
      for (const auto &part : book->assets.split('/')) {
        if (!ordinary(part))
          return unsafe();
      }
    }
  }
  if (!create) {
    const auto found = context.resolve(source.id, command.nodeId, folder, command.expectedVersion);
    if (found.error.status)
      return found;
    out.source = found.data.value("path").toString();
    if (!source.allows(out.source))
      return unsafe();
    out.from.path = join(source.root, out.source);
    if (inspect(out.from.path) != (folder ? Entry::Directory : Entry::File))
      return unsafe();
    if (!QFileInfo(out.from.path).isWritable())
      return managementError(403, "read_only");
  }
  QString requested = command.parentId;
  if (rename && !parentOf(out.source).isEmpty()) {
    requested = core.getFolderConfig(source.id, parentOf(out.source)).value("id").toString();
    if (requested.isEmpty())
      return changed();
  }
  const auto parent = context.resolve(destination.id, requested, true);
  if (parent.error.status)
    return parent;
  out.parent = parent.data.value("path").toString();
  out.parentId = parent.data.value("id").toString();
  if (out.parentId.isEmpty() || (rename && parentOf(out.source) != out.parent))
    return changed();
  const auto name = create || rename ? command.name : out.source.section('/', -1);
  out.target = join(out.parent, name);
  out.to.path = join(destination.root, out.target);
  if (!destination.allows(out.target) || (!cross && within(out.parent, out.source)))
    return unsafe();
  const auto parentPath = join(destination.root, out.parent);
  if (!QFileInfo(parentPath).isWritable())
    return managementError(403, "read_only");
  if (!cross && inspect(out.to.path) != Entry::Missing)
    return conflict();

  if (!destination.raw) {
    QString directory;
    if (auto result = folderIndex(core, destination, out.parent, out.parentId, directory);
        result.error.status)
      return result;
    if (!cross && inspect(join(directory, name)) != Entry::Missing)
      return conflict();
  }
  if (!create && !rename && !source.raw) {
    QString directory;
    if (auto result = folderIndex(core, source, parentOf(out.source), {}, directory);
        result.error.status)
      return result;
  }
  if (!create && folder) {
    if (auto result = checkTree(out.from.path); result.error.status)
      return result;
    if (!source.raw) {
      QString directory;
      if (auto result = folderIndex(core, source, out.source, command.nodeId, directory);
          result.error.status)
        return result;
      if (auto result = checkTree(directory, true); result.error.status)
        return result;
    }
  } else if (!folder) {
    if (protectedRecord(core.getFileInfo(source.id, out.source)))
      return protectedNote();
    if (inspect(out.from.path + ".vswp") != Entry::Missing ||
        (!cross && inspect(out.to.path + ".vswp") != Entry::Missing))
      return conflict();
    const auto scopeAssets = [&](const Book &book, Scope &scope, bool target) -> ApiResult {
      auto directory = parentOf(scope.path);
      for (const auto &part : book.assets.split('/')) {
        directory = join(directory, part);
        const auto state = inspect(directory);
        if ((state != Entry::Directory && state != Entry::Missing) ||
            within(directory, book.recycle) || within(book.recycle, directory))
          return unsafe();
      }
      scope.assets = join(directory, command.nodeId);
      const auto assets = inspect(scope.assets);
      if (target && assets != Entry::Missing)
        return conflict();
      scope.hasAssets = assets != Entry::Missing;
      if (book.raw) {
        scope.sibling = scope.path + CommentService::siblingSuffix();
        const auto store = inspect(scope.sibling);
        if ((target && store != Entry::Missing) ||
            inspect(scope.sibling + ".vswp") != Entry::Missing)
          return conflict();
        if (store != Entry::File && store != Entry::Missing)
          return unsafe();
        scope.hasSibling = store == Entry::File;
      }
      return scope.hasAssets ? checkTree(scope.assets) : ApiResult{};
    };
    if (auto result = scopeAssets(source, out.from, false); result.error.status)
      return result;
    if (auto result = scopeAssets(destination, out.to, true); result.error.status)
      return result;
  }
  if (!create) {
    if (auto result = checkScope(source, out.from, buffers, comments); result.error.status)
      return result;
  }
  return checkScope(destination, out.to, buffers, comments);
}

bool published(NotebookCoreService &core, const Book &book, const QString &id, const QString &path,
               bool folder) {
  if (id.isEmpty() || path.isEmpty() || core.getNodePathById(book.id, id) != path ||
      inspect(join(book.root, path)) != (folder ? Entry::Directory : Entry::File))
    return false;
  const auto node = core.getFileInfo(book.id, path);
  return node.value("id").toString() == id &&
         node.value("type").toString() ==
             (folder ? QLatin1String("folder") : QLatin1String("file"));
}
} // namespace

ApiResult manageNodes(const ManagementContext &context, const ManagementRequest &command) {
  auto &core = *context.services.get<NotebookCoreService>();
  auto *comments = context.services.get<CommentService>();
  auto *sync = context.services.get<SyncWorkQueueManager>();
  auto *hooks = context.services.get<HookManager>();
  if (!context.services.get<BufferService>() || !comments || !sync || !hooks)
    return managementError(503, "unavailable");
  const bool cross = !command.destinationNotebookId.isEmpty() &&
                     command.destinationNotebookId != command.notebookId;
  const bool create = command.action == Action::CreateFolder;
  const bool folder = command.action != Action::MoveNote;
  const Book source = bookInfo(core, command.notebookId);
  const Book destination = cross ? bookInfo(core, command.destinationNotebookId) : source;
  SyncWorkQueueManager::MaintenanceLease lease;
  if (!cross) {
    lease = sync->tryAcquireMaintenance({source.id});
    if (!lease)
      return busy();
  }
  Selection selected;
  if (auto result = selectNodes(context, command, source, destination, selected);
      result.error.status)
    return result;
  ApiResult rejected;
  CommentService::FlushCheckpoint checkpoint;
  bool admitted = false;
  const auto guard = [&] {
    Selection current;
    rejected = selectNodes(context, command, source, destination, current);
    if (rejected.error.status)
      return false;
    if (current.source != selected.source || current.parentId != selected.parentId ||
        current.parent != selected.parent || current.from.hasSibling != selected.from.hasSibling ||
        current.from.hasAssets != selected.from.hasAssets)
      rejected = changed();
    else if (checkpoint.isValid() && !comments->isFlushCheckpointCurrent(checkpoint))
      rejected = busy();
    else if (!context.active())
      rejected = managementError(503, "cancelled");
    admitted = !rejected.error.status;
    return admitted;
  };
  if (cross) {
    auto *transfers = context.services.get<NodeTransferService>();
    if (!transfers)
      return managementError(503, "unavailable");
    NodeTransferRequest request;
    request.m_operation = NodeTransferOperation::Move;
    request.m_sourceNotebookId = source.id;
    request.m_destinationNotebookId = destination.id;
    request.m_destinationFolderPath = selected.parent;
    request.m_destinationFolderId = selected.parentId;
    request.m_items.append(NodeTransferSourceItem{command.nodeId, selected.source, folder});
    NodeTransferCallbacks callbacks;
    callbacks.m_isCancelled = [&] { return !context.active(); };
    callbacks.m_commitGuard = guard;
    const auto batch = transfers->transfer(request, callbacks);
    if (rejected.error.status)
      return rejected;
    if (batch.m_items.isEmpty())
      return managementError(500, "operation_failed");
    const auto &item = batch.m_items.first();
    if (!item.destinationCommitted())
      return failed(item.m_error);
    const auto &target = item.m_destination;
    if (item.m_status == NodeTransferItemResult::Status::CopiedSourceRetained)
      return partial(destination.id, target.m_nodeId, true);
    // Native cross-book transfers may suffix a colliding leaf. They must still
    // preserve the identity and commit into the exact requested parent.
    if (item.m_status != NodeTransferItemResult::Status::Moved || item.m_recoveryRequired ||
        target.m_notebookId != destination.id || target.m_nodeId != command.nodeId ||
        parentOf(target.m_relativePath) != selected.parent ||
        inspect(selected.from.path) != Entry::Missing ||
        !published(core, destination, target.m_nodeId, target.m_relativePath, folder))
      return partial(destination.id, target.m_nodeId);
    return managementSuccess(destination.id, target.m_nodeId);
  }

  VxCoreError error = VXCORE_ERR_CANCELLED;
  QString id = command.nodeId;
  bool ok = false;
  if (create) {
    NodeOperationEvent event{source.id, selected.parent, true, command.name,
                             QStringLiteral("create")};
    HookContext hook;
    if (hooks->doAction(HookNames::NodeBeforeCreate, event.toVariantMap(), &hook) ||
        hook.hasFailed())
      return failed(VXCORE_ERR_CANCELLED);
    id = core.createFolder(source.id, selected.parent, command.name, guard, &error);
    ok = !id.isEmpty();
    if (ok) {
      event.relativePath = selected.target;
      hooks->doAction(HookNames::NodeAfterCreate, event.toVariantMap(), &hook);
      if (hook.hasFailed())
        return partial(source.id, id);
    }
  } else {
    const auto flush = comments->flushAndWaitForIdle(source.id, selected.source, folder, 250);
    if (flush.m_status != CommentService::FlushResult::Status::Succeeded)
      return busy();
    checkpoint = flush.m_checkpoint;
    if (command.action == Action::RenameFolder)
      ok = core.renameFolder(source.id, selected.source, command.name, nullptr, guard, &error);
    else if (folder)
      ok = core.moveFolder(source.id, selected.source, selected.parent, nullptr, guard, &error);
    else
      ok = core.moveFile(source.id, selected.source, selected.parent, nullptr, guard, &error);
  }
  if (rejected.error.status)
    return rejected;
  if (!ok) {
    if (error == VXCORE_ERR_MUTATION_RECOVERY_REQUIRED ||
        (admitted && error != VXCORE_ERR_ALREADY_EXISTS &&
         (inspect(selected.to.path) != Entry::Missing ||
          (!create && inspect(selected.from.path) == Entry::Missing))))
      return partial(source.id, id);
    return failed(error);
  }
  if (!folder && source.raw) {
    // The raw move hook enqueues a FIFO migration on the old key. A drained
    // queue alone does not prove it moved this sidecar rather than a contender.
    using Status = CommentService::FlushResult::Status;
    if (comments->flushAndWaitForIdle(source.id, selected.source, false, 1000).m_status !=
            Status::Succeeded ||
        comments->flushAndWaitForIdle(source.id, selected.target, false, 1000).m_status !=
            Status::Succeeded ||
        inspect(selected.from.sibling) != Entry::Missing ||
        (selected.from.hasSibling
             ? inspect(selected.to.sibling) != Entry::File ||
                   !comments->movedStoreSince(checkpoint,
                                              core.buildAbsolutePath(source.id, selected.target) +
                                                  CommentService::siblingSuffix())
             : inspect(selected.to.sibling) != Entry::Missing))
      return partial(source.id, id);
  }
  if (!published(core, source, id, selected.target, folder) ||
      (!create && inspect(selected.from.path) != Entry::Missing) ||
      (!folder && (inspect(selected.from.assets) != Entry::Missing ||
                   inspect(selected.to.assets) !=
                       (selected.from.hasAssets ? Entry::Directory : Entry::Missing))))
    return partial(source.id, id);
  return managementSuccess(source.id, id);
}
} // namespace vnotex::owneripc
