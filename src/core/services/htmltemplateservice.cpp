#include "htmltemplateservice.h"

#include <QDebug>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QResource>
#include <QScopedPointer>

#include <core/configmgr2.h>
#include <core/markdowneditorconfig.h>
#include <core/markdownwebglobaloptions.h>
#include <core/pdfviewerconfig.h>
#include <core/theme.h>
#include <core/vxpdfscheme.h>
#include <core/webresource.h>
#include <utils/fileutils2.h>
#include <utils/pathutils.h>

using namespace vnotex;

namespace {
const QStringList c_presentationScripts = {QStringLiteral("web/js/presentation.js")};
const QStringList c_presentationLazyScripts = {QStringLiteral("web/js/reveal/reveal.js")};
const QStringList c_presentationStyles = {
    QStringLiteral("web/js/reveal/reset.css"), QStringLiteral("web/js/reveal/reveal.css"),
    QStringLiteral("web/js/reveal/black.css"), QStringLiteral("web/css/presentation.css")};
// QWebEnginePage::setHtml() encodes HTML into a data: URL capped at 2 MiB - 30 bytes
// after percent-encoding. Leave comfortable headroom for base tags and wrapper overhead.
constexpr qsizetype c_maxSetHtmlEncodedBytes = (2 * 1024 * 1024) - 64 * 1024;

bool isUnreservedDataUriByte(unsigned char p_byte) {
  // Matches QByteArray::toPercentEncoding() (RFC 3986 unreserved set: ALPHA / DIGIT / - . _ ~).
  return (p_byte >= 'A' && p_byte <= 'Z') || (p_byte >= 'a' && p_byte <= 'z') ||
         (p_byte >= '0' && p_byte <= '9') || p_byte == '-' || p_byte == '.' || p_byte == '_' ||
         p_byte == '~';
}
// Theme web.css uses flat, global scrollbar rules. Reuse those without importing
// Markdown's body, typography or layout into the PDF viewer.
QString pdfScrollBarStyles(QString p_webStyleContent) {
  static const QRegularExpression comments(QStringLiteral("/\\*[\\s\\S]*?\\*/"));
  static const QRegularExpression rules(QStringLiteral("([^{}]+)\\{([^{}]*)\\}"));
  static const QRegularExpression selector(
      QStringLiteral("^::-webkit-scrollbar(?:-[a-z-]+)?(?::[a-z-]+)*$"));
  p_webStyleContent.remove(comments);
  QString styles;
  auto matches = rules.globalMatch(p_webStyleContent);
  while (matches.hasNext()) {
    const auto match = matches.next();
    const auto ruleSelector = match.captured(1).trimmed();
    if (selector.match(ruleSelector).hasMatch()) {
      styles += ruleSelector + QLatin1Char('{') + match.captured(2) + QStringLiteral("}\n");
    }
  }
  return styles;
}
} // namespace

HtmlTemplateService::HtmlTemplateService(ConfigMgr2 *p_configMgr, QObject *p_parent)
    : QObject(p_parent), m_configMgr(p_configMgr) {}

// ============ Helpers ============

QString HtmlTemplateService::resolveConfigFile(const QString &p_relativePath) const {
  return m_configMgr->getFileFromConfigFolder(p_relativePath);
}

QString HtmlTemplateService::readFile(const QString &p_filePath) const {
  QString text;
  Error err = FileUtils2::readTextFile(p_filePath, &text);
  if (err) {
    qWarning() << "HtmlTemplateService: failed to read file" << p_filePath << err.what();
    return QString();
  }
  return text;
}

QString HtmlTemplateService::errorPage() {
  return QStringLiteral(
      "Failed to load HTML template. Check the logs for details. "
      "Try deleting the user configuration file and the default configuration file.");
}

QString HtmlTemplateService::fillStyleTag(const QString &p_styleFile) {
  if (p_styleFile.isEmpty()) {
    return QString();
  }
  auto url = PathUtils::pathToUrl(p_styleFile);
  return QStringLiteral("<link rel=\"stylesheet\" type=\"text/css\" href=\"%1\">\n")
      .arg(url.toString());
}

