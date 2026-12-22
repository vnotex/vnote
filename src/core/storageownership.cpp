#include "storageownership.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QThread>

#include <exception>
#include <filesystem>
#include <map>
#include <vector>

#include <vxcore/vxcore.h>

#ifdef Q_OS_WIN
#include <io.h>
#include <windows.h>
#else
#include <cerrno>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace vnotex;

namespace {
namespace fs = std::filesystem;

// Neither the executable location nor the selected profile may partition the lock namespace.
// Never unlink a lock file: another process can already have its inode open.
QString coordinationDirectory() {
#ifdef Q_OS_WIN
  const auto base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  if (base.isEmpty()) {
    return {};
  }
  const auto path = QDir(base).filePath(QStringLiteral("vnote-storage"));
  if (!QDir().mkpath(path)) {
    return {};
  }
#else
  const auto path = QStringLiteral("/tmp/vnote-storage-%1").arg(geteuid());
  const auto native = QFile::encodeName(path);
  if (::mkdir(native.constData(), 0700) != 0 && errno != EEXIST) {
    return {};
  }
  struct stat info;
  if (::lstat(native.constData(), &info) != 0 || !S_ISDIR(info.st_mode) ||
      info.st_uid != geteuid() || (info.st_mode & 0777) != 0700) {
    return {};
  }
#endif
  return path + QLatin1Char('/');
}

enum class Mode { Unlocked, Shared, Exclusive };

class FileLock {
public:
  explicit FileLock(const QString &p_path) : m_file(p_path) {}
  ~FileLock() { unlock(); }

  Mode mode() const { return m_mode; }

  static bool contended(const QString &p_path) {
    bool busy = false;
    FileLock probe(p_path);
    probe.lock(Mode::Shared, QDeadlineTimer(0), &busy);
    return busy;
  }

  bool lock(Mode p_mode, QDeadlineTimer p_deadline, bool *p_busy = nullptr) {
    if (m_mode == p_mode) {
      return true;
    }
    if (!m_file.isOpen()) {
      if (!m_file.open(QIODevice::ReadWrite | QIODevice::Unbuffered) || m_file.handle() < 0) {
        return false;
      }
      // Admissions can originate on worker threads. Only synchronous handle operations follow,
      // serialized by the owner, and destruction can be on a different thread.
      m_file.moveToThread(nullptr);
#ifdef Q_OS_WIN
      m_handle = reinterpret_cast<HANDLE>(_get_osfhandle(m_file.handle()));
      if (m_handle == INVALID_HANDLE_VALUE) {
        return false;
      }
#endif
    }
    if (!unlock()) {
      return false;
    }
    for (;;) {
#ifdef Q_OS_WIN
      OVERLAPPED offset{};
      const DWORD flags =
          LOCKFILE_FAIL_IMMEDIATELY | (p_mode == Mode::Exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0);
      const bool locked = LockFileEx(m_handle, flags, 0, 1, 0, &offset);
      if (!locked && GetLastError() != ERROR_LOCK_VIOLATION) {
        return false;
      }
#else
      const int flags = LOCK_NB | (p_mode == Mode::Exclusive ? LOCK_EX : LOCK_SH);
      const bool locked = ::flock(m_file.handle(), flags) == 0;
      if (!locked && errno != EWOULDBLOCK) {
        return false;
      }
#endif
      if (locked) {
        m_mode = p_mode;
        return true;
      }
      const auto remaining = p_deadline.remainingTime();
      if (!remaining) {
        if (p_busy)
          *p_busy = true;
        return false;
      }
      QThread::msleep(static_cast<unsigned long>(qMin<qint64>(remaining, 10)));
    }
  }

private:
  bool unlock() {
    if (m_mode == Mode::Unlocked) {
      return true;
    }
#ifdef Q_OS_WIN
    OVERLAPPED offset{};
    if (!UnlockFileEx(m_handle, 0, 1, 0, &offset)) {
      return false;
    }
#else
    if (::flock(m_file.handle(), LOCK_UN) != 0) {
      return false;
    }
#endif
    m_mode = Mode::Unlocked;
    return true;
  }

  QFile m_file;
  Mode m_mode = Mode::Unlocked;
#ifdef Q_OS_WIN
  HANDLE m_handle = INVALID_HANDLE_VALUE;
#endif
};

using Locks = std::map<QString, FileLock>;
using Requests = std::map<QString, Mode>;

QString pathKey(const fs::path &p_path) {
  auto key = QDir::fromNativeSeparators(QFileInfo(p_path).filePath());
#ifdef Q_OS_MACOS
  key = key.normalized(QString::NormalizationForm_C);
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
  key = key.toCaseFolded();
#endif
  return key;
}
} // namespace

