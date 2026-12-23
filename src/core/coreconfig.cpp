#include "coreconfig.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>
#include <QMetaEnum>

#include <utils/utils.h>

using namespace vnotex;

namespace {
const int c_defaultSearchMaxResults = 1000;
const int c_minSearchMaxResults = 1;
const int c_maxSearchMaxResults = 100000;
const int c_defaultRecycleBinRetentionDays = 60;
const int c_minRecycleBinRetentionDays = 1;
const int c_maxRecycleBinRetentionDays = 3650;
} // namespace

#define READSTR(key) readString(p_jobj, (key))
#define READINT(key) readInt(p_jobj, (key))
#define READBOOL(key) readBool(p_jobj, (key))
#define READSTRLIST(key) readStringList(p_jobj, (key))

QStringList CoreConfig::s_availableLocales;

CoreConfig::CoreConfig(IConfigMgr *p_mgr, IConfig *p_topConfig) : IConfig(p_mgr, p_topConfig) {
  m_sectionName = QStringLiteral("core");
  initDefaults();
}

const QString &CoreConfig::getTheme() const { return m_theme; }

void CoreConfig::setTheme(const QString &p_name) { updateConfig(m_theme, p_name, this); }
const QVector<CoreConfig::RemoteTheme> &CoreConfig::getRemoteThemes() const {
  return m_remoteThemes;
}

void CoreConfig::setRemoteThemes(const QVector<RemoteTheme> &p_themes) {
  updateConfig(m_remoteThemes, p_themes, this);
}

void CoreConfig::upsertRemoteTheme(const RemoteTheme &p_theme) {
  RemoteTheme normalized;
  normalized.m_source = normalizeUpdateSource(p_theme.m_source);
  normalized.m_repo = p_theme.m_repo.trimmed();
  if (normalized.m_repo.isEmpty()) {
    return;
  }
  for (const auto &theme : p_theme.m_themes) {
    const QString trimmed = theme.trimmed();
    if (!trimmed.isEmpty() && !normalized.m_themes.contains(trimmed, Qt::CaseInsensitive)) {
      normalized.m_themes.append(trimmed);
    }
  }

  QVector<RemoteTheme> updated = m_remoteThemes;
  bool replaced = false;
  for (auto &existing : updated) {
    if (existing.m_source.compare(normalized.m_source, Qt::CaseInsensitive) == 0 &&
        existing.m_repo.compare(normalized.m_repo, Qt::CaseInsensitive) == 0) {
      existing = normalized;
      replaced = true;
      break;
    }
  }
  if (!replaced) {
    updated.append(normalized);
  }
  updateConfig(m_remoteThemes, updated, this);
}

const QString &CoreConfig::getAppName() const { return m_appName; }

void CoreConfig::setAppName(const QString &p_name) {
  updateConfig(m_appName, normalizeAppName(p_name), this);
}

