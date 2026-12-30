#ifndef SESSIONCONFIG_H
#define SESSIONCONFIG_H

#include "httpapiconfig.h"
#include "iconfig.h"

#include <QSize>
#include <QString>
#include <QVector>

#include <export/exportdata.h>
#include <search/searchdata.h>

namespace vnotex {
class IConfigMgr;

enum class QuickAccessOpenMode { Default, Read, Edit };

class SessionConfig : public IConfig {
public:
  struct MainWindowStateGeometry {
    bool operator==(const MainWindowStateGeometry &p_other) const {
      return m_mainState == p_other.m_mainState && m_mainGeometry == p_other.m_mainGeometry &&
             m_visibleDocksBeforeExpand == p_other.m_visibleDocksBeforeExpand &&
             m_commentDockSize == p_other.m_commentDockSize &&
             m_toolsDockSize == p_other.m_toolsDockSize;
    }

    QByteArray m_mainState;

    QByteArray m_mainGeometry;

    QStringList m_visibleDocksBeforeExpand;

    QSize m_commentDockSize;

    QSize m_toolsDockSize;
  };

  struct TodoEditorLayout {
    bool operator==(const TodoEditorLayout &p_other) const {
      return m_listsWidth == p_other.m_listsWidth && m_detailsWidth == p_other.m_detailsWidth;
    }

    int m_listsWidth = 260;
    int m_detailsWidth = 320;
  };

  struct QuickNoteScheme {
    bool operator==(const QuickNoteScheme &p_other) const;

    void fromJson(const QJsonObject &p_jobj);

    QJsonObject toJson() const;

    QString m_name;

    // Where to create the quick note.
    QString m_folderPath;

    // Name of the quick note. Snippet is supported.
    QString m_noteName;

    QString m_template;

    bool m_detachedView = false;
  };

  struct QuickAccessItem {
    bool operator==(const QuickAccessItem &p_other) const;

    void fromJson(const QJsonObject &p_jobj);

    QJsonObject toJson() const;

    QString m_path;

    QuickAccessOpenMode m_openMode = QuickAccessOpenMode::Default;

    QString m_uuid;
  };

  enum OpenGL { None, Desktop, Angle, Software };

  struct ExternalProgram {
    void fromJson(const QJsonObject &p_jobj);

    QJsonObject toJson() const;

    QStringList fetchCommandArgs(const QString &p_file, int p_line = 1, int p_column = 1) const;

    QString m_name;

    // %1: file path, %2: 1-based line number, %3: 1-based UTF-16 column offset in the line.
    QString m_command;
    QString m_shortcut;

    // File suffixes this program handles (without leading dots, lowercase).
    QStringList m_suffixes;

    // Returns true if this program handles files with the given suffix (case-insensitive).
    bool matchesSuffix(const QString &p_suffix) const;

    bool operator==(const ExternalProgram &p_other) const {
      return m_name == p_other.m_name && m_command == p_other.m_command &&
             m_shortcut == p_other.m_shortcut && m_suffixes == p_other.m_suffixes;
    }

    bool operator!=(const ExternalProgram &p_other) const { return !(*this == p_other); }

    static const QString c_systemProgramName;
    bool isSystemProgram() const;
  };

  explicit SessionConfig(IConfigMgr *p_mgr);

  ~SessionConfig();

  void fromJson(const QJsonObject &p_jobj) Q_DECL_OVERRIDE;

  HttpApiConfig &getHttpApiConfig();
  const HttpApiConfig &getHttpApiConfig() const;

  const QString &getNewNotebookDefaultRootFolderPath() const;
  void setNewNotebookDefaultRootFolderPath(const QString &p_path);

  const QString &getExternalMediaDefaultPath() const;
  void setExternalMediaDefaultPath(const QString &p_path);

  void update() Q_DECL_OVERRIDE;

  QJsonObject toJson() const Q_DECL_OVERRIDE;

  // Called on a version change after loading; persists any migrated session values.
  void doVersionSpecificOverride(const QString &p_previousVersion);

  SessionConfig::MainWindowStateGeometry getMainWindowStateGeometry() const;
  void setMainWindowStateGeometry(const SessionConfig::MainWindowStateGeometry &p_state);

