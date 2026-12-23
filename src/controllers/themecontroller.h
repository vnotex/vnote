#ifndef THEMECONTROLLER_H
#define THEMECONTROLLER_H

#include <QHash>
#include <QObject>
#include <QSet>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <core/services/themepackageservice.h>

namespace vnotex {

class ServiceLocator;

// MVC Controller mediating all theme operations between Views (ThemePage,
// AddThemeDialog) and Services (ThemeService, ThemePackageService, ConfigMgr2).
//
// QObject-only (no QWidget inheritance) and application-owned (registered in
// ServiceLocator) so in-flight remote operations survive Settings tab closure
// and clean up deterministically on shutdown.
class ThemeController : public QObject {
  Q_OBJECT

public:
  struct ThemeListEntry {
    QString m_name;
    QString m_displayName;
    QString m_folderPath;
  };

  struct LocalAddResult {
    enum class Status { Success, NeedsOverwriteConfirmation, Error };

    Status m_status = Status::Error;
    QStringList m_installedThemes;
    QStringList m_collidingThemes;
    quint64 m_confirmationToken = 0;
    QString m_error;
  };

  struct UpdateSummary {
    int m_totalRepos = 0;
    int m_updatedRepos = 0;
    int m_skippedRepos = 0;
    QStringList m_installedThemes;
    QStringList m_errors;
    bool m_cancelled = false;
  };
  struct DeletePlan {
    bool m_ok = false;
    QString m_error;
    // Exact theme folder names to remove from disk.
    QStringList m_themesToDelete;
    // When non-empty, this remote repo entry will also be removed from CoreConfig.
    bool m_hasRemoteRepo = false;
    ThemePackageService::RemoteSource m_remoteSource = ThemePackageService::RemoteSource::Gitee;
    QString m_remoteRepo;
  };

  struct DeleteResult {
    bool m_ok = false;
    QString m_error;
    QStringList m_deletedThemes;
    bool m_switchedToDefault = false;
  };

  explicit ThemeController(ServiceLocator &p_services, QObject *p_parent = nullptr);
  ~ThemeController() override;

  // --- Theme enumeration, selection, refresh, preview (full MVC mediation) ---

  QVector<ThemeListEntry> getAllThemes() const;

  QString currentThemeName() const;

  QString themeFolderPath(const QString &p_name) const;

  // Builds the Qt stylesheet for previewing @p_themeName without mutating the
  // active theme. Sets *p_ok to true when the theme loaded (even if it has no
  // interface.qss and returns an empty stylesheet).
  QString buildPreviewStyleSheet(const QString &p_themeName, bool *p_ok = nullptr) const;

  // Refreshes available themes from disk and reloads the current theme.
  void refreshThemes();

  // Persists @p_themeName in CoreConfig and switches ThemeService to it.
  void applyTheme(const QString &p_themeName);

  // --- Validation helpers for AddThemeDialog ---

  bool validateLocalFolder(const QString &p_path, QString *p_error) const;

  bool validateRemoteRepo(const QString &p_repo, QString *p_error) const;

  // --- Local theme installation ---

  // Stages a local theme folder/pack. If no custom theme collisions exist,
  // commits immediately and returns Success. If custom theme collisions exist,
  // holds the staged batch under m_confirmationToken and returns
  // NeedsOverwriteConfirmation so the view can prompt the user and call
  // confirmLocalOverwrite().
  LocalAddResult addLocalTheme(const QString &p_folderPath);

  LocalAddResult confirmLocalOverwrite(quint64 p_token, bool p_overwrite);

  // --- Theme deletion ---

  bool canDeleteTheme(const QString &p_themeName) const;

  // Computes the deletion plan (expanding to locally owned members of the same
  // remote repo if applicable). Preserves unrelated or locally replaced folders.
  DeletePlan planDeleteTheme(const QString &p_themeName) const;

  // Executes a previously confirmed DeletePlan after revalidating it against
  // current disk/config state. Rejects if ownership changed since planning.
  DeleteResult deleteTheme(const DeletePlan &p_confirmedPlan);

  // --- Remote theme installation & batch update ---

  bool isBusy() const;

  bool hasRemoteThemes() const;
  bool hasMissingRemoteThemes() const;

  bool isRemoteTheme(const QString &p_themeName) const;

  bool canUpdateTheme(const QString &p_themeName) const;

  // Updates the remote repository owning @p_themeName if selected; if
  // @p_themeName is not a remote theme, syncs any missing remote repositories.
  bool startUpdateTheme(const QString &p_themeName);

  // Starts an async remote download+stage for one repo. Returns false if busy
  // or inputs are invalid (emitting addRemoteThemeFailed immediately on invalid
  // input).
  bool startAddRemoteTheme(ThemePackageService::RemoteSource p_source, const QString &p_repo);

  // Responds to overwriteConfirmationRequested() for an Add or Update operation.
  void confirmRemoteOverwrite(quint64 p_token, bool p_overwrite);

  // Starts an async batch update + missing-theme sync for all repos in
  // CoreConfig::getRemoteThemes().
  bool startUpdateRemoteThemes();

