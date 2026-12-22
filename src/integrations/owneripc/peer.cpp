#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "peer.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QScopeGuard>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_LINUX) || defined(Q_OS_MACOS) || defined(Q_OS_FREEBSD) ||                       \
    defined(Q_OS_OPENBSD) || defined(Q_OS_NETBSD) || defined(Q_OS_DRAGONFLY)
#define VNOTE_UNIX_PEERCRED
#include <cerrno>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace vnotex::owneripc {
namespace {
#ifdef Q_OS_WIN
QByteArray processIdentity(HANDLE p_process, const ULONG *p_pipeSession = nullptr) {
  HANDLE token = nullptr;
  if (!OpenProcessToken(p_process, TOKEN_QUERY, &token)) {
    return {};
  }
  const auto closeToken = qScopeGuard([token] { CloseHandle(token); });
  struct {
    TOKEN_USER user;
    BYTE sid[SECURITY_MAX_SID_SIZE];
  } account;
  struct {
    TOKEN_MANDATORY_LABEL label;
    BYTE sid[SECURITY_MAX_SID_SIZE];
  } integrity;
  DWORD size = 0;
  DWORD session = 0;
  if (!GetTokenInformation(token, TokenSessionId, &session, sizeof(session), &size) ||
      (p_pipeSession && session != *p_pipeSession) ||
      !GetTokenInformation(token, TokenUser, &account, sizeof(account), &size) ||
      !GetTokenInformation(token, TokenIntegrityLevel, &integrity, sizeof(integrity), &size)) {
    return {};
  }
  const auto user = account.user.User.Sid;
  const auto level = integrity.label.Label.Sid;
  if (!IsValidSid(user) || !IsValidSid(level)) {
    return {};
  }
  // The binary SIDs are self-delimiting. Never accept a different logon session or integrity level.
  QByteArray identity;
  identity.reserve(sizeof(session) + GetLengthSid(user) + GetLengthSid(level));
  identity.append(reinterpret_cast<const char *>(&session), sizeof(session));
  identity.append(static_cast<const char *>(user), GetLengthSid(user));
  identity.append(static_cast<const char *>(level), GetLengthSid(level));
  return identity;
}

QString pipePath(const QString &p_name) { return QStringLiteral("\\\\.\\pipe\\") + p_name; }

#elif defined(VNOTE_UNIX_PEERCRED)
QString socketDirectory() {
  // A short, application-independent path also fits macOS's sockaddr_un.
  return QStringLiteral("/tmp/vnote-owner-%1").arg(geteuid());
}

bool privateDirectory(const QString &p_path) {
  const auto path = QFile::encodeName(p_path);
  if (::mkdir(path.constData(), 0700) != 0 && errno != EEXIST) {
    return false;
  }
  struct stat info;
  return ::lstat(path.constData(), &info) == 0 && S_ISDIR(info.st_mode) &&
         info.st_uid == geteuid() && (info.st_mode & 0777) == 0700;
}

bool prepareSocket(const QString &p_name) {
  const auto path = QFile::encodeName(p_name);
  struct stat before;
  if (::lstat(path.constData(), &before) != 0) {
    return errno == ENOENT;
  }
  if (!S_ISSOCK(before.st_mode) || before.st_uid != geteuid() || before.st_nlink != 1) {
    return false;
  }
  // Only an immediate refusal indicates a stale socket; a busy listener is not stale.
  QLocalSocket probe;
  probe.connectToServer(p_name);
  struct stat after;
  return probe.state() == QLocalSocket::UnconnectedState &&
         probe.error() == QLocalSocket::ConnectionRefusedError &&
         ::lstat(path.constData(), &after) == 0 && before.st_dev == after.st_dev &&
         before.st_ino == after.st_ino && S_ISSOCK(after.st_mode) &&
         ::unlink(path.constData()) == 0;
}
#endif
} // namespace

QByteArray currentIdentity() {
#ifdef Q_OS_WIN
  return processIdentity(GetCurrentProcess());
#elif defined(VNOTE_UNIX_PEERCRED)
  return QByteArray::number(geteuid());
#else
  return {};
#endif
}

