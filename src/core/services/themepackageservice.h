#ifndef THEMEPACKAGESERVICE_H
#define THEMEPACKAGESERVICE_H

#include <QFuture>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

#include <atomic>

class QNetworkAccessManager;
class QTemporaryDir;

namespace vnotex {

// Handles theme package validation, bounded ZIP extraction, remote repository
// download (Gitee / GitHub), and transactional staging/installation into the
// local themes directory.
//
// Deliberately does NOT depend on ConfigMgr2 or Qt::Widgets (lives in
// core_services). Policy (overwrite confirmation, CoreConfig persistence,
// ThemeService refresh) lives in ThemeController.
class ThemePackageService : public QObject {
  Q_OBJECT

public:
  enum class RemoteSource { Gitee, GitHub };

  struct StagedTheme {
    // Target folder name under themesRoot (e.g. "my-theme").
    QString m_name;

    // Absolute path to the staged theme directory ready to be published.
    QString m_stagedPath;
  };

  // Owns the staging temporary directory for a prepared local or remote
  // installation. Dropping the last QSharedPointer cleans up the temp dir.
  struct StagingBatch {
    QSharedPointer<QTemporaryDir> m_tempDir;
    QString m_themesRoot;
    QVector<StagedTheme> m_themes;
    // Candidate names that already exist under m_themesRoot as non-bundled themes.
    QStringList m_existingCustomThemes;
    // Origin metadata for remote batches.
    bool m_isRemote = false;
    RemoteSource m_source = RemoteSource::Gitee;
    QString m_repo;
    QString m_commit; // Empty when the download could not be pinned to a commit.

    QStringList themeNames() const;
  };

  struct StageResult {
    bool m_ok = false;
    bool m_cancelled = false;
    QString m_error;
    QSharedPointer<StagingBatch> m_batch;
    bool m_upToDate = false; // Successful update check with no staged batch.
  };

  struct CommitResult {
    bool m_ok = false;
    QString m_error;
    QStringList m_installedThemes;
  };
  struct RemoveResult {
    bool m_ok = false;
    QString m_error;
    QStringList m_removedThemes;
  };

  struct RemoteRepoSpec {
    RemoteSource m_source = RemoteSource::Gitee;
    QString m_repo;
    QString m_installedCommit; // Only set for a complete, locally owned installation.
    QSet<QString> m_installedThemes;
  };

  static RemoteSource sourceFromString(const QString &p_source);
  static QString sourceToString(RemoteSource p_source);

  // Validates and normalizes "owner/repo". Rejects empty, path traversal,
  // whitespace, extra segments, or invalid characters.
  static bool parseRepoSpec(const QString &p_input, QString *p_owner, QString *p_repo,
                            QString *p_normalized = nullptr);

  // Validates a single theme folder name (no path separators, no ".", "..",
  // no control chars or reserved characters).
  static bool isValidThemeName(const QString &p_name);

  // Checks if p_folder has a regular (non-symlink) palette.json file.
  static bool isValidThemeFolderStrict(const QString &p_folder);

  // Extracts a bounded ZIP archive into p_destDir using zlib.
  // Rejects zip-slip, absolute paths, symlinks, duplicate destinations,
  // unsupported compression methods, CRC mismatches, and size/count limits.
  static bool extractZipArchive(const QByteArray &p_zipData, const QString &p_destDir,
                                QString *p_error);

  static const QStringList &allowedHosts(RemoteSource p_source);
  static constexpr int c_maxRedirects = 5;

  explicit ThemePackageService(QObject *p_parent = nullptr);
  ~ThemePackageService() override;

  // Synchronously validates and stages a local theme folder (or 1-level
  // multi-theme pack) on the same filesystem as p_themesRoot.
  StageResult stageLocalTheme(const QString &p_sourceDir, const QString &p_themesRoot,
                              const QSet<QString> &p_bundledThemes,
                              bool p_bundledThemesKnown) const;

  // Synchronously commits a staged batch into p_themesRoot with rollback on
  // late failure. If p_allowedOverwriteNames is provided, existing custom
  // themes not in that set cause a refusal (unless p_overwriteAllCustom is true).
  CommitResult commitStagedBatch(const QSharedPointer<StagingBatch> &p_batch,
                                 const QSet<QString> &p_bundledThemes, bool p_bundledThemesKnown,
                                 bool p_overwriteAllCustom,
                                 const QSet<QString> &p_allowedOverwriteNames = {}) const;

