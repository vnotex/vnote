#include "markdowneditorconfig.h"

#include <QDebug>

#include "mainconfig.h"
#include "texteditorconfig.h"

using namespace vnotex;

namespace {
void migrateDocumentResources(WebResource &p_resource) {
  // Replace only shipped parser paths. Custom scripts/styles, ordering and
  // disabled resource groups continue to belong to the user.
  static const QStringList legacyScripts = {
      QStringLiteral("web/js/markdown-it/markdown-it.min.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-container.min.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-emoji.min.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-footnote.min.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-front-matter.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-imsize.min.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-sub.min.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-sup.min.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-task-lists.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-texmath.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-inject-linenumbers.js"),
      QStringLiteral("web/js/markdown-it/markdownItAnchor.umd.js"),
      QStringLiteral("web/js/markdown-it/markdownItTocDoneRight.umd.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-implicit-figure.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-mark.min.js"),
      QStringLiteral("web/js/markdownit.js"),
      QStringLiteral("web/js/markdown-it/markdown-it-xss.js"),
      QStringLiteral("web/js/markdown-it/xss.min.js")};
  for (auto &resource : p_resource.m_resources) {
    if (resource.m_name == QStringLiteral("markdown_it")) {
      resource.m_name = QStringLiteral("document");
    }
    QStringList scripts;
    for (const auto &script : resource.m_scripts) {
      if (script == QStringLiteral("web/js/markdownit.js")) {
        scripts << QStringLiteral("web/js/xss.min.js")
                << QStringLiteral("web/js/documentrenderer.js");
      } else if (script == QStringLiteral("web/js/markdown-it/xss.min.js")) {
        scripts.append(QStringLiteral("web/js/xss.min.js"));
      } else if (!legacyScripts.contains(script)) {
        scripts.append(script);
      }
    }
    resource.m_scripts = scripts;
    for (auto &style : resource.m_styles) {
      if (style == QStringLiteral("web/css/markdownit.css")) {
        style = QStringLiteral("web/css/markdowndocument.css");
      }
    }
  }
}

void migrateLazyViewerLibraries(WebResource &p_resource) {
  // Bundled runtime libraries for Flowchart, Turndown, and Mark.js are now
  // loaded on demand by their wrappers. Strip only those exact shipped paths
  // when the corresponding wrapper script is present in the same group.
  for (auto &resource : p_resource.m_resources) {
    if (resource.m_scripts.contains(QStringLiteral("web/js/flowchartjs.js"))) {
      resource.m_scripts.removeAll(QStringLiteral("web/js/flowchart.js/raphael.min.js"));
      resource.m_scripts.removeAll(QStringLiteral("web/js/flowchart.js/flowchart.min.js"));
    }
    if (resource.m_scripts.contains(QStringLiteral("web/js/turndown.js"))) {
      resource.m_scripts.removeAll(QStringLiteral("web/js/turndown/turndown.js"));
      resource.m_scripts.removeAll(QStringLiteral("web/js/turndown/turndown-plugin-gfm.js"));
    }
    if (resource.m_scripts.contains(QStringLiteral("web/js/markjs.js"))) {
      resource.m_scripts.removeAll(QStringLiteral("web/js/mark.js/mark.min.js"));
    }
  }
}
} // namespace

#define READSTR(key) readString(p_jobj, (key))
#define READBOOL(key) readBool(p_jobj, (key))
#define READINT(key) readInt(p_jobj, (key))

MarkdownEditorConfig::MarkdownEditorConfig(
    IConfigMgr *p_mgr, IConfig *p_topConfig,
    const QSharedPointer<TextEditorConfig> &p_textEditorConfig)
    : IConfig(p_mgr, p_topConfig), m_textEditorConfig(p_textEditorConfig) {
  m_sectionName = QStringLiteral("markdown_editor");
  initDefaults();
}