QString HtmlTemplateService::fillScriptTag(const QString &p_scriptFile) {
  if (p_scriptFile.isEmpty()) {
    return QString();
  }
  auto url = PathUtils::pathToUrl(p_scriptFile);
  return QStringLiteral("<script type=\"text/javascript\" src=\"%1\"></script>\n")
      .arg(url.toString());
}

qsizetype HtmlTemplateService::percentEncodedUtf8Size(const QString &p_text) {
  const QByteArray utf8 = p_text.toUtf8();
  qsizetype total = 0;
  for (const char ch : utf8) {
    total += isUnreservedDataUriByte(static_cast<unsigned char>(ch)) ? 1 : 3;
  }
  return total;
}

QString HtmlTemplateService::fillScriptTagOrInline(const QString &p_scriptFile,
                                                   qsizetype &p_remainingBudget) const {
  if (p_scriptFile.isEmpty()) {
    return QString();
  }
  const auto externalTag = fillScriptTag(p_scriptFile);
  const auto content = readFile(p_scriptFile);
  if (content.isEmpty() || content.contains(QStringLiteral("</script"), Qt::CaseInsensitive)) {
    p_remainingBudget -= percentEncodedUtf8Size(externalTag);
    return externalTag;
  }
  const auto url = QString::fromLatin1(PathUtils::pathToUrl(p_scriptFile).toEncoded());
  const QString inlineTag =
      QStringLiteral("<script type=\"text/javascript\">\n%1\n//# sourceURL=%2\n</script>\n")
          .arg(content, url);
  const qsizetype encodedSize = percentEncodedUtf8Size(inlineTag);
  if (encodedSize <= p_remainingBudget) {
    p_remainingBudget -= encodedSize;
    return inlineTag;
  }
  p_remainingBudget -= percentEncodedUtf8Size(externalTag);
  return externalTag;
}

void HtmlTemplateService::fillThemeStylesWithContent(QString &p_template,
                                                     const QString &p_webStyleContent) {
  QString styles;
  if (!p_webStyleContent.isEmpty()) {
    // Defensive: reject content containing </style> to prevent template injection.
    if (p_webStyleContent.contains(QStringLiteral("</style>"), Qt::CaseInsensitive)) {
      qWarning() << "HtmlTemplateService: web style content contains </style>, refusing to inline";
    } else {
      styles += QStringLiteral("<style type=\"text/css\">\n%1\n</style>\n").arg(p_webStyleContent);
    }
  }
  styles += QStringLiteral("<style id=\"vx-syntax-style\" type=\"text/css\"></style>\n");
  p_template.replace(QStringLiteral("<!-- VX_THEME_STYLES_PLACEHOLDER -->"), styles);
}

void HtmlTemplateService::fillGlobalStyles(QString &p_template, const WebResource &p_resource,
                                           const QString &p_additionalStyles) const {
  QString styles;
  for (const auto &ele : p_resource.m_resources) {
    if (ele.isGlobal()) {
      if (ele.m_enabled) {
        for (const auto &style : ele.m_styles) {
          auto styleFile = resolveConfigFile(style);
          auto content = readFile(styleFile);
          if (!content.isEmpty()) {
            styles += content;
          }
        }
      }
      break;
    }
  }

  styles += p_additionalStyles;

  if (!styles.isEmpty()) {
    p_template.replace(QStringLiteral("/* VX_GLOBAL_STYLES_PLACEHOLDER */"), styles);
  }
}

void HtmlTemplateService::fillResources(QString &p_template, const WebResource &p_resource) const {
  QString styles;
  QString scripts;

  for (const auto &ele : p_resource.m_resources) {
    if (ele.m_enabled && !ele.isGlobal()) {
      for (const auto &style : ele.m_styles) {
        auto styleFile = resolveConfigFile(style);
        styles += fillStyleTag(styleFile);
      }
      for (const auto &script : ele.m_scripts) {
        auto scriptFile = resolveConfigFile(script);
        scripts += fillScriptTag(scriptFile);
      }
    }
  }

  if (!styles.isEmpty()) {
    p_template.replace(QStringLiteral("<!-- VX_STYLES_PLACEHOLDER -->"), styles);
  }
  if (!scripts.isEmpty()) {
    p_template.replace(QStringLiteral("<!-- VX_SCRIPTS_PLACEHOLDER -->"), scripts);
  }
}

