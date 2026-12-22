#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTcpServer>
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

private:
  QJsonArray records;
};

// ApiServer handles discovery, routing, query decoding and authorization. Only the
// notebook responses are scripted, so snapshots can change deterministically between pages.
class NotebookBackend : public IApiBackend {
public:
  QJsonArray books;
  QList<ApiResult> replies;
  QList<ApiCommand> requests;

  void execute(ApiCommand p_command, ApiRequestContext p_context, Completion p_complete) override {
    if (stopped || !p_context.authorized()) {
      p_complete({{}, {503, "unavailable", "Backend unavailable"}});
    } else if (p_command.kind == ApiCommandKind::ListNotebooks) {
      p_complete({{{"items", books}}});
    } else {
      requests.append(std::move(p_command));
      if (replies.isEmpty()) {
        p_complete({{}, {500, "unexpected_request", "Unexpected request"}});
      } else {
        p_complete(replies.takeFirst());
      }
    }
  }
  void stop() override { stopped = true; }

private:
  bool stopped = false;
};

QJsonObject node(const QString &p_id, const QString &p_path, bool p_folder = false) {
  const bool stable = !p_id.isEmpty();
  const bool readable = stable && !p_folder;
  QJsonObject item{{"notebookId", "nb-a"},
                   {"id", stable ? QJsonValue(p_id) : QJsonValue(QJsonValue::Null)},
                   {"name", p_path.section('/', -1)},
                   {"path", p_path},
                   {"type", p_folder ? "folder"
                            : stable ? "Markdown"
                                     : "file"},
                   {"readOnly", false},
                   {"contentReadable", readable},
                   {"capabilities", QJsonObject{{"stableId", stable},
                                                {"readContent", readable},
                                                {"writeContent", readable},
                                                {"rename", readable},
                                                {"trash", false}}}};
  if (stable) {
    item.insert("metadataVersion", "metadata-" + p_id);
  }
  return item;
}

QJsonObject listing(const QJsonArray &p_items, QJsonValue p_next = QJsonValue::Null) {
  return {{"items", p_items}, {"nextCursor", p_next}};
}

QJsonObject content(const QString &p_text, int p_offset, int p_total,
                    QJsonValue p_next = QJsonValue::Null, bool p_live = false) {
  QJsonObject page{{"notebookId", "nb-a"},
                   {"id", "note-1"},
                   {"view", p_live ? "live" : "saved"},
                   {"text", p_text},
                   {"encoding", "UTF-8"},
                   {"lineEnding", "CRLF"},
                   {"dirty", p_live},
                   {"contentVersion", p_live ? "live-abc" : "saved-abc"},
                   {"offset", p_offset},
                   {"returnedBytes", p_text.toUtf8().size()},
                   {"totalBytes", p_total},
                   {"nextCursor", p_next}};
  if (!p_live) {
    page.insert("noteStateVersion", "state-abc");
  }
  return page;
}

} // namespace

class TestCliCommands : public QObject {
  Q_OBJECT
private:
  MemoryStore store;
  ApiAuth auth{store};
  NotebookBackend backend;
  ApiServer server{backend, auth};
  ApiIssuedToken reader, liveReader, recycler;
  QString url;
  QJsonObject data;
  QByteArray out, err;
  const QJsonObject book{
      {"id", "nb-a"},
      {"name", "Field notes"},
      {"readOnly", false},
      {"capabilities", QJsonObject{{"read", true}, {"write", true}, {"trash", false}}}};
  const QJsonObject folder = node("dir", "Programming", true);
  const QJsonObject nested = node("qt", "Programming/Qt", true);
  const QJsonObject note = node("note-1", "Programming/Qt/Signals.md");
  const QStringList read{"note", "read", "--notebook-id", "nb-a", "--id", "note-1"};
  const QString cursor = "snapshot+page&position=2/#";
  const QString first = QStringLiteral("\u6c34\r\n");
  const QString last = QStringLiteral("\U0001D11E!");
  // Both chunks are five UTF-8 bytes, but neither occupies five UTF-16 units.
  const QJsonObject start = content(first, 0, 10, cursor);
  const QJsonObject end = content(last, 5, 10);

