#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLibraryInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>
#include <api/apiauth.h>
#include <core/storageownership.h>
#include <cstdio>
#include <integrations/httpapi/apicredentialstore.h>
#include <vxcore/vxcore.h>
#include <vxcore/vxcore_log.h>

using namespace vnotex;

namespace {
using Role = StorageOwnership::Role;

struct CoreString {
  char *value = nullptr;
  ~CoreString() { vxcore_string_free(value); }
};

struct Context {
  explicit Context(Role role) : ownership(role) {}
  ~Context() { vxcore_context_destroy(handle); }

  bool begin(const QString &app, const QString &local) {
    CoreString actualApp, actualLocal;
    // Never finish startup on a fallback profile, even in the copied test process.
    return vxcore_context_begin_startup(&handle) == VXCORE_OK &&
           vxcore_context_get_data_path(handle, VXCORE_DATA_APP, &actualApp.value) == VXCORE_OK &&
           vxcore_context_get_data_path(handle, VXCORE_DATA_LOCAL, &actualLocal.value) ==
               VXCORE_OK &&
           QFileInfo(QString::fromUtf8(actualApp.value)) == QFileInfo(app) &&
           QFileInfo(QString::fromUtf8(actualLocal.value)) == QFileInfo(local) &&
           ownership.acquireProfile(app, local) && ownership.attach(handle);
  }

  StorageOwnership ownership;
  VxCoreContextHandle handle = nullptr;
};

bool writeFile(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
}

QByteArray readFile(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Pause inside the real save after staging bytes but before publication.
int pauseWrite(const QDir &profile, const QByteArray &book) {
  Context writer(Role::Local);
  CoreString buffer;
  const auto *id = book.constData();
  if (!writer.begin(profile.filePath("config/app"), profile.filePath("config/local")) ||
      vxcore_context_finish_headless_startup(writer.handle, &id, 1) != VXCORE_OK ||
      vxcore_notebook_prepare_offline_write(writer.handle, id, "FieldLog.md", "") != VXCORE_OK ||
      vxcore_buffer_open(writer.handle, id, "FieldLog.md", &buffer.value) != VXCORE_OK ||
      vxcore_buffer_set_content_raw(writer.handle, buffer.value, "pending", 7) != VXCORE_OK)
    return 1;
  vxcore_log_set_level(VXCORE_LOG_LEVEL_DEBUG);
  vxcore_log_set_handler(
      [](VxCoreLogLevel, const char *, int, const char *message, void *) {
        if (qstrcmp(message, "Staged offline note content") == 0) {
          std::puts("STAGED");
          std::fflush(stdout);
          std::getchar();
        }
      },
      nullptr);
  const auto result = vxcore_buffer_save(writer.handle, buffer.value);
  return result == VXCORE_OK ? 0 : result == VXCORE_ERR_FILE_CHANGED_OUTSIDE ? 3 : 2;
}

const QFileInfo cliBinary(QStringLiteral(VNOTE_CLI_PATH));

// Run the QtTest case itself beside the CLI. Both processes then see the same portable
// profile, including the native raw notebook metadata. No test-mode or user profile.
int runPortable(const QStringList &arguments) {
  QTemporaryDir directory;
  const QFileInfo self(QCoreApplication::applicationFilePath());
  const auto helper = directory.filePath(self.fileName());
  if (!directory.isValid() || !QDir(directory.path()).mkpath("config/app") ||
      !QDir(directory.path()).mkpath("config/local") || !QFile::copy(self.filePath(), helper) ||
      !QFile::copy(cliBinary.filePath(), directory.filePath(cliBinary.fileName()))) {
    qCritical("Could not prepare the disposable local CLI profile");
    return 1;
  }

  auto env = QProcessEnvironment::systemEnvironment();
  env.remove("VNOTE_API_TOKEN");
  env.remove("VNOTE_API_URL");
  env.insert("QT_PLUGIN_PATH", QCoreApplication::libraryPaths().join(QDir::listSeparator()));
#ifdef Q_OS_WIN
  const auto variable = QStringLiteral("PATH");
  const auto qt = QLibraryInfo::path(QLibraryInfo::BinariesPath);
#else
#ifdef Q_OS_MACOS
  const auto variable = QStringLiteral("DYLD_LIBRARY_PATH");
#else
  const auto variable = QStringLiteral("LD_LIBRARY_PATH");
#endif
  const auto qt = QLibraryInfo::path(QLibraryInfo::LibrariesPath);
#endif
  QStringList paths{cliBinary.absolutePath(), self.absolutePath(), qt};
  if (!env.value(variable).isEmpty())
    paths.append(env.value(variable));
  env.insert(variable, QDir::toNativeSeparators(paths.join(QDir::listSeparator())));
  QProcess child;
  child.setProcessEnvironment(env);
  child.setProcessChannelMode(QProcess::ForwardedChannels);
  child.start(helper, QStringList{"--portable-test", directory.path()} + arguments);
  if (!child.waitForFinished(90000) || child.exitStatus() != QProcess::NormalExit) {
    qCritical("The portable local CLI test process did not finish normally");
    return 1;
  }
  return child.exitCode();
}
} // namespace

class TestCliLocal : public QObject {
  Q_OBJECT
private:
  const QDir profile{QCoreApplication::applicationDirPath()};
  const QString app = profile.filePath("config/app");
  const QString local = profile.filePath("config/local");
  QTemporaryDir notebookArea;
  const QString bundled = notebookArea.filePath("bundled");
  const QString raw = notebookArea.filePath("private-root/RawShelf");
  const QString session = profile.filePath("config/local/vxsession.json");
  const QByteArray publicText = QStringLiteral("fieldneedle bundled \u03bb\n").toUtf8();
  const QByteArray privateText = "fieldneedle private-body\n";
  QString bookId, noteId, protectedId, rawId, rawNoteId, ignoredNoteId;
  QMap<QString, QByteArray> snapshots;
  QJsonObject data, error;