QString HtmlTemplateService::fillStyleTagForUrl(const QString &p_url) {
  if (p_url.isEmpty()) {
    return QString();
  }
  return QStringLiteral("<link rel=\"stylesheet\" type=\"text/css\" href=\"%1\">\n").arg(p_url);
}

QString HtmlTemplateService::fillScriptTagForUrl(const QString &p_url, bool p_module) {
  if (p_url.isEmpty()) {
    return QString();
  }
  // A module script is deferred; a classic one is not. That ordering difference is
  // the contract pdfviewer.mjs relies on — see its header comment.
  return QStringLiteral("<script type=\"%1\" src=\"%2\"></script>\n")
      .arg(p_module ? QStringLiteral("module") : QStringLiteral("text/javascript"), p_url);
}

void HtmlTemplateService::fillPdfResources(QString &p_template, const WebResource &p_resource) {
  QString styles;
  QString scripts;

  for (const auto &ele : p_resource.m_resources) {
    if (!ele.m_enabled || ele.isGlobal()) {
      continue;
    }
    for (const auto &style : ele.m_styles) {
      styles += fillStyleTagForUrl(VxPdfScheme::assetUrl(style));
    }
    for (const auto &script : ele.m_scripts) {
      const bool isModule = script.endsWith(QStringLiteral(".mjs"), Qt::CaseInsensitive);
      scripts += fillScriptTagForUrl(VxPdfScheme::assetUrl(script), isModule);
    }
  }

  if (!styles.isEmpty()) {
    p_template.replace(QStringLiteral("<!-- VX_STYLES_PLACEHOLDER -->"), styles);
  }
  if (!scripts.isEmpty()) {
    p_template.replace(QStringLiteral("<!-- VX_SCRIPTS_PLACEHOLDER -->"), scripts);
  }
}

void HtmlTemplateService::fillResourcesByContent(QString &p_template,
                                                 const WebResource &p_resource) const {
  QString styles;
  QString scripts;

  for (const auto &ele : p_resource.m_resources) {
    if (ele.m_enabled && !ele.isGlobal()) {
      for (const auto &style : ele.m_styles) {
        auto styleFile = resolveConfigFile(style);
        auto content = readFile(styleFile);
        if (!content.isEmpty()) {
          styles += content;
        }
      }
      for (const auto &script : ele.m_scripts) {
        auto scriptFile = resolveConfigFile(script);
        auto content = readFile(scriptFile);
        if (!content.isEmpty()) {
          scripts += content;
        }
      }
    }
  }

  if (!styles.isEmpty()) {
    p_template.replace(QStringLiteral("/* VX_STYLES_PLACEHOLDER */"), styles);
  }
  if (!scripts.isEmpty()) {
    p_template.replace(QStringLiteral("/* VX_SCRIPTS_PLACEHOLDER */"), scripts);
  }
}

// ============ PDF Viewer Template ============

void HtmlTemplateService::updatePdfViewerTemplate(const PdfViewerConfig &p_config,
                                                  const QString &p_themeCss,
                                                  const QString &p_webStyleContent, bool p_force) {
  if (!p_force && p_config.revision() == m_pdfViewerTemplate.m_revision &&
      p_themeCss == m_pdfViewerThemeCss && p_webStyleContent == m_pdfViewerWebStyleContent) {
    return;
  }

  m_pdfViewerTemplate.m_revision = p_config.revision();
  m_pdfViewerThemeCss = p_themeCss;
  m_pdfViewerWebStyleContent = p_webStyleContent;
  generatePdfViewerTemplate(p_config, p_themeCss, p_webStyleContent, m_pdfViewerTemplate);
}

const QString &HtmlTemplateService::getPdfViewerTemplate() const {
  return m_pdfViewerTemplate.m_template;
}

const QString &HtmlTemplateService::getPdfViewerTemplatePath() const {
  return m_pdfViewerTemplate.m_templatePath;
}