  void run(const QStringList &p_args, int p_exit, QList<ApiResult> p_replies = {},
           bool p_plain = false, const ApiIssuedToken *p_token = nullptr) {
    QStringList args{"--auth", "client", "--backend", "http"};
    if (!p_plain) {
      args.append("--json");
    }
    invoke(args + p_args, p_exit, std::move(p_replies), p_plain, p_token);
  }

  void invoke(const QStringList &p_args, int p_exit, QList<ApiResult> p_replies = {},
              bool p_plain = false, const ApiIssuedToken *p_token = nullptr,
              const QByteArray &p_input = {}) {
    backend.requests.clear();
    backend.replies = std::move(p_replies);
    const auto expected = backend.replies.size();
    data = {};
    const auto &token = p_token ? *p_token : reader;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("VNOTE_API_URL", url);
    env.insert("VNOTE_API_TOKEN", token.secret);
    QProcess cli;
    cli.setProcessEnvironment(env);
    QSignalSpy finished(&cli, &QProcess::finished);
    cli.start(QStringLiteral(VNOTE_CLI_PATH), p_args);
    if (!p_input.isEmpty()) {
      QCOMPARE(cli.write(p_input), p_input.size());
      cli.closeWriteChannel();
    }
    QVERIFY(!finished.isEmpty() || finished.wait(10000));
    QCOMPARE(cli.exitStatus(), QProcess::NormalExit);
    QCOMPARE(cli.exitCode(), p_exit);
    QCOMPARE(backend.requests.size(), expected);
    out = cli.readAllStandardOutput();
    err = cli.readAllStandardError();
    const auto secret = token.secret.section('.', -1).toUtf8();
    QVERIFY(!out.contains(secret) && !err.contains(secret));
    if (p_plain) {
      if (p_exit != 0) {
        QVERIFY(out.isEmpty() && !err.trimmed().isEmpty());
      }
      return;
    }
    const auto result = QJsonDocument::fromJson(out).object();
    QVERIFY(result.value("version").toInt() == 1);
    QVERIFY(result.value("ok") == QJsonValue(p_exit == 0));
    if (!p_input.isEmpty()) {
      QVERIFY(out.size() <= 1048576 && out.endsWith("}\n"));
      if (p_exit == 2) {
        QVERIFY(result.value("error").toObject().value("code") == "invalid_request");
      } else {
        QCOMPARE(result.value("id"), QJsonValue(17));
        QCOMPARE(result.value("backend"), QJsonValue("http"));
      }
    }
    if (p_exit == 0) {
      QVERIFY(result.value("backend").toString() == "http");
      QVERIFY(result.value("data").isObject() && !result.contains("error"));
      data = result.value("data").toObject();
    } else {
      QVERIFY(!result.contains("data"));
      const auto error = result.value("error").toObject();
      QVERIFY(!error.value("code").toString().isEmpty());
      QVERIFY(!error.value("message").toString().isEmpty());
    }
  }

  void rpc(const QString &method, const QJsonObject &params, int code,
           QList<ApiResult> replies = {}, const ApiIssuedToken *token = nullptr) {
    const QJsonObject request{{"version", 1}, {"id", 17}, {"method", method}, {"params", params}};
    invoke({"rpc"}, code, std::move(replies), false, token,
           QJsonDocument(request).toJson(QJsonDocument::Compact));
  }

private slots:
  void initTestCase() {
    QString error;
    QCOMPARE(
        auth.issue({"reader", {"nb-a", "nb-b"}, {"notes:read"}, std::nullopt}, &reader, &error),
        ApiAuth::IssueResult::Issued);
    QCOMPARE(auth.issue({"live", {"nb-a"}, {"notes:read", "notes:read-live"}, std::nullopt},
                        &liveReader, &error),
             ApiAuth::IssueResult::Issued);
    QCOMPARE(auth.issue({"recycler", {"nb-a"}, {"notes:read", "notes:trash"}, std::nullopt},
                        &recycler, &error),
             ApiAuth::IssueResult::Issued);
    QTcpServer reserve;
    QVERIFY(reserve.listen(QHostAddress::LocalHost));
    HttpServerOptions options;
    options.port = reserve.serverPort();
    url = QStringLiteral("http://127.0.0.1:%1/api/v1").arg(options.port);
    reserve.close();
    QVERIFY2(server.start(options, &error), qPrintable(error));
  }

