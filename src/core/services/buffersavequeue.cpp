// BufferSaveQueue
//
// Thread-safety notes:
//   libs/vxcore/src/core/buffer.cpp does NOT carry a per-buffer mutex — concurrent
//   setContentRaw/saveBuffer calls on the same vxcore buffer would race. Adding a
//   mutex inside vxcore was explicitly rejected (T5 plan): it would change vxcore
//   semantics and risk deadlock with EventManager::Emit listeners running under
//   that lock.
//
//   Mitigation owned here: a TWO-LEVEL serialisation scheme.
//     - FIFO key: composite (notebookId, bufferId). Per-buffer serialisation
//       guarantees no two workers ever run setContentRaw/saveBuffer on the same
//       vxcore buffer concurrently — even when multiple buffers live inside one
//       notebook.
//     - Gate key: notebookId (NotebookIoGate). Preserves the cross-actor
//       working-tree contract (save vs. git-stage) without over-serialising
//       sibling buffers.

#include "buffersavequeue.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QMutexLocker>
#include <QSet>
#include <QTextCodec>
#include <QThread>
#include <QThreadPool>

#include "buffer2.h"
#include "buffercoreservice.h"

#include "ibuffercoreservice.h"
#include "notebookiogate.h"

using namespace vnotex;

namespace {
Q_LOGGING_CATEGORY(bufferSaveQueueLog, "vnote.buffer.savequeue")

// Encode text with the named codec, falling back to UTF-8 when the name is
// empty or unknown. Mirrors BufferService::encodeContent so the async save
// path and the inline sync paths stay byte-symmetric.
QByteArray encodeWith(const QString &p_encoding, const QString &p_text) {
  if (!p_encoding.isEmpty()) {
    if (QTextCodec *codec = QTextCodec::codecForName(p_encoding.toUtf8())) {
      return codec->fromUnicode(p_text);
    }
  }
  return p_text.toUtf8();
}
} // namespace

struct BufferSaveQueue::ProtectedQueue {
  struct Job {
    BufferCoreService *coreService = nullptr;
    QString notebookId;
    std::shared_ptr<ProtectedBufferLease> lease;
    QString content;
    quint64 revision = 0;
    QString encoding;
    bool backup = false;
    QByteArray rawContent;
    bool raw = false;
    std::function<void(int)> finished;
    int gateTimeoutMs = -1;
  };
  mutable QMutex mutex;
  QWaitCondition drained;
  QHash<QString, QQueue<Job>> pending;
  QSet<QString> running;
};

struct BufferSaveQueue::ContentQueue {
  struct Job {
    std::function<int()> execute;
    std::function<void(int)> complete;
  };
  QHash<QString, QQueue<Job>> pending;
  QSet<QString> running;
};

BufferSaveQueue::BufferSaveQueue(IBufferCoreService &p_coreService, NotebookIoGate &p_gate,
                                 QObject *p_parent)
    : QObject(p_parent), m_coreService(p_coreService), m_gate(p_gate) {}

BufferSaveQueue::~BufferSaveQueue() {
  // No worker may outlive the queue, gate, or core/context, even after a prior
  // bounded shutdown timed out. This joins ordinary, exact, and protected jobs.
  shutdown(-1);
}

QString BufferSaveQueue::compositeKey(const QString &p_notebookId, const QString &p_bufferId) {
  return p_notebookId + QStringLiteral("::") + p_bufferId;
}

bool BufferSaveQueue::enqueue(const QString &p_notebookId, const QString &p_bufferId,
                              const QString &p_content, quint64 p_revision,
                              const QString &p_encoding, BufferSnapshotContext p_context) {
  SaveJob job;
  job.notebookId = p_notebookId;
  job.bufferId = p_bufferId;
  job.content = p_content;
  job.revision = p_revision;
  job.encoding = p_encoding;
  job.context = p_context;
  job.context.editorRevision = p_revision;
  return enqueueOrdinary(std::move(job));
}

