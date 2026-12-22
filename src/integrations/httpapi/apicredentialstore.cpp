#include "apicredentialstore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QScopeGuard>
#include <QUuid>

#include <cstdio>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <aclapi.h>
#include <sddl.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace vnotex;

namespace {
constexpr qint64 c_maxRegistryBytes = 1024 * 1024;
const auto c_pendingBytes = QByteArrayLiteral("pending");
using AfterRename = bool (*)(const QString &);

bool fail(QString *p_error, const char *p_code) {
  if (p_error) {
    *p_error = QLatin1String(p_code);
  }
  return false;
}

bool hasOfflineGrants(const QJsonArray &p_records) {
  for (const auto &record : p_records) {
    if (record.toObject()
            .value(QStringLiteral("scopes"))
            .toArray()
            .contains(QStringLiteral("notes:offline"))) {
      return true;
    }
  }
  return false;
}

QByteArray envelope(const QJsonArray &p_records, bool p_ready) {
  const QJsonObject registry{{QStringLiteral("version"), 2},
                             {QStringLiteral("offlineReady"), p_ready},
                             {QStringLiteral("records"), p_records}};
  return QJsonDocument(registry).toJson(QJsonDocument::Compact);
}

#ifdef Q_OS_WIN
class NativeHandle {
public:
  explicit NativeHandle(HANDLE p_handle = INVALID_HANDLE_VALUE) : m_handle(p_handle) {}
  ~NativeHandle() {
    if (m_handle != INVALID_HANDLE_VALUE && m_handle != nullptr) {
      CloseHandle(m_handle);
    }
  }
  NativeHandle(const NativeHandle &) = delete;
  NativeHandle &operator=(const NativeHandle &) = delete;
  NativeHandle(NativeHandle &&p_other) noexcept
      : m_handle(std::exchange(p_other.m_handle, INVALID_HANDLE_VALUE)) {}
  HANDLE get() const { return m_handle; }
  bool valid() const { return m_handle != INVALID_HANDLE_VALUE && m_handle != nullptr; }
  bool close() { return CloseHandle(std::exchange(m_handle, INVALID_HANDLE_VALUE)); }

private:
  HANDLE m_handle;
};

class LocalMemory {
public:
  explicit LocalMemory(void *p_value = nullptr) : value(p_value) {}
  ~LocalMemory() {
    if (value) {
      LocalFree(value);
    }
  }
  LocalMemory(const LocalMemory &) = delete;
  LocalMemory &operator=(const LocalMemory &) = delete;
  void *value;
};

bool currentUser(QByteArray *p_sid, QString *p_error) {
  HANDLE raw = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) {
    return fail(p_error, "credential_store_identity");
  }
  NativeHandle token(raw);
  DWORD bytes = 0;
  GetTokenInformation(token.get(), TokenUser, nullptr, 0, &bytes);
  if (!bytes || GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
    return fail(p_error, "credential_store_identity");
  }
  QByteArray info(static_cast<qsizetype>(bytes), '\0');
  if (!GetTokenInformation(token.get(), TokenUser, info.data(), bytes, &bytes)) {
    return fail(p_error, "credential_store_identity");
  }
  const auto *user = reinterpret_cast<const TOKEN_USER *>(info.constData());
  const DWORD length = GetLengthSid(user->User.Sid);
  p_sid->resize(static_cast<qsizetype>(length));
  if (!CopySid(length, p_sid->data(), user->User.Sid)) {
    return fail(p_error, "credential_store_identity");
  }
  return true;
}