  void init() { backend.books = {book}; }

  void rpcMetadataAndOnePageListings() {
    rpc("doctor", {}, 0);
    QCOMPARE(data.value("visibleNotebookCount"), QJsonValue(1));
    QCOMPARE(data.value("instanceId").toString(), server.instanceId());
    const QJsonObject scope{{"notebookId", "nb-a"}};
    rpc("notebook.info", scope, 0);
    QCOMPARE(data, book);
    rpc("folder.list", scope, 0, {{listing({folder}, cursor)}});
    QCOMPARE(data, listing({folder}, cursor));
    QCOMPARE(backend.requests.value(0).limit, 200);
    rpc("note.list",
        {{"notebookId", "nb-a"}, {"parentId", "dir"}, {"limit", 1}, {"cursor", cursor}}, 0,
        {{listing({nested}, "more")}});
    QCOMPARE(data, listing({}, "more"));
    const auto page = backend.requests.value(0);
    QCOMPARE(page.parentId, "dir");
    QCOMPARE(page.cursor, cursor);
    QCOMPARE(page.limit, 1);
    rpc("note.info", {{"notebookId", "nb-a"}, {"noteId", "note-1"}}, 0, {{note}});
    QCOMPARE(data, note);
    QCOMPARE(backend.requests.value(0).kind, ApiCommandKind::ReadNote);
    QCOMPARE(backend.requests.value(0).nodeId, "note-1");
  }

  void rpcContentContinuationAndLiveGrants() {
    QJsonObject params{{"notebookId", "nb-a"}, {"noteId", "note-1"}};
    rpc("note.read", params, 0, {{start}});
    QCOMPARE(data, start);
    QCOMPARE(backend.requests.value(0).limit, 65536);
    QCOMPARE(backend.requests.value(0).view, ApiContentView::Saved);
    params.insert("view", "live");
    rpc("note.read", params, 4);
    const auto live = content(first, 0, 5, QJsonValue::Null, true);
    rpc("note.read", params, 0, {{live}}, &liveReader);
    QCOMPARE(data, live);
    QCOMPARE(backend.requests.value(0).view, ApiContentView::Live);
    params.insert("view", "saved");
    params.insert("cursor", cursor);
    params.insert("offset", 5);
    params.insert("limit", 131072);
    rpc("note.read", params, 0, {{end}});
    QCOMPARE(data, end);
    const auto continuation = backend.requests.value(0);
    QCOMPARE(continuation.offset, 5);
    QCOMPARE(continuation.cursor, cursor);
    QCOMPARE(continuation.limit, 131072);
    rpc("note.read", params, 6, {{{}, {412, "precondition_failed", "Snapshot changed"}}});
    QVERIFY(!out.contains(last.toUtf8()));
  }

  void rpcLiteralSearchAndUtf16Limit() {
    const QJsonObject empty{{"items", QJsonArray{}}, {"truncated", false}};
    const QString flags = "--auth owner --backend local --input secret.txt";
    rpc("note.search", {{"query", flags}, {"notebookId", "nb-a"}, {"names", true}, {"limit", 1}}, 0,
        {{empty}});
    const auto names = backend.requests.value(0);
    QCOMPARE(names.query, flags);
    QCOMPARE(names.notebookIds, QStringList{"nb-a"});
    QCOMPARE(names.limit, 1);
    QVERIFY(!names.searchContent);
    const auto query = QString(1022, 'a') + QStringLiteral("\U0001D11E");
    rpc("note.search", {{"query", query}, {"names", false}, {"limit", 50}}, 0, {{empty}});
    QCOMPARE(backend.requests.value(0).query, query);
    QVERIFY(backend.requests.value(0).searchContent);
    rpc("note.search", {{"query", query + 'x'}}, 2);
    invoke({"rpc"}, 0, {{empty}}, false, nullptr,
           R"({"version":1,"id":17,"method":"note.search","params":{"query":"\ud834\udd1e"}})");
    QCOMPARE(backend.requests.value(0).query, QStringLiteral("\U0001D11E"));
  }

