#include "owneripcserver.h"

#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QScopedValueRollback>
#include <QTimer>
#include <QUuid>
#include <algorithm>

#include "peer.h"
#include "protocol.h"
#include <api/apioperations.h>
#include <api/apiprotocol.h>
#include <api/iapibackend.h>

using namespace vnotex;

namespace {
constexpr int c_maxConnections = 16;
constexpr int c_ioTimeoutMs = 5000;
constexpr int c_readTimeoutMs = 20000;
const QString c_owner = QStringLiteral("local-owner");

QByteArray response(int p_status, const QJsonObject &p_data) {
  auto body = QJsonDocument(p_data).toJson(QJsonDocument::Compact);
  if (body.size() > owneripc::c_maxBody) {
    p_status = 413;
    body = R"({"status":413,"code":"response_too_large"})";
  }
  return owneripc::frame(QByteArray::number(p_status) + '\n' + body);
}

QByteArray failure(int p_status, const QString &p_code) {
  return response(p_status, {{"status", p_status}, {"code", p_code}});
}

QByteArray resultFrame(const ApiResult &p_result) {
  return p_result.error.status ? failure(p_result.error.status, p_result.error.code)
                               : response(200, p_result.data);
}

// Completion can run on a worker and outlive the connection. Only this signal
// crosses threads; disconnecting the receiver drops any later delivery.
class ReadDelivery final : public QObject {
  Q_OBJECT
signals:
  void ready(const QByteArray &p_frame);
};

struct Request {
  QByteArray instance;
  HttpRequest request;
};

bool decode(const QByteArray &p_payload, Request &p_result) {
  if (!p_payload.startsWith("VN1\n")) {
    return false;
  }
  qsizetype pos = 4;
  auto field = [&](QByteArray &p_value, qsizetype p_max) {
    const auto end = p_payload.indexOf('\n', pos);
    if (end < 0 || end - pos > p_max) {
      return false;
    }
    p_value = p_payload.sliced(pos, end - pos);
    pos = end + 1;
    return true;
  };
  auto &request = p_result.request;
  QByteArray version;
  if (!field(p_result.instance, 32) || !field(request.method, 6) || !field(request.target, 4096) ||
      !field(version, 254) || p_payload.size() - pos > owneripc::c_maxBody) {
    return false;
  }
  if (!version.isEmpty()) {
    request.headers.emplaceBack("If-Match", '"' + version + '"');
  }
  if (pos < p_payload.size()) {
    request.body = p_payload.sliced(pos);
    request.headers.emplaceBack("Content-Type", "application/json");
  }
  return true;
}
} // namespace

struct OwnerIpcServer::Impl {
  struct Connection final : QObject {
    Impl &server;
    QLocalSocket *socket;
    QTimer timer;
    owneripc::FrameReader reader;
    std::shared_ptr<std::atomic_bool> cancelled;
    bool dispatched = false;
    bool replied = false;

    Connection(Impl &p_server, QLocalSocket *p_socket)
        : QObject(&p_server.listener), server(p_server), socket(p_socket) {
      socket->setParent(this);
      socket->setReadBufferSize(owneripc::c_maxPayload + 5);
      timer.setSingleShot(true);
      timer.setTimerType(Qt::PreciseTimer);
      connect(&timer, &QTimer::timeout, this, [this] {
        if (cancelled && !replied) {
          cancelled->store(true);
          reply(failure(503, "deadline_exceeded"));
        } else {
          close();
        }
      });
      connect(socket, &QLocalSocket::disconnected, this, [this] { close(); });
      connect(socket, &QLocalSocket::readyRead, this, [this] { receive(); });
      timer.start(c_ioTimeoutMs);
    }

    void close() {
      if (!server.connections.remove(this)) {
        return;
      }
      timer.stop();
      if (cancelled) {
        cancelled->store(true);
      }
      socket->abort();
      deleteLater();
    }

    void receive() {
      if (dispatched || socket->state() != QLocalSocket::ConnectedState) {
        close();
        return;
      }
      switch (reader.read(*socket)) {
      case owneripc::FrameReader::State::Incomplete:
        return;
      case owneripc::FrameReader::State::Invalid:
        close();
        return;
      case owneripc::FrameReader::State::Ready:
        dispatched = true;
        timer.start(c_readTimeoutMs);
        server.dispatch(*this, reader.payload());
        return;
      }
    }

    void reply(const QByteArray &p_frame) {
      if (replied || !server.connections.contains(this)) {
        return;
      }
      replied = true;
      timer.start(c_ioTimeoutMs);
      if (socket->write(p_frame) != p_frame.size()) {
        close();
      }
    }
  };

  IApiBackend &backend;
  std::function<QSet<QString>()> notebooks;
  ManagementHandler manage;
  bool managing = false;
  const QString instance = QUuid::createUuid().toString(QUuid::Id128);
  const std::shared_ptr<ApiOperations> operations = std::make_shared<ApiOperations>(instance);
  std::unique_ptr<QLockFile> lock;
  QByteArray expectedPeer;
  QSet<Connection *> connections;
  QLocalServer listener;
  const std::shared_ptr<std::atomic_bool> stopped = std::make_shared<std::atomic_bool>(false);

  Impl(IApiBackend &p_backend, std::function<QSet<QString>()> p_notebooks,
       ManagementHandler p_manage)
      : backend(p_backend), notebooks(std::move(p_notebooks)), manage(std::move(p_manage)) {
    listener.setMaxPendingConnections(c_maxConnections);
    QObject::connect(&listener, &QLocalServer::newConnection, &listener, [this] {
      while (auto *socket = listener.nextPendingConnection()) {
        if (stopped->load() || connections.size() >= c_maxConnections ||
            owneripc::peerIdentity(*socket, true) != expectedPeer) {
          socket->abort();
          socket->deleteLater();
          continue;
        }
        auto *connection = new Connection(*this, socket);
        connections.insert(connection);
        connection->receive();
      }
    });
  }

