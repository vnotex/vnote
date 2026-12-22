#ifndef VNOTEX_OWNERIPC_PEER_H
#define VNOTEX_OWNERIPC_PEER_H

#include <QByteArray>
#include <QDeadlineTimer>
#include <QString>

#include <memory>

class QLocalServer;
class QLocalSocket;
class QLockFile;

namespace vnotex::owneripc {

// Opaque OS credentials. Never log them or accept an empty identity on either side.
QByteArray currentIdentity();
QByteArray peerIdentity(QLocalSocket &p_socket, bool p_serverSide);

QString endpointName(const QString &p_appDir);
// The caller must verify the connected peer before sending any request.
bool connectToServer(QLocalSocket &p_socket, const QString &p_name, QDeadlineTimer p_deadline);
// Close the listener before releasing the endpoint lock.
bool listen(QLocalServer &p_server, const QString &p_name, std::unique_ptr<QLockFile> &p_lock);

} // namespace vnotex::owneripc

#endif // VNOTEX_OWNERIPC_PEER_H