  void rpcRejectsInvalidMethodsAndParameters() {
    for (const auto *method : {"notebook.open", "folder.create", "note.move", "note.trash",
                               "tag.list", "--auth owner", "rpc", "search"})
      rpc(method, {}, 2);
    rpc("notebook.info", {{"notebook", "Field notes"}}, 2);
    rpc("note.info", {{"notebookId", "nb-a"}, {"path", "Signals.md"}}, 2);
    rpc("note.info", {{"notebookId", "nb-a"}, {"noteId", "../Signals.md"}}, 2);
    rpc("folder.list", {{"notebookId", "nb-a"}, {"parentId", "a/b"}}, 2);
    rpc("folder.list", {{"notebookId", "nb-a"}, {"limit", 201}}, 2);
    rpc("note.list", {{"notebookId", 42}}, 2);
    rpc("note.list", {{"notebookId", "nb-a"}, {"cursor", false}}, 2);
    rpc("note.search", {{"query", ""}}, 2);
    rpc("note.search", {{"query", QJsonObject{{"text", "needle"}}}}, 2);
    rpc("note.search", {{"query", "needle"}, {"names", "true"}}, 2);
    rpc("note.search", {{"query", "needle"}, {"limit", 51}}, 2);
    const QList<QJsonObject> invalidPages{{{"limit", "5"}},
                                          {{"limit", 0}},
                                          {{"limit", 131073}},
                                          {{"view", "disk"}},
                                          {{"cursor", cursor}},
                                          {{"offset", 5}},
                                          {{"cursor", cursor}, {"offset", 0}},
                                          {{"cursor", cursor}, {"offset", 16777217}},
                                          {{"path", "Signals.md"}}};
    for (auto page : invalidPages) {
      page.insert("notebookId", "nb-a");
      page.insert("noteId", "note-1");
      rpc("note.read", page, 2);
    }
  }

  void rpcOutputLimitIncludesEnvelopeAndLf() {
    rpc("notebook.list", {}, 0);
    // Grow an ASCII name by exactly the remaining wire bytes. The HTTP body alone
    // still fits on both sides of this boundary.
    auto large = book;
    auto name = book.value("name").toString() + QString(1048576 - out.size(), 'x');
    large.insert("name", name);
    backend.books = {large};
    rpc("notebook.list", {}, 0);
    QCOMPARE(out.size(), 1048576);
    large.insert("name", name + 'x');
    backend.books = {large};
    rpc("notebook.list", {}, 8);
    QVERIFY(QJsonDocument::fromJson(out).object().value("error").toObject().value("code") ==
            "too_large");
    QVERIFY(!out.contains("Field notes"));
    large.insert("name", reader.secret);
    backend.books = {large};
    rpc("notebook.list", {}, 1);
  }

  void doctorAndNotebookSelection() {
    run({"doctor"}, 0);
    const QJsonObject report{
        {"apiVersion", "1"}, {"instanceId", server.instanceId()}, {"visibleNotebookCount", 1}};
    QVERIFY(data == report);
    run({"doctor"}, 0, {}, true);
    QVERIFY(out.contains("visible granted notebooks: 1"));
    run({"notebook", "info", "--notebook", "Field notes"}, 0);
    QVERIFY(data == book);
    auto other = book;
    other.insert("id", "nb-b");
    backend.books.append(other);
    run({"notebook", "info", "-n", "Field notes"}, 6);
    run({"notebook", "info", "--notebook-id", "nb-b"}, 0);
    QVERIFY(data == other);
    run({"notebook", "info", "-n", "field notes"}, 5);
    backend.books = {};
    run({"doctor"}, 0);
    QVERIFY(data.value("visibleNotebookCount") == QJsonValue(0));
    run({"notebook", "info", "--notebook-id", "nb-a"}, 5);
  }

