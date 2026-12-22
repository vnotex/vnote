#include "bufferservice.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QMutexLocker>
#include <QPointer>
#include <QScopeGuard>
#include <QTextCodec>
#include <QThread>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <QtGlobal>
#include <algorithm>
#include <atomic>
#include <exception>
#include <limits>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <core/fileopensettings.h>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/logging.h>
#include <core/services/buffersavequeue.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookiogate.h>
#include <core/services/notelinkservice.h>
#include <core/services/noteoperationservice.h>
#include <core/services/searchservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

namespace {
Q_LOGGING_CATEGORY(perfSave, "vnote.perf.save")

// Resolve a codec by name, falling back to UTF-8 when the name is empty or
// unknown. Never returns null (QTextCodec::codecForName("UTF-8") always exists).
QTextCodec *resolveCodec(const QString &p_codecName) {
  if (!p_codecName.isEmpty()) {
    if (QTextCodec *codec = QTextCodec::codecForName(p_codecName.toUtf8())) {
      return codec;
    }
  }
  return QTextCodec::codecForName("UTF-8");
}

QString protectedPathIdentity(const QString &p_path) {
  const QFileInfo file(p_path);
  QString path = file.canonicalFilePath();
  if (path.isEmpty())
    path = file.absoluteFilePath();
#ifdef Q_OS_WIN
  path = path.toCaseFolded();
#endif
  return QDir::cleanPath(path);
}

FileOpenEvent fileOpenEvent(const NodeIdentifier &p_nodeId, const FileOpenSettings &p_settings) {
  FileOpenEvent event;
  event.notebookId = p_nodeId.notebookId;
  event.filePath = p_nodeId.relativePath;
  event.mode = static_cast<int>(p_settings.m_mode);
  event.forceMode = p_settings.m_forceMode;
  event.useInternalViewer = p_settings.m_useInternalViewer;
  event.focus = p_settings.m_focus;
  event.newFile = p_settings.m_newFile;
  event.readOnly = p_settings.m_readOnly;
  event.lineNumber = p_settings.m_lineNumber;
  event.cursorOffset = p_settings.m_cursorOffset;
  event.anchor = p_settings.m_anchor;
  event.sourcePosition = p_settings.m_sourcePosition;
  event.alwaysNewWindow = p_settings.m_alwaysNewWindow;
  event.detachedView = p_settings.m_detachedView;
  event.targetWorkspaceId = p_settings.m_targetWorkspaceId;
  event.previewSourceWindowId = p_settings.m_previewSourceWindowId;
  event.previewSourceGeneration = p_settings.m_previewSourceGeneration;
  if (p_settings.m_searchHighlight.m_isValid) {
    event.searchPatterns = p_settings.m_searchHighlight.m_patterns;
    event.searchOptions = static_cast<int>(p_settings.m_searchHighlight.m_options);
    event.searchCurrentMatchLine = p_settings.m_searchHighlight.m_currentMatchLine;
  }
  return event;
}
} // namespace

namespace vnotex {
struct ProtectedBufferState {
  BufferService *owner = nullptr;
  QString bufferId;
  NodeIdentifier nodeId;
  QString editorType;
  quint64 generation = 0;
  quint64 lastQueuedRevision = 0;
  std::atomic<bool> current{true};
  QMutex mutex;
  size_t operations = 0;
  std::atomic<bool> readOnly{false};
  bool locking = false;
};
} // namespace vnotex

struct BufferService::SnapshotProvenance {
  struct Record {
    BufferPublication publication;
    QString notebookId;
    VxCoreError workerSaveError = VXCORE_ERR_INVALID_STATE;
  };
  struct Writer {
    QString bufferId;
    quintptr key = 0;
    QPointer<QObject> owner;
    std::function<int()> baseRevision;
    QMetaObject::Connection destroyed;
  };
  // Only short metadata critical sections; never held during core IO/callbacks.
  mutable QMutex mutex;
  QHash<QString, Record> buffers;
  QHash<quint64, Writer> writers; // GUI-only, never consulted by workers.
  quint64 nextEpoch = 0;
  quint64 nextWriter = 0;
};

struct BufferService::MemorySave {
  VxCoreBufferSaveHandle handle = nullptr;
  quint64 revision = 0;
  int coreRevision = 0;
  BufferSnapshotContext origin;
  VxCoreError result = VXCORE_ERR_INVALID_STATE;
  bool done = false;
  QPointer<QEventLoop> waiter;
  ~MemorySave() { vxcore_buffer_save_free(handle); }
};

struct BufferService::MemoryBufferState {
  QString address;
  QString displayName;
  QString editorType;
  QString resourceBasePath;
  bool canSave = false;
  bool canReload = false;
  // Owner-thread only; never part of the worker-owned provider descriptor.
  std::function<VxCoreError()> finalizeSave;
  bool current = true;
  bool manualSaving = false;
  int pending = 0;
  std::shared_ptr<MemorySave> lastSave;
};

struct BufferService::MemoryBuffers {
  QHash<QString, std::shared_ptr<MemoryBufferState>> buffers;
  QSet<QString> opening;
};

struct BufferService::ProtectedBuffers {
  QHash<QString, std::shared_ptr<ProtectedBufferState>> buffers;
  QSet<NodeIdentifier> opening; // Canonical physical paths, scoped by notebook.
};

struct BufferService::NoteConversions {
  struct Entry {
    ActiveWriter writer;
    bool hadWriter = false;
    bool wasDirty = false;
  };
  QHash<QString, Entry> entries;
};

namespace {
constexpr qint64 c_replacementMaxBytes = 50 * 1024 * 1024;

QString normalizedSnapshotText(QString p_text) {
  if (p_text.startsWith(QChar(0xfeff)))
    p_text.remove(0, 1);
  p_text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  p_text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  return p_text;
}

bool validSnapshotTarget(const NodeIdentifier &p_target) {
  const auto &path = p_target.relativePath;
  return !path.isEmpty() && !path.contains(QLatin1Char('\\')) && QDir::cleanPath(path) == path &&
         (p_target.notebookId.isEmpty()
              ? QDir::isAbsolutePath(path)
              : !QDir::isAbsolutePath(path) && path != QLatin1String("..") &&
                    !path.startsWith(QLatin1String("../")));
}

bool snapshotPathAvailable(const QString &p_path, const QString &p_root) {
  const QFileInfo file(p_path);
  const auto canonical = file.canonicalFilePath();
  const auto relative = QDir(p_root).relativeFilePath(canonical);
  if (p_root.isEmpty() || canonical.isEmpty() || !file.isFile() || !file.isReadable() ||
      file.size() > c_replacementMaxBytes || QDir::isAbsolutePath(relative) ||
      relative == QLatin1String("..") || relative.startsWith(QLatin1String("../")))
    return false;
  for (QFileInfo part = file;; part = QFileInfo(part.absolutePath())) {
    if (part.isSymbolicLink() || part.isJunction())
      return false;
    if (part.isRoot())
      return true;
  }
}

struct ReplacementPreparation {
  QString text;
  QString codecName;
  QByteArray digest;
  QString error;
  QString errorCode;
  int count = 0;
  bool utf8Bom = false;
};

bool decodeReplacementBytes(QTextCodec *p_codec, const QByteArray &p_bytes, QString *p_text) {
  if (!p_codec || p_bytes.contains('\0'))
    return false;
  QTextCodec::ConverterState decoder(QTextCodec::IgnoreHeader);
  *p_text = p_codec->toUnicode(p_bytes.constData(), p_bytes.size(), &decoder);
  if (decoder.invalidChars || decoder.remainingChars || p_text->contains(QChar::Null))
    return false;
  QTextCodec::ConverterState encoder(QTextCodec::IgnoreHeader);
  const auto bytes = p_codec->fromUnicode(p_text->constData(), p_text->size(), &encoder);
  return !encoder.invalidChars && bytes == p_bytes;
}

bool decodeReplacementSource(QByteArray p_raw, bool p_private, QString *p_codecName,
                             QString *p_text, bool *p_utf8Bom) {
  *p_utf8Bom = p_raw.startsWith(QByteArray::fromHex("efbbbf"));
  if (*p_utf8Bom)
    p_raw.remove(0, 3);
  QTextCodec *codec = nullptr;
  if (p_private) {
    *p_codecName = QStringLiteral("UTF-8");
    codec = QTextCodec::codecForName("UTF-8");
    if (!decodeReplacementBytes(codec, p_raw, p_text) && !*p_utf8Bom) {
      *p_codecName = QStringLiteral("GB18030");
      codec = QTextCodec::codecForName("GB18030");
    }
  } else {
    codec = QTextCodec::codecForName(p_codecName->toUtf8());
  }
  return decodeReplacementBytes(codec, p_raw, p_text) && (!*p_utf8Bom || codec->mibEnum() == 106);
}

ReplacementPreparation prepareReplacement(const QString &p_path, QByteArray p_raw, QString p_text,
                                          bool p_hasWriter, QString p_codecName, bool p_private,
                                          const QVector<SearchLineMatch> &p_matches,
                                          const QString &p_replacement,
                                          const std::shared_ptr<std::atomic_bool> &p_cancelled,
                                          bool p_external, bool p_append, bool p_native,
                                          const QByteArray &p_expectedDigest) {
  ReplacementPreparation result;
  try {
    if (p_cancelled->load()) {
      result.error = BufferService::tr("Replacement was cancelled.");
      return result;
    }
    QFile file(p_path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > c_replacementMaxBytes ||
        p_raw.size() > c_replacementMaxBytes || p_text.size() > c_replacementMaxBytes) {
      result.error = BufferService::tr("The note cannot be read or exceeds the search size limit.");
      return result;
    }
    const auto disk = file.read(c_replacementMaxBytes + 1);
    if (file.error() != QFile::NoError || !file.atEnd() || disk.size() > c_replacementMaxBytes) {
      result.error = BufferService::tr("The note cannot be read or exceeds the search size limit.");
      return result;
    }
    result.digest = QCryptographicHash::hash(disk, QCryptographicHash::Sha256);
    if (p_external && (result.digest != p_expectedDigest || p_raw != disk)) {
      result.errorCode = QStringLiteral("precondition_failed");
      result.error = BufferService::tr("The saved note has changed.");
      return result;
    }
    QString original;
    if (!decodeReplacementSource(p_raw, p_private, &p_codecName, &original, &result.utf8Bom)) {
      result.error = BufferService::tr("The note has a binary or non-round-trippable encoding.");
      return result;
    }
    result.codecName = p_codecName;
    if (!p_hasWriter)
      p_text = original;
    else if (result.utf8Bom && p_text.startsWith(QChar(0xfeff)))
      p_text.remove(0, 1);
    if (p_text.contains(QChar::Null) || p_replacement.contains(QChar::Null)) {
      result.error = BufferService::tr("Binary content cannot be replaced.");
      return result;
    }
    if (p_native) {
      // A native transform is a whole-document edit, never a set of search matches.
      // Preserve the authoritative writer's uniform ending (or decoded bytes without a writer).
      QString withoutPairs = p_text;
      withoutPairs.remove(QStringLiteral("\r\n"));
      const bool crlf = p_text.contains(QStringLiteral("\r\n"));
      const bool cr = withoutPairs.contains(QLatin1Char('\r'));
      const bool lf = withoutPairs.contains(QLatin1Char('\n'));
      if ((crlf && (cr || lf)) || (cr && lf)) {
        result.error = BufferService::tr("Mixed line endings cannot be edited from a snapshot.");
        return result;
      }
      result.text = p_replacement;
      result.count = 1;
      if (crlf)
        result.text.replace(QStringLiteral("\n"), QStringLiteral("\r\n"));
      else if (cr)
        result.text.replace(QLatin1Char('\n'), QLatin1Char('\r'));
    } else if (p_external) {
      auto normalized = [](QString text) {
        text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        return text;
      };
      if (p_hasWriter && normalized(p_text) != normalized(original)) {
        result.errorCode = QStringLiteral("unsaved_changes");
        result.error = BufferService::tr("The note has unsaved editor changes.");
        return result;
      }
      // An empty note has no existing convention. Preserve the initial text's
      // line endings rather than silently turning a new CRLF document into LF.
      QString addition = original.isEmpty() ? p_replacement : normalized(p_replacement);
      QString withoutPairs = original;
      withoutPairs.remove(QStringLiteral("\r\n"));
      const bool crlf = original.contains(QStringLiteral("\r\n"));
      const bool cr = withoutPairs.contains(QLatin1Char('\r'));
      const bool lf = withoutPairs.contains(QLatin1Char('\n'));
      if ((crlf && (cr || lf)) || (cr && lf)) {
        result.errorCode = QStringLiteral("unsupported_encoding");
        result.error = BufferService::tr("Mixed line endings cannot be replaced externally.");
        return result;
      }
      if (crlf)
        addition.replace(QStringLiteral("\n"), QStringLiteral("\r\n"));
      else if (cr)
        addition.replace(QLatin1Char('\n'), QLatin1Char('\r'));
      result.text = p_append ? original + addition : addition;
      result.count = 1;
    } else {
      SearchService::buildReplacement(p_text, p_matches, p_replacement, &result.text, &result.count,
                                      &result.error);
    }
  } catch (const std::exception &error) {
    result.error = QString::fromUtf8(error.what());
  } catch (...) {
    result.error = BufferService::tr("Could not prepare the replacement.");
  }
  return result;
}
} // namespace

struct BufferService::ContentReplacement {
  NodeIdentifier target;
  QString nodeUuid;
  QVector<SearchLineMatch> matches;
  QString replacement;
  bool supported = true;
  bool external = false;
  bool offline = false;
  bool native = false;
  QString expectedText;
  std::function<bool(const Buffer2 &, const QString &, QString *, QString *)> edit;
  std::function<void(bool, const QString &)> nativeComplete;
  bool append = false;
  QByteArray expectedDigest;
  QByteArray savedDigest;
  QString canonicalPath;
  std::function<bool()> authorized;
  std::function<void(NoteOperationResult)> complete;
  SyncWorkQueueManager::MaintenanceLease maintenance;
  Buffer2 buffer;
  QString path;
  ActiveWriter writer;
  QString writerText;
  bool hadWriter = false;
  bool wasDirty = false;
  bool privatelyOpened = false;
  bool reserved = false;
  bool dispatched = false;
  bool finishing = false;
  quint64 revision = 0;
  int coreRevision = 0;
  VxCoreLineEnding lineEnding = VXCORE_LINE_ENDING_UNSPECIFIED;
  int count = 0;
  QElapsedTimer waitTimer;
  QFutureWatcher<ReplacementPreparation> *watcher = nullptr;
  std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool>(false);
};

ProtectedBufferLease::ProtectedBufferLease(std::shared_ptr<ProtectedBufferState> p_state)
    : m_state(std::move(p_state)) {}

ProtectedBufferLease::~ProtectedBufferLease() {
  if (!m_acquired) {
    return;
  }
  QMutexLocker lock(&m_state->mutex);
  Q_ASSERT(m_state->operations > 0);
  --m_state->operations;
}

bool ProtectedBufferLease::isCurrent() const noexcept {
  return m_acquired && m_state->current.load(std::memory_order_acquire);
}

QString ProtectedBufferLease::bufferId() const { return m_state->bufferId; }
quint64 ProtectedBufferLease::generation() const { return m_state->generation; }

QString Buffer2::getResourceBasePath() const {
  if (!isValid())
    return QString();
  if (const auto *state = m_bufferService->memoryBufferState(m_bufferId))
    return state->resourceBasePath;
  return m_bufferService->getResourceBasePath(m_bufferId);
}

QString Buffer2::editorType() const {
  if (isValid()) {
    if (const auto *state = m_bufferService->memoryBufferState(m_bufferId))
      return state->editorType;
  }
  return m_protectedState && m_protectedState->current.load(std::memory_order_acquire)
             ? m_protectedState->editorType
             : QString();
}

bool Buffer2::isMemoryBacked() const {
  return isValid() && m_bufferService->memoryBufferState(m_bufferId);
}

bool Buffer2::isFileBacked() const {
  return isValid() && !m_nodeId.isVirtual() && !m_bufferService->isVirtualBuffer(m_bufferId);
}

bool Buffer2::canSave() const {
  if (!isValid() || isReadOnly())
    return false;
  const auto *state = m_bufferService->memoryBufferState(m_bufferId);
  return state ? state->canSave : isFileBacked();
}

bool Buffer2::canReload() const {
  if (!isValid())
    return false;
  const auto *state = m_bufferService->memoryBufferState(m_bufferId);
  return state ? state->canReload : isFileBacked();
}

QString Buffer2::displayName() const {
  if (isValid()) {
    if (const auto *state = m_bufferService->memoryBufferState(m_bufferId))
      return state->displayName;
  }
  return QFileInfo(m_nodeId.relativePath).fileName();
}

void BufferService::updateProtectedNodeId(const Buffer2 &p_buffer, const NodeIdentifier &p_nodeId) {
  const auto &state = p_buffer.m_protectedState;
  QMutexLocker lock(&state->mutex);
  if (state->nodeId.notebookId != p_nodeId.notebookId) {
    // A cross-notebook move must close/reopen after its key rewrap; old jobs
    // must not run under their previous notebook's IO gate.
    state->current.store(false, std::memory_order_release);
  } else {
    state->nodeId.relativePath = p_nodeId.relativePath;
  }
}

BufferService::BufferService(VxCoreContextHandle p_context, HookManager *p_hookMgr,
                             NotebookIoGate *p_ioGate, AutoSavePolicy p_autoSavePolicy,
                             QObject *p_parent)
    : BufferCoreService(p_context, p_parent), m_hookMgr(p_hookMgr), m_ioGate(p_ioGate),
      m_autoSavePolicy(p_autoSavePolicy) {
  m_snapshotProvenance = std::make_unique<SnapshotProvenance>();
  Q_ASSERT(m_hookMgr);
  Q_ASSERT(m_ioGate);

  m_autoSaveTimer = new QTimer(this);
  m_autoSaveTimer->setInterval(c_autoSaveIntervalMs);
  QObject::connect(m_autoSaveTimer, &QTimer::timeout, this, [this]() { onAutoSaveTimerTick(); });

  // T7: BufferSaveQueue dispatches auto-save off the UI thread, serializing
  // per (notebookId, bufferId) and acquiring NotebookIoGate per notebook.
  m_saveQueue = new BufferSaveQueue(*this, *m_ioGate, this);
  QObject::connect(m_saveQueue, &BufferSaveQueue::snapshotFinished, asQObject(),
                   [this](const QString &id, quint64 revision, quint64 token, quint64 epoch, int,
                          bool installed, bool saved, const QString &error, int) {
                     bool durable = installed && saved;
                     {
                       QMutexLocker lock(&m_snapshotProvenance->mutex);
                       const auto it = m_snapshotProvenance->buffers.constFind(id);
                       if (it == m_snapshotProvenance->buffers.constEnd() ||
                           it->publication.bufferEpoch != epoch)
                         return;
                       // A refused duplicate cannot invalidate an actual durable publication.
                       const auto &fact = it->publication;
                       durable =
                           durable || (!installed && fact.durable && fact.writerToken == token &&
                                       fact.editorRevision == revision);
                     }
                     onSaveFinished(id, revision, durable, error);
                   });
  connect(m_saveQueue, &BufferSaveQueue::ordinaryStateChanged, asQObject(),
          [this](const QString &id) { emit bufferPublicationChanged(id); });
  // T28: forward the read-only rejection signal to consumers via this
  // BufferService instance so UI listeners (ViewWindow2 modal warning) can
  // subscribe without reaching into the private m_saveQueue. The queue emits
  // directly on the UI thread inside enqueue() (per its threading contract),
  // so a DirectConnection is correct here — keeps the modal trigger
  // synchronous with the rejected enqueue call. NOTE: BufferService inherits
  // QObject privately (via BufferCoreService), so we route through a lambda
  // bound to asQObject() and forward by emitting via the PMF — the lambda
  // captures `this` to access the protected emit hook.
  QObject::connect(
      m_saveQueue, &BufferSaveQueue::saveRejectedReadOnly, asQObject(),
      [this](const QString &p_bufferId) { emit saveRejectedReadOnly(p_bufferId); },
      Qt::DirectConnection);
  QObject::connect(
      m_saveQueue, &BufferSaveQueue::protectedSaveFinished, asQObject(),
      [this](const QString &id, quint64 generation, quint64 revision, bool backup, int error) {
        onProtectedSaveFinished(id, generation, revision, backup, error);
      });

  connect(m_saveQueue, &BufferSaveQueue::replacementFinished, asQObject(),
          [this](const QString &id, quint64 revision, bool changed, bool ok, const QString &error) {
            onReplacementFinished(id, revision, changed, ok, error);
          });
  m_replacementHookIds.append(m_hookMgr->addAction<NotebookCloseEvent>(
      HookNames::NotebookBeforeClose, [this](HookContext &ctx, const NotebookCloseEvent &event) {
        if (replacementAffectsNode(event.notebookId, {}, true))
          ctx.cancel();
      }));
  const auto guardNode = [this](HookContext &ctx, const NodeOperationEvent &event) {
    if (replacementAffectsNode(event.notebookId, event.relativePath, event.isFolder))
      ctx.cancel();
  };
  m_replacementHookIds.append(
      m_hookMgr->addAction<NodeOperationEvent>(HookNames::NodeBeforeDelete, guardNode));
  m_replacementHookIds.append(
      m_hookMgr->addAction<NodeOperationEvent>(HookNames::NodeBeforeMove, guardNode));
  m_replacementHookIds.append(m_hookMgr->addAction<NodeRenameEvent>(
      HookNames::NodeBeforeRename, [this](HookContext &ctx, const NodeRenameEvent &event) {
        if (replacementAffectsNode(event.notebookId, event.relativePath, event.isFolder))
          ctx.cancel();
      }));

  // Closing a notebook drops its buffers inside vxcore without routing through
  // closeBuffer(); sweep them out of the per-buffer maps here.
  m_hookMgr->addAction<NotebookCloseEvent>(
      HookNames::NotebookAfterClose,
      [this](HookContext &, const NotebookCloseEvent &) { pruneClosedBuffers(); }, 10);
}

BufferService::BufferService(VxCoreContextHandle p_context, HookManager *p_hookMgr,
                             AutoSavePolicy p_autoSavePolicy, QObject *p_parent)
    : BufferService(p_context, p_hookMgr, new NotebookIoGate(), p_autoSavePolicy, p_parent) {
  // Re-tag the gate we just created as owned so the dtor cleans it up.
  m_ownedIoGate = m_ioGate;
}

BufferService::~BufferService() {
  // Join every preparation and exact write before the shared core or gate can die.
  shutdown(-1);
  for (int hookId : m_replacementHookIds)
    m_hookMgr->removeAction(hookId);
  if (m_protectedBuffers) {
    for (const auto &state : m_protectedBuffers->buffers) {
      QMutexLocker lock(&state->mutex);
      state->current.store(false, std::memory_order_release);
    }
  }
  delete m_ownedIoGate;
  m_ownedIoGate = nullptr;
}

bool BufferService::shutdown(int p_timeoutMs) {
  m_replacementStopping = true;
  m_autoSaveTimer->stop();
  const auto pending = m_contentReplacements;
  for (const auto &request : pending)
    request->cancelled->store(true);
  for (const auto &request : pending) {
    if (request->watcher)
      request->watcher->future().waitForFinished();
  }
  for (auto it = pending.constBegin(); it != pending.constEnd(); ++it) {
    if (!it.value()->dispatched)
      finishContentReplacement(it.key(), false, false, tr("Replacement was cancelled."),
                               QStringLiteral("cancelled"));
  }
  if (m_saveQueue && !m_saveQueue->shutdown(p_timeoutMs))
    return false;
  // Workers have exited. Deliver their exact outcomes without pumping user input
  // or guessing durability from the buffer's modified flag.
  if (m_saveQueue)
    QCoreApplication::sendPostedEvents(m_saveQueue, QEvent::MetaCall);
  return m_contentReplacements.isEmpty();
}

QObject *BufferService::asQObject() { return this; }

void BufferService::setNoteLinkService(NoteLinkService *p_service) {
  m_noteLinkService = p_service;
}

bool BufferService::supportsPreparedSnapshots(const QString &p_bufferId) const {
  Q_UNUSED(p_bufferId);
  // Bidirectional links are synchronized best-effort on buffer close/replacement
  // and Graph View open, never coupled to ordinary save/autosave.
  return false;
}

bool BufferService::isContentReplacementActive(const QString &p_bufferId) const {
  return m_replacementReservations.contains(p_bufferId) ||
         m_syncApplyFrozenBuffers.contains(p_bufferId);
}

