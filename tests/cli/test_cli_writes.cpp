#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QtTest>
#include <api/apiauth.h>
#include <api/apiserver.h>
#include <api/iapibackend.h>
#include <core/storageownership.h>
#include <utility>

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

// ApiServer owns grants, admission, operation IDs and polling. Script only the notebook work,
// including changes between a saved read and a conditional write.
class WriteBackend : public IApiBackend {
public:
  QList<ApiCommand> requests;
  QList<ApiResult> replies;
  bool deferNext = false;
  Completion pending;

  void execute(ApiCommand p_command, ApiRequestContext p_context, Completion p_complete) override {
    if (stopped || !p_context.authorized()) {
      p_complete({{}, {503, "unavailable", "Backend unavailable"}});
    } else if (p_command.kind == ApiCommandKind::ListNotebooks) {
      const QJsonObject book{
          {"id", "nb-a"},
          {"name", "Field notes"},
          {"readOnly", false},
          {"capabilities", QJsonObject{{"read", true}, {"write", true}, {"trash", false}}}};
      p_complete({{{"items", QJsonArray{book}}}});
    } else {
      requests.append(std::move(p_command));
      if (std::exchange(deferNext, false)) {
        pending = std::move(p_complete);
      } else if (replies.isEmpty()) {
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

ApiResult saved(const QString &p_text, const QString &p_version = "saved-old",
                const QString &p_id = "note-1", int p_offset = 0, int p_remaining = 0) {
  const auto bytes = p_text.toUtf8().size();
  return {{{"notebookId", "nb-a"},
           {"id", p_id},
           {"view", "saved"},
           {"text", p_text},
           {"encoding", "UTF-8"},
           {"lineEnding", "CRLF"},
           {"dirty", false},
           {"contentVersion", p_version},
           {"noteStateVersion", "state-old"},
           {"offset", p_offset},
           {"returnedBytes", bytes},
           {"totalBytes", p_offset + bytes + p_remaining},
           {"nextCursor", p_remaining ? QJsonValue("next+page") : QJsonValue::Null}}};
}

ApiResult success(const QString &p_id, const QString &p_version) {
  return {{{"notebookId", "nb-a"},
           {"id", p_id},
           {"contentVersion", p_version},
           {"metadataVersion", "metadata-new"}},
          {},
          true,
          true};
}

QByteArray editInput(const QString &p_old, const QString &p_new) {
  return QJsonDocument(QJsonObject{{"oldText", p_old}, {"newText", p_new}})
      .toJson(QJsonDocument::Compact);
}

QString apiUrl(quint16 p_port) { return QStringLiteral("http://127.0.0.1:%1/api/v1").arg(p_port); }

} // namespace

class TestCliWrites : public QObject {
  Q_OBJECT
private:
  MemoryStore store;
  ApiAuth auth{store};
  WriteBackend backend;
  ApiServer server{backend, auth};
  ApiIssuedToken editor, writer, reader;
  QString url;
  QJsonObject result;
  QString errorCode;
  const QStringList target{"--notebook-id", "nb-a", "--id", "note-1"};
  const QStringList guarded = target + QStringList{"--if-match", "saved-old"};
  const QStringList append = QStringList{"note", "append", "--stdin"} + guarded;
  const QStringList replace = QStringList{"note", "replace", "--stdin"} + guarded;
  const QStringList edit = QStringList{"note", "edit", "--stdin"} + guarded;
  const QStringList create{"note", "create", "--notebook-id", "nb-a", "Draft.md"};
  const ApiResult updated = success("note-1", "saved-new");
  const ApiResult created = success("new-note", "saved-empty");
  const ApiResult empty = saved("", "saved-empty", "new-note");
  const ApiResult stale{{}, {412, "precondition_failed", "The note changed"}};

  void run(const QStringList &p_args, int p_exit, QList<ApiResult> p_replies = {},
           const QByteArray &p_input = {}, const ApiIssuedToken *p_token = nullptr,
           const QString &p_url = {}, QByteArray *p_diagnostics = nullptr,
           const QJsonValue &p_requestId = QJsonValue::Undefined) {
    result = {};
    errorCode.clear();
    backend.requests.clear();
    backend.replies = std::move(p_replies);
    const auto expected = backend.replies.size() + (backend.deferNext ? 1 : 0);
    const auto &token = p_token ? *p_token : editor;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("VNOTE_API_URL", p_url.isEmpty() ? url : p_url);
    env.insert("VNOTE_API_TOKEN", token.secret);
    QProcess cli;
    cli.setProcessEnvironment(env);
    QSignalSpy finished(&cli, &QProcess::finished);
    QStringList client{"--auth", "client", "--backend", "http"};
    if (!p_diagnostics) {
      client.append("--json");
    }
    cli.start(QStringLiteral(VNOTE_CLI_PATH), client + p_args);
    if (!p_input.isEmpty()) {
      QCOMPARE(cli.write(p_input), p_input.size());
    }
    cli.closeWriteChannel();
    // The real listener dispatches notebook work on this event loop.
    QVERIFY(!finished.isEmpty() || finished.wait(10000));
    QCOMPARE(cli.exitStatus(), QProcess::NormalExit);
    QCOMPARE(cli.exitCode(), p_exit);
    QCOMPARE(backend.requests.size(), expected);
    const auto out = cli.readAllStandardOutput();
    const auto err = cli.readAllStandardError();
    const auto secret = token.secret.section('.', -1).toUtf8();
    QVERIFY(!out.contains(secret) && !err.contains(secret));
    QVERIFY(!out.contains("private-body") && !err.contains("private-body"));
    if (p_diagnostics) {
      QVERIFY(out.isEmpty());
      *p_diagnostics = err;
      return;
    }
    const auto envelope = QJsonDocument::fromJson(out).object();
    QVERIFY(envelope.value("version").toInt() == 1);
    QVERIFY(envelope.value("ok") == QJsonValue(p_exit == 0));
    if (!p_requestId.isUndefined()) {
      if (p_exit == 2) {
        QVERIFY(envelope.value("error").toObject().value("code") == "invalid_request");
      } else {
        QCOMPARE(envelope.value("id"), p_requestId);
        QCOMPARE(envelope.value("backend"), QJsonValue("http"));
      }
    }
    if (p_exit == 0) {
      QVERIFY(envelope.value("backend") == "http");
      QVERIFY(envelope.value("data").isObject() && !envelope.contains("error"));
      result = envelope.value("data").toObject();
    } else {
      QVERIFY(!envelope.contains("data"));
      const auto error = envelope.value("error").toObject();
      errorCode = error.value("code").toString();
      QVERIFY(!errorCode.isEmpty() && !error.value("message").toString().isEmpty());
      result = error.value("operation").toObject();
    }
  }

  void rpc(const QJsonValue &id, const QString &method, const QJsonObject &params, int code,
           QList<ApiResult> replies = {}, const ApiIssuedToken *token = nullptr,
           const QString &endpoint = {}) {
    const QJsonObject request{{"version", 1}, {"id", id}, {"method", method}, {"params", params}};
    run({"rpc"}, code, std::move(replies), QJsonDocument(request).toJson(QJsonDocument::Compact),
        token, endpoint, nullptr, id);
  }

  void checkTerminal(const QJsonObject &p_operation, const ApiResult &p_expected) {
    QVERIFY(p_operation.value("id").toString().startsWith(server.instanceId() + '.'));
    QVERIFY(p_operation.value("state") == (p_expected.error.status ? "failed" : "succeeded"));
    QVERIFY(p_operation.value("committed") == QJsonValue(p_expected.committed));
    QVERIFY(p_operation.value("saved") == QJsonValue(p_expected.saved));
    const auto resource = p_operation.value("resource").toObject();
    for (auto it = p_expected.data.begin(); it != p_expected.data.end(); ++it) {
      QVERIFY(resource.value(it.key()) == it.value());
    }
    if (p_expected.error.status) {
      const auto error = p_operation.value("error").toObject();
      QVERIFY(error.value("status").toInt() == p_expected.error.status);
      QVERIFY(error.value("code") == p_expected.error.code);
    }
  }

private slots:
  void initTestCase() {
    QString error;
    QCOMPARE(auth.issue({"editor", {"nb-a"}, {"notes:read", "notes:write"}, std::nullopt}, &editor,
                        &error),
             ApiAuth::IssueResult::Issued);
    QCOMPARE(auth.issue({"writer", {"nb-a"}, {"notes:write"}, std::nullopt}, &writer, &error),
             ApiAuth::IssueResult::Issued);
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

  void rpcWriteAndLookupHaveSeparateIdentities() {
    const auto text =
        QStringLiteral("--auth owner --backend local --input private-body\r\n\U0001D11E");
    const QJsonObject params{{"notebookId", "nb-a"},
                             {"noteId", "note-1"},
                             {"contentVersion", "saved-old"},
                             {"text", text}};
    rpc("append-1", "note.append", params, 0, {updated}, &writer);
    checkTerminal(result, updated);
    const auto call = backend.requests.value(0);
    QCOMPARE(call.kind, ApiCommandKind::AppendContent);
    QCOMPARE(call.nodeId, "note-1");
    QCOMPARE(call.expectedVersion, "saved-old");
    QCOMPARE(call.text, text);
    const auto operation = result;
    rpc(2, "operation.get", {{"operationId", operation.value("id")}}, 0, {}, &writer);
    QCOMPARE(result, operation);

    rpc("replace-3", "note.replace", params, 6, {stale});
    checkTerminal(result, stale);
    QCOMPARE(errorCode, "precondition_failed");
    QCOMPARE(backend.requests.value(0).kind, ApiCommandKind::ReplaceContent);
    QCOMPARE(backend.requests.value(0).expectedVersion, "saved-old");
    QCOMPARE(backend.requests.value(0).text, text);
    const auto failure = result;
    rpc("lookup-4", "operation.get", {{"operationId", failure.value("id")}}, 6);
    QCOMPARE(result, failure);
    rpc(5, "note.append", params, 4, {}, &reader);
    QVERIFY(result.isEmpty());
  }

  void rpcCreateRequiresReadBeforeAnyMutationWithText() {
    QJsonObject params{
        {"notebookId", "nb-a"}, {"parentId", "dir"}, {"name", "Draft.txt"}, {"format", "text"}};
    rpc(1, "note.create", params, 0, {created}, &writer);
    checkTerminal(result, created);
    const auto request = backend.requests.value(0);
    QCOMPARE(request.kind, ApiCommandKind::CreateNote);
    QCOMPARE(request.name, "Draft.txt");
    QCOMPARE(request.parentId, "dir");
    QCOMPARE(request.format, "text");
    for (const auto *text : {"", "private-body"}) {
      params.insert("text", text);
      rpc(2, "note.create", params, 4, {}, &writer);
      QVERIFY(backend.requests.isEmpty() && result.isEmpty());
    }

    const auto initialized = success("new-note", "saved-initial");
    rpc(3, "note.create", params, 0, {created, empty, initialized});
    checkTerminal(result, initialized);
    checkTerminal(result.value("creation").toObject(), created);
    QCOMPARE(backend.requests.value(1).kind, ApiCommandKind::ReadContent);
    const auto write = backend.requests.value(2);
    QCOMPARE(write.kind, ApiCommandKind::ReplaceContent);
    QCOMPARE(write.nodeId, "new-note");
    QCOMPARE(write.expectedVersion, "saved-empty");
    QCOMPARE(write.text, "private-body");

    rpc(4, "note.create", params, 10, {created, empty, stale});
    checkTerminal(result, stale);
    const auto creation = result.value("creation").toObject();
    checkTerminal(creation, created);
    QVERIFY(creation.value("id") != result.value("id"));
  }

  void rpcConditionalEditAndRename() {
    const QJsonObject params{{"notebookId", "nb-a"},
                             {"noteId", "note-1"},
                             {"contentVersion", "saved-old"},
                             {"oldText", ".*[x]"},
                             {"newText", "$1 --json"}};
    rpc(1, "note.edit", params, 0, {saved("a.*[x]b"), updated});
    checkTerminal(result, updated);
    QCOMPARE(backend.requests.value(0).kind, ApiCommandKind::ReadContent);
    const auto edit = backend.requests.value(1);
    QCOMPARE(edit.kind, ApiCommandKind::ReplaceContent);
    QCOMPARE(edit.expectedVersion, "saved-old");
    QCOMPARE(edit.text, "a$1 --jsonb");
    rpc(2, "note.edit", params, 6, {saved("a.*[x]b", "saved-changed")});
    QCOMPARE(errorCode, "precondition_failed");
    QVERIFY(result.isEmpty());

    rpc(3, "note.rename",
        {{"notebookId", "nb-a"},
         {"noteId", "note-1"},
         {"metadataVersion", "meta-old"},
         {"name", "Revised.md"}},
        0, {updated}, &writer);
    checkTerminal(result, updated);
    const auto rename = backend.requests.value(0);
    QCOMPARE(rename.kind, ApiCommandKind::RenameNote);
    QCOMPARE(rename.name, "Revised.md");
    QCOMPARE(rename.expectedVersion, "meta-old");
  }

  void rpcInvalidWritesNeverMutate() {
    rpc(1, "operation.get", {{"operationId", "note-1"}}, 2);
    rpc(2, "note.create", {{"notebookId", "nb-a"}, {"name", "Work/Draft.md"}}, 2);
    rpc(3, "note.create", {{"notebookId", "nb-a"}, {"name", "Draft.md"}, {"format", "html"}}, 2);
    rpc(4, "note.create", {{"notebookId", "nb-a"}, {"name", "Draft.md"}, {"input", "file.txt"}}, 2);
    QJsonObject params{{"notebookId", "nb-a"}, {"noteId", "note-1"}, {"text", "private-body"}};
    rpc(5, "note.append", params, 2);
    params.insert("contentVersion", "*");
    rpc(6, "note.replace", params, 2);
    params.insert("contentVersion", "saved-old");
    params.insert("text", false);
    rpc(7, "note.append", params, 2);
    params.remove("text");
    params.insert("oldText", "");
    params.insert("newText", "private-body");
    rpc(8, "note.edit", params, 2);
    rpc(9, "note.rename",
        {{"notebookId", "nb-a"},
         {"noteId", "note-1"},
         {"contentVersion", "saved-old"},
         {"name", "Other.md"}},
        2);
  }

  void writeOnlyDirectMutations() {
    run({"note", "create", "--notebook-id", "nb-a", "--parent-id", "dir", "Draft.txt"}, 0,
        {created}, {}, &writer);
    checkTerminal(result, created);
    const auto creation = backend.requests.value(0);
    QCOMPARE(creation.kind, ApiCommandKind::CreateNote);
    QCOMPARE(creation.name, "Draft.txt");
    QCOMPARE(creation.parentId, "dir");
    QCOMPARE(creation.format, "text");

    const auto text = QStringLiteral("  private-body\r\n\u6c34\U0001D11E\r\n \t");
    run(append, 0, {updated}, text.toUtf8(), &writer);
    checkTerminal(result, updated);
    const auto addition = backend.requests.value(0);
    QCOMPARE(addition.kind, ApiCommandKind::AppendContent);
    QCOMPARE(addition.nodeId, "note-1");
    QCOMPARE(addition.expectedVersion, "saved-old");
    QCOMPARE(addition.text, text);

    QTemporaryFile file;
    QVERIFY(file.open());
    const auto bytes = text.toUtf8();
    QCOMPARE(file.write(bytes), bytes.size());
    file.close();
    run(QStringList{"note", "replace", "--input", file.fileName()} + guarded, 0, {updated}, {},
        &writer);
    checkTerminal(result, updated);
    const auto replacement = backend.requests.value(0);
    QCOMPARE(replacement.kind, ApiCommandKind::ReplaceContent);
    QCOMPARE(replacement.expectedVersion, "saved-old");
    QCOMPARE(replacement.text, text);

    run(QStringList{"note", "rename", "--name", "Revised.md", "--if-match", "metadata-old"} +
            target,
        0, {updated}, {}, &writer);
    checkTerminal(result, updated);
    const auto rename = backend.requests.value(0);
    QCOMPARE(rename.kind, ApiCommandKind::RenameNote);
    QCOMPARE(rename.nodeId, "note-1");
    QCOMPARE(rename.expectedVersion, "metadata-old");
    QCOMPARE(rename.name, "Revised.md");
  }

  void insufficientGrantsNeverMutate() {
    run(append, 4, {}, "private-body", &reader);
    run({"note", "create", "--notebook-id", "other", "New.md"}, 5, {}, {}, &writer);
    run(edit, 4, {}, editInput("old", "new"), &writer);
    // Check the read grant before creating an empty note that cannot be initialized.
    run(create + QStringList{"--stdin"}, 4, {}, "private-body", &writer);
  }

  void invalidWriteInputsNeverMutate() {
    run(QStringList{"note", "append", "--stdin"} + target, 2, {}, "text");
    run(QStringList{"note", "replace"} + guarded, 2);
    run(replace + QStringList{"--input", "also.txt"}, 2, {}, "text");
    run(QStringList{"note", "rename", "--name", "../Other.md"} + guarded, 2);
    run({"note", "create", "--notebook-id", "nb-a", "--parent-id", "dir", "A/B.md"}, 2);
    run(create + QStringList{"--format", "html"}, 2);
    run({"operation", "get", "not/an/id"}, 2);
    for (const auto *version : {"*", "\"saved-old\"", "W/\"old\"", "one,two"}) {
      run(QStringList{"note", "append", "--stdin", "--if-match", version} + target, 2, {}, "x");
    }
    run(append, 2, {}, QByteArray::fromHex("e282"));
    run(create + QStringList{"--stdin"}, 2, {}, QByteArray("a\0b", 3));
    run(edit, 2, {}, "not JSON");
    run(edit, 2, {}, R"({"oldText":"a"})");
    run(edit, 2, {}, R"({"oldText":"a","newText":false})");
    run(edit, 2, {}, editInput("", "replacement"));
    run(edit, 2, {}, R"({"oldText":"x","old\u0054ext":"y","newText":"z"})");
    run(edit, 2, {}, R"({"oldText":"x","newText":"\u0000"})");
    run(edit, 2, {}, R"({"oldText":"\d","newText":"X"})");
    run(edit, 2, {}, R"({"oldText":"d","newText":"\q"})");
    run(edit, 2, {}, "{\"oldText\":\"d\",\"newText\":\"one\ntwo\"}");
    // The encoded JSON, not just the source text, must fit before the empty POST is dispatched.
    run(create + QStringList{"--stdin"}, 8, {}, QByteArray(524288, '\n'));
  }

  void conflictsAfterAdmission() {
    run(replace, 6, {stale}, "private-body");
    checkTerminal(result, stale);
    const ApiResult dirty{{}, {409, "unsaved_changes", "Unsaved changes"}};
    run(append, 6, {dirty}, "private-body");
    checkTerminal(result, dirty);
    const ApiResult collision{{}, {409, "name_conflict", "The name already exists"}};
    run(create, 6, {collision});
    checkTerminal(result, collision);
  }

  void literalEditAcrossSavedPages() {
    const auto first = QStringLiteral("\U0001D11E\r\n.*[\u6c34");
    const auto last = QStringLiteral("]\u03bb tail");
    const auto prefix = saved(first, "saved-old", "note-1", 0, last.toUtf8().size());
    const auto suffix = saved(last, "saved-old", "note-1", first.toUtf8().size());
    const auto input = editInput(QStringLiteral(".*[\u6c34]\u03bb"), QStringLiteral("$1\\1\u03a9"));
    run(edit, 0, {prefix, suffix, updated}, input);
    checkTerminal(result, updated);
    QCOMPARE(backend.requests.value(0).kind, ApiCommandKind::ReadContent);
    QCOMPARE(backend.requests.value(0).view, ApiContentView::Saved);
    QCOMPARE(backend.requests.value(1).offset, first.toUtf8().size());
    QCOMPARE(backend.requests.value(1).cursor, "next+page");
    const auto write = backend.requests.value(2);
    QCOMPARE(write.kind, ApiCommandKind::ReplaceContent);
    QCOMPARE(write.nodeId, "note-1");
    QCOMPARE(write.expectedVersion, "saved-old");
    QCOMPARE(write.text, QStringLiteral("\U0001D11E\r\n$1\\1\u03a9 tail"));
  }

  void escapedBackslashesRemainLiteral() {
    run(edit, 0, {saved(R"(d and \d)"), updated}, R"({"oldText":"\\d","newText":"\\X"})");
    QCOMPARE(backend.requests.value(1).text, QStringLiteral("d and \\X"));
  }

  void editRequiresOneMatchAndUnchangedVersion() {
    const auto input = editInput("aa", "new");
    run(edit, 6, {saved("aaa")}, input); // Two overlapping occurrences.
    run(edit, 6, {saved("AA")}, input);
    run(edit, 6, {saved("aa", "saved-changed")}, input);
    run(edit, 6, {saved("aa"), stale}, input);
    checkTerminal(result, stale);
    QCOMPARE(backend.requests.value(1).expectedVersion, "saved-old");
  }

  void createThenInitializeResolvedParent() {
    const QJsonObject folder{{"notebookId", "nb-a"},
                             {"id", "dir"},
                             {"name", "Work"},
                             {"path", "Work"},
                             {"type", "folder"},
                             {"readOnly", false},
                             {"contentReadable", false},
                             {"capabilities", QJsonObject{{"stableId", true},
                                                          {"readContent", false},
                                                          {"writeContent", false},
                                                          {"rename", false},
                                                          {"trash", false}}}};
    const ApiResult listing{{{"items", QJsonArray{folder}}, {"nextCursor", QJsonValue::Null}}};
    const auto initialized = success("new-note", "saved-initial");
    run({"note", "create", "-n", "Field notes", "Work/Draft.md", "--stdin"}, 0,
        {listing, created, empty, initialized}, "private-body\r\n");
    checkTerminal(result, initialized);
    const auto creation = result.value("creation").toObject();
    checkTerminal(creation, created);
    QVERIFY(creation.value("id") != result.value("id"));
    QCOMPARE(backend.requests.value(0).kind, ApiCommandKind::ListNodes);
    const auto post = backend.requests.value(1);
    QCOMPARE(post.kind, ApiCommandKind::CreateNote);
    QCOMPARE(post.name, "Draft.md");
    QCOMPARE(post.parentId, "dir");
    QCOMPARE(post.format, "markdown");
    const auto snapshot = backend.requests.value(2);
    QCOMPARE(snapshot.kind, ApiCommandKind::ReadContent);
    QCOMPARE(snapshot.nodeId, "new-note");
    QCOMPARE(snapshot.view, ApiContentView::Saved);
    const auto put = backend.requests.value(3);
    QCOMPARE(put.kind, ApiCommandKind::ReplaceContent);
    QCOMPARE(put.nodeId, "new-note");
    QCOMPARE(put.expectedVersion, "saved-empty");
    QCOMPARE(put.text, "private-body\r\n");
  }

  void partialCreatePreservesIdentity() {
    const auto args = create + QStringList{"--stdin"};
    run(args, 10, {created, saved("other text", "saved-other", "new-note")}, "private-body");
    checkTerminal(result.value("creation").toObject(), created);
    run(args, 10, {created, saved("", "saved-changed", "new-note")}, "private-body");
    checkTerminal(result.value("creation").toObject(), created);
    run(args, 10, {created, empty, stale}, "private-body");
    checkTerminal(result.value("creation").toObject(), created);
    checkTerminal(result, stale);
    QVERIFY(result.value("creation").toObject().value("id") != result.value("id"));
  }

  void committedFailuresRetainSaveAndRecoveryFacts() {
    auto hook = updated;
    hook.error = {500, "after_hook_failed", "Post-save hook failed"};
    run(replace, 10, {hook}, "private-body");
    checkTerminal(result, hook);
    const ApiResult failed{{{"notebookId", "nb-a"}, {"id", "note-1"}, {"recoveryRequired", true}},
                           {503, "save_failed", "The changed buffer could not be saved"},
                           true,
                           false};
    run(append, 10, {failed}, "private-body");
    checkTerminal(result, failed);
  }

  void humanFailureDiagnostics() {
    QByteArray err;
    const ApiResult readOnly{{}, {403, "read_only", "private-body"}};
    run(replace, 4, {readOnly}, "private-body", nullptr, {}, &err);
    QVERIFY(err.contains("read-only") && !err.contains("token"));
    auto failed = updated;
    failed.error = {500, "after_hook_failed", "private-body"};
    run(replace, 10, {failed}, "private-body", nullptr, {}, &err);
    QVERIFY(err.contains("after_hook_failed") && err.contains("saved=true"));
    failed.saved = false;
    failed.error = {503, "save_failed", "private-body"};
    run(replace, 10, {failed}, "private-body", nullptr, {}, &err);
    QVERIFY(err.contains("save_failed") && err.contains("saved=false"));
  }

  void deadlineRetainsOperationForLaterLookup() {
    backend.deferNext = true;
    run(QStringList{"--timeout", "1"} + append, 10, {}, "private-body");
    QVERIFY(backend.pending);
    const auto id = result.value("id").toString();
    QVERIFY(id.startsWith(server.instanceId() + '.'));
    QVERIFY(result.value("state") == "pending" || result.value("state") == "running");
    const QStringList get{"operation", "get", id};
    run(get, 10);
    QVERIFY(result.value("id") == id && result.value("state") == "running");
    std::exchange(backend.pending, {})(updated);
    run(get, 0);
    checkTerminal(result, updated);
    QVERIFY(result.value("id") == id);
  }

  void expiredAndPreviousInstanceOperations() {
    for (const auto &instance : {server.instanceId(), QString(32, '0')}) {
      const auto id = instance + '.' + QString(32, '1');
      run({"operation", "get", id}, 10);
      QVERIFY(result.value("id") == id);
    }
  }

  void automaticClientStaysOnOneDesktopThroughShutdown() {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    QVERIFY(QDir(profile.path()).mkpath("config/app"));
    QVERIFY(QDir(profile.path()).mkpath("config/local"));
    const QFileInfo original(QStringLiteral(VNOTE_CLI_PATH));
    const auto program = profile.filePath(original.fileName());
    QVERIFY(QFile::copy(original.filePath(), program));
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("VNOTE_API_URL");
    env.insert("VNOTE_API_TOKEN", editor.secret);
#ifdef Q_OS_WIN
    env.insert("PATH", original.absolutePath() + QDir::listSeparator() + env.value("PATH"));
#endif
    auto desktop = std::make_unique<StorageOwnership>(StorageOwnership::Role::Desktop);
    QVERIFY(
        desktop->acquireProfile(profile.filePath("config/app"), profile.filePath("config/local")));
    QProcess cli;
    cli.setProcessEnvironment(env);
    const auto check = [&](int code) {
      QTRY_COMPARE_WITH_TIMEOUT(cli.state(), QProcess::NotRunning, 10000);
      QCOMPARE(cli.exitCode(), code);
      const auto output = cli.readAllStandardOutput();
      QVERIFY(!output.contains(editor.secret.toLatin1()));
      const auto envelope = QJsonDocument::fromJson(output).object();
      QCOMPARE(envelope.value("backend").toString(), QStringLiteral("http"));
      if (code == 10) {
        const auto op = envelope.value("error").toObject().value("operation").toObject();
        QCOMPARE(op.value("state").toString(), QStringLiteral("unknown"));
        QVERIFY(op.value("committed").isNull() && op.value("saved").isNull());
      }
    };
    // Disabled listeners and stale descriptors must not send credentials elsewhere.
    cli.start(program, {"--json", "info"});
    check(7);
    WriteBackend active;
    ApiServer listener(active, auth);
    QTcpServer reserve;
    QVERIFY(reserve.listen(QHostAddress::LocalHost));
    HttpServerOptions settings;
    settings.port = reserve.serverPort();
    reserve.close();
    QString error;
    QVERIFY2(listener.start(settings, &error), qPrintable(error));
    const auto base = apiUrl(settings.port);
    QVERIFY(desktop->advertiseEndpoint(base, listener.instanceId(), listener.listenerKey()));
    cli.start(program, {"--backend", "auto", "--json", "info"});
    check(0);
    QVERIFY(desktop->advertiseEndpoint(base, QString(32, '0'), listener.listenerKey()));
    cli.start(program, QStringList{"--json"} + create);
    check(7);
    QVERIFY(active.requests.isEmpty());
    // Simulate the advertised address being taken over before the connection.
    // A replacement that accepts HTTP must never see the token or a mutation.
    QTcpServer replacement;
    QVERIFY(replacement.listen(QHostAddress::LocalHost));
    QByteArray received;
    connect(&replacement, &QTcpServer::newConnection, &replacement, [&] {
      auto *socket = replacement.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
        received += socket->readAll();
        if (received.contains("\r\n\r\n")) {
          socket->write("HTTP/1.1 204 No Content\r\nX-VNote-Proof: wrong\r\n\r\n");
          socket->disconnectFromHost();
        }
      });
    });
    QVERIFY(desktop->advertiseEndpoint(apiUrl(replacement.serverPort()), listener.instanceId(),
                                       listener.listenerKey()));
    cli.start(program, QStringList{"--json"} + create);
    check(7);
    QVERIFY(received.startsWith("OPTIONS /api/v1/info "));
    QVERIFY(!received.contains("Bearer") && !received.contains(editor.secret.toLatin1()));
    QVERIFY(!received.contains("POST"));
    QVERIFY(desktop->advertiseEndpoint(base, listener.instanceId(), listener.listenerKey()));
    active.deferNext = true;
    cli.start(program, QStringList{"--json"} + append);
    cli.write("private-body");
    cli.closeWriteChannel();
    QTRY_VERIFY_WITH_TIMEOUT(bool(active.pending), 5000);
    desktop->withdrawEndpoint();
    listener.stop();
    desktop.reset();
    check(10);
    QCOMPARE(active.requests.size(), 1);
    QCOMPARE(active.requests.first().kind, ApiCommandKind::AppendContent);
    std::exchange(active.pending, {})(updated);
  }

  void droppedResponsesNeverReplayMutations() {
    run({"info"}, 0);
    const auto info = QJsonDocument(result).toJson(QJsonDocument::Compact);
    const auto id = server.instanceId().toLatin1() + '.' + QByteArray(32, 'a');
    QList<QByteArray> writes;
    bool accept = false;
    int polls = 0;
    QTcpServer peer;
    QVERIFY(peer.listen(QHostAddress::LocalHost));
    const auto endpoint = apiUrl(peer.serverPort());
    connect(&peer, &QTcpServer::newConnection, &peer, [&] {
      auto *socket = peer.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
        // Do not close on headers alone: a partial upload cannot demonstrate the replay hazard.
        const auto bytes = socket->peek(socket->bytesAvailable());
        const auto split = bytes.indexOf("\r\n\r\n");
        if (split < 0) {
          return;
        }
        const auto headers = bytes.first(split).split('\n');
        const auto request = headers.first().split(' ');
        const auto method = request.value(0);
        const auto path = request.value(1);
        int length = 0;
        for (const auto &line : headers) {
          if (line.toLower().startsWith("content-length:")) {
            length = line.mid(15).trimmed().toInt();
          }
        }
        if (bytes.size() < split + 4 + length) {
          return;
        }
        socket->read(split + 4 + length);
        if (method == "GET" && path == "/api/v1/info") {
          // Leave the discovery connection reusable to exercise transport-level retries too.
          socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                        QByteArray::number(info.size()) + "\r\n\r\n" + info);
          return;
        }
        if (method == "GET" && path == "/api/v1/operations/" + id) {
          ++polls;
        } else {
          QVERIFY(length > 0);
          QVERIFY(QJsonDocument::fromJson(bytes.mid(split + 4, length)).isObject());
          writes.append(method + ' ' + path);
          if (accept) {
            const auto body =
                "{\"id\":\"" + id + "\",\"state\":\"pending\",\"committed\":false,\"saved\":false}";
            socket->write("HTTP/1.1 202 Accepted\r\nContent-Type: application/json\r\n"
                          "Connection: close\r\nLocation: /api/v1/operations/" +
                          id + "\r\nContent-Length: " + QByteArray::number(body.size()) +
                          "\r\n\r\n" + body);
          }
        }
        socket->disconnectFromHost();
      });
    });

