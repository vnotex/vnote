#include "httpclient.h"

#include <QDeadlineTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTimer>
#include <cstdio>
#include <cstring>

#include "commandline.h"
#include "operations.h"
#include "output.h"

using namespace vnotex;

namespace {
constexpr qsizetype c_maxResponseBytes = 1024 * 1024;

// Qt may retry a request on a closed keep-alive connection. A mutation must
// never be replayed, even when the peer closes before returning its 202.
class SingleUseUpload final : public QIODevice {
public:
  explicit SingleUseUpload(const QByteArray &p_data) : m_payload(p_data) {
    open(QIODevice::ReadOnly | QIODevice::Unbuffered);
  }
  bool isSequential() const override { return true; }
  bool reset() override { return false; }
  qint64 bytesAvailable() const override {
    return m_payload.size() - m_offset + QIODevice::bytesAvailable();
  }

protected:
  qint64 readData(char *p_data, qint64 p_size) override {
    const auto length = qMin<qint64>(p_size, m_payload.size() - m_offset);
    if (length > 0) {
      std::memcpy(p_data, m_payload.constData() + m_offset, static_cast<size_t>(length));
      m_offset += length;
    }
    return length;
  }
  qint64 writeData(const char *, qint64) override { return -1; }

private:
  const QByteArray m_payload;
  qsizetype m_offset = 0;
};

} // namespace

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
      return {{}, 6, p_code, "A note with that name already exists."};
    }
    return {{}, 6, "conflict", "The request conflicts with the current notebook state."};
  case 410:
    return {{},
            10,
            "operation_gone",
            "Operation is no longer available. Reconcile the note before writing again."};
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
    return {{}, 7, "unavailable", "VNote HTTP API is unavailable or busy."};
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
        !book.value("readOnly").isBool() || caps.size() != 3 || !caps.value("read").isBool() ||
        !caps.value("write").isBool() || !caps.value("trash").isBool()) {
      return false;
    }
  }
  return true;
}

} // namespace

HttpClient::HttpClient(const QString &p_base, const QByteArray &p_token, int p_timeoutSeconds)
    : m_base(p_base), m_token(p_token), m_deadline(p_timeoutSeconds * 1000, Qt::PreciseTimer) {
  m_manager.setProxy(QNetworkProxy::NoProxy);
}

CliResult HttpClient::request(const QString &p_path, const QByteArray &p_searchBody) {
  return send(p_path, p_searchBody, nullptr);
}

void HttpClient::setServerInfo(const QJsonObject &p_info) {
  m_instanceId = p_info.value("instanceId").toString();
  m_bodyLimit = qMin<qint64>(
      c_maxResponseBytes, p_info.value("limits").toObject().value("requestBodyBytes").toInteger());
}

CliResult HttpClient::submit(const Mutation &p_mutation) {
  if (p_mutation.body.size() > m_bodyLimit) {
    return {{}, 8, "too_large", "The encoded write exceeds the server request limit."};
  }
  QString path = "/notebooks/" + p_mutation.notebookId + "/notes";
  if (!p_mutation.nodeId.isEmpty()) {
    path += '/' + p_mutation.nodeId + p_mutation.suffix;
  }
  return send(path, p_mutation.body, &p_mutation);
}

