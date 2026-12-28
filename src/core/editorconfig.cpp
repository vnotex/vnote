#include "editorconfig.h"

#include <QDebug>
#include <QMetaEnum>

#include "mindmapeditorconfig.h"
#include "pdfviewerconfig.h"
#include "richtexteditorconfig.h"
#include "texteditorconfig.h"
#include "todoeditorconfig.h"

#include <utils/sectionnumberutils.h>
#include <vtextedit/viconfig.h>

using namespace vnotex;

#define READINT(key) readInt(p_jobj, (key))
#define READSTR(key) readString(p_jobj, (key))
#define READBOOL(key) readBool(p_jobj, (key))

bool EditorConfig::ImageHostItem::operator==(const ImageHostItem &p_other) const {
  return m_type == p_other.m_type && m_name == p_other.m_name && m_config == p_other.m_config;
}

void EditorConfig::ImageHostItem::fromJson(const QJsonObject &p_jobj) {
  auto typeVal = p_jobj[QStringLiteral("type")];
  if (typeVal.isDouble()) {
    // Legacy migration: integer type ID -> string type ID.
    int intType = typeVal.toInt();
    switch (intType) {
    case 0:
      m_type = QStringLiteral("github");
      break;
    case 1:
      m_type = QStringLiteral("gitee");
      break;
    default:
      m_type = QStringLiteral("unknown");
      break;
    }
  } else {
    m_type = typeVal.toString();
  }
  m_name = p_jobj[QStringLiteral("name")].toString();
  m_config = p_jobj[QStringLiteral("config")].toObject();
}

QJsonObject EditorConfig::ImageHostItem::toJson() const {
  QJsonObject obj;
  obj[QStringLiteral("type")] = m_type;
  obj[QStringLiteral("name")] = m_name;
  obj[QStringLiteral("config")] = m_config;
  return obj;
}

EditorConfig::EditorConfig(IConfigMgr *p_mgr, IConfig *p_topConfig)
    : IConfig(p_mgr, p_topConfig),
      m_textEditorConfig(new TextEditorConfig(p_mgr, p_topConfig, *this)),
      m_markdownEditorConfig(new MarkdownEditorConfig(p_mgr, p_topConfig, m_textEditorConfig)),
      m_richTextEditorConfig(new RichTextEditorConfig(p_mgr, p_topConfig)),
      m_mindMapEditorConfig(new MindMapEditorConfig(p_mgr, p_topConfig)),
      m_pdfViewerConfig(new PdfViewerConfig(p_mgr, p_topConfig)),
      m_todoEditorConfig(new TodoEditorConfig(p_mgr, p_topConfig)) {
  m_sectionName = QStringLiteral("editor");
  initDefaults();
}

EditorConfig::~EditorConfig() {}

void EditorConfig::fromJson(const QJsonObject &p_jobj) {
  loadCore(p_jobj.value(QStringLiteral("core")).toObject());

  loadImageHost(p_jobj.value(QStringLiteral("imageHost")).toObject());

  m_viConfig = QSharedPointer<vte::ViConfig>::create();
  m_viConfig->fromJson(p_jobj.value(QStringLiteral("vi")).toObject());

  m_textEditorConfig->fromJson(p_jobj.value(m_textEditorConfig->getSectionName()).toObject());
  m_markdownEditorConfig->fromJson(
      p_jobj.value(m_markdownEditorConfig->getSectionName()).toObject());
  const auto asciiDoc = p_jobj.value(QStringLiteral("asciidoc_editor")).toObject();
  m_asciiDocLivePreviewEnabled = asciiDoc.value(QStringLiteral("livePreviewEnabled")).toBool(false);
  m_asciiDocInplacePreviewEnabled =
      asciiDoc.value(QStringLiteral("inplacePreviewEnabled")).toBool(true);
  m_asciiDocConcealmentMode = MarkdownEditorConfig::stringToConcealmentMode(
      asciiDoc.value(QStringLiteral("concealmentMode")).toString(),
      MarkdownEditorConfig::ConcealmentMode::None);
  const auto typst = p_jobj.value(QStringLiteral("typst_editor")).toObject();
  m_typstLivePreviewEnabled = typst.value(QStringLiteral("livePreviewEnabled")).toBool(true);
  m_typstInplacePreviewEnabled = typst.value(QStringLiteral("inplacePreviewEnabled")).toBool(true);
  m_richTextEditorConfig->fromJson(
      p_jobj.value(m_richTextEditorConfig->getSectionName()).toObject());
  m_mindMapEditorConfig->fromJson(p_jobj.value(m_mindMapEditorConfig->getSectionName()).toObject());
  m_pdfViewerConfig->fromJson(p_jobj.value(m_pdfViewerConfig->getSectionName()).toObject());
  m_todoEditorConfig->fromJson(p_jobj.value(m_todoEditorConfig->getSectionName()).toObject());
}

