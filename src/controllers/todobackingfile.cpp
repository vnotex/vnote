#include "todobackingfile.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QPair>
#include <QResource>
#include <QScopeGuard>
#include <QSet>

#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/noteoperationservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <core/sessionconfig.h>
#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

namespace {

#ifdef Q_OS_WIN
constexpr auto c_pathSensitivity = Qt::CaseInsensitive;
#else
constexpr auto c_pathSensitivity = Qt::CaseSensitive;
#endif

// All resolution is on the GUI thread. Hooks may initialize another dashboard
// synchronously while openNotebook/createFileWithContent is on the stack.
QSet<const ConfigMgr2 *> s_resolvingDefaults;
QSet<QString> s_ensuringFiles;
QHash<const ConfigMgr2 *, QHash<QString, QString>> s_knownNotebookOwnership;

QString groupName(const TodoGroup &p_group) {
  return p_group.m_title.trimmed().isEmpty()
             ? QCoreApplication::translate("vnotex::TodoEditor", "Untitled group")
             : p_group.m_title;
}

QString listName(const TodoList &p_list) {
  return p_list.m_title.trimmed().isEmpty()
             ? QCoreApplication::translate("vnotex::TodoEditor", "Untitled list")
             : p_list.m_title;
}

QString qualifiedListName(const TodoDocument &p_document, const TodoList &p_list) {
  const auto *group = p_document.groupForList(p_list);
  return group && !group->m_isDefault ? QCoreApplication::translate("vnotex::TodoEditor", "%1 / %2")
                                            .arg(groupName(*group), listName(p_list))
                                      : listName(p_list);
}

} // namespace

bool TodoBackingFile::samePath(const QString &p_left, const QString &p_right) {
  return QDir::cleanPath(p_left).compare(QDir::cleanPath(p_right), c_pathSensitivity) == 0;
}

bool TodoBackingFile::linkedPath(const QString &p_path) {
  for (QFileInfo part(p_path);; part = QFileInfo(part.absolutePath())) {
    if (part.isSymbolicLink() || part.isJunction()) {
      return true;
    }
    if (part.isRoot()) {
      return false;
    }
  }
}

