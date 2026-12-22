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

#include "commandline.h"
#include "output.h"

using namespace vnotex;

namespace {
constexpr qsizetype c_maxResponseBytes = 1024 * 1024;

} // namespace

CliResult vnotex::invalidResponse() {
  return {{}, 1, "invalid_response", "Invalid VNote API response."};
}

namespace {

CliResult httpFailure(int p_status, const QByteArray &p_body) {
  // Never forward arbitrary server text, response bodies or network diagnostics.
  switch (p_status) {
  case 400:
    return {{}, 2, "invalid_request", "The API rejected the request parameters."};
  case 401:
    return {{}, 3, "invalid_token", "A valid client token is required."};
  case 403:
    return {{}, 4, "permission_denied", "The client token does not grant this action."};
  case 404:
    return {{}, 5, "not_found", "The requested resource was not found."};
  case 409:
    return {{}, 6, "conflict", "The request conflicts with the current notebook state."};
  case 412:
    return {{}, 6, "precondition_failed", "The requested snapshot has changed."};
  case 413:
    return {{}, 8, "too_large", "The requested data exceeds the VNote API limit."};
  case 422:
    return {{}, 8, "unsupported_resource", "This resource is protected or unsupported."};
  case 503: {
    const auto problem = QJsonDocument::fromJson(p_body).object();
    if (problem.value("status").toInt() == p_status &&
        problem.value("code").toString() == "deadline_exceeded") {
      return {{}, 9, "deadline_exceeded", "The VNote backend request timed out."};
    }
    [[fallthrough]];
  }
  case 0:
  case 429:
    return {{}, 7, "unavailable", "VNote HTTP API is unavailable or busy."};
  default:
    return invalidResponse();
  }
}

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
  if (!p_searchBody.isEmpty()) {
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  }
  auto *reply =
      p_searchBody.isEmpty() ? m_manager.get(request) : m_manager.post(request, p_searchBody);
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
    return {{}, 9, "deadline_exceeded", "The VNote HTTP request timed out."};
  }
  if (tooLarge) {
    return {{}, 1, "response_too_large", "VNote API response exceeds 1 MiB."};
  }
  m_remainingBytes -= body.size();
  if (m_remainingBytes < 0) {
    return {{}, 8, "too_large", "The command exceeded its total response limit."};
  }
  const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  if (status != 200) {
    return httpFailure(status, body);
  }
  if (reply->error() != QNetworkReply::NoError ||
      reply->header(QNetworkRequest::ContentTypeHeader)
              .toString()
              .section(';', 0, 0)
              .trimmed()
              .compare("application/json", Qt::CaseInsensitive) != 0) {
    return invalidResponse();
  }
  const auto doc = QJsonDocument::fromJson(body);
  // Refuse a reflected credential, including JSON-escaped representations.
  const auto secret = QByteArrayView(m_token).sliced(33);
  if (!doc.isObject() || QByteArrayView(body).contains(secret) ||
      (body.contains("\\u") &&
       QByteArrayView(doc.toJson(QJsonDocument::Compact)).contains(secret))) {
    return invalidResponse();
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
  const bool doctor = p_options.action == CommandLine::Action::Doctor;
  const bool list = p_options.action == CommandLine::Action::ListNotebooks;
  QJsonArray notebooks;
  if (doctor || list || p_options.action == CommandLine::Action::NotebookInfo ||
      !p_options.notebookName.isEmpty() ||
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
  auto result = runReadCommand(client, p_options, notebooks);
  // A token split across content pages cannot be detected on either page alone.
  if (p_options.action == CommandLine::Action::ReadNote &&
      result.data.value("text").toString().contains(QString::fromLatin1(token.sliced(33)))) {
    return invalidResponse();
  }
  return result;
}
