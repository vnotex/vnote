#include "httpclient.h"

#include <QDeadlineTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
#include <cstdio>

#include "commandline.h"
#include "output.h"

using namespace vnotex;

namespace {
constexpr qsizetype c_maxResponseBytes = 1024 * 1024;

CliResult invalidResponse() { return {{}, 1, "invalid_response", "Invalid VNote API response."}; }

CliResult httpFailure(int p_status, const QByteArray &p_body) {
  // Never forward arbitrary server text, response bodies or network diagnostics.
  switch (p_status) {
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

bool validNotebooks(const QJsonObject &p_data, const QString &p_secret) {
  static const QRegularExpression id(R"(\A[A-Za-z0-9_-]{1,128}\z)");
  if (p_data.size() != 1 || !p_data.value("items").isArray()) {
    return false;
  }
  for (const auto &item : p_data.value("items").toArray()) {
    const auto book = item.toObject();
    const auto caps = book.value("capabilities").toObject();
    const auto notebookId = book.value("id").toString();
    if (book.size() != 4 || !id.match(notebookId).hasMatch() || !book.value("name").isString() ||
        !book.value("readOnly").isBool() || caps.size() != 3 || !caps.value("read").isBool() ||
        !caps.value("write").isBool() || !caps.value("trash").isBool() ||
        notebookId.contains(p_secret) || book.value("name").toString().contains(p_secret)) {
      return false;
    }
  }
  return true;
}

CliResult get(QNetworkAccessManager &p_manager, const QUrl &p_url, const QByteArray &p_token,
              QDeadlineTimer p_deadline) {
  if (p_deadline.hasExpired()) {
    return {{}, 9, "deadline_exceeded", "The VNote HTTP request timed out."};
  }
  QNetworkRequest request(p_url);
  // The desktop checks the literal Host including the port, even for port 80.
  request.setRawHeader("Host", p_url.authority().toLatin1());
  request.setRawHeader("Authorization", "Bearer " + p_token);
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
  auto *reply = p_manager.get(request);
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
  timeout.start(static_cast<int>(p_deadline.remainingTime()));
  if (!reply->isFinished()) {
    loop.exec();
  }
  if (!timeout.isActive() || p_deadline.hasExpired()) {
    return {{}, 9, "deadline_exceeded", "The VNote HTTP request timed out."};
  }
  if (tooLarge) {
    return {{}, 1, "response_too_large", "VNote API response exceeds 1 MiB."};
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
  if (!doc.isObject()) {
    return invalidResponse();
  }
  return {doc.object()};
}
} // namespace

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

  const QDeadlineTimer deadline(p_options.timeoutSeconds * 1000, Qt::PreciseTimer);
  QNetworkAccessManager manager;
  manager.setProxy(QNetworkProxy::NoProxy);
  if (p_options.verbose) {
    std::fputs("Checking VNote API version\n", stderr);
  }
  auto info = get(manager, QUrl(base + "/info"), token, deadline);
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
  if (p_options.verbose) {
    std::fputs("Listing granted open notebooks\n", stderr);
  }
  auto books = get(manager, QUrl(base + "/notebooks"), token, deadline);
  if (!books.exitCode && !validNotebooks(books.data, QString::fromLatin1(token.sliced(33)))) {
    return invalidResponse();
  }
  return books;
}