bool BufferService::beginSyncApply(const QString &p_notebookId, QStringList *p_protectedPaths) {
  Q_ASSERT(QThread::currentThread() == thread());
  if (!p_protectedPaths)
    return false;
  p_protectedPaths->clear();
  if (p_notebookId.isEmpty() || m_replacementStopping ||
      replacementAffectsNode(p_notebookId, QString(), true))
    return false;
  for (const auto &request : m_contentReplacements) {
    if (request->target.notebookId == p_notebookId)
      return false;
  }
  const auto root = getResolvedPath(p_notebookId, QString());
  if (root.isEmpty())
    return false;
  QHash<QString, QString> reserved;
  QSet<QString> frozen;
  QStringList protectedPaths;
  for (const auto &value : listBuffers()) {
    const auto info = value.toObject();
    if (info.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString() != p_notebookId ||
        info.value(QStringLiteral("isVirtual")).toBool())
      continue;
    const auto id = info.value(QLatin1String(vxcore::kJsonKeyId)).toString();
    if ((m_bufferFlags.value(id) & Converting) != 0 || isContentReplacementActive(id))
      return false;
    const auto physical =
        getResolvedPath(p_notebookId, info.value(QStringLiteral("filePath")).toString());
    const auto path = QDir::fromNativeSeparators(QDir(root).relativeFilePath(physical));
    if (physical.isEmpty() || QDir::isAbsolutePath(path) || path == QLatin1String("..") ||
        path.startsWith(QLatin1String("../")) || path == QLatin1String("."))
      return false;
    reserved.insert(id, path);
    // Do not inspect mutex-less buffer content while a save worker is using it.
    const bool unsaved = !isWriterReady(id) || isDirty(id) ||
                         currentRevision(id) != lastSavedRevision(id) || isSaveQueueBusy(id) ||
                         BufferCoreService::isModified(id);
    if (unsaved)
      protectedPaths.append(path);
    else
      frozen.insert(id);
  }
  // Install the complete reservation before signals can reenter the service.
  m_syncApplyBuffers.insert(p_notebookId, reserved);
  for (auto it = reserved.constBegin(); it != reserved.constEnd(); ++it)
    m_syncApplyReservedBuffers.insert(it.key());
  m_syncApplyFrozenBuffers.unite(frozen);
  *p_protectedPaths = protectedPaths;
  try {
    for (const auto &id : frozen) {
      if (!m_syncApplyBuffers.contains(p_notebookId))
        return false;
      emit contentReplacementStateChanged(id, true, false, false);
    }
  } catch (...) {
    endSyncApply(p_notebookId, {});
    return false;
  }
  return m_syncApplyBuffers.contains(p_notebookId);
}

bool BufferService::isSyncApplyReady(const QString &p_notebookId) const {
  Q_ASSERT(QThread::currentThread() == thread());
  const auto found = m_syncApplyBuffers.constFind(p_notebookId);
  if (found == m_syncApplyBuffers.constEnd())
    return false;
  for (auto it = found->constBegin(); it != found->constEnd(); ++it) {
    if (m_saveQueue &&
        (m_saveQueue->isBusy(p_notebookId, it.key()) || m_saveQueue->isProtectedBusy(it.key())))
      return false;
  }
  return true;
}

void BufferService::endSyncApply(const QString &p_notebookId, const QStringList &p_changedPaths) {
  Q_ASSERT(QThread::currentThread() == thread());
  if (!m_syncApplyBuffers.contains(p_notebookId) ||
      m_syncApplyEndingNotebooks.contains(p_notebookId))
    return;
  m_syncApplyEndingNotebooks.insert(p_notebookId);
  const auto reserved = m_syncApplyBuffers.value(p_notebookId);
  for (auto it = reserved.constBegin(); it != reserved.constEnd(); ++it) {
    const auto &id = it.key();
    const bool frozen = m_syncApplyFrozenBuffers.remove(id);
    bool reloaded = false;
    try {
      if (p_changedPaths.contains(it.value()) && !isSaveQueueBusy(id)) {
        const bool clean = isWriterReady(id) && !isDirty(id) &&
                           currentRevision(id) == lastSavedRevision(id) &&
                           !BufferCoreService::isModified(id);
        if (clean) {
          const auto buffer = getBufferHandle(id);
          if (buffer.isValid())
            reloaded = reloadBuffer(buffer);
        }
      }
    } catch (...) {
      // Restore every reservation even if an extension's reload hook fails.
    }
    if (frozen) {
      try {
        emit contentReplacementStateChanged(id, false, reloaded, reloaded);
      } catch (...) {
        // One failed view must not leave the rest of the notebook frozen.
      }
    }
  }
  for (auto it = reserved.constBegin(); it != reserved.constEnd(); ++it)
    m_syncApplyReservedBuffers.remove(it.key());
  m_syncApplyBuffers.remove(p_notebookId);
  m_syncApplyEndingNotebooks.remove(p_notebookId);
  for (auto it = reserved.constBegin(); it != reserved.constEnd(); ++it) {
    if (p_changedPaths.contains(it.value())) {
      try {
        checkSingleExternalChange(it.key());
      } catch (...) {
        // Polling will report this again after reservation retirement.
      }
    }
  }
  if (!m_replacementStopping && !m_dirtyBuffers.isEmpty() && !m_autoSaveTimer->isActive())
    m_autoSaveTimer->start();
}

bool BufferService::replacementAffectsNode(const QString &p_notebookId, const QString &p_path,
                                           bool p_folder) const {
  if (m_syncApplyBuffers.contains(p_notebookId))
    return true;
  if (m_protectedBuffers) {
    for (const auto &opening : m_protectedBuffers->opening) {
      if (opening.notebookId != p_notebookId)
        continue;
      if (p_folder && p_path.isEmpty())
        return true;
      const auto path = protectedPathIdentity(getResolvedPath(p_notebookId, p_path));
      if (opening.relativePath == path ||
          (p_folder && opening.relativePath.startsWith(path + QLatin1Char('/'))))
        return true;
    }
  }
  for (auto token : m_replacementReservations) {
    const auto request = m_contentReplacements.value(token);
    if (!request || request->target.notebookId != p_notebookId)
      continue;
    const auto &path = request->target.relativePath;
    if (path == p_path ||
        (p_folder && (p_path.isEmpty() || path.startsWith(p_path + QLatin1Char('/')))))
      return true;
  }
  return false;
}

int BufferService::replaceSearchMatches(const SearchFileResult &p_target,
                                        const QString &p_replacement) {
  if (QThread::currentThread() != thread() || m_replacementStopping ||
      m_nextReplacementToken == std::numeric_limits<int>::max())
    return 0;
  const int token = ++m_nextReplacementToken;
  auto request = std::make_shared<ContentReplacement>();
  request->target = {p_target.m_notebookId, p_target.m_path};
  request->nodeUuid = p_target.m_id;
  request->matches = p_target.m_lineMatches;
  request->supported = p_target.m_replacementSupported && p_target.m_type == SearchResultType::File;
  request->replacement = p_replacement;
  m_contentReplacements.insert(token, request);
  QTimer::singleShot(0, this, [this, token]() { startContentReplacement(token); });
  return token;
}

bool BufferService::readTextSnapshot(const NodeIdentifier &p_nodeId, QString *p_text,
                                     bool *p_readOnly, QString *p_error) {
  if (p_text)
    p_text->clear();
  if (p_readOnly)
    *p_readOnly = true;
  if (p_error)
    p_error->clear();
  const auto fail = [&](const QString &p_message) {
    if (p_error)
      *p_error = p_message;
    return false;
  };
  if (QThread::currentThread() != thread() || !p_text || !p_readOnly || !m_context ||
      m_replacementStopping || !validSnapshotTarget(p_nodeId))
    return fail(tr("The note snapshot is unavailable."));
  if (m_syncApplyBuffers.contains(p_nodeId.notebookId))
    return fail(tr("The notebook is busy."));

  try {
    SyncWorkQueueManager::MaintenanceLease maintenance;
    bool readOnly = false;
    if (!p_nodeId.notebookId.isEmpty()) {
      if (m_syncWorkQueues) {
        maintenance = m_syncWorkQueues->tryAcquireMaintenance({p_nodeId.notebookId});
        if (!maintenance)
          return fail(tr("The notebook is busy."));
      }
      if (vxcore_notebook_is_read_only(m_context, p_nodeId.notebookId.toUtf8().constData(),
                                       &readOnly) != VXCORE_OK)
        return fail(tr("The notebook is closed."));
      char *json = nullptr;
      const auto status =
          vxcore_node_get_config(m_context, p_nodeId.notebookId.toUtf8().constData(),
                                 p_nodeId.relativePath.toUtf8().constData(), &json);
      std::unique_ptr<char, decltype(&vxcore_string_free)> owned(json, vxcore_string_free);
      const auto node = json ? QJsonDocument::fromJson(QByteArray(json)).object() : QJsonObject();
      if (status != VXCORE_OK ||
          node.value(QLatin1String(vxcore::kJsonKeyType)).toString() != QLatin1String("file") ||
          node.value(QLatin1String(vxcore::kJsonKeyEncrypted)).toBool())
        return fail(tr("The note is unavailable or protected."));
    }
    if (p_nodeId.relativePath.endsWith(QLatin1String(".vne"), Qt::CaseInsensitive))
      return fail(tr("Protected notes cannot be read as text snapshots."));
    const auto path = getResolvedPath(p_nodeId.notebookId, p_nodeId.relativePath);
    const QFileInfo file(path);
    const auto root = p_nodeId.notebookId.isEmpty()
                          ? QFileInfo(file.absolutePath()).canonicalFilePath()
                          : QFileInfo(getResolvedPath(p_nodeId.notebookId, {})).canonicalFilePath();
    if (!snapshotPathAvailable(path, root))
      return fail(tr("The note path is unavailable or linked, or the note is too large."));
    const auto identity = protectedPathIdentity(path);
    QString openId;
    for (const auto &value : listBuffers()) {
      const auto info = value.toObject();
      const auto filePath = info.value(QStringLiteral("filePath")).toString();
      if (info.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString() != p_nodeId.notebookId ||
          (filePath != p_nodeId.relativePath &&
           (!p_nodeId.notebookId.isEmpty() || protectedPathIdentity(filePath) != identity)))
        continue;
      const auto id = info.value(QLatin1String(vxcore::kJsonKeyId)).toString();
      if (!openId.isEmpty() && openId != id)
        return fail(tr("The note has competing open buffers."));
      openId = id;
    }
    const bool privatelyOpened = openId.isEmpty();
    const auto buffer = privatelyOpened ? openReplacementBuffer(p_nodeId) : getBufferHandle(openId);
    const auto release = qScopeGuard([&]() {
      if (privatelyOpened && buffer.isValid())
        closePrivateTextBuffer(buffer.id());
    });
    if (!buffer.isValid() || buffer.isEncrypted() || buffer.isMemoryBacked() ||
        isVirtualBuffer(buffer.id()) || buffer.nodeId().notebookId != p_nodeId.notebookId ||
        protectedPathIdentity(buffer.resolvedPath()) != identity)
      return fail(tr("The note snapshot is unavailable."));
    const auto id = buffer.id();
    const auto publication = snapshotPublication(id);
    if (!publication.live || publication.busy || isContentReplacementActive(id) ||
        m_syncApplyReservedBuffers.contains(id) || (m_bufferFlags.value(id) & Converting) != 0)
      return fail(tr("The note is busy. Try again in a moment."));
    if (!BufferCoreService::checkExternalChanges(id) ||
        BufferCoreService::getState(id) == BufferState::FileChanged ||
        BufferCoreService::getState(id) == BufferState::FileMissing)
      return fail(tr("The note changed on disk. Reopen it before reading a snapshot."));
    const auto revision = currentRevision(id);
    QString text;
    bool hasWriter = false;
    const bool captured = captureActiveWriterContent(id, &text, &hasWriter);
    if (hasWriter && !captured)
      return fail(tr("Could not capture the current note content."));
    const auto afterCapture = snapshotPublication(id);
    if (!afterCapture.live || afterCapture.busy ||
        afterCapture.bufferEpoch != publication.bufferEpoch ||
        afterCapture.coreRevision != publication.coreRevision || currentRevision(id) != revision ||
        isContentReplacementActive(id))
      return fail(tr("The note changed while reading its snapshot."));
    if (!hasWriter) {
      VxCoreError error = VXCORE_OK;
      const auto raw = BufferCoreService::getContentRaw(id, &error);
      QString codec = bufferEncoding(id);
      bool bom = false;
      if (error != VXCORE_OK || raw.size() > c_replacementMaxBytes ||
          !decodeReplacementSource(raw, privatelyOpened, &codec, &text, &bom))
        return fail(tr("The note has a binary or non-round-trippable encoding."));
    }
    if (text.size() > c_replacementMaxBytes || text.contains(QChar::Null))
      return fail(tr("The note snapshot is not supported."));
    *p_text = normalizedSnapshotText(std::move(text));
    *p_readOnly = readOnly || buffer.isReadOnly() || !file.isWritable();
    return true;
  } catch (const std::exception &error) {
    return fail(QString::fromUtf8(error.what()));
  } catch (...) {
    return fail(tr("Could not capture the current note content."));
  }
}

int BufferService::editTextSnapshot(
    const NodeIdentifier &p_nodeId, const QString &p_expectedText,
    std::function<bool(const Buffer2 &, const QString &, QString *, QString *)> p_edit,
    std::function<void(bool, const QString &)> p_complete) {
  if (QThread::currentThread() != thread() || m_replacementStopping || !p_edit ||
      m_nextReplacementToken == std::numeric_limits<int>::max())
    return 0;
  const int token = ++m_nextReplacementToken;
  auto request = std::make_shared<ContentReplacement>();
  request->target = p_nodeId;
  request->native = true;
  request->expectedText = normalizedSnapshotText(p_expectedText);
  request->edit = std::move(p_edit);
  request->nativeComplete = std::move(p_complete);
  m_contentReplacements.insert(token, request);
  QTimer::singleShot(0, this, [this, token]() { startContentReplacement(token); });
  return token;
}

int BufferService::replaceContent(NoteOperationRequest p_request,
                                  std::function<void(NoteOperationResult)> p_complete) {
  Q_ASSERT(QThread::currentThread() == thread());
  if (m_replacementStopping || m_nextReplacementToken == std::numeric_limits<int>::max())
    return 0;
  const int token = ++m_nextReplacementToken;
  auto request = std::make_shared<ContentReplacement>();
  request->target = {p_request.notebookId, p_request.relativePath};
  request->nodeUuid = std::move(p_request.nodeId);
  request->replacement = std::move(p_request.text);
  request->external = true;
  request->offline = p_request.offline;
  request->append = p_request.kind == NoteOperationKind::Append;
  request->expectedDigest = std::move(p_request.expectedFileSha256);
  request->authorized = std::move(p_request.authorized);
  request->complete = std::move(p_complete);
  request->cancelled = p_request.cancelled ? std::move(p_request.cancelled)
                                           : std::make_shared<std::atomic_bool>(false);
  request->supported =
      !request->nodeUuid.isEmpty() && request->expectedDigest.size() == 32 &&
      (p_request.kind == NoteOperationKind::Replace || p_request.kind == NoteOperationKind::Append);
  m_contentReplacements.insert(token, request);
  QTimer::singleShot(0, this, [this, token]() { startContentReplacement(token); });
  return token;
}

void BufferService::cancelSearchReplacement(int p_token) {
  const auto request = m_contentReplacements.value(p_token);
  if (request)
    request->cancelled->store(true);
}

Buffer2 BufferService::openReplacementBuffer(const NodeIdentifier &p_nodeId) {
  const auto id = BufferCoreService::openBuffer(p_nodeId.notebookId, p_nodeId.relativePath);
  if (id.isEmpty())
    return {};
  resolveBufferFacts(id, false, BufferCoreService::getBuffer(id));
  return getBufferHandle(id);
}

void BufferService::closePrivateTextBuffer(const QString &p_bufferId) {
  const auto publication = snapshotPublication(p_bufferId);
  if (!publication.live || publication.busy || isContentReplacementActive(p_bufferId) ||
      m_syncApplyReservedBuffers.contains(p_bufferId) || isDirty(p_bufferId) ||
      m_activeWriters.contains(p_bufferId) || BufferCoreService::isModified(p_bufferId))
    return;
  for (const auto &writer : m_snapshotProvenance->writers) {
    if (writer.bufferId == p_bufferId)
      return;
  }
  char *json = nullptr;
  const auto status = vxcore_workspace_list(m_context, &json);
  std::unique_ptr<char, decltype(&vxcore_string_free)> owned(json, vxcore_string_free);
  if (status != VXCORE_OK || !json)
    return;
  for (const auto &value : QJsonDocument::fromJson(QByteArray(json)).array()) {
    if (value.toObject().value(QStringLiteral("bufferIds")).toArray().contains(p_bufferId))
      return;
  }
  closeBuffer(p_bufferId);
}

void BufferService::startContentReplacement(int p_token) {
  const auto request = m_contentReplacements.value(p_token);
  if (!request || request->finishing)
    return;
  auto fail = [this, p_token](const QString &error,
                              const QString &code = QStringLiteral("precondition_failed")) {
    finishContentReplacement(p_token, false, false, error, code);
  };
  try {
    const auto &target = request->target;
    const bool standalone = request->native && target.notebookId.isEmpty();
    if (!request->supported) {
      fail(tr("Replacement is available only for Simple search results."));
      return;
    }
    if (request->cancelled->load() || m_replacementStopping ||
        m_syncApplyBuffers.contains(target.notebookId)) {
      fail(tr("Replacement was cancelled."), QStringLiteral("cancelled"));
      return;
    }
    if (!m_context || !m_hookMgr || !m_saveQueue || (!standalone && target.notebookId.isEmpty()) ||
        !validSnapshotTarget(target)) {
      fail(tr("The search target is not an available notebook file."));
      return;
    }
    if (!request->nodeUuid.isEmpty()) {
      QString notebookId, path;
      if (!BufferCoreService::resolveNodeId(request->nodeUuid, notebookId, path) ||
          notebookId != target.notebookId || path != target.relativePath) {
        fail(tr("The search target has moved or is no longer available."));
        return;
      }
    }
    if (request->authorized && !request->authorized()) {
      fail(tr("The operation is no longer authorized."), QStringLiteral("forbidden"));
      return;
    }
    if (!standalone && m_syncWorkQueues) {
      request->maintenance = m_syncWorkQueues->tryAcquireMaintenance({target.notebookId});
      if (!request->maintenance) {
        fail(tr("The notebook is busy."), QStringLiteral("resource_busy"));
        return;
      }
    }
    bool readOnly = false;
    if (!standalone &&
        (vxcore_notebook_is_read_only(m_context, target.notebookId.toUtf8().constData(),
                                      &readOnly) != VXCORE_OK ||
         readOnly)) {
      fail(tr("The notebook is closed or read-only."), QStringLiteral("read_only"));
      return;
    }
    char *json = nullptr;
    const auto status =
        standalone ? VXCORE_OK
                   : vxcore_node_get_config(m_context, target.notebookId.toUtf8().constData(),
                                            target.relativePath.toUtf8().constData(), &json);
    std::unique_ptr<char, decltype(&vxcore_string_free)> owned(json, vxcore_string_free);
    const auto node = json ? QJsonDocument::fromJson(QByteArray(json)).object() : QJsonObject();
    if (!standalone &&
        (status != VXCORE_OK ||
         node.value(QLatin1String(vxcore::kJsonKeyType)).toString() != QLatin1String("file"))) {
      fail(tr("The search target is not an available notebook file."));
      return;
    }
    if (target.relativePath.endsWith(QLatin1String(".vne"), Qt::CaseInsensitive) ||
        node.value(QLatin1String(vxcore::kJsonKeyEncrypted)).toBool()) {
      fail(tr("Protected notes cannot be replaced."), QStringLiteral("protected_note_unavailable"));
      return;
    }
    if (request->native && !standalone)
      request->nodeUuid = node.value(QLatin1String(vxcore::kJsonKeyId)).toString();
    NodeIdentifier nodeId{target.notebookId, target.relativePath};
    request->path = getResolvedPath(nodeId.notebookId, nodeId.relativePath);
    const QFileInfo file(request->path);
    request->canonicalPath = file.canonicalFilePath();
    const auto root = standalone
                          ? QFileInfo(file.absolutePath()).canonicalFilePath()
                          : QFileInfo(getResolvedPath(target.notebookId, {})).canonicalFilePath();
    if (!snapshotPathAvailable(request->path, root)) {
      fail(tr("The note path is unavailable or linked."), QStringLiteral("not_found"));
      return;
    }
    if (request->path.isEmpty() || !file.isFile() || !file.isWritable() ||
        file.size() > c_replacementMaxBytes) {
      fail(tr("The note is missing, read-only, or exceeds the search size limit."));
      return;
    }
    QString openId;
    for (const auto &value : listBuffers()) {
      const auto info = value.toObject();
      const auto filePath = info.value(QStringLiteral("filePath")).toString();
      if (info.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString() != target.notebookId ||
          (filePath != target.relativePath &&
           (!standalone ||
            protectedPathIdentity(filePath) != protectedPathIdentity(request->path))))
        continue;
      const auto id = info.value(QLatin1String(vxcore::kJsonKeyId)).toString();
      if (!openId.isEmpty() && openId != id) {
        fail(tr("The note has competing open buffers."));
        return;
      }
      openId = id;
    }
    request->privatelyOpened = openId.isEmpty();
    request->buffer = openId.isEmpty() ? openReplacementBuffer(nodeId) : getBufferHandle(openId);
    const auto &buffer = request->buffer;
    if (standalone && buffer.isValid() && buffer.nodeId().notebookId.isEmpty() &&
        protectedPathIdentity(buffer.resolvedPath()) == protectedPathIdentity(request->path)) {
      nodeId = buffer.nodeId();
      request->target = nodeId;
      request->path = buffer.resolvedPath();
    }
    if (!buffer.isValid() || buffer.nodeId() != nodeId || buffer.isEncrypted() ||
        buffer.isReadOnly() || buffer.isMemoryBacked() || isVirtualBuffer(buffer.id()) ||
        isContentReplacementActive(buffer.id()) ||
        m_syncApplyReservedBuffers.contains(buffer.id()) ||
        (m_bufferFlags.value(buffer.id()) & Converting) != 0) {
      fail(tr("The note is unavailable, protected, read-only, or already being replaced."));
      return;
    }
    // A service capture must never commit a native editor or freeze it mid-composition.
    if (!isWriterReady(buffer.id())) {
      fail(tr("Finish the pending edit before replacing content."),
           QStringLiteral("unsaved_changes"));
      return;
    }
    request->revision = currentRevision(buffer.id());
    request->wasDirty = isDirty(buffer.id()) || request->revision > lastSavedRevision(buffer.id());
    if (request->external && (request->wasDirty || (!isSaveQueueBusy(buffer.id()) &&
                                                    BufferCoreService::isModified(buffer.id())))) {
      fail(tr("The note has unsaved changes."), QStringLiteral("unsaved_changes"));
      return;
    }
    const auto writer = m_activeWriters.constFind(buffer.id());
    if (writer != m_activeWriters.constEnd()) {
      request->writer = writer.value();
      request->hadWriter = bool(writer->callback);
    }
    request->reserved = true;
    m_replacementReservations.insert(buffer.id(), p_token);
    m_activeWriters.remove(buffer.id());
    m_dirtyBuffers.remove(buffer.id());
    if (m_dirtyBuffers.isEmpty())
      m_autoSaveTimer->stop();
    request->waitTimer.start();
    emit contentReplacementStateChanged(buffer.id(), true, false, false);
    prepareContentReplacement(p_token);
  } catch (const std::exception &error) {
    fail(QString::fromUtf8(error.what()));
  } catch (...) {
    fail(tr("Could not prepare the replacement."));
  }
}

bool BufferService::replacementIdentityCurrent(const ContentReplacement &p_request) const {
  const auto &id = p_request.buffer.id();
  if (!p_request.reserved || !isContentReplacementActive(id) || isBufferReadOnly(id) ||
      currentRevision(id) != p_request.revision ||
      BufferCoreService::getRevision(id) != p_request.coreRevision || isSaveQueueBusy(id) ||
      BufferCoreService::getLineEndingOverride(id) != p_request.lineEnding)
    return false;
  QString notebookId, path;
  const bool standalone = p_request.native && p_request.target.notebookId.isEmpty();
  bool readOnly = false;
  const QFileInfo file(p_request.path);
  if ((!p_request.nodeUuid.isEmpty() &&
       (!BufferCoreService::resolveNodeId(p_request.nodeUuid, notebookId, path) ||
        notebookId != p_request.target.notebookId || path != p_request.target.relativePath)) ||
      (!standalone &&
       (vxcore_notebook_is_read_only(m_context, p_request.target.notebookId.toUtf8().constData(),
                                     &readOnly) != VXCORE_OK ||
        readOnly)) ||
      file.canonicalFilePath() != p_request.canonicalPath || !file.isWritable())
    return false;
  const auto root =
      standalone ? QFileInfo(file.absolutePath()).canonicalFilePath()
                 : QFileInfo(getResolvedPath(p_request.target.notebookId, {})).canonicalFilePath();
  if (!snapshotPathAvailable(p_request.path, root))
    return false;
  const auto info = getBuffer(id);
  return !info.isEmpty() &&
         info.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString() ==
             p_request.target.notebookId &&
         info.value(QStringLiteral("filePath")).toString() == p_request.target.relativePath &&
         getResolvedPath(p_request.target.notebookId, p_request.target.relativePath) ==
             p_request.path &&
         BufferCoreService::getState(id) != BufferState::FileChanged &&
         BufferCoreService::getState(id) != BufferState::FileMissing;
}

