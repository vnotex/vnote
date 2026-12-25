#include "themecontroller.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaType>
#include <QSaveFile>
#include <QScopedPointer>

#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/servicelocator.h>
#include <core/services/foldermetadatavalidator.h>
#include <core/theme.h>
#include <gui/services/themeservice.h>
#include <gui/utils/themeutils.h>

using namespace vnotex;

namespace {

bool setContainsCI(const QSet<QString> &p_set, const QString &p_name) {
  for (const QString &item : p_set) {
    if (item.compare(p_name, Qt::CaseInsensitive) == 0) {
      return true;
    }
  }
  return false;
}

} // namespace

ThemeController::ThemeController(ServiceLocator &p_services, QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {
  qRegisterMetaType<ThemeController::UpdateSummary>("vnotex::ThemeController::UpdateSummary");

  if (auto *pkgService = m_services.get<ThemePackageService>()) {
    connect(pkgService, &ThemePackageService::remoteProgress, this,
            [this](quint64 p_opId, const QString &p_message, int p_done, int p_total) {
              if (p_opId == m_activeAddOpId ||
                  (m_activeUpdate && p_opId == m_activeUpdate->m_opId)) {
                emit operationProgress(p_message, p_done, p_total);
              }
            });
    connect(pkgService, &ThemePackageService::remoteThemeStaged, this,
            &ThemeController::onRemoteThemeStaged);
    connect(pkgService, &ThemePackageService::remoteRepoStaged, this,
            &ThemeController::onRemoteRepoStaged);
    connect(pkgService, &ThemePackageService::remoteBatchFinished, this,
            &ThemeController::onRemoteBatchFinished);
  }
}

ThemeController::~ThemeController() {
  cancelActiveOperation();
  m_pendingLocalConfirmations.clear();
  m_pendingRemoteConfirmations.clear();
}

QVector<ThemeController::ThemeListEntry> ThemeController::getAllThemes() const {
  QVector<ThemeListEntry> entries;
  auto *themeService = m_services.get<ThemeService>();
  if (!themeService) {
    return entries;
  }
  const auto &themes = themeService->getAllThemes();
  entries.reserve(themes.size());
  for (const auto &info : themes) {
    entries.append(ThemeListEntry{info.m_name, info.m_displayName, info.m_folderPath});
  }
  return entries;
}

QString ThemeController::currentThemeName() const {
  auto *themeService = m_services.get<ThemeService>();
  if (!themeService) {
    return QString();
  }
  return themeService->getCurrentTheme().name();
}

QString ThemeController::themeFolderPath(const QString &p_name) const {
  auto *themeService = m_services.get<ThemeService>();
  if (!themeService || p_name.isEmpty()) {
    return QString();
  }
  if (const auto *info = themeService->findTheme(p_name)) {
    return info->m_folderPath;
  }
  return QString();
}

QString ThemeController::buildPreviewStyleSheet(const QString &p_themeName, bool *p_ok) const {
  if (p_ok) {
    *p_ok = false;
  }
  auto *themeService = m_services.get<ThemeService>();
  if (!themeService || p_themeName.isEmpty()) {
    return QString();
  }
  const auto *info = themeService->findTheme(p_themeName);
  if (!info) {
    return QString();
  }
  QScopedPointer<Theme> theme(
      Theme::fromFolder(info->m_folderPath, ThemeUtils::backfillSystemPalette));
  if (!theme) {
    return QString();
  }
  if (p_ok) {
    *p_ok = true;
  }
  return theme->fetchQtStyleSheet();
}

void ThemeController::refreshThemes() {
  auto *themeService = m_services.get<ThemeService>();
  if (!themeService) {
    return;
  }
  themeService->refresh();
  emit themesListChanged();
}

void ThemeController::applyTheme(const QString &p_themeName) {
  if (p_themeName.isEmpty()) {
    return;
  }
  if (auto *configMgr = m_services.get<ConfigMgr2>()) {
    configMgr->getCoreConfig().setTheme(p_themeName);
  }
  if (auto *themeService = m_services.get<ThemeService>()) {
    themeService->switchTheme(p_themeName);
  }
}

bool ThemeController::validateLocalFolder(const QString &p_path, QString *p_error) const {
  const QString trimmed = p_path.trimmed();
  if (trimmed.isEmpty()) {
    if (p_error) {
      *p_error = tr("Please specify a local theme folder.");
    }
    return false;
  }
  const QFileInfo fi(trimmed);
  if (!fi.exists() || !fi.isDir()) {
    if (p_error) {
      *p_error = tr("The specified folder does not exist.");
    }
    return false;
  }
  return true;
}

bool ThemeController::validateRemoteRepo(const QString &p_repo, QString *p_error) const {
  QString owner;
  QString repo;
  if (!ThemePackageService::parseRepoSpec(p_repo, &owner, &repo)) {
    if (p_error) {
      *p_error = tr("Please enter a valid repository in \"user/repo\" format.");
    }
    return false;
  }
  return true;
}

QString ThemeController::themesRootPath() const {
  if (auto *configMgr = m_services.get<ConfigMgr2>()) {
    return configMgr->getConfigDataFolder(ConfigMgr2::Themes);
  }
  return QString();
}

bool ThemeController::bundledThemesProtection(QSet<QString> *p_bundledOut) const {
  auto *configMgr = m_services.get<ConfigMgr2>();
  if (!configMgr || !configMgr->isBundledThemeNamesKnown()) {
    return false;
  }
  if (p_bundledOut) {
    *p_bundledOut = configMgr->getBundledThemeNames();
  }
  return true;
}

namespace {
const QString c_originMarkerFileName = QStringLiteral(".vx_theme_origin.json");
} // namespace

bool ThemeController::writeRemoteOriginMarker(const QString &p_themeFolder,
                                              const ThemePackageService::StagingBatch &p_batch) {
  QJsonObject obj;
  obj[QStringLiteral("source")] = ThemePackageService::sourceToString(p_batch.m_source);
  obj[QStringLiteral("repo")] = p_batch.m_repo;
  if (!p_batch.m_commit.isEmpty()) {
    obj[QStringLiteral("commit")] = p_batch.m_commit;
    // Local Add can revoke a single member and shrink the configured set.
    obj[QStringLiteral("themeCount")] = p_batch.m_themes.size();
  }
  QSaveFile f(QDir(p_themeFolder).filePath(c_originMarkerFileName));
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return false;
  }
  const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  if (f.write(payload) != payload.size()) {
    f.cancelWriting();
    return false;
  }
  return f.commit();
}

