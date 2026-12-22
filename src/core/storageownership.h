#ifndef STORAGEOWNERSHIP_H
#define STORAGEOWNERSHIP_H

#include <QString>

#include <memory>

#include <vxcore/vxcore_types.h>

namespace vnotex {
// One owner per desktop or bounded local operation. Keep it alive until all I/O has drained
// and the attached context has been destroyed, including on failed startup.
class StorageOwnership {
public:
  enum class Role { Desktop, Local };

  explicit StorageOwnership(Role p_role);
  ~StorageOwnership();

  bool acquireProfile(const QString &p_app, const QString &p_local);
  // Only a conflicting desktop lease on this exact profile authorizes online
  // selection. A local owner, overlapping tree or I/O error is not a desktop.
  bool desktopOwnsProfile() const;
  // Owner-private descriptor: a bound listener and its ephemeral proof key,
  // never a client token or profile path.
  bool advertiseEndpoint(const QString &p_url, const QString &p_instance,
                         const QByteArray &p_listenerKey);
  void withdrawEndpoint();
  QByteArray advertisedEndpoint() const;
  // Install after acquiring the profile, before finishing native startup.
  bool attach(VxCoreContextHandle p_context);
  // After desktop restore, dynamic opens must not block the UI for a full CLI deadline.
  void startupComplete();
  // May also be called directly before creating a notebook or clone staging tree.
  bool reserveRoot(const QString &p_root);

private:
  struct State;
  std::unique_ptr<State> m_state;
};
} // namespace vnotex

#endif // STORAGEOWNERSHIP_H