void BufferService::prepareContentReplacement(int p_token) {
  const auto request = m_contentReplacements.value(p_token);
  if (!request || request->finishing || request->watcher)
    return;
  auto fail = [this, p_token](const QString &error,
                              const QString &code = QStringLiteral("precondition_failed")) {
    finishContentReplacement(p_token, false, false, error, code);
  };
  try {
    if (request->cancelled->load() || m_replacementStopping) {
      fail(tr("Replacement was cancelled."), QStringLiteral("cancelled"));
      return;
    }
    const auto id = request->buffer.id();
    if (isSaveQueueBusy(id)) {
      if (request->waitTimer.elapsed() >= 5000)
        fail(tr("The note is still being saved. Try again in a moment."));
      else
        QTimer::singleShot(25, this, [this, p_token]() { prepareContentReplacement(p_token); });
      return;
    }
    if (!BufferCoreService::checkExternalChanges(id)) {
      fail(tr("Could not check the note for changes on disk."));
      return;
    }
    const auto state = BufferCoreService::getState(id);
    if (state == BufferState::FileChanged || state == BufferState::FileMissing) {
      fail(tr("The note changed on disk. Search again before replacing."));
      return;
    }
    // Loading a previously unopened body advances the native revision. Capture
    // that revision only after loading, before invoking the frozen writer.
    VxCoreError error = VXCORE_OK;
    const QByteArray raw = BufferCoreService::getContentRaw(id, &error);
    request->coreRevision = BufferCoreService::getRevision(id);
    request->lineEnding = BufferCoreService::getLineEndingOverride(id);
    if (!replacementIdentityCurrent(*request)) {
      fail(tr("The note changed while preparing the replacement."));
      return;
    }
    QString text;
    const bool hasWriter = captureActiveWriterContent(id, &text);
    if (error != VXCORE_OK || (request->hadWriter && !hasWriter) ||
        !replacementIdentityCurrent(*request)) {
      fail(tr("Could not capture the current note content."));
      return;
    }
    QString codec = bufferEncoding(id);
    if (request->native) {
      if (raw.size() > c_replacementMaxBytes || text.size() > c_replacementMaxBytes) {
        fail(tr("The note exceeds the snapshot size limit."));
        return;
      }
      QString original;
      bool bom = false;
      if (!decodeReplacementSource(raw, request->privatelyOpened, &codec, &original, &bom)) {
        fail(tr("The note has a binary or non-round-trippable encoding."));
        return;
      }
      if (!hasWriter)
        text = std::move(original);
      request->writerText = normalizedSnapshotText(text);
      if (request->writerText != request->expectedText) {
        fail(tr("The note changed. Refresh its snapshot before editing."));
        return;
      }
      QString replacement, editError;
      auto edit = std::move(request->edit);
      if (!edit(request->buffer, request->writerText, &replacement, &editError)) {
        fail(editError.isEmpty() ? tr("Could not edit the note snapshot.") : editError);
        return;
      }
      if (request->finishing)
        return;
      if (!replacementIdentityCurrent(*request)) {
        fail(tr("The note changed while editing its snapshot."));
        return;
      }
      request->replacement = normalizedSnapshotText(std::move(replacement));
    } else if (request->external && hasWriter) {
      request->writerText = text;
    }
    const QString path = request->path;
    const auto matches = request->matches;
    const QString replacement = request->replacement;
    const bool privatelyOpened = request->privatelyOpened;
    const auto cancelled = request->cancelled;
    const bool external = request->external;
    const bool native = request->native;
    const bool append = request->append;
    const auto expectedDigest = request->expectedDigest;
    request->watcher = new QFutureWatcher<ReplacementPreparation>(this);
    connect(request->watcher, &QFutureWatcher<ReplacementPreparation>::finished, this,
            [this, p_token]() { dispatchContentReplacement(p_token); });
    request->watcher->setFuture(QtConcurrent::run([path, raw, text, hasWriter, codec,
                                                   privatelyOpened, matches, replacement, cancelled,
                                                   external, append, native, expectedDigest]() {
      return prepareReplacement(path, raw, text, hasWriter, codec, privatelyOpened, matches,
                                replacement, cancelled, external, append, native, expectedDigest);
    }));
  } catch (const std::exception &error) {
    fail(QString::fromUtf8(error.what()));
  } catch (...) {
    fail(tr("Could not prepare the replacement."));
  }
}

void BufferService::dispatchContentReplacement(int p_token) {
  const auto request = m_contentReplacements.value(p_token);
  if (!request || request->finishing || request->dispatched)
    return;
  auto fail = [this, p_token](const QString &error,
                              const QString &code = QStringLiteral("precondition_failed")) {
    finishContentReplacement(p_token, false, false, error, code);
  };
  try {
    if (request->cancelled->load() || m_replacementStopping) {
      fail(tr("Replacement was cancelled."), QStringLiteral("cancelled"));
      return;
    }
    const auto prepared = request->watcher->result();
    if (!prepared.error.isEmpty()) {
      fail(prepared.error, prepared.errorCode.isEmpty() ? QStringLiteral("unsupported_encoding")
                                                        : prepared.errorCode);
      return;
    }
    if ((request->native && !BufferCoreService::checkExternalChanges(request->buffer.id())) ||
        !replacementIdentityCurrent(*request)) {
      fail(tr("The note changed while preparing the replacement."));
      return;
    }
    if (!prepared.count) {
      finishContentReplacement(p_token, false, false, {});
      return;
    }
    const auto id = request->buffer.id();
    if (request->privatelyOpened)
      m_bufferEncodings.insert(id, prepared.codecName);
    auto *codec = QTextCodec::codecForName(prepared.codecName.toUtf8());
    const bool directEncoding = request->external || request->native;
    const auto intended = directEncoding ? prepared.text : prepareTextForSave(id, prepared.text);
    QTextCodec::ConverterState encoder(QTextCodec::IgnoreHeader);
    const auto checked = codec->fromUnicode(intended.constData(), intended.size(), &encoder);
    QString decoded;
    if (encoder.invalidChars || !decodeReplacementBytes(codec, checked, &decoded) ||
        decoded != intended) {
      fail(tr("The replacement cannot be represented in the note's encoding."));
      return;
    }
    QByteArray payload = directEncoding ? checked : encodeContent(id, prepared.text);
    if (payload != checked) {
      fail(tr("The replacement cannot be represented in the note's encoding."));
      return;
    }
    if (prepared.utf8Bom)
      payload.prepend(QByteArray::fromHex("efbbbf"));
    BufferEvent event;
    event.bufferId = id;
    HookContext beforeContext;
    const bool cancelled =
        m_hookMgr->doAction(HookNames::FileBeforeSave, event.toVariantMap(), &beforeContext);
    if (cancelled || beforeContext.hasFailed()) {
      fail(tr("Saving the replacement was cancelled."), beforeContext.hasFailed()
                                                            ? QStringLiteral("before_hook_failed")
                                                            : QStringLiteral("cancelled"));
      return;
    }
    if (request->cancelled->load() || m_replacementStopping) {
      fail(tr("Replacement was cancelled."), QStringLiteral("cancelled"));
      return;
    }
    if ((request->external || request->native) && request->hadWriter) {
      QString currentWriter;
      const bool captured = captureActiveWriterContent(id, &currentWriter);
      if (request->native)
        currentWriter = normalizedSnapshotText(std::move(currentWriter));
      if (!captured || currentWriter != request->writerText) {
        request->wasDirty = true;
        ++request->revision;
        m_revisions[id].m_revision = request->revision;
        fail(tr("A save hook changed the guarded note content."),
             QStringLiteral("precondition_failed"));
        return;
      }
    }
    if (!replacementIdentityCurrent(*request)) {
      fail(tr("The note changed while preparing the replacement."));
      return;
    }
    if (request->external &&
        vxcore_notebook_check_transfer_state(
            m_context, request->target.notebookId.toUtf8().constData()) != VXCORE_OK) {
      fail(tr("Resolve the pending notebook transfer before saving."),
           QStringLiteral("recovery_required"));
      return;
    }
    if (request->authorized && !request->authorized()) {
      fail(tr("The operation is no longer authorized."), QStringLiteral("forbidden"));
      return;
    }
    request->savedDigest = QCryptographicHash::hash(payload, QCryptographicHash::Sha256);
    request->count = prepared.count;
    ++request->revision;
    m_revisions[id].m_revision = request->revision;
    request->dispatched = m_saveQueue->enqueueReplacement(
        request->target.notebookId, id, request->path, prepared.digest, payload, request->revision,
        request->cancelled, request->authorized, request->canonicalPath);
    if (!request->dispatched) {
      --request->revision;
      m_revisions[id].m_revision = request->revision;
      fail(tr("The replacement could not be queued. Try again in a moment."));
    }
  } catch (const std::exception &error) {
    fail(QString::fromUtf8(error.what()));
  } catch (...) {
    fail(tr("Could not save the replacement."));
  }
}

void BufferService::onReplacementFinished(const QString &p_bufferId, quint64 p_revision,
                                          bool p_changed, bool p_ok, const QString &p_error) {
  const auto token = m_replacementReservations.value(p_bufferId);
  const auto request = m_contentReplacements.value(token);
  if (!request || !request->dispatched || request->revision != p_revision)
    return;
  // A rejected offline publication leaves no editor holding the proposed
  // content. Discard the private buffer and report the actual disk conflict.
  if (request->offline && p_changed && !p_ok &&
      BufferCoreService::getState(p_bufferId) == BufferState::FileChanged) {
    finishContentReplacement(token, false, false, tr("The saved note has changed."),
                             QStringLiteral("precondition_failed"));
    return;
  }
  finishContentReplacement(
      token, p_changed, p_ok, p_error,
      p_error == QLatin1String("Replacement cancelled.")               ? QStringLiteral("cancelled")
      : p_error == QLatin1String("Replacement authorization expired.") ? QStringLiteral("forbidden")
      : p_changed ? QStringLiteral("save_failed")
                  : QStringLiteral("precondition_failed"));
}

void BufferService::finishContentReplacement(int p_token, bool p_changed, bool p_saved,
                                             const QString &p_error, const QString &p_errorCode) {
  const auto request = m_contentReplacements.value(p_token);
  if (!request || request->finishing)
    return;
  request->finishing = true;
  const auto id = request->buffer.id();
  QString error = p_error;
  QString errorCode = p_error.isEmpty() ? QString() : p_errorCode;
  if (request->watcher) {
    disconnect(request->watcher, nullptr, this, nullptr);
    request->watcher->future().waitForFinished();
    request->watcher->deleteLater();
    request->watcher = nullptr;
  }
  if (request->reserved) {
    if (p_saved) {
      markRevisionSaved(id, request->revision);
      m_failedReplacements.remove(id);
    } else if (p_changed) {
      m_dirtyBuffers.insert(id);
      m_failedReplacements.insert(id);
    } else {
      if (request->dispatched && currentRevision(id) == request->revision)
        --m_revisions[id].m_revision;
      if (request->wasDirty)
        m_dirtyBuffers.insert(id);
    }
    // The reservation stays installed through every view's refresh. No stale
    // writer can register or push text until all split views have reloaded.
    try {
      emit contentReplacementStateChanged(id, false, p_changed, p_saved);
    } catch (...) {
      error = tr("An editor could not refresh after replacement.");
      errorCode = QStringLiteral("refresh_failed");
    }
    m_replacementReservations.remove(id);
    request->reserved = false;
    if (request->hadWriter)
      m_activeWriters.insert(id, std::move(request->writer));
    if (!p_changed && request->wasDirty && !m_replacementStopping)
      m_autoSaveTimer->start();
  }
  if (p_saved) {
    BufferEvent event;
    event.bufferId = id;
    bool hookFailed = false;
    try {
      HookContext context;
      m_hookMgr->doAction(HookNames::FileAfterSave, event.toVariantMap(), &context);
      hookFailed = context.hasFailed();
    } catch (...) {
      hookFailed = true;
    }
    if (hookFailed) {
      error = tr("The note was saved, but an after-save hook failed.");
      errorCode = QStringLiteral("after_hook_failed");
    }
    if (currentRevision(id) > request->revision || BufferCoreService::isModified(id))
      m_dirtyBuffers.insert(id);
  }
  if (request->privatelyOpened && request->buffer.isValid() && (!p_changed || p_saved))
    closePrivateTextBuffer(id);
  m_contentReplacements.remove(p_token);
  if (p_changed && !p_saved)
    error = tr("Replacement edits remain unsaved: %1").arg(error);
  request->maintenance.release();
  if (request->external) {
    NoteOperationResult result;
    result.notebookId = request->target.notebookId;
    result.nodeId = request->nodeUuid;
    result.relativePath = request->target.relativePath;
    result.committed = p_changed;
    result.saved = p_saved;
    result.fileSha256 = p_saved ? request->savedDigest : QByteArray();
    result.errorCode = errorCode;
    result.errorMessage = error.isEmpty() ? QString()
                                          : tr("The note operation did not complete cleanly; "
                                               "inspect its saved and committed status.");
    if (request->complete)
      request->complete(std::move(result));
  } else if (request->native) {
    if (request->nativeComplete)
      request->nativeComplete(p_saved, error);
  } else {
    emit searchReplacementFinished(p_token, request->target, id, p_changed ? request->count : 0,
                                   p_saved, error);
  }
}

void BufferService::setAutoSavePolicy(AutoSavePolicy p_policy) { m_autoSavePolicy = p_policy; }

void BufferService::forceAutoSave(const QString &p_bufferId) {
  auto it = m_bufferFlags.find(p_bufferId);
  if (it != m_bufferFlags.end())
    it.value() |= ForceAutoSave;
}

void BufferService::setSyncWorkQueueManager(SyncWorkQueueManager *p_queues) {
  Q_ASSERT(QThread::currentThread() == thread());
  m_syncWorkQueues = p_queues;
}

void BufferService::syncAutoSavePolicy(int p_configPolicy) {
  // Map EditorConfig::AutoSavePolicy (0=None, 1=AutoSave, 2=BackupFile)
  // to BufferService::AutoSavePolicy.
  AutoSavePolicy policy = AutoSavePolicy::AutoSave;
  if (p_configPolicy == 0) {
    policy = AutoSavePolicy::None;
  } else if (p_configPolicy == 2) {
    policy = AutoSavePolicy::BackupFile;
  }
  setAutoSavePolicy(policy);
}

// ============ Buffer Lifecycle (with hooks) ============

Buffer2 BufferService::openBuffer(const NodeIdentifier &p_nodeId,
                                  const FileOpenSettings &p_settings, VxCoreError *p_outErr) {
  NoteOpenTrace perf("buffer.open");
  const bool protectedCandidate =
      p_nodeId.relativePath.endsWith(QLatin1String(".vne"), Qt::CaseInsensitive);
  if (replacementAffectsNode(p_nodeId.notebookId, p_nodeId.relativePath, false) &&
      !(protectedCandidate && m_syncApplyBuffers.contains(p_nodeId.notebookId))) {
    if (p_outErr)
      *p_outErr = VXCORE_ERR_CANCELLED;
    return {};
  }
  VxCoreError openError = VXCORE_OK;
  if (!p_outErr) {
    p_outErr = &openError;
  }
  if (p_outErr) {
    *p_outErr = VXCORE_OK;
  }
  qDebug() << "BufferService::openBuffer notebook:" << p_nodeId.notebookId
           << "mode:" << static_cast<int>(p_settings.m_mode) << "readOnly:" << p_settings.m_readOnly
           << "lineNumber:" << p_settings.m_lineNumber;

  auto event = fileOpenEvent(p_nodeId, p_settings);
  // Dispatch only after the later opening/operation/maintenance/gate scopes unwind.
  // The UI owns password prompts and error presentation for every protected failure.
  const auto protectedOpenResult = qScopeGuard([&]() {
    if (protectedCandidate && *p_outErr != VXCORE_OK && *p_outErr != VXCORE_ERR_CANCELLED &&
        !m_protectedLocking) {
      emit protectedOpenRequested({event.notebookId, event.filePath}, p_settings);
    }
  });
  perf.checkpoint("before_open_hook_begin");
  if (m_hookMgr->doAction(HookNames::FileBeforeOpen, event)) {
    qDebug() << "BufferService::openBuffer cancelled by hook";
    perf.checkpoint("before_open_hook_cancelled");
    return Buffer2(); // Cancelled by plugin.
  }
  perf.checkpoint("before_open_hook_done");
  if (!m_syncApplyBuffers.isEmpty()) {
    QString notebookId = p_nodeId.notebookId;
    if (notebookId.isEmpty()) {
      char *resolvedNotebook = nullptr;
      char *relativePath = nullptr;
      vxcore_path_resolve(m_context, p_nodeId.relativePath.toUtf8().constData(), &resolvedNotebook,
                          &relativePath);
      notebookId = cstrToQString(resolvedNotebook);
      if (!notebookId.isEmpty()) {
        event.notebookId = notebookId;
        event.filePath = cstrToQString(relativePath);
      } else {
        vxcore_string_free(relativePath);
      }
    }
    if (m_syncApplyBuffers.contains(notebookId)) {
      *p_outErr = VXCORE_ERR_SYNC_IN_PROGRESS;
      return {};
    }
  }

  QString bufferId;
  if (protectedCandidate) {
    NoteOpenTrace protectedPerf("buffer.protected_open");
    if (m_protectedLocking) {
      if (p_outErr) {
        *p_outErr = VXCORE_ERR_ENCRYPTION_LOCKED;
      }
      return Buffer2();
    }
    NodeIdentifier actual = p_nodeId;
    if (actual.notebookId.isEmpty()) {
      char *notebookId = nullptr;
      char *relativePath = nullptr;
      const auto error = vxcore_path_resolve(m_context, actual.relativePath.toUtf8().constData(),
                                             &notebookId, &relativePath);
      if (error != VXCORE_OK) {
        if (p_outErr) {
          *p_outErr = error;
        }
        return Buffer2();
      }
      actual.notebookId = cstrToQString(notebookId);
      actual.relativePath = cstrToQString(relativePath);
    }
    actual.relativePath = QDir::cleanPath(actual.relativePath);
    event.notebookId = actual.notebookId;
    event.filePath = actual.relativePath;
    if (replacementAffectsNode(actual.notebookId, actual.relativePath, false)) {
      *p_outErr = VXCORE_ERR_SYNC_IN_PROGRESS;
      return {};
    }
    if (!m_protectedBuffers)
      m_protectedBuffers.reset(new ProtectedBuffers);
    // Reserve the path before the worker wait can reenter through queued opens,
    // close/rename hooks, or a sync apply request.
    const NodeIdentifier opening{actual.notebookId, protectedPathIdentity(getResolvedPath(
                                                        actual.notebookId, actual.relativePath))};
    m_protectedBuffers->opening.insert(opening);
    const auto openingGuard = qScopeGuard([&]() { m_protectedBuffers->opening.remove(opening); });
    if (!beginProtectedOperation()) {
      *p_outErr = VXCORE_ERR_ENCRYPTION_LOCKED;
      return {};
    }
    const auto operationGuard = qScopeGuard([&]() { endProtectedOperation(); });
    bool readOnly = p_settings.m_readOnly;
    bool notebookReadOnly = false;
    *p_outErr = vxcore_notebook_is_read_only(m_context, actual.notebookId.toUtf8().constData(),
                                             &notebookReadOnly);
    if (*p_outErr != VXCORE_OK)
      return {};
    readOnly = readOnly || notebookReadOnly;
    bool loaded = false;
    for (const auto &value : BufferCoreService::listBuffers()) {
      const auto info = value.toObject();
      const auto owner = info.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString();
      const auto path = info.value(QStringLiteral("filePath")).toString();
      if (protectedPathIdentity(getResolvedPath(owner, path)) != opening.relativePath)
        continue;
      loaded = loaded || info.value(QStringLiteral("contentLoaded")).toBool();
      readOnly = readOnly ||
                 (m_bufferFlags.value(info.value(QLatin1String(vxcore::kJsonKeyId)).toString()) &
                  ReadOnly);
    }
    protectedPerf.checkpoint("existing_buffers_done");
    QJsonObject protectionStatus;
    bool needsMigration = false;
    if (!readOnly && !loaded) {
      // Self-contained notes are reads, not notebook maintenance. Bound this probe
      // with the IO gate, then release it before either migration or the load gate.
      NotebookIoGate::ScopedTryLock gate(*m_ioGate, actual.notebookId, 50);
      if (!gate.isLocked()) {
        *p_outErr = VXCORE_ERR_SYNC_IN_PROGRESS;
        return {};
      }
      char *json = nullptr;
      *p_outErr = vxcore_encryption_get_status(m_context, actual.notebookId.toUtf8().constData(),
                                               actual.relativePath.toUtf8().constData(), &json);
      protectionStatus = json ? QJsonDocument::fromJson(QByteArray(json)).object() : QJsonObject();
      vxcore_string_free(json);
      if (*p_outErr != VXCORE_OK)
        return {};
      needsMigration = protectionStatus.value(QLatin1String(vxcore::kJsonKeyVersion)).toInt() == 1;
    }
    protectedPerf.checkpoint("protection_probe_done");
    SyncWorkQueueManager::MaintenanceLease maintenance;
    if (needsMigration) {
      if (m_syncWorkQueues) {
        maintenance = m_syncWorkQueues->tryAcquireMaintenance({actual.notebookId});
        if (!maintenance) {
          *p_outErr = VXCORE_ERR_SYNC_IN_PROGRESS;
          return {};
        }
        QEventLoop loop;
        QFutureWatcher<VxCoreError> watcher;
        connect(&watcher, &QFutureWatcher<VxCoreError>::finished, &loop, &QEventLoop::quit);
        watcher.setFuture(QtConcurrent::run([this, actual]() {
          NotebookIoGate::ScopedTryLock gate(*m_ioGate, actual.notebookId, 5000);
          if (!gate.isLocked())
            return VXCORE_ERR_SYNC_IN_PROGRESS;
          return vxcore_encryption_migrate_note(m_context, actual.notebookId.toUtf8().constData(),
                                                actual.relativePath.toUtf8().constData());
        }));
        if (!watcher.isFinished())
          loop.exec();
        watcher.waitForFinished();
        *p_outErr = watcher.result();
      } else {
        // Standalone consumers may read v2 without a coordinator, but must not
        // silently rewrite a legacy note without a maintenance reservation.
        *p_outErr = protectionStatus.value(QLatin1String(vxcore::kJsonKeyUnlocked)).toBool()
                        ? VXCORE_ERR_NOT_INITIALIZED
                        : VXCORE_ERR_ENCRYPTION_LOCKED;
        if (*p_outErr == VXCORE_ERR_NOT_INITIALIZED) {
          qWarning() << "Writable legacy protected open requires SyncWorkQueueManager";
        }
      }
    }
    protectedPerf.checkpoint("migration_done");
    if (*p_outErr == VXCORE_OK) {
      // Migration has completed and released the worker gate. Keep maintenance
      // until core load captures its new fingerprint, before any view is exposed.
      NotebookIoGate::ScopedTryLock gate(*m_ioGate, actual.notebookId, 50);
      protectedPerf.checkpoint("load_gate_done");
      if (!gate.isLocked()) {
        *p_outErr = VXCORE_ERR_SYNC_IN_PROGRESS;
      } else {
        bufferId = BufferCoreService::openBuffer(actual.notebookId, actual.relativePath, p_outErr);
        protectedPerf.checkpoint("core_open_done");
      }
    }
  } else {
    perf.checkpoint("core_open_begin");
    bufferId = BufferCoreService::openBuffer(p_nodeId.notebookId, p_nodeId.relativePath, p_outErr);
  }
  perf.checkpoint("core_open_done");

  if (bufferId.isEmpty()) {
    perf.checkpoint("open_failed");
    if (*p_outErr != VXCORE_ERR_ENCRYPTION_LOCKED)
      qWarning() << "BufferService::openBuffer failed with error:" << *p_outErr;
    return Buffer2(); // Failed to open.
  }

  // Resolve the buffer's read-only state ONCE, BEFORE firing FileAfterOpen.
  // ViewAreaController creates the ViewWindow2 synchronously inside that hook
  // and reads Buffer2::isReadOnly() to decide whether the editor is editable,
  // so resolving afterwards would hand out a writable editor for a read-only
  // buffer. The per-open override and the notebook's own read-only flag are
  // ORed here; from now on nothing else needs to know which one applied.
  //
  // vxcore dedups buffers by path, so re-opening an already-open file returns
  // the same id and the FIRST resolution wins: once read-only, the shared
  // buffer stays read-only until it is closed (fail-closed on purpose).
  const bool alreadyKnown = m_bufferFlags.contains(bufferId);
  if (!alreadyKnown) {
    resolveBufferFacts(bufferId, p_settings.m_readOnly, BufferCoreService::getBuffer(bufferId));
  } else if (p_settings.m_readOnly) {
    m_bufferFlags[bufferId] |= ReadOnly;
    if ((m_bufferFlags.value(bufferId) & Encrypted) != 0) {
      const auto state = m_protectedBuffers->buffers.value(bufferId);
      state->readOnly.store(true, std::memory_order_release);
    }
  }
  const bool encrypted = (m_bufferFlags.value(bufferId) & Encrypted) != 0;
  if (encrypted) {
    // A restored inactive handle was classified without loading. The explicit
    // core open above authenticated it; adopt that authenticated editor fact.
    if (alreadyKnown) {
      resolveBufferFacts(bufferId, p_settings.m_readOnly, BufferCoreService::getBuffer(bufferId));
    }
    const auto buffer = protectedHandle(bufferId);
    if (!buffer.m_protectedState->current.load(std::memory_order_acquire) ||
        buffer.m_protectedState->editorType.isEmpty()) {
      if (p_outErr) {
        *p_outErr = VXCORE_ERR_INVALID_STATE;
      }
      return Buffer2();
    }
  }
  if (encrypted && m_protectedLocking) {
    if (p_outErr) {
      *p_outErr = VXCORE_ERR_ENCRYPTION_LOCKED;
    }
    return Buffer2();
  }

  event.bufferId = bufferId;
  if (encrypted) {
    const auto buffer = protectedHandle(bufferId);
    event.notebookId = buffer.nodeId().notebookId;
    event.filePath = buffer.nodeId().relativePath;
  }
  perf.checkpoint("buffer_facts_done");
  qCInfo(lcPerfNoteOpen) << "[noteopen] span=" << NoteOpenTrace::currentContext().m_spanId
                         << "buffer=" << bufferId << "already_known=" << alreadyKnown;
  perf.checkpoint("after_open_hook_begin");
  m_hookMgr->doAction(HookNames::FileAfterOpen, event);
  perf.checkpoint("after_open_hook_done");

  qDebug() << "BufferService::openBuffer succeeded bufferId:" << bufferId;
  return encrypted ? protectedHandle(bufferId) : Buffer2(this, m_hookMgr, bufferId, p_nodeId);
}