bool BufferSaveQueue::enqueueRaw(const QString &p_notebookId, const QString &p_bufferId,
                                 const QByteArray &p_content, quint64 p_revision,
                                 BufferSnapshotContext p_context) {
  SaveJob job;
  job.notebookId = p_notebookId;
  job.bufferId = p_bufferId;
  job.rawContent = p_content;
  job.raw = true;
  job.revision = p_revision;
  job.context = p_context;
  job.context.editorRevision = p_revision;
  return enqueueOrdinary(std::move(job));
}

bool BufferSaveQueue::enqueueOrdinary(SaveJob p_job) {
  if (m_coreService.isBufferReadOnly(p_job.bufferId)) {
    emit saveRejectedReadOnly(p_job.bufferId);
    BufferSnapshotResult result;
    result.error = QStringLiteral("Buffer is read-only.");
    emitSnapshotFinishedQueued(p_job, result);
    return false;
  }
  if (m_coreService.supportsPreparedSnapshots(p_job.bufferId)) {
    QString error;
    if (!m_coreService.captureSnapshotBindings(
            p_job.bufferId, p_job.raw ? &p_job.rawContent : nullptr,
            p_job.raw ? nullptr : &p_job.content, p_job.context, &error)) {
      BufferSnapshotResult result;
      result.error = error;
      emitSnapshotFinishedQueued(p_job, result);
      return false;
    }
  }
  const QString key = compositeKey(p_job.notebookId, p_job.bufferId);
  SaveJob superseded;
  bool hasSuperseded = false;
  bool needLaunch = false;
  {
    QMutexLocker locker(&m_mutex);
    if (m_stopping || m_running.value(key, JobType::Ordinary) == JobType::Replacement) {
      BufferSnapshotResult result;
      result.error = QStringLiteral("Save queue is unavailable.");
      emitSnapshotFinishedQueued(p_job, result);
      return false;
    }
    auto sameSnapshot = [&](const BufferSnapshotContext &p_existing) {
      return p_job.context.writerToken != 0 &&
             p_existing.writerToken == p_job.context.writerToken &&
             p_existing.bufferEpoch == p_job.context.bufferEpoch &&
             p_existing.editorRevision == p_job.revision;
    };
    const auto running = m_runningSnapshots.constFind(key);
    auto pending = m_pending.find(key);
    if ((running != m_runningSnapshots.constEnd() && sameSnapshot(*running)) ||
        (pending != m_pending.end() && sameSnapshot(pending->context)))
      return true;
    if (pending != m_pending.end()) {
      superseded = std::move(pending.value());
      hasSuperseded = true;
    }
    m_pending.insert(key, p_job);
    if (!m_running.contains(key)) {
      m_running.insert(key, JobType::Ordinary);
      m_runningBufferIds.insert(key, p_job.bufferId);
      ++m_inFlightCount;
      needLaunch = true;
    }
  }
  if (hasSuperseded)
    emitFinishedQueued(superseded.bufferId, superseded.revision, true, QString());
  QMetaObject::invokeMethod(
      this, [this, id = p_job.bufferId]() { emit ordinaryStateChanged(id); }, Qt::QueuedConnection);
  if (needLaunch) {
    if (m_coreService.supportsPreparedSnapshots(p_job.bufferId))
      postOwnerWork([this, key]() { startPrepared(key); });
    else
      QThreadPool::globalInstance()->start([this, key]() { runWorker(key); });
  }
  return true;
}

void BufferSaveQueue::postOwnerWork(std::function<void()> p_work) {
  {
    QMutexLocker lock(&m_mutex);
    ++m_ownerWorkPending;
  }
  QMetaObject::invokeMethod(
      this,
      [this, work = std::move(p_work)]() mutable {
        {
          QMutexLocker lock(&m_mutex);
          --m_ownerWorkPending;
        }
        work();
      },
      Qt::QueuedConnection);
  QMutexLocker lock(&m_mutex);
  // Shutdown may need to deliver this object's queued owner phases itself.
  m_drained.wakeAll();
}