void MarkdownEditorConfig::fromJson(const QJsonObject &p_jobj) {
  loadViewerResource(p_jobj);
  loadExportResource(p_jobj);

  m_webPlantUml = READBOOL(QStringLiteral("webPlantUml"));

  m_plantUmlFormat = normalizePlantUmlFormat(READSTR(QStringLiteral("plantUmlFormat")));

  m_plantUmlJar = READSTR(QStringLiteral("plantUmlJar"));

  m_plantUmlCommand = READSTR(QStringLiteral("plantUmlCommand"));

  m_plantUmlWebService = READSTR(QStringLiteral("plantUmlWebService"));

  m_webGraphviz = READBOOL(QStringLiteral("webGraphviz"));

  m_graphvizExe = READSTR(QStringLiteral("graphvizExe"));

  m_mathRenderer = normalizeMathRenderer(READSTR(QStringLiteral("mathRenderer")));
  m_mathJaxScript = READSTR(QStringLiteral("mathJaxScript"));

  m_prependDotInRelativeLink = READBOOL(QStringLiteral("prependDotInRelativeLink"));
  m_confirmBeforeClearObsoleteImages = READBOOL(QStringLiteral("confirmBeforeClearObsoleteImages"));

  m_constrainImageWidthEnabled = READBOOL(QStringLiteral("constrainImageWidth"));
  m_imageAlignCenterEnabled = READBOOL(QStringLiteral("imageAlignCenter"));
  m_headingFoldingEnabled = READBOOL(QStringLiteral("headingFolding"));
  m_autoSectionNumberEnabled = READBOOL(QStringLiteral("autoSectionNumber"));
  m_autoSectionNumberInEditModeEnabled = READBOOL(QStringLiteral("autoSectionNumberInEditMode"));
  m_concealmentMode = stringToConcealmentMode(READSTR(QStringLiteral("concealmentMode")));
  m_constrainInplacePreviewWidthEnabled = READBOOL(QStringLiteral("constrainInplacePreviewWidth"));
  m_fetchImagesInParseAndPaste = READBOOL(QStringLiteral("fetchImagesInParseAndPaste"));

  m_protectFromXss = READBOOL(QStringLiteral("protectFromXss"));
  m_htmlTagEnabled = READBOOL(QStringLiteral("htmlTag"));
  m_autoBreakEnabled = READBOOL(QStringLiteral("autoBreak"));
  m_linkifyEnabled = READBOOL(QStringLiteral("linkify"));
  m_indentFirstLineEnabled = READBOOL(QStringLiteral("indentFirstLine"));
  m_codeBlockLineNumberEnabled = READBOOL(QStringLiteral("codeBlockLineNumber"));
  m_codeBlockLineWrapEnabled = READBOOL(QStringLiteral("codeBlockLineWrap"));
  m_inactiveReaderTimeoutMinutes =
      qBound(0, READINT(QStringLiteral("inactiveReaderTimeoutMinutes")), 1440);

  m_smartTableEnabled = READBOOL(QStringLiteral("smartTable"));
  m_smartTableInterval = READINT(QStringLiteral("smartTableInterval"));
  m_autoTagCompletionEnabled = READBOOL(QStringLiteral("autoTagCompletion"));
  m_autoNumberOrderedListsEnabled = READBOOL(QStringLiteral("autoNumberOrderedLists"));
  m_alignTableSourceEnabled = READBOOL(QStringLiteral("alignTableSource"));
  m_autoFoldPreviewedBlocksEnabled = READBOOL(QStringLiteral("autoFoldPreviewedBlocks"));

  m_spellCheckEnabled = READBOOL(QStringLiteral("spellCheck"));

  {
    m_inplacePreviewSources = InplacePreviewSource::NoInplacePreview;
    auto srcs = READSTR(QStringLiteral("inplacePreviewSources")).split(QLatin1Char(';'));
    for (const auto &src : srcs) {
      m_inplacePreviewSources |= stringToInplacePreviewSource(src);
    }
  }

  m_inplacePreviewEnabled = p_jobj.value(QStringLiteral("inplacePreviewEnabled")).toBool(true);

  m_editViewMode = stringToEditViewMode(READSTR(QStringLiteral("editViewMode")));

  m_richPasteByDefaultEnabled = READBOOL(QStringLiteral("richPasteByDefault"));
}