  void seedDesktop() {
    Context desktop(Role::Desktop);
    QVERIFY(desktop.begin(app, local));
    auto ctx = desktop.handle;
    QCOMPARE(vxcore_context_finish_startup(ctx), VXCORE_OK);
    QCOMPARE(vxcore_context_update_config(ctx, R"({"recoverLastSession":true})"), VXCORE_OK);
    CoreString book, note, other, otherNote, buffer, workspace;
    QCOMPARE(vxcore_notebook_create(ctx, bundled.toUtf8().constData(), R"({"name":"FieldShelf"})",
                                    VXCORE_NOTEBOOK_BUNDLED, &book.value),
             VXCORE_OK);
    QCOMPARE(vxcore_file_create(ctx, book.value, ".", "FieldLog.md", &note.value), VXCORE_OK);
    QVERIFY(writeFile(bundled + "/FieldLog.md", publicText));
    QVERIFY(writeFile(bundled + "/Hidden.vne", "fieldneedle protected-body"));
    QCOMPARE(vxcore_node_index(ctx, book.value, "Hidden.vne"), VXCORE_OK);
    CoreString hidden;
    QCOMPARE(vxcore_node_get_config(ctx, book.value, "Hidden.vne", &hidden.value), VXCORE_OK);
    protectedId = QJsonDocument::fromJson(hidden.value).object().value("id").toString();
    QVERIFY(!protectedId.isEmpty());
    QCOMPARE(vxcore_notebook_set_trusted(ctx, book.value, true), VXCORE_OK);
    QCOMPARE(vxcore_notebook_create(ctx, raw.toUtf8().constData(), R"({"name":"RawShelf"})",
                                    VXCORE_NOTEBOOK_RAW, &other.value),
             VXCORE_OK);
    QCOMPARE(vxcore_file_create(ctx, other.value, ".", "PrivateLog.md", &otherNote.value),
             VXCORE_OK);
    QVERIFY(writeFile(raw + "/PrivateLog.md", privateText));
    CoreString folder, ignored;
    QCOMPARE(vxcore_folder_create(ctx, other.value, ".", "Archive", &folder.value), VXCORE_OK);
    QCOMPARE(vxcore_file_create(ctx, other.value, "Archive", "Ignored.md", &ignored.value),
             VXCORE_OK);
    ignoredNoteId = QString::fromUtf8(ignored.value);
    QVERIFY(writeFile(raw + "/Archive/Ignored.md", "fieldneedle ignored"));
    QCOMPARE(vxcore_notebook_update_config(ctx, other.value,
                                           R"({"name":"RawShelf","ignored":["Archive"]})"),
             VXCORE_OK);
    bookId = QString::fromUtf8(book.value);
    noteId = QString::fromUtf8(note.value);
    rawId = QString::fromUtf8(other.value);
    rawNoteId = QString::fromUtf8(otherNote.value);
    QCOMPARE(vxcore_buffer_open(ctx, book.value, "FieldLog.md", &buffer.value), VXCORE_OK);
    QCOMPARE(vxcore_workspace_create(ctx, "DesktopTabs", &workspace.value), VXCORE_OK);
    QCOMPARE(vxcore_workspace_add_buffer(ctx, workspace.value, buffer.value), VXCORE_OK);
    QCOMPARE(vxcore_workspace_set_current(ctx, workspace.value), VXCORE_OK);
    // Build a complete, independent root index for the legacy registration.
    // Missing folder metadata correctly prevents global UUID verification on save.
    CoreString legacy;
    QCOMPARE(vxcore_notebook_create(ctx, notebookArea.filePath("legacy").toUtf8().constData(),
                                    R"({"name":"Legacy"})", VXCORE_NOTEBOOK_BUNDLED, &legacy.value),
             VXCORE_OK);
    QCOMPARE(vxcore_notebook_close(ctx, legacy.value), VXCORE_OK);
    QCOMPARE(vxcore_prepare_shutdown(ctx), VXCORE_OK);
  }

  void unchanged() const {
    for (auto it = snapshots.cbegin(); it != snapshots.cend(); ++it)
      QCOMPARE(readFile(it.key()), it.value());
    QVERIFY(!QFileInfo::exists(bundled + "/Forbidden.md"));
    QVERIFY(!QFileInfo::exists(raw + "/Forbidden.md"));
  }

  QByteArray rpcInput(const QString &method, const QJsonObject &params = {}) const {
    const QJsonObject request{
        {"version", 1}, {"id", "offline-1"}, {"method", method}, {"params", params}};
    return QJsonDocument(request).toJson(QJsonDocument::Compact);
  }

  void run(const QStringList &args, int expected = 0, const QString &token = {},
           const QByteArray &input = {}, const QString &url = {}) {
    execute(QStringList{"--backend", "local"} + args, expected, token, input, "local", url);
  }

  void execute(const QStringList &args, int expected = 0, const QString &token = {},
               const QByteArray &input = {}, const QString &backend = "local",
               const QString &url = {}) {
    auto env = QProcessEnvironment::systemEnvironment();
    if (!token.isNull())
      env.insert("VNOTE_API_TOKEN", token);
    if (!url.isNull())
      env.insert("VNOTE_API_URL", url);
    QProcess cli;
    cli.setProcessEnvironment(env);
    const auto command = args.contains("rpc") ? args : QStringList{"--json", "--verbose"} + args;
    cli.start(profile.filePath(cliBinary.fileName()), command);
    if (!input.isEmpty())
      QCOMPARE(cli.write(input), input.size());
    finish(cli, expected, token, backend);
  }