void BufferSaveQueue::startPrepared(const QString &p_key) {
  SaveJob job;
  {
    QMutexLocker lock(&m_mutex);
    auto pending = m_pending.find(p_key);
    if (pending == m_pending.end()) {
      m_running.remove(p_key);
      m_runningSnapshots.remove(p_key);
      m_runningBufferIds.remove(p_key);
      --m_inFlightCount;
      m_drained.wakeAll();
      return;
    }
    job = std::move(pending.value());
    m_pending.erase(pending);
    m_runningSnapshots.insert(p_key, job.context);
  }

  PreparedBufferSnapshot prepared;
  try {
    const auto bytes = job.raw ? job.rawContent : encodeWith(job.encoding, job.content);
    prepared = m_coreService.prepareSnapshot(job.bufferId, bytes, job.raw ? nullptr : &job.content,
                                             job.context);
  } catch (const std::exception &error) {
    prepared.failure.error = QString::fromUtf8(error.what());
  } catch (...) {
    prepared.failure.error = QStringLiteral("Preparing the save failed.");
  }
  if (!prepared.execute) {
    finishPrepared(p_key, job, prepared.failure);
    return;
  }
  QThreadPool::globalInstance()->start(
      [this, key = p_key, job = std::move(job), prepared = std::move(prepared)]() mutable {
        BufferSnapshotResult result;
        try {
          NotebookIoGate::ScopedLock gate(m_gate, job.notebookId);
          result = prepared.execute();
        } catch (const std::exception &error) {
          result.error = QString::fromUtf8(error.what());
        } catch (...) {
          result.error = QStringLiteral("Saving the note failed.");
        }
        // Never wait for the GUI while holding the notebook gate.
        postOwnerWork([this, key, job = std::move(job), prepared = std::move(prepared),
                       result = std::move(result)]() mutable {
          if (prepared.complete) {
            try {
              result = prepared.complete(std::move(result));
            } catch (const std::exception &error) {
              result.saved = false;
              result.error = QString::fromUtf8(error.what());
            } catch (...) {
              result.saved = false;
              result.error = QStringLiteral("Completing the note save failed.");
            }
          }
          finishPrepared(key, job, std::move(result));
        });
      });
}

void BufferSaveQueue::finishPrepared(const QString &p_key, const SaveJob &p_job,
                                     BufferSnapshotResult p_result) {
  bool next = false;
  {
    QMutexLocker lock(&m_mutex);
    m_runningSnapshots.remove(p_key);
    next = m_pending.contains(p_key);
    if (!next) {
      m_running.remove(p_key);
      m_runningBufferIds.remove(p_key);
      --m_inFlightCount;
      m_drained.wakeAll();
    }
  }
  if (next)
    postOwnerWork([this, key = p_key]() { startPrepared(key); });
  emitSnapshotFinishedQueued(p_job, p_result);
  emitFinishedQueued(p_job.bufferId, p_job.revision, p_result.saved, p_result.error);
  if (p_result.installed && p_result.saved) {
    emit sourceSaved(p_job.bufferId, p_job.context.bufferEpoch, p_job.content, p_job.rawContent,
                     p_job.raw);
  }
}

bool BufferSaveQueue::enqueueReplacement(const QString &p_notebookId, const QString &p_bufferId,
                                         const QString &p_resolvedPath,
                                         const QByteArray &p_expectedFileSha256,
                                         const QByteArray &p_content, quint64 p_revision,
                                         const std::shared_ptr<std::atomic_bool> &p_cancelled,
                                         std::function<bool()> p_authorized,
                                         const QString &p_canonicalPath) {
  if (m_coreService.isBufferReadOnly(p_bufferId) || p_expectedFileSha256.size() != 32) {
    return false;
  }
  const QString key = compositeKey(p_notebookId, p_bufferId);
  {
    QMutexLocker locker(&m_mutex);
    if (m_stopping || m_running.contains(key) || m_pending.contains(key)) {
      return false;
    }
    SaveJob job;
    job.type = JobType::Replacement;
    job.notebookId = p_notebookId;
    job.bufferId = p_bufferId;
    job.rawContent = p_content;
    job.resolvedPath = p_resolvedPath;
    job.expectedFileSha256 = p_expectedFileSha256;
    job.revision = p_revision;
    job.cancelled = p_cancelled;
    job.authorized = std::move(p_authorized);
    job.canonicalPath =
        p_canonicalPath.isEmpty() ? QFileInfo(p_resolvedPath).canonicalFilePath() : p_canonicalPath;
    m_pending.insert(key, std::move(job));
    m_running.insert(key, JobType::Replacement);
    m_runningBufferIds.insert(key, p_bufferId);
    ++m_inFlightCount;
  }
  QThreadPool::globalInstance()->start([this, key]() { runWorker(key); });
  return true;
}

