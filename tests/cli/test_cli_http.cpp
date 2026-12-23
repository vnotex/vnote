#include <QJsonDocument>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>
#include <api/apiauth.h>
#include <api/apiserver.h>
#include <api/iapibackend.h>

using namespace vnotex;

namespace {

class MemoryStore : public IApiCredentialStore {
public:
  bool load(QJsonArray *p_records, QString *) override {
    *p_records = records;
    return true;
  }
  bool save(const QJsonArray &p_records, QString *) override {
    records = p_records;
    return true;
  }

  void expire(const QString &p_id) {
    for (qsizetype i = 0; i < records.size(); ++i) {
      auto record = records.at(i).toObject();
      if (record.value("id").toString() == p_id) {
        record.insert("issuedAt", "2020-01-01T00:00:00.000Z");
        record.insert("expiresAt", "2020-01-02T00:00:00.000Z");
        records.replace(i, record);
      }
    }
  }

private:
  QJsonArray records;
};

class Notebooks : public IApiBackend {
public:
  ApiError error;
  const QJsonObject granted{
      {"id", "nb-a"},
      {"name", "Field notes"},
      {"readOnly", false},
      {"capabilities", QJsonObject{{"read", true}, {"write", true}, {"trash", false}}}};
  const QJsonObject other{
      {"id", "nb-b"},
      {"name", "Private notes"},
      {"readOnly", true},
      {"capabilities", QJsonObject{{"read", true}, {"write", false}, {"trash", false}}}};

  void execute(ApiCommand p_command, ApiRequestContext p_context, Completion p_complete) override {
    if (stopped || !p_context.authorized() || p_command.kind != ApiCommandKind::ListNotebooks) {
      p_complete({{}, {503, "unavailable", "Listing unavailable"}});
      return;
    }
    if (error.status) {
      p_complete({{}, error});
      return;
    }
    QJsonArray items;
    for (const auto &book : {granted, other}) {
      if (p_context.principal.notebookIds.contains(book.value("id").toString())) {
        items.append(book);
      }
    }
    p_complete({{{"items", items}}});
  }
  void stop() override { stopped = true; }

private:
  bool stopped = false;
};

QString apiUrl(quint16 p_port) { return QStringLiteral("http://127.0.0.1:%1/api/v1").arg(p_port); }

} // namespace

class TestCliHttp : public QObject {
  Q_OBJECT
private:
  MemoryStore store;
  ApiAuth auth{store};
  Notebooks books;
  ApiServer server{books, auth};
  ApiIssuedToken reader;
  QString url;
  const QStringList client{"--auth", "client", "--backend", "http"};
  const QStringList json = client + QStringList{"--json"};
  const QStringList info = json + QStringList{"info"};
  const QStringList list = json + QStringList{"notebook", "list"};
  const QByteArray rpcInfo = R"({"version":1,"id":"req-1","method":"info","params":{}})";
  QJsonObject envelope;