  void finish(QProcess &cli, int expected, const QString &token, const QString &backend) {
    data = {};
    error = {};
    // Keep the loopback peer responsive while the child performs HTTP discovery.
    QSignalSpy finished(&cli, &QProcess::finished);
    cli.closeWriteChannel();
    QVERIFY(cli.state() == QProcess::NotRunning || finished.wait(10000));
    unchanged();
    QCOMPARE(cli.exitStatus(), QProcess::NormalExit);
    QCOMPARE(cli.exitCode(), expected);
    const auto out = cli.readAllStandardOutput();
    const auto err = cli.readAllStandardError();
    if (!token.isEmpty()) {
      const auto secret = token.mid(token.indexOf('.') + 1).toUtf8();
      QVERIFY(!out.contains(secret) && !err.contains(secret));
    }
    for (const auto *marker : {"Hidden.vne", "protected-body", "DesktopTabs", "private-root"})
      QVERIFY(!out.contains(marker) && !err.contains(marker));
    for (const auto *marker : {"RawShelf", "PrivateLog.md", "private-body"})
      QVERIFY(!err.contains(marker) && (token.isNull() || !out.contains(marker)));
    for (const auto *marker : {"FieldShelf", "FieldLog.md", "fieldneedle", "Forbidden.md"})
      QVERIFY(!err.contains(marker) && (!expected || !out.contains(marker)));
    QVERIFY(!err.contains(profile.dirName().toUtf8()));
    const auto envelope = QJsonDocument::fromJson(out).object();
    QCOMPARE(envelope.value("version").toInt(), 1);
    QCOMPARE(envelope.value("ok"), QJsonValue(expected == 0));
    if (cli.arguments().contains("rpc"))
      QCOMPARE(envelope.value("id"), QJsonValue("offline-1"));
    if (expected != 2 && expected != 8 && !backend.isEmpty())
      QCOMPARE(envelope.value("backend").toString(), backend);
    if (expected) {
      QVERIFY(!envelope.contains("data"));
      error = envelope.value("error").toObject();
      QVERIFY(!error.value("code").toString().isEmpty());
    } else {
      data = envelope.value("data").toObject();
    }
  }

  void saved(const QJsonObject &operation, const QString &book, const QString &id) const {
    QVERIFY(!operation.contains("id")); // Offline writes have no pollable operation registry.
    QCOMPARE(operation.value("state").toString(), QStringLiteral("succeeded"));
    QCOMPARE(operation.value("committed"), QJsonValue(true));
    QCOMPARE(operation.value("saved"), QJsonValue(true));
    const auto resource = operation.value("resource").toObject();
    QCOMPARE(resource.value("notebookId").toString(), book);
    QCOMPARE(resource.value("id").toString(), id);
    QVERIFY(!resource.value("contentVersion").toString().isEmpty());
    QVERIFY(!resource.value("metadataVersion").toString().isEmpty());
    QVERIFY(!resource.value("recoveryRequired").toBool());
  }

  void rejected() const {
    const auto operation = error.value("operation").toObject();
    QVERIFY(!operation.contains("id"));
    QCOMPARE(operation.value("state").toString(), QStringLiteral("failed"));
    QCOMPARE(operation.value("committed"), QJsonValue(false));
    QCOMPARE(operation.value("saved"), QJsonValue(false));
  }

  void snapshotDesktopSession() {
    const auto state = QJsonDocument::fromJson(readFile(session)).object();
    QCOMPARE(state.value("buffers").toArray().size(), 1);
    QCOMPARE(state.value("workspaces").toArray().size(), 1);
    snapshots[session] = QJsonDocument(state).toJson() + "\n  \n";
    QVERIFY(writeFile(session, snapshots.value(session)));
  }

private slots:
  void initTestCase() {
    QVERIFY(notebookArea.isValid());
    QVERIFY(QDir(app).exists() && QDir(app).isEmpty());
    QVERIFY(QDir(local).exists() && QDir(local).isEmpty());
    QVERIFY(profile.mkpath(raw));
    QVERIFY(profile.mkpath(bundled));
    seedDesktop();
    QVERIFY(!bookId.isEmpty() && !noteId.isEmpty() && !rawId.isEmpty() && !rawNoteId.isEmpty());
    auto state = QJsonDocument::fromJson(readFile(session)).object();
    auto registrations = state.value("notebooks").toArray();
    QCOMPARE(registrations.size(), 2);
    // vxcore_notebook_set_read_only changes only the live flag. Seed the saved registration.
    for (auto entry : registrations) {
      auto record = entry.toObject();
      if (record.value("id").toString() == rawId) {
        record.insert("readOnly", true);
        entry = record;
      }
    }
    // A valid legacy bundle can have an ID outside the CLI's address grammar.
    // It must not poison discovery or an all-notebook search for the other books.
    const auto legacy = notebookArea.filePath("legacy");
    auto config = QJsonDocument::fromJson(readFile(legacy + "/vx_notebook/config.json")).object();
    QVERIFY(!config.isEmpty());
    config.insert("id", "project.one");
    QVERIFY(writeFile(legacy + "/vx_notebook/config.json", QJsonDocument(config).toJson()));
    registrations.append(
        QJsonObject{{"id", "project.one"}, {"type", "bundled"}, {"rootFolder", legacy}});
    state.insert("notebooks", registrations);
    QCOMPARE(state.value("buffers").toArray().size(), 1);
    QCOMPARE(state.value("workspaces").toArray().size(), 1);
    // Noncanonical whitespace makes even a logically identical rewrite observable.
    QVERIFY(writeFile(session, QJsonDocument(state).toJson() + "\n  \n"));
    QVERIFY(writeFile(local + "/session.json", "{ \"lastWorkspace\": \"DesktopTabs\" }\n"));
    for (const auto &path :
         {session, local + "/session.json", app + "/vxcore.json", bundled + "/FieldLog.md",
          bundled + "/Hidden.vne", raw + "/PrivateLog.md"}) {
      const auto content = readFile(path);
      QVERIFY(!content.isEmpty());
      snapshots.insert(path, content);
    }
  }

  void headlessDoesNotRestoreDesktopTabs() {
    {
      Context headless(Role::Local);
      QVERIFY(headless.begin(app, local));
      auto ctx = headless.handle;
      QCOMPARE(vxcore_context_finish_headless_startup(ctx, nullptr, 0), VXCORE_OK);
      CoreString legacyConfig;
      QCOMPARE(vxcore_notebook_get_config(ctx, "project.one", &legacyConfig.value), VXCORE_OK);
      CoreString buffers, workspaces;
      QCOMPARE(vxcore_buffer_list(ctx, &buffers.value), VXCORE_OK);
      QCOMPARE(vxcore_workspace_list(ctx, &workspaces.value), VXCORE_OK);
      QCOMPARE(QJsonDocument::fromJson(buffers.value), QJsonDocument(QJsonArray{}));
      QCOMPARE(QJsonDocument::fromJson(workspaces.value), QJsonDocument(QJsonArray{}));
      bool trusted = false;
      QCOMPARE(vxcore_notebook_is_trusted(ctx, bookId.toUtf8().constData(), &trusted), VXCORE_OK);
      QVERIFY(trusted);
      unchanged();
      QCOMPARE(vxcore_prepare_shutdown(ctx), VXCORE_OK);
    }
    unchanged();
  }