void BufferSaveQueue::runWorker(const QString &p_key) {
  for (;;) {
    SaveJob job;
    {
      QMutexLocker locker(&m_mutex);
      auto it = m_pending.find(p_key);
      if (it == m_pending.end()) {
        m_running.remove(p_key);
        m_runningSnapshots.remove(p_key);
        m_runningBufferIds.remove(p_key);
        if (m_inFlightCount > 0) {
          --m_inFlightCount;
        }
        if (m_inFlightCount == 0) {
          m_drained.wakeAll();
        }
        return;
      }
      job = std::move(it.value());
      m_pending.erase(it);
      if (job.type == JobType::Ordinary)
        m_runningSnapshots.insert(p_key, job.context);
    }

    BufferSnapshotResult result;
    QString errMsg;
    bool ok = false;
    bool contentChanged = false;

    try {
      // Acquire gate OUTSIDE m_mutex. Worker thread only.
      NotebookIoGate::ScopedLock lock(m_gate, job.notebookId);

      auto persist = [&](const QByteArray &p_bytes) {
        if (!m_coreService.setContentRaw(job.bufferId, p_bytes)) {
          errMsg = QStringLiteral("setContentRaw failed");
          return;
        }
        contentChanged = true;
        // Once memory has changed, cancellation must not abandon the save.
        if (!m_coreService.saveBuffer(job.bufferId)) {
          errMsg = QStringLiteral("saveBuffer failed");
        } else {
          ok = true;
        }
      };
      if (job.type == JobType::Replacement) {
        auto cancelled = [&]() { return job.cancelled && job.cancelled->load(); };
        auto matchesDisk = [&]() {
          const QFileInfo info(job.resolvedPath);
          if (job.canonicalPath.isEmpty() || info.canonicalFilePath() != job.canonicalPath ||
              !info.isFile() || !info.isWritable() || info.isSymbolicLink() || info.isJunction())
            return false;
          QFile file(job.resolvedPath);
          QCryptographicHash hash(QCryptographicHash::Sha256);
          return file.open(QIODevice::ReadOnly) && hash.addData(&file) &&
                 file.error() == QFileDevice::NoError && hash.result() == job.expectedFileSha256;
        };
        if (cancelled()) {
          errMsg = QStringLiteral("Replacement cancelled.");
        } else if (!matchesDisk()) {
          errMsg = QStringLiteral("The note changed on disk. Search again before replacing.");
        } else if (cancelled()) {
          // Hashing can take time; cancellation must still prevent installation.
          errMsg = QStringLiteral("Replacement cancelled.");
        } else if (job.authorized && !job.authorized()) {
          errMsg = QStringLiteral("Replacement authorization expired.");
        } else if (QFileInfo(job.resolvedPath).canonicalFilePath() != job.canonicalPath) {
          errMsg = QStringLiteral("The note path changed.");
        } else {
          persist(job.rawContent);
        }
      } else {
        result = m_coreService.saveSnapshot(
            job.bufferId, job.raw ? job.rawContent : encodeWith(job.encoding, job.content),
            job.context);
        contentChanged = result.installed;
        ok = result.saved;
        errMsg = result.error;
      }
    } catch (const std::exception &e) {
      errMsg = QStringLiteral("exception: ") + QString::fromUtf8(e.what());
    } catch (...) {
      errMsg = QStringLiteral("unknown exception");
    }

    if (job.type == JobType::Replacement) {
      QMutexLocker locker(&m_mutex);
      m_running.remove(p_key);
      m_runningBufferIds.remove(p_key);
      // Post before dropping worker accounting, so shutdown cannot destroy this
      // object between releasing the key and posting its terminal notification.
      QMetaObject::invokeMethod(
          this,
          [this, bufferId = job.bufferId, revision = job.revision, contentChanged, ok, errMsg,
           bytes = std::move(job.rawContent)]() {
            if (contentChanged && ok) {
              emit sourceSaved(bufferId, 0, {}, bytes, true);
            }
            emit replacementFinished(bufferId, revision, contentChanged, ok, errMsg);
          },
          Qt::QueuedConnection);
      --m_inFlightCount;
      if (m_inFlightCount == 0) {
        m_drained.wakeAll();
      }
      return;
    }
    {
      QMutexLocker locker(&m_mutex);
      m_runningSnapshots.remove(p_key);
      const bool finished = !m_pending.contains(p_key);
      if (finished) {
        m_running.remove(p_key);
        m_runningBufferIds.remove(p_key);
      }
      result.installed = contentChanged;
      result.saved = ok;
      result.error = errMsg;
      if (contentChanged && ok) {
        QMetaObject::invokeMethod(
            this,
            [this, id = job.bufferId, epoch = job.context.bufferEpoch,
             text = std::move(job.content), bytes = std::move(job.rawContent),
             raw = job.raw]() { emit sourceSaved(id, epoch, text, bytes, raw); },
            Qt::QueuedConnection);
      }
      emitSnapshotFinishedQueued(job, result);
      emitFinishedQueued(job.bufferId, job.revision, ok, errMsg);
      if (finished) {
        --m_inFlightCount;
        if (m_inFlightCount == 0)
          m_drained.wakeAll();
        return;
      }
    }
  }
}

