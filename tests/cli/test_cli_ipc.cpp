#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLibraryInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>
#include <api/iapibackend.h>
#include <array>
#include <core/storageownership.h>
#include <integrations/owneripc/owneripcserver.h>
#include <integrations/owneripc/peer.h>
#include <integrations/owneripc/protocol.h>
#include <thread>
#include <utility>

using namespace vnotex;

namespace {

class Backend final : public IApiBackend {
public:
  struct Call {
    ApiCommand command;
    ApiRequestContext context;
    Completion complete;
  };
  QList<Call> calls;
  bool stopped = false;
  bool cancelledAtStop = false;

  void execute(ApiCommand p_command, ApiRequestContext p_context, Completion p_complete) override {
    calls.append({std::move(p_command), std::move(p_context), std::move(p_complete)});
  }

  void stop() override {
    stopped = true;
    if (!calls.isEmpty()) {
      cancelledAtStop = calls.first().context.cancelled->load();
    }
    // Intentionally retain callbacks beyond the server's lifetime.
  }
};

struct Owner {
  Backend backend;
  OwnerIpcServer server{backend, [] { return QSet<QString>{"nb-a"}; }};
};

struct Reply {
  int status = 0;
  QJsonObject data;
};

// Accumulate on readyRead, including when Qt delivers the final bytes and EOF in one turn.
class Client final : public QLocalSocket {
public:
  Client() {
    connect(this, &QLocalSocket::readyRead, this, [this] { bytes += readAll(); });
  }

  bool send(const QString &p_name, const QByteArray &p_request) {
    connectToServer(p_name);
    return (state() == ConnectedState || waitForConnected(2000)) &&
           write(p_request) == p_request.size();
  }

  Reply reply() {
    const auto complete = [this] {
      return bytes.size() >= 4 && bytes.size() - 4 >= qFromBigEndian<quint32>(bytes.constData());
    };
    if (!QTest::qWaitFor([&] { return complete() || state() == UnconnectedState; }, 2000) ||
        bytes.size() < 8 || bytes.size() - 4 != qFromBigEndian<quint32>(bytes.constData()) ||
        bytes[7] != '\n') {
      return {};
    }
    return {bytes.sliced(4, 3).toInt(), QJsonDocument::fromJson(bytes.sliced(8)).object()};
  }

  QByteArray bytes;
};

QByteArray listRequest(const QString &p_instance) {
  return owneripc::requestFrame(p_instance, "GET", "/api/v1/notebooks");
}

QByteArray appendRequest(const QString &p_instance) {
  return owneripc::requestFrame(p_instance, "POST", "/api/v1/notebooks/nb-a/notes/n-1/append",
                                "saved-old", R"({"text":"one\ntwo"})");
}

ApiResult listing() {
  const QJsonObject book{
      {"id", "nb-a"},
      {"name", "Field notes"},
      {"readOnly", false},
      {"capabilities", QJsonObject{{"read", true}, {"write", true}, {"trash", false}}}};
  return {{{"items", QJsonArray{book}}}};
}

} // namespace

class TestCliIpc : public QObject {
  Q_OBJECT
private:
  QTemporaryDir profile;
  StorageOwnership desktop{StorageOwnership::Role::Desktop};
  QString program, name;
  QByteArray identity;
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  const QByteArray info = owneripc::requestFrame({}, "GET", "/api/v1/info");

  Reply exchange(const QByteArray &p_request) const {
    Client client;
    return client.send(name, p_request) ? client.reply() : Reply{};
  }

  void launch(QProcess &p_cli, const QStringList &p_args, const QProcessEnvironment &p_env) {
    p_cli.setProcessEnvironment(p_env);
    p_cli.start(program, QStringList{"--json"} + p_args);
  }

