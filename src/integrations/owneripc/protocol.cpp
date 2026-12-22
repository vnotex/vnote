#include "protocol.h"

#include <QLocalSocket>
#include <QtEndian>

namespace vnotex::owneripc {
QByteArray frame(const QByteArray &p_payload) {
  QByteArray bytes(4, Qt::Uninitialized);
  qToBigEndian<quint32>(static_cast<quint32>(p_payload.size()), bytes.data());
  return bytes + p_payload;
}

QByteArray requestFrame(const QString &p_instance, const QByteArray &p_method,
                        const QByteArray &p_target, const QByteArray &p_version,
                        const QByteArray &p_body) {
  return frame("VN1\n" + p_instance.toLatin1() + '\n' + p_method + '\n' + p_target + '\n' +
               p_version + '\n' + p_body);
}

FrameReader::State FrameReader::read(QLocalSocket &p_socket) {
  const auto available = p_socket.bytesAvailable();
  if (available > c_maxPayload + 4 - m_bytes.size()) {
    return State::Invalid;
  }
  m_bytes += p_socket.read(available);
  if (!m_size) {
    if (m_bytes.size() < 4) {
      return State::Incomplete;
    }
    m_size = qFromBigEndian<quint32>(m_bytes.constData());
    if (!m_size || m_size > c_maxPayload) {
      return State::Invalid;
    }
    m_bytes.remove(0, 4);
  }
  if (m_bytes.size() > m_size) {
    return State::Invalid;
  }
  return m_bytes.size() == m_size ? State::Ready : State::Incomplete;
}
} // namespace vnotex::owneripc