struct StorageOwnership::State {
  explicit State(Role p_role) : m_role(p_role), m_directory(coordinationDirectory()) {}

  static fs::path canonicalPath(const QString &p_path) {
    if (p_path.isEmpty() || p_path.contains(QChar::Null)) {
      return {};
    }
    // Resolve symlinks/junctions in the existing prefix even for a not-yet-created destination.
    std::error_code error;
    const auto absolute = fs::absolute(QFileInfo(p_path).filesystemFilePath(), error);
    if (error) {
      return {};
    }
    auto path = fs::weakly_canonical(absolute, error);
    if (error || !path.is_absolute()) {
      return {};
    }
    if (path.has_relative_path() && !path.has_filename()) {
      path = path.parent_path();
    }
    return path;
  }

  bool request(const fs::path &path, Requests &p_requests) const {
    if (path.empty())
      return false;

    auto prefix = path.root_path();
    const auto relative = path.relative_path();
    auto next = relative.begin();
    for (;;) {
      const auto key = pathKey(prefix);
      const auto held = m_claims.find(key);
      if (held != m_claims.end() && held->second.mode() == Mode::Exclusive) {
        return true;
      }
      if (next == relative.end()) {
        p_requests[key] = Mode::Exclusive;
        return true;
      }
      if (held == m_claims.end()) {
        const auto request = p_requests.try_emplace(key, Mode::Shared);
        if (request.first->second == Mode::Exclusive) {
          return true;
        }
      }
      prefix /= *next++;
    }
  }

  bool acquire(const fs::path &p_path, const fs::path *p_local = nullptr) {
    const QDeadlineTimer deadline(m_role == Role::Desktop ? 5000 : 0, Qt::PreciseTimer);
    if (m_role == Role::Desktop) {
      if (!m_mutex.tryLock(deadline)) {
        return false;
      }
    } else {
      m_mutex.lock();
    }
    const auto unlock = qScopeGuard([this] { m_mutex.unlock(); });
    Requests requests;
    if (m_directory.isEmpty() || !m_failedAdmission.empty() || !request(p_path, requests) ||
        (p_local && !request(*p_local, requests))) {
      return false;
    }

    // Take all admission locks in path order before attempting ownership. A waiting desktop
    // retains its intent across retries, excluding new overlapping CLI operations. Existing
    // owners need no admission lock to keep using their claims or release them.
    Locks gates;
    Locks pending;
    // A desktop retains admission gates for its lifetime, so another desktop fails
    // promptly at the gate. Only bounded local commands can hold the claim behind it.
    std::vector<FileLock *> promotions;
    for (const auto &[path, mode] : requests) {
      const auto hash = QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256);
      const auto name = m_directory + QString::fromLatin1(hash.toHex());
      // Promotion may release a shared gate: our shared claim still protects all
      // previously admitted descendants until the exclusive gate is acquired.
      m_desktopGates.erase(path);
      auto &gate = gates.try_emplace(path, name + QStringLiteral(".gate")).first->second;
      if (!gate.lock(mode, deadline)) {
        return false;
      }
      const auto held = m_claims.find(path);
      if (held == m_claims.end()) {
        pending.try_emplace(path, name + QStringLiteral(".lock"));
      } else {
        promotions.push_back(&held->second);
      }
    }
    // Cover the longest CLI deadline (300s) plus teardown, without giving queued
    // commands a chance to reacquire the tree ahead of a starting desktop.
    const auto handoff = m_starting ? QDeadlineTimer(305000, Qt::PreciseTimer) : deadline;
    for (auto &[path, file] : pending) {
      if (!file.lock(gates.at(path).mode(), handoff)) {
        return false;
      }
    }