QJsonObject ThemeController::readRemoteOriginMarker(const QString &p_themeFolder) {
  QFile f(QDir(p_themeFolder).filePath(c_originMarkerFileName));
  if (FolderMetadataValidator::isLinkOrReparsePoint(f.fileName()) || !QFileInfo(f).isFile() ||
      !f.open(QIODevice::ReadOnly)) {
    return {};
  }
  return QJsonDocument::fromJson(f.readAll()).object();
}

void ThemeController::clearRemoteOriginMarker(const QString &p_themeFolder) {
  QFile::remove(QDir(p_themeFolder).filePath(c_originMarkerFileName));
}

void ThemeController::revokeRemoteOwnershipForThemes(const QStringList &p_themeNames) {
  const QString root = themesRootPath();
  for (const QString &name : p_themeNames) {
    clearRemoteOriginMarker(QDir(root).filePath(name));
  }

  auto *configMgr = m_services.get<ConfigMgr2>();
  if (!configMgr) {
    return;
  }
  QVector<CoreConfig::RemoteTheme> entries = configMgr->getCoreConfig().getRemoteThemes();
  bool changed = false;
  for (auto &entry : entries) {
    QStringList remaining;
    for (const QString &t : entry.m_themes) {
      if (p_themeNames.contains(t, Qt::CaseInsensitive)) {
        changed = true;
      } else {
        remaining.append(t);
      }
    }
    entry.m_themes = remaining;
  }
  if (changed) {
    configMgr->getCoreConfig().setRemoteThemes(entries);
  }
}

QSet<QString> ThemeController::locallyOwnedThemesForRepo(ThemePackageService::RemoteSource p_source,
                                                         const QString &p_repo,
                                                         QString *p_installedCommit) const {
  QSet<QString> owned;
  const QSet<QString> configured = themesOwnedByRepo(p_source, p_repo);
  const QDir rootDir(themesRootPath());
  const QStringList onDisk = rootDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
  const QString source = ThemePackageService::sourceToString(p_source);
  QString commit;
  bool complete = p_installedCommit && !configured.isEmpty();
  for (const QString &diskName : onDisk) {
    if (!setContainsCI(configured, diskName)) {
      continue;
    }
    const QString folder = rootDir.filePath(diskName);
    const auto marker = readRemoteOriginMarker(folder);
    if (marker.value(QStringLiteral("source")).toString().compare(source, Qt::CaseInsensitive) !=
            0 ||
        marker.value(QStringLiteral("repo")).toString().compare(p_repo, Qt::CaseInsensitive) != 0) {
      complete = false;
      continue;
    }
    if (complete) {
      const QString sha = marker.value(QStringLiteral("commit")).toString();
      complete = !sha.isEmpty() && (owned.isEmpty() || sha == commit) &&
                 marker.value(QStringLiteral("themeCount")).toInt() == configured.size() &&
                 !setContainsCI(owned, diskName);
      commit = sha;
    }
    owned.insert(diskName);
  }
  if (p_installedCommit) {
    *p_installedCommit = complete && owned.size() == configured.size() ? commit : QString();
  }
  return owned;
}

QSet<QString> ThemeController::themesOwnedByRepo(ThemePackageService::RemoteSource p_source,
                                                 const QString &p_repo) const {
  QSet<QString> owned;
  auto *configMgr = m_services.get<ConfigMgr2>();
  if (!configMgr) {
    return owned;
  }
  const QString srcStr = ThemePackageService::sourceToString(p_source);
  for (const auto &entry : configMgr->getCoreConfig().getRemoteThemes()) {
    if (entry.m_source.compare(srcStr, Qt::CaseInsensitive) == 0 &&
        entry.m_repo.compare(p_repo, Qt::CaseInsensitive) == 0) {
      for (const QString &t : entry.m_themes) {
        owned.insert(t);
      }
      break;
    }
  }
  return owned;
}