void HtmlTemplateService::generatePdfViewerTemplate(const PdfViewerConfig &p_config,
                                                    const QString &p_themeCss,
                                                    const QString &p_webStyleContent,
                                                    Template &p_template) const {
  const auto &viewerResource = p_config.getViewerResource();
  p_template.m_templatePath = resolveConfigFile(viewerResource.m_template);

  p_template.m_template = readFile(p_template.m_templatePath);
  if (p_template.m_template.isEmpty()) {
    p_template.m_template = errorPage();
    return;
  }

  const auto themeStyles = p_themeCss + QLatin1Char('\n') + pdfScrollBarStyles(p_webStyleContent);
  if (!themeStyles.trimmed().isEmpty()) {
    // Same defensive guard fillThemeStylesWithContent uses: content that closes
    // the style element would let a palette value inject markup.
    if (themeStyles.contains(QStringLiteral("</style>"), Qt::CaseInsensitive)) {
      qWarning() << "HtmlTemplateService: PDF theme styles contain </style>, refusing to inline";
    } else {
      p_template.m_template.replace(
          QStringLiteral("<!-- VX_PDF_VARS_PLACEHOLDER -->"),
          QStringLiteral("<style type=\"text/css\">\n%1</style>").arg(themeStyles));
    }
  }

  fillPdfResources(p_template.m_template, viewerResource);
}

// ============ Markdown Viewer Template ============

void HtmlTemplateService::updateMarkdownViewerTemplate(const MarkdownEditorConfig &p_config,
                                                       const QString &p_webStyleContent,
                                                       bool p_force) {
  if (!p_force && p_config.revision() == m_markdownViewerTemplate.m_revision &&
      p_webStyleContent == m_markdownViewerWebStyleContent) {
    return;
  }

  m_markdownViewerTemplate.m_revision = p_config.revision();
  m_markdownViewerWebStyleContent = p_webStyleContent;

  const auto &viewerResource = p_config.getViewerResource();
  auto templateFile = resolveConfigFile(viewerResource.m_template);

  m_markdownViewerTemplate.m_templatePath = templateFile;
  m_markdownViewerTemplate.m_template = readFile(templateFile);
  if (m_markdownViewerTemplate.m_template.isEmpty()) {
    m_markdownViewerTemplate.m_template = errorPage();
    return;
  }

  fillGlobalStyles(m_markdownViewerTemplate.m_template, viewerResource, QString());
  fillThemeStylesWithContent(m_markdownViewerTemplate.m_template, p_webStyleContent);

  {
    MarkdownWebGlobalOptions opts;
    opts.m_webPlantUml = p_config.getWebPlantUml();
    opts.m_plantUmlFormat = p_config.getPlantUmlFormat();
    opts.m_plantUmlWebService = p_config.getPlantUmlWebService();
    opts.m_webGraphviz = p_config.getWebGraphviz();
    opts.m_mathRenderer = p_config.getMathRenderer();
    opts.m_mathJaxScript = p_config.getMathJaxScript();
    opts.m_constrainImageWidthEnabled = p_config.getConstrainImageWidthEnabled();
    opts.m_imageAlignCenterEnabled = p_config.getImageAlignCenterEnabled();
    opts.m_headingFoldingEnabled = p_config.getHeadingFoldingEnabled();
    opts.m_protectFromXss = p_config.getProtectFromXss();
    opts.m_indentFirstLineEnabled = p_config.getIndentFirstLineEnabled();
    opts.m_codeBlockLineNumberEnabled = p_config.getCodeBlockLineNumberEnabled();
    opts.m_codeBlockLineWrapEnabled = p_config.getCodeBlockLineWrapEnabled();
    QString optionsJs = opts.toJavascriptObject();
    const auto vxcoreFile = resolveConfigFile(QStringLiteral("web/js/vxcore.js"));
    if (!vxcoreFile.isEmpty()) {
      auto scriptUrl = PathUtils::pathToUrl(vxcoreFile).toString();
      const auto slash = scriptUrl.lastIndexOf(QLatin1Char('/'));
      if (slash > 0) {
        const auto folderUrl = scriptUrl.left(slash);
        const auto encoded =
            QString::fromUtf8(QJsonDocument(QJsonArray{folderUrl}).toJson(QJsonDocument::Compact));
        optionsJs += QStringLiteral("\nwindow.vxScriptFolderUrl = %1[0];\n").arg(encoded);
      }
    }
    m_markdownViewerTemplate.m_template.replace(
        QStringLiteral("/* VX_GLOBAL_OPTIONS_PLACEHOLDER */"), optionsJs);
  }

  // Budget inline scripts so the final HTML stays well under QWebEnginePage::setHtml()'s
  // 2 MiB percent-encoded limit.
  qsizetype remainingBudget =
      c_maxSetHtmlEncodedBytes - percentEncodedUtf8Size(m_markdownViewerTemplate.m_template);

  QString styles;
  QString resourceScripts;
  for (const auto &ele : viewerResource.m_resources) {
    if (ele.m_enabled && !ele.isGlobal()) {
      for (const auto &style : ele.m_styles) {
        const auto tag = fillStyleTag(resolveConfigFile(style));
        remainingBudget -= percentEncodedUtf8Size(tag);
        styles += tag;
      }
    }
  }

  // Required viewer features, after configured dependencies even for older resource lists.
  // The bridge exists before the viewer's channel handshake; handlers follow its workers.
  QString scripts = fillScriptTagOrInline(
      resolveConfigFile(QStringLiteral("web/js/webviewjobs.js")), remainingBudget);
  for (const auto &ele : viewerResource.m_resources) {
    if (ele.m_enabled && !ele.isGlobal()) {
      for (const auto &script : ele.m_scripts) {
        resourceScripts += fillScriptTagOrInline(resolveConfigFile(script), remainingBudget);
      }
    }
  }
  scripts += resourceScripts;
  scripts +=
      fillScriptTagOrInline(resolveConfigFile(QStringLiteral("web/js/typst.js")), remainingBudget);
  scripts += fillScriptTagOrInline(resolveConfigFile(QStringLiteral("web/js/markdownwebjobs.js")),
                                   remainingBudget);
  scripts += fillScriptTagOrInline(resolveConfigFile(QStringLiteral("web/js/sectionnumber.js")),
                                   remainingBudget);
  for (const auto &path : c_presentationScripts) {
    scripts += fillScriptTagOrInline(resolveConfigFile(path), remainingBudget);
  }

  if (!styles.isEmpty()) {
    m_markdownViewerTemplate.m_template.replace(QStringLiteral("<!-- VX_STYLES_PLACEHOLDER -->"),
                                                styles);
  }
  if (!scripts.isEmpty()) {
    m_markdownViewerTemplate.m_template.replace(QStringLiteral("<!-- VX_SCRIPTS_PLACEHOLDER -->"),
                                                scripts);
  }
}