  void ownerReadsRegisteredSavedData() {
    run({"info"});
    const auto capabilities = data.value("capabilities").toArray();
    QVERIFY(capabilities.contains("savedContent") && capabilities.contains("search"));
    for (const auto *operation : {"create", "replace", "append", "rename"})
      QVERIFY(capabilities.contains(operation));
    QVERIFY(!capabilities.contains("liveContent") && capabilities.contains("trash"));
    run({"--auth", "owner", "doctor"});
    QCOMPARE(data.value("visibleNotebookCount").toInt(), 2);
    run({"notebook", "list"});
    const auto books = data.value("items").toArray();
    QCOMPARE(books.size(), 2);
    QMap<QString, bool> flags;
    for (const auto &entry : books) {
      const auto book = entry.toObject();
      const auto caps = book.value("capabilities").toObject();
      QCOMPARE(caps.value("write"), QJsonValue(book.value("id") == bookId));
      QCOMPARE(caps.value("trash"), QJsonValue(book.value("id") == bookId));
      flags.insert(book.value("id").toString(), book.value("readOnly").toBool());
    }
    QVERIFY(flags.contains(bookId) && !flags.value(bookId));
    QVERIFY(flags.value(rawId));
    run({"folder", "list", "-n", "FieldShelf"});
    const auto visible = data.value("items").toArray();
    QCOMPARE(visible.size(), 1);
    QCOMPARE(visible.first().toObject().value("id").toString(), noteId);
    run({"note", "info", "--notebook-id", bookId, "--id", noteId});
    QCOMPARE(data.value("id").toString(), noteId);
    const auto caps = data.value("capabilities").toObject();
    QCOMPARE(caps.value("writeContent"), QJsonValue(true));
    QCOMPARE(caps.value("rename"), QJsonValue(true));
    QCOMPARE(caps.value("trash"), QJsonValue(true));
    run({"note", "list", "--notebook-id", rawId});
    const auto notes = data.value("items").toArray();
    QCOMPARE(notes.size(), 1);
    QCOMPARE(notes.first().toObject().value("id").toString(), rawNoteId);
    run({"note", "read", "--notebook-id", rawId, "--id", rawNoteId});
    QCOMPARE(data.value("text").toString().toUtf8(), privateText);
    run({"note", "read", "--notebook-id", rawId, "--id", ignoredNoteId}, 5);
    run({"note", "read", "-n", "FieldShelf", "FieldLog.md"});
    QCOMPARE(data.value("id").toString(), noteId);
    QCOMPARE(data.value("text").toString().toUtf8(), publicText);
    QCOMPARE(data.value("view").toString(), QStringLiteral("saved"));
    QCOMPARE(data.value("dirty"), QJsonValue(false));
    run({"search", "fieldneedle"});
    const auto hits = data.value("items").toArray();
    QCOMPARE(hits.size(), 2);
    QMap<QString, QString> matches;
    for (const auto &entry : hits) {
      const auto hit = entry.toObject();
      matches.insert(hit.value("notebookId").toString(), hit.value("id").toString());
    }
    QCOMPARE(matches.value(bookId), noteId);
    QCOMPARE(matches.value(rawId), rawNoteId);
  }