  void run(const QStringList &p_args, int p_exit, const QString &p_url, const QString &p_token,
           QJsonObject *p_data = nullptr, QByteArray *p_text = nullptr,
           const QByteArray &p_input = {}) {
    envelope = {};
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("VNOTE_API_URL", p_url);
    if (p_token.isEmpty()) {
      env.remove("VNOTE_API_TOKEN");
    } else {
      env.insert("VNOTE_API_TOKEN", p_token);
    }
    QProcess cli;
    cli.setProcessEnvironment(env);
    QSignalSpy finished(&cli, &QProcess::finished);
    cli.start(QStringLiteral(VNOTE_CLI_PATH), p_args);
    const bool rpc = p_args.contains("rpc");
    if (rpc) {
      if (!p_input.isEmpty())
        QCOMPARE(cli.write(p_input), p_input.size());
      cli.closeWriteChannel();
    }
    // ApiServer dispatches to this thread. A blocking process wait would starve it.
    QVERIFY(!finished.isEmpty() || finished.wait(10000));
    QCOMPARE(cli.exitStatus(), QProcess::NormalExit);
    QCOMPARE(cli.exitCode(), p_exit);
    const auto out = cli.readAllStandardOutput();
    const auto err = cli.readAllStandardError();
    // Never include child output or credential values in QtTest diagnostics.
    const auto secret = p_token.section('.', -1).toUtf8();
    QVERIFY(secret.isEmpty() || (!out.contains(secret) && !err.contains(secret)));
    if (rpc) {
      QVERIFY(!out.contains("injected-secret") && !err.contains("injected-secret"));
      QVERIFY(out.size() <= 1048576 && out.endsWith("}\n") && out.count('\n') == 1);
    } else if (!p_args.contains("--json")) {
      if (p_exit == 0) {
        QVERIFY(!out.trimmed().isEmpty());
      } else {
        QVERIFY(out.isEmpty() && !err.trimmed().isEmpty());
      }
      if (p_text) {
        *p_text = out;
      }
      return;
    }
    envelope = QJsonDocument::fromJson(out).object();
    if (rpc)
      QVERIFY(envelope.contains("id"));
    QVERIFY(envelope.value("version").toInt() == 1);
    QVERIFY(envelope.value("ok") == QJsonValue(p_exit == 0));
    if (p_exit == 0) {
      QVERIFY(envelope.value("backend").toString() == "http");
      QVERIFY(envelope.value("data").isObject() && !envelope.contains("error"));
      if (p_data) {
        *p_data = envelope.value("data").toObject();
      }
    } else {
      const auto error = envelope.value("error").toObject();
      QVERIFY(!envelope.contains("data"));
      QVERIFY(!error.value("code").toString().isEmpty());
      QVERIFY(!error.value("message").toString().isEmpty());
    }
  }

  void rpc(const QByteArray &input, int code, const QString &token,
           const QStringList &args = {"rpc"}) {
    run(args, code, url, token, nullptr, nullptr, input);
    if (code == 2)
      QVERIFY(envelope.value("error").toObject().value("code") == "invalid_request");
    if (code == 3)
      QVERIFY(envelope.value("error").toObject().value("code") == "invalid_token");
  }

private slots:
  void initTestCase() {
    QString error;
    QCOMPARE(auth.issue({"reader", {"nb-a"}, {"notes:read"}, std::nullopt}, &reader, &error),
             ApiAuth::IssueResult::Issued);
    QTcpServer reserve;
    QVERIFY(reserve.listen(QHostAddress::LocalHost));
    HttpServerOptions options;
    options.port = reserve.serverPort();
    url = apiUrl(options.port);
    reserve.close();
    QVERIFY2(server.start(options, &error), qPrintable(error));
  }

  void helpAndVersionWithoutCredentials() {
    for (const auto *flag : {"--help", "-h", "--version", "-v"}) {
      QByteArray text;
      run({flag}, 0, "invalid", {}, nullptr, &text);
      if (QByteArray(flag).endsWith('h') || QByteArray(flag) == "--help") {
        QVERIFY(text.contains("--auth") && text.contains("notebook"));
        QVERIFY(text.contains("--to-notebook-id") && text.contains("--confirm") &&
                text.contains("noteStateVersion") && text.contains("notes:trash"));
      } else {
        QVERIFY(text.contains('.'));
      }
    }
  }

  void rpcDiscoveryAndAuthentication() {
    rpc(rpcInfo, 0, reader.secret);
    QCOMPARE(envelope.value("id"), QJsonValue("req-1"));
    QCOMPARE(envelope.value("data").toObject().value("instanceId").toString(), server.instanceId());
    rpc(R"({"params":{},"method":"info","\u0069d":9007199254740991,"version":1})", 0, reader.secret,
        {"--backend", "auto", "--json", "rpc", "--auth", "client", "--timeout", "300"});
    QCOMPARE(envelope.value("id").toInteger(-1), 9007199254740991LL);
    rpc(R"({"version":1,"id":0,"method":"notebook.list","params":{}})", 0, reader.secret,
        {"--auth", "client", "--timeout", "1", "rpc", "--backend", "http", "--json"});
    QCOMPARE(envelope.value("id"), QJsonValue(0));
    QVERIFY(envelope.value("data").toObject().value("items") ==
            QJsonValue(QJsonArray{books.granted}));
    rpc(rpcInfo, 3, {});
    QCOMPARE(envelope.value("id"), QJsonValue("req-1"));
    auto invalid = reader.secret;
    invalid.back() = invalid.back() == 'a' ? 'b' : 'a';
    rpc(rpcInfo, 3, invalid);
    QCOMPARE(envelope.value("id"), QJsonValue("req-1"));
    QCOMPARE(envelope.value("backend"), QJsonValue("http"));
  }