    const QStringList limit{"--timeout", "2"};
    run(limit + create, 10, {}, {}, &writer, endpoint);
    QVERIFY(writes == QList<QByteArray>{"POST /api/v1/notebooks/nb-a/notes"});
    QCOMPARE(errorCode, "outcome_unknown");
    QVERIFY(result.value("state") == "unknown" && result.value("committed").isNull() &&
            result.value("saved").isNull());
    QVERIFY(result.value("id").toString().isEmpty());
    writes.clear();
    run(limit + replace, 10, {}, "private-body", &writer, endpoint);
    QVERIFY(writes == QList<QByteArray>{"PUT /api/v1/notebooks/nb-a/notes/note-1/content"});
    QVERIFY(result.value("id").toString().isEmpty());
    writes.clear();
    rpc("lost", "note.replace",
        {{"notebookId", "nb-a"},
         {"noteId", "note-1"},
         {"contentVersion", "saved-old"},
         {"text", "private-body"}},
        10, {}, &writer, endpoint);
    QVERIFY(writes == QList<QByteArray>{"PUT /api/v1/notebooks/nb-a/notes/note-1/content"});
    QCOMPARE(errorCode, "outcome_unknown");
    QVERIFY(!result.contains("id") && result.value("committed").isNull() &&
            result.value("saved").isNull());

    // Losing the poll instead of the 202 must retain the identity for reconciliation.
    writes.clear();
    accept = true;
    run(limit + create, 10, {}, {}, &writer, endpoint);
    QVERIFY(writes == QList<QByteArray>{"POST /api/v1/notebooks/nb-a/notes"});
    QVERIFY(polls > 0);
    QVERIFY(result.value("id").toString().toLatin1() == id);
    QCOMPARE(errorCode, "poll_interrupted");
    QVERIFY(result.value("state") == "unknown" && result.value("committed").isNull() &&
            result.value("saved").isNull());
  }
};

QTEST_GUILESS_MAIN(TestCliWrites)
#include "test_cli_writes.moc"
