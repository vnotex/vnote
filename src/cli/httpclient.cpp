#include "httpclient.h"

#include <QEventLoop>
#include <QMessageAuthenticationCode>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>
#include <cstring>

#include "commandline.h"
#include "operations.h"
#include "output.h"
#include <core/storageownership.h>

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

// The embedded server always frames JSON with Content-Length. Accept only
// that bounded subset; never follow redirects, reconnect or retry a write.
struct DesktopResponse {
  int status = 0;
  QByteArray type, proof, body;

  bool read(QTcpSocket &p_socket, QDeadlineTimer p_deadline, qsizetype p_limit) {
    const auto wait = [&] {
      return !p_deadline.hasExpired() && p_socket.waitForReadyRead(int(p_deadline.remainingTime()));
    };
    qsizetype budget = 16384;
    qint64 length = -1;
    for (;;) {
      while (!p_socket.canReadLine()) {
        if (p_socket.bytesAvailable() >= budget || !wait())
          return false;
      }
      const auto line = p_socket.readLine(budget);
      budget -= line.size();
      if (budget <= 0 || !line.endsWith("\r\n"))
        return false;
      if (!status) {
        if (!line.startsWith("HTTP/1.1 ") || line.size() < 15 || line.at(12) != ' ')
          return false;
        status = line.mid(9, 3).toInt();
        if (status < 200 || status > 599)
          return false;
        continue;
      }
      if (line == "\r\n")
        break;
      const auto colon = line.indexOf(':');
      if (colon <= 0 || line.front() == ' ' || line.front() == '\t')
        return false;
      const auto name = line.first(colon).toLower();
      const auto value = line.sliced(colon + 1).trimmed();
      if (name == "content-length") {
        bool ok = false;
        if (length >= 0)
          return false;
        length = value.toLongLong(&ok);
        if (!ok || length < 0 || length > p_limit)
          return false;
      } else if (name == "transfer-encoding" || name == "content-encoding") {
        return false;
      } else if (name == "content-type") {
        type = value.toLower();
      } else if (name == "x-vnote-proof") {
        proof = value;
      }
    }
    if (status == 204)
      return length <= 0 && !p_socket.bytesAvailable() && !p_deadline.hasExpired();
    if (length < 0)
      return false;
    body.reserve(length);
    while (body.size() < length) {
      if (!p_socket.bytesAvailable() && !wait())
        return false;
      const auto part = p_socket.read(length - body.size());
      if (part.isEmpty())
        return false;
      body += part;
    }
    return !p_deadline.hasExpired() && !p_socket.bytesAvailable();
  }
};

} // namespace

HttpClient::HttpClient(const QString &p_base, const QByteArray &p_token,
                       const StorageOwnership *p_profile, const QByteArray &p_endpoint)
    : m_base(p_base), m_token(p_token), m_profile(p_profile), m_endpoint(p_endpoint) {
  m_manager.setProxy(QNetworkProxy::NoProxy);
}

