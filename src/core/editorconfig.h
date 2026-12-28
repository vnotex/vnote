#ifndef VNOTEX_EDITORCONFIG_H
#define VNOTEX_EDITORCONFIG_H

#include "iconfig.h"
#include "markdowneditorconfig.h"

#include <QObject>
#include <QScopedPointer>
#include <QSharedPointer>
#include <QStringList>
#include <QVector>

#include "global.h"

namespace vte {
class ViConfig;
}

namespace vnotex {
class TextEditorConfig;
class RichTextEditorConfig;
class MindMapEditorConfig;
class TodoEditorConfig;
class PdfViewerConfig;
class IConfigMgr;

class EditorConfig : public IConfig {
  Q_GADGET
public:
  enum Shortcut {
    Save,
    EditRead,
    Discard,
    TypeHeading1,
    TypeHeading2,
    TypeHeading3,
    TypeHeading4,
    TypeHeading5,
    TypeHeading6,
    TypeHeadingNone,
    TypeBold,
    TypeItalic,
    TypeUnderline,
    TypeStrikethrough,
    TypeUnorderedList,
    TypeOrderedList,
    TypeTodoList,
    TypeCheckedTodoList,
    TypeCode,
    TypeCodeBlock,
    TypeMath,
    TypeMathBlock,
    TypeQuote,
    TypeLink,
    TypeImage,
    TypeTable,
    TypeMark,
    TypeHorizontalRule,
    Outline,
    AltPaste,
    FindAndReplace,
    FindNext,
    FindPrevious,
    ApplySnippet,
    Tag,
    Debug,
    Print,
    ClearHighlights,
    WordCount,
    Attachment,
    AlternateViewMode,
    ParseToMarkdownAndPaste,
    ToggleLayoutMode,
    PresentationMode,
    MindMap,
    TypeTextColor,
    TypeBackgroundColor,
    LinksGraph,
    NavigateBack,
    NavigateForward,
    MaxShortcut
  };
  Q_ENUM(Shortcut)

  enum AutoSavePolicy { None, AutoSave, BackupFile };
  Q_ENUM(AutoSavePolicy)

  enum class InputMode { NormalMode, ViMode, VscodeMode };

  struct ImageHostItem {
    ImageHostItem() = default;

    bool operator==(const ImageHostItem &p_other) const;

    void fromJson(const QJsonObject &p_jobj);

    QJsonObject toJson() const;

    QString m_type;

    QString m_name;

    QJsonObject m_config;
  };

  EditorConfig(IConfigMgr *p_mgr, IConfig *p_topConfig);

  ~EditorConfig();

  TextEditorConfig &getTextEditorConfig();
  const TextEditorConfig &getTextEditorConfig() const;

  MarkdownEditorConfig &getMarkdownEditorConfig();
  const MarkdownEditorConfig &getMarkdownEditorConfig() const;

  bool getAsciiDocLivePreviewEnabled() const;
  void setAsciiDocLivePreviewEnabled(bool p_enabled);

  bool getAsciiDocInplacePreviewEnabled() const;
  void setAsciiDocInplacePreviewEnabled(bool p_enabled);

  MarkdownEditorConfig::ConcealmentMode getAsciiDocConcealmentMode() const;
  void setAsciiDocConcealmentMode(MarkdownEditorConfig::ConcealmentMode p_mode);

  bool getTypstLivePreviewEnabled() const;
  void setTypstLivePreviewEnabled(bool p_enabled);

  bool getTypstInplacePreviewEnabled() const;
  void setTypstInplacePreviewEnabled(bool p_enabled);

  RichTextEditorConfig &getRichTextEditorConfig();
  const RichTextEditorConfig &getRichTextEditorConfig() const;

  MindMapEditorConfig &getMindMapEditorConfig();
  const MindMapEditorConfig &getMindMapEditorConfig() const;

  TodoEditorConfig &getTodoEditorConfig();
  const TodoEditorConfig &getTodoEditorConfig() const;

  PdfViewerConfig &getPdfViewerConfig();
  const PdfViewerConfig &getPdfViewerConfig() const;

  void fromJson(const QJsonObject &p_jobj) Q_DECL_OVERRIDE;

  QJsonObject toJson() const Q_DECL_OVERRIDE;

  int getToolBarIconSize() const;
  void setToolBarIconSize(int p_size);

  EditorConfig::AutoSavePolicy getAutoSavePolicy() const;
  void setAutoSavePolicy(EditorConfig::AutoSavePolicy p_policy);