  // Synchronously removes existing custom theme folders in p_themeNames from
  // p_themesRoot. Rejects bundled themes (fail-closed), invalid names,
  // ambiguous case-variants, and symlinks/reparse points. Stages all targets
  // via same-filesystem rename first and rolls back on failure.
  RemoveResult removeThemes(const QStringList &p_themeNames, const QString &p_themesRoot,
                            const QSet<QString> &p_bundledThemes, bool p_bundledThemesKnown) const;

  // Asynchronously downloads and stages one remote repository.
  // Returns operation ID (> 0) if accepted, or 0 if another operation is busy.
  quint64 startStageRemoteTheme(RemoteSource p_source, const QString &p_repo,
                                const QString &p_themesRoot, const QSet<QString> &p_bundledThemes,
                                bool p_bundledThemesKnown);

  // Asynchronously downloads and stages multiple remote repositories sequentially.
  // Emits remoteRepoStaged() for each repo, then remoteBatchFinished().
  // Returns operation ID (> 0) if accepted, or 0 if busy.
  quint64 startStageRemoteBatch(const QVector<RemoteRepoSpec> &p_repos, const QString &p_themesRoot,
                                const QSet<QString> &p_bundledThemes, bool p_bundledThemesKnown);

  bool isBusy() const { return m_busy.load(); }

  void cancel();

  // Test seams (ADR-6): redirects remote endpoints to a local server.
  void testSetEndpointOverride(const QUrl &p_baseUrl);

signals:
  // Emitted during remote download/extraction with human-readable status and
  // optional step progress (p_total == 0 means indeterminate).
  void remoteProgress(quint64 p_opId, const QString &p_message, int p_done, int p_total);

  void remoteThemeStaged(quint64 p_opId, const vnotex::ThemePackageService::StageResult &p_result);

  void remoteRepoStaged(quint64 p_opId, int p_index, int p_total,
                        const vnotex::ThemePackageService::StageResult &p_result);

  void remoteBatchFinished(quint64 p_opId, bool p_cancelled);

private:
  StageResult downloadAndStageRemoteSync(quint64 p_opId, const RemoteRepoSpec &p_spec,
                                         const QString &p_themesRoot,
                                         const QSet<QString> &p_bundledThemes,
                                         bool p_bundledThemesKnown) const;

  bool isHostAllowed(RemoteSource p_source, const QUrl &p_url) const;

  bool downloadBytes(QNetworkAccessManager &p_nam, RemoteSource p_source, const QUrl &p_url,
                     qint64 p_maxBytes, QByteArray *p_outData, QString *p_error) const;

  QString resolveRemoteCommit(QNetworkAccessManager &p_nam, RemoteSource p_source,
                              const QString &p_owner, const QString &p_repo,
                              const QString &p_branch) const;
  bool resolveGiteeDefaultBranch(QNetworkAccessManager &p_nam, const QString &p_owner,
                                 const QString &p_repo, QString *p_branch, QString *p_error) const;
  bool downloadGiteeTreeFallback(quint64 p_opId, QNetworkAccessManager &p_nam,
                                 const QString &p_owner, const QString &p_repo,
                                 const QString &p_branch, const QString &p_destDir,
                                 QString *p_error) const;

  void emitProgress(quint64 p_opId, const QString &p_message, int p_done, int p_total) const;

  QUrl buildGitHubArchiveUrl(const QString &p_owner, const QString &p_repo,
                             const QString &p_ref) const;
  QUrl buildGiteeApiUrl(const QString &p_owner, const QString &p_repo) const;
  QUrl buildGiteeArchiveUrl(const QString &p_owner, const QString &p_repo,
                            const QString &p_branch) const;
  QUrl buildGiteeTreeApiUrl(const QString &p_owner, const QString &p_repo,
                            const QString &p_branch) const;
  QUrl buildGiteeRawFileUrl(const QString &p_owner, const QString &p_repo, const QString &p_branch,
                            const QString &p_relPath) const;

  void trackWorker(const QFuture<void> &p_worker);
  void waitForWorkers();
  bool isCancelled() const { return m_cancelled.load(); }

  std::atomic<bool> m_cancelled{false};
  std::atomic<bool> m_busy{false};
  std::atomic<quint64> m_nextOpId{1};

  QMutex m_workerMutex;
  QVector<QFuture<void>> m_workers;

  QUrl m_endpointOverride;
};

} // namespace vnotex

Q_DECLARE_METATYPE(vnotex::ThemePackageService::StageResult)

#endif // THEMEPACKAGESERVICE_H