  void clientRequiresPublishedOfflineGrant() {
    const auto directory = ApiCredentialStore::directoryForProfile(app, local);
    QVERIFY(!directory.isEmpty());
    ApiIssuedToken legacy, reader, writer, offlineWriter;
    const QStringList forbidden{"note", "create", "--notebook-id", bookId, "Forbidden.md"};
    const auto rpcCreate =
        rpcInput("note.create", {{"notebookId", bookId}, {"name", "Forbidden.md"}});
    const auto rpcRead = rpcInput("note.read", {{"notebookId", bookId}, {"noteId", noteId}});
    QString error;
    {
      ApiCredentialStore store(directory);
      ApiAuth auth(store);
      QVERIFY(auth.load(&error));
      ApiTokenGrant grant{"client", {bookId}, {"notes:read"}, std::nullopt};
      QCOMPARE(auth.issue(grant, &legacy, &error), ApiAuth::IssueResult::Issued);
      grant.scopes.insert("notes:offline");
      QCOMPARE(auth.issue(grant, &reader, &error), ApiAuth::IssueResult::Issued);
      grant.scopes.unite({"notes:read-live", "notes:write"});
      QCOMPARE(auth.issue(grant, &writer, &error), ApiAuth::IssueResult::Issued);
      grant.scopes.insert("notes:offline-write");
      QCOMPARE(auth.issue(grant, &offlineWriter, &error), ApiAuth::IssueResult::Issued);
      execute(forbidden, 3, offlineWriter.secret);
      run({"doctor"}, 3, reader.secret);
      execute({"rpc"}, 3, offlineWriter.secret, rpcCreate);
      QVERIFY(store.publishOfflineAccess());
    }
    run({"doctor"}, 4, legacy.secret);
    run({"rpc"}, 4, legacy.secret, rpcRead);
    run({"rpc", "--auth", "client"}, 0, reader.secret, rpcRead);
    QCOMPARE(data.value("text").toString().toUtf8(), publicText);
    QCOMPARE(data.value("view").toString(), QStringLiteral("saved"));
    execute({"rpc"}, 5, reader.secret,
            rpcInput("note.read", {{"notebookId", rawId}, {"noteId", rawNoteId}}));
    execute({"rpc"}, 4, writer.secret, rpcCreate);
    run({"--auth", "client", "doctor"}, 0, reader.secret);
    QCOMPARE(data.value("visibleNotebookCount").toInt(), 1);
    run({"notebook", "list"}, 0, reader.secret);
    const auto books = data.value("items").toArray();
    QCOMPARE(books.size(), 1);
    QCOMPARE(books.first().toObject().value("id").toString(), bookId);
    run({"note", "read", "--notebook-id", bookId, "--id", noteId}, 0, reader.secret);
    QCOMPARE(data.value("text").toString().toUtf8(), publicText);
    run({"note", "read", "--notebook-id", rawId, "--id", rawNoteId}, 5, reader.secret);
    run({"search", "--notebook-id", rawId, "fieldneedle"}, 5, reader.secret);
    run({"note", "read", "--live", "--notebook-id", bookId, "--id", noteId}, 8, writer.secret);
    for (const auto &token : {legacy.secret, reader.secret, writer.secret})
      run(forbidden, 4, token);
    execute({"note", "create", "--notebook-id", rawId, "Forbidden.md"}, 5, offlineWriter.secret);
    // Drop HTTP discovery without a response. The published token would allow
    // local creation if a transport failure incorrectly triggered replay.
    QTcpServer peer;
    QVERIFY(peer.listen(QHostAddress::LocalHost));
    QSignalSpy contacts(&peer, &QTcpServer::newConnection);
    connect(&peer, &QTcpServer::newConnection, &peer,
            [&] { peer.nextPendingConnection()->abort(); });
    const auto url = QStringLiteral("http://127.0.0.1:%1/api/v1").arg(peer.serverPort());
    execute(forbidden, 7, offlineWriter.secret, {}, "http", url);
    QVERIFY(!contacts.isEmpty());
    contacts.clear();
    execute({"rpc"}, 7, offlineWriter.secret, rpcCreate, "http", url);
    QVERIFY(!contacts.isEmpty());
    execute({"--backend", "auto", "note", "read", "--notebook-id", bookId, "--id", noteId}, 0,
            offlineWriter.secret);
    QCOMPARE(data.value("text").toString().toUtf8(), publicText);
    const auto version = data.value("contentVersion").toString();
    const QStringList append{"note", "append",  "--notebook-id", bookId, "--id",
                             noteId, "--stdin", "--if-match",    version};
    run(append, 4, writer.secret, "denied");
    snapshots[bundled + "/FieldLog.md"] = publicText + "permitted\n";
    execute(append, 0, offlineWriter.secret, "permitted\n");
    saved(data, bookId, noteId);
    const auto changed = data.value("resource").toObject().value("contentVersion").toString();
    QVERIFY(changed != version);
    execute({"operation", "get", QString(32, 'a') + '.' + QString(32, 'b')}, 8,
            offlineWriter.secret);
    run({"note", "read", "--live", "--notebook-id", bookId, "--id", noteId}, 8,
        offlineWriter.secret);
    run(append, 6, offlineWriter.secret, "stale");
    rejected();
    snapshots[bundled + "/FieldLog.md"] = publicText;
    run({"--auth", "client", "note", "replace", "--notebook-id", bookId, "--id", noteId,
         "--if-match", changed, "--stdin"},
        0, offlineWriter.secret, publicText);
    saved(data, bookId, noteId);

    // The request ID belongs to the envelope only. Offline mutations have no pollable ID.
    QJsonObject params{
        {"notebookId", bookId},
        {"noteId", noteId},
        {"contentVersion", data.value("resource").toObject().value("contentVersion")},
        {"text", "--auth owner\n"}};
    const auto rpcAppend = rpcInput("note.append", params);
    snapshots[bundled + "/FieldLog.md"] = publicText + "--auth owner\n";
    execute({"rpc", "--backend", "auto"}, 0, offlineWriter.secret, rpcAppend);
    saved(data, bookId, noteId);
    params.insert("contentVersion", data.value("resource").toObject().value("contentVersion"));
    run({"rpc"}, 6, offlineWriter.secret, rpcAppend);
    rejected();
    params.insert("text", QString::fromUtf8(publicText));
    snapshots[bundled + "/FieldLog.md"] = publicText;
    run({"rpc"}, 0, offlineWriter.secret, rpcInput("note.replace", params));
    saved(data, bookId, noteId);
    run({"rpc"}, 8, offlineWriter.secret,
        rpcInput("operation.get", {{"operationId", QString(32, 'a') + '.' + QString(32, 'b')}}));
    {
      // Another profile owns an ancestor of the ungranted root. Filtering only the
      // result, rather than admission itself, would make the client's search busy.
      StorageOwnership other(Role::Desktop);
      const auto otherApp = profile.filePath("other/app");
      const auto otherLocal = profile.filePath("other/local");
      QVERIFY(profile.mkpath(otherApp) && profile.mkpath(otherLocal));
      QVERIFY(other.acquireProfile(otherApp, otherLocal));
      QVERIFY(other.reserveRoot(notebookArea.filePath("private-root")));
      run({"--timeout", "1", "search", "fieldneedle"}, 7);
      run({"search", "fieldneedle"}, 0, reader.secret);
      const auto hits = data.value("items").toArray();
      QCOMPARE(hits.size(), 1);
      QCOMPARE(hits.first().toObject().value("id").toString(), noteId);
    }
    {
      ApiCredentialStore store(directory);
      ApiAuth auth(store);
      QVERIFY(auth.load(&error));
      run({"doctor"}, 3, reader.secret);
      run(forbidden, 3, offlineWriter.secret);
      QVERIFY(auth.revoke(offlineWriter.id, &error));
      QVERIFY(auth.revoke(reader.id, &error));
      QVERIFY(store.publishOfflineAccess());
    }
    run({"doctor"}, 3, reader.secret);
    execute(forbidden, 3, offlineWriter.secret);
    execute({"rpc"}, 3, offlineWriter.secret, rpcCreate);
    run({"doctor"}, 0, writer.secret);
    QCOMPARE(data.value("visibleNotebookCount").toInt(), 1);
  }