QJsonObject MarkdownEditorConfig::toJson() const {
  QJsonObject obj;
  obj[QStringLiteral("viewerResource")] = saveViewerResource();
  obj[QStringLiteral("exportResource")] = saveExportResource();
  obj[QStringLiteral("webPlantUml")] = m_webPlantUml;
  obj[QStringLiteral("plantUmlFormat")] = m_plantUmlFormat;
  obj[QStringLiteral("plantUmlJar")] = m_plantUmlJar;
  obj[QStringLiteral("plantUmlCommand")] = m_plantUmlCommand;
  obj[QStringLiteral("plantUmlWebService")] = m_plantUmlWebService;
  obj[QStringLiteral("webGraphviz")] = m_webGraphviz;
  obj[QStringLiteral("graphvizExe")] = m_graphvizExe;
  obj[QStringLiteral("mathRenderer")] = m_mathRenderer;
  obj[QStringLiteral("mathJaxScript")] = m_mathJaxScript;
  obj[QStringLiteral("prependDotInRelativeLink")] = m_prependDotInRelativeLink;
  obj[QStringLiteral("confirmBeforeClearObsoleteImages")] = m_confirmBeforeClearObsoleteImages;

  obj[QStringLiteral("constrainImageWidth")] = m_constrainImageWidthEnabled;
  obj[QStringLiteral("imageAlignCenter")] = m_imageAlignCenterEnabled;
  obj[QStringLiteral("headingFolding")] = m_headingFoldingEnabled;
  obj[QStringLiteral("autoSectionNumber")] = m_autoSectionNumberEnabled;
  obj[QStringLiteral("autoSectionNumberInEditMode")] = m_autoSectionNumberInEditModeEnabled;
  obj[QStringLiteral("concealmentMode")] = concealmentModeToString(m_concealmentMode);
  obj[QStringLiteral("constrainInplacePreviewWidth")] = m_constrainInplacePreviewWidthEnabled;
  obj[QStringLiteral("fetchImagesInParseAndPaste")] = m_fetchImagesInParseAndPaste;
  obj[QStringLiteral("protectFromXss")] = m_protectFromXss;
  obj[QStringLiteral("htmlTag")] = m_htmlTagEnabled;
  obj[QStringLiteral("autoBreak")] = m_autoBreakEnabled;
  obj[QStringLiteral("linkify")] = m_linkifyEnabled;
  obj[QStringLiteral("indentFirstLine")] = m_indentFirstLineEnabled;
  obj[QStringLiteral("codeBlockLineNumber")] = m_codeBlockLineNumberEnabled;
  obj[QStringLiteral("codeBlockLineWrap")] = m_codeBlockLineWrapEnabled;
  obj[QStringLiteral("inactiveReaderTimeoutMinutes")] = m_inactiveReaderTimeoutMinutes;
  obj[QStringLiteral("smartTable")] = m_smartTableEnabled;
  obj[QStringLiteral("smartTableInterval")] = m_smartTableInterval;
  obj[QStringLiteral("autoTagCompletion")] = m_autoTagCompletionEnabled;
  obj[QStringLiteral("autoNumberOrderedLists")] = m_autoNumberOrderedListsEnabled;
  obj[QStringLiteral("alignTableSource")] = m_alignTableSourceEnabled;
  obj[QStringLiteral("autoFoldPreviewedBlocks")] = m_autoFoldPreviewedBlocksEnabled;
  obj[QStringLiteral("spellCheck")] = m_spellCheckEnabled;

  {
    QStringList srcs;
    if (m_inplacePreviewSources & InplacePreviewSource::ImageLink) {
      srcs << inplacePreviewSourceToString(InplacePreviewSource::ImageLink);
    }
    if (m_inplacePreviewSources & InplacePreviewSource::CodeBlock) {
      srcs << inplacePreviewSourceToString(InplacePreviewSource::CodeBlock);
    }
    if (m_inplacePreviewSources & InplacePreviewSource::Math) {
      srcs << inplacePreviewSourceToString(InplacePreviewSource::Math);
    }
    if (m_inplacePreviewSources & InplacePreviewSource::Table) {
      srcs << inplacePreviewSourceToString(InplacePreviewSource::Table);
    }
    obj[QStringLiteral("inplacePreviewSources")] = srcs.join(QLatin1Char(';'));
  }

  obj[QStringLiteral("inplacePreviewEnabled")] = m_inplacePreviewEnabled;

  obj[QStringLiteral("editViewMode")] = editViewModeToString(m_editViewMode);

  obj[QStringLiteral("richPasteByDefault")] = m_richPasteByDefaultEnabled;

  return obj;
}