Buffer2 BufferService::openBufferByNodeId(const QString &p_nodeId,
                                          const FileOpenSettings &p_settings) {
  // Step 1: Resolve UUID to notebookId + relativePath (NO buffer opened here).
  QString notebookId;
  QString relativePath;
  if (!BufferCoreService::resolveNodeId(p_nodeId, notebookId, relativePath)) {
    qDebug() << "BufferService::openBufferByNodeId: UUID not found:" << p_nodeId;
    return Buffer2();
  }

  // Step 2: Delegate to existing openBuffer() which fires FileBeforeOpen BEFORE
  // vxcore_buffer_open — preserving the hook-before-open contract.
  NodeIdentifier nodeId;
  nodeId.notebookId = notebookId;
  nodeId.relativePath = relativePath;
  return openBuffer(nodeId, p_settings);
}

Buffer2 BufferService::openVirtualBuffer(const QString &p_address) {
  qDebug() << "BufferService::openVirtualBuffer address:" << p_address;

  // Call vxcore to open (or dedup) the virtual buffer.
  QString bufferId = BufferCoreService::openVirtualBuffer(p_address);

  if (bufferId.isEmpty()) {
    qWarning() << "BufferService::openVirtualBuffer failed for" << p_address;
    return Buffer2();
  }

  // Track as virtual for auto-save skip.
  m_virtualBufferIds.insert(bufferId);

  // Construct NodeIdentifier with empty notebookId and address as path.
  NodeIdentifier nodeId;
  nodeId.notebookId = QString();
  nodeId.relativePath = p_address;

  // NO hooks fired — virtual buffers are not files.

  qDebug() << "BufferService::openVirtualBuffer succeeded bufferId:" << bufferId;
  return Buffer2(this, m_hookMgr, bufferId, nodeId);
}

BufferService::MemoryBufferState *
BufferService::memoryBufferState(const QString &p_bufferId) const {
  if (!m_memoryBuffers)
    return nullptr;
  const auto it = m_memoryBuffers->buffers.constFind(p_bufferId);
  return it == m_memoryBuffers->buffers.constEnd() ? nullptr : it.value().get();
}

Buffer2 BufferService::openMemoryBuffer(MemoryBufferSource p_source,
                                        const FileOpenSettings &p_settings, VxCoreError *p_outErr) {
  VxCoreError error = VXCORE_OK;
  const auto report = qScopeGuard([&]() {
    if (p_outErr)
      *p_outErr = error;
  });
  if (QThread::currentThread() != thread() || m_replacementStopping) {
    error = VXCORE_ERR_INVALID_STATE;
    return {};
  }
  if (p_source.finalizeSave && !p_source.save) {
    error = VXCORE_ERR_INVALID_PARAM;
    return {};
  }
  p_source.editorType = p_source.editorType.toLower();
  if (p_source.editorType == QLatin1String("widget")) {
    error = VXCORE_ERR_UNSUPPORTED;
    return {};
  }
  p_source.readOnly = p_source.readOnly || p_settings.m_readOnly;
  if (!p_source.resourceBasePath.isEmpty())
    p_source.resourceBasePath = QDir::cleanPath(p_source.resourceBasePath);
  if (!m_memoryBuffers)
    m_memoryBuffers = std::make_unique<MemoryBuffers>();
  const NodeIdentifier nodeId{QString(), p_source.address};
  const auto publish = [&](const QString &p_id) {
    auto event = fileOpenEvent(nodeId, p_settings);
    event.bufferId = p_id;
    event.readOnly = p_source.readOnly;
    m_hookMgr->doAction(HookNames::FileAfterOpen, event);
    return Buffer2(this, m_hookMgr, p_id, nodeId);
  };
  for (auto it = m_memoryBuffers->buffers.constBegin(); it != m_memoryBuffers->buffers.constEnd();
       ++it) {
    const auto &state = *it.value();
    if (state.address != p_source.address)
      continue;
    if (state.displayName != p_source.displayName || state.editorType != p_source.editorType ||
        state.resourceBasePath != p_source.resourceBasePath ||
        bool(state.finalizeSave) != bool(p_source.finalizeSave) ||
        isBufferReadOnly(it.key()) != p_source.readOnly) {
      error = VXCORE_ERR_ALREADY_EXISTS;
      return {};
    }
    const QString id = it.key(); // Publishing can mutate the map.
    return publish(id);
  }
  if (m_memoryBuffers->opening.contains(p_source.address)) {
    error = VXCORE_ERR_INVALID_STATE;
    return {};
  }
  const QString address = p_source.address;
  m_memoryBuffers->opening.insert(address);
  const auto opening = qScopeGuard([&]() { m_memoryBuffers->opening.remove(address); });
  // The core provider can outlive the buffer and be destroyed on a worker.
  // Remove the GUI callback before transferring that descriptor to vxcore.
  auto finalizeSave = std::exchange(p_source.finalizeSave, {});
  auto source = std::make_unique<MemoryBufferSource>(std::move(p_source));
  VxCoreBufferContentCallbacks callbacks{};
  callbacks.userdata = source.get();
  if (source->load) {
    callbacks.load = [](void *p_user, VxCoreBufferContentSink p_sink, void *p_sinkUser) {
      QByteArray content;
      const auto result = static_cast<MemoryBufferSource *>(p_user)->load(content);
      return result == VXCORE_OK
                 ? p_sink(p_sinkUser, content.constData(), static_cast<size_t>(content.size()))
                 : result;
    };
  }
  if (source->save) {
    callbacks.save = [](void *p_user, const void *p_data, size_t p_size) {
      if (p_size > static_cast<size_t>(std::numeric_limits<qsizetype>::max()))
        return VXCORE_ERR_OUT_OF_MEMORY;
      return static_cast<MemoryBufferSource *>(p_user)->save(
          QByteArrayView(static_cast<const char *>(p_data), static_cast<qsizetype>(p_size)));
    };
  }
  callbacks.destroy = [](void *p_user) { delete static_cast<MemoryBufferSource *>(p_user); };
  const QJsonObject options{
      {QLatin1String(vxcore::kJsonKeyDisplayName), source->displayName},
      {QLatin1String(vxcore::kJsonKeyEditorType), source->editorType},
      {QLatin1String(vxcore::kJsonKeyResourceBasePath), source->resourceBasePath},
      {QLatin1String(vxcore::kJsonKeyReadOnly), source->readOnly}};
  char *rawId = nullptr;
  error = vxcore_buffer_open_memory(
      m_context, address.toUtf8().constData(),
      QJsonDocument(options).toJson(QJsonDocument::Compact).constData(),
      source->content.constData(), source->content.size(), &callbacks, &rawId);
  if (error != VXCORE_OK)
    return {};
  source->content.clear(); // Core owns the initial bytes; do not retain a second copy.
  source.release();        // Ownership transfers only after the unique open succeeds.
  const QString id = cstrToQString(rawId);
  resolveBufferFacts(id, false, BufferCoreService::getBuffer(id));
  auto *state = memoryBufferState(id);
  state->finalizeSave = std::move(finalizeSave);
  auto event = fileOpenEvent(nodeId, p_settings);
  event.bufferId = id;
  event.readOnly = isBufferReadOnly(id);
  m_hookMgr->doAction(HookNames::FileAfterOpen, event);
  return Buffer2(this, m_hookMgr, id, nodeId);
}

bool BufferService::closeBuffer(const QString &p_bufferId) {
  if (isContentReplacementActive(p_bufferId) || m_syncApplyReservedBuffers.contains(p_bufferId))
    return false;
  if ((m_bufferFlags.value(p_bufferId) & Encrypted) != 0) {
    const auto buffer = protectedHandle(p_bufferId);
    if (!buffer.isValid()) {
      return false;
    }
    const auto state = buffer.m_protectedState;
    QMutexLocker lock(&state->mutex);
    if (state->operations != 0) {
      return false;
    }
    // Prevent a worker from acquiring a lease between the check and close.
    state->current.store(false, std::memory_order_release);
    if (!BufferCoreService::closeBuffer(p_bufferId)) {
      state->current.store(true, std::memory_order_release);
      return false;
    }
    lock.unlock();
    discardBufferState(p_bufferId);
    return true;
  }
  discardBufferState(p_bufferId);
  return BufferCoreService::closeBuffer(p_bufferId);
}

void BufferService::discardBufferState(const QString &p_bufferId) {
  if (isContentReplacementActive(p_bufferId) || m_syncApplyReservedBuffers.contains(p_bufferId))
    return;
  {
    QMutexLocker lock(&m_snapshotProvenance->mutex);
    m_snapshotProvenance->buffers.remove(p_bufferId);
  }
  if (m_noteLinkService)
    m_noteLinkService->forgetBuffer(p_bufferId);
  const auto tokens = m_snapshotProvenance->writers.keys();
  for (auto token : tokens) {
    if (m_snapshotProvenance->writers.value(token).bufferId == p_bufferId)
      revokeSnapshotWriter(token);
  }
  emit bufferPublicationChanged(p_bufferId);
  m_failedReplacements.remove(p_bufferId);
  // Clean up all per-buffer transient state.
  m_dirtyBuffers.remove(p_bufferId);
  m_activeWriters.remove(p_bufferId);
  m_saveFailureCounts.remove(p_bufferId);
  m_virtualBufferIds.remove(p_bufferId);
  m_bufferFlags.remove(p_bufferId);
  if (m_memoryBuffers) {
    const auto state = m_memoryBuffers->buffers.take(p_bufferId);
    if (state)
      state->current = false;
  }
  if (m_protectedBuffers) {
    const auto state = m_protectedBuffers->buffers.take(p_bufferId);
    if (state) {
      QMutexLocker lock(&state->mutex);
      state->current.store(false, std::memory_order_release);
    }
  }
  m_revisions.remove(p_bufferId);
  m_bufferEncodings.remove(p_bufferId);
  if (m_dirtyBuffers.isEmpty()) {
    m_autoSaveTimer->stop();
  }
}

bool BufferService::forgetBufferIfClosed(const QString &p_bufferId) {
  if (p_bufferId.isEmpty()) {
    return false;
  }
  // vxcore auto-closes a buffer once it is removed from its last workspace, so
  // the ordinary tab-close path never reaches closeBuffer() above. Ask vxcore
  // whether the buffer still exists (listBuffers, not getBuffer — the latter
  // logs a warning for an unknown id, which is the expected case here) and drop
  // the Qt-side state if it is gone. Without this every per-buffer map,
  // including the resolved read-only fact, would grow for the whole session.
  const QJsonArray buffers = BufferCoreService::listBuffers();
  for (const auto &v : buffers) {
    if (v.toObject().value(QStringLiteral("id")).toString() == p_bufferId) {
      return false; // Still open elsewhere.
    }
  }

  discardBufferState(p_bufferId);
  return true;
}

int BufferService::pruneClosedBuffers() {
  // Sweep for buffers vxcore closed without telling us. Closing a notebook
  // drops all of its buffers inside vxcore (CloseBuffersForNotebook), which
  // reaches neither closeBuffer() nor the per-tab forgetBufferIfClosed() hook.
  // vxcore has no buffer-closed event, so a sweep is the available mechanism.
  QSet<QString> live;
  const QJsonArray buffers = BufferCoreService::listBuffers();
  for (const auto &v : buffers) {
    const QString id = v.toObject().value(QStringLiteral("id")).toString();
    if (!id.isEmpty()) {
      live.insert(id);
    }
  }

  // Snapshot the existing resolved-facts roster: discardBufferState mutates it.
  const QList<QString> tracked = m_bufferFlags.keys();
  int dropped = 0;
  for (const QString &id : tracked) {
    if (!live.contains(id)) {
      discardBufferState(id);
      ++dropped;
    }
  }
  return dropped;
}

// ============ Per-Buffer Encoding ============

QString BufferService::bufferEncoding(const QString &p_bufferId) const {
  return m_bufferEncodings.value(p_bufferId, QStringLiteral("UTF-8"));
}

void BufferService::setBufferEncoding(const QString &p_bufferId, const QString &p_codecName) {
  if (isContentReplacementActive(p_bufferId))
    return;
  if (p_codecName.isEmpty()) {
    m_bufferEncodings.remove(p_bufferId);
  } else {
    m_bufferEncodings.insert(p_bufferId, p_codecName);
  }
}

QString BufferService::prepareTextForSave(const QString &p_bufferId, const QString &p_text) const {
  if (memoryBufferState(p_bufferId) || p_text.isEmpty() ||
      (!p_text.contains(QLatin1Char('\r')) && !p_text.contains(QLatin1Char('\n')))) {
    return p_text;
  }
  const auto ending = BufferCoreService::getLineEndingOverride(p_bufferId);
  if (ending == VXCORE_LINE_ENDING_UNSPECIFIED)
    return p_text;

  const bool crlf = ending == VXCORE_LINE_ENDING_CRLF;
  const QChar first = ending == VXCORE_LINE_ENDING_LF ? QLatin1Char('\n') : QLatin1Char('\r');
  using Size = decltype(p_text.size());
  const Size size = p_text.size();
  const QChar *source = p_text.constData();
  quint64 outputSize = static_cast<quint64>(size);
  bool changed = false;
  for (Size i = 0; i < size; ++i) {
    const QChar ch = source[i];
    if (ch != QLatin1Char('\r') && ch != QLatin1Char('\n'))
      continue;
    const bool pair = ch == QLatin1Char('\r') && i + 1 < size && source[i + 1] == QLatin1Char('\n');
    changed = changed || ch != first || pair != crlf;
    if (crlf && !pair)
      ++outputSize;
    else if (!crlf && pair)
      --outputSize;
    if (pair)
      ++i;
  }
  if (!changed)
    return p_text;
  if (outputSize > static_cast<quint64>(std::numeric_limits<Size>::max()))
    throw std::bad_alloc();

  QString result(static_cast<Size>(outputSize), Qt::Uninitialized);
  QChar *destination = result.data();
  for (Size i = 0; i < size; ++i) {
    const QChar ch = source[i];
    if (ch == QLatin1Char('\r') || ch == QLatin1Char('\n')) {
      if (ch == QLatin1Char('\r') && i + 1 < size && source[i + 1] == QLatin1Char('\n'))
        ++i;
      *destination++ = first;
      if (crlf)
        *destination++ = QLatin1Char('\n');
    } else {
      *destination++ = ch;
    }
  }
  return result;
}

QByteArray BufferService::encodeContent(const QString &p_bufferId, const QString &p_text) const {
  const QString text = prepareTextForSave(p_bufferId, p_text);
  // No encoding override: retain the UTF-8 fast path without a codec lookup.
  auto it = m_bufferEncodings.constFind(p_bufferId);
  if (it == m_bufferEncodings.constEnd()) {
    return text.toUtf8();
  }
  return resolveCodec(it.value())->fromUnicode(text);
}

QString BufferService::decodeContent(const QString &p_bufferId, const QByteArrayView &p_raw) const {
  NoteOpenTrace perf("buffer.decode_content", true);
  auto it = m_bufferEncodings.constFind(p_bufferId);
  perf.checkpoint("encoding_lookup_done");
  if (it == m_bufferEncodings.constEnd()) {
    return QString::fromUtf8(p_raw);
  }
  const auto *codec = resolveCodec(it.value());
  perf.checkpoint("codec_lookup_done");
  return codec->toUnicode(p_raw.data(), static_cast<int>(p_raw.size()));
}

// ============ Buffer Handle ============

Buffer2 BufferService::getBufferHandle(const QString &p_bufferId, bool p_forcedReadOnly) {
  if (p_bufferId.isEmpty()) {
    return Buffer2();
  }

  // Query vxcore for the buffer info to construct NodeIdentifier.
  QJsonObject bufJson = BufferCoreService::getBuffer(p_bufferId);
  if (bufJson.isEmpty()) {
    qWarning() << "BufferService::getBufferHandle: buffer not found for" << p_bufferId;
    return Buffer2();
  }

  NodeIdentifier nodeId;
  nodeId.notebookId = bufJson.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString();
  nodeId.relativePath = bufJson.value(QStringLiteral("filePath")).toString();

  // Adoption: a buffer restored from the session was created inside vxcore
  // before this service existed, so it never went through openBuffer. Resolve
  // its read-only state here — BEFORE the handle escapes — or the restored
  // ViewWindow2 would lose the notebook flag or saved per-buffer override.
  resolveBufferFacts(p_bufferId, p_forcedReadOnly, bufJson);

  return (m_bufferFlags.value(p_bufferId) & Encrypted) != 0
             ? protectedHandle(p_bufferId)
             : Buffer2(this, m_hookMgr, p_bufferId, nodeId);
}

void BufferService::resolveBufferFacts(const QString &p_bufferId, bool p_forcedReadOnly,
                                       const QJsonObject &p_bufferInfo) {
  trackPublication(p_bufferId,
                   p_bufferInfo.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString());
  if (p_bufferInfo.value(QLatin1String(vxcore::kJsonKeyIsMemoryBacked)).toBool()) {
    if (!m_memoryBuffers)
      m_memoryBuffers = std::make_unique<MemoryBuffers>();
    auto &state = m_memoryBuffers->buffers[p_bufferId];
    if (!state) {
      state = std::make_shared<MemoryBufferState>();
      state->address = p_bufferInfo.value(QStringLiteral("filePath")).toString();
      state->displayName =
          p_bufferInfo.value(QLatin1String(vxcore::kJsonKeyDisplayName)).toString();
      state->editorType = p_bufferInfo.value(QLatin1String(vxcore::kJsonKeyEditorType)).toString();
      state->resourceBasePath =
          p_bufferInfo.value(QLatin1String(vxcore::kJsonKeyResourceBasePath)).toString();
      state->canSave = p_bufferInfo.value(QLatin1String(vxcore::kJsonKeyCanSave)).toBool();
      state->canReload = p_bufferInfo.value(QLatin1String(vxcore::kJsonKeyCanReload)).toBool();
    }
    if (p_forcedReadOnly || p_bufferInfo.value(QLatin1String(vxcore::kJsonKeyReadOnly)).toBool())
      m_bufferFlags[p_bufferId] |= ReadOnly;
    else if (!m_bufferFlags.contains(p_bufferId))
      m_bufferFlags.insert(p_bufferId, 0);
    return;
  }
  auto it = m_bufferFlags.find(p_bufferId);
  if (it == m_bufferFlags.end()) {
    const bool readOnly = isNotebookReadOnlyForBuffer(p_bufferId, &p_bufferInfo);
    it = m_bufferFlags.insert(p_bufferId, readOnly ? ReadOnly : 0);
  }
  if (p_forcedReadOnly) {
    it.value() |= ReadOnly;
  }
  if (p_bufferInfo.value(QLatin1String(vxcore::kJsonKeyIsVirtual)).toBool())
    m_virtualBufferIds.insert(p_bufferId);
  if (!p_bufferInfo.value(QLatin1String(vxcore::kJsonKeyEncrypted)).toBool()) {
    return;
  }
  it.value() |= Encrypted;
  if (!m_protectedBuffers) {
    m_protectedBuffers.reset(new ProtectedBuffers);
  }
  m_saveQueue->prepareProtected();
  NodeIdentifier nodeId;
  nodeId.notebookId = p_bufferInfo.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString();
  nodeId.relativePath = p_bufferInfo.value(QStringLiteral("filePath")).toString();
  const QString editorType =
      p_bufferInfo.value(QLatin1String(vxcore::kJsonKeyEditorType)).toString();
  auto &state = m_protectedBuffers->buffers[p_bufferId];
  if (state) {
    QMutexLocker lock(&state->mutex);
    state->readOnly.store((it.value() & ReadOnly) != 0, std::memory_order_release);
    if (state->current.load(std::memory_order_acquire) && state->nodeId == nodeId &&
        state->editorType == editorType) {
      return;
    }
    // Identity/editor adoption is a generation change, never a mutation of
    // the identity already captured by workers.
    state->current.store(false, std::memory_order_release);
    if (state->operations != 0) {
      return;
    }
  }
  state = std::make_shared<ProtectedBufferState>();
  state->owner = this;
  state->bufferId = p_bufferId;
  state->generation = ++m_nextProtectedGeneration;
  state->locking = m_protectedLocking;
  state->readOnly.store((it.value() & ReadOnly) != 0, std::memory_order_release);
  state->nodeId = std::move(nodeId);
  state->editorType = editorType;
}

Buffer2 BufferService::protectedHandle(const QString &p_bufferId) const {
  if (!m_protectedBuffers) {
    return Buffer2();
  }
  const auto state = m_protectedBuffers->buffers.value(p_bufferId);
  if (!state) {
    return Buffer2();
  }
  Buffer2 buffer(const_cast<BufferService *>(this), m_hookMgr, p_bufferId, state->nodeId);
  buffer.m_protectedState = state;
  return buffer;
}

Buffer2 BufferService::findOpenProtectedBuffer(const NodeIdentifier &p_nodeId) const {
  if (m_protectedBuffers) {
    for (const auto &state : m_protectedBuffers->buffers) {
      if (state->nodeId == p_nodeId && !state->editorType.isEmpty() &&
          state->current.load(std::memory_order_acquire)) {
        return protectedHandle(state->bufferId);
      }
    }
  }
  return Buffer2();
}

std::shared_ptr<ProtectedBufferLease>
BufferService::acquireProtectedLease(const Buffer2 &p_buffer, bool p_durability,
                                     VxCoreError *p_outError) const {
  auto fail = [p_outError](VxCoreError p_error) {
    if (p_outError) {
      *p_outError = p_error;
    }
    return std::shared_ptr<ProtectedBufferLease>();
  };
  const auto &state = p_buffer.m_protectedState;
  if (p_buffer.m_bufferService != this || !state || state->owner != this) {
    return fail(VXCORE_ERR_INVALID_STATE);
  }
  try {
    auto lease = std::shared_ptr<ProtectedBufferLease>(new ProtectedBufferLease(state));
    QMutexLocker lock(&state->mutex);
    if (!state->current.load(std::memory_order_acquire)) {
      return fail(VXCORE_ERR_INVALID_STATE);
    }
    if (state->editorType.isEmpty() || (state->locking && !p_durability)) {
      return fail(VXCORE_ERR_ENCRYPTION_LOCKED);
    }
    if (p_durability && state->readOnly.load(std::memory_order_acquire)) {
      return fail(VXCORE_ERR_READ_ONLY);
    }
    ++state->operations;
    lease->m_acquired = true;
    if (p_outError) {
      *p_outError = VXCORE_OK;
    }
    return lease;
  } catch (const std::bad_alloc &) {
    return fail(VXCORE_ERR_OUT_OF_MEMORY);
  }
}

QList<Buffer2> BufferService::protectedBuffers() const {
  QList<Buffer2> buffers;
  if (m_protectedBuffers) {
    for (const auto &state : m_protectedBuffers->buffers) {
      const auto buffer = protectedHandle(state->bufferId);
      if (buffer.isValid()) {
        buffers.append(buffer);
      }
    }
  }
  return buffers;
}

bool BufferService::protectedBufferOperationsIdle(const QString &p_bufferId) const {
  if (!m_protectedBuffers) {
    return true;
  }
  const auto state = m_protectedBuffers->buffers.value(p_bufferId);
  if (!state) {
    return true;
  }
  QMutexLocker lock(&state->mutex);
  return state->operations == 0;
}

bool BufferService::protectedOperationsIdle() const {
  if (m_protectedOperations != 0) {
    return false;
  }
  if (m_protectedBuffers) {
    for (const auto &state : m_protectedBuffers->buffers) {
      QMutexLocker lock(&state->mutex);
      if (state->operations != 0) {
        return false;
      }
    }
  }
  return true;
}

bool BufferService::beginProtectedOperation() {
  Q_ASSERT(QThread::currentThread() == thread());
  if (m_protectedLocking) {
    return false;
  }
  ++m_protectedOperations;
  return true;
}

void BufferService::endProtectedOperation() {
  Q_ASSERT(QThread::currentThread() == thread());
  Q_ASSERT(m_protectedOperations != 0);
  --m_protectedOperations;
}

bool BufferService::beginProtectedLocking() {
  if (m_protectedLocking || m_protectedOperations != 0) {
    return false;
  }
  m_protectedLocking = true;
  if (m_protectedBuffers) {
    for (const auto &state : m_protectedBuffers->buffers) {
      QMutexLocker lock(&state->mutex);
      state->locking = true;
    }
  }
  emit protectedLockingChanged(true);
  return true;
}

void BufferService::cancelProtectedLocking() {
  if (!m_protectedLocking) {
    return;
  }
  if (m_protectedBuffers) {
    for (const auto &state : m_protectedBuffers->buffers) {
      QMutexLocker lock(&state->mutex);
      state->locking = false;
    }
  }
  m_protectedLocking = false;
  emit protectedLockingChanged(false);
}

VxCoreError
BufferService::withProtectedBuffer(const Buffer2 &p_buffer, bool p_durability,
                                   const std::function<VxCoreError()> &p_operation) const {
  VxCoreError error;
  auto lease = acquireProtectedLease(p_buffer, p_durability, &error);
  if (!lease) {
    return error;
  }
  const QString &notebookId = lease->m_state->nodeId.notebookId;
  if (QThread::currentThread() == thread()) {
    NotebookIoGate::ScopedTryLock gate(*m_ioGate, notebookId, 50);
    if (!gate.isLocked()) {
      return VXCORE_ERR_SYNC_IN_PROGRESS;
    }
    return lease->isCurrent() ? p_operation() : VXCORE_ERR_INVALID_STATE;
  }
  NotebookIoGate::ScopedLock gate(*m_ioGate, notebookId);
  return lease->isCurrent() ? p_operation() : VXCORE_ERR_INVALID_STATE;
}