void CoreConfig::fromJson(const QJsonObject &p_jobj) {

  m_theme = READSTR(QStringLiteral("theme"));

  m_appName = normalizeAppName(READSTR(QStringLiteral("appName")));

  m_locale = READSTR(QStringLiteral("locale"));
  if (!m_locale.isEmpty() && !getAvailableLocales().contains(m_locale)) {
    m_locale = QStringLiteral("en_US");
  }

  m_allowCtrlAltShortcuts = p_jobj.value(QStringLiteral("allowCtrlAltShortcuts")).toBool(true);
  loadShortcuts(p_jobj.value(QStringLiteral("shortcuts")).toObject());

  m_shortcutLeaderKey = READSTR(QStringLiteral("shortcutLeaderKey"));
  m_shortcutLeaderKeyFiltered = false;

  m_toolBarIconSize = READINT(QStringLiteral("toolbarIconSize"));
  if (m_toolBarIconSize <= 0) {
    m_toolBarIconSize = 18;
  }

  m_docksTabBarIconSize = READINT(QStringLiteral("docksTabbarIconSize"));
  if (m_docksTabBarIconSize <= 0) {
    m_docksTabBarIconSize = 18;
  }

  loadNoteManagement(p_jobj.value(QStringLiteral("noteManagement")).toObject());

  m_checkForUpdatesOnStartEnabled = READBOOL(QStringLiteral("checkForUpdatesOnStart"));

  m_toolTipsEnabled = READBOOL(QStringLiteral("toolTipsEnabled"));

  m_confirmExternalLinks = p_jobj.value(QStringLiteral("confirmExternalLinks")).toBool(true);

  m_updateSource = normalizeUpdateSource(READSTR(QStringLiteral("updateSource")));

  m_skippedUpdateVersion = READSTR(QStringLiteral("skippedUpdateVersion"));

  m_recycleBinAutoCleanupEnabled = READBOOL(QStringLiteral("recycleBinAutoCleanupEnabled"));

  const auto retentionDaysKey = QStringLiteral("recycleBinRetentionDays");
  m_recycleBinRetentionDays = p_jobj.contains(retentionDaysKey)
                                  ? qBound(c_minRecycleBinRetentionDays, READINT(retentionDaysKey),
                                           c_maxRecycleBinRetentionDays)
                                  : c_defaultRecycleBinRetentionDays;

  m_recycleBinCleanupEnabledSinceUtc =
      parseTimestamp(read(p_jobj, QStringLiteral("recycleBinCleanupEnabledSinceUtc")));

  m_historyMaxCount = READINT(QStringLiteral("historyMaxCount"));
  if (m_historyMaxCount < 0) {
    m_historyMaxCount = 100;
  }

  m_searchMaxResults = READINT(QStringLiteral("searchMaxResults"));
  if (m_searchMaxResults <= 0) {
    m_searchMaxResults = c_defaultSearchMaxResults;
  } else if (m_searchMaxResults > c_maxSearchMaxResults) {
    m_searchMaxResults = c_maxSearchMaxResults;
  }

  {
    auto lineEnding = READSTR(QStringLiteral("lineEnding"));
    m_lineEnding = stringToLineEndingPolicy(lineEnding);
  }

  {
    auto mode = READSTR(QStringLiteral("defaultOpenMode"));
    m_defaultOpenMode = stringToViewWindowMode(mode);
  }
  m_alwaysOpenNotesInNewTabs =
      p_jobj.value(QStringLiteral("alwaysOpenNotesInNewTabs")).toBool(true);

  loadUnitedEntry(p_jobj);
  loadRemoteThemes(p_jobj);
}

QJsonObject CoreConfig::toJson() const {
  QJsonObject obj;
  obj[QStringLiteral("theme")] = m_theme;
  obj[QStringLiteral("remoteThemes")] = saveRemoteThemes();
  obj[QStringLiteral("appName")] = m_appName;
  obj[QStringLiteral("locale")] = m_locale;
  obj[QStringLiteral("allowCtrlAltShortcuts")] = m_allowCtrlAltShortcuts;
  obj[QStringLiteral("shortcuts")] = saveShortcuts();
  obj[QStringLiteral("shortcutLeaderKey")] = m_shortcutLeaderKey;
  obj[QStringLiteral("toolbarIconSize")] = m_toolBarIconSize;
  obj[QStringLiteral("docksTabbarIconSize")] = m_docksTabBarIconSize;
  obj[QStringLiteral("checkForUpdatesOnStart")] = m_checkForUpdatesOnStartEnabled;
  obj[QStringLiteral("toolTipsEnabled")] = m_toolTipsEnabled;
  obj[QStringLiteral("confirmExternalLinks")] = m_confirmExternalLinks;
  obj[QStringLiteral("updateSource")] = m_updateSource;
  obj[QStringLiteral("skippedUpdateVersion")] = m_skippedUpdateVersion;
  obj[QStringLiteral("recycleBinAutoCleanupEnabled")] = m_recycleBinAutoCleanupEnabled;
  obj[QStringLiteral("recycleBinRetentionDays")] = m_recycleBinRetentionDays;
  obj[QStringLiteral("recycleBinCleanupEnabledSinceUtc")] =
      QString::number(m_recycleBinCleanupEnabledSinceUtc);
  obj[QStringLiteral("historyMaxCount")] = m_historyMaxCount;
  obj[QStringLiteral("searchMaxResults")] = m_searchMaxResults;
  obj[QStringLiteral("lineEnding")] = lineEndingPolicyToString(m_lineEnding);
  obj[QStringLiteral("unitedEntry")] = saveUnitedEntry();
  obj[QStringLiteral("defaultOpenMode")] = viewWindowModeToString(m_defaultOpenMode);
  obj[QStringLiteral("alwaysOpenNotesInNewTabs")] = m_alwaysOpenNotesInNewTabs;
  return obj;
}

const QString &CoreConfig::getLocale() const { return m_locale; }