  EditorConfig::InputMode getInputMode() const;
  void setInputMode(EditorConfig::InputMode p_mode);

  const QString &getBackupFileDirectory() const;

  const QString &getBackupFileExtension() const;

  const QString &getShortcut(Shortcut p_shortcut) const;
  static const QStringList &defaultShortcuts();
  const QStringList &getConfiguredShortcuts() const;
  void setConfiguredShortcuts(const QStringList &p_shortcuts);

  bool isSpellCheckAutoDetectLanguageEnabled() const;

  const QString &getSpellCheckDefaultDictionary() const;
  void setSpellCheckDefaultDictionary(const QString &p_dict);

  const QVector<ImageHostItem> &getImageHosts() const;
  void setImageHosts(const QVector<ImageHostItem> &p_hosts);

  const QString &getDefaultImageFormat() const;
  void setDefaultImageFormat(const QString &p_format);

  const QString &getDefaultImageHost() const;
  void setDefaultImageHost(const QString &p_host);

  bool isClearObsoleteImageAtImageHostEnabled() const;
  void setClearObsoleteImageAtImageHostEnabled(bool p_enabled);

  const QSharedPointer<vte::ViConfig> &getViConfig() const;

  LineEndingPolicy getLineEndingPolicy() const;
  void setLineEndingPolicy(LineEndingPolicy p_ending);

  const QString &getSectionNumberPattern() const;
  void setSectionNumberPattern(const QString &p_pattern);

  bool getLinkPreviewEnabled() const;
  void setLinkPreviewEnabled(bool p_enabled);

  bool getDetectHeading1ForSectionNumber() const;
  void setDetectHeading1ForSectionNumber(bool p_enabled);

private:
  friend class MainConfig;

  void loadCore(const QJsonObject &p_jobj);

  QJsonObject saveCore() const;

  void loadShortcuts(const QJsonObject &p_jobj);

  QJsonObject saveShortcuts() const;

  QString autoSavePolicyToString(AutoSavePolicy p_policy) const;
  AutoSavePolicy stringToAutoSavePolicy(const QString &p_str) const;

  QString inputModeToString(InputMode p_mode) const;
  InputMode stringToInputMode(const QString &p_str) const;

  void loadImageHost(const QJsonObject &p_jobj);

  QJsonObject saveImageHost() const;

  static QString normalizeDefaultImageFormat(const QString &p_format);

  void initDefaults();

  // Icon size of editor tool bar.
  int m_toolBarIconSize = 16;

  QStringList m_shortcuts = defaultShortcuts();
  QStringList m_effectiveShortcuts = m_shortcuts;

  AutoSavePolicy m_autoSavePolicy = AutoSavePolicy::AutoSave;

  InputMode m_inputMode = InputMode::VscodeMode;

  // Where to put backup file, relative to the content file itself.
  QString m_backupFileDirectory;

  // Backup file extension.
  QString m_backupFileExtension;

  // Will be shared with MarkdownEditorConfig.
  QSharedPointer<TextEditorConfig> m_textEditorConfig;

  QScopedPointer<MarkdownEditorConfig> m_markdownEditorConfig;

  bool m_asciiDocLivePreviewEnabled = false;
  bool m_asciiDocInplacePreviewEnabled = true;
  MarkdownEditorConfig::ConcealmentMode m_asciiDocConcealmentMode =
      MarkdownEditorConfig::ConcealmentMode::None;

  bool m_typstLivePreviewEnabled = true;
  bool m_typstInplacePreviewEnabled = true;

  QScopedPointer<RichTextEditorConfig> m_richTextEditorConfig;

  QScopedPointer<MindMapEditorConfig> m_mindMapEditorConfig;

  QScopedPointer<PdfViewerConfig> m_pdfViewerConfig;

  QScopedPointer<TodoEditorConfig> m_todoEditorConfig;

  bool m_spellCheckAutoDetectLanguageEnabled = false;

  QString m_spellCheckDefaultDictionary;

  QVector<ImageHostItem> m_imageHosts;

  QString m_defaultImageFormat = QStringLiteral("png");

  QString m_defaultImageHost;

  bool m_clearObsoleteImageAtImageHost = false;

  QSharedPointer<vte::ViConfig> m_viConfig;

  LineEndingPolicy m_lineEnding = LineEndingPolicy::LF;

  QString m_sectionNumberPattern = QStringLiteral("1.1.");
  bool m_detectHeading1ForSectionNumber = true;

  bool m_linkPreviewEnabled = true;
};
} // namespace vnotex

#endif // EDITORCONFIG_H