bool TodoBackingFile::resolveFile(ServiceLocator &p_services, const QString &p_path,
                                  NodeIdentifier *p_node, QString *p_canonical, QString *p_error,
                                  bool p_allowMissing, const QString &p_knownNotebookRoot,
                                  const QString &p_knownFilePath) {
  const QFileInfo file(p_path);
  if (!QDir::isAbsolutePath(p_path) ||
      file.suffix().compare(QLatin1String("todo"), Qt::CaseInsensitive)) {
    *p_error = QCoreApplication::translate("vnotex::TodoStickerController",
                                           "Choose an absolute path to a .todo file.");
    return false;
  }
  if (linkedPath(p_path)) {
    *p_error = QCoreApplication::translate(
        "vnotex::TodoStickerController",
        "Linked TODO files or folders are unavailable. Choose a regular file.");
    return false;
  }
  if (file.exists()) {
    if (!file.isFile() || !file.isReadable()) {
      *p_error = QCoreApplication::translate("vnotex::TodoStickerController",
                                             "The TODO file is not a readable regular file: %1")
                     .arg(p_path);
      return false;
    }
    *p_canonical = file.canonicalFilePath();
  } else {
    if (!p_allowMissing) {
      *p_error = QCoreApplication::translate("vnotex::TodoStickerController",
                                             "The TODO file is missing or unreadable: %1")
                     .arg(p_path);
      return false;
    }
    const QFileInfo parent(file.absolutePath());
    if (!parent.isDir() || parent.canonicalFilePath().isEmpty()) {
      *p_error = QCoreApplication::translate("vnotex::TodoStickerController",
                                             "The TODO parent folder is missing or unavailable: %1")
                     .arg(parent.filePath());
      return false;
    }
    *p_canonical = QDir(parent.canonicalFilePath()).filePath(file.fileName());
  }
  if (p_canonical->isEmpty()) {
    *p_error = QCoreApplication::translate("vnotex::TodoStickerController",
                                           "The TODO file path cannot be resolved: %1")
                   .arg(p_path);
    return false;
  }
  // The native resolver compares root components literally, including a trailing
  // slash. Resolve canonical Qt paths instead, keeping nested notebooks distinct.
  const auto contained = [](const QString &p_root, const QString &p_absolute) {
    const auto relative = QDir(p_root).relativeFilePath(p_absolute);
    return !QDir::isAbsolutePath(relative) && relative != QLatin1String("..") &&
           !relative.startsWith(QLatin1String("../"));
  };
  *p_node = {{}, *p_canonical};
  QString enclosingRoot;
  auto *notebooks = p_services.get<NotebookCoreService>();
  for (const auto &entry : notebooks->listNotebooks()) {
    const auto notebook = entry.toObject();
    const auto root =
        QFileInfo(notebook.value(QLatin1String(vxcore::kJsonKeyRootFolder)).toString())
            .canonicalFilePath();
    const auto id = notebook.value(QLatin1String(vxcore::kJsonKeyId)).toString();
    if (!root.isEmpty() && !id.isEmpty() && root.size() > enclosingRoot.size() &&
        contained(root, *p_canonical)) {
      enclosingRoot = root;
      *p_node = {id, QDir(root).relativeFilePath(*p_canonical)};
    }
  }
  auto *config = p_services.get<ConfigMgr2>();
  auto checkClosedNotebook = [&](const QString &p_root, const QString &p_boundPath) -> bool {
    if (p_root.isEmpty() || !samePath(p_path, p_boundPath)) {
      return false;
    }
    const auto knownRoot = QFileInfo(p_root).canonicalFilePath();
    if (!knownRoot.isEmpty() && knownRoot.size() > enclosingRoot.size() &&
        contained(knownRoot, *p_canonical)) {
      *p_error = QCoreApplication::translate(
          "vnotex::TodoStickerController",
          "The TODO notebook is closed. Reopen it or choose another file.");
      return true;
    }
    return false;
  };
  if (checkClosedNotebook(p_knownNotebookRoot, p_knownFilePath)) {
    return false;
  }
  if (config) {
    const QString pathKey =
        c_pathSensitivity == Qt::CaseInsensitive ? p_canonical->toCaseFolded() : *p_canonical;
    const auto configIt = s_knownNotebookOwnership.constFind(config);
    if (configIt != s_knownNotebookOwnership.constEnd()) {
      const auto rootIt = configIt.value().constFind(pathKey);
      if (rootIt != configIt.value().constEnd() &&
          checkClosedNotebook(rootIt.value(), *p_canonical)) {
        return false;
      }
    }
    if (!enclosingRoot.isEmpty()) {
      const bool insertedConfig = !s_knownNotebookOwnership.contains(config);
      s_knownNotebookOwnership[config].insert(pathKey, enclosingRoot);
      if (insertedConfig) {
        QObject::connect(config, &QObject::destroyed,
                         [config]() { s_knownNotebookOwnership.remove(config); });
      }
    }
  }
  return true;
}