void EditorConfig::loadCore(const QJsonObject &p_jobj) {
  {
    m_toolBarIconSize = READINT(QStringLiteral("toolbarIconSize"));
    if (m_toolBarIconSize <= 0) {
      m_toolBarIconSize = 14;
    }
  }

  {
    auto autoSavePolicy = READSTR(QStringLiteral("autoSavePolicy"));
    m_autoSavePolicy = stringToAutoSavePolicy(autoSavePolicy);
  }

  m_inputMode = stringToInputMode(READSTR(QStringLiteral("inputMode")));

  m_defaultImageFormat = normalizeDefaultImageFormat(READSTR(QStringLiteral("defaultImageFormat")));

  m_backupFileDirectory = READSTR(QStringLiteral("backupFileDirectory"));

  m_backupFileExtension = READSTR(QStringLiteral("backupFileExtension"));

  loadShortcuts(p_jobj.value(QStringLiteral("shortcuts")).toObject());

  m_spellCheckAutoDetectLanguageEnabled = READBOOL(QStringLiteral("spellCheckAutoDetectLanguage"));
  m_spellCheckDefaultDictionary = READSTR(QStringLiteral("spellCheckDefaultDictionary"));
  if (m_spellCheckDefaultDictionary.isEmpty()) {
    m_spellCheckDefaultDictionary = QStringLiteral("en_US");
  }

  {
    auto lineEnding = READSTR(QStringLiteral("lineEnding"));
    m_lineEnding = stringToLineEndingPolicy(lineEnding);
  }

  m_sectionNumberPattern =
      SectionNumberUtils::normalizePattern(READSTR(QStringLiteral("sectionNumberPattern")));
  m_detectHeading1ForSectionNumber = READBOOL(QStringLiteral("detectHeading1ForSectionNumber"));
  m_linkPreviewEnabled = p_jobj.value(QStringLiteral("linkPreviewEnabled")).toBool(true);
}

QJsonObject EditorConfig::saveCore() const {
  QJsonObject obj;
  obj[QStringLiteral("toolbarIconSize")] = m_toolBarIconSize;
  obj[QStringLiteral("autoSavePolicy")] = autoSavePolicyToString(m_autoSavePolicy);
  obj[QStringLiteral("inputMode")] = inputModeToString(m_inputMode);
  obj[QStringLiteral("defaultImageFormat")] = m_defaultImageFormat;
  obj[QStringLiteral("backupFileDirectory")] = m_backupFileDirectory;
  obj[QStringLiteral("backupFileExtension")] = m_backupFileExtension;
  obj[QStringLiteral("shortcuts")] = saveShortcuts();
  obj[QStringLiteral("spellCheckAutoDetectLanguage")] = m_spellCheckAutoDetectLanguageEnabled;
  obj[QStringLiteral("spellCheckDefaultDictionary")] = m_spellCheckDefaultDictionary;
  obj[QStringLiteral("lineEnding")] = lineEndingPolicyToString(m_lineEnding);
  obj[QStringLiteral("sectionNumberPattern")] = m_sectionNumberPattern;
  obj[QStringLiteral("detectHeading1ForSectionNumber")] = m_detectHeading1ForSectionNumber;
  obj[QStringLiteral("linkPreviewEnabled")] = m_linkPreviewEnabled;
  return obj;
}

void EditorConfig::loadShortcuts(const QJsonObject &p_jobj) {
  static const auto indexOfShortcutEnum =
      EditorConfig::staticMetaObject.indexOfEnumerator("Shortcut");
  Q_ASSERT(indexOfShortcutEnum >= 0);
  const auto metaEnum = EditorConfig::staticMetaObject.enumerator(indexOfShortcutEnum);
  // Skip the Max flag.
  for (int i = 0; i < metaEnum.keyCount() - 1; ++i) {
    m_shortcuts[i] = readString(p_jobj, metaEnum.key(i));
  }
  m_effectiveShortcuts = m_shortcuts;
}