QString ThemeController::findOtherRepoOwningTheme(ThemePackageService::RemoteSource p_source,
                                                  const QString &p_repo,
                                                  const QString &p_themeName) const {
  auto *configMgr = m_services.get<ConfigMgr2>();
  if (!configMgr) {
    return QString();
  }
  const QString srcStr = ThemePackageService::sourceToString(p_source);
  for (const auto &entry : configMgr->getCoreConfig().getRemoteThemes()) {
    if (entry.m_source.compare(srcStr, Qt::CaseInsensitive) == 0 &&
        entry.m_repo.compare(p_repo, Qt::CaseInsensitive) == 0) {
      continue;
    }
    if (entry.m_themes.contains(p_themeName, Qt::CaseInsensitive)) {
      return QStringLiteral("%1:%2").arg(entry.m_source, entry.m_repo);
    }
  }
  return QString();
}

ThemeController::LocalAddResult ThemeController::addLocalTheme(const QString &p_folderPath) {
  LocalAddResult out;
  auto *pkgService = m_services.get<ThemePackageService>();
  if (!pkgService) {
    out.m_error = tr("Theme package service is not available.");
    return out;
  }

  QSet<QString> bundled;
  const bool bundledKnown = bundledThemesProtection(&bundled);
  const auto stage =
      pkgService->stageLocalTheme(p_folderPath, themesRootPath(), bundled, bundledKnown);
  if (!stage.m_ok || !stage.m_batch) {
    out.m_error = stage.m_error;
    return out;
  }

  if (!stage.m_batch->m_existingCustomThemes.isEmpty()) {
    const quint64 token = m_nextToken++;
    PendingLocalConfirmation pending;
    pending.m_batch = stage.m_batch;
    for (const QString &name : stage.m_batch->m_existingCustomThemes) {
      pending.m_confirmedOverwriteNames.insert(name);
    }
    m_pendingLocalConfirmations.insert(token, pending);
    out.m_status = LocalAddResult::Status::NeedsOverwriteConfirmation;
    out.m_collidingThemes = stage.m_batch->m_existingCustomThemes;
    out.m_confirmationToken = token;
    return out;
  }

  const auto commit = pkgService->commitStagedBatch(stage.m_batch, bundled, bundledKnown, false);
  if (!commit.m_ok) {
    out.m_error = commit.m_error;
    return out;
  }

  revokeRemoteOwnershipForThemes(commit.m_installedThemes);
  // Release staging dir before refreshing ThemeService so it is not scanned.
  stage.m_batch->m_tempDir.reset();
  refreshThemes();
  out.m_status = LocalAddResult::Status::Success;
  out.m_installedThemes = commit.m_installedThemes;
  return out;
}

ThemeController::LocalAddResult ThemeController::confirmLocalOverwrite(quint64 p_token,
                                                                       bool p_overwrite) {
  LocalAddResult out;
  if (!m_pendingLocalConfirmations.contains(p_token)) {
    out.m_error = tr("The pending theme installation is no longer available.");
    return out;
  }
  PendingLocalConfirmation pending = m_pendingLocalConfirmations.take(p_token);
  if (!p_overwrite) {
    out.m_error = tr("Cancelled.");
    return out;
  }

  auto *pkgService = m_services.get<ThemePackageService>();
  if (!pkgService) {
    out.m_error = tr("Theme package service is not available.");
    return out;
  }

  QSet<QString> bundled;
  const bool bundledKnown = bundledThemesProtection(&bundled);
  // Only overwrite the exact custom theme names that were shown to the user.
  const auto commit = pkgService->commitStagedBatch(pending.m_batch, bundled, bundledKnown, false,
                                                    pending.m_confirmedOverwriteNames);
  if (!commit.m_ok) {
    out.m_error = commit.m_error;
    return out;
  }

  revokeRemoteOwnershipForThemes(commit.m_installedThemes);
  pending.m_batch->m_tempDir.reset();
  refreshThemes();
  out.m_status = LocalAddResult::Status::Success;
  out.m_installedThemes = commit.m_installedThemes;
  return out;
}

bool ThemeController::canDeleteTheme(const QString &p_themeName) const {
  if (m_busy || p_themeName.isEmpty() || !ThemePackageService::isValidThemeName(p_themeName)) {
    return false;
  }
  QSet<QString> bundled;
  if (!bundledThemesProtection(&bundled)) {
    return false;
  }
  return !setContainsCI(bundled, p_themeName);
}

ThemeController::DeletePlan ThemeController::planDeleteTheme(const QString &p_themeName) const {
  DeletePlan plan;
  if (p_themeName.isEmpty()) {
    plan.m_error = tr("No theme selected.");
    return plan;
  }
  if (!ThemePackageService::isValidThemeName(p_themeName)) {
    plan.m_error = tr("Invalid theme name: %1").arg(p_themeName);
    return plan;
  }
  QSet<QString> bundled;
  if (!bundledThemesProtection(&bundled)) {
    plan.m_error = tr("Cannot delete theme: bundled theme protection list is unavailable.");
    return plan;
  }
  if (setContainsCI(bundled, p_themeName)) {
    plan.m_error = tr("Built-in theme \"%1\" cannot be deleted.").arg(p_themeName);
    return plan;
  }

  // Check if p_themeName is locally owned by a configured remote repository.
  // Only expand deletion to siblings that ALSO have verified local provenance
  // from the same repo (never delete unrelated or locally replaced folders).
  auto *configMgr = m_services.get<ConfigMgr2>();
  if (configMgr) {
    for (const auto &entry : configMgr->getCoreConfig().getRemoteThemes()) {
      const auto src = ThemePackageService::sourceFromString(entry.m_source);
      const QSet<QString> localOwned = locallyOwnedThemesForRepo(src, entry.m_repo);
      if (setContainsCI(localOwned, p_themeName)) {
        plan.m_hasRemoteRepo = true;
        plan.m_remoteSource = src;
        plan.m_remoteRepo = entry.m_repo;
        for (const QString &ownedName : localOwned) {
          if (!setContainsCI(bundled, ownedName) &&
              !plan.m_themesToDelete.contains(ownedName, Qt::CaseInsensitive)) {
            plan.m_themesToDelete.append(ownedName);
          }
        }
        plan.m_themesToDelete.sort(Qt::CaseInsensitive);
        break;
      }
    }
  }

  if (plan.m_themesToDelete.isEmpty()) {
    plan.m_themesToDelete.append(p_themeName);
  }
  plan.m_ok = true;
  return plan;
}

