#include "momostickercontroller.h"

#include <QDir>
#include <QFileInfo>
#include <QScopeGuard>
#include <QSet>
#include <QTimer>
#include <utility>

#include <core/configmgr2.h>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/noteoperationservice.h>
#include <core/services/notificationservice.h>
#include <core/services/syncservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <core/sessionconfig.h>
#include <vxcore/notebook_json_keys.h>

#include "momoviewwindowcontroller.h"

using namespace vnotex;

namespace {
#ifdef Q_OS_WIN
constexpr auto c_pathSensitivity = Qt::CaseInsensitive;
#else
constexpr auto c_pathSensitivity = Qt::CaseSensitive;
#endif

bool samePath(const QString &p_left, const QString &p_right) {
  return QDir::cleanPath(p_left).compare(QDir::cleanPath(p_right), c_pathSensitivity) == 0;
}

bool containsPath(const QString &p_parent, const QString &p_path, bool p_folder) {
  return samePath(p_parent, p_path) ||
         (p_folder && p_path.startsWith(p_parent + QLatin1Char('/'), c_pathSensitivity));
}

bool linkedPath(const QString &p_path) {
  for (QFileInfo part(p_path);; part = QFileInfo(part.absolutePath())) {
    if (part.isSymbolicLink() || part.isJunction()) {
      return true;
    }
    if (part.isRoot()) {
      return false;
    }
  }
}

// All resolution and snapshot reads run on the GUI thread. Hooks may initialize
// another dashboard synchronously while openNotebook/createFileWithContent is on
// the stack, and private snapshot reads close temporary buffers that emit
// bufferPublicationChanged synchronously.
QSet<const ConfigMgr2 *> s_resolvingDefaults;
QSet<QString> s_ensuringFiles;
int s_snapshotReadDepth = 0;
} // namespace