bool TodoBackingFile::ensureBackingFile(ServiceLocator &p_services, const QString &p_path,
                                        NodeIdentifier *p_node, QString *p_canonical,
                                        QString *p_error, const EnsureCallbacks &p_callbacks,
                                        const QString &p_knownNotebookRoot,
                                        const QString &p_knownFilePath) {
  if (!resolveFile(p_services, p_path, p_node, p_canonical, p_error, true, p_knownNotebookRoot,
                   p_knownFilePath)) {
    return false;
  }
  const auto node = *p_node;
  const auto path = *p_canonical;
  auto *notebooks = p_services.get<NotebookCoreService>();
  const QString notebookRoot =
      node.notebookId.isEmpty() ? QString() : notebooks->buildAbsolutePath(node.notebookId, {});
  if (p_callbacks.m_onOwnershipResolved) {
    p_callbacks.m_onOwnershipResolved(node, notebookRoot);
  }
  const auto isStillValid = [&]() {
    return !p_callbacks.m_isStillValid || p_callbacks.m_isStillValid();
  };
  const auto key = c_pathSensitivity == Qt::CaseInsensitive ? path.toCaseFolded() : path;
  if (s_ensuringFiles.contains(key)) {
    *p_error =
        QCoreApplication::translate("vnotex::TodoStickerController",
                                    "The TODO file is being initialized by another dashboard.");
    return false;
  }
  s_ensuringFiles.insert(key);
  const auto ensuring = qScopeGuard([key]() { s_ensuringFiles.remove(key); });
  auto *buffers = p_services.get<BufferService>();
  const QFileInfo file(path);
  QString parent =
      node.notebookId.isEmpty() ? file.absolutePath() : QFileInfo(node.relativePath).path();
  if (parent == QLatin1String(".")) {
    parent.clear();
  }
  if (file.exists()) {
    if (node.notebookId.isEmpty() || notebooks->getNotebookConfig(node.notebookId)
                                             .value(QLatin1String(vxcore::kJsonKeyType))
                                             .toString() != QLatin1String("bundled")) {
      // Raw reads reconcile their index themselves; indexNode is unsupported.
      return true;
    }
    VxCoreError listingError = VXCORE_OK;
    const auto children = notebooks->listFolderChildren(node.notebookId, parent, &listingError);
    if (listingError != VXCORE_OK) {
      *p_error = QCoreApplication::translate("vnotex::TodoStickerController",
                                             "The TODO notebook folder cannot be read.");
      return false;
    }
    for (const auto &entry : children.m_files) {
      if (entry.m_name.compare(file.fileName(), c_pathSensitivity) == 0) {
        return true;
      }
    }
    for (const auto &entry : children.m_folders) {
      if (entry.m_name.compare(file.fileName(), c_pathSensitivity) == 0) {
        *p_error =
            QCoreApplication::translate("vnotex::TodoStickerController",
                                        "A notebook folder already occupies the TODO file path.");
        return false;
      }
    }
  }
  if ((!node.notebookId.isEmpty() && notebooks->isNotebookReadOnly(node.notebookId)) ||
      !QFileInfo(file.absolutePath()).isWritable()) {
    *p_error = QCoreApplication::translate(
        "vnotex::TodoStickerController",
        "The TODO location is read-only; the file cannot be created or indexed.");
    return false;
  }
  SyncWorkQueueManager::MaintenanceLease maintenance;
  auto *gate = p_services.get<NotebookIoGate>();
  if (!node.notebookId.isEmpty()) {
    auto *queues = p_services.get<SyncWorkQueueManager>();
    if (!queues || !gate) {
      *p_error = QCoreApplication::translate("vnotex::TodoStickerController",
                                             "The notebook maintenance service is unavailable.");
      return false;
    }
    maintenance = queues->tryAcquireMaintenance({node.notebookId});
    if (!maintenance) {
      *p_error = QCoreApplication::translate(
          "vnotex::TodoStickerController",
          "The notebook is busy syncing. Try again after sync finishes.");
      return false;
    }
  }
  if (file.exists()) {
    // Index existing bundled bytes without ever substituting the initial body.
    NotebookIoGate::ScopedTryLock lock(*gate, node.notebookId, 50);
    if (!lock.isLocked() || linkedPath(path) || !QFileInfo(path).isFile() ||
        notebooks->isNotebookReadOnly(node.notebookId) ||
        !notebooks->indexNode(node.notebookId, node.relativePath)) {
      *p_error = QCoreApplication::translate("vnotex::TodoStickerController",
                                             "The existing TODO file could not be indexed safely.");
      return false;
    }
    return true;
  }
  // No notebook child/file-info query is allowed before recreating a missing
  // raw body: raw reconciliation would remove the original UUID and metadata.
  Buffer2 live;
  for (const auto &entry : buffers->listBuffers()) {
    const auto info = entry.toObject();
    const auto id = info.value(QLatin1String(vxcore::kJsonKeyId)).toString();
    const auto notebookId = info.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString();
    const auto relativePath = info.value(QStringLiteral("filePath")).toString();
    const auto absolute = notebookId.isEmpty()
                              ? relativePath
                              : notebooks->buildAbsolutePath(notebookId, relativePath);
    if (!samePath(absolute, path)) {
      continue;
    }
    if (live.isValid() && live.id() != id) {
      *p_error = QCoreApplication::translate(
          "vnotex::TodoStickerController",
          "The TODO file has competing open buffers. Close the extra views and retry.");
      return false;
    }
    live = buffers->getBufferHandle(id);
    if (!live.isValid() || live.nodeId().notebookId != node.notebookId ||
        !samePath(live.resolvedPath(), path) || !live.isFileBacked() || live.isMemoryBacked() ||
        live.isEncrypted() || live.isReadOnly() || !live.canSave()) {
      *p_error = QCoreApplication::translate(
          "vnotex::TodoStickerController",
          "The open TODO buffer cannot safely recreate this file. Save it from its editor.");
      return false;
    }
  }
  if (live.isValid()) {
    const auto publication = buffers->snapshotPublication(live.id());
    if (!publication.live || publication.busy || buffers->isContentReplacementActive(live.id())) {
      *p_error = QCoreApplication::translate(
          "vnotex::TodoStickerController",
          "The open TODO buffer is busy. Try again after the current operation finishes.");
      return false;
    }
    // Capture even legacy writers. Buffer2::save() then uses the service's
    // worker queue; never hold NotebookIoGate while waiting for that worker.
    const bool captured = buffers->pullActiveWriterContent(live.id());
    if (!isStillValid()) {
      return false;
    }
    if (!captured) {
      *p_error = QCoreApplication::translate(
          "vnotex::TodoStickerController",
          "The current TODO draft could not be captured. Save it from its editor.");
      return false;
    }
    const auto current = buffers->snapshotPublication(live.id());
    live = buffers->getBufferHandle(live.id());
    if (!current.live || current.busy || current.bufferEpoch != publication.bufferEpoch ||
        buffers->isContentReplacementActive(live.id()) || !live.isValid() ||
        live.nodeId().notebookId != node.notebookId || !samePath(live.resolvedPath(), path) ||
        !live.isFileBacked() || live.isMemoryBacked() || live.isEncrypted() || live.isReadOnly() ||
        !live.canSave() || linkedPath(path) ||
        !samePath(QFileInfo(file.absolutePath()).canonicalFilePath(), file.absolutePath()) ||
        (!node.notebookId.isEmpty() && notebooks->isNotebookReadOnly(node.notebookId))) {
      *p_error = QCoreApplication::translate(
          "vnotex::TodoStickerController",
          "The open TODO buffer changed or became unavailable before it could be saved.");
      return false;
    }
    if (QFileInfo::exists(path)) {
      // Another actor restored the body during writer capture; leave its bytes alone.
      return resolveFile(p_services, path, p_node, p_canonical, p_error, false, p_knownNotebookRoot,
                         p_knownFilePath);
    }
    VxCoreError saveError = VXCORE_OK;
    const bool saved = live.save(&saveError);
    if (!isStillValid()) {
      return false;
    }
    if (!saved) {
      *p_error =
          saveError == VXCORE_ERR_CANCELLED
              ? QCoreApplication::translate(
                    "vnotex::TodoStickerController",
                    "Saving the TODO draft was denied or cancelled. Save it from its editor.")
              : QCoreApplication::translate(
                    "vnotex::TodoStickerController",
                    "The TODO draft could not be saved to recreate its file (error %1). "
                    "The draft remains open in its editor.")
                    .arg(static_cast<int>(saveError));
      return false;
    }
  } else {
    const auto resourcePath = QStringLiteral(":/vnotex/data/extra/default-notebook/My TODOs.todo");
    const auto resourceBundle = QStringLiteral("app:vnote_extra.rcc");
    const bool mounted =
        !QFileInfo::exists(resourcePath) && QResource::registerResource(resourceBundle);
    const auto unmount = qScopeGuard([&]() {
      if (mounted) {
        QResource::unregisterResource(resourceBundle);
      }
    });
    QFile resource(resourcePath);
    if (!resource.open(QIODevice::ReadOnly)) {
      *p_error = QCoreApplication::translate("vnotex::TodoStickerController",
                                             "The bundled initial TODO document is unavailable.");
      return false;
    }
    const auto initial = resource.readAll();
    if (resource.error() != QFileDevice::NoError || initial.isEmpty()) {
      *p_error = QCoreApplication::translate(
          "vnotex::TodoStickerController", "The bundled initial TODO document could not be read.");
      return false;
    }
    const auto created =
        notebooks->createFileWithContent(node.notebookId, parent, file.fileName(), initial, true);
    if (!isStillValid()) {
      return false;
    }
    if (!created.saved || !created.errorCode.isEmpty()) {
      *p_error = created.errorMessage.isEmpty()
                     ? QCoreApplication::translate("vnotex::TodoStickerController",
                                                   "The TODO file could not be created.")
                     : created.errorMessage;
      return false;
    }
    if (!samePath(created.relativePath, node.relativePath)) {
      *p_error = QCoreApplication::translate(
          "vnotex::TodoStickerController",
          "The TODO destination changed during creation. No alternate file was selected.");
      return false;
    }
  }
  NodeIdentifier resolved;
  QString canonical;
  if (!resolveFile(p_services, path, &resolved, &canonical, p_error, false, p_knownNotebookRoot,
                   p_knownFilePath) ||
      resolved != node || !samePath(canonical, path)) {
    if (p_error->isEmpty()) {
      *p_error = QCoreApplication::translate(
          "vnotex::TodoStickerController",
          "The TODO file changed while it was being recreated. Refresh and try again.");
    }
    return false;
  }
  *p_canonical = canonical;
  return true;
}