  void rpcRequiresOneBoundedObject() {
    const QByteArray longestId(128, 'A');
    auto request = QByteArray(" \r\n") + QByteArray(rpcInfo).replace("req-1", longestId);
    request.append(QByteArray(1048576 - request.size(), ' '));
    rpc(request, 0, reader.secret);
    QCOMPARE(envelope.value("id").toString().toLatin1(), longestId);
    request.append('\n');
    rpc(request, 8, reader.secret);
    QVERIFY(envelope.value("error").toObject().value("code") == "too_large");
    QVERIFY(envelope.value("id").isNull());
    for (const auto &bad : QList<QByteArray>{
             {}, "[]", "null", rpcInfo.chopped(1), rpcInfo + "\n" + rpcInfo, rpcInfo + '\0'}) {
      rpc(bad, 2, reader.secret);
      QVERIFY(envelope.value("id").isNull());
    }
  }

  void rpcUntrustedIds() {
    const QList<QByteArray> ids{"null",
                                "true",
                                "-1",
                                "-0",
                                "1.0",
                                "1e0",
                                "01",
                                "9007199254740992",
                                R"("")",
                                R"("a.b")",
                                R"("\u00e9")",
                                R"("a\n")",
                                '"' + QByteArray(129, 'x') + '"',
                                R"(1,"id":2)",
                                R"(1,"i\u0064":1)"};
    for (const auto &id : ids) {
      rpc(QByteArray(rpcInfo).replace("\"req-1\"", id), 2, reader.secret);
      QVERIFY(envelope.value("id").isNull());
    }
  }

  void rpcRejectsNonstandardJsonAndAmbiguousKeys() {
    const QByteArray search =
        R"({"version":1,"id":1,"method":"note.search","params":{"query":"X"}})";
    const QList<QByteArray> invalid{"a\nb",
                                    QByteArray("a\0b", 3),
                                    QByteArray::fromHex("c080"),
                                    QByteArray::fromHex("eda080"),
                                    R"(\q)",
                                    R"(\u12z4)",
                                    R"(\u0000)",
                                    R"(\ud800)",
                                    R"(\udc00)",
                                    R"(\ud800\u0041)",
                                    R"(a","query":"b)",
                                    R"(a","q\u0075ery":"b)"};
    for (const auto &value : invalid)
      rpc(QByteArray(search).replace("X", value), 2, reader.secret);
    for (
        const auto *input :
        {R"({"id":1,"method":"info","params":{}})", R"({"version":1,"method":"info","params":{}})",
         R"({"version":1,"id":1,"params":{}})", R"({"version":1,"id":1,"method":"info"})",
         R"({"version":2,"id":1,"method":"info","params":{}})",
         R"({"version":"1","id":1,"method":"info","params":{}})",
         R"({"version":1.0,"id":1,"method":"info","params":{}})",
         R"({"version":1,"id":1,"method":false,"params":{}})",
         R"({"version":1,"id":1,"method":"info","params":[]})",
         R"({"version":1,"id":1,"method":"info","params":{},"pa\u0072ams":{}})",
         R"({"version":1,"id":1,"method":"note.list","params":{"notebookId":"nb-a","limit":1e0}})"})
      rpc(input, 2, reader.secret);
  }