void CoreConfig::setLocale(const QString &p_locale) { updateConfig(m_locale, p_locale, this); }

QString CoreConfig::getLocaleToUse() const { return QLocale().name(); }

const QStringList &CoreConfig::getAvailableLocales() {
  if (s_availableLocales.isEmpty()) {
    s_availableLocales << QStringLiteral("en_US");
    s_availableLocales << QStringLiteral("zh_CN");
    s_availableLocales << QStringLiteral("ja_JP");
    s_availableLocales << QStringLiteral("ko_KR");
  }

  return s_availableLocales;
}

void CoreConfig::loadShortcuts(const QJsonObject &p_jobj) {
  static const auto indexOfShortcutEnum =
      CoreConfig::staticMetaObject.indexOfEnumerator("Shortcut");
  Q_ASSERT(indexOfShortcutEnum >= 0);
  const auto metaEnum = CoreConfig::staticMetaObject.enumerator(indexOfShortcutEnum);
  // Skip the Max flag.
  for (int i = 0; i < metaEnum.keyCount() - 1; ++i) {
    m_shortcuts[i] = readString(p_jobj, metaEnum.key(i));
  }

  // Back-compat: CloseTab was renamed to CloseFocus. Preserve a user's
  // customized legacy binding. Saving will thereafter emit only "CloseFocus".
  if (!p_jobj.contains(QStringLiteral("CloseFocus")) &&
      p_jobj.contains(QStringLiteral("CloseTab"))) {
    m_shortcuts[Shortcut::CloseFocus] = readString(p_jobj, QStringLiteral("CloseTab"));
  }
  m_effectiveShortcuts = m_shortcuts;
}

void CoreConfig::loadNoteManagement(const QJsonObject &p_jobj) {
  // External node.
  const auto externalNodeObj = p_jobj.value(QStringLiteral("externalNode")).toObject();
  m_externalNodeExcludePatterns =
      readStringList(externalNodeObj, QStringLiteral("excludePatterns"));
}

QJsonObject CoreConfig::saveShortcuts() const {
  QJsonObject obj;
  static const auto indexOfShortcutEnum =
      CoreConfig::staticMetaObject.indexOfEnumerator("Shortcut");
  Q_ASSERT(indexOfShortcutEnum >= 0);
  const auto metaEnum = CoreConfig::staticMetaObject.enumerator(indexOfShortcutEnum);
  // Skip the Max flag.
  for (int i = 0; i < metaEnum.keyCount() - 1; ++i) {
    obj[metaEnum.key(i)] = m_shortcuts[i];
  }
  return obj;
}

const QString &CoreConfig::getShortcut(Shortcut p_shortcut) const {
  Q_ASSERT(p_shortcut < Shortcut::MaxShortcut);
  return m_effectiveShortcuts.at(p_shortcut);
}

const QStringList &CoreConfig::getConfiguredShortcuts() const { return m_shortcuts; }

void CoreConfig::setConfiguredShortcuts(const QStringList &p_shortcuts) {
  if (p_shortcuts.size() == MaxShortcut) {
    updateConfig(m_shortcuts, p_shortcuts, this);
  }
}