VxCoreError BufferService::saveProtectedSnapshot(const Buffer2 &p_buffer, QByteArray p_content,
                                                 quint64 p_revision, int p_gateTimeoutMs) {
  struct Wipe {
    QByteArray &bytes;
    ~Wipe() {
      volatile char *data = bytes.data();
      for (int i = 0; i < bytes.size(); ++i)
        data[i] = 0;
    }
  } wipe{p_content};
  VxCoreError error;
  auto lease = acquireProtectedLease(p_buffer, true, &error);
  if (!lease)
    return error;
  if (QThread::currentThread() != thread())
    return VXCORE_ERR_INVALID_STATE;
  if (m_saveQueue->isProtectedBusy(p_buffer.m_bufferId))
    return VXCORE_ERR_INVALID_STATE;

  // The FIFO owns the raw snapshot and performs every filesystem write on its
  // worker. Wait for its actual result while allowing paint/queued completions.
  QEventLoop loop;
  struct Completion {
    VxCoreError error = VXCORE_ERR_INVALID_STATE;
    bool completed = false;
    QPointer<QEventLoop> loop;
  };
  auto completion = std::make_shared<Completion>();
  completion->loop = &loop;
  const auto finished = [completion](int result) {
    completion->error = static_cast<VxCoreError>(result);
    completion->completed = true;
    if (completion->loop)
      completion->loop->quit();
  };
  if (!m_saveQueue->enqueueProtected(*this, p_buffer.nodeId().notebookId, lease, QString(),
                                     p_revision, QString(), false, &p_content, finished,
                                     p_gateTimeoutMs)) {
    return VXCORE_ERR_INVALID_STATE;
  }
  p_buffer.m_protectedState->lastQueuedRevision = p_revision;
  if (!completion->completed)
    loop.exec(QEventLoop::ExcludeUserInputEvents);
  if (!completion->completed)
    return VXCORE_ERR_CANCELLED;
  return lease->isCurrent() ? completion->error : VXCORE_ERR_INVALID_STATE;
}

QByteArray BufferService::readResource(const Buffer2 &p_buffer, const QString &p_resourceUrl,
                                       VxCoreError *p_error) const {
  return BufferCoreService::readResource(p_buffer.m_bufferId, p_resourceUrl, p_error);
}

VxCoreError BufferService::exportResource(const Buffer2 &p_buffer, const QString &p_resourceUrl,
                                          const QString &p_destination) const {
  return BufferCoreService::exportResource(p_buffer.m_bufferId, p_resourceUrl, p_destination);
}

QJsonObject BufferService::getContent(const Buffer2 &p_buffer, VxCoreError *p_error) const {
  if (!p_buffer.isEncrypted() && ordinarySaveBusy(p_buffer.id())) {
    if (p_error)
      *p_error = VXCORE_ERR_INVALID_STATE;
    return {};
  }
  if (!p_buffer.isEncrypted()) {
    return BufferCoreService::getContent(p_buffer.m_bufferId, p_error);
  }
  QJsonObject result;
  const auto error = withProtectedBuffer(p_buffer, false, [&]() {
    VxCoreError status;
    result = BufferCoreService::getContent(p_buffer.m_bufferId, &status);
    return status;
  });
  if (p_error) {
    *p_error = error;
  }
  return result;
}

QByteArray BufferService::getContentRaw(const Buffer2 &p_buffer, VxCoreError *p_error) const {
  NoteOpenTrace perf("buffer.get_raw", true);
  if (!p_buffer.isEncrypted() && ordinarySaveBusy(p_buffer.id())) {
    if (p_error)
      *p_error = VXCORE_ERR_INVALID_STATE;
    return {};
  }
  perf.checkpoint("save_admission_done");
  if (!p_buffer.isEncrypted()) {
    return BufferCoreService::getContentRaw(p_buffer.m_bufferId, p_error);
  }
  QByteArray result;
  const auto error = withProtectedBuffer(p_buffer, false, [&]() {
    perf.checkpoint("protected_admission_done");
    VxCoreError status;
    result = BufferCoreService::getContentRaw(p_buffer.m_bufferId, &status);
    return status;
  });
  if (p_error) {
    *p_error = error;
  }
  return result;
}

QByteArrayView BufferService::peekContentRaw(const Buffer2 &p_buffer, VxCoreError *p_error) const {
  NoteOpenTrace perf("buffer.peek_raw", true);
  if (!p_buffer.isEncrypted() && ordinarySaveBusy(p_buffer.id())) {
    if (p_error)
      *p_error = VXCORE_ERR_INVALID_STATE;
    return {};
  }
  perf.checkpoint("save_admission_done");
  if (!p_buffer.isEncrypted()) {
    return BufferCoreService::peekContentRaw(p_buffer.m_bufferId, p_error);
  }
  QByteArrayView result;
  const auto error = withProtectedBuffer(p_buffer, false, [&]() {
    perf.checkpoint("protected_admission_done");
    // A borrowed view cannot outlive a concurrently mutating worker. Ordinary
    // callers keep their existing pointer path; protected callers retry when idle.
    if (m_saveQueue->isProtectedBusy(p_buffer.m_bufferId)) {
      return VXCORE_ERR_INVALID_STATE;
    }
    VxCoreError status;
    result = BufferCoreService::peekContentRaw(p_buffer.m_bufferId, &status);
    return status;
  });
  if (p_error) {
    *p_error = error;
  }
  return result;
}

bool BufferService::setContent(const Buffer2 &p_buffer, const QString &p_contentJson) {
  if (isContentReplacementActive(p_buffer.id()) || ordinarySaveBusy(p_buffer.id()))
    return false;
  if (p_buffer.isMemoryBacked()) {
    if (isBufferReadOnly(p_buffer.id()) ||
        !BufferCoreService::setContent(p_buffer.id(), p_contentJson))
      return false;
    invalidatePublication(p_buffer.id());
    markDirty(p_buffer.id());
    emit bufferModifiedChanged(p_buffer.id());
    return true;
  }
  if (!p_buffer.isEncrypted()) {
    const bool ok = BufferCoreService::setContent(p_buffer.m_bufferId, p_contentJson);
    if (ok)
      invalidatePublication(p_buffer.id());
    return ok;
  }
  if (p_buffer.m_protectedState->readOnly.load(std::memory_order_acquire)) {
    return false;
  }
  return withProtectedBuffer(p_buffer, false, [&]() {
           return BufferCoreService::setContent(p_buffer.m_bufferId, p_contentJson)
                      ? VXCORE_OK
                      : VXCORE_ERR_INVALID_STATE;
         }) == VXCORE_OK;
}

bool BufferService::setContentRaw(const QString &p_bufferId, const QByteArray &p_data) {
  if (QThread::currentThread() == thread() &&
      (isContentReplacementActive(p_bufferId) || ordinarySaveBusy(p_bufferId)))
    return false;
  if (QThread::currentThread() == thread() && memoryBufferState(p_bufferId)) {
    if (!syncMemoryContent(p_bufferId, p_data))
      return false;
    invalidatePublication(p_bufferId);
    markDirty(p_bufferId);
    emit bufferContentSynced(p_bufferId);
    emit bufferModifiedChanged(p_bufferId);
    return true;
  }
  const bool ok = BufferCoreService::setContentRaw(p_bufferId, p_data);
  if (ok)
    invalidatePublication(p_bufferId);
  return ok;
}

bool BufferService::setContentRaw(const Buffer2 &p_buffer, const QByteArray &p_data) {
  if (isContentReplacementActive(p_buffer.id()) || ordinarySaveBusy(p_buffer.id()))
    return false;
  if (p_buffer.isMemoryBacked())
    return setContentRaw(p_buffer.id(), p_data);
  if (!p_buffer.isEncrypted()) {
    return setContentRaw(p_buffer.m_bufferId, p_data);
  }
  if (p_buffer.m_protectedState->readOnly.load(std::memory_order_acquire)) {
    return false;
  }
  return withProtectedBuffer(p_buffer, false, [&]() {
           VxCoreError error;
           BufferCoreService::setContentRaw(p_buffer.m_bufferId, p_data, &error);
           return error;
         }) == VXCORE_OK;
}

QString BufferService::insertAsset(const Buffer2 &p_buffer, const QString &p_sourcePath) {
  if (p_buffer.isReadOnly()) {
    return QString();
  }
  return BufferCoreService::insertAsset(p_buffer.m_bufferId, p_sourcePath);
}

QString BufferService::insertAssetRaw(const Buffer2 &p_buffer, const QString &p_assetName,
                                      const QByteArray &p_data) {
  const auto buffer = getBufferHandle(p_buffer.m_bufferId);
  if (!buffer.isValid() || buffer.isReadOnly()) {
    return QString();
  }
  const auto nodeId = buffer.nodeId();
  NotebookIoGate::ScopedTryLock lock(*m_ioGate, nodeId.notebookId, 0);
  if (!lock.isLocked()) {
    qWarning() << "insertAssetRaw: notebook is busy";
    return QString();
  }
  return BufferCoreService::insertAssetRaw(buffer.id(), p_assetName, p_data);
}

bool BufferService::deleteAsset(const Buffer2 &p_buffer, const QString &p_relativePath,
                                const std::function<bool()> &p_check) {
  const auto buffer = getBufferHandle(p_buffer.m_bufferId);
  if (!buffer.isValid() || buffer.isReadOnly()) {
    return false;
  }
  const auto nodeId = buffer.nodeId();
  NotebookIoGate::ScopedTryLock lock(*m_ioGate, nodeId.notebookId, 0);
  if (!lock.isLocked()) {
    qWarning() << "deleteAsset: notebook is busy";
    return false;
  }
  return (!p_check || p_check()) && BufferCoreService::deleteAsset(buffer.id(), p_relativePath);
}

QJsonArray BufferService::listAttachments(const Buffer2 &p_buffer) const {
  return BufferCoreService::listAttachments(p_buffer.m_bufferId);
}

bool BufferService::checkExternalChanges(const Buffer2 &p_buffer) {
  if (isContentReplacementActive(p_buffer.id()) ||
      m_syncApplyReservedBuffers.contains(p_buffer.id()))
    return false;
  if (!p_buffer.isEncrypted()) {
    return BufferCoreService::checkExternalChanges(p_buffer.m_bufferId);
  }
  return withProtectedBuffer(p_buffer, false, [&]() {
           return BufferCoreService::checkExternalChanges(p_buffer.m_bufferId) ? VXCORE_OK
                                                                               : VXCORE_ERR_IO;
         }) == VXCORE_OK;
}

// ============ Pass-through methods ============

bool BufferService::isNotebookBundled(const QString &p_notebookId) const {
  if (p_notebookId.isEmpty()) {
    return false;
  }
  char *json = nullptr;
  VxCoreError err = vxcore_notebook_get_config(m_context, p_notebookId.toUtf8().constData(), &json);
  if (err != VXCORE_OK) {
    return false;
  }
  QJsonObject config = parseJsonObjectFromCStr(json);
  return config.value(QLatin1String(vxcore::kJsonKeyType))
             .toString()
             .compare(QStringLiteral("bundled"), Qt::CaseInsensitive) == 0;
}

QJsonObject BufferService::getBuffer(const QString &p_bufferId) const {
  return BufferCoreService::getBuffer(p_bufferId);
}

bool BufferService::isVirtualBuffer(const QString &p_bufferId) const {
  return m_virtualBufferIds.contains(p_bufferId) || memoryBufferState(p_bufferId);
}

QJsonArray BufferService::listBuffers() const { return BufferCoreService::listBuffers(); }

bool BufferService::isBufferReadOnly(const QString &p_bufferId) const {
  // Resolved at open or restored-handle adoption; subsequent queries are lookups.
  return (m_bufferFlags.value(p_bufferId) & (ReadOnly | Converting)) != 0;
}

// ============ BufferCoreService wrappers ============

void BufferService::trackPublication(const QString &p_bufferId, const QString &p_notebookId) {
  QMutexLocker lock(&m_snapshotProvenance->mutex);
  if (m_snapshotProvenance->buffers.contains(p_bufferId))
    return;
  SnapshotProvenance::Record record;
  record.notebookId = p_notebookId;
  record.publication.live = true;
  record.publication.bufferEpoch = ++m_snapshotProvenance->nextEpoch;
  record.publication.coreRevision = BufferCoreService::getRevision(p_bufferId);
  record.publication.chainStartRevision = record.publication.coreRevision;
  m_snapshotProvenance->buffers.insert(p_bufferId, record);
}

bool BufferService::ordinarySaveBusy(const QString &p_bufferId) const {
  return m_saveQueue && m_saveQueue->ordinaryState(p_bufferId).busy;
}

BufferPublication BufferService::snapshotPublication(const QString &p_bufferId,
                                                     quint64 p_writerToken) const {
  const auto pending = m_saveQueue->ordinaryState(p_bufferId);
  QMutexLocker lock(&m_snapshotProvenance->mutex);
  auto it = m_snapshotProvenance->buffers.find(p_bufferId);
  if (it == m_snapshotProvenance->buffers.end())
    return {};
  // GUI callers cannot admit another job during this non-callback turn. While
  // busy, even getRevision must avoid the mutex-less backend buffer entirely.
  if (!pending.busy) {
    const int actual = BufferCoreService::getRevision(p_bufferId);
    if (actual != it->publication.coreRevision) {
      auto &fact = it->publication;
      fact.coreRevision = actual;
      fact.chainStartRevision = actual;
      fact.writerToken = 0;
      fact.editorRevision = 0;
      fact.durable = false;
    }
  }
  auto result = it->publication;
  result.busy = pending.busy;
  result.foreignPending = pending.replacement;
  for (const auto &snapshot : pending.snapshots) {
    if (p_writerToken != 0 && snapshot.writerToken == p_writerToken &&
        snapshot.bufferEpoch == result.bufferEpoch)
      result.ownPending = true;
    else
      result.foreignPending = true;
  }
  return result;
}

int BufferService::getRevision(const QString &p_bufferId) const {
  return snapshotPublication(p_bufferId).coreRevision;
}

quint64 BufferService::registerSnapshotWriter(const QString &p_bufferId, QObject *p_owner,
                                              quintptr p_writerKey,
                                              std::function<int()> p_knownBaseRevision) {
  if (QThread::currentThread() != thread() || !p_owner || !p_knownBaseRevision ||
      !snapshotPublication(p_bufferId).live)
    return 0;
  // One descriptor per binding/key. QObject address reuse never reuses a token.
  const auto tokens = m_snapshotProvenance->writers.keys();
  for (auto token : tokens) {
    const auto &writer = m_snapshotProvenance->writers[token];
    if (writer.bufferId == p_bufferId && writer.key == p_writerKey)
      revokeSnapshotWriter(token);
  }
  const quint64 token = ++m_snapshotProvenance->nextWriter;
  SnapshotProvenance::Writer writer;
  writer.bufferId = p_bufferId;
  writer.key = p_writerKey;
  writer.owner = p_owner;
  writer.baseRevision = std::move(p_knownBaseRevision);
  writer.destroyed = connect(p_owner, &QObject::destroyed, asQObject(),
                             [this, token]() { revokeSnapshotWriter(token); });
  m_snapshotProvenance->writers.insert(token, std::move(writer));
  return token;
}

void BufferService::revokeSnapshotWriter(quint64 p_token) {
  const auto it = m_snapshotProvenance->writers.find(p_token);
  if (it == m_snapshotProvenance->writers.end())
    return;
  const auto id = it->bufferId;
  disconnect(it->destroyed);
  m_snapshotProvenance->writers.erase(it);
  emit bufferPublicationChanged(id);
}

void BufferService::invalidatePublication(const QString &p_bufferId) {
  const int revision = BufferCoreService::getRevision(p_bufferId);
  {
    QMutexLocker lock(&m_snapshotProvenance->mutex);
    auto it = m_snapshotProvenance->buffers.find(p_bufferId);
    if (it == m_snapshotProvenance->buffers.end())
      return;
    auto &fact = it->publication;
    fact.writerToken = 0;
    fact.editorRevision = 0;
    fact.coreRevision = revision;
    fact.chainStartRevision = revision;
    fact.durable = false;
  }
  if (QThread::currentThread() == thread())
    emit bufferPublicationChanged(p_bufferId);
}

bool BufferService::admitSnapshot(const QString &p_bufferId, const BufferSnapshotContext &p_context,
                                  int p_actualRevision) {
  QMutexLocker lock(&m_snapshotProvenance->mutex);
  auto it = m_snapshotProvenance->buffers.find(p_bufferId);
  if (it == m_snapshotProvenance->buffers.end() ||
      it->publication.bufferEpoch != p_context.bufferEpoch)
    return false;
  auto &fact = it->publication;
  if (fact.coreRevision != p_actualRevision) {
    fact.coreRevision = p_actualRevision;
    fact.chainStartRevision = p_actualRevision;
    fact.writerToken = 0;
    fact.editorRevision = 0;
    fact.durable = false;
  }
  if (p_context.writerToken == 0)
    return true;
  if (fact.writerToken == p_context.writerToken && p_context.editorRevision < fact.editorRevision)
    return false;
  return p_context.expectedBaseRevision == p_actualRevision ||
         (fact.writerToken == p_context.writerToken &&
          fact.chainStartRevision <= p_context.expectedBaseRevision &&
          p_context.expectedBaseRevision < p_actualRevision &&
          p_context.editorRevision > fact.editorRevision);
}

void BufferService::publishSnapshot(const QString &p_bufferId,
                                    const BufferSnapshotContext &p_context, int p_beforeRevision,
                                    int p_afterRevision, bool p_saved) {
  QMutexLocker lock(&m_snapshotProvenance->mutex);
  auto it = m_snapshotProvenance->buffers.find(p_bufferId);
  if (it == m_snapshotProvenance->buffers.end() ||
      it->publication.bufferEpoch != p_context.bufferEpoch)
    return; // Closing/pruning retires the epoch; workers never insert records.
  auto &fact = it->publication;
  const bool continuation = p_context.writerToken != 0 &&
                            fact.writerToken == p_context.writerToken &&
                            fact.coreRevision == p_beforeRevision;
  if (!continuation)
    fact.chainStartRevision = p_beforeRevision;
  fact.coreRevision = p_afterRevision;
  fact.writerToken = p_context.writerToken;
  fact.editorRevision = p_context.editorRevision;
  fact.durable = p_saved;
}

bool BufferService::captureSnapshotBindings(const QString &p_bufferId, const QByteArray *p_bytes,
                                            const QString *p_text, BufferSnapshotContext &p_context,
                                            QString *p_error) {
  if (!m_noteLinkService || QThread::currentThread() != thread()) {
    if (p_error)
      *p_error = tr("The note link service is unavailable.");
    return false;
  }
  const auto text = p_text ? *p_text : decodeContent(p_bufferId, *p_bytes);
  p_context.noteLinkBindings = m_noteLinkService->draftBindings(getBufferHandle(p_bufferId), text,
                                                                p_error, p_text != nullptr);
  p_context.noteLinkBindingsCaptured = !p_context.noteLinkBindings.isEmpty();
  return p_context.noteLinkBindingsCaptured;
}

PreparedBufferSnapshot BufferService::prepareSnapshot(const QString &p_bufferId,
                                                      const QByteArray &p_data,
                                                      const QString *p_text,
                                                      const BufferSnapshotContext &p_context) {
  PreparedBufferSnapshot operation;
  if (QThread::currentThread() != thread() || !m_noteLinkService || isBufferReadOnly(p_bufferId)) {
    operation.failure.error = tr("The note is not available for a prepared save.");
    operation.failure.errorCode = VXCORE_ERR_INVALID_STATE;
    return operation;
  }
  const int before = BufferCoreService::getRevision(p_bufferId);
  operation.failure.coreRevision = before;
  if (!admitSnapshot(p_bufferId, p_context, before)) {
    operation.failure.error = tr("The editor snapshot is stale. Reload before saving.");
    operation.failure.errorCode = VXCORE_ERR_FILE_CHANGED_OUTSIDE;
    return operation;
  }
  const auto buffer = getBufferHandle(p_bufferId);
  const auto text = p_text ? *p_text : decodeContent(p_bufferId, p_data);
  QString error;
  if (!p_context.noteLinkBindingsCaptured) {
    operation.failure.error = tr("The queued snapshot has no captured link identities.");
    operation.failure.errorCode = VXCORE_ERR_INVALID_STATE;
    return operation;
  }
  const auto &draft = p_context.noteLinkBindings;
  const auto expected = m_noteLinkService->persistedBindings(buffer, &error);
  if (!error.isEmpty()) {
    operation.failure.error = error;
    operation.failure.errorCode = VXCORE_ERR_FILE_CHANGED_OUTSIDE;
    return operation;
  }
  VxCoreError prepareError = VXCORE_OK;
  auto *handle = BufferCoreService::prepareNoteLinkSave(p_bufferId, p_data, text.toUtf8(), draft,
                                                        expected, &prepareError);
  if (!handle) {
    operation.failure.errorCode = prepareError;
    operation.failure.error = QString::fromUtf8(vxcore_error_message(prepareError));
    return operation;
  }
  const std::shared_ptr<std::remove_pointer_t<VxCoreBufferSaveHandle>> owner(
      handle, vxcore_buffer_save_free);
  operation.execute = [owner]() {
    BufferSnapshotResult result;
    const auto error = vxcore_buffer_execute_save(owner.get());
    bool installed = false;
    bool bodyDurable = false;
    bool metadataDurable = false;
    const auto status =
        vxcore_buffer_save_status(owner.get(), &installed, &bodyDurable, &metadataDurable);
    result.installed = installed;
    result.saved = error == VXCORE_OK && status == VXCORE_OK && bodyDurable && metadataDurable;
    result.errorCode = error != VXCORE_OK ? error : status;
    if (!result.saved)
      result.error =
          QString::fromUtf8(vxcore_error_message(static_cast<VxCoreError>(result.errorCode)));
    return result;
  };
  operation.complete = [this, owner, p_bufferId, p_context, before](BufferSnapshotResult result) {
    const auto current = snapshotPublication(p_bufferId);
    if (!current.live || current.bufferEpoch != p_context.bufferEpoch) {
      result.saved = false;
      result.errorCode = VXCORE_ERR_INVALID_STATE;
      result.error = tr("The buffer binding was retired before save completion.");
      return result;
    }
    const auto error = BufferCoreService::completePreparedSave(p_bufferId, owner.get());
    bool installed = false;
    bool bodyDurable = false;
    bool metadataDurable = false;
    const auto status =
        vxcore_buffer_save_status(owner.get(), &installed, &bodyDurable, &metadataDurable);
    result.installed = installed;
    result.saved = error == VXCORE_OK && status == VXCORE_OK && bodyDurable && metadataDurable;
    result.errorCode = error != VXCORE_OK ? error : status;
    result.error =
        result.saved
            ? QString()
            : QString::fromUtf8(vxcore_error_message(static_cast<VxCoreError>(result.errorCode)));
    result.coreRevision = BufferCoreService::getRevision(p_bufferId);
    if (result.installed)
      publishSnapshot(p_bufferId, p_context, before, result.coreRevision, result.saved);
    if (result.saved && m_noteLinkService)
      m_noteLinkService->didSave(getBufferHandle(p_bufferId));
    return result;
  };
  return operation;
}

BufferSnapshotResult BufferService::saveSnapshot(const QString &p_bufferId,
                                                 const QByteArray &p_data,
                                                 const BufferSnapshotContext &p_context) {
  BufferSnapshotResult result;
  // This operation is exclusively the ordinary queue worker's core path.
  if (QThread::currentThread() == thread()) {
    result.error = tr("Snapshot persistence requires the save worker.");
    return result;
  }
  {
    QMutexLocker lock(&m_snapshotProvenance->mutex);
    const auto it = m_snapshotProvenance->buffers.constFind(p_bufferId);
    if (it == m_snapshotProvenance->buffers.constEnd() ||
        it->publication.bufferEpoch != p_context.bufferEpoch) {
      result.error = tr("The buffer binding was retired.");
      return result;
    }
  }
  const int before = BufferCoreService::getRevision(p_bufferId);
  result.coreRevision = before;
  if (!admitSnapshot(p_bufferId, p_context, before)) {
    result.error = tr("The editor snapshot is stale. Reload before saving.");
    return result;
  }
  try {
    VxCoreError error = VXCORE_ERR_INVALID_STATE;
    result.installed = BufferCoreService::setContentRaw(p_bufferId, p_data, &error);
    if (result.installed) {
      {
        QMutexLocker lock(&m_snapshotProvenance->mutex);
        auto it = m_snapshotProvenance->buffers.find(p_bufferId);
        if (it != m_snapshotProvenance->buffers.end())
          it->workerSaveError = VXCORE_ERR_INVALID_STATE;
      }
      result.saved = saveBuffer(p_bufferId); // Worker overload stays qualified/core-only.
      QMutexLocker lock(&m_snapshotProvenance->mutex);
      const auto it = m_snapshotProvenance->buffers.constFind(p_bufferId);
      error = it == m_snapshotProvenance->buffers.constEnd() ? VXCORE_ERR_INVALID_STATE
                                                             : it->workerSaveError;
    }
    result.errorCode = int(error);
    if (!result.saved)
      result.error = QString::fromUtf8(vxcore_error_message(error));
  } catch (const std::exception &error) {
    result.error = QString::fromUtf8(error.what());
  } catch (...) {
    result.error = tr("Saving the buffer failed.");
  }
  result.coreRevision = BufferCoreService::getRevision(p_bufferId);
  if (result.installed)
    publishSnapshot(p_bufferId, p_context, before, result.coreRevision, result.saved);
  return result;
}