  void rpcRejectsAuthorityAndEndpointOverrides() {
    QTcpServer trap;
    QVERIFY(trap.listen(QHostAddress::LocalHost));
    const auto endpoint = apiUrl(trap.serverPort());
    QSignalSpy contacts(&trap, &QTcpServer::newConnection);
    const QList<QStringList> invalidArgs{{"--auth", "owner", "rpc"},
                                         {"rpc", "--auth", "owner"},
                                         {"rpc", "--backend", "ipc"},
                                         {"rpc", "--verbose"},
                                         {"rpc", "--help"},
                                         {"--version", "rpc"},
                                         {"rpc", "--quiet"},
                                         {"rpc", "--input", "body.json"},
                                         {"rpc", "--token", "injected-secret"},
                                         {"rpc", "--url", endpoint},
                                         {"rpc", "--timeout", "0"},
                                         {"--timeout", "301", "rpc"},
                                         {"rpc", "note", "trash"}};
    for (const auto &args : invalidArgs)
      run(args, 2, url, reader.secret, nullptr, nullptr, rpcInfo);
    run({"rpc", "--backend", "local"}, 2, url, reader.secret, nullptr, nullptr, rpcInfo);
    const QJsonObject overrides{{"auth", "owner"},
                                {"backend", "local"},
                                {"url", endpoint},
                                {"endpoint", endpoint},
                                {"token", "injected-secret"},
                                {"argv", QJsonArray{"--auth", "owner"}},
                                {"flags", "--auth owner"}};
    const auto discovery = QJsonDocument::fromJson(rpcInfo).object();
    for (auto it = overrides.begin(); it != overrides.end(); ++it) {
      auto request = discovery;
      request.insert(it.key(), it.value());
      rpc(QJsonDocument(request).toJson(QJsonDocument::Compact), 2, reader.secret);
      request = discovery;
      request.insert("params", QJsonObject{{it.key(), it.value()}});
      rpc(QJsonDocument(request).toJson(QJsonDocument::Compact), 2, reader.secret);
    }
    rpc(R"({"version":1,"id":1,"method":"info","params":{"token":"injected-secret"}})", 2, {});
    QVERIFY(contacts.isEmpty());
  }

  void invalidArguments() {
    run({"--json", "--auth", "client", "--backend", "ipc", "info"}, 2, url, reader.secret);
    run(json + QStringList{"notebook"}, 2, url, reader.secret);
    run(json + QStringList{"info", "extra"}, 2, url, reader.secret);
    run(json + QStringList{"--token", "unused", "info"}, 2, url, reader.secret);
    run({"--json", "--auth", "owner", "--backend", "local", "info"}, 2, url, reader.secret);
    run({"--json", "--auth", "client", "--backend", "local", "info"}, 2, url, reader.secret);
    run(json + QStringList{"--auth", "owner", "info"}, 2, url, reader.secret);
    run({"--auth", "client", "--backend", "--json", "info"}, 2, url, reader.secret);
    for (const auto *value : {"0", "301", "1.5"}) {
      run(json + QStringList{"--timeout", value, "info"}, 2, url, reader.secret);
    }
  }

  void restrictedManagementNeverConnects() {
    QTcpServer peer;
    QVERIFY(peer.listen(QHostAddress::LocalHost));
    const auto endpoint = apiUrl(peer.serverPort());
    QSignalSpy contacts(&peer, &QTcpServer::newConnection);
    const QList<QStringList> commands{
        {"notebook", "create", "New", "--name", "Work"},
        {"notebook", "open", "Existing", "--type", "raw"},
        {"notebook", "close", "--notebook-id", "nb-a", "--confirm"},
        {"folder", "create", "-n", "Work", "Leaf", "--parent-id", "parent"},
        {"folder", "rename", "-n", "Work", "Folder", "--name", "Next", "--if-match", "metadata-1"},
        {"folder", "move", "-n", "Work", "Folder", "--to", ".", "--if-match", "metadata-2"},
        {"note", "move", "--notebook-id", "nb-a", "--id", "note-1", "--to-notebook-id", "nb-b",
         "--to-id", "folder-1", "--if-match", "metadata-3"},
        {"tag", "list", "-n", "Work"},
        {"tag", "create", "-n", "Work", "--tag", "Tasks"},
        {"tag", "add", "-n", "Work", "Note.md", "--tag", "Tasks"},
        {"tag", "remove", "-n", "Work", "--id", "note-1", "--tag", "Tasks"},
        {"tag", "delete", "-n", "Work", "--tag", "Tasks", "--confirm"}};
    for (const auto &command : commands) {
      run(json + QStringList{"--timeout", "1"} + command, 4, endpoint, reader.secret);
    }
    // A configured endpoint restricts authority even with no auth option or token.
    run({"--json", "tag", "list", "-n", "Work"}, 4, endpoint, {});
    QVERIFY(contacts.isEmpty());
  }