QByteArray peerIdentity(QLocalSocket &p_socket, bool p_serverSide) {
  if (p_socket.state() != QLocalSocket::ConnectedState || !p_socket.isValid()) {
    return {};
  }
#ifdef Q_OS_WIN
  const auto pipe = reinterpret_cast<HANDLE>(p_socket.socketDescriptor());
  if (p_serverSide) {
    // A remote client can report a PID that happens to exist locally. Only this exact
    // result identifies a local connection, not a matching hostname or any other error.
    WCHAR computer[MAX_COMPUTERNAME_LENGTH + 1];
    if (GetNamedPipeClientComputerNameW(pipe, computer, sizeof(computer)) ||
        GetLastError() != ERROR_PIPE_LOCAL) {
      return {};
    }
  }
  const auto getPid = p_serverSide ? GetNamedPipeClientProcessId : GetNamedPipeServerProcessId;
  const auto getSession = p_serverSide ? GetNamedPipeClientSessionId : GetNamedPipeServerSessionId;
  ULONG pid = 0;
  ULONG session = 0;
  if (!getPid(pipe, &pid) || !pid || !getSession(pipe, &session)) {
    return {};
  }
  // Pin the process during verification; do not impersonate the pipe client.
  const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
  if (!process) {
    return {};
  }
  const auto closeProcess = qScopeGuard([process] { CloseHandle(process); });
  auto identity = processIdentity(process, &session);
  ULONG confirmedPid = 0;
  if (!getPid(pipe, &confirmedPid) || confirmedPid != pid ||
      WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
    return {};
  }
  return identity;
#else
  Q_UNUSED(p_serverSide);
#if defined(Q_OS_LINUX) && defined(SO_PEERCRED)
  struct ucred peer;
  socklen_t size = sizeof(peer);
  if (::getsockopt(int(p_socket.socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 &&
      size == sizeof(peer) && peer.pid > 0) {
    return QByteArray::number(peer.uid);
  }
#elif defined(VNOTE_UNIX_PEERCRED) && !defined(Q_OS_LINUX)
  uid_t uid;
  gid_t gid;
  if (::getpeereid(int(p_socket.socketDescriptor()), &uid, &gid) == 0) {
    return QByteArray::number(uid);
  }
#endif
  return {};
#endif
}

QString endpointName(const QString &p_appDir) {
  auto key = currentIdentity();
  if (key.isEmpty() || p_appDir.isEmpty()) {
    return {};
  }
  const QDir app(p_appDir);
  if (QFileInfo(app.filePath(QStringLiteral("config"))).isDir()) {
    const auto portable = app.canonicalPath();
    if (portable.isEmpty()) {
      return {};
    }
    key.append('\0').append(portable.toUtf8());
  }
  const auto hash =
      QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex());
#ifdef VNOTE_UNIX_PEERCRED
  return socketDirectory() + QLatin1Char('/') + hash;
#else
  return QStringLiteral("vnote-owner-") + hash;
#endif
}

bool connectToServer(QLocalSocket &p_socket, const QString &p_name, QDeadlineTimer p_deadline) {
  if (p_name.isEmpty() || p_deadline.hasExpired()) {
    return false;
  }
#ifdef Q_OS_WIN
  // Qt's default pipe open allows impersonation and can wait five seconds per attempt.
  const auto path = pipePath(p_name);
  const auto name = reinterpret_cast<LPCWSTR>(path.utf16());
  while (!p_deadline.hasExpired()) {
    const auto pipe = CreateFileW(
        name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (pipe != INVALID_HANDLE_VALUE) {
      // A client handle opens in byte-read mode. Qt takes ownership on adoption.
      if (!p_socket.setSocketDescriptor(reinterpret_cast<qintptr>(pipe))) {
        CloseHandle(pipe);
        return false;
      }
      return p_socket.state() == QLocalSocket::ConnectedState;
    }
    if (GetLastError() != ERROR_PIPE_BUSY) {
      return false;
    }
    const auto remaining = p_deadline.remainingTime();
    if (!remaining || !WaitNamedPipeW(name, DWORD(remaining))) {
      return false;
    }
  }
  return false;
#elif defined(VNOTE_UNIX_PEERCRED)
  p_socket.connectToServer(p_name);
  return p_socket.waitForConnected(int(p_deadline.remainingTime()));
#else
  Q_UNUSED(p_socket);
  return false;
#endif
}

bool listen(QLocalServer &p_server, const QString &p_name, std::unique_ptr<QLockFile> &p_lock) {
  if (p_name.isEmpty() || p_name.contains(QChar::Null) || p_lock || p_server.isListening()) {
    return false;
  }
  QString lockPath;
#ifdef Q_OS_WIN
  const auto dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  if (dir.isEmpty() || p_name.contains(QLatin1Char('/')) || p_name.contains(QLatin1Char('\\'))) {
    return false;
  }
  lockPath = QDir(dir).filePath(p_name + QStringLiteral(".lock"));
#elif defined(VNOTE_UNIX_PEERCRED)
  const auto dir = socketDirectory();
  if (QFileInfo(p_name).path() != dir || !privateDirectory(dir)) {
    return false;
  }
  lockPath = p_name + QStringLiteral(".lock");
#else
  return false;
#endif
  auto lock = std::make_unique<QLockFile>(lockPath);
  lock->setStaleLockTime(0);
  if (!lock->tryLock(0)) {
    return false;
  }
#ifdef Q_OS_WIN
  // Windows permits multiple listeners with the same name, even outside our lock protocol.
  const auto path = pipePath(p_name);
  if (WaitNamedPipeW(reinterpret_cast<LPCWSTR>(path.utf16()), NMPWAIT_NOWAIT) ||
      GetLastError() != ERROR_FILE_NOT_FOUND) {
    return false;
  }
  p_server.setSocketOptions(QLocalServer::UserAccessOption);
#elif defined(VNOTE_UNIX_PEERCRED)
  if (!prepareSocket(p_name)) {
    return false;
  }
  // Qt's Unix UserAccessOption renames over an existing path. Bind directly instead;
  // the verified 0700 parent denies all other users access even on BSD.
  p_server.setSocketOptions(QLocalServer::NoOptions);
#endif
  if (!p_server.listen(p_name)) {
    return false;
  }
  p_lock = std::move(lock);
  return true;
}

} // namespace vnotex::owneripc