  void dispatch(Connection &p_connection, const QByteArray &p_payload) {
    Request decoded;
    if (!decode(p_payload, decoded)) {
      p_connection.reply(failure(400, "invalid_request"));
      return;
    }
    const auto &request = decoded.request;
    if (request.method != "GET" && request.method != "POST" && request.method != "PUT" &&
        request.method != "PATCH" && request.method != "DELETE") {
      p_connection.reply(failure(405, "method_not_allowed"));
      return;
    }
    apiprotocol::Route route;
    owneripc::ManagementRequest command;
    const bool management = request.target == "/api/v1/owner";
    if (management) {
      if (!manage || request.method != "POST" || request.headerCount("If-Match") ||
          !owneripc::decodeManagement(request.body, command)) {
        p_connection.reply(failure(400, "invalid_request"));
        return;
      }
      route.mutation = command.mutates();
      route.auditTemplate = QStringLiteral("/owner");
    } else {
      const auto error = apiprotocol::parseRoute(request, &route, false);
      if (error.status) {
        p_connection.reply(failure(error.status, error.code));
        return;
      }
    }
    if (route.local == apiprotocol::Route::Local::Info) {
      p_connection.reply(response(200, apiprotocol::info(instance, owneripc::c_maxBody, true)));
      return;
    }
    // Each call opens a new connection. Do not apply work planned against a
    // previous desktop instance to a replacement process.
    if (decoded.instance != instance.toLatin1()) {
      p_connection.reply(failure(409, "instance_changed"));
      return;
    }
    if (route.local == apiprotocol::Route::Local::Operation) {
      p_connection.reply(resultFrame(operations->lookup(route.operationId, c_owner)));
      return;
    }

    if (managing) {
      p_connection.reply(failure(409, "resource_busy"));
      return;
    }
    ApiRequestContext context;
    context.requestId = QUuid::createUuid().toString(QUuid::Id128);
    context.principal = {
        c_owner, notebooks(), {"notes:read", "notes:read-live", "notes:write", "notes:trash"}};
    const auto &ids = context.principal.notebookIds;
    if ((!route.command.notebookId.isEmpty() && !ids.contains(route.command.notebookId)) ||
        !std::all_of(route.command.notebookIds.cbegin(), route.command.notebookIds.cend(),
                     [&](const QString &id) { return ids.contains(id); })) {
      p_connection.reply(failure(404, "not_found"));
      return;
    }
    context.cancelled = std::make_shared<std::atomic_bool>(false);
    // Cancellation stops execution, not the verified owner's access to an
    // operation that may have crossed its commit point before cancellation.
    context.authorized = [shutdown = stopped] { return !shutdown->load(); };
    if (route.mutation) {
      // Once admitted, the operation belongs to the owner rather than the socket.
      ApiError denial;
      const auto id =
          operations->admit({context.requestId, c_owner, route.auditTemplate, request.method},
                            context.authorized, context.cancelled, &denial);
      if (id.isEmpty()) {
        p_connection.reply(failure(denial.status, denial.code));
        return;
      }
      p_connection.reply(response(
          202, {{"id", id}, {"state", "pending"}, {"committed", false}, {"saved", false}}));
      if (operations->running(id)) {
        if (management) {
          // Flush the receipt before transfer preparation can run a nested event loop.
          p_connection.socket->flush();
          QScopedValueRollback guard(managing, true);
          operations->complete(id, manage(command, context));
          return;
        }
        backend.execute(std::move(route.command), std::move(context),
                        [registry = operations, id](ApiResult result) {
                          registry->complete(id, std::move(result));
                        });
      }
      return;
    }

    if (management) {
      QScopedValueRollback guard(managing, true);
      p_connection.reply(resultFrame(manage(command, context)));
      return;
    }
    p_connection.cancelled = context.cancelled;
    auto delivery = std::shared_ptr<ReadDelivery>(
        new ReadDelivery, [](ReadDelivery *p_delivery) { p_delivery->deleteLater(); });
    QObject::connect(delivery.get(), &ReadDelivery::ready, &p_connection, &Connection::reply,
                     Qt::QueuedConnection);
    backend.execute(std::move(route.command), std::move(context),
                    [delivery](ApiResult result) { emit delivery->ready(resultFrame(result)); });
  }
};

OwnerIpcServer::OwnerIpcServer(IApiBackend &p_backend, std::function<QSet<QString>()> p_notebooks,
                               ManagementHandler p_manage)
    : m_impl(std::make_unique<Impl>(p_backend, std::move(p_notebooks), std::move(p_manage))) {}

OwnerIpcServer::~OwnerIpcServer() { stop(); }

bool OwnerIpcServer::start(const QString &p_name, const QByteArray &p_expectedPeer) {
  if (m_impl->stopped->load() || m_impl->listener.isListening() || p_name.isEmpty() ||
      p_expectedPeer.isEmpty()) {
    return false;
  }
  m_impl->expectedPeer = p_expectedPeer;
  return owneripc::listen(m_impl->listener, p_name, m_impl->lock);
}

void OwnerIpcServer::stop() {
  if (m_impl->stopped->exchange(true)) {
    return;
  }
  m_impl->listener.close();
  while (!m_impl->connections.isEmpty()) {
    (*m_impl->connections.begin())->close();
  }
  m_impl->operations->stop();
  m_impl->backend.stop();
  m_impl->lock.reset();
}

QString OwnerIpcServer::instanceId() const { return m_impl->instance; }

#include "owneripcserver.moc"