bool BufferService::captureWriterSnapshot(const QString &p_bufferId, QString *p_content,
                                          BufferSnapshotContext *p_context) {
  const auto writer = m_activeWriters.value(p_bufferId);
  if (!writer.callback)
    return false;
  const auto publication = snapshotPublication(p_bufferId);
  if (!publication.live)
    return false;
  BufferSnapshotContext context;
  context.bufferEpoch = publication.bufferEpoch;
  context.editorRevision = currentRevision(p_bufferId);
  SnapshotProvenance::Writer descriptor;
  for (auto it = m_snapshotProvenance->writers.constBegin();
       it != m_snapshotProvenance->writers.constEnd(); ++it) {
    if (it->bufferId == p_bufferId && it->key == writer.key && it->owner) {
      context.writerToken = it.key();
      descriptor = *it;
      break;
    }
  }
  QString error;
  if (!writer.fetch(p_content, &error)) {
    emit saveError(p_bufferId, error);
    emit bufferPublicationChanged(p_bufferId);
    return false;
  }
  if (context.writerToken) {
    if (!descriptor.owner || !m_snapshotProvenance->writers.contains(context.writerToken))
      return false;
    try {
      context.expectedBaseRevision = descriptor.baseRevision();
    } catch (...) {
      return false;
    }
  }
  const auto now = snapshotPublication(p_bufferId, context.writerToken);
  if (!now.live || now.bufferEpoch != context.bufferEpoch ||
      currentRevision(p_bufferId) != context.editorRevision ||
      m_activeWriters.value(p_bufferId).key != writer.key || !isWriterReady(p_bufferId) ||
      (context.writerToken && now.foreignPending))
    return false;
  if (context.writerToken && context.expectedBaseRevision != now.coreRevision &&
      !(now.writerToken == context.writerToken &&
        now.chainStartRevision <= context.expectedBaseRevision &&
        context.expectedBaseRevision < now.coreRevision &&
        context.editorRevision > now.editorRevision)) {
    emit saveError(p_bufferId, tr("The editor snapshot is stale. Reload before saving."));
    emit bufferPublicationChanged(p_bufferId);
    return false;
  }
  *p_context = context;
  return true;
}

bool BufferService::installWriterSnapshot(const QString &p_bufferId, const QByteArray &p_content,
                                          const BufferSnapshotContext &p_context, bool p_memory) {
  if (ordinarySaveBusy(p_bufferId))
    return false;
  const int before = BufferCoreService::getRevision(p_bufferId);
  if (!admitSnapshot(p_bufferId, p_context, before))
    return false;
  const auto previous = snapshotPublication(p_bufferId);
  const bool installed = p_memory ? syncMemoryContent(p_bufferId, p_content)
                                  : BufferCoreService::setContentRaw(p_bufferId, p_content);
  if (installed) {
    const int after = BufferCoreService::getRevision(p_bufferId);
    const bool unchangedDurable = p_memory && before == after && previous.durable &&
                                  previous.writerToken == p_context.writerToken &&
                                  previous.editorRevision == p_context.editorRevision;
    publishSnapshot(p_bufferId, p_context, before, after, unchangedDurable);
    emit bufferPublicationChanged(p_bufferId);
  }
  return installed;
}

bool BufferService::syncMemoryContent(const QString &p_bufferId, const QByteArray &p_content) {
  if (QThread::currentThread() != thread() || isBufferReadOnly(p_bufferId))
    return false;
  VxCoreError error;
  const auto old = BufferCoreService::peekContentRaw(p_bufferId, &error);
  if (error != VXCORE_OK)
    return false;
  if (old == QByteArrayView(p_content))
    return true;
  return BufferCoreService::setContentRaw(p_bufferId, p_content);
}

std::shared_ptr<BufferService::MemorySave>
BufferService::enqueueMemorySave(const QString &p_bufferId, bool p_autoSave, VxCoreError *p_error) {
  *p_error = VXCORE_ERR_INVALID_STATE;
  if (QThread::currentThread() != thread() || !memoryBufferState(p_bufferId))
    return {};
  const auto state = m_memoryBuffers->buffers.value(p_bufferId);
  if (!state->canSave || isBufferReadOnly(p_bufferId)) {
    *p_error = isBufferReadOnly(p_bufferId) ? VXCORE_ERR_READ_ONLY : VXCORE_ERR_UNSUPPORTED;
    return {};
  }
  const int coreRevision = BufferCoreService::getRevision(p_bufferId);
  const quint64 revision = currentRevision(p_bufferId);
  const auto origin = snapshotPublication(p_bufferId);
  if (origin.writerToken != 0 && origin.editorRevision != revision)
    return {}; // A signal during the pull exposed a newer, not-yet-installed edit.
  // A staged destination has only one pending snapshot. Its next worker must
  // wait for GUI finalization, not merely for the previous worker to return.
  // A newer draft stays dirty and the normal autosave timer captures it later.
  if (state->lastSave && !state->lastSave->done &&
      (state->finalizeSave ||
       (state->lastSave->coreRevision == coreRevision && state->lastSave->revision == revision))) {
    *p_error = VXCORE_OK;
    return state->lastSave;
  }
  auto save = std::make_shared<MemorySave>();
  *p_error = vxcore_buffer_prepare_save(m_context, p_bufferId.toUtf8().constData(), &save->handle);
  if (*p_error != VXCORE_OK)
    return {};
  save->revision = revision;
  save->coreRevision = coreRevision;
  save->origin.bufferEpoch = origin.bufferEpoch;
  save->origin.writerToken = origin.writerToken;
  save->origin.editorRevision = origin.editorRevision;
  save->origin.expectedBaseRevision = coreRevision;
  const bool accepted = m_saveQueue->enqueueContent(
      p_bufferId, [save]() { return int(vxcore_buffer_execute_save(save->handle)); },
      [this, state, save, p_bufferId, p_autoSave](int p_result) {
        QPointer<QObject> alive(asQObject());
        bool current = state->current && memoryBufferState(p_bufferId) == state.get();
        save->result = static_cast<VxCoreError>(p_result);
        if (current && save->result == VXCORE_OK && state->finalizeSave) {
          // Keep this save pending (including staging exclusion) while
          // committing outside vxcore. Copy before invoking: notifications may
          // retire the source or destroy the service and its callback owner.
          try {
            const auto finalizeSave = state->finalizeSave;
            save->result = finalizeSave();
          } catch (const std::bad_alloc &) {
            save->result = VXCORE_ERR_OUT_OF_MEMORY;
          } catch (...) {
            save->result = VXCORE_ERR_UNKNOWN;
          }
          current = alive && state->current && memoryBufferState(p_bufferId) == state.get();
        }
        if (!current) {
          save->result = VXCORE_ERR_INVALID_STATE;
        } else if (p_result != VXCORE_OK || save->result == VXCORE_OK) {
          // Worker failures still need core completion. A successfully staged
          // snapshot whose finalization failed must NOT be acknowledged as saved.
          const auto result =
              vxcore_buffer_complete_save(m_context, p_bufferId.toUtf8().constData(), save->handle);
          if (result != VXCORE_OK)
            save->result = result;
        }
        if (current && save->result == VXCORE_OK) {
          const int observed = BufferCoreService::getRevision(p_bufferId);
          const auto origin = snapshotPublication(p_bufferId);
          // Memory CompleteSave can have zero revision delta. It cannot stamp
          // an older callback onto newer source (including a zero-delta edit).
          if (observed == save->coreRevision && origin.bufferEpoch == save->origin.bufferEpoch &&
              origin.writerToken == save->origin.writerToken &&
              origin.editorRevision <= save->origin.editorRevision) {
            publishSnapshot(p_bufferId, save->origin, save->coreRevision, observed, true);
          }
        }
        --state->pending;
        // Retain only the small completion record, not a second document body
        // until the next save or close. Execution has returned before delivery.
        vxcore_buffer_save_free(save->handle);
        save->handle = nullptr;
        save->done = true;
        if (save->waiter)
          save->waiter->quit();
        if (!current)
          return;
        if (save->result == VXCORE_OK) {
          markRevisionSaved(p_bufferId, save->revision);
          m_saveFailureCounts.remove(p_bufferId);
          if (p_autoSave && save->revision == currentRevision(p_bufferId))
            emit bufferAutoSaved(p_bufferId);
        } else {
          m_dirtyBuffers.insert(p_bufferId);
          emit saveError(p_bufferId, QString::fromUtf8(vxcore_error_message(save->result)));
          if (p_autoSave) {
            emit bufferAutoSaveFailed(p_bufferId);
            const int failures = ++m_saveFailureCounts[p_bufferId];
            if (failures >= c_maxSaveFailures)
              emit bufferAutoSaveAborted(p_bufferId);
            else if (!m_autoSaveTimer->isActive())
              m_autoSaveTimer->start();
          }
        }
        emit bufferModifiedChanged(p_bufferId);
        emit bufferPublicationChanged(p_bufferId);
      });
  if (!accepted) {
    *p_error = VXCORE_ERR_INVALID_STATE;
    return {};
  }
  ++state->pending;
  state->lastSave = save;
  return save;
}

bool BufferService::waitForMemorySave(const std::shared_ptr<MemorySave> &p_save) {
  if (!p_save || p_save->done)
    return bool(p_save);
  if (p_save->waiter)
    return false;
  QEventLoop loop;
  QPointer<QObject> alive(asQObject());
  p_save->waiter = &loop;
  connect(asQObject(), &QObject::destroyed, &loop, &QEventLoop::quit);
  QTimer deadline;
  deadline.setSingleShot(true);
  connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
  deadline.start(5000);
  loop.exec(QEventLoop::ExcludeUserInputEvents);
  p_save->waiter.clear();
  return alive && p_save->done;
}

bool BufferService::saveMemoryBuffer(const Buffer2 &p_buffer, VxCoreError *p_error) {
  VxCoreError result = VXCORE_ERR_INVALID_STATE;
  const auto report = qScopeGuard([&]() {
    if (p_error)
      *p_error = result;
  });
  const auto *facts = memoryBufferState(p_buffer.id());
  if (QThread::currentThread() != thread() || !facts || facts->manualSaving)
    return false;
  if (!p_buffer.canSave()) {
    result = p_buffer.isReadOnly() ? VXCORE_ERR_READ_ONLY : VXCORE_ERR_UNSUPPORTED;
    return false;
  }
  const auto state = m_memoryBuffers->buffers.value(p_buffer.id());
  const auto requestedRevision = currentRevision(p_buffer.id());
  const auto requestedKey = m_activeWriters.value(p_buffer.id()).key;
  quint64 requestedToken = 0;
  for (auto it = m_snapshotProvenance->writers.constBegin();
       it != m_snapshotProvenance->writers.constEnd(); ++it) {
    if (it->bufferId == p_buffer.id() && it->key == requestedKey && it->owner) {
      requestedToken = it.key();
      break;
    }
  }
  const auto requestedEpoch = snapshotPublication(p_buffer.id()).bufferEpoch;
  state->manualSaving = true;
  const auto saving = qScopeGuard([&]() { state->manualSaving = false; });
  QPointer<QObject> alive(asQObject());
  const auto previous = state->lastSave;
  if (previous && !previous->done && !waitForMemorySave(previous))
    return false;
  if (!alive || !state->current || currentRevision(p_buffer.id()) != requestedRevision ||
      m_activeWriters.value(p_buffer.id()).key != requestedKey ||
      (requestedToken && !m_snapshotProvenance->writers.contains(requestedToken)) ||
      snapshotPublication(p_buffer.id()).bufferEpoch != requestedEpoch)
    return false;
  if (!pullActiveWriterContent(p_buffer.id()))
    return false;
  if (!alive || !state->current || currentRevision(p_buffer.id()) != requestedRevision ||
      m_activeWriters.value(p_buffer.id()).key != requestedKey ||
      (requestedToken && !m_snapshotProvenance->writers.contains(requestedToken)) ||
      snapshotPublication(p_buffer.id()).bufferEpoch != requestedEpoch)
    return false;
  const auto revision = requestedRevision;
  if (previous && previous->done && previous->result == VXCORE_OK &&
      previous->revision == revision && !BufferCoreService::isModified(p_buffer.id())) {
    result = VXCORE_OK;
    return true;
  }
  const auto save = enqueueMemorySave(p_buffer.id(), false, &result);
  if (!save || !waitForMemorySave(save))
    return false;
  if (!alive || !state->current) {
    result = VXCORE_ERR_INVALID_STATE;
    return false;
  }
  result = save->result;
  if (result == VXCORE_OK &&
      (currentRevision(p_buffer.id()) != requestedRevision ||
       m_activeWriters.value(p_buffer.id()).key != requestedKey ||
       (requestedToken && !m_snapshotProvenance->writers.contains(requestedToken)) ||
       BufferCoreService::isModified(p_buffer.id())))
    result = VXCORE_ERR_FILE_CHANGED_OUTSIDE;
  return result == VXCORE_OK;
}

bool BufferService::saveOrdinaryBuffer(const QString &p_bufferId, VxCoreError *p_error) {
  VxCoreError error = VXCORE_ERR_INVALID_STATE;
  const auto report = qScopeGuard([&]() {
    if (p_error)
      *p_error = error;
  });
  if (QThread::currentThread() != thread() || !isWriterReady(p_bufferId))
    return false;
  const auto initial = snapshotPublication(p_bufferId);
  if (!initial.live)
    return false;
  const quint64 revision = currentRevision(p_bufferId);
  const auto activeKey = m_activeWriters.value(p_bufferId).key;
  quint64 activeToken = 0;
  for (auto it = m_snapshotProvenance->writers.constBegin();
       it != m_snapshotProvenance->writers.constEnd(); ++it) {
    if (it->bufferId == p_bufferId && it->key == activeKey && it->owner) {
      activeToken = it.key();
      break;
    }
  }
  QPointer<QObject> alive(asQObject());
  const auto pending = m_saveQueue->ordinaryState(p_bufferId);
  BufferSnapshotContext requested;
  requested.bufferEpoch = initial.bufferEpoch;
  requested.editorRevision = revision;
  requested.expectedBaseRevision = initial.coreRevision;
  bool admitted = false;
  quint64 newest = 0;
  for (const auto &snapshot : pending.snapshots) {
    newest = qMax(newest, snapshot.editorRevision);
    if (snapshot.editorRevision == revision && snapshot.bufferEpoch == initial.bufferEpoch) {
      requested = snapshot;
      admitted = true;
    }
  }
  if (pending.replacement || (pending.busy && !admitted && revision <= newest))
    return false;
  if (admitted && activeToken != 0 && activeToken != requested.writerToken)
    return false;

  QEventLoop loop;
  bool failed = false;
  auto bindingCurrent = [&]() {
    if (!alive)
      return false;
    const auto now = snapshotPublication(p_bufferId);
    return now.live && now.bufferEpoch == initial.bufferEpoch &&
           currentRevision(p_bufferId) == revision &&
           (activeToken == 0 || m_snapshotProvenance->writers.contains(activeToken)) &&
           m_activeWriters.value(p_bufferId).key == activeKey && isWriterReady(p_bufferId);
  };
  const auto outcome = connect(m_saveQueue, &BufferSaveQueue::snapshotFinished, &loop,
                               [&](const QString &id, quint64 edit, quint64 token, quint64 epoch,
                                   int, bool, bool saved, const QString &, int code) {
                                 if (id != p_bufferId || edit != revision ||
                                     epoch != initial.bufferEpoch || token != requested.writerToken)
                                   return;
                                 failed = failed || !saved;
                                 if (!saved && code != 0)
                                   error = static_cast<VxCoreError>(code);
                                 loop.quit();
                               });
  // BufferService privately inherits QObject; use its public QObject boundary.
  // Every wake is filtered by the captured binding below, without polling core IO.
  connect(asQObject(), SIGNAL(bufferPublicationChanged(QString)), &loop, SLOT(quit()));
  connect(asQObject(), &QObject::destroyed, &loop, &QEventLoop::quit);

  if (!admitted) {
    QString notebookId;
    {
      QMutexLocker lock(&m_snapshotProvenance->mutex);
      notebookId = m_snapshotProvenance->buffers.value(p_bufferId).notebookId;
    }
    // Registered snapshot writers or busy queues capture editor snapshots;
    // tokenless raw/binary callers persist immutable core bytes unless dirty.
    if (pending.busy || activeToken != 0 ||
        (activeKey != 0 && m_dirtyBuffers.contains(p_bufferId))) {
      QString text;
      if (!captureWriterSnapshot(p_bufferId, &text, &requested))
        return false;
      admitted = m_saveQueue->enqueue(notebookId, p_bufferId, prepareTextForSave(p_bufferId, text),
                                      revision, m_bufferEncodings.value(p_bufferId), requested);
    } else {
      // Idle unregistered/binary callers persist immutable bytes, never a
      // decode/re-encode and never old core bytes behind an in-flight writer.
      VxCoreError status;
      const auto bytes = BufferCoreService::getContentRaw(p_bufferId, &status);
      if (status != VXCORE_OK) {
        error = status;
        return false;
      }
      requested.expectedBaseRevision = getRevision(p_bufferId);
      admitted = m_saveQueue->enqueueRaw(notebookId, p_bufferId, bytes, revision, requested);
    }
  }
  if (!admitted)
    return false;
  auto alreadyDurable = [&]() {
    if (!bindingCurrent())
      return false;
    const auto fact = snapshotPublication(p_bufferId);
    // A prior save of the same editor revision cannot acknowledge a new write.
    return fact.durable && fact.coreRevision > requested.expectedBaseRevision &&
           fact.editorRevision == revision && fact.writerToken == requested.writerToken;
  };
  auto requestedPending = [&]() {
    const auto state = m_saveQueue->ordinaryState(p_bufferId);
    for (const auto &snapshot : state.snapshots) {
      if (snapshot.bufferEpoch == requested.bufferEpoch &&
          snapshot.writerToken == requested.writerToken && snapshot.editorRevision == revision)
        return true;
    }
    return false;
  };
  QTimer deadline;
  bool timedOut = false;
  deadline.setSingleShot(true);
  connect(&deadline, &QTimer::timeout, &loop, [&]() {
    timedOut = true;
    loop.quit();
  });
  deadline.start(5000);
  while (!timedOut && bindingCurrent() && !alreadyDurable()) {
    // An earlier attempt's queued failure must not end a newer admitted retry.
    if (failed && !requestedPending())
      break;
    loop.exec(QEventLoop::ExcludeUserInputEvents);
  }
  disconnect(outcome);
  // The actual durable result wins over any duplicate request identity. A newer
  // edit, foreign publication, rebind or retirement can never be acknowledged.
  if (alive && bindingCurrent() && alreadyDurable()) {
    markRevisionSaved(p_bufferId, revision);
    // Raw-only callers can have revision zero and no editor revision record.
    m_dirtyBuffers.remove(p_bufferId);
    m_saveFailureCounts.remove(p_bufferId);
    if (m_dirtyBuffers.isEmpty())
      m_autoSaveTimer->stop();
    m_failedReplacements.remove(p_bufferId);
    error = VXCORE_OK;
    return true;
  }
  if (alive && !bindingCurrent())
    error = VXCORE_ERR_FILE_CHANGED_OUTSIDE;
  return false;
}

bool BufferService::saveBuffer(const QString &p_bufferId) {
  // Queue workers must not read GUI-owned state or notify editors before completion.
  if (QThread::currentThread() != thread()) {
    VxCoreError error;
    const bool saved = BufferCoreService::saveBuffer(p_bufferId, &error);
    QMutexLocker lock(&m_snapshotProvenance->mutex);
    auto it = m_snapshotProvenance->buffers.find(p_bufferId);
    if (it != m_snapshotProvenance->buffers.end())
      it->workerSaveError = error;
    return saved;
  }
  if (memoryBufferState(p_bufferId))
    return saveMemoryBuffer(getBufferHandle(p_bufferId), nullptr);
  if (isContentReplacementActive(p_bufferId) || m_syncApplyReservedBuffers.contains(p_bufferId))
    return false;
  const auto flags = m_bufferFlags.value(p_bufferId);
  if ((flags & Encrypted) != 0) {
    return saveBuffer(protectedHandle(p_bufferId));
  }
  // Read-only buffers must never reach vxcore_buffer_save (which returns
  // "Notebook is read-only" and surfaces a generic save failure). Mirrors the
  // markDirty / BufferSaveQueue::enqueue guards. UI consumes saveRejectedReadOnly
  // via ViewWindow2::showReadOnlyWarning.
  if ((flags & ReadOnly) != 0) {
    qWarning() << "BufferService::saveBuffer rejected: buffer is read-only" << p_bufferId;
    emit saveRejectedReadOnly(p_bufferId);
    return false;
  }
  return saveOrdinaryBuffer(p_bufferId, nullptr);
}

bool BufferService::saveBuffer(const Buffer2 &p_buffer, VxCoreError *p_error) {
  if (QThread::currentThread() != thread() && !p_buffer.isEncrypted())
    return BufferCoreService::saveBuffer(p_buffer.m_bufferId, p_error);
  if (p_buffer.isMemoryBacked())
    return saveMemoryBuffer(p_buffer, p_error);
  if (isContentReplacementActive(p_buffer.id()) ||
      m_syncApplyReservedBuffers.contains(p_buffer.id())) {
    if (p_error)
      *p_error = VXCORE_ERR_CANCELLED;
    return false;
  }
  if (isBufferReadOnly(p_buffer.m_bufferId)) {
    if (p_error) {
      *p_error = VXCORE_ERR_READ_ONLY;
    }
    emit saveRejectedReadOnly(p_buffer.m_bufferId);
    return false;
  }
  if (!p_buffer.isEncrypted())
    return saveOrdinaryBuffer(p_buffer.m_bufferId, p_error);
  VxCoreError error;
  if (QThread::currentThread() == thread()) {
    const auto revision = currentRevision(p_buffer.m_bufferId);
    QByteArray snapshot;
    error = withProtectedBuffer(p_buffer, true, [&]() {
      if (m_saveQueue->isProtectedBusy(p_buffer.m_bufferId))
        return VXCORE_ERR_INVALID_STATE;
      VxCoreError status;
      snapshot = BufferCoreService::getContentRaw(p_buffer.m_bufferId, &status);
      return status;
    });
    if (error == VXCORE_OK) {
      error = saveProtectedSnapshot(p_buffer, std::move(snapshot), revision, 50);
      if (error == VXCORE_OK && currentRevision(p_buffer.m_bufferId) != revision) {
        error = VXCORE_ERR_FILE_CHANGED_OUTSIDE;
      }
    }
  } else {
    error = withProtectedBuffer(p_buffer, true, [&]() {
      if (m_saveQueue->isProtectedBusy(p_buffer.m_bufferId))
        return VXCORE_ERR_INVALID_STATE;
      VxCoreError status;
      BufferCoreService::saveBuffer(p_buffer.m_bufferId, &status);
      return status;
    });
  }
  if (p_error) {
    *p_error = error;
  }
  emit bufferModifiedChanged(p_buffer.m_bufferId);
  return error == VXCORE_OK;
}

bool BufferService::reloadBuffer(const Buffer2 &p_buffer, VxCoreError *p_error,
                                 quintptr p_discardWriter) {
  if (QThread::currentThread() != thread()) {
    if (p_error)
      *p_error = VXCORE_ERR_INVALID_STATE;
    return false;
  }
  const auto id = p_buffer.id();
  const auto editorRevision = currentRevision(id);
  const auto canReload = [&]() {
    return currentRevision(id) == editorRevision &&
           (p_discardWriter ? isActiveWriter(id, p_discardWriter) : isWriterReady(id));
  };
  if (!canReload() || (!p_buffer.isEncrypted() && ordinarySaveBusy(id))) {
    if (p_error)
      *p_error = VXCORE_ERR_INVALID_STATE;
    return false;
  }
  if (p_buffer.isMemoryBacked()) {
    VxCoreError result = VXCORE_ERR_INVALID_STATE;
    const auto report = qScopeGuard([&]() {
      if (p_error)
        *p_error = result;
    });
    const auto state = m_memoryBuffers->buffers.value(p_buffer.id());
    if (QThread::currentThread() != thread() || state->manualSaving)
      return false;
    if (!state->canReload) {
      result = VXCORE_ERR_UNSUPPORTED;
      return false;
    }
    state->manualSaving = true;
    const auto loading = qScopeGuard([&]() { state->manualSaving = false; });
    QPointer<QObject> alive(asQObject());
    if (state->lastSave && !state->lastSave->done && !waitForMemorySave(state->lastSave))
      return false;
    if (!alive || !state->current)
      return false;
    BufferEvent event;
    event.bufferId = p_buffer.id();
    if (m_hookMgr->doAction(HookNames::FileBeforeReload, event)) {
      result = VXCORE_ERR_CANCELLED;
      return false;
    }
    if (!alive || !state->current || !canReload())
      return false;
    const bool ok = BufferCoreService::reloadBuffer(p_buffer.id(), &result);
    if (ok) {
      invalidatePublication(p_buffer.id());
      const auto revision = ++m_revisions[p_buffer.id()].m_revision;
      markRevisionSaved(p_buffer.id(), revision);
      emit bufferContentSynced(p_buffer.id());
      m_hookMgr->doAction(HookNames::FileAfterReload, event);
    }
    emit bufferModifiedChanged(p_buffer.id());
    return ok;
  }
  if (isContentReplacementActive(p_buffer.id())) {
    if (p_error)
      *p_error = VXCORE_ERR_CANCELLED;
    return false;
  }
  const QString &p_bufferId = p_buffer.m_bufferId;
  if (p_error) {
    *p_error = VXCORE_ERR_CANCELLED;
  }
  // Fire FileBeforeReload hook (cancellable).
  BufferEvent event;
  event.bufferId = p_bufferId;
  if (m_hookMgr->doAction(HookNames::FileBeforeReload, event) || !canReload()) {
    return false; // Cancelled by plugin.
  }

  bool ok;
  if (p_buffer.isEncrypted()) {
    const auto error = withProtectedBuffer(p_buffer, false, [&]() {
      if (m_saveQueue->isProtectedBusy(p_bufferId)) {
        return VXCORE_ERR_INVALID_STATE;
      }
      VxCoreError status;
      BufferCoreService::reloadBuffer(p_bufferId, &status);
      return status;
    });
    if (p_error) {
      *p_error = error;
    }
    ok = error == VXCORE_OK;
  } else {
    if (ordinarySaveBusy(p_bufferId)) {
      if (p_error)
        *p_error = VXCORE_ERR_INVALID_STATE;
      return false;
    }
    ok = BufferCoreService::reloadBuffer(p_bufferId, p_error);
    if (ok) {
      if (m_noteLinkService)
        m_noteLinkService->didReload(p_bufferId);
      invalidatePublication(p_bufferId);
    }
  }

  if (ok) {
    // An explicit reload discards the outstanding editor revision, not edits made
    // by callbacks observing the reload. Do not let the timer replay the old draft.
    markRevisionSaved(p_bufferId, editorRevision);
    // Fire FileAfterReload hook (informational).
    m_hookMgr->doAction(HookNames::FileAfterReload, event);
  }

  emit bufferModifiedChanged(p_bufferId);
  return ok;
}