  const TodoEditorLayout &getTodoEditorLayout() const;
  void setTodoEditorLayout(const TodoEditorLayout &p_layout);

  OpenGL getOpenGL() const;
  void setOpenGL(OpenGL p_option);

  bool getSystemTitleBarEnabled() const;
  void setSystemTitleBarEnabled(bool p_enabled);

  static QString openGLToString(OpenGL p_option);
  static OpenGL stringToOpenGL(const QString &p_str);

  static QString openModeToString(QuickAccessOpenMode p_mode);
  static QuickAccessOpenMode stringToOpenMode(const QString &p_str);

  int getMinimizeToSystemTray() const;
  void setMinimizeToSystemTray(bool p_enabled);

  bool getStartOnSystemStartup() const;
  void setStartOnSystemStartup(bool p_enabled);

  bool getHasConfirmedMarkdownEditorConcealment() const;
  void setHasConfirmedMarkdownEditorConcealment(bool p_confirmed);

  qreal getMarkdownZoomFactorInReadMode() const;
  void setMarkdownZoomFactorInReadMode(qreal p_factor);

  qreal getAsciiDocZoomFactor() const;
  void setAsciiDocZoomFactor(qreal p_factor);

  int getTextEditorZoomDelta() const;
  void setTextEditorZoomDelta(int p_delta);

  int getRichTextEditorZoomDelta() const;
  void setRichTextEditorZoomDelta(int p_delta);

  qreal getMindMapZoomFactor() const;
  void setMindMapZoomFactor(qreal p_factor);

  qreal getTypstZoomFactor() const;
  void setTypstZoomFactor(qreal p_factor);

  const ExportOption &getExportOption() const;
  void setExportOption(const ExportOption &p_option);

  const QVector<ExportCustomOption> &getCustomExportOptions() const;
  void setCustomExportOptions(const QVector<ExportCustomOption> &p_options);

  const SearchOption &getSearchOption() const;
  void setSearchOption(const SearchOption &p_option);

  QByteArray getViewAreaSessionAndClear();
  void setViewAreaSession(const QByteArray &p_bytes);

  // Get the view area layout (new architecture, JSON-based).
  QJsonObject getViewAreaLayout() const;
  void setViewAreaLayout(const QJsonObject &p_layout);

  QByteArray getNotebookExplorerSession() const;
  void setNotebookExplorerSession(const QByteArray &p_bytes);

  QByteArray getTagExplorerSession() const;
  void setTagExplorerSession(const QByteArray &p_bytes);

  const QVector<QuickAccessItem> &getQuickAccessItems() const;
  void setQuickAccessItems(const QVector<QuickAccessItem> &p_items);

  QStringList getQuickAccessFiles() const;
  void setQuickAccessFiles(const QStringList &p_files);
  void removeQuickAccessFile(const QString &p_file);

  const QVector<ExternalProgram> &getExternalPrograms() const;
  const ExternalProgram *findExternalProgram(const QString &p_name) const;
  void setExternalPrograms(const QVector<ExternalProgram> &p_programs);
  const ExternalProgram *findExternalProgramBySuffix(const QString &p_suffix) const;

  const QVector<QuickNoteScheme> &getQuickNoteSchemes() const;
  void setQuickNoteSchemes(const QVector<QuickNoteScheme> &p_schemes);

  const QString &getCurrentNotebook() const;
  void setCurrentNotebook(const QString &p_guid);

  const QString &getTodoStickerFilePath() const;
  void setTodoStickerFilePath(const QString &p_path);

  const QString &getMomoStickerFilePath() const;
  void setMomoStickerFilePath(const QString &p_path);

  const QString &getLastToolTipDate() const;
  void setLastToolTipDate(const QString &p_date);

  int getNextToolTipIndex() const;
  void setNextToolTipIndex(int p_index);

  // Epoch milliseconds (UTC) of the last update check that was *started*.
  // 0 means "never checked". Stored as a decimal string because IConfig::readInt
  // is 32-bit and cannot hold an epoch-millisecond value.
  qint64 getLastUpdateCheckTime() const;
  void setLastUpdateCheckTime(qint64 p_msSinceEpoch);

  // True when a new update check should be started now, i.e. the last recorded
  // check is older than p_intervalMs, never happened, or is dated in the future
  // (clock moved backwards / corrupted value -> treat as stale).
  bool isUpdateCheckDue(qint64 p_nowMsSinceEpoch, qint64 p_intervalMs) const;

