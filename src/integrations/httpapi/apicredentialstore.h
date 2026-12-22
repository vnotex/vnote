#ifndef VNOTEX_APICREDENTIALSTORE_H
#define VNOTEX_APICREDENTIALSTORE_H

#include <QByteArray>
#include <QString>
#include <api/iapicredentialstore.h>

class TestHttpApiLifecycle;

namespace vnotex {

// Stores one-way token verifiers and grants, never bearer secrets. The directory
// is private to this store and must not be a notebook or a synchronized folder.
class ApiCredentialStore final : public IApiCredentialStore {
public:
  enum class Mode { Desktop, Offline };
  static QString directoryForProfile(const QString &p_app, const QString &p_local);

  explicit ApiCredentialStore(QString p_directory, Mode p_mode = Mode::Desktop);
  ApiCredentialStore(const ApiCredentialStore &) = delete;
  ApiCredentialStore &operator=(const ApiCredentialStore &) = delete;
  bool load(QJsonArray *p_records, QString *p_error) override;
  bool save(const QJsonArray &p_records, QString *p_error) override;
  bool needsRecovery() const { return m_state == State::Unsaved; }

  // Final step of a clean desktop shutdown, while the profile is still exclusively owned.
  bool publishOfflineAccess();

private:
  Session beginSession(const QJsonArray &p_records, QString *p_error) override;
  bool replaceRegistry(const QByteArray &p_bytes, bool p_publish, QString *p_error);

  friend class ::TestHttpApiLifecycle;
  bool (*m_afterPublicationRename)(const QString &) = nullptr;

  enum class State { Unavailable, Legacy, Ready, Interrupted, Active, Unsaved, Closed };
  Mode m_mode;
  State m_state = State::Unavailable;
  QString m_directory;
  QByteArray m_snapshot;
  QJsonArray m_pendingPublication;
};

} // namespace vnotex

#endif // VNOTEX_APICREDENTIALSTORE_H
