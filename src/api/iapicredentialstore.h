#ifndef VNOTEX_IAPICREDENTIALSTORE_H
#define VNOTEX_IAPICREDENTIALSTORE_H

#include <QJsonArray>
#include <QString>

namespace vnotex {
class IApiCredentialStore {
public:
  virtual ~IApiCredentialStore() = default;
  // Only the constructing/admin thread may access durable storage. Missing load does not create it.
  virtual bool load(QJsonArray *p_records, QString *p_error) = 0;
  virtual bool save(const QJsonArray &p_records, QString *p_error) = 0;

  // Called once after the complete registry passes ApiAuth validation, before any grant
  // becomes usable. Persistent stores can now durably invalidate offline access without
  // rewriting damaged records. Interrupted sessions cannot vouch for offline grants.
  enum class Session { Desktop, Offline, Interrupted, Unavailable };
  virtual Session beginSession(const QJsonArray &, QString *) { return Session::Desktop; }
};
} // namespace vnotex
#endif