CliResult HttpClient::send(const QString &p_path, const QByteArray &p_body,
                           const Mutation *p_mutation) {
  if (m_deadline.hasExpired()) {
    return {{}, 9, "deadline_exceeded", "The VNote HTTP request timed out."};
  }
  const QUrl url(m_base + p_path, QUrl::StrictMode);
  QNetworkRequest request(url);
  // The desktop checks the literal Host including the port, even for port 80.
  request.setRawHeader("Host", url.authority().toLatin1());
  request.setRawHeader("Authorization", "Bearer " + m_token);
  request.setRawHeader("Accept-Encoding", "identity");
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::ManualRedirectPolicy);
  request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
  request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);

  QEventLoop loop;
  QTimer timeout;
  timeout.setSingleShot(true);
  timeout.setTimerType(Qt::PreciseTimer);
  QByteArray body;
  bool tooLarge = false;
  if (!p_body.isEmpty()) {
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  }
  QNetworkReply *reply = nullptr;
  if (p_mutation) {
    if (!p_mutation->version.isEmpty()) {
      request.setRawHeader("If-Match", '"' + p_mutation->version.toLatin1() + '"');
    }
    request.setHeader(QNetworkRequest::ContentLengthHeader, p_body.size());
    request.setAttribute(QNetworkRequest::DoNotBufferUploadDataAttribute, true);
    request.setRawHeader("Connection", "close");
    auto *upload = new SingleUseUpload(p_body);
    reply = m_manager.sendCustomRequest(request, p_mutation->method, upload);
    upload->setParent(reply);
  } else {
    reply = p_body.isEmpty() ? m_manager.get(request) : m_manager.post(request, p_body);
  }
  const auto cleanup = qScopeGuard([reply] { reply->deleteLater(); });
  reply->setReadBufferSize(64 * 1024);
  QObject::connect(&timeout, &QTimer::timeout, reply, &QNetworkReply::abort);
  QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  QObject::connect(reply, &QNetworkReply::metaDataChanged, &loop, [&] {
    if (reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > c_maxResponseBytes) {
      tooLarge = true;
      reply->abort();
    }
  });
  QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
    const auto available = reply->bytesAvailable();
    if (available > c_maxResponseBytes - body.size()) {
      tooLarge = true;
      reply->abort();
      return;
    }
    body += reply->read(available);
  });
  timeout.start(static_cast<int>(m_deadline.remainingTime()));
  if (!reply->isFinished()) {
    loop.exec();
  }
  if (!timeout.isActive() || m_deadline.hasExpired()) {
    if (p_mutation) {
      return unknownOutcome();
    }
    return {{}, 9, "deadline_exceeded", "The VNote HTTP request timed out."};
  }
  if (tooLarge) {
    if (p_mutation) {
      return unknownOutcome();
    }
    return {{}, 1, "response_too_large", "VNote API response exceeds 1 MiB."};
  }
  m_remainingBytes -= body.size();
  if (m_remainingBytes < 0) {
    if (p_mutation) {
      return unknownOutcome();
    }
    return {{}, 8, "too_large", "The command exceeded its total response limit."};
  }
  const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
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
  if (reply->error() != QNetworkReply::NoError ||
      reply->header(QNetworkRequest::ContentTypeHeader)
              .toString()
              .section(';', 0, 0)
              .trimmed()
              .compare("application/json", Qt::CaseInsensitive) != 0) {
    return p_mutation ? unknownOutcome() : invalidResponse();
  }
  const auto doc = QJsonDocument::fromJson(body);
  // Refuse a reflected credential, including JSON-escaped representations.
  const auto secret = QByteArrayView(m_token).sliced(33);
  if (!doc.isObject() || QByteArrayView(body).contains(secret) ||
      (body.contains("\\u") &&
       QByteArrayView(doc.toJson(QJsonDocument::Compact)).contains(secret))) {
    return p_mutation ? unknownOutcome() : invalidResponse();
  }
  return {doc.object()};
}

CliResult vnotex::runHttpCommand(const CommandLine &p_options) {
  const auto base = qEnvironmentVariable("VNOTE_API_URL", "http://127.0.0.1:18765/api/v1");
  // Validate the literal input before QUrl can normalize alternate address spellings.
  static const QRegularExpression endpoint(
      R"(\Ahttp://(?:127\.0\.0\.1|\[::1\]):([1-9][0-9]{0,4})/api/v1\z)");
  if (!endpoint.match(base).captured(1).toUShort()) {
    return {{},
            2,
            "invalid_endpoint",
            "VNOTE_API_URL must be http://127.0.0.1:PORT/api/v1 or http://[::1]:PORT/api/v1."};
  }
  const auto token = qgetenv("VNOTE_API_TOKEN");
  static const QRegularExpression bearer(R"(\A[0-9a-f]{32}\.[A-Za-z0-9_-]{43}\z)");
  if (!bearer.match(QString::fromLatin1(token)).hasMatch()) {
    return {{}, 3, "invalid_token", "Set VNOTE_API_TOKEN to a valid VNote client token."};
  }

  // Finish reading the local input before resolving names or starting the HTTP deadline.
  CliResult input;
  if (p_options.hasInput()) {
    input = loadWriteInput(p_options);
    if (input.exitCode) {
      return input;
    }
  }
  HttpClient client(base, token, p_options.timeoutSeconds);
  if (p_options.verbose) {
    std::fputs("Checking VNote API version\n", stderr);
  }
  auto info = client.request("/info");
  if (info.exitCode) {
    return info;
  }
  const auto version = info.data.value("apiVersion");
  if (!version.isString()) {
    return invalidResponse();
  }
  if (version.toString() != "1") {
    return {{}, 8, "unsupported_api", "The server does not support VNote HTTP API v1."};
  }
  if (!validInfo(info.data)) {
    return invalidResponse();
  }
  if (p_options.action == CommandLine::Action::Info) {
    return info;
  }
  client.setServerInfo(info.data);
  if (p_options.action == CommandLine::Action::GetOperation) {
    return getOperation(client, p_options.operationId);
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
    auto books = client.request("/notebooks");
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
  if (p_options.mutates()) {
    return runWriteCommand(client, p_options, notebooks, input.data);
  }
  auto result = runReadCommand(client, p_options, notebooks);
  // A token split across content pages cannot be detected on either page alone.
  if (p_options.action == CommandLine::Action::ReadNote &&
      result.data.value("text").toString().contains(QString::fromLatin1(token.sliced(33)))) {
    return invalidResponse();
  }
  return result;
}