bool regularHandle(HANDLE p_handle, bool p_directory, QString *p_error) {
  FILE_ATTRIBUTE_TAG_INFO info{};
  if (!GetFileInformationByHandleEx(p_handle, FileAttributeTagInfo, &info, sizeof(info)) ||
      (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
      bool(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != p_directory) {
    return fail(p_error, "credential_store_path");
  }
  return true;
}

bool privateHandle(HANDLE p_handle, const QByteArray &p_sid, bool p_directory, QString *p_error) {
  if (!regularHandle(p_handle, p_directory, p_error)) {
    return false;
  }
  PSID owner = nullptr;
  PACL acl = nullptr;
  PSECURITY_DESCRIPTOR raw = nullptr;
  const DWORD error = GetSecurityInfo(p_handle, SE_FILE_OBJECT,
                                      OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                      &owner, nullptr, &acl, nullptr, &raw);
  LocalMemory security(raw);
  if (error != ERROR_SUCCESS || !owner || !acl ||
      !EqualSid(owner, const_cast<char *>(p_sid.constData())) || !IsValidAcl(acl)) {
    return fail(p_error, "credential_store_permissions");
  }
  bool ownerAccess = false;
  for (DWORD i = 0; i < acl->AceCount; ++i) {
    void *rawAce = nullptr;
    if (!GetAce(acl, i, &rawAce)) {
      return fail(p_error, "credential_store_permissions");
    }
    const auto *header = static_cast<const ACE_HEADER *>(rawAce);
    if (header->AceType != ACCESS_ALLOWED_ACE_TYPE) {
      // This dedicated store has one simple owner ACL. Do not infer safety
      // from unfamiliar object/conditional ACEs or an inherited broad grant.
      return fail(p_error, "credential_store_permissions");
    }
    const auto *ace = static_cast<const ACCESS_ALLOWED_ACE *>(rawAce);
    if (!EqualSid(const_cast<DWORD *>(&ace->SidStart), const_cast<char *>(p_sid.constData()))) {
      return fail(p_error, "credential_store_permissions");
    }
    if (!(header->AceFlags & INHERIT_ONLY_ACE) &&
        (ace->Mask & FILE_ALL_ACCESS) == FILE_ALL_ACCESS) {
      ownerAccess = true;
    }
  }
  if (!ownerAccess) {
    return fail(p_error, "credential_store_permissions");
  }
  if (p_directory) {
    SECURITY_DESCRIPTOR_CONTROL control{};
    DWORD revision = 0;
    if (!GetSecurityDescriptorControl(raw, &control, &revision) || !(control & SE_DACL_PROTECTED)) {
      return fail(p_error, "credential_store_permissions");
    }
  }
  return true;
}

bool makePrivateDirectory(const QString &p_path, const QByteArray &p_sid, QString *p_error) {
  LPWSTR sidText = nullptr;
  if (!ConvertSidToStringSidW(const_cast<char *>(p_sid.constData()), &sidText)) {
    return fail(p_error, "credential_store_identity");
  }
  LocalMemory sidOwner(sidText);
  const QString sid = QString::fromWCharArray(sidText);
  const auto sddl = QStringLiteral("O:%1D:P(A;OICI;FA;;;%1)").arg(sid);
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
          reinterpret_cast<LPCWSTR>(sddl.utf16()), SDDL_REVISION_1, &descriptor, nullptr)) {
    return fail(p_error, "credential_store_permissions");
  }
  LocalMemory descriptorOwner(descriptor);
  SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
  const auto native = QDir::toNativeSeparators(p_path);
  if (!CreateDirectoryW(reinterpret_cast<LPCWSTR>(native.utf16()), &attributes) &&
      GetLastError() != ERROR_ALREADY_EXISTS) {
    return fail(p_error, "credential_store_create");
  }
  return true;
}

struct DirectoryGuard {
  QByteArray sid;
  std::vector<NativeHandle> handles;
  bool exists = false;
};

bool openDirectory(const QString &p_path, bool p_create, DirectoryGuard *p_guard,
                   QString *p_error) {
  if (!currentUser(&p_guard->sid, p_error)) {
    return false;
  }
  const QString path = QDir::cleanPath(QFileInfo(p_path).absoluteFilePath());
  // Network shares/reparse roots cannot provide this same-machine profile
  // boundary. Remote clients connect through the gateway, not a shared token file.
  if (path.startsWith(QStringLiteral("//")) || path.size() < 4 || path.at(1) != QLatin1Char(':')) {
    return fail(p_error, "credential_store_path");
  }
  const auto parts = path.mid(3).split(QLatin1Char('/'), Qt::SkipEmptyParts);
  QString current = path.left(3);
  for (qsizetype i = 0; i <= parts.size(); ++i) {
    if (i > 0) {
      current = QDir(current).filePath(parts.at(i - 1));
    }
    const bool last = i == parts.size();
    const auto native = QDir::toNativeSeparators(current);
    HANDLE raw =
        CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), FILE_READ_ATTRIBUTES | READ_CONTROL,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (raw == INVALID_HANDLE_VALUE && last && GetLastError() == ERROR_FILE_NOT_FOUND) {
      if (!p_create) {
        return true;
      }
      if (!makePrivateDirectory(current, p_guard->sid, p_error)) {
        return false;
      }
      raw = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),
                        FILE_READ_ATTRIBUTES | READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        nullptr, OPEN_EXISTING,
                        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    }
    NativeHandle handle(raw);
    if (!handle.valid() || !regularHandle(handle.get(), true, p_error)) {
      return fail(p_error, "credential_store_path");
    }
    if (last && !privateHandle(handle.get(), p_guard->sid, true, p_error)) {
      return false;
    }
    p_guard->handles.push_back(std::move(handle));
  }
  p_guard->exists = true;
  return true;
}