  void cancelActiveOperation();

  // View lifecycle / pending-confirmation replay when Settings closes & reopens.
  struct PendingConfirmationInfo {
    quint64 m_token = 0;
    QString m_repo;
    QStringList m_collidingThemes;
  };
  bool hasPendingRemoteConfirmation() const;
  PendingConfirmationInfo pendingRemoteConfirmation() const;
  void declinePendingRemoteConfirmations();

signals:
  void busyChanged(bool p_busy);

  void themesListChanged();
  // Progress updates for in-flight remote Add or Update operations.
  // p_total == 0 indicates indeterminate progress.
  void operationProgress(const QString &p_message, int p_done, int p_total);

  // Emitted when a remote Add or Update encounters custom theme folders on disk
  // that are NOT already owned by this repository. The view should prompt the
  // user and call confirmRemoteOverwrite(p_token, accepted).
  void overwriteConfirmationRequested(quint64 p_token, const QString &p_repo,
                                      const QStringList &p_collidingThemes);

  void addRemoteThemeFinished(const QStringList &p_installedThemes);

  void addRemoteThemeFailed(const QString &p_error);

  void updateRemoteThemesFinished(const vnotex::ThemeController::UpdateSummary &p_summary);

private slots:
  void onRemoteThemeStaged(quint64 p_opId,
                           const vnotex::ThemePackageService::StageResult &p_result);

  void onRemoteRepoStaged(quint64 p_opId, int p_index, int p_total,
                          const vnotex::ThemePackageService::StageResult &p_result);

  void onRemoteBatchFinished(quint64 p_opId, bool p_cancelled);

private:
  struct PendingConfirmation {
    bool m_isUpdateBatchItem = false;
    QSharedPointer<ThemePackageService::StagingBatch> m_batch;
    QSet<QString> m_ownedThemes;
    QStringList m_collidingThemes;
  };

  struct ActiveUpdateBatch {
    quint64 m_opId = 0;
    UpdateSummary m_summary;
    bool m_stagingFinished = false;
    // Per-repo staged batches queued for commit/confirmation on the main thread.
    QVector<QSharedPointer<ThemePackageService::StagingBatch>> m_pendingBatches;
  };

  void setBusy(bool p_busy);

  QString themesRootPath() const;
  bool bundledThemesProtection(QSet<QString> *p_bundledOut) const;

  // Local provenance marker stored inside each installed remote theme folder
  // so Update can distinguish locally established remote ownership from an
  // unrelated local folder or a theme overwritten via Local Add.
  static bool writeRemoteOriginMarker(const QString &p_themeFolder,
                                      ThemePackageService::RemoteSource p_source,
                                      const QString &p_repo);
  static bool themeOwnedLocallyByRepo(const QString &p_themeFolder,
                                      ThemePackageService::RemoteSource p_source,
                                      const QString &p_repo);
  static void clearRemoteOriginMarker(const QString &p_themeFolder);
  void revokeRemoteOwnershipForThemes(const QStringList &p_themeNames);

  QSet<QString> locallyOwnedThemesForRepo(ThemePackageService::RemoteSource p_source,
                                          const QString &p_repo) const;

  // Returns themes currently recorded in CoreConfig::getRemoteThemes() as owned
  // by (p_source, p_repo).
  QSet<QString> themesOwnedByRepo(ThemePackageService::RemoteSource p_source,
                                  const QString &p_repo) const;

  // Returns the repo slug ("source:user/repo") that owns p_themeName if another
  // configured repo already claims it; empty otherwise.
  QString findOtherRepoOwningTheme(ThemePackageService::RemoteSource p_source,
                                   const QString &p_repo, const QString &p_themeName) const;

  // Commits a staged remote batch, persists CoreConfig::RemoteTheme, and
  // optionally refreshes ThemeService.
  bool commitRemoteBatch(const QSharedPointer<ThemePackageService::StagingBatch> &p_batch,
                         bool p_overwriteAllCustom, const QSet<QString> &p_allowedOverwrite,
                         bool p_refreshNow, QStringList *p_installedOut, QString *p_errorOut);

  void processNextUpdateBatchItem();
  void finishUpdateBatchIfDone();

  ServiceLocator &m_services;

  bool m_busy = false;
  quint64 m_activeAddOpId = 0;
  quint64 m_nextToken = 1;

  // Remote overwrite confirmations awaiting view response.
  struct PendingLocalConfirmation {
    QSharedPointer<ThemePackageService::StagingBatch> m_batch;
    QSet<QString> m_confirmedOverwriteNames;
  };
  QHash<quint64, PendingLocalConfirmation> m_pendingLocalConfirmations;
  QHash<quint64, PendingConfirmation> m_pendingRemoteConfirmations;

  // Active batch update state (non-null while an Update run is in progress).
  QSharedPointer<ActiveUpdateBatch> m_activeUpdate;
  bool m_waitingForUpdateConfirmation = false;
};

} // namespace vnotex

Q_DECLARE_METATYPE(vnotex::ThemeController::UpdateSummary)

#endif // THEMECONTROLLER_H