MomoStickerController::MomoStickerController(ServiceLocator &p_services, QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {}

MomoStickerController::~MomoStickerController() {
  ++m_generation;
  cancelEdit();
  if (m_hooks) {
    for (const int id : m_hookIds) {
      m_hooks->removeAction(id);
    }
  }
}

void MomoStickerController::setDefaultNotebookPathForTest(const QString &p_path) {
  if (!m_initialized) {
    m_defaultNotebookPathForTest = p_path;
  }
}

void MomoStickerController::initialize() {
  if (m_initialized) {
    refresh();
    return;
  }
  m_initialized = true;
  subscribe();
  refresh();
}

void MomoStickerController::subscribe() {
  if (auto *config = m_services.get<ConfigMgr2>()) {
    m_currentNotebook = config->getSessionConfig().getCurrentNotebook();
    connect(config, &ConfigMgr2::sessionConfigChanged, this, [this, config]() {
      const auto &session = config->getSessionConfig();
      if (session.getMomoStickerFilePath() != m_filePath) {
        changeBinding(session.getMomoStickerFilePath());
        scheduleRefresh();
      } else if (m_filePath.isEmpty() && session.getCurrentNotebook() != m_currentNotebook) {
        scheduleRefresh();
      }
      m_currentNotebook = session.getCurrentNotebook();
    });
  }
  if (auto *buffers = m_services.get<BufferService>()) {
    // BufferService's QObject base is deliberately private.
    connect(buffers->asQObject(), SIGNAL(bufferPublicationChanged(QString)), this,
            SLOT(handleBufferChanged(QString)));
    connect(buffers->asQObject(), SIGNAL(bufferContentSynced(QString)), this,
            SLOT(handleBufferChanged(QString)));
    connect(buffers->asQObject(), SIGNAL(bufferModifiedChanged(QString)), this,
            SLOT(handleBufferChanged(QString)));
    connect(buffers->asQObject(), SIGNAL(bufferAutoSaved(QString)), this,
            SLOT(handleBufferChanged(QString)));
    connect(buffers->asQObject(), SIGNAL(contentReplacementStateChanged(QString, bool, bool, bool)),
            this, SLOT(handleContentReplacementStateChanged(QString, bool, bool, bool)));
  }
  if (auto *sync = m_services.get<SyncService>()) {
    const auto onSyncIdle = [this](const QString &p_notebookId) {
      if (!m_ready && !p_notebookId.isEmpty() &&
          (m_node.notebookId.isEmpty() || m_node.notebookId == p_notebookId)) {
        scheduleRefresh();
      }
    };
    connect(sync, &SyncService::syncFinished, this,
            [onSyncIdle](const QString &p_notebookId, VxCoreError) { onSyncIdle(p_notebookId); });
    connect(sync, &SyncService::syncFailed, this,
            [onSyncIdle](const QString &p_notebookId, VxCoreError, const QString &) {
              onSyncIdle(p_notebookId);
            });
    connect(sync, &SyncService::syncCancelled, this,
            [onSyncIdle](const QString &p_notebookId, bool) { onSyncIdle(p_notebookId); });
  }
  m_hooks = m_services.get<HookManager>();
  if (!m_hooks) {
    return;
  }
  const QPointer<MomoStickerController> self(this);
  m_hookIds.append(m_hooks->addAction<NotebookOpenEvent>(
      HookNames::NotebookAfterOpen, [self](HookContext &, const NotebookOpenEvent &) {
        if (self) {
          self->scheduleRefresh();
        }
      }));
  m_hookIds.append(m_hooks->addAction<NotebookCloseEvent>(
      HookNames::NotebookAfterClose, [self](HookContext &, const NotebookCloseEvent &p_event) {
        if (self && self->m_node.notebookId == p_event.notebookId) {
          ++self->m_generation;
          self->cancelEdit();
          self->unavailable(tr("The Momo notebook is closed. Reopen it or choose another file."));
        }
      }));
  m_hookIds.append(m_hooks->addAction<NodeRenameEvent>(
      HookNames::NodeAfterRename, [self](HookContext &, const NodeRenameEvent &p_event) {
        if (self) {
          const int slash = p_event.relativePath.lastIndexOf(QLatin1Char('/'));
          const auto newPath = p_event.relativePath.left(slash + 1) + p_event.newName;
          self->retarget(p_event.notebookId, p_event.relativePath, p_event.notebookId, newPath,
                         p_event.isFolder);
        }
      }));
  m_hookIds.append(m_hooks->addAction<NodeMoveEvent>(
      HookNames::NodeAfterMove, [self](HookContext &, const NodeMoveEvent &p_event) {
        if (self) {
          self->retarget(p_event.notebookId, p_event.oldRelativePath, p_event.notebookId,
                         p_event.newRelativePath, p_event.isFolder);
        }
      }));
  m_hookIds.append(m_hooks->addAction<NodeTransferEvent>(
      HookNames::NodeAfterTransfer, [self](HookContext &, const NodeTransferEvent &p_event) {
        if (self && !p_event.sourceRemains && p_event.requestedOperation == QLatin1String("move")) {
          self->retarget(p_event.sourceNotebookId, p_event.sourceRelativePath,
                         p_event.destinationNotebookId, p_event.destinationRelativePath,
                         p_event.isFolder);
        }
      }));
  m_hookIds.append(m_hooks->addAction<NodeOperationEvent>(
      HookNames::NodeAfterDelete, [self](HookContext &, const NodeOperationEvent &p_event) {
        if (self && self->m_node.notebookId == p_event.notebookId &&
            containsPath(p_event.relativePath, self->m_node.relativePath, p_event.isFolder)) {
          ++self->m_generation;
          self->cancelEdit();
          self->unavailable(tr("The Momo file was deleted. Refresh to recreate it."));
        }
      }));
  m_hookIds.append(m_hooks->addAction<NodeOperationEvent>(
      HookNames::NodeAfterCreate, [self](HookContext &, const NodeOperationEvent &p_event) {
        if (self && (self->m_filePath.isEmpty() || self->m_node.notebookId == p_event.notebookId)) {
          self->scheduleRefresh();
        }
      }));
  m_hookIds.append(m_hooks->addAction<FileExternalChangeEvent>(
      HookNames::FileExternalChange, [self](HookContext &, const FileExternalChangeEvent &p_event) {
        if (self) {
          self->handleBufferChanged(p_event.bufferId);
        }
      }));
  m_hookIds.append(m_hooks->addAction<BufferEvent>(
      HookNames::FileAfterReload, [self](HookContext &, const BufferEvent &p_event) {
        if (self) {
          self->handleBufferChanged(p_event.bufferId);
        }
      }));
}

void MomoStickerController::scheduleRefresh() {
  if (!m_initialized || m_editing || m_refreshScheduled) {
    return;
  }
  if (m_refreshing) {
    m_refreshAgain = true;
    return;
  }
  m_refreshScheduled = true;
  QTimer::singleShot(0, this, [this]() {
    m_refreshScheduled = false;
    refresh();
  });
}

void MomoStickerController::handleBufferChanged(const QString &p_bufferId) {
  if (s_snapshotReadDepth > 0 || m_refreshing || m_editing || m_filePath.isEmpty()) {
    return;
  }
  auto *buffers = m_services.get<BufferService>();
  if (!buffers || buffers->isContentReplacementActive(p_bufferId)) {
    return;
  }
  const auto buffer = buffers->getBufferHandle(p_bufferId);
  if (!buffer.isValid() ||
      (buffer.nodeId() != m_node && !samePath(buffer.resolvedPath(), m_filePath))) {
    return;
  }
  if (!m_ready) {
    scheduleRefresh();
    return;
  }
  // Avoid serializing the entire Momo document on every live composer keystroke;
  // only sync lightweight read-only availability here and acquire a fresh
  // authoritative snapshot when recordMemo() is invoked.
  const bool readOnly = buffer.isReadOnly() || !QFileInfo(m_filePath).isWritable();
  if (readOnly != m_readOnly) {
    m_readOnly = readOnly;
    emit stateChanged();
  }
}

void MomoStickerController::handleContentReplacementStateChanged(const QString &p_bufferId,
                                                                 bool p_active, bool, bool) {
  if (p_active || s_snapshotReadDepth > 0 || m_refreshing || m_editing || m_filePath.isEmpty() ||
      m_ready) {
    return;
  }
  auto *buffers = m_services.get<BufferService>();
  if (!buffers) {
    return;
  }
  const auto buffer = buffers->getBufferHandle(p_bufferId);
  if (buffer.isValid() &&
      (buffer.nodeId() == m_node || samePath(buffer.resolvedPath(), m_filePath) ||
       (!m_node.notebookId.isEmpty() && buffer.nodeId().notebookId == m_node.notebookId))) {
    scheduleRefresh();
  }
}

void MomoStickerController::cancelEdit() {
  const int token = m_editToken;
  m_editToken = 0;
  m_editing = false;
  m_pendingMemoId.clear();
  if (token) {
    if (auto *buffers = m_services.get<BufferService>()) {
      buffers->cancelSearchReplacement(token);
    }
  }
}

void MomoStickerController::changeBinding(const QString &p_path) {
  ++m_generation;
  cancelEdit();
  m_filePath = p_path;
  m_node = {};
  m_notebookRoot.clear();
  m_source.clear();
  m_ready = false;
  m_readOnly = true;
}

void MomoStickerController::reportError(const QString &p_error) {
  m_error = p_error;
  const QPointer<MomoStickerController> self(this);
  emit stateChanged();
  if (self && !p_error.isEmpty()) {
    emit errorOccurred(p_error);
  }
}

void MomoStickerController::unavailable(const QString &p_error) {
  m_ready = false;
  m_readOnly = true;
  m_refreshing = false;
  m_source.clear();
  reportError(p_error);
}

bool MomoStickerController::resolveFile(const QString &p_path, NodeIdentifier *p_node,
                                        QString *p_canonical, QString *p_error,
                                        bool p_allowMissing) const {
  const QFileInfo file(p_path);
  if (!QDir::isAbsolutePath(p_path) ||
      file.suffix().compare(QLatin1String("momo"), Qt::CaseInsensitive)) {
    *p_error = tr("Choose an absolute path to a .momo file.");
    return false;
  }
  if (linkedPath(p_path)) {
    *p_error = tr("Linked Momo files or folders are unavailable. Choose a regular file.");
    return false;
  }
  if (file.exists()) {
    if (!file.isFile() || !file.isReadable()) {
      *p_error = tr("The Momo file is not a readable regular file: %1").arg(p_path);
      return false;
    }
    *p_canonical = file.canonicalFilePath();
  } else {
    if (!p_allowMissing) {
      *p_error = tr("The Momo file is missing or unreadable: %1").arg(p_path);
      return false;
    }
    const QFileInfo parent(file.absolutePath());
    if (!parent.isDir() || parent.canonicalFilePath().isEmpty()) {
      *p_error = tr("The Momo parent folder is missing or unavailable: %1").arg(parent.filePath());
      return false;
    }
    *p_canonical = QDir(parent.canonicalFilePath()).filePath(file.fileName());
  }
  if (p_canonical->isEmpty()) {
    *p_error = tr("The Momo file path cannot be resolved: %1").arg(p_path);
    return false;
  }
  const auto contained = [](const QString &p_root, const QString &p_absolute) {
    const auto relative = QDir(p_root).relativeFilePath(p_absolute);
    return !QDir::isAbsolutePath(relative) && relative != QLatin1String("..") &&
           !relative.startsWith(QLatin1String("../"));
  };
  *p_node = {{}, *p_canonical};
  QString enclosingRoot;
  auto *notebooks = m_services.get<NotebookCoreService>();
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
  if (!m_notebookRoot.isEmpty() && samePath(p_path, m_filePath)) {
    const auto knownRoot = QFileInfo(m_notebookRoot).canonicalFilePath();
    if (!knownRoot.isEmpty() && knownRoot.size() > enclosingRoot.size() &&
        contained(knownRoot, *p_canonical)) {
      *p_error = tr("The Momo notebook is closed. Reopen it or choose another file.");
      return false;
    }
  }
  return true;
}

bool MomoStickerController::ensureBundledFileIndexed(const NodeIdentifier &p_node,
                                                     const QString &p_canonical,
                                                     QString *p_error) const {
  auto *notebooks = m_services.get<NotebookCoreService>();
  if (p_node.notebookId.isEmpty() || notebooks->getNotebookConfig(p_node.notebookId)
                                             .value(QLatin1String(vxcore::kJsonKeyType))
                                             .toString() != QLatin1String("bundled")) {
    // Raw reads reconcile their index themselves; indexNode is unsupported.
    return true;
  }
  const QFileInfo file(p_canonical);
  QString parent = QFileInfo(p_node.relativePath).path();
  if (parent == QLatin1String(".")) {
    parent.clear();
  }
  VxCoreError listingError = VXCORE_OK;
  const auto children = notebooks->listFolderChildren(p_node.notebookId, parent, &listingError);
  if (listingError != VXCORE_OK) {
    *p_error = tr("The Momo notebook folder cannot be read.");
    return false;
  }
  for (const auto &entry : children.m_files) {
    if (entry.m_name.compare(file.fileName(), c_pathSensitivity) == 0) {
      return true;
    }
  }
  for (const auto &entry : children.m_folders) {
    if (entry.m_name.compare(file.fileName(), c_pathSensitivity) == 0) {
      *p_error = tr("A notebook folder already occupies the Momo file path.");
      return false;
    }
  }
  if (notebooks->isNotebookReadOnly(p_node.notebookId) ||
      !QFileInfo(file.absolutePath()).isWritable()) {
    *p_error = tr("The Momo location is read-only; the file cannot be indexed.");
    return false;
  }
  auto *queues = m_services.get<SyncWorkQueueManager>();
  auto *gate = m_services.get<NotebookIoGate>();
  if (!queues || !gate) {
    *p_error = tr("The notebook maintenance service is unavailable.");
    return false;
  }
  auto maintenance = queues->tryAcquireMaintenance({p_node.notebookId});
  if (!maintenance) {
    *p_error = tr("The notebook is busy syncing. Try again after sync finishes.");
    return false;
  }
  NotebookIoGate::ScopedTryLock lock(*gate, p_node.notebookId, 50);
  if (!lock.isLocked() || linkedPath(p_canonical) || !QFileInfo(p_canonical).isFile() ||
      notebooks->isNotebookReadOnly(p_node.notebookId) ||
      !notebooks->indexNode(p_node.notebookId, p_node.relativePath)) {
    *p_error = tr("The existing Momo file could not be indexed safely.");
    return false;
  }
  return true;
}

bool MomoStickerController::ensureBackingFile(const QString &p_path, NodeIdentifier *p_node,
                                              QString *p_canonical, QString *p_error) {
  if (!resolveFile(p_path, p_node, p_canonical, p_error, true)) {
    return false;
  }
  const auto node = *p_node;
  const auto path = *p_canonical;
  auto *notebooks = m_services.get<NotebookCoreService>();
  // Remember ownership even if creation or the subsequent snapshot is denied.
  // A later close must not turn this known notebook path into an external file.
  m_node = node;
  m_notebookRoot =
      node.notebookId.isEmpty() ? QString() : notebooks->buildAbsolutePath(node.notebookId, {});
  const auto key = c_pathSensitivity == Qt::CaseInsensitive ? path.toCaseFolded() : path;
  if (s_ensuringFiles.contains(key)) {
    *p_error = tr("The Momo file is being initialized by another dashboard.");
    return false;
  }
  s_ensuringFiles.insert(key);
  const auto ensuring = qScopeGuard([key]() { s_ensuringFiles.remove(key); });
  const QPointer<MomoStickerController> self(this);
  const auto generation = m_generation;
  auto *buffers = m_services.get<BufferService>();
  const QFileInfo file(path);
  if (file.exists()) {
    return ensureBundledFileIndexed(node, path, p_error);
  }
  QString parent =
      node.notebookId.isEmpty() ? file.absolutePath() : QFileInfo(node.relativePath).path();
  if (parent == QLatin1String(".")) {
    parent.clear();
  }
  if ((!node.notebookId.isEmpty() && notebooks->isNotebookReadOnly(node.notebookId)) ||
      !QFileInfo(file.absolutePath()).isWritable()) {
    *p_error = tr("The Momo location is read-only; the file cannot be created.");
    return false;
  }
  SyncWorkQueueManager::MaintenanceLease maintenance;
  auto *gate = m_services.get<NotebookIoGate>();
  if (!node.notebookId.isEmpty()) {
    auto *queues = m_services.get<SyncWorkQueueManager>();
    if (!queues || !gate) {
      *p_error = tr("The notebook maintenance service is unavailable.");
      return false;
    }
    maintenance = queues->tryAcquireMaintenance({node.notebookId});
    if (!maintenance) {
      *p_error = tr("The notebook is busy syncing. Try again after sync finishes.");
      return false;
    }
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
      *p_error = tr("The Momo file has competing open buffers. Close the extra views and retry.");
      return false;
    }
    live = buffers->getBufferHandle(id);
    if (!live.isValid() || live.nodeId().notebookId != node.notebookId ||
        !samePath(live.resolvedPath(), path) || !live.isFileBacked() || live.isMemoryBacked() ||
        live.isEncrypted() || live.isReadOnly() || !live.canSave()) {
      *p_error =
          tr("The open Momo buffer cannot safely recreate this file. Save it from its editor.");
      return false;
    }
  }
  if (live.isValid()) {
    const auto publication = buffers->snapshotPublication(live.id());
    if (!publication.live || publication.busy || buffers->isContentReplacementActive(live.id())) {
      *p_error =
          tr("The open Momo buffer is busy. Try again after the current operation finishes.");
      return false;
    }
    // Capture even legacy writers. Buffer2::save() then uses the service's
    // worker queue; never hold NotebookIoGate while waiting for that worker.
    const bool captured = buffers->pullActiveWriterContent(live.id());
    if (!self || generation != m_generation) {
      return false;
    }
    if (!captured) {
      *p_error = tr("The current Momo draft could not be captured. Save it from its editor.");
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
      *p_error = tr("The open Momo buffer changed or became unavailable before it could be saved.");
      return false;
    }
    if (QFileInfo::exists(path)) {
      // Another actor restored the body during writer capture; leave its bytes alone.
      return resolveFile(path, p_node, p_canonical, p_error);
    }
    VxCoreError saveError = VXCORE_OK;
    const bool saved = live.save(&saveError);
    if (!self || generation != m_generation) {
      return false;
    }
    if (!saved) {
      *p_error = saveError == VXCORE_ERR_CANCELLED
                     ? tr("Saving the Momo draft was denied or cancelled. Save it from its editor.")
                     : tr("The Momo draft could not be saved to recreate its file (error %1). "
                          "The draft remains open in its editor.")
                           .arg(static_cast<int>(saveError));
      return false;
    }
  } else {
    const auto created = notebooks->createFileWithContent(node.notebookId, parent, file.fileName(),
                                                          QByteArray(), true);
    if (!self || generation != m_generation) {
      return false;
    }
    if (!created.saved || !created.errorCode.isEmpty()) {
      *p_error = created.errorMessage.isEmpty() ? tr("The Momo file could not be created.")
                                                : created.errorMessage;
      return false;
    }
    if (!samePath(created.relativePath, node.relativePath)) {
      *p_error =
          tr("The Momo destination changed during creation. No alternate file was selected.");
      return false;
    }
  }
  NodeIdentifier resolved;
  QString canonical;
  if (!resolveFile(path, &resolved, &canonical, p_error) || resolved != node ||
      !samePath(canonical, path)) {
    if (p_error->isEmpty()) {
      *p_error = tr("The Momo file changed while it was being recreated. Refresh and try again.");
    }
    return false;
  }
  *p_canonical = canonical;
  return true;
}

