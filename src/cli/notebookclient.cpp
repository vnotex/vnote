#include "notebookclient.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <cstdio>

#include "commandline.h"
#include "operations.h"
#include "output.h"
#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

CliResult vnotex::invalidResponse() {
  return {{}, 1, "invalid_response", "Invalid VNote API response."};
}

CliResult vnotex::apiFailure(int p_status, const QString &p_code) {
  // Never forward arbitrary server text, response bodies or network diagnostics.
  switch (p_status) {
  case 400:
    return {{}, 2, "invalid_request", "The API rejected the request parameters."};
  case 401:
    return {{}, 3, "invalid_token", "A valid client token is required."};
  case 403:
    if (p_code == "read_only") {
      return {{}, 4, p_code, "The selected notebook or note is read-only."};
    }
    return {{}, 4, "permission_denied", "The client token does not grant this action."};
  case 404:
    return {{}, 5, "not_found", "The requested resource was not found."};
  case 409:
    if (p_code == "unsaved_changes") {
      return {{}, 6, p_code, "Resolve unsaved editor changes before writing."};
    }
    if (p_code == "name_conflict") {
      return {{}, 6, p_code, "An entry with that name already exists."};
    }
    if (p_code == "recovery_required") {
      return {{}, 6, p_code, "Open VNote to resolve pending recovery before writing."};
    }
    return {{}, 6, "conflict", "The request conflicts with the current notebook state."};
  case 410:
    return {{},
            10,
            "operation_gone",
            "Operation is no longer available. Reconcile the resource before writing again."};
  case 412:
    return {{}, 6, "precondition_failed", "The requested snapshot has changed."};
  case 413:
    return {{}, 8, "too_large", "The requested data exceeds the VNote API limit."};
  case 422:
    return {{}, 8, "unsupported_resource", "This resource is protected or unsupported."};
  case 428:
    return {{}, 2, "precondition_required", "A current resource version is required."};
  case 500:
    return {{}, 1, "operation_failed", "The VNote operation failed."};
  case 503:
    if (p_code == "deadline_exceeded") {
      return {{}, 9, "deadline_exceeded", "The VNote backend request timed out."};
    }
    [[fallthrough]];
  case 0:
  case 429:
    return {{}, 7, "unavailable", "VNote API is unavailable or busy."};
  default:
    return invalidResponse();
  }
}

namespace {

bool validInfo(const QJsonObject &p_info) {
  static const QRegularExpression instance(R"(\A[0-9a-f]{32}\z)");
  static const QStringList capabilities{"savedContent", "liveContent", "search", "create",
                                        "replace",      "append",      "rename", "trash"};
  static const QStringList limits{"requestBodyBytes",
                                  "listItems",
                                  "searchItems",
                                  "contentBytes",
                                  "backendDeadlineSeconds",
                                  "activeOperations",
                                  "activeOperationsPerToken",
                                  "retainedOperations",
                                  "operationRetentionSeconds",
                                  "activeAndQueuedSearches"};
  if (p_info.size() != 4 || !instance.match(p_info.value("instanceId").toString()).hasMatch() ||
      !p_info.value("capabilities").isArray()) {
    return false;
  }
  for (const auto &value : p_info.value("capabilities").toArray()) {
    if (!capabilities.contains(value.toString())) {
      return false;
    }
  }
  const auto bounds = p_info.value("limits").toObject();
  for (const auto &key : limits) {
    if (bounds.value(key).toInteger() < 1) {
      return false;
    }
  }
  return bounds.size() == limits.size();
}

bool validNotebooks(const QJsonObject &p_data) {
  if (p_data.size() != 1 || !p_data.value("items").isArray()) {
    return false;
  }
  for (const auto &item : p_data.value("items").toArray()) {
    const auto book = item.toObject();
    const auto caps = book.value("capabilities").toObject();
    const auto notebookId = book.value("id").toString();
    if (book.size() != 4 || !isCliId(notebookId) || !book.value("name").isString() ||
        !book.value(QLatin1String(vxcore::kJsonKeyReadOnly)).isBool() || caps.size() != 3 ||
        !caps.value("read").isBool() || !caps.value("write").isBool() ||
        !caps.value("trash").isBool()) {
      return false;
    }
  }
  return true;
}

} // namespace

CliResult NotebookClient::request(const QString &p_path, const QByteArray &p_searchBody) {
  return send(p_path, p_searchBody, nullptr);
}

