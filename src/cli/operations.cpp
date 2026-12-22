#include "operations.h"

#include <QJsonObject>
#include <QRegularExpression>
#include <QThread>

#include "commandline.h"
#include "notebookclient.h"
#include "output.h"
#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

bool vnotex::validOperationId(const QString &p_id) {
  static const QRegularExpression pattern(R"(\A[0-9a-f]{32}\.[0-9a-f]{32}\z)");
  return pattern.match(p_id).hasMatch();
}

bool vnotex::validPrecondition(const QString &p_version) {
  // Versions are opaque, unquoted single validators. Never allow header syntax in the value.
  if (p_version.isEmpty() || p_version.size() > 254 || p_version == "*" ||
      p_version.startsWith("W/")) {
    return false;
  }
  for (const auto ch : p_version) {
    if (ch.unicode() <= 32 || ch.unicode() >= 127 || ch == '"' || ch == ',') {
      return false;
    }
  }
  return true;
}

CliResult vnotex::unknownOutcome(const QString &p_id) {
  QJsonObject operation{
      {"state", "unknown"}, {"committed", QJsonValue::Null}, {"saved", QJsonValue::Null}};
  if (!p_id.isEmpty()) {
    operation.insert("id", p_id);
  }
  return {
      operation, 10, "outcome_unknown",
      "Write outcome unknown. Check the operation or reconcile the resource; do not replay it."};
}