  // Default throttle between two automatic (startup) update checks.
  static constexpr qint64 c_updateCheckIntervalMs = 24LL * 60 * 60 * 1000;

  // Most recent calendar year for which the automatic upgrade Year in Review
  // report was successfully shown on this device. 0 means never shown.
  int getLastYearInReviewYear() const;
  void setLastYearInReviewYear(int p_year);

  const QStringList &getSearchHistory() const;
  void addSearchHistory(const QString &p_keyword);
  void setSearchHistory(const QStringList &p_history);

  const QStringList &getUnitedEntryHistory() const;
  void addUnitedEntryHistory(const QString &p_entry);
  void setUnitedEntryHistory(const QStringList &p_history);

private:
  void loadCore(const QJsonObject &p_session);

  QJsonObject saveCore() const;

  void loadEditor(const QJsonObject &p_session);

  QJsonObject saveEditor() const;

  void loadStateAndGeometry(const QJsonObject &p_session);

  QJsonObject saveStateAndGeometry() const;

  void loadExternalPrograms(const QJsonObject &p_session);

  QJsonArray saveExternalPrograms() const;

  void loadQuickNoteSchemes(const QJsonObject &p_session);

  QJsonArray saveQuickNoteSchemes() const;

  void loadQuickAccessItems(const QJsonObject &p_session);

  QJsonArray saveQuickAccessItems() const;

  void loadExportOption(const QJsonObject &p_session);

  QJsonObject saveExportOption() const;

  HttpApiConfig m_httpApiConfig;

  QString m_newNotebookDefaultRootFolderPath;

  MainWindowStateGeometry m_mainWindowStateGeometry;

  TodoEditorLayout m_todoEditorLayout;

  OpenGL m_openGL = OpenGL::None;

  // Whether use system's title bar or not.
  bool m_systemTitleBarEnabled = false;

  // Whether to minimize to tray.
  // -1 for prompting for user;
  // 0 for disabling minimizing to system tray;
  // 1 for enabling minimizing to system tray.
  int m_minimizeToSystemTray = -1;

  // Whether to launch VNote on system startup (effected on Windows only).
  bool m_startOnSystemStartup = false;

  bool m_hasConfirmedMarkdownEditorConcealment = false;

  qreal m_markdownZoomFactorInReadMode = 1.0;
  qreal m_asciiDocZoomFactor = 1.0;

  int m_textEditorZoomDelta = 0;
  int m_richTextEditorZoomDelta = 0;

  // Zero selects Fit Page, -1 selects Fit Width; positive values are manual factors.
  qreal m_mindMapZoomFactor = 1.0;
  qreal m_typstZoomFactor = 1.0;

  ExportOption m_exportOption;

  QVector<ExportCustomOption> m_customExportOptions;

  SearchOption m_searchOption;

  QByteArray m_viewAreaSession;

  // New architecture: JSON-based view area layout (splitter tree + workspace mapping).
  QJsonObject m_viewAreaLayout;

  QByteArray m_notebookExplorerSession;

  QByteArray m_tagExplorerSession;

  QVector<QuickAccessItem> m_quickAccessItems;

  QVector<ExternalProgram> m_externalPrograms;

  // Default folder path to open for external media like images and files.
  QString m_externalMediaDefaultPath;

  QVector<QuickNoteScheme> m_quickNoteSchemes;

  // GUID of the currently active notebook.
  QString m_currentNotebook;

  QString m_todoStickerFilePath;

  QString m_momoStickerFilePath;

  // Local daily-tip progress. Permanent opt-out lives in CoreConfig.
  QString m_lastToolTipDate;

  int m_nextToolTipIndex = 0;

  // Epoch ms (UTC) of the last started update check. 0 == never.
  qint64 m_lastUpdateCheckTime = 0;

  // Last calendar year whose automatic upgrade Year in Review report was shown.
  int m_lastYearInReviewYear = 0;

  // Keyword search history (most recent first, capped at 20).
  QStringList m_searchHistory;

  // United entry command history (most recent first, capped at 20).
  QStringList m_unitedEntryHistory;
};
} // namespace vnotex

#endif // SESSIONCONFIG_H