  void invalidSelectorsAndPages() {
    run({"note", "list"}, 2);
    run({"note", "info", "-n", "Field notes"}, 2);
    run(read + QStringList{"-n", "Field notes"}, 2);
    run(read + QStringList{"Signals.md"}, 2);
    run({"note", "info", "--notebook-id", "nb-a", "--id", "bad/id"}, 2);
    run({"folder", "list", "--notebook-id", "a?b"}, 2);
    run({"search", "empty", "--live"}, 2);
    run({"search", QString(1025, 'x')}, 2);
    run({"search", ""}, 2);
    for (const auto *path : {"../out.md", "a/../b", "a/./b", "/root", "C:/root", "a\\b", "a//b"}) {
      run({"note", "read", "-n", "Field notes", path}, 2);
    }
    run(read + QStringList{"--limit", "5"}, 2, {}, true);
    run(read + QStringList{"--limit", "131073"}, 2);
    run(read + QStringList{"--limit", "5", "--offset", "5"}, 2);
    run(read + QStringList{"--limit", "5", "--cursor", cursor}, 2);
    run({"folder", "list", "--notebook-id", "nb-a", "--limit", "201"}, 2);
    run({"search", "needle", "--limit", "0"}, 2);
    run({"search", "needle", "--limit", "51"}, 2);
  }

  void invalidManagementOptions() {
    run({"notebook", "create", "Work"}, 2);
    run({"notebook", "create", "--name", "Work"}, 2);
    run({"notebook", "open", "Work", "--type", "unknown"}, 2);
    run({"notebook", "open", "Work", "--name", "Other"}, 2);
    run({"notebook", "open", "Work", "-n", "Work"}, 2);
    run({"notebook", "close", "-n", "Work"}, 2);
    run({"notebook", "close", "-n", "Work", "--confirm", "--confirm"}, 2);
    run({"folder", "create", "-n", "Work", "Parent/Leaf", "--parent-id", "dir"}, 2);
    run({"folder", "create", "-n", "Work", "Leaf", "--id", "dir"}, 2);
    run({"folder", "rename", "-n", "Work", "Folder", "--name", "New"}, 2);
    run({"folder", "rename", "-n", "Work", "Folder", "--name", "New/Leaf", "--if-match", "v"}, 2);
    run({"folder", "move", "-n", "Work", "Folder", "--to", "."}, 2);
    const QStringList move{"note", "move", "-n", "Work", "Notes.md", "--if-match", "metadata-1"};
    run(move, 2);
    run(move + QStringList{"--to", "A", "--to-id", "dir"}, 2);
    run(move + QStringList{"--to", "../A"}, 2);
    run(move + QStringList{"--to", ".", "--to-notebook-id", "bad/id"}, 2);
    run(move + QStringList{"--to-id", "dir", "--id", "note-1"}, 2);
    run({"tag", "list", "-n", "Work", "--tag", "private"}, 2);
    run({"tag", "create", "-n", "Work", "--tag", "one", "--tag", "two"}, 2);
    run({"tag", "add", "-n", "Work", "--tag", "private"}, 2);
    run({"tag", "remove", "-n", "Work", "Note.md"}, 2);
    run({"tag", "delete", "-n", "Work", "--tag", "private"}, 2);
    run({"tag", "delete", "-n", "Work", "Note.md", "--tag", "private", "--confirm"}, 2);
    run({"note", "read", "-n", "Work", "Note.md", "--to", "."}, 2);
    const QStringList trash{"note", "trash", "--notebook-id", "nb-a", "--id", "note-1"};
    run(trash, 2);
    run(trash + QStringList{"--if-match", "*"}, 2);
    run(trash + QStringList{"--if-match", "state-1", "--stdin"}, 2);
    run(trash + QStringList{"--if-match", "state-1", "--confirm"}, 2);
  }