TextEditorConfig &MarkdownEditorConfig::getTextEditorConfig() { return *m_textEditorConfig; }

const TextEditorConfig &MarkdownEditorConfig::getTextEditorConfig() const {
  return *m_textEditorConfig;
}

void MarkdownEditorConfig::loadViewerResource(const QJsonObject &p_jobj) {
  const QString name(QStringLiteral("viewerResource"));
  m_viewerResource.init(p_jobj.value(name).toObject());
  migrateDocumentResources(m_viewerResource);
  migrateLazyViewerLibraries(m_viewerResource);
}

QJsonObject MarkdownEditorConfig::saveViewerResource() const { return m_viewerResource.toJson(); }

void MarkdownEditorConfig::loadExportResource(const QJsonObject &p_jobj) {
  const QString name(QStringLiteral("exportResource"));
  m_exportResource.init(p_jobj.value(name).toObject());
  migrateDocumentResources(m_exportResource);
}

QJsonObject MarkdownEditorConfig::saveExportResource() const { return m_exportResource.toJson(); }

const WebResource &MarkdownEditorConfig::getViewerResource() const { return m_viewerResource; }

const WebResource &MarkdownEditorConfig::getExportResource() const { return m_exportResource; }

bool MarkdownEditorConfig::getWebPlantUml() const { return m_webPlantUml; }

void MarkdownEditorConfig::setWebPlantUml(bool p_enabled) {
  updateConfig(m_webPlantUml, p_enabled, this);
}

QString MarkdownEditorConfig::normalizePlantUmlFormat(const QString &p_format) {
  return p_format.compare(QStringLiteral("png"), Qt::CaseInsensitive) == 0 ? QStringLiteral("png")
                                                                           : QStringLiteral("svg");
}

const QString &MarkdownEditorConfig::getPlantUmlFormat() const { return m_plantUmlFormat; }

void MarkdownEditorConfig::setPlantUmlFormat(const QString &p_format) {
  updateConfig(m_plantUmlFormat, normalizePlantUmlFormat(p_format), this);
}

const QString &MarkdownEditorConfig::getPlantUmlJar() const { return m_plantUmlJar; }

void MarkdownEditorConfig::setPlantUmlJar(const QString &p_jar) {
  updateConfig(m_plantUmlJar, p_jar, this);
}

const QString &MarkdownEditorConfig::getPlantUmlCommand() const { return m_plantUmlCommand; }

const QString &MarkdownEditorConfig::getPlantUmlWebService() const { return m_plantUmlWebService; }

void MarkdownEditorConfig::setPlantUmlWebService(const QString &p_service) {
  updateConfig(m_plantUmlWebService, p_service, this);
}

bool MarkdownEditorConfig::getWebGraphviz() const { return m_webGraphviz; }

void MarkdownEditorConfig::setWebGraphviz(bool p_enabled) {
  updateConfig(m_webGraphviz, p_enabled, this);
}

const QString &MarkdownEditorConfig::getGraphvizExe() const { return m_graphvizExe; }

void MarkdownEditorConfig::setGraphvizExe(const QString &p_exe) {
  updateConfig(m_graphvizExe, p_exe, this);
}