const QString &HtmlTemplateService::getMarkdownViewerTemplate() const {
  return m_markdownViewerTemplate.m_template;
}

QString HtmlTemplateService::protectedContentSecurityPolicy(const QString &p_nonce) {
  return QStringLiteral("default-src 'none'; script-src 'nonce-%1'; "
                        "style-src 'unsafe-inline' vxnote:; img-src vxnote: data:; "
                        "font-src vxnote: data:; connect-src 'none'; media-src 'none'; "
                        "frame-src 'none'; object-src 'none'; base-uri 'none'; form-action 'none'")
      .arg(p_nonce);
}

QString HtmlTemplateService::protectedMarkdownViewerTemplate(
    const QString &p_token, const QString &p_nonce, const QString &p_themeName, bool p_darkTheme,
    const QString &p_mathRenderer, QHash<QString, QByteArray> &p_resources) const {
  return bundledViewerTemplate(BundledViewer::ProtectedMarkdown, p_token, p_nonce, p_themeName,
                               p_darkTheme, p_mathRenderer, p_resources);
}

QString HtmlTemplateService::asciiDocViewerTemplate(const QString &p_token, const QString &p_nonce,
                                                    const QString &p_themeName, bool p_darkTheme,
                                                    QHash<QString, QByteArray> &p_resources) const {
  return bundledViewerTemplate(BundledViewer::AsciiDoc, p_token, p_nonce, p_themeName, p_darkTheme,
                               QStringLiteral("katex"), p_resources);
}