QJsonObject EditorConfig::saveShortcuts() const {
  QJsonObject obj;
  static const auto indexOfShortcutEnum =
      EditorConfig::staticMetaObject.indexOfEnumerator("Shortcut");
  Q_ASSERT(indexOfShortcutEnum >= 0);
  const auto metaEnum = EditorConfig::staticMetaObject.enumerator(indexOfShortcutEnum);
  // Skip the Max flag.
  for (int i = 0; i < metaEnum.keyCount() - 1; ++i) {
    obj[metaEnum.key(i)] = m_shortcuts[i];
  }
  return obj;
}

QJsonObject EditorConfig::toJson() const {
  QJsonObject obj;
  obj[m_textEditorConfig->getSectionName()] = m_textEditorConfig->toJson();
  obj[m_markdownEditorConfig->getSectionName()] = m_markdownEditorConfig->toJson();
  obj[QStringLiteral("asciidoc_editor")] =
      QJsonObject{{QStringLiteral("livePreviewEnabled"), m_asciiDocLivePreviewEnabled},
                  {QStringLiteral("inplacePreviewEnabled"), m_asciiDocInplacePreviewEnabled},
                  {QStringLiteral("concealmentMode"),
                   MarkdownEditorConfig::concealmentModeToString(m_asciiDocConcealmentMode)}};
  obj[QStringLiteral("typst_editor")] =
      QJsonObject{{QStringLiteral("livePreviewEnabled"), m_typstLivePreviewEnabled},
                  {QStringLiteral("inplacePreviewEnabled"), m_typstInplacePreviewEnabled}};
  obj[m_richTextEditorConfig->getSectionName()] = m_richTextEditorConfig->toJson();
  obj[m_mindMapEditorConfig->getSectionName()] = m_mindMapEditorConfig->toJson();
  obj[m_pdfViewerConfig->getSectionName()] = m_pdfViewerConfig->toJson();
  obj[m_todoEditorConfig->getSectionName()] = m_todoEditorConfig->toJson();
  obj[QStringLiteral("core")] = saveCore();
  obj[QStringLiteral("imageHost")] = saveImageHost();

  // In UT, it may be nullptr.
  if (m_viConfig) {
    obj[QStringLiteral("vi")] = m_viConfig->toJson();
  }
  return obj;
}

TextEditorConfig &EditorConfig::getTextEditorConfig() { return *m_textEditorConfig; }

const TextEditorConfig &EditorConfig::getTextEditorConfig() const { return *m_textEditorConfig; }

MarkdownEditorConfig &EditorConfig::getMarkdownEditorConfig() { return *m_markdownEditorConfig; }

const MarkdownEditorConfig &EditorConfig::getMarkdownEditorConfig() const {
  return *m_markdownEditorConfig;
}

bool EditorConfig::getAsciiDocLivePreviewEnabled() const { return m_asciiDocLivePreviewEnabled; }

void EditorConfig::setAsciiDocLivePreviewEnabled(bool p_enabled) {
  updateConfig(m_asciiDocLivePreviewEnabled, p_enabled, this);
}

bool EditorConfig::getAsciiDocInplacePreviewEnabled() const {
  return m_asciiDocInplacePreviewEnabled;
}

void EditorConfig::setAsciiDocInplacePreviewEnabled(bool p_enabled) {
  updateConfig(m_asciiDocInplacePreviewEnabled, p_enabled, this);
}

MarkdownEditorConfig::ConcealmentMode EditorConfig::getAsciiDocConcealmentMode() const {
  return m_asciiDocConcealmentMode;
}

void EditorConfig::setAsciiDocConcealmentMode(MarkdownEditorConfig::ConcealmentMode p_mode) {
  updateConfig(m_asciiDocConcealmentMode, p_mode, this);
}

bool EditorConfig::getTypstLivePreviewEnabled() const { return m_typstLivePreviewEnabled; }

void EditorConfig::setTypstLivePreviewEnabled(bool p_enabled) {
  updateConfig(m_typstLivePreviewEnabled, p_enabled, this);
}

bool EditorConfig::getTypstInplacePreviewEnabled() const { return m_typstInplacePreviewEnabled; }

void EditorConfig::setTypstInplacePreviewEnabled(bool p_enabled) {
  updateConfig(m_typstInplacePreviewEnabled, p_enabled, this);
}

RichTextEditorConfig &EditorConfig::getRichTextEditorConfig() { return *m_richTextEditorConfig; }