void BufferSaveQueue::emitSnapshotFinishedQueued(const SaveJob &p_job,
                                                 const BufferSnapshotResult &p_result) {
  QMetaObject::invokeMethod(
      this,
      [this, id = p_job.bufferId, context = p_job.context, p_result]() {
        emit snapshotFinished(id, context.editorRevision, context.writerToken, context.bufferEpoch,
                              p_result.coreRevision, p_result.installed, p_result.saved,
                              p_result.error, p_result.errorCode);
        emit ordinaryStateChanged(id);
      },
      Qt::QueuedConnection);
}

BufferSaveQueue::OrdinaryState BufferSaveQueue::ordinaryState(const QString &p_bufferId) const {
  OrdinaryState state;
  QMutexLocker locker(&m_mutex);
  for (auto it = m_runningBufferIds.constBegin(); it != m_runningBufferIds.constEnd(); ++it) {
    if (it.value() != p_bufferId)
      continue;
    state.busy = true;
    state.replacement = m_running.value(it.key()) == JobType::Replacement;
    const auto running = m_runningSnapshots.constFind(it.key());
    if (running != m_runningSnapshots.constEnd())
      state.snapshots.append(*running);
    const auto pending = m_pending.constFind(it.key());
    if (pending != m_pending.constEnd() && pending->type == JobType::Ordinary)
      state.snapshots.append(pending->context);
  }
  return state;
}

void BufferSaveQueue::emitFinishedQueued(const QString &p_bufferId, quint64 p_revision, bool p_ok,
                                         const QString &p_errorMsg) {
  // Bounce to the owning thread; receivers must not see worker-thread emissions.
  QMetaObject::invokeMethod(
      this,
      [this, p_bufferId, p_revision, p_ok, p_errorMsg]() {
        emit saveFinished(p_bufferId, p_revision, p_ok, p_errorMsg);
      },
      Qt::QueuedConnection);
}

void BufferSaveQueue::prepareProtected() {
  if (!m_protectedQueue) {
    m_protectedQueue.reset(new ProtectedQueue);
  }
}