ThemeController::DeleteResult ThemeController::deleteTheme(const DeletePlan &p_confirmedPlan) {
  DeleteResult res;
  if (m_busy) {
    res.m_error = tr("Another theme operation is currently in progress.");
    return res;
  }
  if (!p_confirmedPlan.m_ok || p_confirmedPlan.m_themesToDelete.isEmpty()) {
    res.m_error =
        p_confirmedPlan.m_error.isEmpty() ? tr("Invalid delete plan.") : p_confirmedPlan.m_error;
    return res;
  }

  auto *pkgService = m_services.get<ThemePackageService>();
  auto *configMgr = m_services.get<ConfigMgr2>();
  auto *themeService = m_services.get<ThemeService>();
  if (!pkgService) {
    res.m_error = tr("Theme package service is not available.");
    return res;
  }

  QSet<QString> bundled;
  const bool bundledKnown = bundledThemesProtection(&bundled);
  if (!bundledKnown) {
    res.m_error = tr("Cannot delete theme: bundled theme protection list is unavailable.");
    return res;
  }

  auto matchesConfirmedPlan = [&](const DeletePlan &p_fresh) {
    return p_fresh.m_ok && p_fresh.m_hasRemoteRepo == p_confirmedPlan.m_hasRemoteRepo &&
           p_fresh.m_remoteSource == p_confirmedPlan.m_remoteSource &&
           p_fresh.m_remoteRepo.compare(p_confirmedPlan.m_remoteRepo, Qt::CaseInsensitive) == 0 &&
           p_fresh.m_themesToDelete == p_confirmedPlan.m_themesToDelete;
  };

  // Revalidate that the current plan matches what the user confirmed.
  if (!matchesConfirmedPlan(planDeleteTheme(p_confirmedPlan.m_themesToDelete.first()))) {
    res.m_error = tr("Theme state changed before deletion. Please try again.");
    return res;
  }

  setBusy(true);
  auto busyGuard = qScopeGuard([this]() { setBusy(false); });

  // If the active theme is being deleted, validate "aurora-light" on disk BEFORE
  // switching, switch to "aurora-light", and verify it loaded cleanly.
  const QString activeName = currentThemeName();
  const bool deletingActive = !activeName.isEmpty() && p_confirmedPlan.m_themesToDelete.contains(
                                                           activeName, Qt::CaseInsensitive);
  if (deletingActive && themeService) {
    const QString fallbackTheme = QStringLiteral("aurora-light");
    const auto *fallbackInfo = themeService->findTheme(fallbackTheme);
    const QString fallbackFolder = fallbackInfo ? fallbackInfo->m_folderPath : QString();
    bool fallbackValid = ThemePackageService::isValidThemeFolderStrict(fallbackFolder);
    if (fallbackValid) {
      QFile paletteFile(QDir(fallbackFolder).filePath(QStringLiteral("palette.json")));
      QJsonParseError parseErr;
      fallbackValid = paletteFile.open(QIODevice::ReadOnly) &&
                      QJsonDocument::fromJson(paletteFile.readAll(), &parseErr).isObject() &&
                      parseErr.error == QJsonParseError::NoError;
    }
    if (!fallbackValid) {
      res.m_error = tr("Cannot delete the active theme because the default theme \"%1\" is missing "
                       "or invalid.")
                        .arg(fallbackTheme);
      return res;
    }
    try {
      themeService->switchTheme(fallbackTheme);
    } catch (...) {
      res.m_error = tr("Failed to switch to default theme \"%1\" before deleting active theme.")
                        .arg(fallbackTheme);
      return res;
    }
    if (themeService->getCurrentTheme().name().compare(fallbackTheme, Qt::CaseInsensitive) != 0) {
      res.m_error = tr("Failed to switch to default theme \"%1\" before deleting active theme.")
                        .arg(fallbackTheme);
      return res;
    }
    if (configMgr) {
      configMgr->getCoreConfig().setTheme(fallbackTheme);
    }
    res.m_switchedToDefault = true;

    // switchTheme() processes application events; revalidate the confirmed plan
    // immediately before deleting anything from disk.
    if (!matchesConfirmedPlan(planDeleteTheme(p_confirmedPlan.m_themesToDelete.first()))) {
      res.m_error = tr("Theme state changed before deletion. Please try again.");
      return res;
    }
  }

  const auto rmRes = pkgService->removeThemes(p_confirmedPlan.m_themesToDelete, themesRootPath(),
                                              bundled, bundledKnown);
  if (!rmRes.m_ok) {
    res.m_error = rmRes.m_error;
    return res;
  }

  if (p_confirmedPlan.m_hasRemoteRepo && configMgr) {
    QVector<CoreConfig::RemoteTheme> remaining;
    const QString srcStr = ThemePackageService::sourceToString(p_confirmedPlan.m_remoteSource);
    for (const auto &entry : configMgr->getCoreConfig().getRemoteThemes()) {
      if (entry.m_source.compare(srcStr, Qt::CaseInsensitive) == 0 &&
          entry.m_repo.compare(p_confirmedPlan.m_remoteRepo, Qt::CaseInsensitive) == 0) {
        continue;
      }
      remaining.append(entry);
    }
    configMgr->getCoreConfig().setRemoteThemes(remaining);
  }

  refreshThemes();
  res.m_ok = true;
  res.m_deletedThemes = rmRes.m_removedThemes;
  return res;
}

