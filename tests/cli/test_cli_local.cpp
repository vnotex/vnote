#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLibraryInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>
#include <api/apiauth.h>
#include <core/storageownership.h>
#include <integrations/httpapi/apicredentialstore.h>
#include <vxcore/vxcore.h>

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
  QString bookId, noteId, rawId, rawNoteId, ignoredNoteId;
  QMap<QString, QByteArray> snapshots;
  QJsonObject data;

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
    QCOMPARE(vxcore_prepare_shutdown(ctx), VXCORE_OK);
  }

  void unchanged() const {
    for (auto it = snapshots.cbegin(); it != snapshots.cend(); ++it)
      QCOMPARE(readFile(it.key()), it.value());
    QVERIFY(!QFileInfo::exists(bundled + "/Forbidden.md"));
  }

  void run(const QStringList &args, int expected = 0, const QString &token = {},
           const QString &url = {}) {
    data = {};
    auto env = QProcessEnvironment::systemEnvironment();
    if (!token.isNull())
      env.insert("VNOTE_API_TOKEN", token);
    if (!url.isNull())
      env.insert("VNOTE_API_URL", url);
    QProcess cli;
    cli.setProcessEnvironment(env);
    cli.start(profile.filePath(cliBinary.fileName()),
              QStringList{"--json", "--verbose", "--backend", "local"} + args);
    cli.closeWriteChannel();
    QVERIFY(cli.waitForFinished(10000));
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
    if (expected != 2 && expected != 8)
      QCOMPARE(envelope.value("backend").toString(), QStringLiteral("local"));
    if (expected) {
      QVERIFY(!envelope.contains("data"));
      QVERIFY(!envelope.value("error").toObject().value("code").toString().isEmpty());
    } else {
      data = envelope.value("data").toObject();
    }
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
    QVERIFY(QDir().mkpath(legacy + "/vx_notebook"));
    auto config = QJsonDocument::fromJson(readFile(bundled + "/vx_notebook/config.json")).object();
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
    QVERIFY(!capabilities.contains("liveContent") && !capabilities.contains("create"));
    run({"--auth", "owner", "doctor"});
    QCOMPARE(data.value("visibleNotebookCount").toInt(), 2);
    run({"notebook", "list"});
    const auto books = data.value("items").toArray();
    QCOMPARE(books.size(), 2);
    QMap<QString, bool> flags;
    for (const auto &entry : books) {
      const auto book = entry.toObject();
      const auto caps = book.value("capabilities").toObject();
      QCOMPARE(caps.value("write"), QJsonValue(false));
      QCOMPARE(caps.value("trash"), QJsonValue(false));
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
    QCOMPARE(data.value("capabilities").toObject().value("writeContent"), QJsonValue(false));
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
    ApiIssuedToken legacy, reader, writer;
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
      run({"doctor"}, 3, reader.secret);
      QVERIFY(store.publishOfflineAccess());
    }
    run({"doctor"}, 4, legacy.secret);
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
    run({"note", "create", "--notebook-id", bookId, "Forbidden.md"}, 8, writer.secret);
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
      QVERIFY(auth.revoke(reader.id, &error));
      QVERIFY(store.publishOfflineAccess());
    }
    run({"doctor"}, 3, reader.secret);
    run({"doctor"}, 0, writer.secret);
    QCOMPARE(data.value("visibleNotebookCount").toInt(), 1);
  }

  void noFallbackToOwnerOrOnlineOperations() {
    run({"--auth", "client", "doctor"}, 3);
    run({"doctor"}, 3, "invalid-client-token");
    run({"--auth", "owner", "doctor"}, 2, "invalid-client-token");
    run({"doctor"}, 2, {}, "http://127.0.0.1:18765/api/v1");
    run({"note", "read", "--live", "--notebook-id", bookId, "--id", noteId}, 8);
    run({"note", "create", "--notebook-id", bookId, "Forbidden.md"}, 8);
    run({"operation", "get", QString(32, 'a') + '.' + QString(32, 'b')}, 8);
  }

  void desktopProfileExcludesLocalUntilRelease() {
    {
      StorageOwnership desktop(Role::Desktop);
      QVERIFY(desktop.acquireProfile(app, local));
      run({"--timeout", "1", "notebook", "list"}, 7);
    }
    run({"doctor"});
    QCOMPARE(data.value("visibleNotebookCount").toInt(), 2);
  }
};

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  auto args = app.arguments();
  if (args.value(1) != "--portable-test")
    return runPortable(args.mid(1));
  if (args.size() < 3 || QFileInfo(args.at(2)) != QFileInfo(app.applicationDirPath()))
    return 1;
  args.remove(1, 2);
  TestCliLocal test;
  return QTest::qExec(&test, args);
}

#include "test_cli_local.moc"
