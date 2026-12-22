#include "httpclient.h"

#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTimer>
#include <cstring>

#include "commandline.h"
#include "operations.h"
#include "output.h"

using namespace vnotex;

namespace {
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

HttpClient::HttpClient(const QString &p_base, const QByteArray &p_token)
    : m_base(p_base), m_token(p_token) {
  m_manager.setProxy(QNetworkProxy::NoProxy);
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
  const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  if (status == (p_mutation ? 202 : 200) &&
      (reply->error() != QNetworkReply::NoError ||
       reply->header(QNetworkRequest::ContentTypeHeader)
               .toString()
               .section(';', 0, 0)
               .trimmed()
               .compare("application/json", Qt::CaseInsensitive) != 0)) {
    return p_mutation ? unknownOutcome() : invalidResponse();
  }
  return decode(status, body, p_mutation != nullptr, m_token);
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

  HttpClient client(base, token);
  auto result = client.execute(p_options);
  // A token split across content pages cannot be detected on either page alone.
  if (p_options.action == CommandLine::Action::ReadNote &&
      result.data.value("text").toString().contains(QString::fromLatin1(token.sliced(33)))) {
    return invalidResponse();
  }
  return result;
}
