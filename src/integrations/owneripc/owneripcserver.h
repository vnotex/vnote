#ifndef VNOTEX_OWNERIPCSERVER_H
#define VNOTEX_OWNERIPCSERVER_H

#include <QObject>
#include <QSet>
#include <functional>
#include <memory>

namespace vnotex {
class IApiBackend;

// Owner-thread only. The dedicated backend must outlive the server; stop is final.
class OwnerIpcServer final : public QObject {
public:
  OwnerIpcServer(IApiBackend &p_backend, std::function<QSet<QString>()> p_notebooks);
  ~OwnerIpcServer() override;
  bool start(const QString &p_name, const QByteArray &p_expectedPeer);
  void stop();
  QString instanceId() const;

private:
  struct Impl;
  std::unique_ptr<Impl> m_impl;
};
} // namespace vnotex

#endif // VNOTEX_OWNERIPCSERVER_H