  void expect(QProcess &p_cli, int p_exit, const QString &p_backend = {},
              QJsonObject *p_data = nullptr) {
    // The owner and QProcess notifications share this thread.
    QTRY_COMPARE_WITH_TIMEOUT(p_cli.state(), QProcess::NotRunning, 10000);
    QCOMPARE(p_cli.exitStatus(), QProcess::NormalExit);
    QCOMPARE(p_cli.exitCode(), p_exit);
    const auto result = QJsonDocument::fromJson(p_cli.readAllStandardOutput()).object();
    QCOMPARE(result.value("version").toInt(), 1);
    QCOMPARE(result.value("ok"), QJsonValue(p_exit == 0));
    if (!p_backend.isEmpty()) {
      QCOMPARE(result.value("backend").toString(), p_backend);
    }
    if (p_exit) {
      QVERIFY(!result.value("error").toObject().value("code").toString().isEmpty());
      QVERIFY(!result.contains("data"));
    } else if (p_data) {
      *p_data = result.value("data").toObject();
    }
  }

private slots:
  void initTestCase() {
    identity = owneripc::currentIdentity();
    QVERIFY(!identity.isEmpty());
    QTemporaryDir other;
    QVERIFY(profile.isValid() && other.isValid());
    QVERIFY(QDir(profile.path()).mkdir("config"));
    QVERIFY(QDir(other.path()).mkdir("config"));
    QVERIFY(
        desktop.acquireProfile(profile.filePath("config/app"), profile.filePath("config/local")));
    name = owneripc::endpointName(profile.path());
    QVERIFY(!name.isEmpty() && name != owneripc::endpointName(other.path()));
    const QFileInfo source(QStringLiteral(VNOTE_CLI_PATH));
    program = profile.filePath(source.fileName());
    QVERIFY(QFile::copy(source.filePath(), program));
    environment.remove("VNOTE_API_TOKEN");
    environment.remove("VNOTE_API_URL");
    environment.insert("QT_PLUGIN_PATH",
                       QCoreApplication::libraryPaths().join(QDir::listSeparator()));
#ifdef Q_OS_WIN
    const QStringList paths{source.absolutePath(), QLibraryInfo::path(QLibraryInfo::BinariesPath),
                            environment.value("PATH")};
    environment.insert("PATH", paths.join(QDir::listSeparator()));
#endif
  }

  void nativeIdentityOnBothEnds() {
    std::unique_ptr<QLockFile> lock;
    QLocalServer listener;
    QVERIFY(owneripc::listen(listener, name, lock));
    Client client;
    QVERIFY(client.send(name, info));
    QTRY_VERIFY(listener.hasPendingConnections());
    auto *peer = listener.nextPendingConnection();
    QTRY_VERIFY(peer->bytesAvailable() > 0);
    QCOMPARE(owneripc::peerIdentity(client, false), identity);
    QCOMPARE(owneripc::peerIdentity(*peer, true), identity);
  }

  void wrongPeerGetsNoData() {
    Owner owner;
    QVERIFY(owner.server.start(name, identity + "-other"));
    for (const auto &request : {info, listRequest(owner.server.instanceId())}) {
      Client client;
      QVERIFY(client.send(name, request));
      QTRY_COMPARE_WITH_TIMEOUT(client.state(), QLocalSocket::UnconnectedState, 2000);
      QVERIFY(client.bytes.isEmpty());
    }
    QVERIFY(owner.backend.calls.isEmpty());
  }

  void collisionPreservesOriginalOwner() {
    Owner first;
    QVERIFY(first.server.start(name, identity));
    {
      Owner contender;
      QVERIFY(!contender.server.start(name, identity));
    }
    const auto response = exchange(info);
    QCOMPARE(response.status, 200);
    QCOMPARE(response.data.value("instanceId").toString(), first.server.instanceId());
    const auto capabilities = response.data.value("capabilities").toArray();
    QVERIFY(capabilities.contains("savedContent") && capabilities.contains("append"));
    QVERIFY(capabilities.contains("trash"));
  }