const QStringList &CoreConfig::defaultShortcuts() {
  static const auto c_defaults = []() {
    QStringList shortcuts(MaxShortcut);
    shortcuts[Shortcut::FullScreen] = QStringLiteral("F11");
    shortcuts[Shortcut::StayOnTop] = QStringLiteral("F10");
    shortcuts[Shortcut::ExpandContentArea] = QStringLiteral("Ctrl+G, E");
    shortcuts[Shortcut::Settings] = QStringLiteral("Ctrl+Alt+P");
    shortcuts[Shortcut::NewNote] = QStringLiteral("Ctrl+Alt+N");
    shortcuts[Shortcut::NewQuickNote] = QStringLiteral("Ctrl+Alt+Q");
    shortcuts[Shortcut::NewFolder] = QStringLiteral("Ctrl+Alt+S");
    shortcuts[Shortcut::CloseFocus] = QStringLiteral("Ctrl+G, X");
    shortcuts[Shortcut::CloseAllTabs] = QStringLiteral("");
    shortcuts[Shortcut::CloseOtherTabs] = QStringLiteral("");
    shortcuts[Shortcut::CloseTabsToTheLeft] = QStringLiteral("");
    shortcuts[Shortcut::CloseTabsToTheRight] = QStringLiteral("");
    shortcuts[Shortcut::NavigationDock] = QStringLiteral("Ctrl+G, A");
    shortcuts[Shortcut::OutlineDock] = QStringLiteral("Ctrl+G, U");
    shortcuts[Shortcut::SearchDock] = QStringLiteral("");
    shortcuts[Shortcut::SnippetDock] = QStringLiteral("Ctrl+G, S");
    shortcuts[Shortcut::LocationListDock] = QStringLiteral("Ctrl+G, C");
    shortcuts[Shortcut::HistoryDock] = QStringLiteral("");
    shortcuts[Shortcut::TagDock] = QStringLiteral("");
    shortcuts[Shortcut::ConsoleDock] = QStringLiteral("");
    shortcuts[Shortcut::Search] = QStringLiteral("Ctrl+Alt+F");
    shortcuts[Shortcut::NavigationMode] = QStringLiteral("Ctrl+G, W");
    shortcuts[Shortcut::LocateNode] = QStringLiteral("Ctrl+G, D");
    shortcuts[Shortcut::VerticalSplit] = QStringLiteral("Ctrl+G, \\");
    shortcuts[Shortcut::HorizontalSplit] = QStringLiteral("Ctrl+G, -");
    shortcuts[Shortcut::MaximizeSplit] = QStringLiteral("Ctrl+G, Shift+\\");
    shortcuts[Shortcut::DistributeSplits] = QStringLiteral("Ctrl+G, =");
    shortcuts[Shortcut::RemoveSplitAndWorkspace] = QStringLiteral("Ctrl+G, R");
    shortcuts[Shortcut::NewWorkspace] = QStringLiteral("");
    shortcuts[Shortcut::Export] = QStringLiteral("Ctrl+G, T");
    shortcuts[Shortcut::Quit] = QStringLiteral("Ctrl+Q");
    shortcuts[Shortcut::QuickAccess] = QStringLiteral("Ctrl+Alt+I");
    shortcuts[Shortcut::ActivateTab1] = QStringLiteral("Ctrl+G, 1");
    shortcuts[Shortcut::ActivateTab2] = QStringLiteral("Ctrl+G, 2");
    shortcuts[Shortcut::ActivateTab3] = QStringLiteral("Ctrl+G, 3");
    shortcuts[Shortcut::ActivateTab4] = QStringLiteral("Ctrl+G, 4");
    shortcuts[Shortcut::ActivateTab5] = QStringLiteral("Ctrl+G, 5");
    shortcuts[Shortcut::ActivateTab6] = QStringLiteral("Ctrl+G, 6");
    shortcuts[Shortcut::ActivateTab7] = QStringLiteral("Ctrl+G, 7");
    shortcuts[Shortcut::ActivateTab8] = QStringLiteral("Ctrl+G, 8");
    shortcuts[Shortcut::ActivateTab9] = QStringLiteral("Ctrl+G, 9");
    shortcuts[Shortcut::AlternateTab] = QStringLiteral("Ctrl+G, 0");
    shortcuts[Shortcut::ActivateNextTab] = QStringLiteral("Ctrl+G, N");
    shortcuts[Shortcut::ActivatePreviousTab] = QStringLiteral("Ctrl+G, P");
    shortcuts[Shortcut::FocusContentArea] = QStringLiteral("Ctrl+G, Y");
    shortcuts[Shortcut::OpenWithDefaultProgram] = QStringLiteral("F9");
    shortcuts[Shortcut::OneSplitLeft] = QStringLiteral("Ctrl+G, H");
    shortcuts[Shortcut::OneSplitDown] = QStringLiteral("Ctrl+G, J");
    shortcuts[Shortcut::OneSplitUp] = QStringLiteral("Ctrl+G, K");
    shortcuts[Shortcut::OneSplitRight] = QStringLiteral("Ctrl+G, L");
    shortcuts[Shortcut::MoveOneSplitLeft] = QStringLiteral("Ctrl+G, Shift+H");
    shortcuts[Shortcut::MoveOneSplitDown] = QStringLiteral("Ctrl+G, Shift+J");
    shortcuts[Shortcut::MoveOneSplitUp] = QStringLiteral("Ctrl+G, Shift+K");
    shortcuts[Shortcut::MoveOneSplitRight] = QStringLiteral("Ctrl+G, Shift+L");
    shortcuts[Shortcut::Detach] = QStringLiteral("Ctrl+G, Shift+D");
    shortcuts[Shortcut::OpenLastClosedFile] = QStringLiteral("Ctrl+Shift+T");
    shortcuts[Shortcut::UnitedEntry] = QStringLiteral("Ctrl+G, G");
    shortcuts[Shortcut::Copy] = QStringLiteral("Ctrl+C");
    shortcuts[Shortcut::Cut] = QStringLiteral("Ctrl+X");
    shortcuts[Shortcut::Paste] = QStringLiteral("Ctrl+V");
    shortcuts[Shortcut::Properties] = QStringLiteral("F2");
    shortcuts[Shortcut::Global_WakeUp] = QStringLiteral("Ctrl+Alt+U");
    return shortcuts;
  }();
  return c_defaults;
}

