#include "notebookclient.h"

#include <QCoreApplication>
#include <QLocalSocket>

#include "operations.h"
#include "output.h"
#include <integrations/owneripc/peer.h>
#include <integrations/owneripc/protocol.h>

using namespace vnotex;

namespace {
class IpcClient final : public NotebookClient {
  const QString m_name = owneripc::endpointName(QCoreApplication::applicationDirPath());
  const QByteArray m_identity = owneripc::currentIdentity();

  CliResult send(const QString &p_path, const QByteArray &p_body,
                 const Mutation *p_mutation) override {
    QLocalSocket socket;
    socket.setReadBufferSize(owneripc::c_maxPayload + 5);
    // Before sending, failure is definite. After a write attempt, never suggest
    // retrying a mutation for which no usable response was received.
    const auto unavailable = [&]() -> CliResult {
      if (m_deadline.hasExpired() || socket.error() == QLocalSocket::SocketTimeoutError) {
        return {{}, 9, "deadline_exceeded", "The local VNote request timed out."};
      }
      return {{}, 7, "unavailable", "Owner IPC is unavailable. Open VNote with the same profile."};
    };
    if (!owneripc::connectToServer(socket, m_name, m_deadline)) {
      return unavailable();
    }
    if (m_identity.isEmpty() || owneripc::peerIdentity(socket, false) != m_identity) {
      return {{}, 4, "peer_rejected", "The VNote desktop owner could not be verified."};
    }
    const auto method =
        p_mutation ? p_mutation->method : QByteArray(p_body.isEmpty() ? "GET" : "POST");
    const auto version = p_mutation ? p_mutation->version.toLatin1() : QByteArray();
    const auto frame = owneripc::requestFrame(instanceId(), method, "/api/v1" + p_path.toLatin1(),
                                              version, p_body);
    if (m_deadline.hasExpired()) {
      return unavailable();
    }
    if (socket.write(frame) != frame.size()) {
      return p_mutation ? unknownOutcome() : unavailable();
    }
    while (socket.bytesToWrite()) {
      if (m_deadline.hasExpired() || !socket.waitForBytesWritten(int(remainingMs()))) {
        return p_mutation ? unknownOutcome() : unavailable();
      }
    }
    owneripc::FrameReader reader;
    for (;;) {
      const auto state = reader.read(socket);
      if (state == owneripc::FrameReader::State::Ready) {
        break;
      }
      if (state == owneripc::FrameReader::State::Invalid) {
        return p_mutation ? unknownOutcome() : invalidResponse();
      }
      if (m_deadline.hasExpired() || !socket.waitForReadyRead(int(remainingMs()))) {
        return p_mutation ? unknownOutcome() : unavailable();
      }
    }
    const auto &reply = reader.payload();
    if (reply.size() < 6 || reply.size() > c_maxResponseBytes + 4 || reply.at(3) != '\n') {
      return p_mutation ? unknownOutcome() : invalidResponse();
    }
    return decode(reply.first(3).toInt(), reply.sliced(4), p_mutation != nullptr);
  }
};
} // namespace

CliResult vnotex::runIpcCommand(const CommandLine &p_options) {
  return IpcClient().execute(p_options);
}