QString MomoStickerController::resolveDefault(QString *p_error) {
  auto *config = m_services.get<ConfigMgr2>();
  auto *notebooks = m_services.get<NotebookCoreService>();
  if (s_resolvingDefaults.contains(config)) {
    *p_error = tr("The default Momo file is being initialized by another dashboard.");
    return {};
  }
  s_resolvingDefaults.insert(config);
  const auto resolving = qScopeGuard([config]() { s_resolvingDefaults.remove(config); });
  const QPointer<MomoStickerController> self(this);
  const auto defaultPath = m_defaultNotebookPathForTest.isEmpty()
                               ? ConfigMgr2::getDefaultNotebookPath()
                               : m_defaultNotebookPathForTest;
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
    if (!self) {
      return {};
    }
    if (notebookId.isEmpty()) {
      *p_error = tr("No notebook is available. Open a notebook or choose a Momo file in Settings.");
      return {};
    }
  }
  // Hooks may have selected an explicit file while the notebook opened.
  if (!config->getSessionConfig().getMomoStickerFilePath().isEmpty()) {
    return config->getSessionConfig().getMomoStickerFilePath();
  }
  const auto root = notebooks->buildAbsolutePath(notebookId, {});
  const auto name = QStringLiteral("My Momos.momo");
  auto path = QDir(root).filePath(name);
  const QFileInfo rootInfo(root);
  if (root.isEmpty() || !rootInfo.isDir() || linkedPath(path)) {
    *p_error = tr("The default Momo location is missing or contains a linked path.");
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

void MomoStickerController::refresh() {
  if (!m_initialized || m_refreshing || m_editing) {
    return;
  }
  auto *config = m_services.get<ConfigMgr2>();
  auto *buffers = m_services.get<BufferService>();
  auto *notebooks = m_services.get<NotebookCoreService>();
  if (!config || !buffers || !notebooks) {
    unavailable(tr("The Momo services are unavailable."));
    return;
  }
  m_refreshing = true;
  const QPointer<MomoStickerController> self(this);
  const auto refreshing = qScopeGuard([self]() {
    if (self) {
      self->m_refreshing = false;
      if (self->m_refreshAgain) {
        self->m_refreshAgain = false;
        self->scheduleRefresh();
      }
    }
  });
  QString path = config->getSessionConfig().getMomoStickerFilePath();
  QString error;
  if (path.isEmpty()) {
    path = resolveDefault(&error);
    if (!self) {
      return;
    }
    const auto selected = config->getSessionConfig().getMomoStickerFilePath();
    if (!selected.isEmpty()) {
      path = selected;
    }
    if (path.isEmpty()) {
      unavailable(error);
      return;
    }
  }
  if (path != m_filePath) {
    changeBinding(path);
  }
  const auto generation = m_generation;
  NodeIdentifier node;
  QString canonical;
  const bool ensured = ensureBackingFile(path, &node, &canonical, &error);
  if (!self || generation != m_generation) {
    return;
  }
  if (!ensured) {
    unavailable(error);
    return;
  }
  QString source;
  bool readOnly = true;
  bool read = false;
  {
    ++s_snapshotReadDepth;
    const auto readGuard = qScopeGuard([]() { --s_snapshotReadDepth; });
    read = buffers->readTextSnapshot(node, &source, &readOnly, &error);
  }
  if (!self || generation != m_generation) {
    return;
  }
  if (!read) {
    unavailable(error.isEmpty() ? tr("The Momo file is temporarily unavailable. Try again after "
                                     "the current operation finishes.")
                                : error);
    return;
  }
  m_source = source;
  m_ready = true;
  m_readOnly = readOnly || !QFileInfo(canonical).isWritable();
  m_error.clear();
  // Persist default selection only after a real, authoritative read succeeds.
  bool locatedDefaultFile = false;
  if (config->getSessionConfig().getMomoStickerFilePath().isEmpty()) {
    m_filePath = canonical;
    config->getSessionConfig().setMomoStickerFilePath(canonical);
    if (!self || generation != m_generation) {
      return;
    }
    locatedDefaultFile = true;
  }
  m_refreshing = false;
  emit stateChanged();
  if (locatedDefaultFile && self && generation == m_generation) {
    if (auto *notifications = m_services.get<NotificationService>()) {
      NotificationMessage message;
      message.m_title = tr("Momo");
      message.m_text = tr("Momo sticker is using %1").arg(QDir::toNativeSeparators(canonical));
      message.m_severity = NotificationMessage::Severity::Info;
      message.m_duration = NotificationMessage::Duration::Medium;
      message.m_attention = NotificationMessage::Attention::Interrupt;
      message.m_category = QStringLiteral("momo");
      message.m_dedupKey = QStringLiteral("momo.sticker.defaultFile");
      notifications->notify(std::move(message));
    }
  }
}

bool MomoStickerController::setFilePath(const QString &p_path) {
  if (p_path.isEmpty()) {
    return false; // Cancelling the picker never clears the global selection.
  }
  if (m_refreshing || m_editing) {
    reportError(tr("Wait for the current Momo operation to finish."));
    return false;
  }
  auto *config = m_services.get<ConfigMgr2>();
  auto *buffers = m_services.get<BufferService>();
  auto *notebooks = m_services.get<NotebookCoreService>();
  if (!config || !buffers || !notebooks) {
    reportError(tr("The Momo services are unavailable."));
    return false;
  }
  const QPointer<MomoStickerController> self(this);
  NodeIdentifier node;
  QString canonical;
  QString error;
  if (!resolveFile(p_path, &node, &canonical, &error)) {
    reportError(error);
    return false;
  }
  if (!ensureBundledFileIndexed(node, canonical, &error)) {
    reportError(error);
    return false;
  }
  const auto generation = m_generation;
  QString source;
  bool readOnly = true;
  m_refreshing = true;
  const auto refreshing = qScopeGuard([self]() {
    if (self) {
      self->m_refreshing = false;
      if (self->m_refreshAgain) {
        self->m_refreshAgain = false;
        self->scheduleRefresh();
      }
    }
  });
  bool read = false;
  {
    ++s_snapshotReadDepth;
    const auto readGuard = qScopeGuard([]() { --s_snapshotReadDepth; });
    read = buffers->readTextSnapshot(node, &source, &readOnly, &error);
  }
  if (!self) {
    return false;
  }
  m_refreshing = false;
  if (generation != m_generation) {
    return false;
  }
  if (!read) {
    reportError(error.isEmpty() ? tr("The selected Momo file cannot be read right now.") : error);
    return false;
  }
  if (!m_initialized) {
    m_initialized = true;
    subscribe();
  }
  changeBinding(canonical);
  m_node = node;
  m_notebookRoot =
      node.notebookId.isEmpty() ? QString() : notebooks->buildAbsolutePath(node.notebookId, {});
  m_source = source;
  m_ready = true;
  m_readOnly = readOnly || !QFileInfo(canonical).isWritable();
  m_error.clear();
  const auto binding = m_generation;
  config->getSessionConfig().setMomoStickerFilePath(canonical);
  if (!self || binding != m_generation) {
    return false;
  }
  emit stateChanged();
  return true;
}

int MomoStickerController::recordMemo(const QString &p_body) {
  if (!canRecord() || isBusy()) {
    return 0;
  }
  if (p_body.trimmed().isEmpty()) {
    return 0;
  }
  const QString body = p_body;
  const auto node = m_node;
  const auto generation = m_generation;
  const QPointer<MomoStickerController> self(this);
  auto *buffers = m_services.get<BufferService>();
  if (!buffers) {
    reportError(tr("The Momo services are unavailable."));
    return 0;
  }
  // Acquire a fresh authoritative snapshot right before editing so concurrent
  // edits from open editors or sibling stickers never leave m_source stale.
  QString expected;
  bool readOnly = true;
  QString readError;
  bool read = false;
  {
    ++s_snapshotReadDepth;
    const auto readGuard = qScopeGuard([]() { --s_snapshotReadDepth; });
    read = buffers->readTextSnapshot(node, &expected, &readOnly, &readError);
  }
  if (!self || generation != m_generation) {
    return 0;
  }
  if (!read) {
    reportError(readError.isEmpty()
                    ? tr("The Momo file is temporarily unavailable. Try again after "
                         "the current operation finishes.")
                    : readError);
    return 0;
  }
  m_source = expected;
  if (readOnly || !QFileInfo(m_filePath).isWritable()) {
    m_readOnly = true;
    reportError(tr("The Momo file is read-only."));
    return 0;
  }
  m_pendingMemoId.clear();
  m_editing = true;
  emit stateChanged();
  if (!self || generation != m_generation || !m_editing) {
    return 0;
  }
  const int token = buffers->editTextSnapshot(
      node, expected,
      [self, generation, body](const Buffer2 &, const QString &p_source, QString *p_replacement,
                               QString *p_error) {
        if (!self || self->m_generation != generation) {
          *p_error = tr("The Momo selection changed before the operation could finish.");
          return false;
        }
        MomoDraftInfo existingDraft;
        if (!MomoViewWindowController::readDraft(p_source, &existingDraft, p_error)) {
          return false;
        }
        const QString memoId = MomoViewWindowController::generateMemoId();
        const QString timestamp = MomoViewWindowController::currentUtcTimestamp();
        QString appended;
        if (!MomoViewWindowController::appendMemo(p_source, body, timestamp, memoId, &appended,
                                                  p_error)) {
          return false;
        }
        if (existingDraft.m_valid) {
          QString restored;
          if (!MomoViewWindowController::saveDraft(appended, existingDraft.m_body,
                                                   existingDraft.m_createdAt, existingDraft.m_id,
                                                   &restored, p_error)) {
            return false;
          }
          *p_replacement = restored;
        } else {
          *p_replacement = appended;
        }
        self->m_pendingMemoId = memoId;
        return true;
      },
      [self, generation](bool p_saved, const QString &p_error) {
        if (!self || self->m_generation != generation) {
          return;
        }
        const int token = self->m_editToken;
        const QString memoId = self->m_pendingMemoId;
        self->m_editToken = 0;
        self->m_editing = false;
        self->m_pendingMemoId.clear();
        self->refresh();
        if (!self || self->m_generation != generation) {
          return;
        }
        // Respect confirmed save success even if the subsequent snapshot refresh
        // failed; also detect installed-but-unsaved memos to avoid duplicate retries.
        const bool recorded = p_saved || (!memoId.isEmpty() && self->m_source.contains(memoId));
        if (!p_saved || !p_error.isEmpty()) {
          self->reportError(p_error.isEmpty() ? tr("The memo could not be saved.") : p_error);
        }
        if (self && self->m_generation == generation) {
          emit self->memoRecorded(token, recorded);
        }
      });
  if (!self || generation != m_generation) {
    if (token) {
      buffers->cancelSearchReplacement(token);
    }
    return 0;
  }
  m_editToken = token;
  if (!token) {
    m_editing = false;
    reportError(tr("The memo could not be recorded. Refresh and try again."));
  }
  return token;
}

void MomoStickerController::retarget(const QString &p_notebookId, const QString &p_oldPath,
                                     const QString &p_newNotebookId, const QString &p_newPath,
                                     bool p_folder) {
  auto *notebooks = m_services.get<NotebookCoreService>();
  auto *config = m_services.get<ConfigMgr2>();
  if (!notebooks || !config) {
    return;
  }
  const auto oldAbsolute = notebooks->buildAbsolutePath(p_notebookId, p_oldPath);
  const auto chosen = config->getSessionConfig().getMomoStickerFilePath();
  if (oldAbsolute.isEmpty() || !containsPath(oldAbsolute, chosen, p_folder)) {
    return;
  }
  const auto newAbsolute = notebooks->buildAbsolutePath(p_newNotebookId, p_newPath);
  if (!newAbsolute.isEmpty()) {
    config->getSessionConfig().setMomoStickerFilePath(newAbsolute + chosen.mid(oldAbsolute.size()));
  }
}