  void fragmentedRequestWaitsForLastByte() {
    Owner owner;
    QVERIFY(owner.server.start(name, identity));
    const auto request = appendRequest(owner.server.instanceId());
    Client client;
    QVERIFY(client.send(name, request.first(2)));
    // Independent round trips let the owner process each fragment without sleeps.
    QCOMPARE(exchange(info).status, 200);
    QCOMPARE(client.write(request.sliced(2, request.size() - 3)), request.size() - 3);
    QCOMPARE(exchange(info).status, 200);
    QVERIFY(owner.backend.calls.isEmpty());
    QVERIFY(client.bytes.isEmpty());
    QCOMPARE(client.write(request.last(1)), 1);
    const auto accepted = client.reply();
    QCOMPARE(accepted.status, 202);
    const auto id = accepted.data.value("id").toString();
    QVERIFY(!id.isEmpty());
    client.abort();
    QTRY_COMPARE(owner.backend.calls.size(), 1);
    const auto &call = owner.backend.calls.first();
    QCOMPARE(call.command.kind, ApiCommandKind::AppendContent);
    QCOMPARE(call.command.expectedVersion, QStringLiteral("saved-old"));
    QCOMPARE(call.command.text, QStringLiteral("one\ntwo"));
    QCOMPARE(exchange(info).status, 200);
    QVERIFY(call.context.authorized() && !call.context.cancelled->load());
    call.complete(
        {{{"notebookId", "nb-a"}, {"id", "n-1"}, {"contentVersion", "saved-new"}}, {}, true, true});
    QProcess cli;
    launch(cli, {"operation", "get", id}, environment);
    QJsonObject result;
    expect(cli, 0, "ipc", &result);
    QCOMPARE(result.value("id").toString(), id);
    QCOMPARE(result.value("state").toString(), QStringLiteral("succeeded"));
    QVERIFY(result.value("committed").toBool() && result.value("saved").toBool());
    QCOMPARE(owner.backend.calls.size(), 1);
  }

  void cancelledExecutionRetainsCommittedOutcome() {
    Owner owner;
    QVERIFY(owner.server.start(name, identity));
    const auto accepted = exchange(appendRequest(owner.server.instanceId()));
    QCOMPARE(accepted.status, 202);
    const auto id = accepted.data.value("id").toString();
    QTRY_COMPARE(owner.backend.calls.size(), 1);
    const auto &call = owner.backend.calls.first();
    call.context.cancelled->store(true);
    call.complete({{{"notebookId", "nb-a"}, {"id", "n-1"}, {"recoveryRequired", true}},
                   {503, "save_failed", "Save failed"},
                   true,
                   false});
    QProcess cli;
    launch(cli, {"operation", "get", id}, environment);
    QTRY_COMPARE_WITH_TIMEOUT(cli.state(), QProcess::NotRunning, 10000);
    QCOMPARE(cli.exitCode(), 10);
    const auto operation = QJsonDocument::fromJson(cli.readAllStandardOutput())
                               .object()
                               .value("error")
                               .toObject()
                               .value("operation")
                               .toObject();
    QCOMPARE(operation.value("id").toString(), id);
    QCOMPARE(operation.value("state").toString(), QStringLiteral("failed"));
    QCOMPARE(operation.value("committed"), QJsonValue(true));
    QCOMPARE(operation.value("saved"), QJsonValue(false));
    QCOMPARE(operation.value("resource").toObject().value("recoveryRequired"), QJsonValue(true));
  }

  void boundedFramesAndPartialReadDeadline() {
    Owner owner;
    QVERIFY(owner.server.start(name, identity));
    const auto request = appendRequest(owner.server.instanceId());
    Client header, body, oversized;
    QVERIFY(header.send(name, request.first(3)));
    QVERIFY(body.send(name, request.chopped(1)));
    QByteArray length(4, '\0');
    qToBigEndian<quint32>(1024 * 1024 + 8192 + 1, length.data());
    QVERIFY(oversized.send(name, length));
    QTRY_COMPARE_WITH_TIMEOUT(oversized.state(), QLocalSocket::UnconnectedState, 2000);
    QCOMPARE(exchange(info).status, 200);
    QCOMPARE(header.state(), QLocalSocket::ConnectedState);
    QCOMPARE(body.state(), QLocalSocket::ConnectedState);
    QTRY_VERIFY_WITH_TIMEOUT(header.state() == QLocalSocket::UnconnectedState &&
                                 body.state() == QLocalSocket::UnconnectedState,
                             8000);
    QVERIFY(owner.backend.calls.isEmpty());
    QCOMPARE(exchange(info).status, 200);
  }