bool CoreConfig::isCtrlAltShortcutsAllowed() const { return m_allowCtrlAltShortcuts; }

void CoreConfig::setCtrlAltShortcutsAllowed(bool p_allowed) {
  // The masks and registered shortcuts stay unchanged until the next config load.
  updateConfig(m_allowCtrlAltShortcuts, p_allowed, this);
}

int CoreConfig::getToolBarIconSize() const { return m_toolBarIconSize; }

void CoreConfig::setToolBarIconSize(int p_size) {
  Q_ASSERT(p_size > 0);
  updateConfig(m_toolBarIconSize, p_size, this);
}

int CoreConfig::getDocksTabBarIconSize() const { return m_docksTabBarIconSize; }

void CoreConfig::setDocksTabBarIconSize(int p_size) {
  Q_ASSERT(p_size > 0);
  updateConfig(m_docksTabBarIconSize, p_size, this);
}

const QStringList &CoreConfig::getExternalNodeExcludePatterns() const {
  return m_externalNodeExcludePatterns;
}

bool CoreConfig::isCheckForUpdatesOnStartEnabled() const { return m_checkForUpdatesOnStartEnabled; }

void CoreConfig::setCheckForUpdatesOnStartEnabled(bool p_enabled) {
  updateConfig(m_checkForUpdatesOnStartEnabled, p_enabled, this);
}

bool CoreConfig::isToolTipsEnabled() const { return m_toolTipsEnabled; }

void CoreConfig::setToolTipsEnabled(bool p_enabled) {
  updateConfig(m_toolTipsEnabled, p_enabled, this);
}

bool CoreConfig::isConfirmExternalLinksEnabled() const { return m_confirmExternalLinks; }

void CoreConfig::setConfirmExternalLinksEnabled(bool p_enabled) {
  updateConfig(m_confirmExternalLinks, p_enabled, this);
}

bool CoreConfig::isRecycleBinAutoCleanupEnabled() const { return m_recycleBinAutoCleanupEnabled; }

void CoreConfig::setRecycleBinAutoCleanupEnabled(bool p_enabled, qint64 p_nowUtcMs) {
  if (p_enabled) {
    if (m_recycleBinAutoCleanupEnabled) {
      return;
    }
    setRecycleBinCleanupEnabledSinceUtc(qMax<qint64>(1, p_nowUtcMs));
    updateConfig(m_recycleBinAutoCleanupEnabled, true, this);
    return;
  }

  updateConfig(m_recycleBinAutoCleanupEnabled, false, this);
  setRecycleBinCleanupEnabledSinceUtc(0);
}

int CoreConfig::getRecycleBinRetentionDays() const { return m_recycleBinRetentionDays; }

void CoreConfig::setRecycleBinRetentionDays(int p_days) {
  updateConfig(m_recycleBinRetentionDays,
               qBound(c_minRecycleBinRetentionDays, p_days, c_maxRecycleBinRetentionDays), this);
}

qint64 CoreConfig::getRecycleBinCleanupEnabledSinceUtc() const {
  return m_recycleBinCleanupEnabledSinceUtc;
}

void CoreConfig::setRecycleBinCleanupEnabledSinceUtc(qint64 p_utcMs) {
  updateConfig(m_recycleBinCleanupEnabledSinceUtc, qMax<qint64>(0, p_utcMs), this);
}

QString CoreConfig::normalizeUpdateSource(const QString &p_source) {
  // Gitee is the default: only an EXPLICIT "github" selects GitHub, so empty,
  // absent and unrecognized values all resolve to Gitee.
  //
  // NOTE: toJson() ALWAYS writes updateSource, so an existing installation
  // keeps whatever it already had (in practice "github"). Only fresh installs
  // and hand-cleared configs get the new default; no migration is performed.
  const QString lowered = p_source.trimmed().toLower();
  if (lowered == QStringLiteral("github")) {
    return QStringLiteral("github");
  }
  return QStringLiteral("gitee");
}