  void lostDeleteReplyIsNeverReplayed() {
    QJsonObject metadata;
    run(info, 0, url, reader.secret, &metadata);
    const auto discovery = QJsonDocument(metadata).toJson(QJsonDocument::Compact);
    int deletions = 0;
    QTcpServer peer;
    QVERIFY(peer.listen(QHostAddress::LocalHost));
    connect(&peer, &QTcpServer::newConnection, &peer, [&] {
      auto *socket = peer.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
        const auto bytes = socket->peek(socket->bytesAvailable());
        const auto split = bytes.indexOf("\r\n\r\n");
        if (split < 0) {
          return;
        }
        socket->read(split + 4);
        if (bytes.startsWith("GET /api/v1/info ")) {
          // Keep the discovery socket reusable to exercise connection-level retries.
          socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                        QByteArray::number(discovery.size()) + "\r\n\r\n" + discovery);
          return;
        }
        ++deletions;
        socket->disconnectFromHost();
        QVERIFY(bytes.startsWith("DELETE /api/v1/notebooks/nb-a/notes/note-1 "));
        QCOMPARE(bytes.size(), split + 4);
        const auto headers = bytes.toLower();
        QVERIFY(headers.contains("\r\nif-match: \"state-1\"\r\n"));
        QVERIFY(!headers.contains("\r\ntransfer-encoding:"));
        QVERIFY(!headers.contains("\r\ncontent-length:") ||
                headers.contains("\r\ncontent-length: 0\r\n"));
      });
    });
    run(json + QStringList{"--timeout", "2", "note", "trash", "--notebook-id", "nb-a", "--id",
                           "note-1", "--if-match", "state-1"},
        10, apiUrl(peer.serverPort()), reader.secret);
    QCOMPARE(deletions, 1);
  }

  void onlyExplicitLoopbackApiUrls() {
    for (const auto *invalid :
         {"http://localhost:18765/api/v1", "http://127.0.0.2:18765/api/v1",
          "http://127.0.0.1/api/v1", "https://127.0.0.1:18765/api/v1", "http://127.0.0.1:0/api/v1",
          "http://127.0.0.1:65536/api/v1", "http://user@127.0.0.1:18765/api/v1",
          "http://127.0.0.1:18765/", "http://127.0.0.1:18765/api/v1?key=x",
          "http://[::]:18765/api/v1"}) {
      run(info, 2, invalid, reader.secret);
    }
  }

  void infoAndGrantedNotebooks() {
    QJsonObject data;
    run({"--json", "info"}, 0, url, reader.secret, &data);
    QCOMPARE(data.value("instanceId").toString(), server.instanceId());
    run({"--json", "--backend", "auto", "info"}, 0, url, reader.secret, &data);
    QCOMPARE(data.value("instanceId").toString(), server.instanceId());
    run(info, 0, url, reader.secret, &data);
    QVERIFY(data.value("apiVersion").toString() == "1");
    QVERIFY(data.value("instanceId").toString() == server.instanceId());
    QVERIFY(data.value("limits").isObject() && data.value("capabilities").isArray());
    QByteArray summary;
    run(client + QStringList{"info"}, 0, url, reader.secret, nullptr, &summary);
    QVERIFY(summary.contains(server.instanceId().toUtf8()) && summary.contains("savedContent"));
    run(list, 0, url, reader.secret, &data);
    QVERIFY(data.value("items") == QJsonValue(QJsonArray{books.granted}));
    QByteArray text;
    run(client + QStringList{"notebook", "list"}, 0, url, reader.secret, nullptr, &text);
    QVERIFY(text.contains("Field notes") && text.contains("nb-a"));
    QVERIFY(!text.contains("Private notes") && !text.contains("nb-b"));
    QVERIFY(!QJsonDocument::fromJson(text).isObject());
  }

  void deniedRevokedAndInvalidCredentials() {
    ApiIssuedToken writer;
    QString error;
    QCOMPARE(auth.issue({"writer", {"nb-a"}, {"notes:write"}, std::nullopt}, &writer, &error),
             ApiAuth::IssueResult::Issued);
    run(list, 4, url, writer.secret);
    QVERIFY(auth.revoke(writer.id, &error));
    run(info, 3, url, writer.secret);
    ApiIssuedToken expired;
    QCOMPARE(auth.issue({"expired", {"nb-a"}, {"notes:read"}, std::nullopt}, &expired, &error),
             ApiAuth::IssueResult::Issued);
    store.expire(expired.id);
    QVERIFY(auth.load(&error));
    run(info, 3, url, expired.secret);
    auto invalid = reader.secret;
    invalid.back() = invalid.back() == 'a' ? 'b' : 'a';
    run(info, 3, url, invalid);
    run(info, 3, url, {});
    run(client + QStringList{"info"}, 3, url, invalid);
  }

  void backendProblems() {
    books.error = {503, "deadline_exceeded", "Backend deadline exceeded"};
    run(list, 9, url, reader.secret);
    books.error = {503, "unavailable", "Backend unavailable"};
    run(list, 7, url, reader.secret);
    books.error = {409, "conflict", "Notebook busy"};
    run(list, 6, url, reader.secret);
    books.error = {412, "precondition_failed", "Snapshot changed"};
    run(list, 6, url, reader.secret);
    books.error = {};
  }

  void unreachable() {
    // Closed ports can silently drop SYNs. Fail the transport before any HTTP response.
    QTcpServer peer;
    QVERIFY(peer.listen(QHostAddress::LocalHost));
    QSignalSpy contacts(&peer, &QTcpServer::newConnection);
    connect(&peer, &QTcpServer::newConnection, &peer,
            [&] { peer.nextPendingConnection()->abort(); });
    run(info, 7, apiUrl(peer.serverPort()), reader.secret);
    QVERIFY(!contacts.isEmpty());
  }

  void untrustedResponses() {
    // Use real /info data so the oversized body would otherwise be valid.
    QJsonObject metadata;
    run(info, 0, url, reader.secret, &metadata);
    const auto valid = QJsonDocument(metadata).toJson(QJsonDocument::Compact);
    QTcpServer peer;
    QVERIFY(peer.listen(QHostAddress::LocalHost));
    const auto endpoint = apiUrl(peer.serverPort());
    QByteArray response;
    QList<QByteArray> paths;
    connect(&peer, &QTcpServer::newConnection, &peer, [&] {
      auto *socket = peer.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
        if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n")) {
          return;
        }
        paths.append(socket->readLine().split(' ').value(1));
        socket->readAll();
        if (paths.last() == "/api/v1/notebooks") {
          socket->write(
              "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/json\r\n\r\n"
              "{\"items\":[{\"name\":\"No stable identity\"}]}");
          socket->disconnectFromHost();
          return;
        }
        if (!response.isEmpty()) {
          socket->write(response);
          socket->disconnectFromHost();
        }
      });
    });
    const auto ok = [](const QByteArray &body) {
      return "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: "
             "application/json\r\nContent-Length: " +
             QByteArray::number(body.size()) + "\r\n\r\n" + body;
    };
    response = ok("not json " + reader.secret.toLatin1());
    run(info, 1, endpoint, reader.secret);
    response = ok(R"({"apiVersion":"1"})");
    run(info, 1, endpoint, reader.secret);
    response = ok(valid + QByteArray(1024 * 1024, ' '));
    run(info, 1, endpoint, reader.secret);
    response = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n" +
               valid + QByteArray(1024 * 1024, ' ');
    run(info, 1, endpoint, reader.secret);
    response = ok(valid);
    run(list, 1, endpoint, reader.secret);

    paths.clear();
    metadata.insert("apiVersion", "2");
    response = ok(QJsonDocument(metadata).toJson(QJsonDocument::Compact));
    run(list, 8, endpoint, reader.secret);
    QVERIFY(paths == QList<QByteArray>{"/api/v1/info"});

    paths.clear();
    response = "HTTP/1.1 302 Found\r\nLocation: /redirected\r\nContent-Length: 0\r\nConnection: "
               "close\r\n\r\n";
    run(info, 1, endpoint, reader.secret);
    QVERIFY(paths == QList<QByteArray>{"/api/v1/info"});

    paths.clear();
    response.clear();
    run(json + QStringList{"--timeout", "1", "info"}, 9, endpoint, reader.secret);
    QVERIFY(paths == QList<QByteArray>{"/api/v1/info"});
  }
};

QTEST_GUILESS_MAIN(TestCliHttp)
#include "test_cli_http.moc"