QString TodoBackingFile::resolveDefault(ServiceLocator &p_services,
                                        const QString &p_defaultNotebookPathForTest,
                                        QString *p_error,
                                        const std::function<bool()> &p_isStillValid) {
  auto *config = p_services.get<ConfigMgr2>();
  auto *notebooks = p_services.get<NotebookCoreService>();
  if (s_resolvingDefaults.contains(config)) {
    *p_error = QCoreApplication::translate(
        "vnotex::TodoStickerController",
        "The default TODO file is being initialized by another dashboard.");
    return {};
  }
  s_resolvingDefaults.insert(config);
  const auto resolving = qScopeGuard([config]() { s_resolvingDefaults.remove(config); });
  const auto defaultPath = p_defaultNotebookPathForTest.isEmpty()
                               ? ConfigMgr2::getDefaultNotebookPath()
                               : p_defaultNotebookPathForTest;
  const auto canonicalDefault = QFileInfo(defaultPath).canonicalFilePath();
  const auto opened = notebooks->listNotebooks();
  QString notebookId;
  const auto current = config->getSessionConfig().getCurrentNotebook();
  for (const auto &entry : opened) {
    const auto notebook = entry.toObject();
    const auto id = notebook.value(QLatin1String(vxcore::kJsonKeyId)).toString();
    const auto root = notebook.value(QLatin1String(vxcore::kJsonKeyRootFolder)).toString();
    if (!canonicalDefault.isEmpty() &&
        samePath(QFileInfo(root).canonicalFilePath(), canonicalDefault)) {
      notebookId = id;
      break;
    }
    if (notebookId.isEmpty() || id == current) {
      notebookId = id;
    }
  }
  if (notebookId.isEmpty()) {
    notebookId = notebooks->openNotebook(defaultPath);
    if (p_isStillValid && !p_isStillValid()) {
      return {};
    }
    if (notebookId.isEmpty()) {
      *p_error = QCoreApplication::translate(
          "vnotex::TodoStickerController",
          "No notebook is available. Open a notebook or choose a TODO file in Settings.");
      return {};
    }
  }
  // Hooks may have selected an explicit file while the notebook opened.
  if (!config->getSessionConfig().getTodoStickerFilePath().isEmpty()) {
    return config->getSessionConfig().getTodoStickerFilePath();
  }
  const auto root = notebooks->buildAbsolutePath(notebookId, {});
  const auto name = QStringLiteral("My TODOs.todo");
  auto path = QDir(root).filePath(name);
  const QFileInfo rootInfo(root);
  if (root.isEmpty() || !rootInfo.isDir() || linkedPath(path)) {
    *p_error = QCoreApplication::translate(
        "vnotex::TodoStickerController",
        "The default TODO location is missing or contains a linked path.");
    return {};
  }
#ifdef Q_OS_WIN
  // Windows treats differently cased spellings as the same logical path.
  const auto entries = QDir(root).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                                QDir::NoDotAndDotDot);
  for (const auto &entry : entries) {
    if (entry.fileName().compare(name, Qt::CaseInsensitive) == 0) {
      path = entry.absoluteFilePath();
      break;
    }
  }