QString CoreConfig::normalizeAppName(const QString &p_name) {
  const QString name = p_name.trimmed();
  return name.isEmpty() ? QStringLiteral("VNote") : name;
}

const QString &CoreConfig::getUpdateSource() const { return m_updateSource; }

void CoreConfig::setUpdateSource(const QString &p_source) {
  updateConfig(m_updateSource, normalizeUpdateSource(p_source), this);
}

const QString &CoreConfig::getSkippedUpdateVersion() const { return m_skippedUpdateVersion; }

void CoreConfig::setSkippedUpdateVersion(const QString &p_version) {
  updateConfig(m_skippedUpdateVersion, p_version, this);
}

int CoreConfig::getHistoryMaxCount() const { return m_historyMaxCount; }

int CoreConfig::getSearchMaxResults() const { return m_searchMaxResults; }

void CoreConfig::setSearchMaxResults(int p_count) {
  int clamped = qBound(c_minSearchMaxResults, p_count, c_maxSearchMaxResults);
  updateConfig(m_searchMaxResults, clamped, this);
}

const QString &CoreConfig::getShortcutLeaderKey() const {
  static const QString c_empty;
  return m_shortcutLeaderKeyFiltered ? c_empty : m_shortcutLeaderKey;
}

LineEndingPolicy CoreConfig::getLineEndingPolicy() const { return m_lineEnding; }

void CoreConfig::setLineEndingPolicy(LineEndingPolicy p_ending) {
  updateConfig(m_lineEnding, p_ending, this);
}

void CoreConfig::loadUnitedEntry(const QJsonObject &p_jobj) {
  const auto unitedObj = p_jobj.value(QStringLiteral("unitedEntry")).toObject();
  m_unitedEntryAlias = unitedObj.value(QStringLiteral("alias")).toArray();
}

QJsonObject CoreConfig::saveUnitedEntry() const {
  QJsonObject unitedObj;
  unitedObj[QStringLiteral("alias")] = m_unitedEntryAlias;
  return unitedObj;
}

void CoreConfig::loadRemoteThemes(const QJsonObject &p_jobj) {
  m_remoteThemes.clear();
  const auto arr = p_jobj.value(QStringLiteral("remoteThemes")).toArray();
  for (const auto &val : arr) {
    if (!val.isObject()) {
      continue;
    }
    const auto obj = val.toObject();
    const QString repo = obj.value(QStringLiteral("repo")).toString().trimmed();
    if (repo.isEmpty()) {
      continue;
    }
    RemoteTheme entry;
    entry.m_source = normalizeUpdateSource(obj.value(QStringLiteral("source")).toString());
    entry.m_repo = repo;
    const auto themesArr = obj.value(QStringLiteral("themes")).toArray();
    for (const auto &themeVal : themesArr) {
      const QString themeName = themeVal.toString().trimmed();
      if (!themeName.isEmpty() && !entry.m_themes.contains(themeName, Qt::CaseInsensitive)) {
        entry.m_themes.append(themeName);
      }
    }

    bool duplicate = false;
    for (auto &existing : m_remoteThemes) {
      if (existing.m_source.compare(entry.m_source, Qt::CaseInsensitive) == 0 &&
          existing.m_repo.compare(entry.m_repo, Qt::CaseInsensitive) == 0) {
        existing = entry;
        duplicate = true;
        break;
      }
    }
    if (!duplicate) {
      m_remoteThemes.append(entry);
    }
  }
}

QJsonArray CoreConfig::saveRemoteThemes() const {
  QJsonArray arr;
  for (const auto &entry : m_remoteThemes) {
    QJsonObject obj;
    obj[QStringLiteral("source")] = normalizeUpdateSource(entry.m_source);
    obj[QStringLiteral("repo")] = entry.m_repo;
    QJsonArray themesArr;
    for (const auto &themeName : entry.m_themes) {
      themesArr.append(themeName);
    }
    obj[QStringLiteral("themes")] = themesArr;
    arr.append(obj);
  }
  return arr;
}

const QJsonArray &CoreConfig::getUnitedEntryAlias() const { return m_unitedEntryAlias; }