  void conditionalTrashRequiresItsOwnGrant() {
    const QStringList direct{"note", "trash",  "--notebook-id", "nb-a",
                             "--id", "note-1", "--if-match",    "state-abc"};
    run(direct, 4);
    run(direct, 6, {{{}, {412, "precondition_failed", "Stale note"}}}, false, &recycler);
    run(direct, 8, {{{}, {422, "unsupported_trash", "No recycle bin"}}}, false, &recycler);
    const auto error = QJsonDocument::fromJson(out).object().value("error").toObject();
    QCOMPARE(error.value("code").toString(), "unsupported_trash");
    QCOMPARE(error.value("operation").toObject().value("committed"), QJsonValue(false));

    const ApiResult recycled{{{"notebookId", "nb-a"}, {"id", "note-1"}}, {}, true, true};
    run({"note", "trash", "-n", "Field notes", "Programming/Qt/Signals.md", "--if-match",
         "state-abc"},
        0,
        {{listing({node("other", "Other.md")}, cursor)},
         {listing({folder})},
         {listing({nested})},
         {listing({note})},
         recycled},
        false, &recycler);
    QCOMPARE(data.value("resource").toObject(), recycled.data);
    QCOMPARE(data.value("saved"), QJsonValue(true));
    const auto command = backend.requests.value(4);
    QCOMPARE(command.kind, ApiCommandKind::TrashNote);
    QCOMPARE(command.notebookId, "nb-a");
    QCOMPARE(command.nodeId, "note-1");
    QCOMPARE(command.expectedVersion, "state-abc");
  }

  void nestedLookupAndMetadata() {
    const auto unrelated = node({}, "unindexed.md");
    const QStringList args{"note", "info", "-n", "Field notes", "Programming/Qt/Signals.md"};
    run(args, 0,
        {{listing({unrelated}, cursor)},
         {listing({folder})},
         {listing({nested})},
         {listing({note})},
         {note}});
    QVERIFY(data == note);
    const auto &calls = backend.requests;
    QCOMPARE(calls.value(0).kind, ApiCommandKind::ListNodes);
    QVERIFY(calls.value(0).parentId.isEmpty());
    QCOMPARE(calls.value(1).cursor, cursor);
    QCOMPARE(calls.value(2).parentId, "dir");
    QVERIFY(calls.value(2).cursor.isEmpty());
    QCOMPARE(calls.value(3).parentId, "qt");
    QCOMPARE(calls.value(4).kind, ApiCommandKind::ReadNote);
    QCOMPARE(calls.value(4).notebookId, "nb-a");
    QCOMPARE(calls.value(4).nodeId, "note-1");
    auto incomplete = note;
    incomplete.remove("metadataVersion");
    run({"note", "info", "--notebook-id", "nb-a", "--id", "note-1"}, 1, {{incomplete}});
  }

  void pathMustHaveOneStableMatch() {
    const QStringList args{"note", "read", "--notebook-id", "nb-a", "Draft.md"};
    const auto unstable = node({}, "Draft.md");
    const auto stable = node("one", "Draft.md");
    run(args, 5, {{listing({node("other", "draft.md")})}});
    run(args, 8, {{listing({unstable})}});
    run(args, 6, {{listing({unstable}, cursor)}, {listing({stable})}});
    run(args, 6, {{listing({stable}, cursor)}, {listing({node("two", "Draft.md")})}});
  }

  void directChildrenAndFilteredPages() {
    const auto loose = node({}, "loose.txt");
    const auto rootNote = node("root", "Root.md");
    run({"folder", "list", "-n", "Field notes"}, 0,
        {{listing({loose, folder}, cursor)}, {listing({rootNote})}});
    QVERIFY(data == listing({loose, folder, rootNote}));
    QCOMPARE(backend.requests.value(1).cursor, cursor);
    run({"note", "list", "--notebook-id", "nb-a"}, 0,
        {{listing({folder}, cursor)}, {listing({loose, rootNote})}});
    QVERIFY(data == listing({loose, rootNote}));
    run({"folder", "list", "Programming", "-n", "Field notes"}, 0,
        {{listing({folder})}, {listing({nested})}});
    QVERIFY(data == listing({nested}));
    QCOMPARE(backend.requests.value(1).parentId, "dir");
    const QStringList args{"note", "list", "--notebook-id", "nb-a", "--id", "dir", "--limit", "1"};
    run(args, 0, {{listing({nested}, cursor)}});
    QVERIFY(data == listing({}, cursor));
    QCOMPARE(backend.requests.value(0).limit, 1);
    const auto child = node("file", "Programming/Readme.md");
    run(args + QStringList{"--cursor", cursor}, 0, {{listing({child})}});
    QVERIFY(data == listing({child}));
    QCOMPARE(backend.requests.value(0).parentId, "dir");
    QCOMPARE(backend.requests.value(0).cursor, cursor);
  }

