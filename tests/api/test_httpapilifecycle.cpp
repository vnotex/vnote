#include <QtTest>

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <cstdlib>
#include <utility>

#include <api/apiauth.h>
#include <core/configmgr2.h>
#include <core/httpapiconfig.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/configcoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/notificationservice.h>
#include <core/services/searchcoreservice.h>
#include <core/services/searchservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <core/sessionconfig.h>
#include <integrations/httpapi/apicredentialstore.h>
#include <integrations/httpapi/httpapicontroller.h>
#include <vxcore/vxcore.h>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <aclapi.h>
#include <sddl.h>
#include <windows.h>
#else
#include <sys/stat.h>
#endif

using namespace vnotex;

namespace {
enum class Interruption { Crash, Revocation, BeforeRename, AfterRename, Verification };

struct HttpResult {
  int status = 0;
  QByteArray body;
};

HttpResult request(const QString &p_endpoint, const QString &p_token = {}) {
  QNetworkAccessManager manager;
  QNetworkRequest query(QUrl(p_endpoint + QStringLiteral("/info")));
  if (!p_token.isEmpty()) {
    query.setRawHeader("Authorization", QByteArray("Bearer ") + p_token.toUtf8());
  }
  auto *reply = manager.get(query);
  QElapsedTimer elapsed;
  elapsed.start();
  while (!reply->isFinished() && elapsed.elapsed() < 5000) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    QTest::qWait(1);
  }
  if (!reply->isFinished()) {
    reply->abort();
  }
  return {reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->readAll()};
}

quint16 availablePort() {
  QTcpServer reserve;
  return reserve.listen(QHostAddress::LocalHost, 0) ? reserve.serverPort() : 0;
}

ApiTokenGrant grant() {
  ApiTokenGrant value;
  value.label = QStringLiteral("Lifecycle client");
  value.notebookIds = {QStringLiteral("fixture-notebook")};
  value.scopes = {QStringLiteral("notes:read")};
  value.expiresAt = QDateTime::currentDateTimeUtc().addDays(1);
  return value;
}

ApiTokenGrant offlineGrant() {
  auto value = grant();
  value.scopes.insert(QStringLiteral("notes:offline"));
  return value;
}

ApiTokenGrant offlineWriteGrant() {
  auto value = offlineGrant();
  value.scopes.insert(QStringLiteral("notes:write"));
  value.scopes.insert(QStringLiteral("notes:offline-write"));
  return value;
}