QStringList BufferService::checkAllExternalChanges() {
  QStringList changedBufferIds;
  QJsonArray buffers = BufferCoreService::listBuffers();
  for (const auto &bufferVal : buffers) {
    QJsonObject bufObj = bufferVal.toObject();
    QString bufferId = bufObj.value(QLatin1String(vxcore::kJsonKeyId)).toString();
    if (bufferId.isEmpty() || isContentReplacementActive(bufferId) ||
        m_syncApplyReservedBuffers.contains(bufferId)) {
      continue;
    }

    // Skip virtual buffers.
    bool isVirtual = bufObj.value(QStringLiteral("isVirtual")).toBool();
    if (isVirtual) {
      continue;
    }
    const bool encrypted = bufObj.value(QLatin1String(vxcore::kJsonKeyEncrypted)).toBool();

    // Skip while VNote is itself writing this buffer's file on a worker thread
    // (per-buffer gate applied to the full sweep so background tabs do not
    // false-positive against their own in-flight save). See
    // checkSingleExternalChange for the rationale.
    if (m_saveQueue) {
      const QString notebookId = bufObj.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString();
      if (encrypted ? m_saveQueue->isProtectedBusy(bufferId)
                    : m_saveQueue->isBusy(notebookId, bufferId)) {
        continue;
      }
    }

    // Check for external changes.
    if (!(encrypted ? checkExternalChanges(protectedHandle(bufferId))
                    : BufferCoreService::checkExternalChanges(bufferId))) {
      continue;
    }

    // Query the updated state.
    BufferState state = BufferCoreService::getState(bufferId);
    if (state == BufferState::FileChanged || state == BufferState::FileMissing) {
      // Fire FileExternalChange hook.
      FileExternalChangeEvent event;
      event.bufferId = bufferId;
      event.filePath = bufObj.value(QStringLiteral("filePath")).toString();
      event.state = static_cast<int>(state);
      m_hookMgr->doAction(HookNames::FileExternalChange, event);

      // Emit signal for UI layer.
      emit bufferExternallyChanged(bufferId, state);
      changedBufferIds.append(bufferId);
    }
  }

  return changedBufferIds;
}

bool BufferService::checkSingleExternalChange(const QString &p_bufferId) {
  if (isContentReplacementActive(p_bufferId) || m_syncApplyReservedBuffers.contains(p_bufferId))
    return false;
  if (p_bufferId.isEmpty()) {
    return false;
  }

  // Skip virtual buffers.
  if (isVirtualBuffer(p_bufferId)) {
    return false;
  }

  // Skip while VNote is itself writing this buffer's file on a worker thread.
  // A check that lands mid-self-write would read the new on-disk mtime before
  // BufferSaveQueue's worker re-stamps Buffer::last_modified_time_, producing a
  // false-positive "modified outside VNote". Once the save drains, the stamp
  // matches disk and a later check stays NORMAL.
  bool encrypted = false;
  if (m_saveQueue) {
    const auto info = getBuffer(p_bufferId);
    encrypted = info.value(QLatin1String(vxcore::kJsonKeyEncrypted)).toBool();
    const QString notebookId = info.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString();
    if (encrypted ? m_saveQueue->isProtectedBusy(p_bufferId)
                  : m_saveQueue->isBusy(notebookId, p_bufferId)) {
      return false;
    }
  }

  // Check for external changes via vxcore.
  if (!(encrypted ? checkExternalChanges(protectedHandle(p_bufferId))
                  : BufferCoreService::checkExternalChanges(p_bufferId))) {
    return false;
  }

  // Query the updated state.
  BufferState state = BufferCoreService::getState(p_bufferId);
  if (state == BufferState::FileChanged || state == BufferState::FileMissing) {
    // Fire FileExternalChange hook.
    FileExternalChangeEvent event;
    event.bufferId = p_bufferId;
    QJsonObject bufObj = BufferCoreService::getBuffer(p_bufferId);
    event.filePath = bufObj.value(QStringLiteral("filePath")).toString();
    event.state = static_cast<int>(state);
    m_hookMgr->doAction(HookNames::FileExternalChange, event);

    // Emit signal for UI layer.
    emit bufferExternallyChanged(p_bufferId, state);
    return true;
  }

  return false;
}

QString BufferService::insertAttachment(const Buffer2 &p_buffer, const QString &p_sourcePath) {
  const auto bufferId = p_buffer.m_bufferId;
  const auto buffer = getBufferHandle(bufferId);
  if (!buffer.isValid() || buffer.isReadOnly()) {
    return QString();
  }
  const auto nodeId = buffer.nodeId();
  const QPointer<QObject> self(this);
  AttachmentAddEvent event;
  event.bufferId = bufferId;
  event.sourcePath = p_sourcePath;
  if (m_hookMgr->doAction(HookNames::AttachmentBeforeAdd, event)) {
    return QString(); // Cancelled by plugin.
  }

  if (!self) {
    return QString();
  }
  const auto current = getBufferHandle(bufferId);
  if (!current.isValid() || current.isReadOnly() || current.nodeId() != nodeId) {
    qWarning() << "insertAttachment failed: buffer changed during hook" << bufferId;
    return QString();
  }
  QString filename;
  {
    NotebookIoGate::ScopedTryLock lock(*m_ioGate, nodeId.notebookId, 0);
    if (!lock.isLocked()) {
      qWarning() << "insertAttachment: notebook is busy";
      return QString();
    }
    filename = BufferCoreService::insertAttachment(bufferId, event.sourcePath);
  }

  if (!filename.isEmpty()) {
    event.filename = filename;
    m_hookMgr->doAction(HookNames::AttachmentAfterAdd, event);
    if (self) {
      emit attachmentChanged(bufferId);
    }
  }

  return filename;
}

bool BufferService::registerAttachment(const QString &p_bufferId, const QString &p_filename) {
  const auto buffer = getBufferHandle(p_bufferId);
  if (!buffer.isValid() || !buffer.isAttachmentSupported() || buffer.isReadOnly()) {
    qWarning() << "registerAttachment failed: invalid, unsupported or read-only buffer"
               << p_bufferId;
    return false;
  }
  const auto nodeId = buffer.nodeId();
  const auto path = getExistingAttachmentPath(nodeId.notebookId, nodeId.relativePath, p_filename);
  if (path.isEmpty()) {
    return false;
  }

  AttachmentAddEvent event;
  event.bufferId = p_bufferId;
  event.sourcePath = path;
  if (m_hookMgr->doAction(HookNames::AttachmentBeforeAdd, event)) {
    return false; // Cancelled by plugin.
  }

  const auto current = getBufferHandle(p_bufferId);
  if (!current.isValid() || current.isReadOnly() || current.nodeId() != nodeId) {
    qWarning() << "registerAttachment failed: buffer changed during hook" << p_bufferId;
    return false;
  }
  {
    NotebookIoGate::ScopedTryLock lock(*m_ioGate, nodeId.notebookId, 0);
    if (!lock.isLocked()) {
      qWarning() << "registerAttachment: notebook is busy";
      return false;
    }
    if (!BufferCoreService::registerAttachment(p_bufferId, p_filename)) {
      return false;
    }
  }

  event.filename = p_filename;
  m_hookMgr->doAction(HookNames::AttachmentAfterAdd, event);
  emit attachmentChanged(p_bufferId);
  return true;
}

bool BufferService::removeObsoleteAttachments(const Buffer2 &p_buffer) {
  if (!p_buffer.isValid() || !p_buffer.isAttachmentSupported() || p_buffer.isReadOnly()) {
    return false;
  }
  const auto nodeId = p_buffer.nodeId();
  {
    NotebookIoGate::ScopedTryLock lock(*m_ioGate, nodeId.notebookId, 0);
    if (!lock.isLocked()) {
      qWarning() << "removeObsoleteAttachments: notebook is busy";
      return false;
    }
    const auto notebookId = nodeId.notebookId.toUtf8();
    const auto filePath = nodeId.relativePath.toUtf8();
    char *outPath = nullptr;
    const auto pathError = vxcore_node_get_attachments_folder(m_context, notebookId.constData(),
                                                              filePath.constData(), &outPath);
    const auto folder = cstrToQString(outPath);
    if (pathError != VXCORE_OK || folder.isEmpty()) {
      qWarning() << "removeObsoleteAttachments: cannot resolve attachment folder"
                 << QString::fromUtf8(vxcore_error_message(pathError));
      return false;
    }

    const QDir directory(folder);
    auto attachments = listAttachments(p_buffer);
    const auto originalCount = attachments.size();
    for (int index = attachments.size() - 1; index >= 0; --index) {
      const QFileInfo file(directory.filePath(attachments.at(index).toString()));
      if (!file.exists() && !file.isSymLink()) {
        attachments.removeAt(index);
      }
    }
    if (attachments.size() == originalCount) {
      return false;
    }
    const auto json = QJsonDocument(attachments).toJson(QJsonDocument::Compact);
    const auto error = vxcore_file_update_attachments(m_context, notebookId.constData(),
                                                      filePath.constData(), json.constData());
    if (error != VXCORE_OK) {
      qWarning() << "removeObsoleteAttachments failed:"
                 << QString::fromUtf8(vxcore_error_message(error));
      return false;
    }
  }
  emit attachmentChanged(p_buffer.id());
  return true;
}

bool BufferService::deleteAttachment(const Buffer2 &p_buffer, const QString &p_filename,
                                     const std::function<bool()> &p_check) {
  const auto bufferId = p_buffer.m_bufferId;
  const auto buffer = getBufferHandle(bufferId);
  if (!buffer.isValid() || buffer.isReadOnly()) {
    return false;
  }
  const auto nodeId = buffer.nodeId();
  const QPointer<QObject> self(this);
  AttachmentDeleteEvent event;
  event.bufferId = bufferId;
  event.filename = p_filename;
  if (m_hookMgr->doAction(HookNames::AttachmentBeforeDelete, event)) {
    return false; // Cancelled by plugin.
  }

  if (!self) {
    return false;
  }
  const auto current = getBufferHandle(bufferId);
  if (!current.isValid() || current.isReadOnly() || current.nodeId() != nodeId) {
    qWarning() << "deleteAttachment failed: buffer changed during hook" << bufferId;
    return false;
  }
  bool ok;
  {
    NotebookIoGate::ScopedTryLock lock(*m_ioGate, nodeId.notebookId, 0);
    if (!lock.isLocked()) {
      qWarning() << "deleteAttachment: notebook is busy";
      return false;
    }
    if (p_check && (event.filename != p_filename || !p_check()))
      return false;
    ok = BufferCoreService::deleteAttachment(bufferId, event.filename);
  }

  if (ok) {
    m_hookMgr->doAction(HookNames::AttachmentAfterDelete, event);
    if (self) {
      emit attachmentChanged(bufferId);
    }
  }

  return ok;
}

QString BufferService::renameAttachment(const Buffer2 &p_buffer, const QString &p_oldFilename,
                                        const QString &p_newFilename) {
  if (p_buffer.isReadOnly()) {
    return QString();
  }
  const QString &p_bufferId = p_buffer.m_bufferId;
  AttachmentRenameEvent event;
  event.bufferId = p_bufferId;
  event.oldFilename = p_oldFilename;
  event.newFilename = p_newFilename;
  if (m_hookMgr->doAction(HookNames::AttachmentBeforeRename, event)) {
    return QString(); // Cancelled by plugin.
  }

  const auto actualName =
      BufferCoreService::renameAttachment(p_bufferId, p_oldFilename, p_newFilename);

  if (!actualName.isEmpty()) {
    event.newFilename = actualName;
    m_hookMgr->doAction(HookNames::AttachmentAfterRename, event);
    emit attachmentChanged(p_bufferId);
  }

  return actualName;
}

// ============ Auto-Save & Dirty Tracking ============

void BufferService::markDirty(const QString &p_bufferId) {
  if (isContentReplacementActive(p_bufferId))
    return;
  m_failedReplacements.remove(p_bufferId);
  if (p_bufferId.isEmpty()) {
    return;
  }

  // Guard: read-only buffers must never enter the dirty set (T16).
  // Notebook RO state is immutable for the notebook's lifetime under the
  // current design (no live RO transition), so checking once at the entry
  // point is sufficient. Emits dirtyRejectedReadOnly so the UI orchestration
  // layer (T28 modal warning) can warn the user. Does NOT clear an existing
  // dirty flag — under the no-live-transition rule a buffer cannot legally
  // be dirty before becoming read-only, but if it ever were, we refuse to
  // silently drop the unsaved edit.
  const auto flags = m_bufferFlags.value(p_bufferId);
  if ((flags & ReadOnly) != 0) {
    qWarning() << "BufferService::markDirty rejected: buffer is read-only" << p_bufferId;
    emit dirtyRejectedReadOnly(p_bufferId);
    return;
  }
  if ((flags & Encrypted) != 0 && m_protectedLocking) {
    emit saveError(p_bufferId,
                   QString::fromUtf8(vxcore_error_message(VXCORE_ERR_ENCRYPTION_LOCKED)));
    return;
  }

  m_dirtyBuffers.insert(p_bufferId);
  // Atomic with the auto-save trigger: bump the revision so the snapshot
  // captured by the next save tick is uniquely identifiable.
  ++m_revisions[p_bufferId].m_revision;
  if (!m_autoSaveTimer->isActive()) {
    m_autoSaveTimer->start();
  }
  emit bufferPublicationChanged(p_bufferId);
}

// ============ Snapshot Revision Tracking (T6) ============

quint64 BufferService::currentRevision(const QString &p_bufferId) const {
  auto it = m_revisions.constFind(p_bufferId);
  return it == m_revisions.constEnd() ? 0 : it->m_revision;
}

quint64 BufferService::lastSavedRevision(const QString &p_bufferId) const {
  auto it = m_revisions.constFind(p_bufferId);
  return it == m_revisions.constEnd() ? 0 : it->m_lastSavedRevision;
}

void BufferService::markRevisionSaved(const QString &p_bufferId, quint64 p_revision) {
  if (p_bufferId.isEmpty()) {
    return;
  }
  auto it = m_revisions.find(p_bufferId);
  if (it == m_revisions.end()) {
    return;
  }
  // Stale completion: a newer save already advanced lastSavedRevision past this.
  if (p_revision <= it->m_lastSavedRevision) {
    return;
  }
  it->m_lastSavedRevision = p_revision;
  // Only clear dirty if the latest persisted revision matches the latest edit.
  // Otherwise newer edits exist (rev > p_revision) and the buffer stays dirty.
  if (it->m_lastSavedRevision == it->m_revision) {
    m_dirtyBuffers.remove(p_bufferId);
    if (m_dirtyBuffers.isEmpty()) {
      m_autoSaveTimer->stop();
    }
  }
}

bool BufferService::isDirty(const QString &p_bufferId) const {
  return m_dirtyBuffers.contains(p_bufferId);
}

void BufferService::observeSavedSource(const QString &p_bufferId, QObject *p_owner,
                                       std::function<void(const QString &)> p_callback) {
  connect(m_saveQueue, &BufferSaveQueue::sourceSaved, p_owner,
          [this, p_bufferId, callback = std::move(p_callback)](const QString &id, quint64 epoch,
                                                               const QString &text,
                                                               const QByteArray &bytes, bool raw) {
            if (id == p_bufferId && (!epoch || snapshotPublication(id).bufferEpoch == epoch)) {
              callback(raw ? decodeContent(id, bytes) : text);
            }
          });
}

bool BufferService::isSaveQueueBusy(const QString &p_bufferId) const {
  if (const auto *state = memoryBufferState(p_bufferId))
    return state->pending != 0;
  if (p_bufferId.isEmpty() || !m_saveQueue) {
    return false;
  }

  if ((m_bufferFlags.value(p_bufferId) & Encrypted) != 0)
    return m_saveQueue->isProtectedBusy(p_bufferId);
  return ordinarySaveBusy(p_bufferId);
}

bool BufferService::syncNow(const QString &p_bufferId) {
  if (isContentReplacementActive(p_bufferId) || m_failedReplacements.contains(p_bufferId) ||
      m_syncApplyReservedBuffers.contains(p_bufferId))
    return true;
  if (!m_dirtyBuffers.contains(p_bufferId)) {
    return isWriterReady(p_bufferId);
  }

  // Virtual buffers have no file content to sync.
  if (m_virtualBufferIds.contains(p_bufferId)) {
    m_dirtyBuffers.remove(p_bufferId);
    if (m_dirtyBuffers.isEmpty()) {
      m_autoSaveTimer->stop();
    }
    return true;
  }

  bool snapshotOk = true;
  const auto revision = currentRevision(p_bufferId);
  if (executeSyncForBuffer(p_bufferId, &snapshotOk) && currentRevision(p_bufferId) == revision) {
    m_dirtyBuffers.remove(p_bufferId);
  }

  if (m_dirtyBuffers.isEmpty()) {
    m_autoSaveTimer->stop();
  }
  return snapshotOk;
}

bool BufferService::pullActiveWriterContent(const QString &p_bufferId) {
  if (isContentReplacementActive(p_bufferId) || ordinarySaveBusy(p_bufferId))
    return false;
  if (p_bufferId.isEmpty() || m_virtualBufferIds.contains(p_bufferId)) {
    return true;
  }

  const auto writer = m_activeWriters.value(p_bufferId);
  if (!writer.callback) {
    // No editor attached: the vxcore buffer already holds the latest text.
    return true;
  }

  QString content;
  QString errorMessage;
  BufferSnapshotContext snapshot;
  const bool captured = writer.encrypted ? writer.fetch(&content, &errorMessage)
                                         : captureWriterSnapshot(p_bufferId, &content, &snapshot);
  if (!captured) {
    if (!errorMessage.isEmpty())
      emit saveError(p_bufferId, errorMessage);
    return false;
  }
  if (writer.encrypted) {
    const auto buffer = protectedHandle(p_bufferId);
    const auto error = withProtectedBuffer(buffer, true, [&]() {
      if (m_saveQueue->isProtectedBusy(p_bufferId)) {
        return VXCORE_ERR_INVALID_STATE;
      }
      VxCoreError status;
      BufferCoreService::setContentRaw(p_bufferId, encodeContent(p_bufferId, content), &status);
      return status;
    });
    if (error != VXCORE_OK) {
      return false;
    }
    emit bufferContentSynced(p_bufferId);
    emit bufferModifiedChanged(p_bufferId);
    return true;
  }
  const auto bytes = encodeContent(p_bufferId, content);
  const bool synced =
      installWriterSnapshot(p_bufferId, bytes, snapshot, memoryBufferState(p_bufferId) != nullptr);
  if (!synced) {
    qWarning() << "BufferService::pullActiveWriterContent: setContentRaw failed for" << p_bufferId;
    return false;
  }

  emit bufferContentSynced(p_bufferId);
  emit bufferModifiedChanged(p_bufferId);
  return true;
}

bool BufferService::saveForSnapshot(const QString &p_bufferId, int p_gateTimeoutMs,
                                    QString *p_outError) {
  auto fail = [p_outError](const QString &p_message) {
    if (p_outError) {
      *p_outError = p_message;
    }
    return false;
  };

  if (isContentReplacementActive(p_bufferId) || m_syncApplyReservedBuffers.contains(p_bufferId))
    return fail(tr("The note is being replaced."));
  if (p_bufferId.isEmpty()) {
    return fail(tr("The note is no longer open."));
  }
  if (memoryBufferState(p_bufferId)) {
    VxCoreError error;
    if (getBufferHandle(p_bufferId).save(&error))
      return true;
    return fail(QString::fromUtf8(vxcore_error_message(error)));
  }
  if (m_virtualBufferIds.contains(p_bufferId)) {
    return true; // Nothing on disk to make durable.
  }

  if (ordinarySaveBusy(p_bufferId))
    return fail(tr("An open note is still being saved. Try again in a moment."));
  const QJsonObject bufJson = BufferCoreService::getBuffer(p_bufferId);
  if (bufJson.isEmpty()) {
    // Closed underneath us (a nested event during the caller's drain). Treat
    // as a failure: the disk may still hold stale bytes and we can no longer
    // do anything about it.
    return fail(tr("A note was closed while the folder was being prepared."));
  }
  const QString notebookId = bufJson.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString();
  if (bufJson.value(QLatin1String(vxcore::kJsonKeyEncrypted)).toBool()) {
    // A protected snapshot must retain the generation across callbacks and the
    // full durability barrier. Core authenticates and publishes the body snapshot.
    const auto buffer = protectedHandle(p_bufferId);
    VxCoreError error;
    auto lease = acquireProtectedLease(buffer, true, &error);
    if (!lease) {
      return fail(QString::fromUtf8(vxcore_error_message(error)));
    }
    if (m_saveQueue->isProtectedBusy(p_bufferId)) {
      return fail(tr("An open note is still being saved. Try again in a moment."));
    }
    if (buffer.isReadOnly()) {
      return fail(QString::fromUtf8(vxcore_error_message(VXCORE_ERR_READ_ONLY)));
    }
    BufferEvent event;
    event.bufferId = p_bufferId;
    if (m_hookMgr->doAction(HookNames::FileBeforeSave, event)) {
      return fail(tr("Saving an open note was cancelled."));
    }
    const auto writer = m_activeWriters.value(p_bufferId);
    const bool hasWriter = bool(writer.callback);
    QString content;
    QString errorMessage;
    if (hasWriter && !writer.fetch(&content, &errorMessage)) {
      return fail(errorMessage);
    }
    const auto revision = currentRevision(p_bufferId);
    QByteArray snapshot;
    {
      NotebookIoGate::ScopedTryLock gate(*m_ioGate, notebookId, p_gateTimeoutMs);
      if (!gate.isLocked()) {
        return fail(QString::fromUtf8(vxcore_error_message(VXCORE_ERR_SYNC_IN_PROGRESS)));
      }
      if (!lease->isCurrent() || m_saveQueue->isProtectedBusy(p_bufferId)) {
        return fail(tr("An open note is still being saved. Try again in a moment."));
      }
      if (hasWriter) {
        snapshot = encodeContent(p_bufferId, content);
      } else {
        snapshot = BufferCoreService::getContentRaw(p_bufferId, &error);
        if (error != VXCORE_OK)
          return fail(QString::fromUtf8(vxcore_error_message(error)));
      }
    }
    error = saveProtectedSnapshot(buffer, std::move(snapshot), revision, p_gateTimeoutMs);
    if (error != VXCORE_OK)
      return fail(QString::fromUtf8(vxcore_error_message(error)));
    if (currentRevision(p_bufferId) != revision || m_saveQueue->isProtectedBusy(p_bufferId)) {
      return fail(tr("The note changed while its snapshot was being saved."));
    }
    markRevisionSaved(p_bufferId, revision);
    m_hookMgr->doAction(HookNames::FileAfterSave, event);
    emit bufferModifiedChanged(p_bufferId);
    return true;
  }

  // Defense in depth: the caller drains first, but re-check here because
  // racing a worker on the mutex-less vxcore Buffer is a use-after-free class
  // of bug, not a mere ordering wart.
  if (m_saveQueue && m_saveQueue->isBusy(notebookId, p_bufferId)) {
    return fail(tr("An open note is still being saved. Try again in a moment."));
  }

  if (!pullActiveWriterContent(p_bufferId)) {
    return fail(tr("Could not read the latest content of an open note."));
  }

  if (ordinarySaveBusy(p_bufferId))
    return fail(tr("An open note is still being saved. Try again in a moment."));
  if (!BufferCoreService::isModified(p_bufferId)) {
    return true; // Already durable.
  }

  if (isBufferReadOnly(p_bufferId)) {
    emit saveRejectedReadOnly(p_bufferId);
    return fail(tr("An open note has unsaved changes but its notebook is read-only."));
  }

  BufferEvent event;
  event.bufferId = p_bufferId;
  // Fired OUTSIDE the gate on purpose: NotebookIoGate is a plain (non-recursive)
  // mutex, so a hook that touched this notebook while we held it would
  // self-deadlock. The consequence is that the hook is callback-capable and may
  // enqueue work, which the re-check below catches.
  if (m_hookMgr && m_hookMgr->doAction(HookNames::FileBeforeSave, event)) {
    return fail(tr("Saving an open note was cancelled."));
  }

  // Capture the revision that this write will make durable BEFORE writing.
  // Re-sampling it afterwards would let an edit made by an after-save hook be
  // recorded as saved, clearing the dirty flag for content that is only in
  // memory — exactly the stale-content publish this barrier exists to prevent.
  const quint64 savedRevision = currentRevision(p_bufferId);

  {
    // Bounded: never freeze the GUI on a long sync stage.
    NotebookIoGate::ScopedTryLock lock(*m_ioGate, notebookId, p_gateTimeoutMs);
    if (!lock.isLocked()) {
      return fail(tr("The notebook is busy syncing. Try again in a moment."));
    }
    // LAST re-check, under the gate: everything above (the writer callback, the
    // modified/content-synced signals, the before-save hook) can synchronously
    // re-enter and enqueue an async save. Such a worker would block on this
    // gate and then overwrite our write with ITS older snapshot the moment we
    // release. Refuse instead of publishing what it would leave behind.
    if (m_saveQueue && m_saveQueue->isBusy(notebookId, p_bufferId)) {
      return fail(tr("An open note is still being saved. Try again in a moment."));
    }
    const auto origin = snapshotPublication(p_bufferId);
    BufferSnapshotContext context;
    context.bufferEpoch = origin.bufferEpoch;
    context.writerToken = origin.writerToken;
    context.editorRevision = origin.editorRevision;
    context.expectedBaseRevision = origin.coreRevision;
    const bool saved = BufferCoreService::saveBuffer(p_bufferId);
    publishSnapshot(p_bufferId, context, origin.coreRevision,
                    BufferCoreService::getRevision(p_bufferId), saved);
    if (!saved)
      return fail(tr("Could not write an open note to disk."));
  }
  emit bufferPublicationChanged(p_bufferId);

  if (m_hookMgr) {
    m_hookMgr->doAction(HookNames::FileAfterSave, event);
  }
  markRevisionSaved(p_bufferId, savedRevision);
  emit bufferModifiedChanged(p_bufferId);
  return true;
}