bool ThemeController::isBusy() const { return m_busy; }

bool ThemeController::hasRemoteThemes() const {
  auto *configMgr = m_services.get<ConfigMgr2>();
  return configMgr && !configMgr->getCoreConfig().getRemoteThemes().isEmpty();
}

bool ThemeController::hasMissingRemoteThemes() const {
  auto *configMgr = m_services.get<ConfigMgr2>();
  if (!configMgr) {
    return false;
  }
  const QString root = themesRootPath();
  for (const auto &entry : configMgr->getCoreConfig().getRemoteThemes()) {
    if (entry.m_themes.isEmpty()) {
      return true;
    }
    for (const QString &themeName : entry.m_themes) {
      if (!ThemePackageService::isValidThemeFolderStrict(QDir(root).filePath(themeName))) {
        return true;
      }
    }
  }
  return false;
}

bool ThemeController::isRemoteTheme(const QString &p_themeName) const {
  auto *configMgr = m_services.get<ConfigMgr2>();
  if (!configMgr || p_themeName.isEmpty()) {
    return false;
  }
  for (const auto &entry : configMgr->getCoreConfig().getRemoteThemes()) {
    const auto src = ThemePackageService::sourceFromString(entry.m_source);
    const QSet<QString> owned = locallyOwnedThemesForRepo(src, entry.m_repo);
    if (setContainsCI(owned, p_themeName)) {
      return true;
    }
  }
  return false;
}

bool ThemeController::canUpdateTheme(const QString &p_themeName) const {
  if (m_busy) {
    return false;
  }
  return isRemoteTheme(p_themeName) || hasMissingRemoteThemes();
}

bool ThemeController::startUpdateTheme(const QString &p_themeName) {
  if (m_busy) {
    return false;
  }
  auto *configMgr = m_services.get<ConfigMgr2>();
  auto *pkgService = m_services.get<ThemePackageService>();
  if (!configMgr || !pkgService) {
    return false;
  }

  QVector<ThemePackageService::RemoteRepoSpec> specs;
  if (!p_themeName.isEmpty()) {
    for (const auto &entry : configMgr->getCoreConfig().getRemoteThemes()) {
      const auto src = ThemePackageService::sourceFromString(entry.m_source);
      QString installedCommit;
      const auto owned = locallyOwnedThemesForRepo(src, entry.m_repo, &installedCommit);
      if (setContainsCI(owned, p_themeName)) {
        specs.append(
            ThemePackageService::RemoteRepoSpec{src, entry.m_repo, installedCommit, owned});
        break;
      }
    }
  }

  // If selected theme is not remote, fall back to syncing only missing remote repos.
  if (specs.isEmpty()) {
    const QString root = themesRootPath();
    for (const auto &entry : configMgr->getCoreConfig().getRemoteThemes()) {
      bool missing = entry.m_themes.isEmpty();
      for (const QString &t : entry.m_themes) {
        if (!ThemePackageService::isValidThemeFolderStrict(QDir(root).filePath(t))) {
          missing = true;
          break;
        }
      }
      if (missing) {
        specs.append(ThemePackageService::RemoteRepoSpec{
            ThemePackageService::sourceFromString(entry.m_source), entry.m_repo, {}, {}});
      }
    }
  }

  if (specs.isEmpty()) {
    UpdateSummary summary;
    emit updateRemoteThemesFinished(summary);
    return true;
  }

  QSet<QString> bundled;
  const bool bundledKnown = bundledThemesProtection(&bundled);
  if (!bundledKnown) {
    UpdateSummary summary;
    summary.m_totalRepos = specs.size();
    summary.m_errors.append(
        tr("Cannot update themes: bundled theme protection list is unavailable."));
    emit updateRemoteThemesFinished(summary);
    return false;
  }

  const quint64 opId =
      pkgService->startStageRemoteBatch(specs, themesRootPath(), bundled, bundledKnown);
  if (opId == 0) {
    UpdateSummary summary;
    summary.m_totalRepos = specs.size();
    summary.m_errors.append(
        tr("A previous theme download is still cancelling. Please try again in a moment."));
    emit updateRemoteThemesFinished(summary);
    return false;
  }

  m_activeUpdate = QSharedPointer<ActiveUpdateBatch>::create();
  m_activeUpdate->m_opId = opId;
  m_activeUpdate->m_summary.m_totalRepos = specs.size();
  m_waitingForUpdateConfirmation = false;
  setBusy(true);
  return true;
}