QByteArray registryBytes(const QString &p_path) {
  QFile file(p_path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool overwriteRegistry(const QString &p_path, const QByteArray &p_bytes) {
  QFile file(p_path);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
         file.write(p_bytes) == p_bytes.size() && file.flush();
}
} // namespace

class TestHttpApiLifecycle : public QObject {
  Q_OBJECT
private slots:
  void absentStoreIsReadOnly();
  void credentialsPersistWithoutBearerSecrets();
  void offlineUpgradeReadOnlyAndDowngrade();
  void interruptedDesktopRequiresReissue_data();
  void interruptedDesktopRequiresReissue();
  void malformedOfflineRegistryIsNeverRepaired();
  void expiredOfflineGrantIsRejected();
  void unsafeOrCorruptStoreFailsClosed();
  void controllerOwnsStartupDisableAndRevocation();
};

void TestHttpApiLifecycle::absentStoreIsReadOnly() {
  QTemporaryDir temporary;
  QVERIFY(temporary.isValid());
  const auto directory = temporary.filePath(QStringLiteral("http-api"));
  ApiCredentialStore store(directory);
  QJsonArray records;
  QString error;
  QVERIFY2(store.load(&records, &error), qPrintable(error));
  QVERIFY(records.isEmpty());
  QVERIFY(!QFileInfo::exists(directory));
  QVERIFY(ApiCredentialStore::directoryForProfile({}, {}).isEmpty());
  QVERIFY(ApiCredentialStore::directoryForProfile(QStringLiteral("relative"),
                                                  QStringLiteral("relative"))
              .isEmpty());
  ApiCredentialStore offline(directory, ApiCredentialStore::Mode::Offline);
  ApiAuth auth(offline);
  QVERIFY(auth.load(&error));
  ApiIssuedToken token;
  QCOMPARE(auth.issue(offlineGrant(), &token, &error), ApiAuth::IssueResult::Unavailable);
  QVERIFY(!offline.save({}, &error));
  QVERIFY(!offline.publishOfflineAccess());
  QVERIFY(!QFileInfo::exists(directory));
}

void TestHttpApiLifecycle::credentialsPersistWithoutBearerSecrets() {
  QTemporaryDir temporary;
  QVERIFY(temporary.isValid());
  const auto directory = temporary.filePath(QStringLiteral("http-api"));
  ApiIssuedToken token;
  QString error;
  {
    ApiCredentialStore store(directory);
    ApiAuth auth(store);
    QVERIFY2(auth.load(&error), qPrintable(error));
    QCOMPARE(auth.issue(grant(), &token, &error), ApiAuth::IssueResult::Issued);
    QVERIFY(auth.authenticate(token.secret.toUtf8()).has_value());
  }
  QFile registry(QDir(directory).filePath(QStringLiteral("tokens.json")));
  QVERIFY(registry.open(QIODevice::ReadOnly));
  const auto bytes = registry.readAll();
  QVERIFY(!bytes.contains(token.secret.toUtf8()));
  const auto secretPart = token.secret.section(QLatin1Char('.'), 1).toUtf8();
  QVERIFY(!secretPart.isEmpty());
  QVERIFY(!bytes.contains(secretPart));
  registry.close();
  {
    ApiCredentialStore store(directory);
    ApiAuth auth(store);
    QVERIFY2(auth.load(&error), qPrintable(error));
    const auto principal = auth.authenticate(token.secret.toUtf8());
    QVERIFY(principal.has_value());
    QCOMPARE(principal->tokenId, token.id);
    QCOMPARE(principal->notebookIds, grant().notebookIds);
    QVERIFY2(auth.revoke(token.id, &error), qPrintable(error));
    QVERIFY(!auth.authenticate(token.secret.toUtf8()).has_value());
  }
  ApiCredentialStore reloadedStore(directory);
  ApiAuth reloaded(reloadedStore);
  QVERIFY2(reloaded.load(&error), qPrintable(error));
  QVERIFY(!reloaded.authenticate(token.secret.toUtf8()).has_value());
}

void TestHttpApiLifecycle::offlineUpgradeReadOnlyAndDowngrade() {
  QTemporaryDir temporary;
  QVERIFY(temporary.isValid());
  const auto directory = temporary.filePath(QStringLiteral("http-api"));
  const auto path = QDir(directory).filePath(QStringLiteral("tokens.json"));
  QString error;
  ApiIssuedToken online, client, writer;
  ApiCredentialStore reader(directory, ApiCredentialStore::Mode::Offline);
  ApiAuth offline(reader);
  {
    ApiCredentialStore store(directory);
    ApiAuth desktop(store);
    QCOMPARE(desktop.issue(grant(), &online, &error), ApiAuth::IssueResult::Issued);
    const auto legacy = registryBytes(path);
    QVERIFY(QJsonDocument::fromJson(legacy).isArray());
    QVERIFY2(offline.load(&error), qPrintable(error));
    auto principal = offline.authenticate(online.secret.toLatin1());
    QVERIFY(principal);
    QVERIFY(!offline.isAuthorized(*principal, {}));
    principal->scopes.insert(QStringLiteral("notes:offline"));
    QVERIFY(!offline.authorizer(*principal, {})());
    QVERIFY(registryBytes(path) == legacy);

    auto elevated = offlineGrant();
    elevated.scopes.insert(QStringLiteral("notes:read-live"));
    elevated.scopes.insert(QStringLiteral("notes:write"));
    QCOMPARE(desktop.issue(elevated, &client, &error), ApiAuth::IssueResult::Issued);
    QVERIFY(!offline.load(&error));
    QVERIFY(store.publishOfflineAccess());
  }

  const auto ready = registryBytes(path);
  QVERIFY(!ready.contains(client.secret.section(QLatin1Char('.'), 1).toLatin1()));
  QVERIFY(!ready.contains(online.secret.section(QLatin1Char('.'), 1).toLatin1()));
  // A downgrade to the old array-only reader must fail, not discard the offline state.
  QVERIFY(QJsonDocument::fromJson(ready).isObject());
  QVERIFY2(offline.load(&error), qPrintable(error));
  const auto old = offline.authenticate(online.secret.toLatin1());
  QVERIFY(old);
  QVERIFY(!offline.isAuthorized(*old, {}));
  const auto clientPrincipal = offline.authenticate(client.secret.toLatin1());
  QVERIFY(clientPrincipal);
  ApiCommand command;
  command.kind = ApiCommandKind::ReadContent;
  command.notebookId = QStringLiteral("fixture-notebook");
  const auto commit = offline.authorizer(*clientPrincipal, command);
  QVERIFY(commit());
  auto narrowed = *clientPrincipal;
  narrowed.scopes.remove(QStringLiteral("notes:offline"));
  QVERIFY(!offline.authorizer(narrowed, command)());
  command.notebookId = QStringLiteral("ungranted");
  QVERIFY(!offline.isAuthorized(*clientPrincipal, command));
  command.notebookId = QStringLiteral("fixture-notebook");
  command.view = ApiContentView::Live;
  QVERIFY(!offline.isAuthorized(*clientPrincipal, command));
  command.view = ApiContentView::Saved;
  command.kind = ApiCommandKind::ReplaceContent;
  QVERIFY(!offline.isAuthorized(*clientPrincipal, command));
  auto widened = *clientPrincipal;
  widened.scopes.insert(QStringLiteral("notes:offline-write"));
  QVERIFY(!offline.authorizer(widened, command)());
  QVERIFY(!offline.revoke(client.id, &error));
  QVERIFY(!reader.save({}, &error));
  QVERIFY(!reader.publishOfflineAccess());
  QVERIFY(commit());
  QVERIFY(registryBytes(path) == ready);
  {
    ApiCredentialStore store(directory);
    ApiAuth desktop(store);
    QVERIFY2(desktop.load(&error), qPrintable(error));
    QVERIFY(!offline.load(&error));
    QVERIFY(!commit());
    QVERIFY(desktop.authenticate(client.secret.toLatin1()));
    // Add a writer to an existing read-only offline registry without upgrading its grants.
    auto full = offlineWriteGrant();
    full.scopes.insert(QStringLiteral("notes:trash"));
    full.scopes.insert(QStringLiteral("notes:read-live"));
    QCOMPARE(desktop.issue(full, &writer, &error), ApiAuth::IssueResult::Issued);
    QVERIFY(store.publishOfflineAccess());
  }
  QVERIFY2(offline.load(&error), qPrintable(error));
  QVERIFY(offline.isAuthorized(*clientPrincipal, {}));
  const auto original = offline.authenticate(client.secret.toLatin1());
  QVERIFY(original);
  QCOMPARE(original->scopes, clientPrincipal->scopes);
  QVERIFY(!offline.authorizer(*original, command)());
  const auto writerPrincipal = offline.authenticate(writer.secret.toLatin1());
  QVERIFY(writerPrincipal);
  const auto write = offline.authorizer(*writerPrincipal, command);
  for (const auto kind : {ApiCommandKind::CreateNote, ApiCommandKind::ReplaceContent,
                          ApiCommandKind::AppendContent, ApiCommandKind::RenameNote}) {
    command.kind = kind;
    QVERIFY(offline.isAuthorized(*writerPrincipal, command));
    QVERIFY(offline.authorizer(*writerPrincipal, command)());
    QVERIFY(!offline.isAuthorized(*original, command));
  }
  for (const auto &scope : {QStringLiteral("notes:read"), QStringLiteral("notes:offline"),
                            QStringLiteral("notes:write"), QStringLiteral("notes:offline-write")}) {
    auto limited = *writerPrincipal;
    limited.scopes.remove(scope);
    QVERIFY(!offline.isAuthorized(limited, command));
    QVERIFY(!offline.authorizer(limited, command)());
  }
  command.notebookId = QStringLiteral("ungranted");
  auto forged = *writerPrincipal;
  forged.notebookIds.insert(command.notebookId);
  QVERIFY(!offline.authorizer(forged, command)());
  QVERIFY(!offline.isAuthorized(forged, {}));
  command.notebookId = QStringLiteral("fixture-notebook");
  forged.notebookIds.remove(command.notebookId);
  QVERIFY(!offline.authorizer(forged, command)());
  command.kind = ApiCommandKind::TrashNote;
  QVERIFY(!offline.authorizer(*writerPrincipal, command)());
  command.kind = ApiCommandKind::ReadContent;
  command.view = ApiContentView::Live;
  QVERIFY(!offline.authorizer(*writerPrincipal, command)());
  QVERIFY(write());
  {
    ApiCredentialStore store(directory);
    ApiAuth desktop(store);
    QVERIFY2(desktop.load(&error), qPrintable(error));
    QVERIFY2(desktop.revoke(writer.id, &error), qPrintable(error));
    QVERIFY(store.publishOfflineAccess());
  }
  QVERIFY2(offline.load(&error), qPrintable(error));
  QVERIFY(!write());
  QVERIFY(!offline.authenticate(writer.secret.toLatin1()));
  QVERIFY(offline.isAuthorized(*original, {}));
  command.kind = ApiCommandKind::ReplaceContent;
  command.view = ApiContentView::Saved;
  QVERIFY(!offline.isAuthorized(*writerPrincipal, command));
  QVERIFY(!offline.isAuthorized(*original, command));
  {
    ApiCredentialStore store(directory);
    ApiAuth desktop(store);
    QVERIFY2(desktop.load(&error), qPrintable(error));
    QVERIFY2(desktop.revoke(client.id, &error), qPrintable(error));
    QVERIFY(store.publishOfflineAccess());
  }
  QVERIFY(QJsonDocument::fromJson(registryBytes(path)).isArray());
  QVERIFY2(offline.load(&error), qPrintable(error));
  QVERIFY(!offline.authenticate(client.secret.toLatin1()));
  ApiCredentialStore store(directory);
  ApiAuth desktop(store);
  QVERIFY2(desktop.load(&error), qPrintable(error));
  QVERIFY(desktop.authenticate(online.secret.toLatin1()));
  QVERIFY(!desktop.authenticate(client.secret.toLatin1()));
}

void TestHttpApiLifecycle::interruptedDesktopRequiresReissue_data() {
  QTest::addColumn<Interruption>("interruption");
  QTest::newRow("interrupted-after-disarm") << Interruption::Crash;
  QTest::newRow("failed-revocation") << Interruption::Revocation;
  QTest::newRow("failed-publication") << Interruption::BeforeRename;
  QTest::newRow("publication-sync-failure") << Interruption::AfterRename;
  QTest::newRow("publication-verification-failure") << Interruption::Verification;
}

void TestHttpApiLifecycle::interruptedDesktopRequiresReissue() {
  QFETCH(Interruption, interruption);
  QTemporaryDir temporary;
  QVERIFY(temporary.isValid());
  const auto directory = temporary.filePath(QStringLiteral("http-api"));
  const auto path = QDir(directory).filePath(QStringLiteral("tokens.json"));
  QString error;
  ApiIssuedToken online, client, replacement;
  {
    ApiCredentialStore store(directory);
    ApiAuth auth(store);
    QCOMPARE(auth.issue(grant(), &online, &error), ApiAuth::IssueResult::Issued);
    QCOMPARE(auth.issue(offlineGrant(), &client, &error), ApiAuth::IssueResult::Issued);
    QVERIFY(store.publishOfflineAccess());
  }
  ApiCredentialStore reader(directory, ApiCredentialStore::Mode::Offline);
  ApiAuth offline(reader);
  QVERIFY2(offline.load(&error), qPrintable(error));
  QVERIFY(offline.authenticate(client.secret.toLatin1()));
  if (interruption == Interruption::Crash) {
    // The child deliberately exits without unwinding the store or running shutdown hooks.
    QProcess child;
    child.setWorkingDirectory(directory);
    child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--interrupt-desktop")});
    QVERIFY(child.waitForFinished(5000));
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QCOMPARE(child.exitCode(), EXIT_SUCCESS);
  } else {
    ApiCredentialStore store(directory);
    ApiAuth auth(store);
    QVERIFY2(auth.load(&error), qPrintable(error));
    QVERIFY(!offline.load(&error));
    const auto principal = auth.authenticate(client.secret.toLatin1());
    QVERIFY(principal);
    const auto commit = auth.authorizer(*principal, {});
    QVERIFY(commit());
    const auto backup = path + QStringLiteral(".saved");
    if (interruption == Interruption::AfterRename || interruption == Interruption::Verification) {
      // Fail after the real rename, or transiently hide the new file from protected readback.
      if (interruption == Interruption::AfterRename) {
        store.m_afterPublicationRename = [](const QString &) { return false; };
      } else {
        store.m_afterPublicationRename = [](const QString &file) {
          return QFile::rename(file, file + QStringLiteral(".saved"));
        };
      }
      QVERIFY(!store.publishOfflineAccess());
      if (interruption == Interruption::Verification) {
        QVERIFY(QFile::rename(backup, path));
      }
      // The same valid, ready bytes that would normally grant access are now visible.
      const auto candidate = QJsonDocument::fromJson(registryBytes(path)).object();
      QVERIFY(candidate.value(QStringLiteral("offlineReady")).toBool());
    } else {
      QVERIFY(QFile::rename(path, backup));
      QVERIFY(QDir().mkdir(path));
      if (interruption == Interruption::Revocation) {
        QVERIFY(!auth.revoke(client.id, &error));
        QVERIFY(!commit());
        QVERIFY(!auth.authenticate(client.secret.toLatin1()));
      } else {
        QVERIFY(!store.publishOfflineAccess());
      }
      QVERIFY(QDir().rmdir(path));
      QVERIFY(QFile::rename(backup, path));
      if (interruption == Interruption::Revocation) {
        QVERIFY(!auth.load(&error));
        QVERIFY(!auth.authenticate(client.secret.toLatin1()));
        QVERIFY(!store.publishOfflineAccess());
      }
    }
    // No successful publication. Destruction must leave the registry disarmed.
  }
  QVERIFY(!offline.load(&error));
  const auto interrupted = registryBytes(path);
  QVERIFY(!interrupted.isEmpty());
  {
    ApiCredentialStore store(directory);
    ApiAuth auth(store);
    QVERIFY2(auth.load(&error), qPrintable(error));
    QVERIFY(!auth.authenticate(client.secret.toLatin1()));
    QVERIFY(auth.authenticate(online.secret.toLatin1()));
    QVERIFY(!store.publishOfflineAccess());
    QVERIFY(registryBytes(path) == interrupted);
  }
  QVERIFY(!offline.load(&error));
  {
    ApiCredentialStore store(directory);
    ApiAuth auth(store);
    QVERIFY2(auth.load(&error), qPrintable(error));
    QCOMPARE(auth.issue(offlineGrant(), &replacement, &error), ApiAuth::IssueResult::Issued);
    QVERIFY(!offline.load(&error));
    QVERIFY(store.publishOfflineAccess());
  }
  QVERIFY2(offline.load(&error), qPrintable(error));
  QVERIFY(!offline.authenticate(client.secret.toLatin1()));
  const auto recovered = offline.authenticate(replacement.secret.toLatin1());
  QVERIFY(recovered);
  QVERIFY(offline.isAuthorized(*recovered, {}));
  const auto unaffected = offline.authenticate(online.secret.toLatin1());
  QVERIFY(unaffected);
  QVERIFY(!offline.isAuthorized(*unaffected, {}));
}

void TestHttpApiLifecycle::malformedOfflineRegistryIsNeverRepaired() {
  QTemporaryDir temporary;
  QVERIFY(temporary.isValid());
  const auto directory = temporary.filePath(QStringLiteral("http-api"));
  const auto path = QDir(directory).filePath(QStringLiteral("tokens.json"));
  QString error;
  ApiIssuedToken client;
  {
    ApiCredentialStore store(directory);
    ApiAuth auth(store);
    QCOMPARE(auth.issue(offlineGrant(), &client, &error), ApiAuth::IssueResult::Issued);
    QVERIFY(store.publishOfflineAccess());
  }
  const auto ready = registryBytes(path);
  const auto valid = QJsonDocument::fromJson(ready).object();
  const auto records = valid.value(QStringLiteral("records")).toArray();
  QVERIFY(!records.isEmpty());
  QList<QByteArray> invalid{QJsonDocument(records).toJson(QJsonDocument::Compact)};
  auto addInvalid = [&](const QString &key, const QJsonValue &value) {
    auto envelope = valid;
    envelope.insert(key, value);
    invalid.append(QJsonDocument(envelope).toJson(QJsonDocument::Compact));
  };
  addInvalid(QStringLiteral("version"), 3);
  addInvalid(QStringLiteral("offlineReady"), QStringLiteral("true"));
  addInvalid(QStringLiteral("unknown"), true);
  addInvalid(QStringLiteral("records"), QJsonArray{records.at(0), records.at(0)});
  auto record = records.at(0).toObject();
  record.remove(QStringLiteral("expiresAt"));
  addInvalid(QStringLiteral("records"), QJsonArray{record});
  invalid.append(QByteArray("{\"offlineReady\":false,") + ready.mid(1));
  for (const auto &bytes : std::as_const(invalid)) {
    QVERIFY(overwriteRegistry(path, bytes));
    for (const auto mode : {ApiCredentialStore::Mode::Offline, ApiCredentialStore::Mode::Desktop}) {
      ApiCredentialStore store(directory, mode);
      ApiAuth auth(store);
      QVERIFY(!auth.load(&error));
      QVERIFY(!auth.authenticate(client.secret.toLatin1()));
      QVERIFY(!store.publishOfflineAccess());
      QVERIFY(registryBytes(path) == bytes);
    }
  }

  // A valid startup does not license overwriting damaged storage later at shutdown.
  QVERIFY(overwriteRegistry(path, ready));
  ApiCredentialStore store(directory);
  ApiAuth auth(store);
  QVERIFY2(auth.load(&error), qPrintable(error));
  QVERIFY(overwriteRegistry(path, "{broken"));
  QVERIFY(!store.publishOfflineAccess());
  QVERIFY(registryBytes(path) == QByteArray("{broken"));
}

void TestHttpApiLifecycle::expiredOfflineGrantIsRejected() {
  QTemporaryDir temporary;
  QVERIFY(temporary.isValid());
  const auto directory = temporary.filePath(QStringLiteral("http-api"));
  const auto path = QDir(directory).filePath(QStringLiteral("tokens.json"));
  QString error;
  ApiIssuedToken client;
  {
    ApiCredentialStore store(directory);
    ApiAuth auth(store);
    QCOMPARE(auth.issue(offlineWriteGrant(), &client, &error), ApiAuth::IssueResult::Issued);
    QVERIFY(store.publishOfflineAccess());
  }
  ApiCredentialStore store(directory, ApiCredentialStore::Mode::Offline);
  ApiAuth auth(store);
  QVERIFY2(auth.load(&error), qPrintable(error));
  const auto principal = auth.authenticate(client.secret.toLatin1());
  QVERIFY(principal);
  const auto commit = auth.authorizer(*principal, {});
  QVERIFY(commit());
  ApiCommand append;
  append.kind = ApiCommandKind::AppendContent;
  append.notebookId = QStringLiteral("fixture-notebook");
  const auto write = auth.authorizer(*principal, append);
  QVERIFY(write());
  auto registry = QJsonDocument::fromJson(registryBytes(path)).object();
  auto record = registry.value(QStringLiteral("records")).toArray().at(0).toObject();
  const auto now = QDateTime::currentDateTimeUtc();
  record.insert(QStringLiteral("issuedAt"), now.addDays(-2).toString(Qt::ISODateWithMs));
  record.insert(QStringLiteral("expiresAt"), now.addDays(-1).toString(Qt::ISODateWithMs));
  registry.insert(QStringLiteral("records"), QJsonArray{record});
  const auto expired = QJsonDocument(registry).toJson(QJsonDocument::Compact);
  QVERIFY(overwriteRegistry(path, expired));
  QVERIFY2(auth.load(&error), qPrintable(error));
  QVERIFY(!auth.authenticate(client.secret.toLatin1()));
  QVERIFY(!auth.isAuthorized(*principal, {}));
  QVERIFY(!auth.authorizer(*principal, {})());
  QVERIFY(!commit());
  QVERIFY(!auth.isAuthorized(*principal, append));
  QVERIFY(!write());
  QVERIFY(registryBytes(path) == expired);
}

void TestHttpApiLifecycle::unsafeOrCorruptStoreFailsClosed() {
  QTemporaryDir temporary;
  QVERIFY(temporary.isValid());
  const auto directory = temporary.filePath(QStringLiteral("http-api"));
  const auto path = QDir(directory).filePath(QStringLiteral("tokens.json"));
  ApiCredentialStore store(directory);
  ApiAuth auth(store);
  ApiIssuedToken token;
  QString error;
  QVERIFY2(auth.load(&error), qPrintable(error));
  QCOMPARE(auth.issue(grant(), &token, &error), ApiAuth::IssueResult::Issued);

  QFile registry(path);
  QVERIFY(registry.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(registry.write("{broken"), qint64(7));
  registry.close();
  QJsonArray records;
  QVERIFY(!store.load(&records, &error));
  QCOMPARE(error, QStringLiteral("credential_store_corrupt"));
  QVERIFY(registry.open(QIODevice::ReadOnly));
  QCOMPARE(registry.readAll(), QByteArray("{broken"));
  registry.close();

#ifdef Q_OS_WIN
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;WD)", SDDL_REVISION_1,
                                                               &descriptor, nullptr));
  const auto freeDescriptor = qScopeGuard([&]() { LocalFree(descriptor); });
  PACL acl = nullptr;
  BOOL present = FALSE;
  BOOL defaulted = FALSE;
  QVERIFY(GetSecurityDescriptorDacl(descriptor, &present, &acl, &defaulted));
  QVERIFY(present);
  auto native = QDir::toNativeSeparators(path);
  QCOMPARE(SetNamedSecurityInfoW(reinterpret_cast<LPWSTR>(native.data()), SE_FILE_OBJECT,
                                 DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                 nullptr, nullptr, acl, nullptr),
           DWORD(ERROR_SUCCESS));
