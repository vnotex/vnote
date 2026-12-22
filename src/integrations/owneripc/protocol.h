#ifndef VNOTEX_OWNERIPC_PROTOCOL_H
#define VNOTEX_OWNERIPC_PROTOCOL_H

#include <QByteArray>
#include <QString>

class QLocalSocket;

namespace vnotex::owneripc {
constexpr qsizetype c_maxBody = 1024 * 1024;
constexpr qsizetype c_maxPayload = c_maxBody + 8192;

// One big-endian length-prefixed request and reply per connection. The five
// request header fields are ASCII lines; the body is unmodified UTF-8 JSON.
QByteArray frame(const QByteArray &p_payload);
QByteArray requestFrame(const QString &p_instance, const QByteArray &p_method,
                        const QByteArray &p_target, const QByteArray &p_version = {},
                        const QByteArray &p_body = {});

class FrameReader {
public:
  enum class State { Incomplete, Invalid, Ready };
  State read(QLocalSocket &p_socket);
  const QByteArray &payload() const { return m_bytes; }

private:
  QByteArray m_bytes;
  quint32 m_size = 0;
};
} // namespace vnotex::owneripc

#endif // VNOTEX_OWNERIPC_PROTOCOL_H