void ThemeController::setBusy(bool p_busy) {
  if (m_busy == p_busy) {
    return;
  }
  m_busy = p_busy;
  emit busyChanged(m_busy);
}

bool ThemeController::startAddRemoteTheme(ThemePackageService::RemoteSource p_source,
                                          const QString &p_repo) {
  if (m_busy) {
    return false;
  }

  QString error;
  if (!validateRemoteRepo(p_repo, &error)) {
    emit addRemoteThemeFailed(error);
    return false;
  }

  auto *pkgService = m_services.get<ThemePackageService>();
  if (!pkgService) {
    emit addRemoteThemeFailed(tr("Theme package service is not available."));
    return false;
  }

  QSet<QString> bundled;
  const bool bundledKnown = bundledThemesProtection(&bundled);
  if (!bundledKnown) {
    emit addRemoteThemeFailed(
        tr("Cannot install theme: bundled theme protection list is unavailable."));
    return false;
  }

  const quint64 opId =
      pkgService->startStageRemoteTheme(p_source, p_repo, themesRootPath(), bundled, bundledKnown);
  if (opId == 0) {
    emit addRemoteThemeFailed(
        tr("A previous theme download is still cancelling. Please try again in a moment."));
    return false;
  }

  m_activeAddOpId = opId;
  setBusy(true);
  return true;
}

bool ThemeController::commitRemoteBatch(
    const QSharedPointer<ThemePackageService::StagingBatch> &p_batch, bool p_overwriteAllCustom,
    const QSet<QString> &p_allowedOverwrite, bool p_refreshNow, QStringList *p_installedOut,
    QString *p_errorOut) {
  auto *pkgService = m_services.get<ThemePackageService>();
  if (!pkgService) {
    if (p_errorOut) {
      *p_errorOut = tr("Theme package service is not available.");
    }
    return false;
  }

  // Write and verify local remote-origin markers inside each STAGED theme
  // folder BEFORE publication so a marker write failure aborts cleanly.
  for (const auto &staged : p_batch->m_themes) {
    if (!writeRemoteOriginMarker(staged.m_stagedPath, *p_batch)) {
      if (p_errorOut) {
        *p_errorOut =
            tr("Failed to write provenance metadata for theme \"%1\".").arg(staged.m_name);
      }
      return false;
    }
  }

  QSet<QString> bundled;
  const bool bundledKnown = bundledThemesProtection(&bundled);
  const auto commit = pkgService->commitStagedBatch(p_batch, bundled, bundledKnown,
                                                    p_overwriteAllCustom, p_allowedOverwrite);
  if (!commit.m_ok) {
    if (p_errorOut) {
      *p_errorOut = commit.m_error;
    }
    return false;
  }

  if (auto *configMgr = m_services.get<ConfigMgr2>()) {
    CoreConfig::RemoteTheme entry;
    entry.m_source = ThemePackageService::sourceToString(p_batch->m_source);
    entry.m_repo = p_batch->m_repo;
    entry.m_themes = commit.m_installedThemes;
    configMgr->getCoreConfig().upsertRemoteTheme(entry);
  }

  if (p_installedOut) {
    *p_installedOut = commit.m_installedThemes;
  }
  // Release staging dir before refreshing ThemeService so it is not scanned.
  p_batch->m_tempDir.reset();
  if (p_refreshNow) {
    refreshThemes();
  }
  return true;
}

void ThemeController::onRemoteThemeStaged(quint64 p_opId,
                                          const ThemePackageService::StageResult &p_result) {
  if (p_opId != m_activeAddOpId) {
    return;
  }
  m_activeAddOpId = 0;

  if (!p_result.m_ok || !p_result.m_batch) {
    setBusy(false);
    if (!p_result.m_cancelled) {
      emit addRemoteThemeFailed(p_result.m_error);
    }
    return;
  }

  const auto batch = p_result.m_batch;

  // Reject if another configured remote repo already claims any theme in this batch.
  for (const auto &staged : batch->m_themes) {
    const QString otherOwner =
        findOtherRepoOwningTheme(batch->m_source, batch->m_repo, staged.m_name);
    if (!otherOwner.isEmpty()) {
      setBusy(false);
      emit addRemoteThemeFailed(tr("Theme \"%1\" is already managed by remote repository \"%2\".")
                                    .arg(staged.m_name, otherOwner));
      return;
    }
  }

  if (!batch->m_existingCustomThemes.isEmpty()) {
    const quint64 token = m_nextToken++;
    PendingConfirmation pending;
    pending.m_isUpdateBatchItem = false;
    pending.m_batch = batch;
    pending.m_collidingThemes = batch->m_existingCustomThemes;
    m_pendingRemoteConfirmations.insert(token, pending);
    emit overwriteConfirmationRequested(token, batch->m_repo, pending.m_collidingThemes);
    return;
  }

  QStringList installed;
  QString error;
  const bool ok = commitRemoteBatch(batch, false, {}, true, &installed, &error);
  setBusy(false);
  if (ok) {
    emit addRemoteThemeFinished(installed);
  } else {
    emit addRemoteThemeFailed(error);
  }
}