#else
  QCOMPARE(chmod(QFile::encodeName(path).constData(), 0644), 0);
#endif
  QVERIFY(!store.load(&records, &error));
  QCOMPARE(error, QStringLiteral("credential_store_permissions"));
}

void TestHttpApiLifecycle::controllerOwnsStartupDisableAndRevocation() {
  // vxcore test mode uses a fixed child name under the OS temp directory. Give
  // this process a unique parent so parallel test executables cannot share it.
  QTemporaryDir temporary;
  QVERIFY(temporary.isValid());
  const QList<QByteArray> keys{QByteArray("TMP"), QByteArray("TEMP"), QByteArray("TMPDIR")};
  QMap<QByteArray, QByteArray> previous;
  QSet<QByteArray> present;
  for (const auto &key : keys) {
    if (qEnvironmentVariableIsSet(key.constData())) {
      present.insert(key);
    }
    previous.insert(key, qgetenv(key.constData()));
    qputenv(key.constData(), QFile::encodeName(temporary.path()));
  }
  const auto restoreEnvironment = qScopeGuard([&]() {
    for (const auto &key : keys) {
      if (present.contains(key)) {
        qputenv(key.constData(), previous.value(key));
      } else {
        qunsetenv(key.constData());
      }
    }
  });
  vxcore_set_test_mode(1);
  VxCoreContextHandle context = nullptr;
  QCOMPARE(vxcore_context_create(nullptr, &context), VXCORE_OK);
  QVERIFY(context);
  const auto destroyContext = qScopeGuard([&]() { vxcore_context_destroy(context); });
  ServiceLocator services;
  ConfigCoreService configCore(context);
  ConfigMgr2 config(&configCore);
  config.init();
  HookManager hooks;
  NotebookIoGate gate;
  SyncWorkQueueManager queues;
  NotebookCoreService notebooks(context);
  notebooks.setHookManager(&hooks);
  notebooks.setNotebookIoGate(&gate);
  BufferService buffers(context, &hooks, &gate);
  buffers.setSyncWorkQueueManager(&queues);
  CommentService comments(&notebooks, &gate, &hooks);
  NotificationService notifications;
  SearchCoreService searchCore(context);
  SearchService search(&searchCore);
  services.registerService<ConfigMgr2>(&config);
  services.registerService<ConfigCoreService>(&configCore);
  services.registerService<NotebookCoreService>(&notebooks);
  services.registerService<BufferService>(&buffers);
  services.registerService<NotebookIoGate>(&gate);
  services.registerService<HookManager>(&hooks);
  services.registerService<SyncWorkQueueManager>(&queues);
  services.registerService<CommentService>(&comments);
  services.registerService<NotificationService>(&notifications);
  services.registerService<SearchService>(&search);
  services.registerService<SearchCoreService>(&searchCore);
  const auto notebook =
      notebooks.createNotebook(temporary.filePath(QStringLiteral("notebook")),
                               QStringLiteral("{\"name\":\"API fixture\"}"), NotebookType::Bundled);
  QVERIFY(!notebook.isEmpty());
  const auto port = availablePort();
  QVERIFY(port != 0);
  auto &settings = config.getSessionConfig().getHttpApiConfig();
  settings.setAddress(QStringLiteral("127.0.0.1"));
  settings.setPort(port);
  settings.setEnabled(false);
  QString token;
  QString tokenId;
  QString error;
#ifdef Q_OS_WIN
  const auto registryDirectory =
      QDir(config.getUserConfigPath()).filePath(QStringLiteral("http-api"));
#else
  const auto registryDirectory = config.getFileFromConfigFolder(QStringLiteral("http-api"));
#endif
  QCOMPARE(
      ApiCredentialStore::directoryForProfile(config.getAppDataPath(), config.getUserConfigPath()),
      registryDirectory);
  ApiCredentialStore reader(registryDirectory, ApiCredentialStore::Mode::Offline);
  ApiAuth offline(reader);
  QString offlineToken;
  const auto registry = QDir(registryDirectory).filePath(QStringLiteral("tokens.json"));
  {
    HttpApiController controller(services);
    QVERIFY(!controller.isListening());
    QVERIFY(!QFileInfo::exists(registryDirectory));
    QVERIFY2(controller.issueToken(QStringLiteral("Agent"), {notebook},
                                   {QStringLiteral("notes:read")}, std::nullopt, &token, &error),
             qPrintable(error));
    QVERIFY(!controller.isListening());
    {
      ApiCredentialStore persistedStore(registryDirectory);
      ApiAuth persistedAuth(persistedStore);
      QVERIFY2(persistedAuth.load(&error), qPrintable(error));
      QVERIFY(persistedAuth.authenticate(token.toUtf8()).has_value());
    }
#ifdef Q_OS_WIN
    QVERIFY(!QFileInfo::exists(config.getFileFromConfigFolder(QStringLiteral("http-api"))));
#endif
    tokenId = token.section(QLatin1Char('.'), 0, 0);
    settings.setEnabled(true);
    QVERIFY2(controller.apply(&error), qPrintable(error));
    QVERIFY(!controller.isListening());
    controller.applicationReady();
    QVERIFY2(controller.isListening(), qPrintable(controller.statusText()));
    QCOMPARE(request(controller.endpoint()).status, 401);
    QCOMPARE(request(controller.endpoint(), token).status, 200);

    QString rejectedSecret;
    QVERIFY(!controller.issueToken(QStringLiteral("Invalid client"), {notebook}, {},
                                   QDateTime::currentDateTimeUtc().addDays(1), &rejectedSecret,
                                   &error));
    QVERIFY(rejectedSecret.isEmpty());
    QCOMPARE(request(controller.endpoint(), token).status, 200);

    const auto backup = registry + QStringLiteral(".saved");
    QVERIFY(QFile::rename(registry, backup));
    {
      const auto restoreRegistry = qScopeGuard([&]() {
        QDir().rmdir(registry);
        QFile::rename(backup, registry);
      });
      QVERIFY(QDir().mkdir(registry));
      QVERIFY(!controller.issueToken(
          QStringLiteral("Storage failure"), {notebook}, {QStringLiteral("notes:read")},
          QDateTime::currentDateTimeUtc().addDays(1), &rejectedSecret, &error));
      QVERIFY(rejectedSecret.isEmpty());
      QCOMPARE(request(controller.endpoint(), token).status, 0);
    }
    QVERIFY2(controller.apply(&error), qPrintable(error));
    QCOMPARE(request(controller.endpoint(), token).status, 200);

    settings.setEnabled(false);
    QVERIFY2(controller.apply(&error), qPrintable(error));
    QVERIFY(!controller.isListening());
    QCOMPARE(request(controller.endpoint(), token).status, 0);
    settings.setEnabled(true);
    QVERIFY2(controller.apply(&error), qPrintable(error));
    QCOMPARE(request(controller.endpoint(), token).status, 200);

    settings.setAddress(QStringLiteral("0.0.0.0"));
    QVERIFY(!controller.apply(&error));
    QVERIFY(!controller.isListening());
    settings.setAddress(QStringLiteral("127.0.0.1"));
    QVERIFY2(controller.apply(&error), qPrintable(error));

    QTcpSocket partial;
    partial.connectToHost(QHostAddress::LocalHost, port);
    QVERIFY(partial.waitForConnected(1000));
    partial.write("GET /api/v1/info HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer ");
    if (partial.bytesToWrite() > 0) {
      QVERIFY(partial.waitForBytesWritten(1000));
    }
    QElapsedTimer stopTimer;
    stopTimer.start();
    controller.shutdown();
    QVERIFY2(stopTimer.elapsed() < 3000, "HTTP shutdown waited for an unfinished socket request");
    QVERIFY(!controller.isListening());
  }
  std::unique_ptr<ApiCredentialStore> publication;
  {
    HttpApiController controller(services);
    controller.applicationReady();
    QVERIFY2(controller.isListening(), qPrintable(controller.statusText()));
    QCOMPARE(request(controller.endpoint(), token).status, 200);
    QVERIFY2(controller.revokeToken(tokenId, &error), qPrintable(error));
    QCOMPARE(request(controller.endpoint(), token).status, 401);
    QVERIFY2(controller.issueToken(QStringLiteral("Offline agent"), {notebook},
                                   offlineWriteGrant().scopes, std::nullopt, &offlineToken, &error),
             qPrintable(error));
    QVERIFY(!controller.takeOfflineStore());
    QVERIFY(!offline.load(&error));
    controller.shutdown();
    QVERIFY(!offline.load(&error));
    publication = controller.takeOfflineStore();
    QVERIFY(publication);
    QVERIFY(!controller.takeOfflineStore());
  }
  QVERIFY(!offline.load(&error));
  QVERIFY(publication->publishOfflineAccess());
  QVERIFY2(offline.load(&error), qPrintable(error));
  const auto issued = offline.authenticate(offlineToken.toLatin1());
  QVERIFY(issued);
  QCOMPARE(issued->scopes, offlineWriteGrant().scopes);
  {
    HttpApiController controller(services);
    controller.applicationReady();
    QVERIFY2(controller.isListening(), qPrintable(controller.statusText()));
    QCOMPARE(request(controller.endpoint(), token).status, 401);
    QVERIFY(!offline.load(&error));
    QCOMPARE(request(controller.endpoint(), offlineToken).status, 200);
    QVERIFY(notifications.messages().isEmpty());
    QString failureToken;
    QVERIFY2(controller.issueToken(QStringLiteral("Notification failure"), {notebook},
                                   offlineGrant().scopes, std::nullopt, &failureToken, &error),
             qPrintable(error));
    QVERIFY(notifications.messages().isEmpty());
    const auto backup = registry + QStringLiteral(".saved");
    QVERIFY(QFile::rename(registry, backup));
    const auto restoreRegistry = qScopeGuard([&]() {
      QDir().rmdir(registry);
      QFile::rename(backup, registry);
    });
    QVERIFY(QDir().mkdir(registry));
    QVERIFY(!controller.revokeToken(failureToken.section(QLatin1Char('.'), 0, 0), &error));
    QVERIFY(!controller.isListening());
    QCOMPARE(notifications.activeCount(), 1);
    const auto &message = notifications.messages().constFirst();
    QCOMPARE(message.m_severity, NotificationMessage::Severity::Error);
    QCOMPARE(message.m_attention, NotificationMessage::Attention::Interrupt);
    QCOMPARE(message.m_duration, NotificationMessage::Duration::Persist);
    QCOMPARE(message.m_category, QStringLiteral("httpapi"));
    QVERIFY(!message.m_text.contains(failureToken));
    controller.shutdown();
  }
  QVERIFY(!offline.load(&error));
  {
    notifications.clearAll();
    HttpApiController controller(services);
    controller.applicationReady();
    QCOMPARE(notifications.activeCount(), 1);
    const auto &recovery = notifications.messages().constFirst();
    QCOMPARE(recovery.m_category, QStringLiteral("httpapi"));
    QCOMPARE(recovery.m_duration, NotificationMessage::Duration::Persist);
    QVERIFY(!recovery.m_text.contains(offlineToken));
    QVERIFY2(controller.isListening(), qPrintable(controller.statusText()));
    QCOMPARE(request(controller.endpoint(), offlineToken).status, 401);
    controller.shutdown();
    auto interrupted = controller.takeOfflineStore();
    QVERIFY(interrupted);
    QVERIFY(!interrupted->publishOfflineAccess());
  }
}

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  const auto arguments = app.arguments();
  if (arguments.size() == 2 && arguments.at(1) == QStringLiteral("--interrupt-desktop")) {
    ApiCredentialStore store(QDir::currentPath());
    ApiAuth auth(store);
    QString error;
    std::_Exit(auth.load(&error) && !auth.tokens().isEmpty() ? EXIT_SUCCESS : EXIT_FAILURE);
  }
  TestHttpApiLifecycle test;
  return QTest::qExec(&test, argc, argv);
}
#include "test_httpapilifecycle.moc"