CliResult NotebookClient::submit(const Mutation &p_mutation) {
  if (p_mutation.body.size() > m_bodyLimit) {
    return {{}, 8, "too_large", "The encoded write exceeds the server request limit."};
  }
  if (p_mutation.management) {
    return send("/owner", p_mutation.body, &p_mutation);
  }
  QString path = "/notebooks/" + p_mutation.notebookId + "/notes";
  if (!p_mutation.nodeId.isEmpty()) {
    path += '/' + p_mutation.nodeId + p_mutation.suffix;
  }
  return send(path, p_mutation.body, &p_mutation);
}

CliResult NotebookClient::decode(int status, const QByteArray &body, bool p_mutation,
                                 const QByteArray &p_token) {
  m_remainingBytes -= body.size();
  if (m_remainingBytes < 0) {
    if (p_mutation) {
      return unknownOutcome();
    }
    return {{}, 8, "too_large", "The command exceeded its total response limit."};
  }
  if (status != (p_mutation ? 202 : 200)) {
    const auto problem = QJsonDocument::fromJson(body).object();
    const auto code =
        problem.value("status").toInt() == status ? problem.value("code").toString() : QString();
    // Only an explicit admission rejection proves a write did not start.
    if (p_mutation && !((status >= 400 && status < 500) || (status == 503 && code == "stopping"))) {
      return unknownOutcome();
    }
    return apiFailure(status, code);
  }
  const auto doc = QJsonDocument::fromJson(body);
  if (!doc.isObject()) {
    return p_mutation ? unknownOutcome() : invalidResponse();
  }
  if (!p_token.isEmpty()) {
    // Refuse a reflected credential, including JSON-escaped representations.
    const auto secret = QByteArrayView(p_token).sliced(33);
    if (QByteArrayView(body).contains(secret) ||
        (body.contains("\\u") &&
         QByteArrayView(doc.toJson(QJsonDocument::Compact)).contains(secret))) {
      return p_mutation ? unknownOutcome() : invalidResponse();
    }
  }
  return {doc.object()};
}

CliResult NotebookClient::execute(const CommandLine &p_options) {
  if (p_options.management() &&
      (p_options.restricted || p_options.backend == CommandLine::Backend::Http)) {
    return apiFailure(403, "permission_denied");
  }
  if (p_options.action == CommandLine::Action::TrashNote && p_options.restricted &&
      p_options.backend != CommandLine::Backend::Http) {
    return apiFailure(403, "permission_denied");
  }
  m_synchronousWrites = p_options.backend == CommandLine::Backend::Local;
  m_deadline = p_options.deadline;
  if (m_deadline.hasExpired())
    return apiFailure(503, "deadline_exceeded");
  if (p_options.verbose) {
    std::fputs("Checking VNote API version\n", stderr);
  }
  auto info = request("/info");
  if (info.exitCode) {
    return info;
  }
  const auto version = info.data.value("apiVersion");
  if (!version.isString()) {
    return invalidResponse();
  }
  if (version.toString() != "1") {
    return {{}, 8, "unsupported_api", "The server does not support VNote API v1."};
  }
  if (!validInfo(info.data)) {
    return invalidResponse();
  }
  if (p_options.action == CommandLine::Action::Info) {
    return info;
  }
  m_instanceId = info.data.value("instanceId").toString();
  m_bodyLimit =
      qMin<qint64>(c_maxResponseBytes,
                   info.data.value("limits").toObject().value("requestBodyBytes").toInteger());
  if (p_options.action == CommandLine::Action::GetOperation) {
    return getOperation(*this, p_options.operationId);
  }
  const bool doctor = p_options.action == CommandLine::Action::Doctor;
  const bool list = p_options.action == CommandLine::Action::ListNotebooks;
  QJsonArray notebooks;
  if (doctor || list || p_options.action == CommandLine::Action::NotebookInfo ||
      !p_options.notebookName.isEmpty() ||
      (p_options.action == CommandLine::Action::CreateNote && p_options.hasInput()) ||
      (p_options.action == CommandLine::Action::Search && p_options.notebookId.isEmpty())) {
    if (p_options.verbose) {
      std::fputs("Listing granted open notebooks\n", stderr);
    }
    auto books = request("/notebooks");
    if (books.exitCode) {
      return books;
    }
    if (!validNotebooks(books.data)) {
      return invalidResponse();
    }
    if (list) {
      return books;
    }
    notebooks = books.data.value("items").toArray();
    if (doctor) {
      return {QJsonObject{{"apiVersion", version},
                          {"instanceId", info.data.value("instanceId")},
                          {"visibleNotebookCount", notebooks.size()}}};
    }
  }
  if (p_options.management()) {
    return runManagementCommand(*this, p_options, notebooks);
  }
  if (p_options.mutates()) {
    return runWriteCommand(*this, p_options, notebooks, p_options.input);
  }
  return runReadCommand(*this, p_options, notebooks);
}