  void plainMetadataAndListing() {
    run({"notebook", "info", "-n", "Field notes"}, 0, {}, true);
    QVERIFY(out.contains("Field notes") && out.contains("nb-a"));
    run({"note", "info", "-n", "Field notes", "--id", "note-1"}, 0, {{note}}, true);
    QVERIFY(out.contains("Programming/Qt/Signals.md") && out.contains("metadata-note-1"));
    run({"folder", "list", "-n", "Field notes"}, 0, {{listing({folder})}}, true);
    QVERIFY(out.contains("Programming") && out.contains("dir"));
    run({"note", "list", "-n", "Field notes"}, 0, {{listing({folder, node("root", "Readme.md")})}},
        true);
    QVERIFY(out.contains("Readme.md") && !out.contains("Programming"));
  }

  void malformedContinuations() {
    auto malformed = end;
    malformed.insert("offset", 4);
    run(read, 1, {{start}, {malformed}}, true);
    malformed = end;
    malformed.insert("returnedBytes", 3);
    run(read, 1, {{start}, {malformed}}, true);
    run(read, 1, {{content("", 0, 5, cursor)}}, true);
    run(read, 0, {{content("", 0, 0)}}, true);
    QVERIFY(out.isEmpty());
  }

  void exactContentAndByteContinuation() {
    run(read, 0, {{start}, {end}}, true);
    QVERIFY(out == (first + last).toUtf8());
    const auto continuation = backend.requests.value(1);
    QCOMPARE(continuation.kind, ApiCommandKind::ReadContent);
    QCOMPARE(continuation.view, ApiContentView::Saved);
    QCOMPARE(continuation.nodeId, "note-1");
    QCOMPARE(continuation.offset, 5);
    QCOMPARE(continuation.cursor, cursor);
    run(read, 0, {{start}, {end}});
    QVERIFY(data == content(first + last, 0, 10));
    const auto page = read + QStringList{"--limit", "5"};
    run(page, 0, {{start}});
    QVERIFY(data == start);
    QCOMPARE(backend.requests.value(0).limit, 5);
    run(page + QStringList{"--offset", "5", "--cursor", cursor}, 0, {{end}});
    QVERIFY(data == end);
    QCOMPARE(backend.requests.value(0).offset, 5);
    QCOMPARE(backend.requests.value(0).cursor, cursor);
  }

  void neverEmitPartialSnapshots() {
    const ApiResult stale{{}, {412, "precondition_failed", "Snapshot changed"}};
    run(read, 6, {{start}, stale}, true);
    QVERIFY(!err.contains(first.toUtf8()));
    auto changed = end;
    changed.insert("contentVersion", "saved-new");
    run(read, 6, {{start}, {changed}}, true);
    run({"folder", "list", "--notebook-id", "nb-a"}, 6, {{listing({folder}, cursor)}, stale});
    QVERIFY(!out.contains("Programming"));
  }

  void liveAndSavedFallback() {
    const auto args = read + QStringList{"--live"};
    run(args, 4);
    for (bool live : {true, false}) {
      const auto page = content(first + last, 0, 10, QJsonValue::Null, live);
      run(args, 0, {{page}}, false, &liveReader);
      QCOMPARE(backend.requests.value(0).view, ApiContentView::Live);
      QVERIFY(data == page);
      run(args, 0, {{page}}, true, &liveReader);
      QVERIFY(out == (first + last).toUtf8());
      QVERIFY(err.contains(live ? "live" : "saved"));
      QVERIFY(err.contains("dirty") && err.contains(live ? "true" : "false"));
    }
  }