const RichTextEditorConfig &EditorConfig::getRichTextEditorConfig() const {
  return *m_richTextEditorConfig;
}

TodoEditorConfig &EditorConfig::getTodoEditorConfig() { return *m_todoEditorConfig; }

const TodoEditorConfig &EditorConfig::getTodoEditorConfig() const { return *m_todoEditorConfig; }

PdfViewerConfig &EditorConfig::getPdfViewerConfig() { return *m_pdfViewerConfig; }

const PdfViewerConfig &EditorConfig::getPdfViewerConfig() const { return *m_pdfViewerConfig; }

MindMapEditorConfig &EditorConfig::getMindMapEditorConfig() { return *m_mindMapEditorConfig; }

const MindMapEditorConfig &EditorConfig::getMindMapEditorConfig() const {
  return *m_mindMapEditorConfig;
}

int EditorConfig::getToolBarIconSize() const { return m_toolBarIconSize; }

void EditorConfig::setToolBarIconSize(int p_size) {
  Q_ASSERT(p_size > 0);
  updateConfig(m_toolBarIconSize, p_size, this);
}

const QString &EditorConfig::getShortcut(Shortcut p_shortcut) const {
  Q_ASSERT(p_shortcut < Shortcut::MaxShortcut);
  return m_effectiveShortcuts.at(p_shortcut);
}

const QStringList &EditorConfig::getConfiguredShortcuts() const { return m_shortcuts; }

void EditorConfig::setConfiguredShortcuts(const QStringList &p_shortcuts) {
  if (p_shortcuts.size() == MaxShortcut) {
    updateConfig(m_shortcuts, p_shortcuts, this);
  }
}

const QStringList &EditorConfig::defaultShortcuts() {
  static const auto c_defaults = []() {
    QStringList shortcuts(MaxShortcut);
    shortcuts[Shortcut::Save] = QStringLiteral("Ctrl+S");
    shortcuts[Shortcut::EditRead] = QStringLiteral("Ctrl+T");
    shortcuts[Shortcut::Discard] = QStringLiteral("Ctrl+G, Q");
    shortcuts[Shortcut::TypeHeading1] = QStringLiteral("Ctrl+1");
    shortcuts[Shortcut::TypeHeading2] = QStringLiteral("Ctrl+2");
    shortcuts[Shortcut::TypeHeading3] = QStringLiteral("Ctrl+3");
    shortcuts[Shortcut::TypeHeading4] = QStringLiteral("Ctrl+4");
    shortcuts[Shortcut::TypeHeading5] = QStringLiteral("Ctrl+5");
    shortcuts[Shortcut::TypeHeading6] = QStringLiteral("Ctrl+6");
    shortcuts[Shortcut::TypeHeadingNone] = QStringLiteral("Ctrl+7");
    shortcuts[Shortcut::TypeBold] = QStringLiteral("Ctrl+B");
    shortcuts[Shortcut::TypeItalic] = QStringLiteral("Ctrl+I");
    shortcuts[Shortcut::TypeUnderline] = QStringLiteral("Ctrl+U");
    shortcuts[Shortcut::TypeStrikethrough] = QStringLiteral("");
    shortcuts[Shortcut::TypeUnorderedList] = QStringLiteral("");
    shortcuts[Shortcut::TypeOrderedList] = QStringLiteral("");
    shortcuts[Shortcut::TypeTodoList] = QStringLiteral("Ctrl+8");
    shortcuts[Shortcut::TypeCheckedTodoList] = QStringLiteral("Ctrl+9");
    shortcuts[Shortcut::TypeCode] = QStringLiteral("Ctrl+;");
    shortcuts[Shortcut::TypeCodeBlock] = QStringLiteral("Ctrl+'");
    shortcuts[Shortcut::TypeMath] = QStringLiteral("Ctrl+.");
    shortcuts[Shortcut::TypeMathBlock] = QStringLiteral("Ctrl+G, .");
    shortcuts[Shortcut::TypeQuote] = QStringLiteral("");
    shortcuts[Shortcut::TypeLink] = QStringLiteral("Ctrl+,");
    shortcuts[Shortcut::TypeImage] = QStringLiteral("");
    shortcuts[Shortcut::TypeTable] = QStringLiteral("Ctrl+/");
    shortcuts[Shortcut::TypeMark] = QStringLiteral("Ctrl+G, M");
    shortcuts[Shortcut::TypeTextColor] = QStringLiteral("Ctrl+Shift+C");
    shortcuts[Shortcut::TypeBackgroundColor] = QStringLiteral("Ctrl+Shift+B");
    shortcuts[Shortcut::TypeHorizontalRule] = QStringLiteral("");
    shortcuts[Shortcut::Outline] = QStringLiteral("Ctrl+G, O");
    shortcuts[Shortcut::AltPaste] = QStringLiteral("Ctrl+Shift+V");
    shortcuts[Shortcut::FindAndReplace] = QStringLiteral("Ctrl+F");
    shortcuts[Shortcut::FindNext] = QStringLiteral("F3");
    shortcuts[Shortcut::FindPrevious] = QStringLiteral("Shift+F3");
    shortcuts[Shortcut::ApplySnippet] = QStringLiteral("Ctrl+G, I");
    shortcuts[Shortcut::Tag] = QStringLiteral("Ctrl+G, B");
    shortcuts[Shortcut::Attachment] = QStringLiteral("");
    shortcuts[Shortcut::AlternateViewMode] = QStringLiteral("Ctrl+G, V");
    shortcuts[Shortcut::WordCount] = QStringLiteral("");
    shortcuts[Shortcut::Debug] = QStringLiteral("F12");
    shortcuts[Shortcut::Print] = QStringLiteral("");
    shortcuts[Shortcut::ClearHighlights] = QStringLiteral("Ctrl+G, Space");
    shortcuts[Shortcut::ParseToMarkdownAndPaste] = QStringLiteral("Ctrl+G, Ctrl+P");
    shortcuts[Shortcut::ToggleLayoutMode] = QStringLiteral("");
    shortcuts[Shortcut::PresentationMode] = QStringLiteral("F9");
    shortcuts[Shortcut::MindMap] = QStringLiteral("Ctrl+G, F");
    shortcuts[Shortcut::LinksGraph] = QStringLiteral("");
    shortcuts[Shortcut::NavigateBack] = QStringLiteral("Alt+Left");
    shortcuts[Shortcut::NavigateForward] = QStringLiteral("Alt+Right");
    return shortcuts;
  }();
  return c_defaults;
}