bool readRegistry(const QString &p_path, const DirectoryGuard &p_guard, QByteArray *p_bytes,
                  bool *p_exists, QString *p_error) {
  const auto native = QDir::toNativeSeparators(p_path);
  NativeHandle file(CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ,
                                FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  if (!file.valid()) {
    if (GetLastError() == ERROR_FILE_NOT_FOUND) {
      *p_exists = false;
      return true;
    }
    return fail(p_error, "credential_store_read");
  }
  *p_exists = true;
  if (!privateHandle(file.get(), p_guard.sid, false, p_error)) {
    return false;
  }
  LARGE_INTEGER size{};
  if (!GetFileSizeEx(file.get(), &size) || size.QuadPart < 0 ||
      size.QuadPart > c_maxRegistryBytes) {
    return fail(p_error, "credential_store_size");
  }
  p_bytes->resize(static_cast<qsizetype>(size.QuadPart));
  DWORD readBytes = 0;
  if (!ReadFile(file.get(), p_bytes->data(), static_cast<DWORD>(p_bytes->size()), &readBytes,
                nullptr) ||
      readBytes != static_cast<DWORD>(p_bytes->size())) {
    return fail(p_error, "credential_store_read");
  }
  return true;
}

bool replaceFile(const QString &p_path, const DirectoryGuard &p_guard, const QByteArray &p_bytes,
                 QString *p_error, AfterRename p_afterRename = nullptr) {
  const auto path = QDir::toNativeSeparators(p_path);
  const auto temporary = path + QLatin1Char('.') + QUuid::createUuid().toString(QUuid::Id128);
  const auto source = reinterpret_cast<LPCWSTR>(temporary.utf16());
  const auto raw = CreateFileW(source, GENERIC_WRITE | READ_CONTROL | WRITE_OWNER, 0, nullptr,
                               CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (raw == INVALID_HANDLE_VALUE) {
    return fail(p_error, "credential_store_write");
  }
  auto cleanup = qScopeGuard([&]() { DeleteFileW(source); });
  NativeHandle file(raw);
  // Elevated tokens can default to Administrators. Set the owner by handle only on our
  // still-empty file, then verify its inherited DACL before writing any verifier.
  if (SetSecurityInfo(file.get(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION,
                      const_cast<char *>(p_guard.sid.constData()), nullptr, nullptr,
                      nullptr) != ERROR_SUCCESS) {
    return fail(p_error, "credential_store_permissions");
  }
  if (!privateHandle(file.get(), p_guard.sid, false, p_error)) {
    return false;
  }
  DWORD written = 0;
  const auto size = static_cast<DWORD>(p_bytes.size());
  // QSaveFile does not expose write-through publication. No copy or direct-write fallback.
  if (!WriteFile(file.get(), p_bytes.constData(), size, &written, nullptr) || written != size ||
      !FlushFileBuffers(file.get()) || !file.close() ||
      !MoveFileExW(source, reinterpret_cast<LPCWSTR>(path.utf16()),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    return fail(p_error, "credential_store_write");
  }
  cleanup.dismiss();
  return !p_afterRename || p_afterRename(p_path) || fail(p_error, "credential_store_sync");
}

bool commitPublication(const QString &p_marker, const DirectoryGuard &) {
  const auto native = QDir::toNativeSeparators(p_marker);
  return DeleteFileW(reinterpret_cast<LPCWSTR>(native.utf16())) != FALSE;
}
#else
class NativeHandle {
public:
  explicit NativeHandle(int p_fd = -1) : m_fd(p_fd) {}
  ~NativeHandle() {
    if (m_fd >= 0) {
      ::close(m_fd);
    }
  }
  NativeHandle(const NativeHandle &) = delete;
  NativeHandle &operator=(const NativeHandle &) = delete;
  NativeHandle(NativeHandle &&p_other) noexcept : m_fd(std::exchange(p_other.m_fd, -1)) {}
  int get() const { return m_fd; }
  bool close() { return ::close(std::exchange(m_fd, -1)) == 0; }

private:
  int m_fd;
};

struct DirectoryGuard {
  std::vector<NativeHandle> handles;
  bool exists = false;
};

bool privateFile(int p_fd, bool p_directory, QString *p_error) {
  struct stat info{};
  if (fstat(p_fd, &info) != 0 || info.st_uid != geteuid() || (info.st_mode & 0077) ||
      (p_directory ? !S_ISDIR(info.st_mode) : !S_ISREG(info.st_mode))) {
    return fail(p_error, "credential_store_permissions");
  }
  return true;
}

bool openDirectory(const QString &p_path, bool p_create, DirectoryGuard *p_guard,
                   QString *p_error) {
  const auto path = QDir::cleanPath(QFileInfo(p_path).absoluteFilePath());
  const auto parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  const int root = ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (root < 0 || parts.isEmpty()) {
    if (root >= 0) {
      ::close(root);
    }
    return fail(p_error, "credential_store_path");
  }
  p_guard->handles.emplace_back(root);
  for (qsizetype i = 0; i < parts.size(); ++i) {
    const bool last = i + 1 == parts.size();
    const auto name = QFile::encodeName(parts.at(i));
    const int parent = p_guard->handles.back().get();
    int fd = openat(parent, name.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0 && last && errno == ENOENT) {
      if (!p_create) {
        return true;
      }
      if (mkdirat(parent, name.constData(), 0700) != 0 && errno != EEXIST) {
        return fail(p_error, "credential_store_create");
      }
      if (::fsync(parent) != 0) {
        return fail(p_error, "credential_store_create");
      }
      fd = openat(parent, name.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    }
    if (fd < 0) {
      return fail(p_error, "credential_store_path");
    }
    p_guard->handles.emplace_back(fd);
    if (last && !privateFile(fd, true, p_error)) {
      return false;
    }
  }
  p_guard->exists = true;
  return true;
}

bool readRegistry(const QString &p_path, const DirectoryGuard &p_guard, QByteArray *p_bytes,
                  bool *p_exists, QString *p_error) {
  const auto name = QFile::encodeName(QFileInfo(p_path).fileName());
  const int fd = openat(p_guard.handles.back().get(), name.constData(),
                        O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0) {
    if (errno == ENOENT) {
      *p_exists = false;
      return true;
    }
    return fail(p_error, "credential_store_read");
  }
  NativeHandle file(fd);
  *p_exists = true;
  struct stat info{};
  if (!privateFile(fd, false, p_error)) {
    return false;
  }
  if (fstat(fd, &info) != 0 || info.st_size < 0 || info.st_size > c_maxRegistryBytes) {
    return fail(p_error, "credential_store_size");
  }
  p_bytes->resize(static_cast<qsizetype>(info.st_size));
  qsizetype offset = 0;
  while (offset < p_bytes->size()) {
    const auto count =
        ::read(fd, p_bytes->data() + offset, static_cast<size_t>(p_bytes->size() - offset));
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      return fail(p_error, "credential_store_read");
    }
    offset += count;
  }
  return true;
}

bool replaceFile(const QString &p_path, const DirectoryGuard &p_guard, const QByteArray &p_bytes,
                 QString *p_error, AfterRename p_afterRename = nullptr) {
  const int directory = p_guard.handles.back().get();
  const auto target = QFile::encodeName(QFileInfo(p_path).fileName());
  const auto temporary = target + '.' + QUuid::createUuid().toByteArray(QUuid::Id128);
  const auto name = temporary.constData();
  const int fd =
      openat(directory, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) {
    return fail(p_error, "credential_store_write");
  }
  auto cleanup = qScopeGuard([&]() { unlinkat(directory, name, 0); });
  NativeHandle file(fd);
  if (fchmod(fd, 0600) != 0 || !privateFile(fd, false, p_error)) {
    return fail(p_error, "credential_store_permissions");
  }
  qsizetype offset = 0;
  while (offset < p_bytes.size()) {
    const auto count =
        ::write(fd, p_bytes.constData() + offset, static_cast<size_t>(p_bytes.size() - offset));
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      return fail(p_error, "credential_store_write");
    }
    offset += count;
  }
  if (::fsync(fd) != 0 || !file.close() ||
      renameat(directory, name, directory, target.constData()) != 0) {
    return fail(p_error, "credential_store_write");
  }
  cleanup.dismiss();
  if ((p_afterRename && !p_afterRename(p_path)) || ::fsync(directory) != 0) {
    return fail(p_error, "credential_store_sync");
  }
  return true;
}

bool commitPublication(const QString &p_marker, const DirectoryGuard &p_guard) {
  const int directory = p_guard.handles.back().get();
  const auto name = QFile::encodeName(QFileInfo(p_marker).fileName());
  if (unlinkat(directory, name.constData(), 0) != 0) {
    return false;
  }
  // Unlink is the commit point. The registry and blocker were both durable before it.
  // Losing this last directory update can only restore the blocker, never stale grants.
  if (::fsync(directory) != 0) {
    qWarning("Offline credential publication may not survive a system restart");
  }
  return true;
}
#endif

bool readPending(const QString &p_path, const DirectoryGuard &p_guard, bool *p_pending,
                 QString *p_error) {
  QByteArray bytes;
  if (!readRegistry(p_path, p_guard, &bytes, p_pending, p_error)) {
    return false;
  }
  if (*p_pending && bytes != c_pendingBytes) {
    return fail(p_error, "credential_store_corrupt");
  }
  return true;
}
} // namespace

QString ApiCredentialStore::directoryForProfile(const QString &p_app, const QString &p_local) {
#ifdef Q_OS_WIN
  Q_UNUSED(p_app);
  const auto &base = p_local;
#else
  // The local-data namespace on these platforms is a disposable cache.
  Q_UNUSED(p_local);
  const auto &base = p_app;
#endif
  if (base.isEmpty() || !QDir::isAbsolutePath(base) || base.startsWith(QLatin1Char(':')) ||
      base.contains(QChar::Null)) {
    return {};
  }
  return QDir(base).filePath(QStringLiteral("http-api"));
}

ApiCredentialStore::ApiCredentialStore(QString p_directory, Mode p_mode)
    : m_mode(p_mode), m_directory(QDir::cleanPath(p_directory)) {}

bool ApiCredentialStore::load(QJsonArray *p_records, QString *p_error) {
  if (p_error) {
    p_error->clear();
  }
  if (m_state == State::Closed) {
    return fail(p_error, "credential_store_closed");
  }
  m_state = State::Unavailable;
  m_snapshot.clear();
  m_pendingPublication = {};
  if (!p_records) {
    return fail(p_error, "credential_store_argument");
  }
  *p_records = {};
  if (!QDir::isAbsolutePath(m_directory) || m_directory.contains(QChar::Null)) {
    return fail(p_error, "credential_store_path");
  }
  DirectoryGuard directory;
  if (!openDirectory(m_directory, false, &directory, p_error)) {
    return false;
  }
  QByteArray bytes;
  bool exists = false;
  if (directory.exists && !readRegistry(QDir(m_directory).filePath(QStringLiteral("tokens.json")),
                                        directory, &bytes, &exists, p_error)) {
    return false;
  }
  if (!exists) {
    m_state = State::Legacy;
    return true;
  }
  QJsonParseError parseError;
  const auto document = QJsonDocument::fromJson(bytes, &parseError);
  if (parseError.error != QJsonParseError::NoError) {
    return fail(p_error, "credential_store_corrupt");
  }
  if (document.isArray()) {
    // Old readers only understand arrays. Even a syntactically valid offline grant in one
    // cannot have gone through durable disarm/publication and must not be imported.
    if (hasOfflineGrants(document.array())) {
      return fail(p_error, "credential_store_corrupt");
    }
    m_state = State::Legacy;
    *p_records = document.array();
  } else {
    const auto registry = document.object();
    const auto records = registry.value(QStringLiteral("records")).toArray();
    bool ready = registry.value(QStringLiteral("offlineReady")).toBool();
    // Only our canonical v2 encoding is valid. Round-tripping also rejects duplicate keys,
    // unknown members and coercions that QJsonDocument would otherwise silently accept.
    if (!hasOfflineGrants(records) || bytes != envelope(records, ready)) {
      return fail(p_error, "credential_store_corrupt");
    }
    if (ready) {
      bool pending = false;
      if (!readPending(QDir(m_directory).filePath(QStringLiteral("tokens.pending")), directory,
                       &pending, p_error)) {
        return false;
      }
      ready = !pending;
    }
    if (!ready && m_mode == Mode::Offline) {
      return fail(p_error, "credential_store_interrupted");
    }
    m_state = ready ? State::Ready : State::Interrupted;
    *p_records = records;
  }
  if (m_mode == Mode::Desktop) {
    m_snapshot = std::move(bytes);
  }
  return true;
}

IApiCredentialStore::Session ApiCredentialStore::beginSession(const QJsonArray &p_records,
                                                              QString *p_error) {
  if (m_mode == Mode::Offline) {
    // A valid online-only token can be identified, but never authorizes an offline action.
    return Session::Offline;
  }
  if (m_state == State::Interrupted) {
    m_state = State::Unsaved;
    return Session::Interrupted;
  }
  const bool disarm = m_state == State::Ready;
  m_state = State::Active;
  if (disarm && !save(p_records, p_error)) {
    m_state = State::Unavailable;
    return Session::Unavailable;
  }
  return Session::Desktop;
}

bool ApiCredentialStore::save(const QJsonArray &p_records, QString *p_error) {
  if (p_error) {
    p_error->clear();
  }
  if (m_mode != Mode::Desktop || (m_state != State::Active && m_state != State::Unsaved)) {
    return fail(p_error, "credential_store_unavailable");
  }
  m_state = State::Unsaved;
  const bool offline = hasOfflineGrants(p_records);
  auto bytes = offline ? envelope(p_records, false)
                       : QJsonDocument(p_records).toJson(QJsonDocument::Compact);
  if (!replaceRegistry(bytes, false, p_error)) {
    return false;
  }
  m_snapshot = std::move(bytes);
  m_pendingPublication = offline ? p_records : QJsonArray();
  m_state = State::Active;
  return true;
}

bool ApiCredentialStore::publishOfflineAccess() {
  if (m_mode != Mode::Desktop || m_state != State::Active) {
    return false;
  }
  m_state = State::Closed;
  return m_pendingPublication.isEmpty() ||
         replaceRegistry(envelope(m_pendingPublication, true), true, nullptr);
}

bool ApiCredentialStore::replaceRegistry(const QByteArray &p_bytes, bool p_publish,
                                         QString *p_error) {
  if (p_bytes.size() > c_maxRegistryBytes) {
    return fail(p_error, "credential_store_size");
  }
  DirectoryGuard directory;
  if (!openDirectory(m_directory, m_snapshot.isEmpty(), &directory, p_error)) {
    return false;
  }
  if (!directory.exists) {
    return fail(p_error, "credential_store_path");
  }
  const auto path = QDir(m_directory).filePath(QStringLiteral("tokens.json"));
  // Never heal an unexpected, missing or corrupt registry from cached grants, including at
  // shutdown. A valid registry is nonempty; an empty snapshot means a first provisioning.
  QByteArray actual;
  bool exists = false;
  if (!readRegistry(path, directory, &actual, &exists, p_error)) {
    return false;
  }
  if (exists != !m_snapshot.isEmpty() || actual != m_snapshot) {
    return fail(p_error, "credential_store_changed");
  }
  // A rename may succeed even when directory sync or protected readback fails. Install
  // a durable veto first: neither desktop nor CLI may trust the ready bytes underneath
  // it. Do not rely on a compensating write after an I/O failure or process crash.
  QString marker;
  if (p_publish) {
    marker = QDir(m_directory).filePath(QStringLiteral("tokens.pending"));
    bool pending = false;
    if (!readPending(marker, directory, &pending, p_error) ||
        !replaceFile(marker, directory, c_pendingBytes, p_error) ||
        !readPending(marker, directory, &pending, p_error) || !pending) {
      return false;
    }
  }
  if (!replaceFile(path, directory, p_bytes, p_error,
                   p_publish ? m_afterPublicationRename : nullptr)) {
    return false;
  }
  if (!readRegistry(path, directory, &actual, &exists, p_error) || !exists || actual != p_bytes) {
    return fail(p_error, "credential_store_verify");
  }
  // No fallible validation after this atomic commit. On failure the veto stays in place.
  return !p_publish || commitPublication(marker, directory);
}