bool BufferSaveQueue::enqueueProtected(BufferCoreService &p_coreService,
                                       const QString &p_notebookId,
                                       const std::shared_ptr<ProtectedBufferLease> &p_lease,
                                       const QString &p_content, quint64 p_revision,
                                       const QString &p_encoding, bool p_backup,
                                       QByteArray *p_rawContent,
                                       std::function<void(int)> p_finished, int p_gateTimeoutMs) {
  if (!p_lease || !p_lease->isCurrent()) {
    return false;
  }
  const QString bufferId = p_lease->bufferId();
  bool launch = false;
  {
    QMutexLocker queueLock(&m_mutex);
    if (m_stopping) {
      return false;
    }
    // Publish the job before shutdown can stop acceptance and start draining.
    // BufferService also prepares this before any protected handle escapes.
    prepareProtected();
    QMutexLocker lock(&m_protectedQueue->mutex);
    ProtectedQueue::Job job;
    job.coreService = &p_coreService;
    job.notebookId = p_notebookId;
    job.lease = p_lease;
    job.content = p_content;
    job.revision = p_revision;
    job.encoding = p_encoding;
    job.backup = p_backup;
    if (p_rawContent) {
      job.rawContent = std::move(*p_rawContent);
      job.raw = true;
    }
    job.finished = std::move(p_finished);
    job.gateTimeoutMs = p_gateTimeoutMs;
    m_protectedQueue->pending[bufferId].enqueue(std::move(job));
    if (!m_protectedQueue->running.contains(bufferId)) {
      m_protectedQueue->running.insert(bufferId);
      launch = true;
    }
  }
  if (launch) {
    QThreadPool::globalInstance()->start([this, bufferId]() { runProtectedWorker(bufferId); });
  }
  return true;
}

void BufferSaveQueue::runProtectedWorker(const QString &p_bufferId) {
  for (;;) {
    ProtectedQueue::Job job;
    {
      QMutexLocker lock(&m_protectedQueue->mutex);
      auto it = m_protectedQueue->pending.find(p_bufferId);
      if (it == m_protectedQueue->pending.end() || it->isEmpty()) {
        if (it != m_protectedQueue->pending.end()) {
          m_protectedQueue->pending.erase(it);
        }
        m_protectedQueue->running.remove(p_bufferId);
        m_protectedQueue->drained.wakeAll();
        return;
      }
      job = it->dequeue();
    }
    VxCoreError error = VXCORE_ERR_INVALID_STATE;
    QByteArray bytes = std::move(job.rawContent);
    struct WipeBytes {
      QByteArray &bytes;
      ~WipeBytes() {
        volatile char *data = bytes.data();
        for (int i = 0; i < bytes.size(); ++i)
          data[i] = 0;
      }
    } wipe{bytes};
    try {
      auto persist = [&]() {
        if (!job.lease->isCurrent())
          return;
        if (!job.raw)
          bytes = encodeWith(job.encoding, job.content);
        if (job.coreService->setContentRaw(p_bufferId, bytes, &error)) {
          if (job.backup) {
            job.coreService->writeBackup(p_bufferId, &error);
          } else {
            job.coreService->saveBuffer(p_bufferId, &error);
          }
        }
      };
      if (job.gateTimeoutMs >= 0) {
        NotebookIoGate::ScopedTryLock gate(m_gate, job.notebookId, job.gateTimeoutMs);
        if (gate.isLocked())
          persist();
        else
          error = VXCORE_ERR_SYNC_IN_PROGRESS;
      } else {
        NotebookIoGate::ScopedLock gate(m_gate, job.notebookId);
        persist();
      }
    } catch (const std::bad_alloc &) {
      error = VXCORE_ERR_OUT_OF_MEMORY;
    } catch (...) {
      error = VXCORE_ERR_UNKNOWN;
    }
    // The lease covers delivery too: close/Lock All cannot discard this
    // generation before its actual persistence result has been accounted for.
    QMetaObject::invokeMethod(
        this,
        [this, lease = std::move(job.lease), revision = job.revision, backup = job.backup,
         finished = std::move(job.finished), error]() {
          const auto result = lease->isCurrent() ? error : VXCORE_ERR_INVALID_STATE;
          emit protectedSaveFinished(lease->bufferId(), lease->generation(), revision, backup,
                                     static_cast<int>(result));
          if (finished)
            finished(static_cast<int>(result));
        },
        Qt::QueuedConnection);
  }
}