  void noFallbackToOwnerOrOnlineOperations() {
    execute({"rpc"}, 3, {}, rpcInput("doctor"), {});
    QCOMPARE(error.value("code"), QJsonValue("invalid_token"));
    execute({"rpc", "--backend", "local"}, 3, "invalid-client-token", rpcInput("doctor"), {});
    QCOMPARE(error.value("code"), QJsonValue("invalid_token"));
    run({"--auth", "client", "doctor"}, 3);
    run({"doctor"}, 3, "invalid-client-token");
    run({"--auth", "owner", "doctor"}, 2, "invalid-client-token");
    run({"doctor"}, 2, {}, {}, "http://127.0.0.1:18765/api/v1");
    execute({"--backend", "auto", "doctor"}, 3, "invalid-client-token");
    execute({"doctor"}, 3, {}, {}, "http", "http://127.0.0.1:18765/api/v1");
    run({"note", "read", "--live", "--notebook-id", bookId, "--id", noteId}, 8);
    execute(
        {"--backend", "auto", "note", "read", "--live", "--notebook-id", bookId, "--id", noteId},
        8);
    run({"note", "create", "--notebook-id", rawId, "Forbidden.md"}, 4);
    run({"note", "read", "--notebook-id", rawId, "--id", rawNoteId});
    const auto version = data.value("contentVersion").toString();
    run({"note", "append", "--notebook-id", rawId, "--id", rawNoteId, "--if-match", version,
         "--stdin"},
        4, {}, "denied");
    run({"note", "append", "--notebook-id", bookId, "--id", protectedId, "--if-match", version,
         "--stdin"},
        8, {}, "denied");
    run({"note", "rename", "--notebook-id", bookId, "--id", protectedId, "--if-match", version,
         "--name", "Forbidden.md"},
        8);
    run({"note", "create", "--notebook-id", bookId, "Forbidden.md", "--stdin"}, 2, {},
        QByteArray("a\0b", 3));
    run({"operation", "get", QString(32, 'a') + '.' + QString(32, 'b')}, 8);
  }

  void desktopProfileExcludesLocalUntilRelease() {
    const QStringList create{"--timeout",     "1",    "note",        "create",
                             "--notebook-id", bookId, "Forbidden.md"};
    {
      StorageOwnership desktop(Role::Desktop);
      QVERIFY(desktop.acquireProfile(app, local));
      run({"--timeout", "1", "notebook", "list"}, 7);
      run(create, 7);
      // Positive desktop ownership selects exactly one transport even with no listener.
      execute(create, 7, {}, {}, "ipc");
      execute(create, 3, "invalid-client-token", {}, "http");
    }
    {
      StorageOwnership other(Role::Local);
      QVERIFY(other.acquireProfile(app, local));
      run(create, 7);
      execute(QStringList{"--backend", "auto"} + create, 7, {}, {}, "auto");
      execute(create, 7, "invalid-client-token", {}, "auto");
    }
    run({"doctor"});
    QCOMPARE(data.value("visibleNotebookCount").toInt(), 2);
  }

  void waitingForStdinDoesNotOwnProfile() {
    QProcess cli;
    cli.start(profile.filePath(cliBinary.fileName()),
              {"--backend", "local", "--json", "note", "create", "--notebook-id", bookId,
               "Forbidden.md", "--stdin"});
    QVERIFY(cli.waitForStarted());
    // Drain more than the pipe capacity so we know the CLI is reading, then withhold EOF.
    const QByteArray body(512 * 1024, 'x');
    QCOMPARE(cli.write(body), body.size());
    QTRY_COMPARE_WITH_TIMEOUT(cli.bytesToWrite(), 0, 5000);
    execute({"doctor"});
    QCOMPARE(data.value("visibleNotebookCount").toInt(), 2);
    QCOMPARE(cli.state(), QProcess::Running);
    StorageOwnership desktop(Role::Desktop);
    QVERIFY(desktop.acquireProfile(app, local));
    finish(cli, 7, {}, "local");
  }

  void failedPublicationRetainsSavedBody() {
    QProcess writer;
    writer.start(QCoreApplication::applicationFilePath(),
                 {"--portable-test", profile.path(), "--pause-write", bookId});
    QTRY_VERIFY_WITH_TIMEOUT(writer.canReadLine(), 5000);
    QCOMPARE(writer.readLine().trimmed(), QByteArray("STAGED"));
    const auto note = bundled + "/FieldLog.md";
    QCOMPARE(readFile(note), publicText);
    const auto backup = note + ".vswp";
    QVERIFY(writeFile(backup, "recovery"));
    const auto removeBackup = qScopeGuard([&] { QFile::remove(backup); });
    writer.closeWriteChannel();
    QVERIFY(writer.waitForFinished(5000));
    QCOMPARE(writer.exitCode(), 2);
    QCOMPARE(readFile(note), publicText);
    QCOMPARE(readFile(backup), QByteArray("recovery"));
  }

  void inPlaceEditDuringStagingWins() {
    const auto note = bundled + "/FieldLog.md";
    const auto restore = qScopeGuard([&] { QVERIFY(writeFile(note, publicText)); });
    QProcess writer;
    writer.start(QCoreApplication::applicationFilePath(),
                 {"--portable-test", profile.path(), "--pause-write", bookId});
    QTRY_VERIFY_WITH_TIMEOUT(writer.canReadLine(), 5000);
    QCOMPARE(writer.readLine().trimmed(), QByteArray("STAGED"));
    auto newer = publicText;
    newer[0] = 'X';
    QVERIFY(writeFile(note, newer));
    writer.closeWriteChannel();
    QVERIFY(writer.waitForFinished(5000));
    QCOMPARE(writer.exitCode(), 3);
    QCOMPARE(readFile(note), newer);
  }

  void desktopWaitsForCrashedWriter() {
    QProcess writer;
    writer.start(QCoreApplication::applicationFilePath(),
                 {"--portable-test", profile.path(), "--pause-write", bookId});
    QTRY_VERIFY_WITH_TIMEOUT(writer.canReadLine(), 5000);
    QCOMPARE(writer.readLine().trimmed(), QByteArray("STAGED"));
    execute({"note", "create", "--notebook-id", bookId, "Forbidden.md"}, 7, {}, {}, "auto");

    // The desktop claims the config ancestor. Only its waiting admission gate can
    // exclude a sibling of app and local while the writer still owns both children.
    const auto probe = profile.filePath("config/probe");
    QVERIFY(StorageOwnership(Role::Local).reserveRoot(probe));
    QProcess desktop;
    desktop.start(QCoreApplication::applicationFilePath(),
                  {"--portable-test", profile.path(), "--wait-desktop"});
    QTRY_VERIFY_WITH_TIMEOUT(!StorageOwnership(Role::Local).reserveRoot(probe), 5000);
    QCOMPARE(desktop.state(), QProcess::Running);
    writer.kill();
    QVERIFY(writer.waitForFinished(5000));
    QVERIFY(desktop.state() == QProcess::NotRunning || desktop.waitForFinished(5000));
    QCOMPARE(desktop.exitStatus(), QProcess::NormalExit);
    QCOMPARE(desktop.exitCode(), 0);
    execute({"note", "read", "--notebook-id", bookId, "--id", noteId});
    QCOMPARE(data.value("text").toString().toUtf8(), publicText);
  }