namespace {
CliResult pending(const QString &p_id, const QString &p_state) {
  return {QJsonObject{{"id", p_id},
                      {"state", p_state},
                      {"committed", QJsonValue::Null},
                      {"saved", QJsonValue::Null}},
          10, "operation_pending", "Write still pending. Use operation get to check its outcome."};
}

// Return only operation facts. Do not copy backend titles, paths or arbitrary fields into errors.
bool resourceFacts(const QJsonObject &p_source, QJsonObject &p_result) {
  for (const auto *key : {vxcore::kJsonKeyNotebookId, vxcore::kJsonKeyId}) {
    if (p_source.contains(key)) {
      if (!isCliId(p_source.value(key).toString())) {
        return false;
      }
      p_result.insert(key, p_source.value(key));
    }
  }
  for (const auto *key : {"metadataVersion", "contentVersion", "noteStateVersion"}) {
    if (p_source.contains(key)) {
      if (!validPrecondition(p_source.value(key).toString())) {
        return false;
      }
      p_result.insert(key, p_source.value(key));
    }
  }
  for (const auto *key : {"refreshRequired", "recoveryRequired", "sourceRetained"}) {
    if (p_source.contains(key)) {
      if (!p_source.value(key).isBool()) {
        return false;
      }
      p_result.insert(key, p_source.value(key));
    }
  }
  return true;
}

CliResult operationResult(const QJsonObject &record, const QString &p_id,
                          const Mutation *p_mutation) {
  const auto state = record.value("state").toString();
  if ((!p_id.isEmpty() && record.value("id") != p_id) || !record.value("committed").isBool() ||
      !record.value("saved").isBool()) {
    return unknownOutcome(p_id);
  }
  const bool committed = record.value("committed").toBool();
  const bool saved = record.value("saved").toBool();
  if (state == "pending" || state == "running") {
    if (committed || saved || record.contains("error") || record.contains("completedAt")) {
      return unknownOutcome(p_id);
    }
    return pending(p_id, state);
  }
  QJsonObject resource;
  if ((state != "succeeded" && state != "failed" && state != "cancelled") ||
      !record.value("resource").isObject() ||
      !resourceFacts(record.value("resource").toObject(), resource) ||
      (p_mutation && !p_mutation->notebookId.isEmpty() &&
       resource.contains(QLatin1String(vxcore::kJsonKeyNotebookId)) &&
       resource.value(QLatin1String(vxcore::kJsonKeyNotebookId)) != p_mutation->notebookId) ||
      (p_mutation && p_mutation->management && p_mutation->notebookId.isEmpty() &&
       resource.contains("id") && resource.contains(QLatin1String(vxcore::kJsonKeyNotebookId)) &&
       resource.value("id") != resource.value(QLatin1String(vxcore::kJsonKeyNotebookId))) ||
      (p_mutation && !p_mutation->nodeId.isEmpty() && resource.contains("id") &&
       resource.value("id") != p_mutation->nodeId)) {
    return unknownOutcome(p_id);
  }
  QJsonObject operation{
      {"state", state}, {"committed", committed}, {"saved", saved}, {"resource", resource}};
  if (!p_id.isEmpty())
    operation.insert("id", p_id);
  const bool recovery = resource.value("recoveryRequired").toBool();
  const bool retained = resource.value("sourceRetained").toBool();
  if (state == "succeeded") {
    if (record.contains("error") || !resource.contains("id") ||
        !resource.contains(QLatin1String(vxcore::kJsonKeyNotebookId))) {
      return unknownOutcome(p_id);
    }
    if (!committed || !saved || recovery || retained) {
      return {operation, 10, "incomplete_write",
              "Check the affected resources. Do not replay the write."};
    }
    return {operation};
  }
  const auto error = record.value("error").toObject();
  const int httpStatus = error.value("status").toInt();
  const auto code = error.value("code").toString();
  static const QRegularExpression safeCode(R"(\A[a-z][a-z0-9_]{0,63}\z)");
  if (httpStatus < 400 || httpStatus > 599 || !safeCode.match(code).hasMatch()) {
    return unknownOutcome(p_id);
  }
  operation.insert("error", QJsonObject{{"status", httpStatus}, {"code", code}});
  auto result = apiFailure(httpStatus, code);
  result.code = code;
  result.data = operation;
  if (committed || saved || recovery || retained) {
    result.exitCode = 10;
    result.message =
        "The write failed after making changes or requires recovery. Do not replay it.";
  }
  return result;
}
CliResult status(NotebookClient &p_client, const QString &p_id, const Mutation *p_mutation) {
  auto response = p_client.request("/operations/" + p_id);
  if (response.exitCode) {
    if (response.code == "operation_gone") {
      response.data = unknownOutcome(p_id).data;
      return response;
    }
    // A polling failure after admission does not undo the accepted write.
    if (!p_mutation) {
      return response;
    }
    auto interrupted = unknownOutcome(p_id);
    interrupted.code = "poll_interrupted";
    return interrupted;
  }
  return operationResult(response.data, p_id, p_mutation);
}

} // namespace

CliResult vnotex::getOperation(NotebookClient &p_client, const QString &p_id) {
  return status(p_client, p_id, nullptr);
}

CliResult vnotex::executeMutation(NotebookClient &p_client, const Mutation &p_mutation) {
  const auto admission = p_client.submit(p_mutation);
  if (admission.exitCode) {
    return admission;
  }
  const auto &accepted = admission.data;
  if (p_client.synchronousWrites())
    return operationResult(accepted, {}, &p_mutation);
  const auto id = accepted.value("id").toString();
  if (!validOperationId(id)) {
    return unknownOutcome();
  }
  if (!id.startsWith(p_client.instanceId() + '.') || accepted.size() != 4 ||
      accepted.value("state") != "pending" || accepted.value("committed") != QJsonValue(false) ||
      accepted.value("saved") != QJsonValue(false)) {
    return unknownOutcome(id);
  }
  // Derive the same-origin polling path from the validated operation ID, never a redirect.
  int delay = 25;
  for (;;) {
    auto result = status(p_client, id, &p_mutation);
    const auto state = result.data.value("state").toString();
    if ((state != "pending" && state != "running") || p_client.remainingMs() <= delay) {
      return result;
    }
    QThread::msleep(delay);
    delay = qMin(250, 2 * delay);
  }
}