QString EditorConfig::autoSavePolicyToString(AutoSavePolicy p_policy) const {
  switch (p_policy) {
  case AutoSavePolicy::None:
    return QStringLiteral("none");

  case AutoSavePolicy::AutoSave:
    return QStringLiteral("autosave");

  default:
    return QStringLiteral("backupfile");
  }
}

EditorConfig::AutoSavePolicy EditorConfig::stringToAutoSavePolicy(const QString &p_str) const {
  auto policy = p_str.toLower();
  if (policy == QStringLiteral("none")) {
    return AutoSavePolicy::None;
  } else if (policy == QStringLiteral("autosave")) {
    return AutoSavePolicy::AutoSave;
  } else {
    return AutoSavePolicy::BackupFile;
  }
}

EditorConfig::AutoSavePolicy EditorConfig::getAutoSavePolicy() const { return m_autoSavePolicy; }

void EditorConfig::setAutoSavePolicy(EditorConfig::AutoSavePolicy p_policy) {
  updateConfig(m_autoSavePolicy, p_policy, this);
}

QString EditorConfig::inputModeToString(InputMode p_mode) const {
  switch (p_mode) {
  case InputMode::ViMode:
    return QStringLiteral("vi");

  case InputMode::VscodeMode:
    return QStringLiteral("vscode");

  default:
    return QStringLiteral("normal");
  }
}

EditorConfig::InputMode EditorConfig::stringToInputMode(const QString &p_str) const {
  auto inputMode = p_str.toLower();
  if (inputMode == QStringLiteral("vi")) {
    return InputMode::ViMode;
  } else if (inputMode == QStringLiteral("vscode")) {
    return InputMode::VscodeMode;
  } else if (inputMode == QStringLiteral("normal")) {
    return InputMode::NormalMode;
  } else {
    // Unset or unrecognized value falls back to the default input mode.
    return InputMode::VscodeMode;
  }
}

EditorConfig::InputMode EditorConfig::getInputMode() const { return m_inputMode; }

void EditorConfig::setInputMode(EditorConfig::InputMode p_mode) {
  updateConfig(m_inputMode, p_mode, this);
}

QString EditorConfig::normalizeDefaultImageFormat(const QString &p_format) {
  return p_format.compare(QStringLiteral("jpeg"), Qt::CaseInsensitive) == 0 ||
                 p_format.compare(QStringLiteral("jpg"), Qt::CaseInsensitive) == 0
             ? QStringLiteral("jpeg")
             : QStringLiteral("png");
}