  void writesSurviveRestart_data() {
    QTest::addColumn<bool>("isRaw");
    QTest::newRow("bundled") << false;
    QTest::newRow("raw") << true;
  }

  void writesSurviveRestart() {
    QFETCH(bool, isRaw);
    // Keep the original raw registration read-only and its ignored subtree intact.
    QTemporaryDir area;
    QVERIFY(area.isValid());
    const auto root = area.filePath("Drafts");
    QVERIFY(QDir().mkpath(root));
    const auto original = snapshots.value(session);
    const auto restore = qScopeGuard([&] {
      snapshots[session] = original;
      QVERIFY(writeFile(session, original));
    });
    CoreString book, folder;
    {
      Context desktop(Role::Desktop);
      QVERIFY(desktop.begin(app, local));
      const auto ctx = desktop.handle;
      QCOMPARE(vxcore_context_finish_startup(ctx), VXCORE_OK);
      QCOMPARE(vxcore_notebook_create(ctx, root.toUtf8().constData(), R"({"name":"Drafts"})",
                                      isRaw ? VXCORE_NOTEBOOK_RAW : VXCORE_NOTEBOOK_BUNDLED,
                                      &book.value),
               VXCORE_OK);
      QCOMPARE(vxcore_folder_create(ctx, book.value, ".", "Work", &folder.value), VXCORE_OK);
      QCOMPARE(vxcore_prepare_shutdown(ctx), VXCORE_OK);
    }
    snapshotDesktopSession();
    const auto notebook = QString::fromUtf8(book.value);
    const auto source = root + "/Work/Draft.md";
    const auto target = root + "/Work/Final.md";
    const auto initial = QStringLiteral("one \u03bb\r\n").toUtf8();
    const QStringList create{"note",   "create",        "--notebook-id",
                             notebook, "Work/Draft.md", "--stdin"};
    execute(create, 0, {}, initial);
    const auto resource = data.value("resource").toObject();
    const auto id = resource.value("id").toString();
    QVERIFY(!id.isEmpty());
    saved(data, notebook, id);
    const auto creation = data.value("creation").toObject();
    saved(creation, notebook, id);
    QVERIFY(resource.value("contentVersion") !=
            creation.value("resource").toObject().value("contentVersion"));
    QCOMPARE(readFile(source), initial);
    run(create, 6, {}, "collision");
    rejected();
    QCOMPARE(readFile(source), initial);
    run({"note", "list", "--notebook-id", notebook, "--id", QString::fromUtf8(folder.value)});
    const auto notes = data.value("items").toArray();
    QCOMPARE(notes.size(), 1);
    QCOMPARE(notes.first().toObject().value("id").toString(), id);
    const QStringList byId{"--notebook-id", notebook, "--id", id};
    const auto read = QStringList{"note", "read"} + byId;
    execute(read);
    QCOMPARE(data.value("text").toString().toUtf8(), initial);
    QCOMPARE(data.value("contentVersion"), resource.value("contentVersion"));
    const auto oldVersion = data.value("contentVersion").toString();

    // A BOM-only external change must invalidate a validator even for identical visible text.
    const auto bom = QByteArray::fromHex("efbbbf");
    QVERIFY(writeFile(source, bom + initial));
    const auto append = QStringList{"note", "append", "--stdin"} + byId;
    run(append, 2, {}, "missing version");
    run(append + QStringList{"--if-match", oldVersion}, 6, {}, "stale");
    rejected();
    QCOMPARE(error.value("code").toString(), QStringLiteral("precondition_failed"));
    execute({"--backend", "auto", "note", "read", "-n", "Drafts", "Work/Draft.md"});
    QCOMPARE(data.value("id").toString(), id);
    QCOMPARE(data.value("text").toString().toUtf8(), initial);
    QCOMPARE(data.value("lineEnding").toString(), QStringLiteral("CRLF"));
    const auto version = data.value("contentVersion").toString();
    QVERIFY(!version.isEmpty() && version != oldVersion);
    const auto guarded = append + QStringList{"--if-match", version};
    run(guarded, 2, {}, QByteArray::fromHex("e282"));
    const QByteArray backup("unsaved desktop draft");
    QVERIFY(writeFile(source + ".vswp", backup));
    run(guarded, 6, {}, "denied");
    rejected();
    QCOMPARE(readFile(source), bom + initial);
    QCOMPARE(readFile(source + ".vswp"), backup);
    QVERIFY(QFile::remove(source + ".vswp"));
#ifdef Q_OS_UNIX
    const auto permissions = QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup;
    QVERIFY(QFile::setPermissions(source, permissions));
#endif
    run(guarded, 0, {}, "two\r\n");
    saved(data, notebook, id);
    QCOMPARE(readFile(source), bom + initial + "two\r\n");
#ifdef Q_OS_UNIX
    // Qt reports effective-user access separately from the on-disk mode.
    const auto effective = QFile::ReadUser | QFile::WriteUser | QFile::ExeUser;
    QCOMPARE(QFile::permissions(source) & ~effective, permissions);
#endif

    const auto replacement = area.filePath("input.txt");
    QVERIFY(writeFile(replacement, "aaa\r\nchange once\r\n"));
    const auto appended = data.value("resource").toObject().value("contentVersion").toString();
    execute({"--backend", "auto", "note", "replace", "--notebook-id", notebook, "Work/Draft.md",
             "--input", replacement, "--if-match", appended});
    saved(data, notebook, id);
    QCOMPARE(readFile(source), bom + readFile(replacement));
    const auto replaced = data.value("resource").toObject().value("contentVersion").toString();
    const auto edit = QStringList{"note", "edit", "--stdin", "--if-match", replaced} + byId;
    run(edit, 2, {}, R"({"oldText":"aaa"})");
    run(edit, 6, {}, R"({"oldText":"aa","newText":"ambiguous"})");
    QCOMPARE(error.value("code").toString(), QStringLiteral("ambiguous_match"));
    QCOMPARE(readFile(source), bom + readFile(replacement));
    execute(edit, 0, {}, R"({"oldText":"change once","newText":"$1 done"})");
    saved(data, notebook, id);
    const QByteArray edited("aaa\r\n$1 done\r\n");
    QCOMPARE(readFile(source), bom + edited);
    QVERIFY(!QFileInfo::exists(source + ".vswp"));

    run(QStringList{"note", "info"} + byId);
    QCOMPARE(data.value("path").toString(), QStringLiteral("Work/Draft.md"));
    const auto metadata = data.value("metadataVersion").toString();
    QVERIFY(!metadata.isEmpty());
    QString comments = source + ".comments.json";
    const QByteArray discussion = R"({"comments":[{"text":"keep this discussion"}]})";
    // Cross an actual desktop startup/shutdown between observing and using metadataVersion.
    {
      Context desktop(Role::Desktop);
      QVERIFY(desktop.begin(app, local));
      const auto ctx = desktop.handle;
      QCOMPARE(vxcore_context_finish_startup(ctx), VXCORE_OK);
      CoreString path, attachments;
      QCOMPARE(vxcore_node_get_path_by_id(ctx, book.value, id.toUtf8().constData(), &path.value),
               VXCORE_OK);
      QCOMPARE(QString::fromUtf8(path.value), QStringLiteral("Work/Draft.md"));
      if (!isRaw) {
        QCOMPARE(
            vxcore_node_get_attachments_folder(ctx, book.value, path.value, &attachments.value),
            VXCORE_OK);
        const QDir assets(QString::fromUtf8(attachments.value));
        QVERIFY(QDir().mkpath(assets.path()));
        comments = assets.filePath("comments.json");
      }
      QVERIFY(writeFile(comments, discussion));
      QCOMPARE(vxcore_prepare_shutdown(ctx), VXCORE_OK);
    }
    snapshotDesktopSession();
    const auto rename =
        QStringList{"note", "rename", "--name", "Final.md", "--if-match", metadata} + byId;
    QVERIFY(writeFile(target + ".vswp", backup));
    run(rename, 6);
    rejected();
    run({"note", "create", "--notebook-id", notebook, "Work/Final.md"}, 6);
    rejected();
    QCOMPARE(readFile(target + ".vswp"), backup);
    QVERIFY(QFile::remove(target + ".vswp"));
    if (isRaw) {
      const auto collision = target + ".comments.json";
      QVERIFY(writeFile(collision, "another discussion"));
      run(rename, 6);
      rejected();
      QCOMPARE(readFile(collision), QByteArray("another discussion"));
      QVERIFY(QFile::remove(collision));
    }
    QCOMPARE(readFile(comments), discussion);
    QCOMPARE(readFile(source), bom + edited);
    QVERIFY(!QFileInfo::exists(target));
    execute(rename);
    saved(data, notebook, id);
    QVERIFY(data.value("resource").toObject().value("metadataVersion") != metadata);
    QVERIFY(!QFileInfo::exists(source));
    QCOMPARE(readFile(target), bom + edited);
    if (isRaw) {
      QVERIFY(!QFileInfo::exists(comments));
      comments = target + ".comments.json";
    }
    QCOMPARE(readFile(comments), discussion);
    run(QStringList{"note", "rename", "--name", "Stale.md", "--if-match", metadata} + byId, 6);
    rejected();
    QVERIFY(!QFileInfo::exists(root + "/Work/Stale.md"));
    run({"note", "read", "--notebook-id", notebook, "Work/Draft.md"}, 5);
    run({"note", "read", "--notebook-id", notebook, "Work/Final.md"});
    QCOMPARE(data.value("id").toString(), id);
    QCOMPARE(data.value("text").toString().toUtf8(), edited);
    execute(read);
    QCOMPARE(data.value("text").toString().toUtf8(), edited);

    Context desktop(Role::Desktop);
    QVERIFY(desktop.begin(app, local));
    const auto ctx = desktop.handle;
    QCOMPARE(vxcore_context_finish_startup(ctx), VXCORE_OK);
    CoreString buffers, workspaces, path, buffer;
    QCOMPARE(vxcore_buffer_list(ctx, &buffers.value), VXCORE_OK);
    QCOMPARE(QJsonDocument::fromJson(buffers.value).array().size(), 1);
    QCOMPARE(vxcore_workspace_list(ctx, &workspaces.value), VXCORE_OK);
    QCOMPARE(QJsonDocument::fromJson(workspaces.value).array().size(), 1);
    QCOMPARE(vxcore_node_get_path_by_id(ctx, book.value, id.toUtf8().constData(), &path.value),
             VXCORE_OK);
    QCOMPARE(QString::fromUtf8(path.value), QStringLiteral("Work/Final.md"));
    QCOMPARE(vxcore_buffer_open_by_node_id(ctx, id.toUtf8().constData(), &buffer.value), VXCORE_OK);
    const void *bytes = nullptr;
    size_t length = 0;
    QCOMPARE(vxcore_buffer_get_content_raw(ctx, buffer.value, &bytes, &length), VXCORE_OK);
    QCOMPARE(QByteArray(static_cast<const char *>(bytes), qsizetype(length)), bom + edited);
    QCOMPARE(readFile(comments), discussion);
  }
};

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  auto args = app.arguments();
  if (args.value(1) != "--portable-test")
    return runPortable(args.mid(1));
  if (args.size() < 3 || QFileInfo(args.at(2)) != QFileInfo(app.applicationDirPath()))
    return 1;
  const QDir profile(app.applicationDirPath());
  if (args.size() == 5 && args.at(3) == "--pause-write")
    return pauseWrite(profile, args.at(4).toUtf8());
  if (args.size() == 4 && args.at(3) == "--wait-desktop") {
    StorageOwnership desktop(Role::Desktop);
    return desktop.acquireProfile(profile.filePath("config"), profile.filePath("config/local")) ? 0
                                                                                                : 1;
  }
  args.remove(1, 2);
  TestCliLocal test;
  return QTest::qExec(&test, args);
}

#include "test_cli_local.moc"