void ThemeController::confirmRemoteOverwrite(quint64 p_token, bool p_overwrite) {
  if (!m_pendingRemoteConfirmations.contains(p_token)) {
    return;
  }
  PendingConfirmation pending = m_pendingRemoteConfirmations.take(p_token);

  // Re-verify cross-repository ownership before committing.
  for (const auto &staged : pending.m_batch->m_themes) {
    const QString otherOwner =
        findOtherRepoOwningTheme(pending.m_batch->m_source, pending.m_batch->m_repo, staged.m_name);
    if (!otherOwner.isEmpty()) {
      const QString err = tr("Theme \"%1\" is already managed by remote repository \"%2\".")
                              .arg(staged.m_name, otherOwner);
      if (!pending.m_isUpdateBatchItem) {
        setBusy(false);
        emit addRemoteThemeFailed(err);
        return;
      }
      m_waitingForUpdateConfirmation = false;
      if (m_activeUpdate) {
        m_activeUpdate->m_summary.m_errors.append(
            QStringLiteral("%1: %2").arg(pending.m_batch->m_repo, err));
        processNextUpdateBatchItem();
      } else {
        setBusy(false);
      }
      return;
    }
  }

  // Recompute locally verified ownership right before commit so a theme that
  // lost its provenance while confirmation was pending cannot be silently
  // overwritten. Combine with ONLY the exact colliding names confirmed by user.
  QSet<QString> allowed;
  if (pending.m_isUpdateBatchItem) {
    allowed = locallyOwnedThemesForRepo(pending.m_batch->m_source, pending.m_batch->m_repo);
  }
  for (const QString &name : pending.m_collidingThemes) {
    allowed.insert(name);
  }

  if (!pending.m_isUpdateBatchItem) {
    if (!p_overwrite) {
      setBusy(false);
      return;
    }
    QStringList installed;
    QString error;
    const bool ok = commitRemoteBatch(pending.m_batch, false, allowed, true, &installed, &error);
    setBusy(false);
    if (ok) {
      emit addRemoteThemeFinished(installed);
    } else {
      emit addRemoteThemeFailed(error);
    }
    return;
  }

  // Update batch item confirmation.
  m_waitingForUpdateConfirmation = false;
  if (!m_activeUpdate) {
    setBusy(false);
    return;
  }

  if (!p_overwrite) {
    ++m_activeUpdate->m_summary.m_skippedRepos;
  } else {
    QStringList installed;
    QString error;
    if (commitRemoteBatch(pending.m_batch, false, allowed, false, &installed, &error)) {
      ++m_activeUpdate->m_summary.m_updatedRepos;
      m_activeUpdate->m_summary.m_installedThemes.append(installed);
    } else {
      m_activeUpdate->m_summary.m_errors.append(
          QStringLiteral("%1: %2").arg(pending.m_batch->m_repo, error));
    }
  }

  processNextUpdateBatchItem();
}

bool ThemeController::startUpdateRemoteThemes() {
  if (m_busy) {
    return false;
  }

  auto *configMgr = m_services.get<ConfigMgr2>();
  auto *pkgService = m_services.get<ThemePackageService>();
  if (!configMgr || !pkgService) {
    return false;
  }

  const auto remoteThemes = configMgr->getCoreConfig().getRemoteThemes();
  if (remoteThemes.isEmpty()) {
    UpdateSummary summary;
    emit updateRemoteThemesFinished(summary);
    return true;
  }

  QSet<QString> bundled;
  const bool bundledKnown = bundledThemesProtection(&bundled);
  if (!bundledKnown) {
    UpdateSummary summary;
    summary.m_totalRepos = remoteThemes.size();
    summary.m_errors.append(
        tr("Cannot update themes: bundled theme protection list is unavailable."));
    emit updateRemoteThemesFinished(summary);
    return false;
  }

  QVector<ThemePackageService::RemoteRepoSpec> specs;
  specs.reserve(remoteThemes.size());
  for (const auto &entry : remoteThemes) {
    const auto source = ThemePackageService::sourceFromString(entry.m_source);
    QString installedCommit;
    const auto owned = locallyOwnedThemesForRepo(source, entry.m_repo, &installedCommit);
    specs.append(ThemePackageService::RemoteRepoSpec{source, entry.m_repo, installedCommit, owned});
  }

  const quint64 opId =
      pkgService->startStageRemoteBatch(specs, themesRootPath(), bundled, bundledKnown);
  if (opId == 0) {
    UpdateSummary summary;
    summary.m_totalRepos = specs.size();
    summary.m_errors.append(
        tr("A previous theme download is still cancelling. Please try again in a moment."));
    emit updateRemoteThemesFinished(summary);
    return false;
  }

  m_activeUpdate = QSharedPointer<ActiveUpdateBatch>::create();
  m_activeUpdate->m_opId = opId;
  m_activeUpdate->m_summary.m_totalRepos = specs.size();
  m_waitingForUpdateConfirmation = false;
  setBusy(true);
  return true;
}

void ThemeController::onRemoteRepoStaged(quint64 p_opId, int p_index, int p_total,
                                         const ThemePackageService::StageResult &p_result) {
  Q_UNUSED(p_index);
  Q_UNUSED(p_total);
  if (!m_activeUpdate || p_opId != m_activeUpdate->m_opId) {
    return;
  }

  if (p_result.m_upToDate) {
    ++m_activeUpdate->m_summary.m_upToDateRepos;
    return;
  }
  if (!p_result.m_ok || !p_result.m_batch) {
    if (!p_result.m_cancelled) {
      m_activeUpdate->m_summary.m_errors.append(p_result.m_error);
    }
    return;
  }

  m_activeUpdate->m_pendingBatches.append(p_result.m_batch);
  if (!m_waitingForUpdateConfirmation) {
    processNextUpdateBatchItem();
  }
}

