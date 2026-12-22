#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLibraryInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <api/apiauth.h>
#include <core/configmgr2.h>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/configcoreservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/nodetransferservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/searchcoreservice.h>
#include <core/services/searchservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <core/services/tagservice.h>
#include <core/storageownership.h>
#include <integrations/httpapi/apicredentialstore.h>
#include <integrations/httpapi/vnoteapibackend.h>
#include <integrations/owneripc/management.h>
#include <integrations/owneripc/owneripcserver.h>
#include <integrations/owneripc/peer.h>
#include <memory>
#include <vxcore/vxcore.h>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

using namespace vnotex;

namespace {
const QFileInfo cliBinary(QStringLiteral(VNOTE_CLI_PATH));

// The native profile follows the executable, not the working directory. Run both
// ends beside one another in a new portable installation, never in test mode.
int runPortable(const QStringList &args) {
  QTemporaryDir portable;
  const QFileInfo self(QCoreApplication::applicationFilePath());
  const auto helper = portable.filePath(self.fileName());
  if (!portable.isValid() || !QDir(portable.path()).mkdir("config") ||
      !QFile::copy(self.filePath(), helper) ||
      !QFile::copy(cliBinary.filePath(), portable.filePath(cliBinary.fileName())))
    return 1;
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
  child.start(helper, QStringList{"--portable-test", portable.path()} + args);
  if (!child.waitForFinished(300000) || child.exitStatus() != QProcess::NormalExit)
    return 1;
  return child.exitCode();
}

QByteArray readFile(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFile(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
}

QJsonObject objectAt(const QString &path) {
  return QJsonDocument::fromJson(readFile(path)).object();
}

QJsonObject byId(const QJsonArray &items, const QString &id) {
  for (const auto &item : items) {
    if (item.toObject().value("id") == id)
      return item.toObject();
  }
  return {};
}

struct CoreString {
  char *value = nullptr;
  ~CoreString() { vxcore_string_free(value); }
};

struct Context {
  explicit Context(StorageOwnership::Role role) : ownership(role) {}
  ~Context() { vxcore_context_destroy(handle); }

  bool begin(const QDir &profile) {
    const auto app = profile.filePath("config/app");
    const auto local = profile.filePath("config/local");
    CoreString actualApp, actualLocal;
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

struct Desktop {
  explicit Desktop(Context &context)
      : configCore(context.handle), config(&configCore), notebooks(context.handle),
        types(context.handle, QStringLiteral("en_US")),
        buffers(context.handle, &hooks, &gate, AutoSavePolicy::None),
        comments(&notebooks, &gate, &hooks), tags(context.handle, &hooks),
        transfers(&notebooks, &buffers, &comments, &queues, &gate, &hooks),
        searchCore(context.handle), search(&searchCore) {
    config.init();
    notebooks.setHookManager(&hooks);
    notebooks.setNotebookIoGate(&gate);
    buffers.setSyncWorkQueueManager(&queues);
    services.registerService(&context.ownership);
    services.registerService(&hooks);
    services.registerService(&gate);
    services.registerService(&queues);
    services.registerService(&configCore);
    services.registerService(&config);
    services.registerService(&notebooks);
    services.registerService(&types);
    services.registerService(&buffers);
    services.registerService(&comments);
    services.registerService(&tags);
    services.registerService(&transfers);
    services.registerService(&searchCore);
    services.registerService(&search);
    backend = std::make_unique<VNoteApiBackend>(services);
    server = std::make_unique<OwnerIpcServer>(
        *backend,
        [this] {
          QSet<QString> ids;
          for (const auto &item : notebooks.listNotebooks())
            ids.insert(item.toObject().value("id").toString());
          return ids;
        },
        [this](const owneripc::ManagementRequest &cmd, const ApiRequestContext &request) {
          return owneripc::manage({services, *backend, request, false}, cmd);
        });
  }

  NotebookIoGate gate;
  HookManager hooks;
  SyncWorkQueueManager queues;
  ConfigCoreService configCore;
  ConfigMgr2 config;
  NotebookCoreService notebooks;
  FileTypeCoreService types;
  BufferService buffers;
  CommentService comments;
  TagService tags;
  NodeTransferService transfers;
  SearchCoreService searchCore;
  SearchService search;
  ServiceLocator services;
  std::unique_ptr<VNoteApiBackend> backend;
  std::unique_ptr<OwnerIpcServer> server;
};

void backends() {
  QTest::addColumn<bool>("ipc");
  QTest::newRow("local") << false;
  QTest::newRow("ipc") << true;
}

#ifdef Q_OS_WIN
// Keep reads and ordinary writes available but prevent atomic replacement or
// quarantine. This exercises the actual native publication/rollback paths.
HANDLE preventRename(const QString &path) {
  return CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
                     FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                     FILE_ATTRIBUTE_NORMAL, nullptr);
}
#endif
} // namespace

class TestCliManagement : public QObject {
  Q_OBJECT
private:
  const QDir profile{QCoreApplication::applicationDirPath()};
  const QString app = profile.filePath("config/app");
  const QString local = profile.filePath("config/local");
  const QString session = local + "/vxsession.json";
  std::unique_ptr<QTemporaryDir> area;
  std::unique_ptr<Context> context;
  std::unique_ptr<Desktop> desktop;
  QJsonObject reply;
  int generation = 0;

  bool useDesktop(bool enabled) {
    if (desktop) {
      desktop.reset();
      const auto status = vxcore_prepare_shutdown(context->handle);
      context.reset();
      if (status != VXCORE_OK)
        return false;
    }
    if (!enabled)
      return true;
    context = std::make_unique<Context>(StorageOwnership::Role::Desktop);
    if (!context->begin(profile) || vxcore_context_finish_startup(context->handle) != VXCORE_OK)
      return false;
    context->ownership.startupComplete();
    desktop = std::make_unique<Desktop>(*context);
    return desktop->server->start(owneripc::endpointName(profile.path()),
                                  owneripc::currentIdentity());
  }

  bool run(const QStringList &args, int expected = 0, const QByteArray &input = {},
           const QString &token = {}, bool forceLocal = false) {
    reply = {};
    auto env = QProcessEnvironment::systemEnvironment();
    if (!token.isEmpty())
      env.insert("VNOTE_API_TOKEN", token);
    const QString mode = desktop && !forceLocal ? "ipc" : "local";
    QProcess cli;
    cli.setProcessEnvironment(env);
    QSignalSpy finished(&cli, &QProcess::finished);
    cli.start(profile.filePath(cliBinary.fileName()),
              QStringList{"--json", "--verbose", "--backend", mode} + args);
    if (!input.isEmpty() && cli.write(input) != input.size())
      return false;
    cli.closeWriteChannel();
    // The real owner listener, operation queue and CLI all need to run here.
    if (finished.isEmpty() && !finished.wait(10000)) {
      qWarning() << args.mid(0, 2) << cli.errorString();
      return false;
    }
    const auto out = cli.readAllStandardOutput();
    const auto err = cli.readAllStandardError();
    const auto secret = token.mid(token.indexOf('.') + 1).toUtf8();
    if ((!secret.isEmpty() && (out.contains(secret) || err.contains(secret))) ||
        err.contains(area->path().toUtf8()) || out.contains(area->path().toUtf8()) ||
        err.contains("Hidden.vne") || out.contains("Hidden.vne"))
      return false;
    const auto envelope = QJsonDocument::fromJson(out).object();
    reply = envelope.value(expected ? "error" : "data").toObject();
    if (cli.exitStatus() != QProcess::NormalExit || cli.exitCode() != expected ||
        envelope.value("version").toInt() != 1 || envelope.value("ok") != QJsonValue(!expected) ||
        (!expected && envelope.value("backend") != mode) ||
        (expected && (envelope.contains("data") || reply.value("code").toString().isEmpty()))) {
      qWarning() << mode << args.mid(0, 2) << "expected" << expected << "got" << cli.exitCode()
                 << envelope.value("error").toObject().value("code");
      return false;
    }
    return true;
  }

  QString changedId() const { return reply.value("resource").toObject().value("id").toString(); }

  bool change(const QStringList &args, const QString &book = {}, const QString &id = {},
              const QByteArray &input = {}) {
    if (!run(args, 0, input))
      return false;
    const auto resource = reply.value("resource").toObject();
    return reply.value("state") == "succeeded" && reply.value("committed").toBool() &&
           reply.value("saved").toBool() && !resource.value("recoveryRequired").toBool() &&
           !resource.value("sourceRetained").toBool() && !changedId().isEmpty() &&
           (id.isEmpty() || changedId() == id) &&
           resource.value("notebookId") == (book.isEmpty() ? changedId() : book) &&
           (!reply.value("id").toString().isEmpty() == bool(desktop));
  }

  bool createBook(const QString &name, bool raw = false) {
    QStringList args{"notebook", "create", area->filePath(name), "--name", name};
    if (raw)
      args << "--type" << "raw";
    return change(args);
  }

  bool createNote(const QString &book, const QString &path, const QByteArray &body) {
    return change({"note", "create", "--notebook-id", book, path, "--stdin"}, book, {}, body);
  }

  QString version(const QString &book, const QString &id, const QString &parent = {}) {
    QStringList args{"folder", "list", "--notebook-id", book};
    if (!parent.isEmpty())
      args << "--id" << parent;
    if (!run(args))
      return {};
    return byId(reply.value("items").toArray(), id).value("metadataVersion").toString();
  }

private slots:
  void initTestCase() {
    QVERIFY(QDir(profile.filePath("config")).isEmpty());
    QVERIFY(QFileInfo::exists(profile.filePath(cliBinary.fileName())));
  }

  void init() {
    area = std::make_unique<QTemporaryDir>();
    QVERIFY(area->isValid());
    QVERIFY(profile.mkpath(app) && profile.mkpath(local));
    // Fail before the first CLI invocation if this installation would fall back
    // to the real user profile. No context completes startup before this check.
    Context probe(StorageOwnership::Role::Local);
    QVERIFY(probe.begin(profile));
  }

  void cleanup() {
    QVERIFY(useDesktop(false));
    context.reset();
    area.reset();
    // Isolate rows without deleting any profile in the child process.
    QVERIFY(QDir(profile).rename("config", QStringLiteral("used-%1").arg(++generation)));
  }

  void registration_data() { backends(); }
  void registration() {
    QFETCH(bool, ipc);
    QVERIFY(useDesktop(ipc));
    const auto root = area->filePath("Field work");
    QVERIFY(createBook("Field work"));
    const auto book = changedId();
    if (ipc) {
      const auto creation = reply;
      QVERIFY(run({"operation", "get", creation.value("id").toString()}));
      QCOMPARE(reply, creation);
      QVERIFY(
          run({"notebook", "create", area->filePath("Busy"), "--name", "Busy"}, 7, {}, {}, true));
      QVERIFY(!QFileInfo::exists(area->filePath("Busy")));
    }
    QVERIFY(createNote(book, "kept.md", "still here\n"));
    const auto note = changedId();
    QVERIFY(run({"notebook", "close", "-n", "Field work"}, 2));
    QVERIFY(change({"notebook", "close", "-n", "Field work", "--confirm"}, book, book));
    QCOMPARE(readFile(root + "/kept.md"), QByteArray("still here\n"));
    QVERIFY(run({"notebook", "info", "--notebook-id", book}, 5));
    QVERIFY(run({"notebook", "create", root, "--name", "Replacement"}, 6));
    QVERIFY(change({"notebook", "open", root, "--type", "bundled"}, book, book));
    QVERIFY(run({"note", "read", "-n", "Field work", "kept.md"}));
    QCOMPARE(reply.value("id").toString(), note);
    QCOMPARE(reply.value("text").toString(), QStringLiteral("still here\n"));
    QVERIFY(run({"notebook", "open", area->path(), "--type", "raw"}, 6));
    const auto raw = area->filePath("Raw");
    QVERIFY(createBook("Raw", true));
    const auto rawId = changedId();
    QVERIFY(writeFile(raw + "/private.md", "unmanaged"));
    QVERIFY(change({"notebook", "close", "--notebook-id", rawId, "--confirm"}, rawId, rawId));
    QCOMPARE(readFile(raw + "/private.md"), QByteArray("unmanaged"));
    QVERIFY(change({"notebook", "open", raw, "--type", "raw"}));
    const auto reopened = changedId();
    QVERIFY(useDesktop(true));
    QVERIFY(run({"notebook", "info", "-n", "Raw"}));
    QCOMPARE(reply.value("id").toString(), reopened);
    QVERIFY(run({"note", "read", "-n", "Raw", "private.md"}));
    QCOMPARE(reply.value("text").toString(), QStringLiteral("unmanaged"));
    QCOMPARE(desktop->notebooks.getNodePathById(book, note), QStringLiteral("kept.md"));
  }

  void localRegistrationPreservesDesktopState() {
    QVERIFY(useDesktop(true));
    QVERIFY(createBook("Original"));
    const auto original = changedId();
    QVERIFY(createNote(original, "open.md", "open on desktop"));
    const auto handle = context->handle;
    CoreString workspace, buffer;
    QCOMPARE(vxcore_context_update_config(handle, R"({"recoverLastSession":true})"), VXCORE_OK);
    QCOMPARE(vxcore_buffer_open(handle, original.toUtf8().constData(), "open.md", &buffer.value),
             VXCORE_OK);
    QCOMPARE(vxcore_workspace_create(handle, "KeepTabs", &workspace.value), VXCORE_OK);
    QCOMPARE(vxcore_workspace_add_buffer(handle, workspace.value, buffer.value), VXCORE_OK);
    QCOMPARE(vxcore_workspace_set_current(handle, workspace.value), VXCORE_OK);
    QVERIFY(useDesktop(false));
    auto state = objectAt(session);
    QCOMPARE(state.value("buffers").toArray().size(), 1);
    QCOMPARE(state.value("workspaces").toArray().size(), 1);
    auto record = byId(state.value("notebooks").toArray(), original);
    QVERIFY(!record.isEmpty());
    record.insert("futureBookField", QJsonArray{23, "preserve"});
    state.insert("futureDesktopField", QJsonObject{{"key", 123}});
    state.insert("notebooks", QJsonArray{record});
    const auto bytes = QJsonDocument(state).toJson() + "\n  \n";
    QVERIFY(writeFile(session, bytes));
    const auto activity = local + "/activity.db";
    if (QFileInfo::exists(activity))
      QVERIFY(QFile::remove(activity));
    const auto settings = readFile(app + "/vxcore.json");
    QVERIFY(change({"folder", "create", "-n", "Original", "New"}, original));
    QCOMPARE(readFile(session), bytes);
    QVERIFY(createBook("Detached"));
    const auto detached = changedId();
    QVERIFY(change({"notebook", "close", "-n", "Detached", "--confirm"}, detached, detached));
    QCOMPARE(objectAt(session), state);
    const QJsonObject phantom{{"id", detached},
                              {"type", "bundled"},
                              {"rootFolder", area->filePath("Unavailable")},
                              {"extra", true}};
    state.insert("notebooks", QJsonArray{record, phantom});
    QVERIFY(writeFile(session, QJsonDocument(state).toJson()));
    QVERIFY(run({"notebook", "open", area->filePath("Detached")}, 6));
    QVERIFY(createBook("Another"));
    const auto another = changedId();
    QVERIFY(change({"notebook", "close", "-n", "Another", "--confirm"}, another, another));
    QCOMPARE(objectAt(session), state);
    QCOMPARE(readFile(app + "/vxcore.json"), settings);
    QVERIFY(!QFileInfo::exists(activity));
    QVERIFY(!QFileInfo::exists(area->filePath("Unavailable")));
  }

  void moveAndRecycle_data() {
    QTest::addColumn<bool>("ipc");
    QTest::addColumn<bool>("raw");
    QTest::newRow("bundled-local") << false << false;
    QTest::newRow("bundled-ipc") << true << false;
    QTest::newRow("raw-local") << false << true;
    QTest::newRow("raw-ipc") << true << true;
  }
  void moveAndRecycle() {
    QFETCH(bool, ipc);
    QFETCH(bool, raw);
    QVERIFY(useDesktop(ipc));
    QVERIFY(createBook("Work", raw));
    const auto book = changedId();
    const auto root = area->filePath("Work");
    QVERIFY(change({"folder", "create", "-n", "Work", "Inbox"}, book));
    const auto inbox = changedId();
    QVERIFY(
        change({"folder", "create", "--notebook-id", book, "Drafts", "--parent-id", inbox}, book));
    const auto drafts = changedId();
    QVERIFY(change({"folder", "create", "-n", "Work", "Archive"}, book));
    const auto archive = changedId();
    const QByteArray body = "original note\r\n";
    QVERIFY(createNote(book, "Inbox/Drafts/One.md", body));
    const auto note = changedId();
    if (!ipc) {
      // Populate the desktop index *before* moving a subtree in another process.
      QVERIFY(useDesktop(true));
      QCOMPARE(desktop->notebooks.getNodePathById(book, note),
               QStringLiteral("Inbox/Drafts/One.md"));
      QVERIFY(useDesktop(false));
    }
    const auto snapshot = readFile(session);
    const auto source = root + "/Inbox/Drafts/One.md";
    const auto target = root + "/One.md";
    const auto initial = version(book, note, drafts);
    QVERIFY(!initial.isEmpty());
    const QStringList move{"note", "move", "-n",         "Work", "Inbox/Drafts/One.md",
                           "--to", ".",    "--if-match", initial};
    QVERIFY(writeFile(target, "unrelated"));
    QVERIFY(run(move, 6));
    QCOMPARE(readFile(target), QByteArray("unrelated"));
    QVERIFY(QFile::remove(target));
    QVERIFY(writeFile(target + ".vswp", "unsaved"));
    QVERIFY(run(move, 6));
    QCOMPARE(readFile(target + ".vswp"), QByteArray("unsaved"));
    QVERIFY(QFile::remove(target + ".vswp"));
    const QByteArray discussion = R"({"comments":[{"text":"keep this discussion"}]})";
    if (raw) {
      QVERIFY(writeFile(source + ".comments.json", discussion));
      QVERIFY(writeFile(target + ".comments.json", "other discussion"));
      QVERIFY(run(move, 6));
      QCOMPARE(readFile(target + ".comments.json"), QByteArray("other discussion"));
      QVERIFY(QFile::remove(target + ".comments.json"));
    }
    QCOMPARE(readFile(source), body);
    QVERIFY(change(move, book, note));
    QVERIFY(!QFileInfo::exists(source));
    QCOMPARE(readFile(target), body);
    if (raw) {
      QVERIFY(!QFileInfo::exists(source + ".comments.json"));
      QCOMPARE(readFile(target + ".comments.json"), discussion);
    }
    const auto current = version(book, note);
    QVERIFY(!current.isEmpty() && current != initial);
    const QStringList moveBack{"note", "move",    "--notebook-id", book,        "--id",
                               note,   "--to-id", drafts,          "--if-match"};
    QVERIFY(run(moveBack + QStringList{initial}, 6));
    QVERIFY(change(moveBack + QStringList{current}, book, note));
    const auto oldFolder = version(book, drafts, inbox);
    QVERIFY(!oldFolder.isEmpty());
    QVERIFY(change({"folder", "rename", "-n", "Work", "Inbox/Drafts", "--name", "Final",
                    "--if-match", oldFolder},
                   book, drafts));
    const auto renamed = version(book, drafts, inbox);
    QVERIFY(!renamed.isEmpty() && oldFolder != renamed);
    const QStringList moveFolder{"folder", "move", "-n",      "Work",      "--id",
                                 drafts,   "--to", "Archive", "--if-match"};
    QVERIFY(run(moveFolder + QStringList{oldFolder}, 6));
    QVERIFY(change(moveFolder + QStringList{renamed}, book, drafts));
    const auto finalPath = root + "/Archive/Final/One.md";
    QCOMPARE(readFile(finalPath), body);
    QVERIFY(!QFileInfo::exists(root + "/Inbox/Final"));
    if (raw)
      QCOMPARE(readFile(finalPath + ".comments.json"), discussion);
    if (!ipc)
      QCOMPARE(readFile(session), snapshot);
    QVERIFY(useDesktop(true));
    QCOMPARE(desktop->notebooks.getNodePathById(book, archive), QStringLiteral("Archive"));
    QCOMPARE(desktop->notebooks.getNodePathById(book, drafts), QStringLiteral("Archive/Final"));
    QCOMPARE(desktop->notebooks.getNodePathById(book, note),
             QStringLiteral("Archive/Final/One.md"));
    if (!ipc)
      QVERIFY(useDesktop(false));
    QVERIFY(run({"note", "info", "-n", "Work", "--id", note}));
    QCOMPARE(reply.value("capabilities").toObject().value("trash"), QJsonValue(!raw));
    QVERIFY(run({"note", "read", "-n", "Work", "Archive/Final/One.md"}));
    QCOMPARE(reply.value("id").toString(), note);
    const auto state = reply.value("noteStateVersion").toString();
    const auto content = reply.value("contentVersion").toString();
    QVERIFY(!state.isEmpty() && !content.isEmpty() && state != content);
    const QStringList trash{"note", "trash", "-n", "Work", "--id", note, "--if-match"};
    if (raw) {
      QVERIFY(run(trash + QStringList{state}, 8));
      QCOMPARE(readFile(finalPath), body);
      QCOMPARE(readFile(finalPath + ".comments.json"), discussion);
      return;
    }
    QVERIFY(run(trash + QStringList{content}, 6));
    QCOMPARE(readFile(finalPath), body);
    QVERIFY(writeFile(finalPath + ".vswp", "recover me"));
    QVERIFY(run(trash + QStringList{state}, 6));
    QCOMPARE(readFile(finalPath), body);
    QCOMPARE(readFile(finalPath + ".vswp"), QByteArray("recover me"));
    QVERIFY(QFile::remove(finalPath + ".vswp"));
    QVERIFY(change(trash + QStringList{state}, book, note));
    QVERIFY(!QFileInfo::exists(finalPath));
    QVERIFY(run({"note", "info", "--notebook-id", book, "--id", note}, 5));
    QDir bin(root + "/vx_notebook/recycle_bin");
    const auto entries = bin.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    QCOMPARE(entries.size(), 1);
    QVERIFY(bin.cd(entries.first()));
    QCOMPARE(readFile(bin.filePath("contents/One.md")), body);
    const auto manifest = objectAt(bin.filePath("vx_trash.json"));
    QCOMPARE(manifest.value("notebookId").toString(), book);
    QCOMPARE(manifest.value("parentId").toString(), drafts);
    QCOMPARE(manifest.value("file").toObject().value("id").toString(), note);
  }

  void tags_data() { backends(); }
  void tags() {
    QFETCH(bool, ipc);
    QVERIFY(useDesktop(ipc));
    QVERIFY(createBook("Tags"));
    const auto book = changedId();
    QVERIFY(createNote(book, "One.md", "tagged"));
    const auto note = changedId();
    const auto metadata = area->filePath("Tags/vx_notebook/contents/vx.json");
    const auto assignments = [&] {
      return byId(objectAt(metadata).value("files").toArray(), note).value("tags").toArray();
    };
    QVERIFY(change({"tag", "create", "-n", "Tags", "--tag", "Week"}, book, book));
    QVERIFY(change({"tag", "create", "-n", "Tags", "--tag", "Monday"}, book, book));
    if (!ipc)
      QVERIFY(useDesktop(true));
    QVERIFY(desktop->tags.moveTag(book, "Monday", "Week"));
    if (!ipc)
      QVERIFY(useDesktop(false));
    QVERIFY(run({"tag", "list", "--notebook-id", book}));
    const auto items = reply.value("items").toArray();
    QVERIFY(items.contains(QJsonObject{{"name", "Monday"}, {"parent", "Week"}}));
    QVERIFY(items.contains(QJsonObject{{"name", "Week"}, {"parent", ""}}));
    const QStringList add{"tag", "add", "-n", "Tags", "One.md", "--tag", "Monday"};
    QVERIFY(change(add, book, note));
    QCOMPARE(assignments(), QJsonArray{"Monday"});
    QVERIFY(change({"tag", "remove", "--notebook-id", book, "--id", note, "--tag", "Monday"}, book,
                   note));
    QVERIFY(assignments().isEmpty());
    QVERIFY(change(add, book, note));
    QVERIFY(run({"tag", "delete", "-n", "Tags", "--tag", "Week"}, 2));
    QCOMPARE(assignments(), QJsonArray{"Monday"});
    QVERIFY(change({"tag", "delete", "-n", "Tags", "--tag", "Week", "--confirm"}, book, book));
    QVERIFY(useDesktop(true));
    QVERIFY(run({"tag", "list", "-n", "Tags"}));
    QCOMPARE(reply.value("items"), QJsonValue(QJsonArray{}));
    QVERIFY(assignments().isEmpty());
    QVERIFY(desktop->tags.findFilesByTags(book, {"Monday"}).isEmpty());
    QCOMPARE(desktop->notebooks.getNodePathById(book, note), QStringLiteral("One.md"));
    if (!ipc)
      QVERIFY(useDesktop(false));
    QVERIFY(createBook("Raw", true));
    const auto raw = changedId();
    QVERIFY(createNote(raw, "One.md", "no raw tags"));
    QVERIFY(run({"tag", "list", "-n", "Raw"}, 8));
    QVERIFY(run({"tag", "create", "-n", "Raw", "--tag", "Week"}, 8));
    QVERIFY(run({"tag", "add", "-n", "Raw", "One.md", "--tag", "Week"}, 8));
    QVERIFY(run({"tag", "remove", "-n", "Raw", "One.md", "--tag", "Week"}, 8));
    QVERIFY(run({"tag", "delete", "-n", "Raw", "--tag", "Week", "--confirm"}, 8));
    QCOMPARE(readFile(area->filePath("Raw/One.md")), QByteArray("no raw tags"));
  }

  void transfer_data() { backends(); }
  void transfer() {
    QFETCH(bool, ipc);
    QVERIFY(useDesktop(ipc));
    QVERIFY(createBook("Source"));
    const auto source = changedId();
    QVERIFY(createBook("Destination"));
    const auto destination = changedId();
    QVERIFY(createBook("Raw", true));
    const auto raw = changedId();
    QVERIFY(change({"folder", "create", "-n", "Destination", "Box"}, destination));
    const auto box = changedId();
    QVERIFY(change({"folder", "create", "-n", "Source", "Group"}, source));
    const auto group = changedId();
    QVERIFY(createNote(source, "Group/Two.md", "nested"));
    const auto nested = changedId();
    QVERIFY(createNote(source, "One.md", "source"));
    const auto note = changedId();
    QVERIFY(createNote(destination, "Box/One.md", "original"));
    const auto existing = changedId();
    const auto initial = version(source, note);
    QVERIFY(!initial.isEmpty());
    QVERIFY(run({"note", "move", "-n", "Source", "One.md", "--to-notebook-id", raw, "--to", ".",
                 "--if-match", initial},
                8));
    QCOMPARE(readFile(area->filePath("Source/One.md")), QByteArray("source"));
    QVERIFY(!QFileInfo::exists(area->filePath("Raw/One.md")));
    // Cross-book conflict resolution may suffix a name, never overwrite the other identity.
    QVERIFY(change({"note", "move", "-n", "Source", "One.md", "--to-notebook-id", destination,
                    "--to-id", box, "--if-match", initial},
                   destination, note));
    QVERIFY(!QFileInfo::exists(area->filePath("Source/One.md")));
    QCOMPARE(readFile(area->filePath("Destination/Box/One.md")), QByteArray("original"));
    const auto folderVersion = version(source, group);
    QVERIFY(!folderVersion.isEmpty());
    QVERIFY(change({"folder", "move", "--notebook-id", source, "--id", group, "--to-notebook-id",
                    destination, "--to", "Box", "--if-match", folderVersion},
                   destination, group));
    QVERIFY(!QFileInfo::exists(area->filePath("Source/Group")));
    QCOMPARE(readFile(area->filePath("Destination/Box/Group/Two.md")), QByteArray("nested"));
    QVERIFY(useDesktop(true));
    QCOMPARE(desktop->notebooks.getNodePathById(destination, group), QStringLiteral("Box/Group"));
    QCOMPARE(desktop->notebooks.getNodePathById(destination, nested),
             QStringLiteral("Box/Group/Two.md"));
    QCOMPARE(desktop->notebooks.getNodePathById(destination, existing),
             QStringLiteral("Box/One.md"));
    const auto moved = desktop->notebooks.getNodePathById(destination, note);
    QVERIFY(moved.startsWith("Box/") && moved != "Box/One.md");
    QCOMPARE(readFile(area->filePath("Destination/" + moved)), QByteArray("source"));
    QVERIFY(run({"note", "read", "--notebook-id", source, "--id", note}, 5));
  }

  void folderHookCannotOverwriteExternalAssignments_data() {
    QTest::addColumn<bool>("rename");
    QTest::newRow("create") << false;
    QTest::newRow("rename") << true;
  }

  void folderHookCannotOverwriteExternalAssignments() {
    QFETCH(bool, rename);
    QVERIFY(useDesktop(true));
    QVERIFY(createBook("Work"));
    const auto book = changedId();
    QVERIFY(createNote(book, "sibling.md", "unchanged"));
    const auto note = changedId();
    QVERIFY(change({"folder", "create", "-n", "Work", "Old"}, book));
    const auto folder = changedId();
    const auto stamp = version(book, folder);
    QVERIFY(!stamp.isEmpty());
    const auto index = area->filePath("Work/vx_notebook/contents/vx.json");
    bool edited = false;
    const auto hook =
        desktop->hooks.addAction(rename ? HookNames::NodeBeforeRename : HookNames::NodeBeforeCreate,
                                 [&](HookContext &, const QVariantMap &) {
                                   auto config = objectAt(index);
                                   auto files = config.value("files").toArray();
                                   auto sibling = byId(files, note);
                                   QVERIFY(!sibling.isEmpty());
                                   sibling.insert("tags", QJsonArray{"external"});
                                   config.insert("files", QJsonArray{sibling});
                                   edited = writeFile(index, QJsonDocument(config).toJson());
                                 });
    const auto remove = qScopeGuard([&] { desktop->hooks.removeAction(hook); });
    const QStringList args = rename ? QStringList{"folder", "rename", "-n",         "Work", "Old",
                                                  "--name", "New",    "--if-match", stamp}
                                    : QStringList{"folder", "create", "-n", "Work", "New"};
    QVERIFY(run(args, 6));
    QVERIFY(edited);
    QCOMPARE(byId(objectAt(index).value("files").toArray(), note).value("tags").toArray(),
             QJsonArray{"external"});
    QVERIFY(!QFileInfo::exists(area->filePath("Work/New")));
    QVERIFY(QFileInfo::exists(area->filePath("Work/Old")));
  }

  void transferHookCannotOverwriteNotebookConfig() {
    QVERIFY(useDesktop(true));
    QVERIFY(createBook("Source"));
    const auto source = changedId();
    QVERIFY(createBook("Target"));
    const auto target = changedId();
    QVERIFY(createNote(source, "One.md", "original"));
    const auto note = changedId();
    QVERIFY(change({"tag", "create", "-n", "Source", "--tag", "Import"}, source));
    QVERIFY(change({"tag", "add", "-n", "Source", "One.md", "--tag", "Import"}, source));
    const auto metadata = version(source, note);
    const auto path = area->filePath("Target/vx_notebook/config.json");
    const auto action = desktop->hooks.addAction<NodeTransferEvent>(
        HookNames::NodeBeforeTransfer, [&](HookContext &, const NodeTransferEvent &) {
          auto config = objectAt(path);
          config.insert("description", "external");
          QVERIFY(writeFile(path, QJsonDocument(config).toJson()));
        });
    const auto remove = qScopeGuard([&] { desktop->hooks.removeAction(action); });
    QVERIFY(run({"note", "move", "-n", "Source", "One.md", "--to-notebook-id", target, "--to", ".",
                 "--if-match", metadata},
                6));
    QCOMPARE(objectAt(path).value("description").toString(), QStringLiteral("external"));
    QCOMPARE(readFile(area->filePath("Source/One.md")), QByteArray("original"));
    QVERIFY(!QFileInfo::exists(area->filePath("Target/One.md")));
  }

  void desktopRefusesBusyAndReplacedTargets() {
    QVERIFY(useDesktop(true));
    QVERIFY(createBook("Source"));
    const auto source = changedId();
    QVERIFY(createBook("Target"));
    const auto target = changedId();
    QVERIFY(change({"folder", "create", "-n", "Target", "Box"}, target));
    const auto box = changedId();
    QVERIFY(change({"folder", "create", "-n", "Source", "Archive"}, source));
    QVERIFY(createNote(source, "One.md", "keep"));
    const auto note = changedId();
    const auto metadata = version(source, note);
    QVERIFY(!metadata.isEmpty());
    auto buffer = desktop->buffers.openBuffer({source, QStringLiteral("One.md")});
    QVERIFY(buffer.isValid());
    QVERIFY(run({"notebook", "close", "-n", "Source", "--confirm"}, 7));
    QVERIFY(run(
        {"note", "move", "-n", "Source", "One.md", "--to", "Archive", "--if-match", metadata}, 7));
    QVERIFY(desktop->buffers.closeBuffer(buffer.id()));
    QString replacement;
    const auto action = desktop->hooks.addAction<NodeTransferEvent>(
        HookNames::NodeBeforeTransfer, [&](HookContext &, const NodeTransferEvent &) {
          if (desktop->notebooks.renameFolder(target, "Box", "Original"))
            replacement = desktop->notebooks.createFolder(target, {}, "Box");
        });
    const auto remove = qScopeGuard([&] { desktop->hooks.removeAction(action); });
    QVERIFY(run({"note", "move", "-n", "Source", "One.md", "--to-notebook-id", target, "--to-id",
                 box, "--if-match", metadata},
                6));
    QVERIFY(!replacement.isEmpty() && replacement != box);
    QCOMPARE(reply.value("operation").toObject().value("committed"), QJsonValue(false));
    QCOMPARE(readFile(area->filePath("Source/One.md")), QByteArray("keep"));
    QVERIFY(!QFileInfo::exists(area->filePath("Target/Box/One.md")));
    QVERIFY(!QFileInfo::exists(area->filePath("Target/Original/One.md")));
  }

  void protectedAndReadOnly_data() { backends(); }
  void protectedAndReadOnly() {
    QFETCH(bool, ipc);
    QVERIFY(useDesktop(true));
    QVERIFY(createBook("Work"));
    const auto book = changedId();
    const auto hidden = area->filePath("Work/Hidden.vne");
    QVERIFY(writeFile(hidden, "private"));
    QVERIFY(desktop->notebooks.indexNode(book, "Hidden.vne"));
    const auto id = desktop->notebooks.getFileInfo(book, "Hidden.vne").value("id").toString();
    QVERIFY(!id.isEmpty());
    if (!ipc)
      QVERIFY(useDesktop(false));
    QVERIFY(change({"folder", "create", "-n", "Work", "Archive"}, book));
    QVERIFY(change({"tag", "create", "-n", "Work", "--tag", "Safe"}, book, book));
    QVERIFY(run({"tag", "add", "-n", "Work", "--id", id, "--tag", "Safe"}, 8));
    QVERIFY(run(
        {"note", "move", "-n", "Work", "--id", id, "--to", "Archive", "--if-match", "opaque"}, 8));
    QVERIFY(run({"note", "trash", "-n", "Work", "--id", id, "--if-match", "opaque"}, 8));
    QCOMPARE(readFile(hidden), QByteArray("private"));
    QVERIFY(useDesktop(false));
    auto state = objectAt(session);
    auto record = byId(state.value("notebooks").toArray(), book);
    QVERIFY(!record.isEmpty());
    record.insert("readOnly", true);
    state.insert("notebooks", QJsonArray{record});
    QVERIFY(writeFile(session, QJsonDocument(state).toJson()));
    QVERIFY(useDesktop(ipc));
    QVERIFY(run({"notebook", "info", "-n", "Work"}));
    QCOMPARE(reply.value("readOnly"), QJsonValue(true));
    QVERIFY(run({"folder", "create", "-n", "Work", "Denied"}, 4));
    QVERIFY(run({"tag", "create", "-n", "Work", "--tag", "Denied"}, 4));
    QVERIFY(!QFileInfo::exists(area->filePath("Work/Denied")));
    QVERIFY(run({"tag", "list", "-n", "Work"}));
    const QJsonArray expected{QJsonObject{{"name", "Safe"}, {"parent", ""}}};
    QCOMPARE(reply.value("items").toArray(), expected);
  }

  void legacyOfflineGrantsCannotManageOrTrash() {
    QVERIFY(createBook("Private"));
    const auto book = changedId();
    QVERIFY(createNote(book, "One.md", "keep"));
    const auto note = changedId();
    QVERIFY(createBook("Excluded"));
    QVERIFY(QDir().mkpath(area->filePath("Excluded/vx_notebook/vx_transfer/encryption")));
    ApiIssuedToken issued;
    {
      ApiCredentialStore store(ApiCredentialStore::directoryForProfile(app, local));
      ApiAuth auth(store);
      QString error;
      QVERIFY(auth.load(&error));
      const ApiTokenGrant grant{
          "legacy",
          {book},
          {"notes:read", "notes:write", "notes:offline", "notes:offline-write", "notes:trash"},
          std::nullopt};
      QCOMPARE(auth.issue(grant, &issued, &error), ApiAuth::IssueResult::Issued);
      QVERIFY(store.publishOfflineAccess());
    }
    QVERIFY(run({"note", "read", "--notebook-id", book, "--id", note}, 0, {}, issued.secret));
    const auto state = reply.value("noteStateVersion").toString();
    QVERIFY(!state.isEmpty());
    const auto before = readFile(session);
    const auto forbidden = area->filePath("Forbidden");
    const QList<QStringList> commands{
        {"notebook", "create", forbidden, "--name", "Forbidden"},
        {"notebook", "open", area->filePath("Private")},
        {"notebook", "close", "-n", "Private", "--confirm"},
        {"folder", "create", "-n", "Private", "Denied"},
        {"tag", "list", "-n", "Private"},
        {"tag", "create", "-n", "Private", "--tag", "Denied"},
        {"tag", "add", "-n", "Private", "One.md", "--tag", "Denied"},
        {"note", "move", "-n", "Private", "One.md", "--to", "Denied", "--if-match", "opaque"},
        {"note", "trash", "-n", "Private", "One.md", "--if-match", state}};
    for (const auto &command : commands)
      QVERIFY(run(command, 4, {}, issued.secret));
    QCOMPARE(readFile(session), before);
    QVERIFY(!QFileInfo::exists(forbidden));
    QVERIFY(!QFileInfo::exists(area->filePath("Private/Denied")));
    QCOMPARE(readFile(area->filePath("Private/One.md")), QByteArray("keep"));
    QVERIFY(run({"note", "read", "-n", "Private", "One.md"}, 0, {}, issued.secret));
    QCOMPARE(reply.value("noteStateVersion").toString(), state);
    const auto version = reply.value("contentVersion").toString();
    QVERIFY(run({"note", "append", "-n", "Private", "One.md", "--stdin", "--if-match", version}, 0,
                " updated", issued.secret));
    QCOMPARE(readFile(area->filePath("Private/One.md")), QByteArray("keep updated"));
  }

  void offlineTransferMarksBothBindings() {
    QVERIFY(createBook("Source"));
    const auto source = changedId();
    QVERIFY(createBook("Target"));
    const auto target = changedId();
    QVERIFY(createNote(source, "One.md", "pending"));
    const auto note = changedId();
    for (const auto &book : {QStringLiteral("Source"), QStringLiteral("Target")}) {
      const auto path = area->filePath(book + "/vx_notebook/config.json");
      auto config = objectAt(path);
      QVERIFY(!config.isEmpty());
      config.insert("syncEnabled", true);
      config.insert("syncBackend", "git");
      config.insert("syncRemoteUrl", "file:///private-route/" + book);
      config.insert("autoSyncEnabled", false);
      QVERIFY(writeFile(path, QJsonDocument(config).toJson()));
    }
    const auto metadata = version(source, note);
    QVERIFY(!metadata.isEmpty());
    const auto before = readFile(session);
    QVERIFY(change({"note", "move", "--notebook-id", source, "--id", note, "--to-notebook-id",
                    target, "--to", ".", "--if-match", metadata},
                   target, note));
    QCOMPARE(readFile(area->filePath("Target/One.md")), QByteArray("pending"));
    {
      Context offline(StorageOwnership::Role::Local);
      QVERIFY(offline.begin(profile));
      QCOMPARE(vxcore_context_finish_headless_startup(offline.handle, nullptr, 0), VXCORE_OK);
      for (const auto &id : {source, target}) {
        CoreString pending;
        QCOMPARE(vxcore_notebook_get_pending_offline_sync(offline.handle, id.toUtf8().constData(),
                                                          &pending.value),
                 VXCORE_OK);
        QVERIFY(pending.value && *pending.value);
      }
    }
    QVERIFY(run({"notebook", "close", "-n", "Source", "--confirm"}, 6));
    QDir markers(local + "/offline");
    const auto names = markers.entryList({"*.json"}, QDir::Files);
    QCOMPARE(names.size(), 2);
    for (const auto &name : names) {
      QVERIFY(!readFile(markers.filePath(name)).contains("private-route"));
      QVERIFY(writeFile(markers.filePath(name), "{malformed"));
    }
    QVERIFY(run({"notebook", "close", "-n", "Target", "--confirm"}, 6));
    for (const auto &name : names)
      QCOMPARE(readFile(markers.filePath(name)), QByteArray("{malformed"));
    QCOMPARE(readFile(session), before);
    QVERIFY(!QFileInfo::exists(area->filePath("Source/vx_notebook/vx_sync")));
    QVERIFY(!QFileInfo::exists(area->filePath("Target/vx_notebook/vx_sync")));
  }

#ifdef Q_OS_WIN
  void publicationFailure_data() { backends(); }
  void publicationFailure() {
    QFETCH(bool, ipc);
    QVERIFY(useDesktop(ipc));
    QVERIFY(createBook("Closed"));
    const auto book = changedId();
    QVERIFY(change({"notebook", "close", "-n", "Closed", "--confirm"}, book, book));
    const auto before = readFile(session);
    QVERIFY(!before.isEmpty());
    {
      const auto file = preventRename(session);
      QVERIFY(file != INVALID_HANDLE_VALUE);
      const auto unlock = qScopeGuard([&] { CloseHandle(file); });
      QVERIFY(run({"notebook", "open", area->filePath("Closed")}, 1));
      QCOMPARE(readFile(session), before);
      QVERIFY(run({"notebook", "info", "--notebook-id", book}, 5));
    }
    QVERIFY(useDesktop(true));
    QVERIFY(run({"notebook", "info", "--notebook-id", book}, 5));
    QVERIFY(change({"notebook", "open", area->filePath("Closed")}, book, book));
  }

  void retainedSource_data() { backends(); }
  void retainedSource() {
    QFETCH(bool, ipc);
    QVERIFY(useDesktop(ipc));
    QVERIFY(createBook("Source"));
    const auto source = changedId();
    QVERIFY(createBook("Destination"));
    const auto target = changedId();
    QVERIFY(change({"tag", "create", "-n", "Destination", "--tag", "Hold"}, target, target));
    QVERIFY(change({"folder", "create", "-n", "Destination", "Box"}, target));
    QVERIFY(createNote(source, "One.md", "kept on both sides"));
    const auto note = changedId();
    const auto metadata = version(source, note);
    QVERIFY(!metadata.isEmpty());
    const auto path = area->filePath("Source/One.md");
    const auto file = preventRename(path);
    QVERIFY(file != INVALID_HANDLE_VALUE);
    auto unlock = qScopeGuard([&] { CloseHandle(file); });
    QVERIFY(run({"note", "move", "-n", "Source", "One.md", "--to-notebook-id", target, "--to", ".",
                 "--if-match", metadata},
                10));
    const auto operation = reply.value("operation").toObject();
    const auto resource = operation.value("resource").toObject();
    QCOMPARE(operation.value("committed"), QJsonValue(true));
    QCOMPARE(resource.value("sourceRetained"), QJsonValue(true));
    QCOMPARE(resource.value("notebookId").toString(), target);
    QCOMPARE(resource.value("id").toString(), note);
    QCOMPARE(readFile(path), QByteArray("kept on both sides"));
    QCOMPARE(readFile(area->filePath("Destination/One.md")), QByteArray("kept on both sides"));
    QCOMPARE(QDir(area->filePath("Destination")).entryList({"*.md"}, QDir::Files),
             QStringList{"One.md"});
    if (!ipc) {
      // Headless discovery hides the pending destination. That must not
      // authorize editing its still-visible source via ordinary note verbs.
      QVERIFY(run({"note", "rename", "--notebook-id", source, "--id", note, "--name", "Wrong.md",
                   "--if-match", metadata},
                  6));
      ApiIssuedToken writer;
      {
        ApiCredentialStore store(ApiCredentialStore::directoryForProfile(app, local));
        ApiAuth auth(store);
        QString error;
        QVERIFY(auth.load(&error));
        const ApiTokenGrant grant{
            "source only",
            {source},
            {"notes:read", "notes:write", "notes:offline", "notes:offline-write"},
            std::nullopt};
        QCOMPARE(auth.issue(grant, &writer, &error), ApiAuth::IssueResult::Issued);
        QVERIFY(store.publishOfflineAccess());
      }
      QVERIFY(run({"note", "read", "--notebook-id", source, "--id", note}, 0, {}, writer.secret));
      const auto content = reply.value("contentVersion").toString();
      QVERIFY(!content.isEmpty());
      QVERIFY(run({"note", "append", "--notebook-id", source, "--id", note, "--stdin", "--if-match",
                   content},
                  6, "blocked", writer.secret));
      QCOMPARE(reply.value("code").toString(), QStringLiteral("recovery_required"));
      QCOMPARE(readFile(path), QByteArray("kept on both sides"));
      QVERIFY(useDesktop(true));
    }
    QVERIFY(run({"note", "read", "--notebook-id", target, "--id", note}));
    const auto state = reply.value("noteStateVersion").toString();
    QVERIFY(!state.isEmpty());
    const auto movedVersion = version(target, note);
    QVERIFY(!movedVersion.isEmpty());
    QVERIFY(run({"note", "move", "--notebook-id", target, "--id", note, "--to", "Box", "--if-match",
                 movedVersion},
                6));
    QVERIFY(run({"tag", "add", "--notebook-id", target, "--id", note, "--tag", "Hold"}, 6));
    QVERIFY(run({"note", "trash", "--notebook-id", target, "--id", note, "--if-match", state}, 6));
    QVERIFY(run({"note", "rename", "--notebook-id", source, "--id", note, "--name", "Wrong.md",
                 "--if-match", metadata},
                6));
    QVERIFY(CloseHandle(file));
    unlock.dismiss();
    const auto resumed = desktop->transfers.resumePendingMove(target, note);
    QCOMPARE(resumed.m_status, NodeTransferItemResult::Status::Moved);
    QVERIFY(!QFileInfo::exists(path));
    QCOMPARE(readFile(area->filePath("Destination/One.md")), QByteArray("kept on both sides"));
    QVERIFY(useDesktop(true));
    QVERIFY(run({"note", "read", "--notebook-id", target, "--id", note}));
    QCOMPARE(reply.value("text").toString(), QStringLiteral("kept on both sides"));
  }
#endif
};

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  auto args = app.arguments();
  if (args.value(1) != "--portable-test")
    return runPortable(args.mid(1));
  if (args.size() < 3 || QFileInfo(args.at(2)) != QFileInfo(app.applicationDirPath()))
    return 1;
  args.remove(1, 2);
  TestCliManagement test;
  return QTest::qExec(&test, args);
}

#include "test_cli_management.moc"