QString HtmlTemplateService::bundledViewerTemplate(BundledViewer p_viewer, const QString &p_token,
                                                   const QString &p_nonce,
                                                   const QString &p_themeName, bool p_darkTheme,
                                                   const QString &p_mathRenderer,
                                                   QHash<QString, QByteArray> &p_resources) const {
  const bool asciiDoc = p_viewer == BundledViewer::AsciiDoc;
  p_resources.clear();
  static const QRegularExpression c_token(QStringLiteral("\\A[a-f0-9]{32}\\z"));
  if (!c_token.match(p_token).hasMatch() || !c_token.match(p_nonce).hasMatch()) {
    return QString();
  }

  // Mount only the shipped RCC, under a private root. Never consult the editable
  // config copy, custom templates, user.css, or a URL-derived filesystem path.
  struct Bundle {
    QString file;
    QString root;
    bool registered = false;
    ~Bundle() {
      if (registered) {
        QResource::unregisterResource(file, root);
      }
    }
  } bundle;
  bundle.file = QStringLiteral("app:vnote_extra.rcc");
  bundle.root = QStringLiteral("/vxnote-template-") + p_token;
  bundle.registered = QResource::registerResource(bundle.file, bundle.root);
  if (!bundle.registered) {
    return QString();
  }
  const auto bundleRoot = QLatin1Char(':') + bundle.root + QStringLiteral("/vnotex/data/extra/");
  auto readBundled = [&bundleRoot](const QString &p_path) {
    QFile file(bundleRoot + p_path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
  };
  auto html = QString::fromUtf8(readBundled(QStringLiteral("web/markdown-viewer-template.html")));
  if (html.isEmpty()) {
    return QString();
  }
  // Resolve the shipped palette, not the editable installed theme. Only a single
  // folder component can select resources inside this private RCC mount.
  static const QRegularExpression c_themeName(QStringLiteral("\\A[A-Za-z0-9_-]+\\z"));
  QString themeName = p_themeName;
  if ((themeName == QStringLiteral("native") && p_darkTheme) ||
      !c_themeName.match(themeName).hasMatch() ||
      !QFile::exists(bundleRoot + QStringLiteral("themes/") + themeName +
                     QStringLiteral("/palette.json"))) {
    themeName = p_darkTheme ? QStringLiteral("vscode-dark") : QStringLiteral("pure");
  }
  const auto themePath = QStringLiteral("themes/") + themeName;
  const auto webStylePath = themePath + QStringLiteral("/web.css");
  if (readBundled(themePath + QStringLiteral("/palette.json")).isEmpty()) {
    return QString();
  }
  QByteArray webStyle;
  if (themeName == QStringLiteral("native")) {
    // Native's shipped web CSS is literal; its palette requires GUI backfilling.
    webStyle = readBundled(webStylePath);
  } else {
    QScopedPointer<Theme> theme(Theme::fromFolder(bundleRoot + themePath));
    webStyle = theme->fetchWebStyleSheet().toUtf8();
  }
  if (webStyle.isEmpty()) {
    return QString();
  }

  const auto origin = QStringLiteral("vxnote://") + p_token;
  // Ordering follows the built-in Markdown viewer resource definition. This is
  // a fixed execution allowlist, intentionally independent of user config.
  QStringList scripts = {QStringLiteral("web/js/qwebchannel.js"),
                         QStringLiteral("web/js/webviewjobs.js"),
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
                         QStringLiteral("web/js/easyaccess.js")};
  if (!asciiDoc)
    scripts.append(QStringLiteral("web/js/crosscopy.js"));
  scripts.append(QStringLiteral("web/js/markdownviewer.js"));
  if (!asciiDoc)
    scripts.append(QStringLiteral("web/js/xss.min.js"));
  scripts.append(QStringLiteral("web/js/documentrenderer.js"));
  if (!asciiDoc) {
    scripts.append(QStringLiteral("web/js/codeblockhighlighter.js"));
    scripts.append(QStringLiteral("web/js/codeblockactions.js"));
  }
  scripts +=
      QStringList{QStringLiteral("web/js/mermaid.js"),  QStringLiteral("web/js/flowchartjs.js"),
                  QStringLiteral("web/js/wavedrom.js"), QStringLiteral("web/js/mathjax.js"),
                  QStringLiteral("web/js/plantuml.js"), QStringLiteral("web/js/graphviz.js")};
  if (!asciiDoc)
    scripts.append(QStringLiteral("web/js/turndown.js"));
  scripts += QStringList{QStringLiteral("web/js/markjs.js"), QStringLiteral("web/js/typst.js"),
                         QStringLiteral("web/js/markdownwebjobs.js")};
  if (!asciiDoc) {
    scripts += c_presentationScripts;
  }
  QStringList lazyScripts = {QStringLiteral("web/js/katex/katex.min.js"),
                             QStringLiteral("web/js/mermaid/mermaid.min.js"),
                             QStringLiteral("web/js/flowchart.js/raphael.min.js"),
                             QStringLiteral("web/js/flowchart.js/flowchart.min.js"),
                             QStringLiteral("web/js/wavedrom/theme-default.js"),
                             QStringLiteral("web/js/wavedrom/wavedrom.min.js"),
                             QStringLiteral("web/js/viz.js/viz.js"),
                             QStringLiteral("web/js/viz.js/full.render.js"),
                             QStringLiteral("web/js/mark.js/mark.min.js")};
  if (asciiDoc) {
    lazyScripts.append(QStringLiteral("web/js/html-to-image/html-to-image.js"));
  } else {
    lazyScripts.append(QStringLiteral("web/js/turndown/turndown.js"));
    lazyScripts.append(QStringLiteral("web/js/turndown/turndown-plugin-gfm.js"));
    lazyScripts += c_presentationLazyScripts;
  }
  QStringList styles = {QStringLiteral("web/css/globalstyles.css"),
                        webStylePath,
                        QStringLiteral("web/css/imageviewer.css"),
                        QStringLiteral("web/css/markdowndocument.css"),
                        asciiDoc ? QStringLiteral("web/css/asciidoc.css")
                                 : QStringLiteral("web/css/codeblockactions.css"),
                        QStringLiteral("web/js/katex/katex.min.css")};
  const QStringList lazyStyles = asciiDoc ? QStringList{} : c_presentationStyles;
  QHash<QString, QByteArray> resources;
  for (const auto &path : scripts + lazyScripts + styles + lazyStyles) {
    auto bytes = path == webStylePath ? webStyle : readBundled(path);
    if (bytes.isEmpty()) {
      return QString();
    }
    resources.insert(QStringLiteral("/app/") + path, bytes);
  }

  // Keep fonts inside the same shipped-resource allowlist as the KaTeX runtime.
  // AsciiDoc's HTML snapshots and in-place KaTeX rasterizer cannot fetch fonts.
  // Embed just the shipped WOFF2 faces in the stylesheet, never a user font URL.
  if (asciiDoc) {
    auto &css = resources[QStringLiteral("/app/web/js/katex/katex.min.css")];
    const QString source = QString::fromUtf8(css);
    static const QRegularExpression face(
        QStringLiteral(R"(src:url\(fonts/(KaTeX_[\w-]+\.woff2)\)[^}]+)"));
    auto matches = face.globalMatch(source);
    qsizetype offset = 0;
    QByteArray embedded;
    while (matches.hasNext()) {
      const auto match = matches.next();
      const auto bytes = readBundled(QStringLiteral("web/js/katex/fonts/") + match.captured(1));
      if (bytes.isEmpty())
        return {};
      embedded += QStringView(source).sliced(offset, match.capturedStart() - offset).toUtf8();
      embedded += "src:url(data:font/woff2;base64,";
      embedded += bytes.toBase64();
      embedded += ") format(\"woff2\")";
      offset = match.capturedEnd();
    }
    embedded += QStringView(source).sliced(offset).toUtf8();
    if (!offset || embedded.contains("url(fonts/"))
      return {};
    css.swap(embedded);
  }
  static const QStringList mathFonts = {
      QStringLiteral("AMS-Regular"),         QStringLiteral("Caligraphic-Bold"),
      QStringLiteral("Caligraphic-Regular"), QStringLiteral("Fraktur-Bold"),
      QStringLiteral("Fraktur-Regular"),     QStringLiteral("Main-Bold"),
      QStringLiteral("Main-BoldItalic"),     QStringLiteral("Main-Italic"),
      QStringLiteral("Main-Regular"),        QStringLiteral("Math-BoldItalic"),
      QStringLiteral("Math-Italic"),         QStringLiteral("SansSerif-Bold"),
      QStringLiteral("SansSerif-Italic"),    QStringLiteral("SansSerif-Regular"),
      QStringLiteral("Script-Regular"),      QStringLiteral("Size1-Regular"),
      QStringLiteral("Size2-Regular"),       QStringLiteral("Size3-Regular"),
      QStringLiteral("Size4-Regular"),       QStringLiteral("Typewriter-Regular")};
  if (!asciiDoc) {
    for (const auto &font : mathFonts) {
      for (const auto &format :
           {QStringLiteral("woff2"), QStringLiteral("woff"), QStringLiteral("ttf")}) {
        const auto path = QStringLiteral("web/js/katex/fonts/KaTeX_%1.%2").arg(font, format);
        const auto bytes = readBundled(path);
        if (bytes.isEmpty()) {
          return QString();
        }
        resources.insert(QStringLiteral("/app/") + path, bytes);
      }
    }
  }

  QJsonArray scriptUrls;
  for (const auto &path : scripts + lazyScripts) {
    scriptUrls.append(origin + QStringLiteral("/app/") + path);
  }
  // Only this application-owned loader may apply the nonce to dynamic scripts;
  // no DOM observer ever blesses a script inserted by a note or diagram.
  const auto loader =
      QStringLiteral(R"VX((function() {
    const nonce = document.currentScript.nonce;
    const allowed = new Set(%1);
    Utils.loadScript = function(src, callback) {
      let url;
      try { url = new URL(src, document.URL).href; } catch (_) { url = ''; }
      if (!allowed.has(url)) {
        if (callback) { callback(); }
        return;
      }
      const script = document.createElement('script');
      script.nonce = nonce;
      script.type = 'text/javascript';
      script.src = url;
      if (callback) { script.onload = callback; script.onerror = callback; }
      document.head.appendChild(script);
    };
})(); )VX")
          .arg(QString::fromUtf8(QJsonDocument(scriptUrls).toJson(QJsonDocument::Compact)));
  QString scriptTags;
  for (const auto &path : scripts) {
    scriptTags += QStringLiteral("<script nonce=\"%1\" src=\"%2/app/%3\"></script>\n")
                      .arg(p_nonce, origin, path);
    if (path == QStringLiteral("web/js/utils.js")) {
      scriptTags += QStringLiteral("<script nonce=\"%1\">%2</script>\n").arg(p_nonce, loader);
    }
  }
  QString styleTags;
  for (const auto &path : styles) {
    styleTags += fillStyleTagForUrl(origin + QStringLiteral("/app/") + path);
  }

  MarkdownWebGlobalOptions options;
  options.m_mathRenderer =
      p_mathRenderer == QStringLiteral("typst") ? QStringLiteral("typst") : QStringLiteral("katex");
  options.m_webPlantUml = false;
  options.m_webGraphviz = true;
  options.m_protectFromXss = true;
  options.m_codeBlockLineNumberEnabled = !asciiDoc;
  const auto globalOptions =
      options.toJavascriptObject() +
      (asciiDoc ? QStringLiteral("\nwindow.vxOptions.strictDocument = true;\n")
                : QStringLiteral("\nwindow.vxOptions.protectedView = true;\n"));
  if (asciiDoc) {
    html.replace(QStringLiteral("VNoteX Markdown Viewer"),
                 QStringLiteral("VNoteX AsciiDoc Viewer"));
  }
  html.replace(
      QStringLiteral("<head>"),
      QStringLiteral("<head>\n<meta http-equiv=\"Content-Security-Policy\" content=\"%1\">\n")
          .arg(protectedContentSecurityPolicy(p_nonce).toHtmlEscaped()));
  // This replacement touches the bundled template only, before any note data.
  html.replace(QStringLiteral("<script type=\"text/javascript\">"),
               QStringLiteral("<script nonce=\"%1\" type=\"text/javascript\">").arg(p_nonce));
  html.replace(QStringLiteral("/* VX_GLOBAL_STYLES_PLACEHOLDER */"), QString());
  fillThemeStylesWithContent(html, QString());
  html.replace(QStringLiteral("/* VX_GLOBAL_OPTIONS_PLACEHOLDER */"), globalOptions);
  html.replace(QStringLiteral("<!-- VX_STYLES_PLACEHOLDER -->"), styleTags);
  html.replace(QStringLiteral("<!-- VX_SCRIPTS_PLACEHOLDER -->"), scriptTags);
  p_resources.swap(resources);
  return html;
}
