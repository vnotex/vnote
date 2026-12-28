#ifndef VNOTEX_MOMOVIEWWINDOWCONTROLLER_H
#define VNOTEX_MOMOVIEWWINDOWCONTROLLER_H

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <models/momomodels.h>

namespace vnotex {

class ServiceLocator;

struct MomoDraftInfo {
  bool m_valid = false;
  QString m_id;
  QString m_createdAt;
  QString m_heading;
  QString m_body;
  QStringList m_tags;
};

// Controller for MomoViewWindow. Wraps vxcore's stateless Momo document C APIs
// and maintains deterministic draft identity across repeated snapshot captures.
class MomoViewWindowController : public QObject {
  Q_OBJECT
public:
  explicit MomoViewWindowController(ServiceLocator &p_services, QObject *p_parent = nullptr);
  ~MomoViewWindowController() override = default;

  static bool readDraft(const QString &p_source, MomoDraftInfo *p_draft,
                        QString *p_error = nullptr);
  static bool saveDraft(const QString &p_source, const QString &p_body, const QString &p_createdAt,
                        const QString &p_id, QString *p_result, QString *p_error = nullptr);
  static bool appendMemo(const QString &p_source, const QString &p_body, const QString &p_createdAt,
                         const QString &p_id, QString *p_result, QString *p_error = nullptr);
  static bool parseDocument(const QString &p_source, QJsonObject *p_result,
                            QString *p_error = nullptr);
  static bool updateMemo(const QString &p_source, const QString &p_id, const QString &p_body,
                         const QString &p_modifiedAt, QString *p_result,
                         QString *p_error = nullptr);
  static bool deleteMemo(const QString &p_source, const QString &p_id, QString *p_result,
                         QString *p_error = nullptr);

  static QString generateMemoId();
  static QString currentUtcTimestamp();

  // Loads |p_source| as the current backing document using tail-only draft read
  // (never parses historical memos).
  bool loadBackingSource(const QString &p_source, MomoDraftInfo *p_draft = nullptr,
                         QString *p_error = nullptr);

  const QString &getBackingSource() const { return m_backingSource; }
  const QString &getLoadedDraftBody() const { return m_loadedDraftBody; }
  const QString &getDraftId() const { return m_draftId; }
  const QString &getDraftCreatedAt() const { return m_draftCreatedAt; }

  // Allocates stable draft id and timestamp once when composer becomes non-empty,
  // keeping composeDocumentForSave() pure and deterministic across repeated calls.
  void ensureDraftIdentity();
  void clearDraftIdentity();

  // Produces the full .momo content with |p_composerText| stored as a trailing
  // draft (or with any existing trailing draft removed when blank).
  bool composeDocumentForSave(const QString &p_composerText, QString *p_result,
                              QString *p_error = nullptr) const;

  // Produces the full .momo content with |p_composerText| finalized as a memo.
  bool prepareSubmission(const QString &p_composerText, QString *p_result,
                         QString *p_error = nullptr) const;

  // Commits a finalized document snapshot as the new backing source and clears
  // draft state.
  void commitSubmittedSource(const QString &p_newSource);

  // Lazy Browse-mode cache: parses historical memos only when ensureBrowseParsed()
  // is explicitly called. Staying in Capture mode never parses the full document.
  bool isBrowseParsed() const { return m_browseParsed; }
  bool ensureBrowseParsed(QString *p_error = nullptr);
  void invalidateBrowseCache();
  const QVector<MomoEntry> &browseEntries() const { return m_browseEntries; }

  bool prepareUpdateMemo(const QString &p_id, const QString &p_newBody, QString *p_result,
                         QString *p_error = nullptr) const;
  bool prepareDeleteMemo(const QString &p_id, QString *p_result, QString *p_error = nullptr) const;

  // Commits a Browse-mode mutation to the backing source while preserving live
  // composer draft identity/timestamps untouched.
  void commitMutatedBackingSource(const QString &p_newSource);

  void reset();

private:
  ServiceLocator &m_services;
  QString m_backingSource;
  QString m_loadedDraftBody;
  QString m_draftId;
  QString m_draftCreatedAt;
  bool m_browseParsed = false;
  QVector<MomoEntry> m_browseEntries;
};

} // namespace vnotex

#endif // VNOTEX_MOMOVIEWWINDOWCONTROLLER_H