#endif
  return path;
}

bool TodoBackingFile::isTasksDestination(const TodoDocument &p_document, const QString &p_key) {
  if (p_key.isEmpty()) {
    return true;
  }
  const auto *list = p_document.defaultTaskList();
  return list && list->m_key == p_key;
}

QString TodoBackingFile::destinationDisplayName(const TodoDocument &p_document,
                                                const QString &p_key) {
  if (isTasksDestination(p_document, p_key)) {
    return QCoreApplication::translate("vnotex::TodoEditor", "Tasks");
  }
  if (const auto *list = p_document.findList(p_key)) {
    return qualifiedListName(p_document, *list);
  }
  return QCoreApplication::translate("vnotex::TodoEditor", "List no longer exists");
}

QVector<TodoListDestination> TodoBackingFile::buildListDestinations(const TodoDocument &p_document,
                                                                    const QString &p_currentKey) {
  QVector<TodoListDestination> options;
  QString tasksLabel = QCoreApplication::translate("vnotex::TodoEditor", "Tasks");
  options.append({tasksLabel.replace(QLatin1Char('&'), QLatin1String("&&")), QString(),
                  isTasksDestination(p_document, p_currentKey)});
  if (!p_document.isValid()) {
    return options;
  }
  const auto *defaultList = p_document.defaultTaskList();
  const auto appendGroup = [&](int p_groupIndex) {
    const auto &group = p_document.m_groups.at(p_groupIndex);
    for (int listIndex = group.m_firstList; listIndex < group.m_firstList + group.m_listCount;
         ++listIndex) {
      const auto &list = p_document.m_lists.at(listIndex);
      if (defaultList && list.m_key == defaultList->m_key) {
        continue;
      }
      QString label = qualifiedListName(p_document, list);
      options.append({label.replace(QLatin1Char('&'), QLatin1String("&&")), list.m_key,
                      list.m_key == p_currentKey});
    }
  };
  // Mirror TodoListModel::setSnapshot: custom groups before root lists.
  for (int groupIndex = 0; groupIndex < p_document.m_groups.size(); ++groupIndex) {
    if (!p_document.m_groups.at(groupIndex).m_isDefault) {
      appendGroup(groupIndex);
    }
  }
  for (int groupIndex = 0; groupIndex < p_document.m_groups.size(); ++groupIndex) {
    if (p_document.m_groups.at(groupIndex).m_isDefault) {
      appendGroup(groupIndex);
      break;
    }
  }
  return options;
}