  void managementFramesRequireCurrentOwnerAndCanonicalSelectors() {
    Backend backend;
    int calls = 0;
    OwnerIpcServer server(
        backend, [] { return QSet<QString>{"nb-a"}; },
        [&](const owneripc::ManagementRequest &, const ApiRequestContext &) -> ApiResult {
          ++calls;
          return {{{"items", QJsonArray{}}}};
        });
    QVERIFY(server.start(name, identity));
    const auto request = [&](const QString &instance, const QByteArray &body) {
      return exchange(owneripc::requestFrame(instance, "POST", "/api/v1/owner", {}, body));
    };
    const auto instance = server.instanceId();
    const QByteArray list = R"({"action":"tag.list","book":"nb-a"})";
    QCOMPARE(request({}, list).status, 409);
    QCOMPARE(request(instance, R"({"action":"tag.list","book":"nb-a","book":"nb-b"})").status, 400);
    QCOMPARE(request(instance, R"({"action":"tag.list","book":"nb-a","root":"secret"})").status,
             400);
    QCOMPARE(
        request(instance, R"({"action":"folder.create","book":"nb-a","name":"../out"})").status,
        400);
    QCOMPARE(request(instance, R"({"action":"folder.create","book":"nb-a","name":"VX_NOTEBOOK"})")
                 .status,
             400);
    QCOMPARE(request(instance, R"({"action":"note.move","book":"nb-a","node":"n"})").status, 400);
    QCOMPARE(calls, 0);
    QCOMPARE(request(instance, list).status, 200);
    QCOMPARE(calls, 1);
    QVERIFY(backend.calls.isEmpty());
  }

  void unsupportedCommandsAndRestartBeforeSubmission() {
    Owner first;
    QVERIFY(first.server.start(name, identity));
    const auto discovered = exchange(info).data.value("instanceId").toString();
    QVERIFY(!discovered.isEmpty());
    const auto submission = appendRequest(discovered);
    first.server.stop();
    Owner next;
    QVERIFY(next.server.start(name, identity));
    const auto current = next.server.instanceId();
    QVERIFY(current != discovered);
    QCOMPARE(exchange(submission).status, 409);
    QCOMPARE(exchange(appendRequest({})).status, 409);
    QCOMPARE(exchange(listRequest(discovered)).status, 409);
    const auto unknown = exchange(owneripc::requestFrame(current, "GET", "/api/v1/launch"));
    QVERIFY(unknown.status == 400 || unknown.status == 404);
    QCOMPARE(
        exchange(owneripc::requestFrame(current, "DELETE", "/api/v1/notebooks/nb-a/nodes")).status,
        405);
    QVERIFY(first.backend.calls.isEmpty() && next.backend.calls.isEmpty());
    QCOMPARE(exchange(appendRequest(current)).status, 202);
    QTRY_COMPARE(next.backend.calls.size(), 1);
  }

  void parallelProcessesCompleteIndependently() {
    Owner owner;
    QVERIFY(owner.server.start(name, identity));
    QProcess first, second;
    launch(first, {"--backend", "auto", "notebook", "list"}, environment);
    QTRY_COMPARE(owner.backend.calls.size(), 1);
    launch(second, {"--auth", "owner", "--backend", "ipc", "notebook", "list"}, environment);
    QTRY_COMPARE(owner.backend.calls.size(), 2);
    const auto &read = owner.backend.calls.first();
    QCOMPARE(read.command.kind, ApiCommandKind::ListNotebooks);
    QVERIFY(read.context.authorized());
    QVERIFY(read.context.principal.notebookIds.contains("nb-a"));
    owner.backend.calls.last().complete({{}, {409, "conflict", "Busy"}});
    expect(second, 6, "ipc");
    QCOMPARE(first.state(), QProcess::Running);
    QVERIFY(!read.context.cancelled->load());
    read.complete(listing());
    QJsonObject result;
    expect(first, 0, "ipc", &result);
    QCOMPARE(result, listing().data);
  }

  void timedOutClientCancelsRead() {
    Owner owner;
    QVERIFY(owner.server.start(name, identity));
    QProcess cli;
    launch(cli, {"--timeout", "1", "notebook", "list"}, environment);
    QTRY_COMPARE(owner.backend.calls.size(), 1);
    const auto &call = owner.backend.calls.first();
    expect(cli, 9, "ipc");
    QTRY_VERIFY(call.context.cancelled->load());
    call.complete(listing());
    QCOMPARE(exchange(info).status, 200);
  }