CliResult HttpClient::sendBound(const QUrl &p_url, const QByteArray &p_body,
                                const Mutation *p_mutation) {
  const auto unavailable = [&] {
    return apiFailure(503, m_deadline.hasExpired() ? "deadline_exceeded" : "unavailable");
  };
  const auto instance = m_profile ? m_endpoint.mid(m_base.size() + 1, 32) : instanceId().toLatin1();
  const auto host = p_url.authority().toLatin1();
  QTcpSocket socket;
  socket.setProxy(QNetworkProxy::NoProxy);
  socket.setReadBufferSize(64 * 1024);
  socket.connectToHost(QHostAddress(p_url.host()), quint16(p_url.port()));
  if (!socket.waitForConnected(int(m_deadline.remainingTime())))
    return unavailable();
  if (m_profile) {
    const auto key = QByteArray::fromHex(m_endpoint.last(64));
    const auto challenge = QUuid::createUuid().toByteArray(QUuid::Id128);
    const auto mac = [&](const QByteArray &role) {
      return QMessageAuthenticationCode::hash(role + challenge + instance, key,
                                              QCryptographicHash::Sha256)
          .toHex();
    };
    const auto probe = "OPTIONS /api/v1/info HTTP/1.1\r\nHost: " + host +
                       "\r\nAuthorization: VNote-Probe " + challenge + mac("client") + "\r\n\r\n";
    DesktopResponse handshake;
    if (socket.write(probe) != probe.size() || !handshake.read(socket, m_deadline, 0) ||
        handshake.status != 204 || handshake.proof != mac("server") ||
        m_profile->advertisedEndpoint() != m_endpoint || m_deadline.hasExpired())
      return unavailable();
  }

  // Never let the transport reconnect a verified socket or replay a bodyless DELETE.
  const auto method =
      p_mutation ? p_mutation->method : QByteArray(p_body.isEmpty() ? "GET" : "POST");
  auto headers = method + ' ' + p_url.toEncoded(QUrl::RemoveScheme | QUrl::RemoveAuthority) +
                 " HTTP/1.1\r\nHost: " + host + "\r\nX-VNote-Instance: " + instance +
                 "\r\nAuthorization: Bearer " + m_token + "\r\nConnection: close\r\n";
  if (p_mutation && !p_mutation->version.isEmpty())
    headers += "If-Match: \"" + p_mutation->version.toLatin1() + "\"\r\n";
  if (!p_body.isEmpty())
    headers +=
        "Content-Type: application/json\r\nContent-Length: " + QByteArray::number(p_body.size()) +
        "\r\n";
  headers += "\r\n";
  DesktopResponse response;
  if (socket.write(headers) != headers.size() ||
      (!p_body.isEmpty() && socket.write(p_body) != p_body.size()) ||
      !response.read(socket, m_deadline, c_maxResponseBytes))
    return p_mutation ? unknownOutcome() : unavailable();
  if (response.status == (p_mutation ? 202 : 200) && response.type != "application/json")
    return p_mutation ? unknownOutcome() : invalidResponse();
  auto result = decode(response.status, response.body, p_mutation != nullptr, m_token);
  if (m_profile && !result.exitCode && p_url.path() == "/api/v1/info" &&
      result.data.value("instanceId").toString().toLatin1() != instance)
    return unavailable();
  return result;
}

CliResult HttpClient::send(const QString &p_path, const QByteArray &p_body,
                           const Mutation *p_mutation) {
  if (m_deadline.hasExpired()) {
    return {{}, 9, "deadline_exceeded", "The VNote HTTP request timed out."};
  }
  if (m_profile && m_profile->advertisedEndpoint() != m_endpoint)
    return apiFailure(503, "unavailable");
  const QUrl url(m_base + p_path, QUrl::StrictMode);
  if (m_profile || (p_mutation && p_mutation->method == "DELETE"))
    return sendBound(url, p_body, p_mutation);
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

CliResult vnotex::runHttpCommand(const CommandLine &p_options, const StorageOwnership *p_profile) {
  const auto advertised = p_profile ? p_profile->advertisedEndpoint() : QByteArray();
  const auto base = p_profile
                        ? QString::fromLatin1(advertised).section('\n', 0, 0)
                        : qEnvironmentVariable("VNOTE_API_URL", "http://127.0.0.1:18765/api/v1");
  // Validate the literal input before QUrl can normalize alternate address spellings.
  static const QRegularExpression endpoint(
      R"(\Ahttp://(?:127\.0\.0\.1|\[::1\]):([1-9][0-9]{0,4})/api/v1\z)");
  const bool validBase = endpoint.match(base).captured(1).toUShort() != 0;
  if (!p_profile && !validBase) {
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

  static const QRegularExpression binding(R"(\A[0-9a-f]{32}\n[0-9a-f]{64}\z)");
  if (p_profile &&
      (!validBase || advertised.size() != base.size() + 98 ||
       !binding.match(QString::fromLatin1(advertised.sliced(base.size() + 1))).hasMatch()))
    return {{}, 7, "unavailable", "The desktop HTTP API is not available for this profile."};
  HttpClient client(base, token, p_profile, advertised);
  auto result = client.execute(p_options);
  // A token split across content pages cannot be detected on either page alone.
  if (p_options.action == CommandLine::Action::ReadNote &&
      result.data.value("text").toString().contains(QString::fromLatin1(token.sliced(33)))) {
    return invalidResponse();
  }
  return result;
}