  void literalOptionValues() {
    const QJsonObject empty{{"items", QJsonArray{}}, {"truncated", false}};
    run({"search", "--", "--json"}, 0, {{empty}}, true);
    QCOMPARE(backend.requests.value(0).query, "--json");
    QVERIFY(out.startsWith("NOTEBOOK\t"));
    auto literal = book;
    literal.insert("name", "--json");
    backend.books = {literal};
    run({"note", "read", "-n", "--json", "--id", "note-1"}, 0, {{start}, {end}}, true);
    QVERIFY(out == (first + last).toUtf8());
  }

  void commandAndArgumentErrorsAreDistinct() {
    invoke({"--json", "notebook", "unknown"}, 2);
    QCOMPARE(
        QJsonDocument::fromJson(out).object().value("error").toObject().value("code").toString(),
        "invalid_command");
    run({"note", "read", "--notebook-id", "nb-a"}, 2);
    QCOMPARE(
        QJsonDocument::fromJson(out).object().value("error").toObject().value("code").toString(),
        "invalid_arguments");
    invoke({"--auth", "client", "--backend", "http", "--timeout", "--json", "info"}, 2);
    QCOMPARE(
        QJsonDocument::fromJson(out).object().value("error").toObject().value("code").toString(),
        "invalid_timeout");
    invoke({"--auth", "client", "--backend", "http", "--timeout", "--", "--json", "info"}, 2);
    QCOMPARE(
        QJsonDocument::fromJson(out).object().value("error").toObject().value("code").toString(),
        "invalid_timeout");
  }

  void scopedLiteralSearch() {
    QJsonObject hit{{"id", "note-1"},       {"notebookId", "nb-a"},
                    {"name", "Signals.md"}, {"path", "Programming/Qt/Signals.md"},
                    {"snippet", ""},        {"view", "saved"}};
    QJsonObject result{{"items", QJsonArray{hit}}, {"truncated", true}, {"view", "saved"}};
    run({"search", "-n", "Field notes", "--names", "Signals.md", "--limit", "1"}, 0, {{result}});
    QVERIFY(data == result);
    const auto names = backend.requests.value(0);
    QCOMPARE(names.kind, ApiCommandKind::Search);
    QCOMPARE(names.notebookIds, QStringList{"nb-a"});
    QVERIFY(!names.searchContent);
    QCOMPARE(names.limit, 1);
    QCOMPARE(names.query, "Signals.md");
    run({"search", "--names", "Signals.md"}, 0, {{result}}, true);
    QVERIFY(out.contains("Signals.md") && out.contains("truncated"));
    const QString literal = QStringLiteral("a.*[x] & \u6c34");
    hit.insert("snippet", literal);
    result.insert("items", QJsonArray{hit});
    result.insert("truncated", false);
    run({"search", literal, "--limit", "50"}, 0, {{result}});
    QVERIFY(data == result);
    const auto all = backend.requests.value(0);
    QVERIFY(all.searchContent && all.notebookIds.isEmpty());
    QCOMPARE(all.query, literal);
    QCOMPARE(all.limit, 50);
    const QStringList scoped{"search", literal, "--notebook-id", "nb-a", "--limit", "1"};
    auto other = hit;
    other.insert("notebookId", "nb-b");
    result.insert("items", QJsonArray{other});
    run(scoped, 1, {{result}});
    QVERIFY(!out.contains(literal.toUtf8()));
    other = hit;
    other.insert("id", "note-2");
    result.insert("items", QJsonArray{hit, other});
    run(scoped, 1, {{result}});
    run({"search", literal, "--notebook-id", "ungranted"}, 5);
  }

  void readProblems() {
    run(read + QStringList{"--limit", "1"}, 2,
        {{{}, {400, "invalid_limit", "Character too large"}}});
    run(read, 8, {{{}, {413, "note_too_large", "Snapshot exceeds limit"}}});
    run(read, 8, {{{}, {422, "protected_note_unavailable", "Protected note"}}});
    run(read, 8, {{{}, {422, "unsupported_note_type", "Unsupported note"}}});
    run({"note", "read", "--notebook-id", "ungranted", "--id", "note-1"}, 5);
  }
};

QTEST_GUILESS_MAIN(TestCliCommands)
#include "test_cli_commands.moc"