const QString &EditorConfig::getDefaultImageFormat() const { return m_defaultImageFormat; }

void EditorConfig::setDefaultImageFormat(const QString &p_format) {
  updateConfig(m_defaultImageFormat, normalizeDefaultImageFormat(p_format), this);
}

LineEndingPolicy EditorConfig::getLineEndingPolicy() const { return m_lineEnding; }

void EditorConfig::setLineEndingPolicy(LineEndingPolicy p_ending) {
  updateConfig(m_lineEnding, p_ending, this);
}

const QString &EditorConfig::getSectionNumberPattern() const { return m_sectionNumberPattern; }

void EditorConfig::setSectionNumberPattern(const QString &p_pattern) {
  updateConfig(m_sectionNumberPattern, SectionNumberUtils::normalizePattern(p_pattern), this);
}

bool EditorConfig::getLinkPreviewEnabled() const { return m_linkPreviewEnabled; }

void EditorConfig::setLinkPreviewEnabled(bool p_enabled) {
  updateConfig(m_linkPreviewEnabled, p_enabled, this);
}

bool EditorConfig::getDetectHeading1ForSectionNumber() const {
  return m_detectHeading1ForSectionNumber;
}

void EditorConfig::setDetectHeading1ForSectionNumber(bool p_enabled) {
  updateConfig(m_detectHeading1ForSectionNumber, p_enabled, this);
}

const QString &EditorConfig::getBackupFileDirectory() const { return m_backupFileDirectory; }

const QString &EditorConfig::getBackupFileExtension() const { return m_backupFileExtension; }

bool EditorConfig::isSpellCheckAutoDetectLanguageEnabled() const {
  return m_spellCheckAutoDetectLanguageEnabled;
}

const QString &EditorConfig::getSpellCheckDefaultDictionary() const {
  return m_spellCheckDefaultDictionary;
}

void EditorConfig::setSpellCheckDefaultDictionary(const QString &p_dict) {
  updateConfig(m_spellCheckDefaultDictionary, p_dict, this);
}

void EditorConfig::loadImageHost(const QJsonObject &p_jobj) {
  {
    auto arr = p_jobj.value(QStringLiteral("hosts")).toArray();
    m_imageHosts.resize(arr.size());
    for (int i = 0; i < arr.size(); ++i) {
      m_imageHosts[i].fromJson(arr[i].toObject());
    }
  }

  m_defaultImageHost = readString(p_jobj, QStringLiteral("defaultImageHost"));
  m_clearObsoleteImageAtImageHost = readBool(p_jobj, QStringLiteral("clearObsoleteImage"));
}

QJsonObject EditorConfig::saveImageHost() const {
  QJsonObject obj;

  {
    QJsonArray arr;
    for (const auto &item : m_imageHosts) {
      arr.append(item.toJson());
    }
    obj[QStringLiteral("hosts")] = arr;
  }

  obj[QStringLiteral("defaultImageHost")] = m_defaultImageHost;
  obj[QStringLiteral("clearObsoleteImage")] = m_clearObsoleteImageAtImageHost;

  return obj;
}

const QVector<EditorConfig::ImageHostItem> &EditorConfig::getImageHosts() const {
  return m_imageHosts;
}

void EditorConfig::setImageHosts(const QVector<ImageHostItem> &p_hosts) {
  updateConfig(m_imageHosts, p_hosts, this);
}

const QString &EditorConfig::getDefaultImageHost() const { return m_defaultImageHost; }

void EditorConfig::setDefaultImageHost(const QString &p_host) {
  updateConfig(m_defaultImageHost, p_host, this);
}

bool EditorConfig::isClearObsoleteImageAtImageHostEnabled() const {
  return m_clearObsoleteImageAtImageHost;
}

void EditorConfig::setClearObsoleteImageAtImageHostEnabled(bool p_enabled) {
  updateConfig(m_clearObsoleteImageAtImageHost, p_enabled, this);
}

const QSharedPointer<vte::ViConfig> &EditorConfig::getViConfig() const { return m_viConfig; }

void EditorConfig::initDefaults() {
  m_backupFileExtension = QStringLiteral("vswp");
  m_backupFileDirectory = QStringLiteral(".");
  m_spellCheckDefaultDictionary = QStringLiteral("en_US");
  m_viConfig = QSharedPointer<vte::ViConfig>::create();
}