void CoreConfig::setUnitedEntryAlias(const QJsonArray &p_alias) {
  updateConfig(m_unitedEntryAlias, p_alias, this);
}

ViewWindowMode CoreConfig::getDefaultOpenMode() const { return m_defaultOpenMode; }

void CoreConfig::setDefaultOpenMode(ViewWindowMode p_mode) {
  updateConfig(m_defaultOpenMode, p_mode, this);
}

bool CoreConfig::getAlwaysOpenNotesInNewTabs() const { return m_alwaysOpenNotesInNewTabs; }

void CoreConfig::setAlwaysOpenNotesInNewTabs(bool p_enabled) {
  updateConfig(m_alwaysOpenNotesInNewTabs, p_enabled, this);
}

ViewWindowMode CoreConfig::stringToViewWindowMode(const QString &p_mode) {
  if (p_mode == "edit") {
    return ViewWindowMode::Edit;
  }

  return ViewWindowMode::Read;
}

QString CoreConfig::viewWindowModeToString(ViewWindowMode p_mode) {
  switch (p_mode) {
  case ViewWindowMode::Edit:
    return "edit";

  default:
    return "read";
  }
}

void CoreConfig::initDefaults() {
  m_shortcutLeaderKey = QStringLiteral("Ctrl+G");
  m_externalNodeExcludePatterns = QStringList{QStringLiteral(".gitignore"), QStringLiteral(".git")};

  m_unitedEntryAlias = defaultUnitedEntryAliases();
}

const QJsonArray &CoreConfig::defaultUnitedEntryAliases() {
  // Config defaults are constructed before translators load. Translate at display time.
  static const QJsonArray c_aliases = []() {
    auto makeAlias = [](const QString &p_name, const QString &p_desc, const QString &p_value,
                        bool p_listAll = false) {
      QJsonObject obj;
      obj[QStringLiteral("name")] = p_name;
      obj[QStringLiteral("description")] = p_desc;
      obj[QStringLiteral("value")] = p_value;
      obj[QStringLiteral("list_all")] = p_listAll;
      return obj;
    };
    QJsonArray aliases;
    aliases.append(
        makeAlias(QStringLiteral("n"),
                  QStringLiteral(QT_TRANSLATE_NOOP("vnotex::UnitedEntryAlias",
                                                   "Search for files by name in current notebook")),
                  QStringLiteral("find --scope notebook --object name")));
    aliases.append(
        makeAlias(QStringLiteral("N"),
                  QStringLiteral(QT_TRANSLATE_NOOP("vnotex::UnitedEntryAlias",
                                                   "Search for files by name in all notebooks")),
                  QStringLiteral("find --scope all_notebook --object name")));
    aliases.append(makeAlias(
        QStringLiteral("g"),
        QStringLiteral(QT_TRANSLATE_NOOP("vnotex::UnitedEntryAlias",
                                         "Search for files by content in current notebook")),
        QStringLiteral("find --scope notebook --object content")));
    aliases.append(
        makeAlias(QStringLiteral("G"),
                  QStringLiteral(QT_TRANSLATE_NOOP("vnotex::UnitedEntryAlias",
                                                   "Search for files by content in all notebooks")),
                  QStringLiteral("find --scope all_notebook --object content")));
    aliases.append(
        makeAlias(QStringLiteral("b"),
                  QStringLiteral(QT_TRANSLATE_NOOP("vnotex::UnitedEntryAlias",
                                                   "Search for files by content in open buffers")),
                  QStringLiteral("find --scope buffer --object content")));
    aliases.append(
        makeAlias(QStringLiteral("f"),
                  QStringLiteral(QT_TRANSLATE_NOOP("vnotex::UnitedEntryAlias",
                                                   "Search for files by name in current folder")),
                  QStringLiteral("find --scope folder --object name"), true));
    aliases.append(
        makeAlias(QStringLiteral("t"),
                  QStringLiteral(QT_TRANSLATE_NOOP("vnotex::UnitedEntryAlias",
                                                   "Search for files by tag in current notebook")),
                  QStringLiteral("find --scope notebook --object tag")));
    aliases.append(
        makeAlias(QStringLiteral("T"),
                  QStringLiteral(QT_TRANSLATE_NOOP("vnotex::UnitedEntryAlias",
                                                   "Search for files by tag in all notebooks")),
                  QStringLiteral("find --scope all_notebook --object tag")));
    return aliases;
  }();
  return c_aliases;
}