QString MarkdownEditorConfig::normalizeMathRenderer(const QString &p_renderer) {
  if (p_renderer.compare(QStringLiteral("typst"), Qt::CaseInsensitive) == 0) {
    return QStringLiteral("typst");
  }
  return p_renderer.compare(QStringLiteral("mathjax"), Qt::CaseInsensitive) == 0
             ? QStringLiteral("mathjax")
             : QStringLiteral("katex");
}

const QString &MarkdownEditorConfig::getMathRenderer() const { return m_mathRenderer; }

void MarkdownEditorConfig::setMathRenderer(const QString &p_renderer) {
  updateConfig(m_mathRenderer, normalizeMathRenderer(p_renderer), this);
}

const QString &MarkdownEditorConfig::getMathJaxScript() const { return m_mathJaxScript; }

void MarkdownEditorConfig::setMathJaxScript(const QString &p_script) {
  updateConfig(m_mathJaxScript, p_script, this);
}

bool MarkdownEditorConfig::getPrependDotInRelativeLink() const {
  return m_prependDotInRelativeLink;
}

bool MarkdownEditorConfig::getConfirmBeforeClearObsoleteImages() const {
  return m_confirmBeforeClearObsoleteImages;
}

void MarkdownEditorConfig::setConfirmBeforeClearObsoleteImages(bool p_confirm) {
  updateConfig(m_confirmBeforeClearObsoleteImages, p_confirm, this);
}

bool MarkdownEditorConfig::getConstrainImageWidthEnabled() const {
  return m_constrainImageWidthEnabled;
}