void ThemeController::onRemoteBatchFinished(quint64 p_opId, bool p_cancelled) {
  if (!m_activeUpdate || p_opId != m_activeUpdate->m_opId) {
    return;
  }
  m_activeUpdate->m_stagingFinished = true;
  m_activeUpdate->m_summary.m_cancelled = p_cancelled;
  if (!m_waitingForUpdateConfirmation) {
    processNextUpdateBatchItem();
  }
}

void ThemeController::processNextUpdateBatchItem() {
  if (!m_activeUpdate) {
    return;
  }

  while (!m_activeUpdate->m_pendingBatches.isEmpty()) {
    auto batch = m_activeUpdate->m_pendingBatches.takeFirst();

    // Check cross-repository ownership conflicts first.
    QString conflictErr;
    for (const auto &staged : batch->m_themes) {
      const QString otherOwner =
          findOtherRepoOwningTheme(batch->m_source, batch->m_repo, staged.m_name);
      if (!otherOwner.isEmpty()) {
        conflictErr = tr("Theme \"%1\" is already managed by remote repository \"%2\".")
                          .arg(staged.m_name, otherOwner);
        break;
      }
    }
    if (!conflictErr.isEmpty()) {
      m_activeUpdate->m_summary.m_errors.append(
          QStringLiteral("%1: %2").arg(batch->m_repo, conflictErr));
      continue;
    }

    // Only themes with locally verified remote-origin markers for this repo
    // can be updated silently; any unrelated custom theme (including a synced
    // collision on a new device or a theme replaced via Local Add) MUST prompt.
    const QSet<QString> owned = locallyOwnedThemesForRepo(batch->m_source, batch->m_repo);
    QStringList unrelatedCollisions;
    for (const QString &existingName : batch->m_existingCustomThemes) {
      if (!setContainsCI(owned, existingName)) {
        unrelatedCollisions.append(existingName);
      }
    }

    if (!unrelatedCollisions.isEmpty()) {
      const quint64 token = m_nextToken++;
      PendingConfirmation pending;
      pending.m_isUpdateBatchItem = true;
      pending.m_batch = batch;
      pending.m_ownedThemes = owned;
      pending.m_collidingThemes = unrelatedCollisions;
      m_pendingRemoteConfirmations.insert(token, pending);
      m_waitingForUpdateConfirmation = true;
      emit overwriteConfirmationRequested(token, batch->m_repo, unrelatedCollisions);
      return;
    }

    QStringList installed;
    QString error;
    if (commitRemoteBatch(batch, false, owned, false, &installed, &error)) {
      ++m_activeUpdate->m_summary.m_updatedRepos;
      m_activeUpdate->m_summary.m_installedThemes.append(installed);
    } else {
      m_activeUpdate->m_summary.m_errors.append(QStringLiteral("%1: %2").arg(batch->m_repo, error));
    }
  }

  finishUpdateBatchIfDone();
}

void ThemeController::finishUpdateBatchIfDone() {
  if (!m_activeUpdate || !m_activeUpdate->m_stagingFinished ||
      !m_activeUpdate->m_pendingBatches.isEmpty() || m_waitingForUpdateConfirmation) {
    return;
  }

  UpdateSummary summary = m_activeUpdate->m_summary;
  m_activeUpdate.reset();
  if (summary.m_updatedRepos > 0) {
    refreshThemes();
  }
  setBusy(false);
  emit updateRemoteThemesFinished(summary);
}

void ThemeController::cancelActiveOperation() {
  m_activeAddOpId = 0;
  m_pendingRemoteConfirmations.clear();
  m_waitingForUpdateConfirmation = false;
  if (auto *pkgService = m_services.get<ThemePackageService>()) {
    pkgService->cancel();
  }
  if (m_activeUpdate) {
    UpdateSummary summary = m_activeUpdate->m_summary;
    summary.m_cancelled = true;
    m_activeUpdate.reset();
    if (summary.m_updatedRepos > 0) {
      refreshThemes();
    }
    setBusy(false);
    emit updateRemoteThemesFinished(summary);
    return;
  }
  setBusy(false);
}

bool ThemeController::hasPendingRemoteConfirmation() const {
  return !m_pendingRemoteConfirmations.isEmpty();
}

ThemeController::PendingConfirmationInfo ThemeController::pendingRemoteConfirmation() const {
  PendingConfirmationInfo info;
  if (m_pendingRemoteConfirmations.isEmpty()) {
    return info;
  }
  const auto it = m_pendingRemoteConfirmations.cbegin();
  info.m_token = it.key();
  info.m_repo = it.value().m_batch ? it.value().m_batch->m_repo : QString();
  info.m_collidingThemes = it.value().m_collidingThemes;
  return info;
}

void ThemeController::declinePendingRemoteConfirmations() {
  const QList<quint64> tokens = m_pendingRemoteConfirmations.keys();
  for (quint64 token : tokens) {
    confirmRemoteOverwrite(token, false);
  }
}