  void serverReadDeadlineReportsTimeout() {
    Owner owner;
    QVERIFY(owner.server.start(name, identity));
    QProcess cli;
    launch(cli, {"notebook", "list"}, environment);
    QTRY_COMPARE(owner.backend.calls.size(), 1);
    const auto &call = owner.backend.calls.first();
    QTRY_VERIFY_WITH_TIMEOUT(call.context.cancelled->load(), 25000);
    expect(cli, 9, "ipc");
    call.complete(listing());
    QCOMPARE(exchange(info).status, 200);
  }

  void capacityReturnsAfterDisconnect() {
    Owner owner;
    QVERIFY(owner.server.start(name, identity));
    const auto request = listRequest(owner.server.instanceId());
    std::array<Client, 16> clients;
    for (int i = 0; i < 16; ++i) {
      QVERIFY(clients[i].send(name, request));
      QTRY_COMPARE(owner.backend.calls.size(), i + 1);
    }
    Client extra;
    QVERIFY(extra.send(name, request));
    QTRY_COMPARE_WITH_TIMEOUT(extra.state(), QLocalSocket::UnconnectedState, 2000);
    QCOMPARE(owner.backend.calls.size(), 16);
    clients.front().abort();
    QTRY_VERIFY(owner.backend.calls.first().context.cancelled->load());
    QCOMPARE(exchange(info).status, 200);
    QVERIFY(!owner.backend.calls.last().context.cancelled->load());
  }

  void shutdownDetachesDelayedCompletions() {
    Backend backend;
    Client reader;
    {
      OwnerIpcServer server(backend, [] { return QSet<QString>{"nb-a"}; });
      QVERIFY(server.start(name, identity));
      QVERIFY(reader.send(name, listRequest(server.instanceId())));
      QTRY_COMPARE(backend.calls.size(), 1);
      QCOMPARE(exchange(appendRequest(server.instanceId())).status, 202);
      QTRY_COMPARE(backend.calls.size(), 2);
      server.stop();
      QVERIFY(backend.stopped && backend.cancelledAtStop);
      QVERIFY(backend.calls.last().context.cancelled->load());
      QVERIFY(!server.start(name, identity));
    }
    QTRY_COMPARE(reader.state(), QLocalSocket::UnconnectedState);
    Owner replacement;
    QVERIFY(replacement.server.start(name, identity));
    std::thread late([&] {
      backend.calls.first().complete(listing());
      backend.calls.last().complete({{}, {}, true, true});
    });
    late.join();
    QCOMPARE(exchange(info).data.value("instanceId").toString(), replacement.server.instanceId());
    QVERIFY(replacement.backend.calls.isEmpty());
    QVERIFY(!backend.calls.first().context.authorized());
  }

  void restrictedModesNeverConnectToOwner() {
    std::unique_ptr<QLockFile> lock;
    QLocalServer trap;
    QVERIFY(owneripc::listen(trap, name, lock));
    QSignalSpy attempts(&trap, &QLocalServer::newConnection);
    connect(&trap, &QLocalServer::newConnection, &trap,
            [&] { trap.nextPendingConnection()->abort(); });
    const auto denied = [&](const QStringList &options, const QProcessEnvironment &env, int code) {
      QProcess cli;
      launch(cli, options + QStringList{"info"}, env);
      expect(cli, code, code == 3 ? "http" : "");
      QCOMPARE(attempts.size(), 0);
    };
    denied({"--auth", "client", "--backend", "ipc"}, environment, 2);
    denied({"--auth", "client", "--backend", "http"}, environment, 3);
    auto token = environment;
    token.insert("VNOTE_API_TOKEN", "invalid");
    denied({}, token, 3);
    denied({"--auth", "owner", "--backend", "ipc"}, token, 2);
    token.insert("VNOTE_API_TOKEN", "");
    denied({}, token, 3);
    auto url = environment;
    url.insert("VNOTE_API_URL", "http://127.0.0.1:1/api/v1");
    denied({}, url, 3);
    denied({"--auth", "owner"}, url, 2);
  }

  void noOwnerAvailable() {
    QProcess cli;
    launch(cli, {"info"}, environment);
    expect(cli, 7, "ipc");
  }
};

QTEST_GUILESS_MAIN(TestCliIpc)
#include "test_cli_ipc.moc"