    // A previously admitted descendant already holds this ancestor shared. Neither native
    // primitive provides atomic conversion. The exclusive gate protects the entire switch,
    // including restoration of *all* original shared locks if any promotion fails.
    for (auto *file : promotions) {
      if (!file->lock(Mode::Exclusive, handoff)) {
        for (auto *original : promotions) {
          if (!original->lock(Mode::Shared, QDeadlineTimer(0))) {
            // A native error during restoration: retain the gates and fail closed until teardown.
            m_failedAdmission.swap(gates);
            break;
          }
        }
        return false;
      }
    }
    m_claims.merge(pending);
    if (m_role == Role::Desktop) {
      m_desktopGates.merge(gates);
    }
    if (p_local) {
      m_hasProfile = true;
    }
    return true;
  }

  const Role m_role;
  const QString m_directory;
  QMutex m_mutex;
  bool m_hasProfile = false;
  bool m_starting = m_role == Role::Desktop;
  Locks m_desktopGates;
  Locks m_claims;
  Locks m_failedAdmission;
  QString m_profile;
  std::unique_ptr<FileLock> m_desktop;
  std::unique_ptr<FileLock> m_listener;
};

StorageOwnership::StorageOwnership(Role p_role) : m_state(std::make_unique<State>(p_role)) {}

StorageOwnership::~StorageOwnership() = default;

bool StorageOwnership::acquireProfile(const QString &p_app, const QString &p_local) {
  const auto app = State::canonicalPath(p_app);
  const auto local = State::canonicalPath(p_local);
  if (m_state->m_directory.isEmpty() || app.empty() || local.empty())
    return false;
  const auto key = pathKey(app).toUtf8() + '\0' + pathKey(local).toUtf8();
  m_state->m_profile =
      m_state->m_directory +
      QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex());
  if (!m_state->acquire(app, &local))
    return false;
  if (m_state->m_role == Role::Desktop) {
    auto lease = std::make_unique<FileLock>(m_state->m_profile + QStringLiteral(".desktop"));
    if (!lease->lock(Mode::Exclusive, QDeadlineTimer(5000)))
      return false;
    m_state->m_desktop = std::move(lease);
  }
  return true;
}

bool StorageOwnership::desktopOwnsProfile() const {
  return !m_state->m_profile.isEmpty() &&
         FileLock::contended(m_state->m_profile + QStringLiteral(".desktop"));
}

bool StorageOwnership::advertiseEndpoint(const QString &p_url, const QString &p_instance,
                                         const QByteArray &p_listenerKey) {
  withdrawEndpoint();
  if (!m_state->m_desktop)
    return false;
  // The descriptor may outlive a crash. Publish the OS lease last and retire
  // it before stopping the server; an unlocked descriptor never selects HTTP.
  QSaveFile descriptor(m_state->m_profile + QStringLiteral(".endpoint"));
  const auto bytes = p_url.toLatin1() + '\n' + p_instance.toLatin1() + '\n' + p_listenerKey.toHex();
  if (!descriptor.open(QIODevice::WriteOnly) ||
      !descriptor.setPermissions(QFile::ReadOwner | QFile::WriteOwner) ||
      descriptor.write(bytes) != bytes.size() || !descriptor.commit())
    return false;
  auto lease = std::make_unique<FileLock>(m_state->m_profile + QStringLiteral(".listener"));
  if (!lease->lock(Mode::Exclusive, QDeadlineTimer(5000)))
    return false;
  m_state->m_listener = std::move(lease);
  return true;
}

void StorageOwnership::withdrawEndpoint() { m_state->m_listener.reset(); }

QByteArray StorageOwnership::advertisedEndpoint() const {
  if (m_state->m_profile.isEmpty() ||
      !FileLock::contended(m_state->m_profile + QStringLiteral(".listener")))
    return {};
  QFile file(m_state->m_profile + QStringLiteral(".endpoint"));
  if (!file.open(QIODevice::ReadOnly) || file.size() > 256)
    return {};
  return file.read(256);
}

bool StorageOwnership::attach(VxCoreContextHandle p_context) {
  {
    QMutexLocker locker(&m_state->m_mutex);
    if (!m_state->m_hasProfile) {
      return false;
    }
  }
  const auto admit = [](const char *p_root, void *p_opaque) noexcept -> int {
    try {
      return static_cast<StorageOwnership *>(p_opaque)->reserveRoot(QString::fromUtf8(p_root)) ? 1
                                                                                               : 0;
    } catch (const std::exception &) {
      // In particular, allocation failure must not unwind through the native callback.
      return 0;
    }
  };
  return vxcore_context_set_notebook_admission(p_context, admit, this) == VXCORE_OK;
}

void StorageOwnership::startupComplete() {
  QMutexLocker locker(&m_state->m_mutex);
  m_state->m_starting = false;
}

bool StorageOwnership::reserveRoot(const QString &p_root) {
  return m_state->acquire(State::canonicalPath(p_root));
}