bool BufferService::fetchEditorContent(const ContentFetchCallback &p_callback, QString *p_content,
                                       QString *p_error) {
  if (p_error)
    p_error->clear();
  if (!p_content) {
    if (p_error)
      *p_error = tr("Unable to read the editor content");
    return false;
  }
  try {
    // The callback can unregister itself or change the writer map while running.
    const auto callback = p_callback;
    *p_content = callback();
    return true;
  } catch (const std::exception &error) {
    if (p_error)
      *p_error = QString::fromUtf8(error.what());
  } catch (...) {
    if (p_error)
      *p_error = tr("Unable to read the editor content");
  }
  p_content->clear();
  return false;
}

bool BufferService::ActiveWriter::fetch(QString *p_content, QString *p_error) const {
  // Keep the same exception boundary as an editor rejecting an invalid snapshot.
  // Empty content is a valid document and cannot represent unsettled input.
  return fetchEditorContent(
      [this]() {
        if (!isReady())
          throw std::runtime_error(
              tr("Finish the pending edit before reading the document.").toStdString());
        return callback();
      },
      p_content, p_error);
}

bool BufferService::isWriterReady(const QString &p_bufferId) const {
  const auto writer = m_activeWriters.constFind(p_bufferId);
  return writer == m_activeWriters.cend() || writer->isReady();
}

bool BufferService::hasActiveWriter(const QString &p_bufferId) const {
  return QThread::currentThread() == thread() && m_activeWriters.contains(p_bufferId);
}

bool BufferService::isActiveWriter(const QString &p_bufferId, quintptr p_writerKey) const {
  if (QThread::currentThread() != thread() || !p_writerKey)
    return false;
  const auto writer = m_activeWriters.constFind(p_bufferId);
  return writer != m_activeWriters.cend() && writer->key == p_writerKey && bool(writer->callback);
}

bool BufferService::captureActiveWriterContent(const QString &p_bufferId, QString *p_outText,
                                               bool *p_hasWriter) const {
  if (p_hasWriter)
    *p_hasWriter = false;
  if (!p_outText || QThread::currentThread() != thread())
    return false;
  auto writer = m_activeWriters.value(p_bufferId);
  if (!writer.callback) {
    const auto request = m_contentReplacements.value(m_replacementReservations.value(p_bufferId));
    if (request && request->hadWriter)
      writer = request->writer;
  }
  if (!writer.callback && m_noteConversions) {
    const auto suspended = m_noteConversions->entries.constFind(p_bufferId);
    if (suspended != m_noteConversions->entries.constEnd() && suspended->hadWriter) {
      writer = suspended->writer;
    }
  }
  if (!writer.callback)
    return false;
  if (p_hasWriter)
    *p_hasWriter = true;
  return writer.fetch(p_outText);
}

bool BufferService::beginNoteConversion(const QString &p_bufferId, QByteArray *p_outBody) {
  if (isContentReplacementActive(p_bufferId) || m_syncApplyReservedBuffers.contains(p_bufferId))
    return false;
  if (QThread::currentThread() != thread() || p_bufferId.isEmpty() ||
      isBufferReadOnly(p_bufferId) || m_virtualBufferIds.contains(p_bufferId) ||
      !isWriterReady(p_bufferId) || isSaveQueueBusy(p_bufferId)) {
    return false;
  }
  if (m_noteConversions && m_noteConversions->entries.contains(p_bufferId))
    return false;
  if (BufferCoreService::getBuffer(p_bufferId).isEmpty())
    return false;
  const bool encrypted = (m_bufferFlags.value(p_bufferId) & Encrypted) != 0;
  if (!encrypted && !p_outBody)
    return false;
  const auto protectedState =
      encrypted && m_protectedBuffers ? m_protectedBuffers->buffers.value(p_bufferId) : nullptr;
  const auto protectedEligible = [&]() {
    if (m_protectedLocking || m_protectedOperations == 0 || !protectedState ||
        !m_protectedBuffers || m_protectedBuffers->buffers.value(p_bufferId) != protectedState ||
        (m_bufferFlags.value(p_bufferId) & Encrypted) == 0) {
      return false;
    }
    QMutexLocker lock(&protectedState->mutex);
    return protectedState->current.load(std::memory_order_acquire) && !protectedState->locking &&
           !protectedState->readOnly.load(std::memory_order_acquire) &&
           protectedState->operations == 0 &&
           (p_outBody ? !protectedState->editorType.isEmpty()
                      : protectedState->editorType.isEmpty());
  };
  if (encrypted && !protectedEligible())
    return false;
  if (!p_outBody && (m_activeWriters.contains(p_bufferId) || m_dirtyBuffers.contains(p_bufferId) ||
                     currentRevision(p_bufferId) != lastSavedRevision(p_bufferId) ||
                     BufferCoreService::isModified(p_bufferId))) {
    return false;
  }
  if (!m_noteConversions)
    m_noteConversions.reset(new NoteConversions);
  NoteConversions::Entry entry;
  {
    const auto writer = m_activeWriters.constFind(p_bufferId);
    if (writer != m_activeWriters.constEnd()) {
      entry.writer = writer.value();
      entry.hadWriter = true;
    }
  }
  entry.wasDirty = m_dirtyBuffers.contains(p_bufferId);
  const bool captureWriter =
      entry.hadWriter && (currentRevision(p_bufferId) != lastSavedRevision(p_bufferId) ||
                          BufferCoreService::isModified(p_bufferId));
  m_noteConversions->entries.insert(p_bufferId, std::move(entry));
  m_activeWriters.remove(p_bufferId);
  m_dirtyBuffers.remove(p_bufferId);
  m_bufferFlags[p_bufferId] |= Converting;
  if (m_dirtyBuffers.isEmpty())
    m_autoSaveTimer->stop();
  if (!p_outBody)
    return true;
  try {
    QString text;
    if (captureWriter) {
      if (!captureActiveWriterContent(p_bufferId, &text)) {
        endNoteConversion(p_bufferId, false);
        return false;
      }
      *p_outBody = encodeContent(p_bufferId, text);
    } else {
      VxCoreError error;
      *p_outBody = encrypted ? getContentRaw(protectedHandle(p_bufferId), &error)
                             : BufferCoreService::getContentRaw(p_bufferId, &error);
      if (error != VXCORE_OK) {
        endNoteConversion(p_bufferId, false);
        return false;
      }
    }
    if (isSaveQueueBusy(p_bufferId) || (encrypted && !protectedEligible())) {
      endNoteConversion(p_bufferId, false);
      return false;
    }
    return true;
  } catch (...) {
    endNoteConversion(p_bufferId, false);
    throw;
  }
}

bool BufferService::isNoteConversionWritable(const QString &p_bufferId) const {
  if (QThread::currentThread() != thread() || !m_noteConversions ||
      !m_noteConversions->entries.contains(p_bufferId)) {
    return false;
  }
  // Converting freezes editor writes; it must not veto its own conversion.
  return (m_bufferFlags.value(p_bufferId) & (ReadOnly | Converting)) == Converting;
}

void BufferService::endNoteConversion(const QString &p_bufferId, bool p_committed) {
  if (!m_noteConversions)
    return;
  const auto found = m_noteConversions->entries.find(p_bufferId);
  if (found == m_noteConversions->entries.end())
    return;
  auto entry = std::move(found.value());
  m_noteConversions->entries.erase(found);
  auto flags = m_bufferFlags.find(p_bufferId);
  if (flags != m_bufferFlags.end()) {
    flags.value() &= static_cast<quint8>(~Converting);
    if (!p_committed) {
      if (entry.hadWriter)
        m_activeWriters.insert(p_bufferId, std::move(entry.writer));
      if (entry.wasDirty || currentRevision(p_bufferId) > lastSavedRevision(p_bufferId)) {
        m_dirtyBuffers.insert(p_bufferId);
      }
      if (!m_dirtyBuffers.isEmpty() && !m_autoSaveTimer->isActive())
        m_autoSaveTimer->start();
    }
  }
  if (m_noteConversions->entries.isEmpty())
    m_noteConversions.reset();
}

void BufferService::registerActiveWriter(const QString &p_bufferId, quintptr p_writerKey,
                                         ContentFetchCallback p_callback,
                                         std::function<bool()> p_ready) {
  if (QThread::currentThread() != thread() || p_bufferId.isEmpty() || !p_callback ||
      isContentReplacementActive(p_bufferId)) {
    return;
  }
  const bool encrypted = (m_bufferFlags.value(p_bufferId) & Encrypted) != 0;
  if (encrypted && m_protectedLocking)
    return;
  if (!isActiveWriter(p_bufferId, p_writerKey) && !isWriterReady(p_bufferId))
    return;
  m_activeWriters[p_bufferId] =
      ActiveWriter{p_writerKey, std::move(p_callback), encrypted, std::move(p_ready)};
  notifyActiveWriterReady(p_bufferId, p_writerKey);
}

void BufferService::notifyActiveWriterReady(const QString &p_bufferId, quintptr p_writerKey) {
  // Cancellation can make an older dirty source capturable without a new markDirty().
  if (isActiveWriter(p_bufferId, p_writerKey) && !m_autoSaveTimer->isActive() &&
      m_dirtyBuffers.contains(p_bufferId) && isWriterReady(p_bufferId))
    m_autoSaveTimer->start();
}

void BufferService::unregisterActiveWriter(const QString &p_bufferId, quintptr p_writerKey) {
  const auto request = m_contentReplacements.value(m_replacementReservations.value(p_bufferId));
  if (request && request->hadWriter && request->writer.key == p_writerKey) {
    if (!request->dispatched && !request->finishing)
      request->cancelled->store(true);
    request->writer = {};
    request->hadWriter = false;
  }
  if (p_bufferId.isEmpty()) {
    return;
  }
  // Only unregister if this writer is the current active writer.
  auto it = m_activeWriters.find(p_bufferId);
  if (it != m_activeWriters.end() && it->key == p_writerKey) {
    m_activeWriters.erase(it);
  }
}

void BufferService::onAutoSaveTimerTick() {
  QElapsedTimer timer;
  timer.start();

  if (m_dirtyBuffers.isEmpty()) {
    m_autoSaveTimer->stop();
    return;
  }

  // A pending writer remains dirty but does not fail an autosave attempt or keep
  // the shared timer spinning. Other writers continue to save independently.
  const auto eligible = [this](const QString &id) {
    return !m_failedReplacements.contains(id) && !m_syncApplyReservedBuffers.contains(id) &&
           isWriterReady(id);
  };
  const auto dirtyBuffersCopy = m_dirtyBuffers;
  for (const auto &bufferId : dirtyBuffersCopy) {
    if (eligible(bufferId) && m_dirtyBuffers.remove(bufferId))
      executeSyncForBuffer(bufferId);
  }

  if (std::none_of(m_dirtyBuffers.cbegin(), m_dirtyBuffers.cend(), eligible)) {
    m_autoSaveTimer->stop();
  }

  qint64 elapsed = timer.elapsed();
  qCDebug(perfSave) << "[perf.save] tick_ms=" << elapsed;
}

bool BufferService::executeSyncForBuffer(const QString &p_bufferId, bool *p_snapshotOk) {
  if (p_snapshotOk)
    *p_snapshotOk = true;
  if (isContentReplacementActive(p_bufferId) || m_failedReplacements.contains(p_bufferId) ||
      m_syncApplyReservedBuffers.contains(p_bufferId))
    return false;
  QElapsedTimer timer;
  timer.start();

  // Virtual buffers have no file content to sync.
  if (m_virtualBufferIds.contains(p_bufferId)) {
    return true;
  }

  const auto policy = (m_bufferFlags.value(p_bufferId) & ForceAutoSave) != 0
                          ? AutoSavePolicy::AutoSave
                          : m_autoSavePolicy;
  if (const auto *state = memoryBufferState(p_bufferId)) {
    if (!pullActiveWriterContent(p_bufferId)) {
      if (p_snapshotOk)
        *p_snapshotOk = false;
      m_dirtyBuffers.insert(p_bufferId);
      emit bufferAutoSaveFailed(p_bufferId);
      return false;
    }
    // BackupFile has no filesystem target for memory content. Keep the shared
    // draft without acknowledging durability or nonexistent backup success.
    if (policy != AutoSavePolicy::AutoSave || !state->canSave || state->manualSaving)
      return true;
    m_dirtyBuffers.insert(p_bufferId);
    if (m_saveFailureCounts.value(p_bufferId) >= c_maxSaveFailures)
      return false;
    VxCoreError error;
    if (!enqueueMemorySave(p_bufferId, true, &error)) {
      emit saveError(p_bufferId, QString::fromUtf8(vxcore_error_message(error)));
      emit bufferAutoSaveFailed(p_bufferId);
    }
    return false; // Only completion may acknowledge persistence.
  }

  const auto writer = m_activeWriters.value(p_bufferId);
  if (!writer.callback) {
    // No active writer — content already synced from previous focus-loss.
    return true;
  }

  // None/Backup must never mutate core behind an admitted ordinary job.
  const bool ordinaryBusy = !writer.encrypted && ordinarySaveBusy(p_bufferId);
  if (ordinaryBusy && policy != AutoSavePolicy::AutoSave) {
    m_dirtyBuffers.insert(p_bufferId);
    if (p_snapshotOk)
      *p_snapshotOk = false;
    return false;
  }
  // No backend state read while an ordinary worker owns the buffer.
  if (!writer.encrypted && !ordinaryBusy) {
    BufferState state = BufferCoreService::getState(p_bufferId);
    if (state == BufferState::FileChanged || state == BufferState::FileMissing) {
      // An explicit Save in the external-change dialog must still capture the
      // editor; automatic sync is not allowed to resolve the conflict for it.
      m_dirtyBuffers.insert(p_bufferId);
      return false;
    }
  }

  // Actual service capture, with immutable writer/base/revision admission context.
  QString content;
  QString errorMessage;
  BufferSnapshotContext snapshot;
  const bool captured = writer.encrypted ? writer.fetch(&content, &errorMessage)
                                         : captureWriterSnapshot(p_bufferId, &content, &snapshot);
  if (!captured) {
    if (p_snapshotOk)
      *p_snapshotOk = false;
    // Timer ticks remove their dirty IDs before capture, so restore this one.
    m_dirtyBuffers.insert(p_bufferId);
    if (!m_autoSaveTimer->isActive())
      m_autoSaveTimer->start();
    if (!errorMessage.isEmpty())
      emit saveError(p_bufferId, errorMessage);
    emit bufferAutoSaveFailed(p_bufferId);
    return false;
  }
  if (writer.encrypted) {
    executeProtectedSync(protectedHandle(p_bufferId), content, currentRevision(p_bufferId));
    return false;
  }

  // Capture the revision tied to this snapshot (T6). markRevisionSaved on
  // completion advances lastSavedRevision and clears dirty iff it catches up
  // to current.
  const quint64 capturedRev = snapshot.editorRevision;

  switch (policy) {
  case AutoSavePolicy::None: {
    // Sync to in-memory vxcore buffer only — no disk write, fast.
    if (installWriterSnapshot(p_bufferId, encodeContent(p_bufferId, content), snapshot, false)) {
      emit bufferContentSynced(p_bufferId);
      emit bufferModifiedChanged(p_bufferId);
    } else {
      m_dirtyBuffers.insert(p_bufferId);
      if (p_snapshotOk)
        *p_snapshotOk = false;
      return false;
    }
    break;
  }

  case AutoSavePolicy::AutoSave: {
    if (m_saveFailureCounts.value(p_bufferId, 0) >= c_maxSaveFailures) {
      if (p_snapshotOk)
        *p_snapshotOk = false;
      return false;
    }
    // Avoid admitting a new automatic attempt while a prior attempt is already
    // in flight and at the failure cap boundary (failCount + 1 >= c_maxSaveFailures).
    if (ordinaryBusy && m_saveFailureCounts.value(p_bufferId, 0) + 1 >= c_maxSaveFailures) {
      m_dirtyBuffers.insert(p_bufferId);
      if (p_snapshotOk)
        *p_snapshotOk = false;
      return false;
    }
    QString notebookId;
    {
      QMutexLocker lock(&m_snapshotProvenance->mutex);
      notebookId = m_snapshotProvenance->buffers.value(p_bufferId).notebookId;
    }
    if (!m_saveQueue->enqueue(notebookId, p_bufferId, prepareTextForSave(p_bufferId, content),
                              capturedRev, m_bufferEncodings.value(p_bufferId), snapshot)) {
      // enqueueOrdinary() already queued snapshotFinished(saved=false), so
      // onSaveFinished() owns incrementing m_saveFailureCounts and re-marking
      // dirty iff failCount < c_maxSaveFailures.
      if (p_snapshotOk)
        *p_snapshotOk = false;
      return false;
    }
    emit bufferContentSynced(p_bufferId);
    break;
  }

  case AutoSavePolicy::BackupFile: {
    // Backup file does NOT contend with libgit2 (writes to .vswp, not the working tree)
    // and so remains inline. Still cheap (in-memory + sibling-file write).
    if (!installWriterSnapshot(p_bufferId, encodeContent(p_bufferId, content), snapshot, false)) {
      m_dirtyBuffers.insert(p_bufferId);
      if (p_snapshotOk)
        *p_snapshotOk = false;
      return false;
    }
    emit bufferContentSynced(p_bufferId);
    emit bufferModifiedChanged(p_bufferId);

    if (m_saveFailureCounts.value(p_bufferId, 0) >= c_maxSaveFailures) {
      if (p_snapshotOk)
        *p_snapshotOk = false;
      return false;
    }
    if (ordinarySaveBusy(p_bufferId)) {
      m_dirtyBuffers.insert(p_bufferId);
      if (p_snapshotOk)
        *p_snapshotOk = false;
      return false;
    }
    bool backupOk = BufferCoreService::writeBackup(p_bufferId);
    if (backupOk) {
      qDebug() << "BufferService: backup written for buffer" << p_bufferId << "at"
               << BufferCoreService::getBackupPath(p_bufferId);
      m_saveFailureCounts.remove(p_bufferId);
      emit bufferAutoSaved(p_bufferId);
      emit bufferModifiedChanged(p_bufferId);
    } else {
      int failCount = m_saveFailureCounts.value(p_bufferId, 0) + 1;
      m_saveFailureCounts[p_bufferId] = failCount;
      qWarning() << "BufferService: BackupFile write failed for buffer" << p_bufferId << "(attempt"
                 << failCount << ")";
      emit bufferAutoSaveFailed(p_bufferId);
      if (failCount >= c_maxSaveFailures) {
        qWarning() << "BufferService: BackupFile aborted for buffer" << p_bufferId << "after"
                   << c_maxSaveFailures << "failures";
        emit bufferAutoSaveAborted(p_bufferId);
      } else {
        m_dirtyBuffers.insert(p_bufferId);
      }
    }
    break;
  }
  }

  qint64 elapsed = timer.elapsed();
  qCDebug(perfSave) << "[perf.save] execute_ms=" << elapsed;
  return true;
}

void BufferService::onSaveFinished(const QString &p_bufferId, quint64 p_revision, bool p_ok,
                                   const QString &p_errorMsg) {
  if (isContentReplacementActive(p_bufferId)) {
    if (p_ok)
      markRevisionSaved(p_bufferId, p_revision);
    return;
  }
  if (p_ok) {
    // T6: advances lastSavedRevision and clears dirty iff lastSaved == current.
    markRevisionSaved(p_bufferId, p_revision);
    m_saveFailureCounts.remove(p_bufferId);
    if (p_revision >= currentRevision(p_bufferId))
      emit bufferAutoSaved(p_bufferId);
    emit bufferModifiedChanged(p_bufferId);
  } else {
    int failCount = m_saveFailureCounts.value(p_bufferId, 0) + 1;
    m_saveFailureCounts[p_bufferId] = failCount;
    qWarning() << "BufferService: AutoSave failed for buffer" << p_bufferId << "(attempt"
               << failCount << "):" << p_errorMsg;
    emit saveError(p_bufferId, p_errorMsg);
    emit bufferAutoSaveFailed(p_bufferId);
    if (failCount >= c_maxSaveFailures) {
      qWarning() << "BufferService: AutoSave aborted for buffer" << p_bufferId << "after"
                 << c_maxSaveFailures << "failures";
      emit bufferAutoSaveAborted(p_bufferId);
    } else {
      // Re-mark dirty so the next timer tick retries.
      m_dirtyBuffers.insert(p_bufferId);
      if (!m_autoSaveTimer->isActive()) {
        m_autoSaveTimer->start();
      }
    }
  }
}

void BufferService::executeProtectedSync(const Buffer2 &p_buffer, const QString &p_content,
                                         quint64 p_revision) {
  if (!p_buffer.isValid()) {
    return;
  }
  const QString &bufferId = p_buffer.m_bufferId;
  m_dirtyBuffers.insert(bufferId);
  if (m_saveFailureCounts.value(bufferId, 0) >= c_maxSaveFailures) {
    return;
  }
  if (p_buffer.isReadOnly()) {
    emit saveRejectedReadOnly(bufferId);
    return;
  }
  if (m_saveQueue->isProtectedBusy(bufferId) &&
      p_revision <= p_buffer.m_protectedState->lastQueuedRevision) {
    return;
  }
  VxCoreError error;
  if (m_autoSavePolicy == AutoSavePolicy::None) {
    error = withProtectedBuffer(p_buffer, true, [&]() {
      if (m_saveQueue->isProtectedBusy(bufferId)) {
        return VXCORE_ERR_INVALID_STATE;
      }
      VxCoreError status;
      BufferCoreService::setContentRaw(bufferId, encodeContent(bufferId, p_content), &status);
      return status;
    });
    if (error == VXCORE_OK) {
      if (currentRevision(bufferId) == p_revision) {
        m_dirtyBuffers.remove(bufferId);
      }
      emit bufferContentSynced(bufferId);
      emit bufferModifiedChanged(bufferId);
      return;
    }
  } else {
    auto lease = acquireProtectedLease(p_buffer, true, &error);
    if (lease && m_saveQueue->enqueueProtected(*this, p_buffer.nodeId().notebookId, lease,
                                               prepareTextForSave(bufferId, p_content), p_revision,
                                               m_bufferEncodings.value(bufferId),
                                               m_autoSavePolicy == AutoSavePolicy::BackupFile)) {
      p_buffer.m_protectedState->lastQueuedRevision = p_revision;
      emit bufferContentSynced(bufferId);
      return;
    }
    if (error == VXCORE_OK) {
      error = VXCORE_ERR_INVALID_STATE;
    }
  }
  onProtectedSaveFinished(bufferId, p_buffer.m_protectedState->generation, p_revision,
                          m_autoSavePolicy == AutoSavePolicy::BackupFile, int(error));
}

void BufferService::onProtectedSaveFinished(const QString &p_bufferId, quint64 p_generation,
                                            quint64 p_revision, bool p_backup, int p_error) {
  const auto buffer = protectedHandle(p_bufferId);
  if (!buffer.isValid() || buffer.m_protectedState->generation != p_generation) {
    emit protectedSaveFinished(p_bufferId, p_generation, p_revision, p_backup,
                               int(VXCORE_ERR_INVALID_STATE));
    return;
  }
  if (p_error == VXCORE_OK) {
    if (p_backup) {
      if (currentRevision(p_bufferId) == p_revision) {
        m_dirtyBuffers.remove(p_bufferId);
      }
    } else {
      markRevisionSaved(p_bufferId, p_revision);
    }
    m_saveFailureCounts.remove(p_bufferId);
    if (p_revision >= currentRevision(p_bufferId))
      emit bufferAutoSaved(p_bufferId);
    emit bufferModifiedChanged(p_bufferId);
  } else {
    // Failure never clears dirty editor state, including when retries stop.
    m_dirtyBuffers.insert(p_bufferId);
    const int failures = m_saveFailureCounts.value(p_bufferId, 0) + 1;
    m_saveFailureCounts.insert(p_bufferId, failures);
    emit saveError(p_bufferId, QString::fromUtf8(vxcore_error_message(VxCoreError(p_error))));
    emit bufferAutoSaveFailed(p_bufferId);
    if (failures >= c_maxSaveFailures) {
      emit bufferAutoSaveAborted(p_bufferId);
    } else if (!m_autoSaveTimer->isActive()) {
      m_autoSaveTimer->start();
    }
  }
  emit protectedSaveFinished(p_bufferId, p_generation, p_revision, p_backup, p_error);
}