void MarkdownEditorConfig::setConstrainImageWidthEnabled(bool p_enabled) {
  updateConfig(m_constrainImageWidthEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getImageAlignCenterEnabled() const { return m_imageAlignCenterEnabled; }

void MarkdownEditorConfig::setImageAlignCenterEnabled(bool p_enabled) {
  updateConfig(m_imageAlignCenterEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getHeadingFoldingEnabled() const { return m_headingFoldingEnabled; }

void MarkdownEditorConfig::setHeadingFoldingEnabled(bool p_enabled) {
  updateConfig(m_headingFoldingEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getAutoSectionNumberEnabled() const {
  return m_autoSectionNumberEnabled;
}

void MarkdownEditorConfig::setAutoSectionNumberEnabled(bool p_enabled) {
  updateConfig(m_autoSectionNumberEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getAutoSectionNumberInEditModeEnabled() const {
  return m_autoSectionNumberInEditModeEnabled;
}

void MarkdownEditorConfig::setAutoSectionNumberInEditModeEnabled(bool p_enabled) {
  updateConfig(m_autoSectionNumberInEditModeEnabled, p_enabled, this);
}

QString MarkdownEditorConfig::concealmentModeToString(ConcealmentMode p_mode) {
  switch (p_mode) {
  case ConcealmentMode::None:
    return QStringLiteral("none");
  case ConcealmentMode::Passive:
    return QStringLiteral("passive");
  case ConcealmentMode::Moderate:
    return QStringLiteral("moderate");
  default:
    return QStringLiteral("aggressive");
  }
}

MarkdownEditorConfig::ConcealmentMode
MarkdownEditorConfig::stringToConcealmentMode(const QString &p_str, ConcealmentMode p_fallback) {
  if (p_str.compare(QLatin1String("none"), Qt::CaseInsensitive) == 0) {
    return ConcealmentMode::None;
  } else if (p_str.compare(QLatin1String("passive"), Qt::CaseInsensitive) == 0) {
    return ConcealmentMode::Passive;
  } else if (p_str.compare(QLatin1String("moderate"), Qt::CaseInsensitive) == 0) {
    return ConcealmentMode::Moderate;
  } else if (p_str.compare(QLatin1String("aggressive"), Qt::CaseInsensitive) == 0) {
    return ConcealmentMode::Aggressive;
  }
  return p_fallback;
}

MarkdownEditorConfig::ConcealmentMode MarkdownEditorConfig::getConcealmentMode() const {
  return m_concealmentMode;
}

void MarkdownEditorConfig::setConcealmentMode(ConcealmentMode p_mode) {
  switch (p_mode) {
  case ConcealmentMode::None:
  case ConcealmentMode::Passive:
  case ConcealmentMode::Aggressive:
  case ConcealmentMode::Moderate:
    break;
  default:
    p_mode = ConcealmentMode::Aggressive;
    break;
  }
  updateConfig(m_concealmentMode, p_mode, this);
}

bool MarkdownEditorConfig::getConstrainInplacePreviewWidthEnabled() const {
  return m_constrainInplacePreviewWidthEnabled;
}

void MarkdownEditorConfig::setConstrainInplacePreviewWidthEnabled(bool p_enabled) {
  updateConfig(m_constrainInplacePreviewWidthEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getFetchImagesInParseAndPaste() const {
  return m_fetchImagesInParseAndPaste;
}

void MarkdownEditorConfig::setFetchImagesInParseAndPaste(bool p_enabled) {
  updateConfig(m_fetchImagesInParseAndPaste, p_enabled, this);
}

bool MarkdownEditorConfig::getProtectFromXss() const { return m_protectFromXss; }

void MarkdownEditorConfig::setProtectFromXss(bool p_enabled) {
  updateConfig(m_protectFromXss, p_enabled, this);
}

bool MarkdownEditorConfig::getHtmlTagEnabled() const { return m_htmlTagEnabled; }

void MarkdownEditorConfig::setHtmlTagEnabled(bool p_enabled) {
  updateConfig(m_htmlTagEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getAutoBreakEnabled() const { return m_autoBreakEnabled; }

void MarkdownEditorConfig::setAutoBreakEnabled(bool p_enabled) {
  updateConfig(m_autoBreakEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getLinkifyEnabled() const { return m_linkifyEnabled; }

void MarkdownEditorConfig::setLinkifyEnabled(bool p_enabled) {
  updateConfig(m_linkifyEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getIndentFirstLineEnabled() const { return m_indentFirstLineEnabled; }

void MarkdownEditorConfig::setIndentFirstLineEnabled(bool p_enabled) {
  updateConfig(m_indentFirstLineEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getCodeBlockLineNumberEnabled() const {
  return m_codeBlockLineNumberEnabled;
}

void MarkdownEditorConfig::setCodeBlockLineNumberEnabled(bool p_enabled) {
  updateConfig(m_codeBlockLineNumberEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getCodeBlockLineWrapEnabled() const {
  return m_codeBlockLineWrapEnabled;
}

void MarkdownEditorConfig::setCodeBlockLineWrapEnabled(bool p_enabled) {
  updateConfig(m_codeBlockLineWrapEnabled, p_enabled, this);
}

int MarkdownEditorConfig::getInactiveReaderTimeoutMinutes() const {
  return m_inactiveReaderTimeoutMinutes;
}

void MarkdownEditorConfig::setInactiveReaderTimeoutMinutes(int p_minutes) {
  updateConfig(m_inactiveReaderTimeoutMinutes, qBound(0, p_minutes, 1440), this);
}

QString MarkdownEditorConfig::inplacePreviewSourceToString(InplacePreviewSource p_src) const {
  switch (p_src) {
  case InplacePreviewSource::ImageLink:
    return QStringLiteral("imagelink");

  case InplacePreviewSource::CodeBlock:
    return QStringLiteral("codeblock");

  case InplacePreviewSource::Math:
    return QStringLiteral("math");

  case InplacePreviewSource::Table:
    return QStringLiteral("table");

  default:
    return "";
  }
}

MarkdownEditorConfig::InplacePreviewSource
MarkdownEditorConfig::stringToInplacePreviewSource(const QString &p_str) const {
  auto src = p_str.toLower();
  if (src == QStringLiteral("imagelink")) {
    return InplacePreviewSource::ImageLink;
  } else if (src == QStringLiteral("codeblock")) {
    return InplacePreviewSource::CodeBlock;
  } else if (src == QStringLiteral("math")) {
    return InplacePreviewSource::Math;
  } else if (src == QStringLiteral("table")) {
    return InplacePreviewSource::Table;
  } else {
    return InplacePreviewSource::NoInplacePreview;
  }
}

bool MarkdownEditorConfig::getSmartTableEnabled() const { return m_smartTableEnabled; }

void MarkdownEditorConfig::setSmartTableEnabled(bool p_enabled) {
  updateConfig(m_smartTableEnabled, p_enabled, this);
}

int MarkdownEditorConfig::getSmartTableInterval() const { return m_smartTableInterval; }

bool MarkdownEditorConfig::getAutoTagCompletionEnabled() const {
  return m_autoTagCompletionEnabled;
}

void MarkdownEditorConfig::setAutoTagCompletionEnabled(bool p_enabled) {
  updateConfig(m_autoTagCompletionEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getAutoNumberOrderedListsEnabled() const {
  return m_autoNumberOrderedListsEnabled;
}

void MarkdownEditorConfig::setAutoNumberOrderedListsEnabled(bool p_enabled) {
  updateConfig(m_autoNumberOrderedListsEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getAlignTableSourceEnabled() const { return m_alignTableSourceEnabled; }

void MarkdownEditorConfig::setAlignTableSourceEnabled(bool p_enabled) {
  updateConfig(m_alignTableSourceEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getAutoFoldPreviewedBlocksEnabled() const {
  return m_autoFoldPreviewedBlocksEnabled;
}

void MarkdownEditorConfig::setAutoFoldPreviewedBlocksEnabled(bool p_enabled) {
  updateConfig(m_autoFoldPreviewedBlocksEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::isSpellCheckEnabled() const { return m_spellCheckEnabled; }

void MarkdownEditorConfig::setSpellCheckEnabled(bool p_enabled) {
  updateConfig(m_spellCheckEnabled, p_enabled, this);
}

MarkdownEditorConfig::InplacePreviewSources MarkdownEditorConfig::getInplacePreviewSources() const {
  return m_inplacePreviewSources;
}

void MarkdownEditorConfig::setInplacePreviewSources(InplacePreviewSources p_src) {
  updateConfig(m_inplacePreviewSources, p_src, this);
}

QString MarkdownEditorConfig::editViewModeToString(EditViewMode p_mode) const {
  switch (p_mode) {
  case EditViewMode::EditPreview:
    return QStringLiteral("editpreview");

  default:
    return QStringLiteral("editonly");
  }
}

MarkdownEditorConfig::EditViewMode
MarkdownEditorConfig::stringToEditViewMode(const QString &p_str) const {
  auto mode = p_str.toLower();
  if (mode == QStringLiteral("editpreview")) {
    return EditViewMode::EditPreview;
  } else {
    return EditViewMode::EditOnly;
  }
}

MarkdownEditorConfig::EditViewMode MarkdownEditorConfig::getEditViewMode() const {
  return m_editViewMode;
}

void MarkdownEditorConfig::setEditViewMode(EditViewMode p_mode) {
  updateConfig(m_editViewMode, p_mode, this);
}

bool MarkdownEditorConfig::getInplacePreviewEnabled() const { return m_inplacePreviewEnabled; }

void MarkdownEditorConfig::setInplacePreviewEnabled(bool p_enabled) {
  updateConfig(m_inplacePreviewEnabled, p_enabled, this);
}

bool MarkdownEditorConfig::getRichPasteByDefaultEnabled() const {
  return m_richPasteByDefaultEnabled;
}

void MarkdownEditorConfig::setRichPasteByDefaultEnabled(bool p_enabled) {
  updateConfig(m_richPasteByDefaultEnabled, p_enabled, this);
}

void MarkdownEditorConfig::initDefaults() {
  m_viewerResource = defaultViewerResource();
  m_exportResource = defaultExportResource();
}

WebResource MarkdownEditorConfig::defaultViewerResource() {
  WebResource res;
  res.m_template = QStringLiteral("web/markdown-viewer-template.html");

  // global_styles
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("global_styles");
    r.m_enabled = true;
    r.m_styles =
        QStringList{QStringLiteral("web/css/user.css"), QStringLiteral("web/css/globalstyles.css")};
    res.m_resources.append(r);
  }

  // built_in
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("built_in");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/qwebchannel.js"),
                              QStringLiteral("web/js/eventemitter.js"),
                              QStringLiteral("web/js/vxcore.js"),
                              QStringLiteral("web/js/utils.js"),
                              QStringLiteral("web/js/nodelinemapper.js"),
                              QStringLiteral("web/js/lrucache.js"),
                              QStringLiteral("web/js/graphcache.js"),
                              QStringLiteral("web/js/graphpreviewer.js"),
                              QStringLiteral("web/js/markdownviewercore.js"),
                              QStringLiteral("web/js/vxworker.js"),
                              QStringLiteral("web/js/graphrenderer.js"),
                              QStringLiteral("web/js/svg-to-image.js"),
                              QStringLiteral("web/js/computed-style-to-inline-style.js"),
                              QStringLiteral("web/js/imageviewer.js"),
                              QStringLiteral("web/js/easyaccess.js"),
                              QStringLiteral("web/js/crosscopy.js")};
    r.m_styles = QStringList{QStringLiteral("web/css/imageviewer.css")};
    res.m_resources.append(r);
  }

  // markdown_viewer
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("markdown_viewer");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/markdownviewer.js")};
    res.m_resources.append(r);
  }

  // document
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("document");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/xss.min.js"),
                              QStringLiteral("web/js/documentrenderer.js")};
    r.m_styles = QStringList{QStringLiteral("web/css/markdowndocument.css")};
    res.m_resources.append(r);
  }

  // Native rendered syntax highlighting (independently configurable).
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("codehighlight");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/codeblockhighlighter.js")};
    res.m_resources.append(r);
  }

  // codeblock_actions
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("codeblock_actions");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/codeblockactions.js")};
    r.m_styles = QStringList{QStringLiteral("web/css/codeblockactions.css")};
    res.m_resources.append(r);
  }

  // mermaid
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("mermaid");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/mermaid.js")};
    res.m_resources.append(r);
  }

  // flowchart.js
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("flowchart.js");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/flowchartjs.js")};
    res.m_resources.append(r);
  }

  // wavedrom
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("wavedrom");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/wavedrom.js")};
    res.m_resources.append(r);
  }

  // mathjax
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("mathjax");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/mathjax.js")};
    res.m_resources.append(r);
  }

  // plantuml
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("plantuml");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/plantuml.js")};
    res.m_resources.append(r);
  }

  // graphviz
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("graphviz");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/graphviz.js")};
    res.m_resources.append(r);
  }

  // turndown
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("turndown");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/turndown.js")};
    res.m_resources.append(r);
  }

  // mark.js
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("mark.js");
    r.m_enabled = true;
    r.m_scripts = QStringList{QStringLiteral("web/js/markjs.js")};
    res.m_resources.append(r);
  }

  return res;
}

WebResource MarkdownEditorConfig::defaultExportResource() {
  WebResource res;
  res.m_template = QStringLiteral("web/markdown-export-template.html");

  // global_styles
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("global_styles");
    r.m_enabled = true;
    r.m_styles = QStringList{QStringLiteral("web/css/exportglobalstyles.css")};
    res.m_resources.append(r);
  }

  // outline
  {
    WebResource::Resource r;
    r.m_name = QStringLiteral("outline");
    r.m_enabled = true;
    r.m_styles = QStringList{QStringLiteral("web/css/outline.css")};
    r.m_scripts = QStringList{QStringLiteral("web/js/outline.js")};
    res.m_resources.append(r);
  }

  return res;
}