bool BufferSaveQueue::enqueueContent(const QString &p_bufferId, std::function<int()> p_execute,
                                     std::function<void(int)> p_complete) {
  if (p_bufferId.isEmpty() || !p_execute || !p_complete)
    return false;
  bool launch = false;
  {
    QMutexLocker lock(&m_mutex);
    if (m_stopping)
      return false;
    if (!m_contentQueue)
      m_contentQueue = std::make_unique<ContentQueue>();
    m_contentQueue->pending[p_bufferId].enqueue({std::move(p_execute), std::move(p_complete)});
    if (!m_contentQueue->running.contains(p_bufferId)) {
      m_contentQueue->running.insert(p_bufferId);
      ++m_inFlightCount;
      launch = true;
    }
  }
  if (launch)
    QThreadPool::globalInstance()->start([this, p_bufferId]() { runContentWorker(p_bufferId); });
  return true;
}

void BufferSaveQueue::runContentWorker(const QString &p_bufferId) {
  for (;;) {
    ContentQueue::Job job;
    {
      QMutexLocker lock(&m_mutex);
      auto it = m_contentQueue->pending.find(p_bufferId);
      if (it == m_contentQueue->pending.end() || it->isEmpty()) {
        if (it != m_contentQueue->pending.end())
          m_contentQueue->pending.erase(it);
        m_contentQueue->running.remove(p_bufferId);
        --m_inFlightCount;
        if (!m_inFlightCount)
          m_drained.wakeAll();
        return;
      }
      job = it->dequeue();
    }
    int result = VXCORE_ERR_UNKNOWN;
    try {
      result = job.execute();
    } catch (const std::bad_alloc &) {
      result = VXCORE_ERR_OUT_OF_MEMORY;
    } catch (...) {
      result = VXCORE_ERR_UNKNOWN;
    }
    // Post before dropping worker accounting: shutdown cannot destroy the
    // queue until every accepted operation's owner-thread completion is queued.
    QMetaObject::invokeMethod(
        this, [complete = std::move(job.complete), result]() { complete(result); },
        Qt::QueuedConnection);
  }
}

bool BufferSaveQueue::isProtectedBusy(const QString &p_bufferId) const {
  if (!m_protectedQueue) {
    return false;
  }
  QMutexLocker lock(&m_protectedQueue->mutex);
  return m_protectedQueue->running.contains(p_bufferId);
}

bool BufferSaveQueue::drainProtected(int p_timeoutMs) {
  if (!m_protectedQueue) {
    return true;
  }
  QDeadlineTimer deadline(p_timeoutMs);
  QMutexLocker lock(&m_protectedQueue->mutex);
  while (!m_protectedQueue->running.isEmpty()) {
    if (!m_protectedQueue->drained.wait(&m_protectedQueue->mutex, deadline)) {
      return m_protectedQueue->running.isEmpty();
    }
  }
  return true;
}

bool BufferSaveQueue::isBusy(const QString &p_notebookId, const QString &p_bufferId) const {
  const QString key = compositeKey(p_notebookId, p_bufferId);
  QMutexLocker locker(&m_mutex);
  return m_pending.contains(key) || m_running.contains(key);
}

bool BufferSaveQueue::shutdown(int p_timeoutMs) {
  QDeadlineTimer deadline(p_timeoutMs);
  const bool ownerThread = QThread::currentThread() == thread();
  {
    QMutexLocker locker(&m_mutex);
    m_stopping = true;
    while (m_inFlightCount > 0 || m_ownerWorkPending > 0) {
      if (ownerThread) {
        locker.unlock();
        // Drain only admitted queue continuations, not user input or unrelated UI events.
        // This also works from aboutToQuit, where another nested event loop may not run.
        QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);
        locker.relock();
        if (m_inFlightCount == 0 && m_ownerWorkPending == 0)
          break;
        if (m_ownerWorkPending > 0)
          continue;
      }
      if (!m_drained.wait(&m_mutex, deadline) && m_inFlightCount > 0)
        return false;
    }
  }
  if (ownerThread)
    QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);
  return drainProtected(static_cast<int>(deadline.remainingTime()));
}
