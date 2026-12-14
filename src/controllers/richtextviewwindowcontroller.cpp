#include "richtextviewwindowcontroller.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextFrame>

#include <vtextedit/richtexteditorconfig.h>
#include <vtextedit/textblockdata.h>
#include <vtextedit/theme.h>
#include <vtextedit/vrichtexteditor.h>

#include "notelinkcontroller.h"
#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/editorconfig.h>
#include <core/fileopensettings.h>
#include <core/richtexteditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/sessionconfig.h>
#include <notelinkextractors.h>
#include <utils/editorthemecache.h>
#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

namespace {
constexpr qint64 c_maxImageFileBytes = 32LL * 1024 * 1024;
constexpr int c_maxImageDimension = 16384;

bool isPathStrictlyInside(const QString &p_canonicalRoot, const QString &p_canonicalCandidate) {
  if (p_canonicalRoot.isEmpty() || p_canonicalCandidate.isEmpty()) {
    return false;
  }
  const QString root = QDir::cleanPath(p_canonicalRoot);
  const QString cand = QDir::cleanPath(p_canonicalCandidate);
#ifdef Q_OS_WIN
  const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
  const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
  if (!cand.startsWith(root, cs)) {
    return false;
  }
  if (cand.size() == root.size()) {
    return false; // Root directory itself is not an image file.
  }
  const QChar sep = cand.at(root.size());
  return sep == QLatin1Char('/') || root.endsWith(QLatin1Char('/'));
}

bool hasUnsafeRelativeSegments(const QString &p_relPath) {
  if (p_relPath.isEmpty() || p_relPath.startsWith(QLatin1Char('/')) ||
      p_relPath.startsWith(QLatin1Char('\\'))) {
    return true;
  }
  // Reject Windows drive-letter prefixes (e.g. "C:/..." or "C:\...").
  if (p_relPath.size() >= 2 && p_relPath.at(0).isLetter() && p_relPath.at(1) == QLatin1Char(':')) {
    return true;
  }
  const QString normalized = QString(p_relPath).replace(QLatin1Char('\\'), QLatin1Char('/'));
  const QStringList segments = normalized.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  for (const QString &seg : segments) {
    if (seg == QLatin1String("..")) {
      return true;
    }
  }
  return false;
}

bool isAllowedPassiveRasterFormat(const QByteArray &p_format) {
  const QByteArray fmt = p_format.toLower();
  // Explicitly exclude SVG/SVGZ (Qt's SVG handler can load nested local files via
  // QImage(filename)).
  return fmt == "png" || fmt == "jpeg" || fmt == "jpg" || fmt == "gif" || fmt == "bmp" ||
         fmt == "webp" || fmt == "ico" || fmt == "cur" || fmt == "pbm" || fmt == "pgm" ||
         fmt == "ppm" || fmt == "xbm" || fmt == "xpm";
}

QString mimeTypeForRasterFormat(const QByteArray &p_format) {
  const QByteArray fmt = p_format.toLower();
  if (fmt == "jpg" || fmt == "jpeg") {
    return QStringLiteral("image/jpeg");
  }
  if (fmt == "png") {
    return QStringLiteral("image/png");
  }
  if (fmt == "gif") {
    return QStringLiteral("image/gif");
  }
  if (fmt == "webp") {
    return QStringLiteral("image/webp");
  }
  if (fmt == "bmp") {
    return QStringLiteral("image/bmp");
  }
  return QStringLiteral("image/png");
}

QImage decodeBoundedImage(const QByteArray &p_bytes, QByteArray *p_detectedFormat = nullptr) {
  if (p_bytes.isEmpty() || p_bytes.size() > c_maxImageFileBytes) {
    return QImage();
  }
  QBuffer buf;
  buf.setData(p_bytes);
  if (!buf.open(QIODevice::ReadOnly)) {
    return QImage();
  }
  QImageReader reader(&buf);
  // Probe format BEFORE size()/read() so Qt's SVG handler is never invoked.
  const QByteArray format = reader.format();
  if (!isAllowedPassiveRasterFormat(format)) {
    return QImage();
  }
  if (p_detectedFormat) {
    *p_detectedFormat = format;
  }
  reader.setAutoTransform(true);
  const QSize sz = reader.size();
  if (sz.isValid() && (sz.width() > c_maxImageDimension || sz.height() > c_maxImageDimension)) {
    return QImage();
  }
  QImage img = reader.read();
  if (img.isNull() || img.width() > c_maxImageDimension || img.height() > c_maxImageDimension) {
    return QImage();
  }
  return img;
}
} // namespace

RichTextViewWindowController::RichTextViewWindowController(ServiceLocator &p_services,
                                                           QObject *p_parent)
    : QObject(p_parent), m_services(p_services),
      m_noteLinkController(new NoteLinkController(p_services, this)) {
  connect(m_noteLinkController, &NoteLinkController::statusMessage, this,
          &RichTextViewWindowController::statusMessage);
}

bool RichTextViewWindowController::checkAndUpdateConfigRevision() {
  bool changed = false;

  auto *configMgr = m_services.get<ConfigMgr2>();
  if (!configMgr) {
    return false;
  }

  const auto &editorConfig = configMgr->getEditorConfig();
  if (m_editorConfigRevision != editorConfig.revision()) {
    changed = true;
    m_editorConfigRevision = editorConfig.revision();
  }

  if (m_richTextEditorConfigRevision != editorConfig.getRichTextEditorConfig().revision()) {
    changed = true;
    m_richTextEditorConfigRevision = editorConfig.getRichTextEditorConfig().revision();
  }

  const auto &sessionConfig = configMgr->getSessionConfig();
  if (m_richTextZoomDelta != sessionConfig.getRichTextEditorZoomDelta()) {
    changed = true;
    m_richTextZoomDelta = sessionConfig.getRichTextEditorZoomDelta();
  }

  return changed;
}

QSharedPointer<vte::RichTextEditorConfig>
RichTextViewWindowController::buildRichTextEditorConfigFromContent(
    const EditorConfig &p_editorConfig, const RichTextEditorConfig &p_richTextConfig,
    const QString &p_themeContent, const QString &p_syntaxTheme, int p_maxContentWidth) {
  auto config = QSharedPointer<vte::RichTextEditorConfig>::create();

  config->m_viConfig = p_editorConfig.getViConfig();
  if (!p_themeContent.isEmpty()) {
    config->m_theme = EditorThemeCache::themeFromContent(p_themeContent);
  }
  config->m_syntaxTheme = p_syntaxTheme;
  switch (p_editorConfig.getInputMode()) {
  case EditorConfig::InputMode::ViMode:
    config->m_inputMode = vte::InputMode::ViMode;
    break;
  case EditorConfig::InputMode::VscodeMode:
    config->m_inputMode = vte::InputMode::VscodeMode;
    break;
  default:
    config->m_inputMode = vte::InputMode::NormalMode;
    break;
  }

  switch (p_richTextConfig.getCenterCursor()) {
  case RichTextEditorConfig::CenterCursor::NeverCenter:
    config->m_centerCursor = vte::CenterCursor::NeverCenter;
    break;
  case RichTextEditorConfig::CenterCursor::AlwaysCenter:
    config->m_centerCursor = vte::CenterCursor::AlwaysCenter;
    break;
  case RichTextEditorConfig::CenterCursor::CenterOnBottom:
    config->m_centerCursor = vte::CenterCursor::CenterOnBottom;
    break;
  }

  switch (p_richTextConfig.getWrapMode()) {
  case RichTextEditorConfig::WrapMode::NoWrap:
    config->m_wrapMode = vte::WrapMode::NoWrap;
    break;
  case RichTextEditorConfig::WrapMode::WordWrap:
    config->m_wrapMode = vte::WrapMode::WordWrap;
    break;
  case RichTextEditorConfig::WrapMode::WrapAnywhere:
    config->m_wrapMode = vte::WrapMode::WrapAnywhere;
    break;
  case RichTextEditorConfig::WrapMode::WordWrapOrAnywhere:
    config->m_wrapMode = vte::WrapMode::WordWrapOrAnywhere;
    break;
  }

  config->m_tabStopWidth = p_richTextConfig.getTabStopWidth();
  config->m_lineSpacing = p_richTextConfig.getLineSpacing();
  config->m_maxContentWidth = p_maxContentWidth;
  config->m_constrainImageWidthToViewport = p_richTextConfig.getConstrainImageWidthToViewport();
  config->m_maxImageWidth = p_richTextConfig.getMaxImageWidth();
  config->m_codeBlockLanguageSelectorEnabled =
      p_richTextConfig.getCodeBlockLanguageSelectorEnabled();
  config->m_codeBlockLineWrapEnabled = p_richTextConfig.getCodeBlockLineWrapEnabled();
  config->m_highlightCursorLine = p_richTextConfig.getHighlightCursorLine();
  return config;
}

RichTextViewWindowController::EditorConfigSnapshot
RichTextViewWindowController::currentEditorConfig() const {
  EditorConfigSnapshot snapshot;
  auto *configMgr = m_services.get<ConfigMgr2>();
  if (!configMgr) {
    return snapshot;
  }

  snapshot.zoomDelta = configMgr->getSessionConfig().getRichTextEditorZoomDelta();
  snapshot.shortcutLeaderKey = configMgr->getCoreConfig().getShortcutLeaderKey();
  return snapshot;
}

RichTextViewWindowController::BufferState
RichTextViewWindowController::prepareBufferState(Buffer2 &p_buffer) {
  BufferState state;
  if (!p_buffer.isValid()) {
    return state;
  }

  // Encrypted RichText notes are explicitly unsupported in v1 (fail-closed).
  if (p_buffer.isEncrypted()) {
    state.encrypted = true;
    state.readOnly = true;
    state.valid = false;
    return state;
  }

  // Enforce UTF-8 so saved bytes always agree with <meta charset="utf-8">.
  if (p_buffer.encoding().compare(QLatin1String("UTF-8"), Qt::CaseInsensitive) != 0) {
    p_buffer.setEncoding(QStringLiteral("UTF-8"));
  }

  VxCoreError err = VXCORE_OK;
  const QByteArray raw = p_buffer.getContentRaw(&err);
  if (err != VXCORE_OK) {
    state.readOnly = true;
    state.valid = false;
    return state;
  }

  state.html = QString::fromUtf8(raw);
  state.readOnly = p_buffer.isReadOnly();
  state.modified = p_buffer.isModified();
  state.revision = p_buffer.getRevision();
  state.valid = true;
  return state;
}

int RichTextViewWindowController::persistZoomDelta(int p_delta) {
  auto *configMgr = m_services.get<ConfigMgr2>();
  if (configMgr) {
    configMgr->getSessionConfig().setRichTextEditorZoomDelta(p_delta);
  }
  m_richTextZoomDelta = p_delta;
  return p_delta;
}

QString RichTextViewWindowController::importImageFile(Buffer2 &p_buffer,
                                                      const QString &p_sourcePath,
                                                      QString *p_error) {
  if (!p_buffer.isValid() || p_buffer.isEncrypted() || p_buffer.isReadOnly()) {
    if (p_error) {
      *p_error = tr("Cannot insert image into a read-only or unavailable note.");
    }
    return QString();
  }

  const QFileInfo fi(p_sourcePath);
  if (!fi.exists() || !fi.isFile()) {
    if (p_error) {
      *p_error = tr("Image file does not exist: %1").arg(p_sourcePath);
    }
    return QString();
  }
  if (fi.size() <= 0 || fi.size() > c_maxImageFileBytes) {
    if (p_error) {
      *p_error = tr("Image file is empty or exceeds the 32 MiB limit.");
    }
    return QString();
  }

  const QString relPath = p_buffer.insertAsset(p_sourcePath);
  if (relPath.isEmpty() && p_error) {
    *p_error = tr("Failed to import image asset.");
  }
  return relPath;
}

QString RichTextViewWindowController::importImageData(Buffer2 &p_buffer, const QByteArray &p_data,
                                                      const QString &p_suggestedName,
                                                      QString *p_error) {
  if (!p_buffer.isValid() || p_buffer.isEncrypted() || p_buffer.isReadOnly()) {
    if (p_error) {
      *p_error = tr("Cannot insert image into a read-only or unavailable note.");
    }
    return QString();
  }

  if (p_data.isEmpty() || p_data.size() > c_maxImageFileBytes) {
    if (p_error) {
      *p_error = tr("Image data is empty or exceeds the 32 MiB limit.");
    }
    return QString();
  }

  QString name = p_suggestedName.trimmed();
  if (name.isEmpty()) {
    name = QStringLiteral("image_%1.png")
               .arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMddHHmmsszzz")));
  }
  const QString relPath = p_buffer.insertAssetRaw(name, p_data);
  if (relPath.isEmpty() && p_error) {
    *p_error = tr("Failed to import image asset.");
  }
  return relPath;
}

bool RichTextViewWindowController::rollbackImportedAsset(Buffer2 &p_buffer,
                                                         const QString &p_relativePath) {
  if (!p_buffer.isValid() || p_relativePath.isEmpty()) {
    return false;
  }
  return p_buffer.deleteAsset(p_relativePath);
}

QString RichTextViewWindowController::buildImageDataUri(const QByteArray &p_data,
                                                        QString *p_error) {
  QByteArray fmt;
  const QImage img = decodeBoundedImage(p_data, &fmt);
  if (img.isNull()) {
    if (p_error) {
      *p_error = tr("Unsupported or invalid image data (only passive raster images up to 32 MiB "
                    "are supported).");
    }
    return QString();
  }
  return QStringLiteral("data:%1;base64,%2")
      .arg(mimeTypeForRasterFormat(fmt), QString::fromLatin1(p_data.toBase64()));
}

QString RichTextViewWindowController::buildImageDataUriFromFile(const QString &p_sourcePath,
                                                                QString *p_error) {
  const QFileInfo fi(p_sourcePath);
  if (!fi.exists() || !fi.isFile() || fi.size() <= 0 || fi.size() > c_maxImageFileBytes) {
    if (p_error) {
      *p_error = tr("Image file is missing, empty, or exceeds the 32 MiB limit.");
    }
    return QString();
  }
  QFile file(p_sourcePath);
  if (!file.open(QIODevice::ReadOnly)) {
    if (p_error) {
      *p_error = tr("Failed to read image file: %1").arg(p_sourcePath);
    }
    return QString();
  }
  const QByteArray bytes = file.read(c_maxImageFileBytes + 1);
  if (bytes.size() > c_maxImageFileBytes) {
    if (p_error) {
      *p_error = tr("Image file exceeds the 32 MiB limit.");
    }
    return QString();
  }
  return buildImageDataUri(bytes, p_error);
}

QVariant RichTextViewWindowController::loadImageResource(const QString &p_resourceBasePath,
                                                         bool p_encrypted, int p_type,
                                                         const QUrl &p_url) {
  if (p_encrypted || p_type != QTextDocument::ImageResource || p_resourceBasePath.isEmpty() ||
      !p_url.isValid()) {
    return QVariant();
  }

  // Accept ONLY opaque note-relative URLs: "vxnote://note/<relpath>".
  const QUrl base = vte::VRichTextEditor::opaqueResourceBaseUrl();
  if (p_url.scheme().compare(base.scheme(), Qt::CaseInsensitive) != 0 ||
      p_url.host().compare(base.host(), Qt::CaseInsensitive) != 0) {
    return QVariant();
  }

  QString relPath = p_url.path(QUrl::FullyDecoded);
  if (relPath.startsWith(QLatin1Char('/'))) {
    relPath.remove(0, 1);
  }
  if (hasUnsafeRelativeSegments(relPath)) {
    return QVariant();
  }

  const QString canonicalBase = QFileInfo(p_resourceBasePath).canonicalFilePath();
  if (canonicalBase.isEmpty()) {
    return QVariant();
  }

  const QString candidatePath = QDir(canonicalBase).filePath(relPath);
  const QFileInfo candidateInfo(candidatePath);
  if (!candidateInfo.exists() || !candidateInfo.isFile()) {
    return QVariant();
  }

  const QString canonicalCandidate = candidateInfo.canonicalFilePath();
  if (!isPathStrictlyInside(canonicalBase, canonicalCandidate)) {
    return QVariant();
  }

  if (candidateInfo.size() <= 0 || candidateInfo.size() > c_maxImageFileBytes) {
    return QVariant();
  }

  QFile file(canonicalCandidate);
  if (!file.open(QIODevice::ReadOnly)) {
    return QVariant();
  }
  const QByteArray bytes = file.read(c_maxImageFileBytes + 1);
  if (bytes.size() > c_maxImageFileBytes) {
    return QVariant();
  }

  const QImage img = decodeBoundedImage(bytes);
  return img.isNull() ? QVariant() : QVariant::fromValue(img);
}

QVariant RichTextViewWindowController::loadImageResource(const Buffer2 &p_buffer, int p_type,
                                                         const QUrl &p_url) {
  if (!p_buffer.isValid() || p_buffer.isEncrypted()) {
    return QVariant();
  }
  // Always resolve strictly against the note's own resource base directory with
  // canonical containment and pre-read 32 MiB size check (never notebook-root
  // resolution or unbounded reads).
  return loadImageResource(p_buffer.getResourceBasePath(), p_buffer.isEncrypted(), p_type, p_url);
}

bool RichTextViewWindowController::openInternalFile(const QString &p_filePath,
                                                    const QString &p_anchor,
                                                    const FileOpenSettings &p_settings) const {
  if (p_filePath.isEmpty()) {
    return false;
  }
  auto *bufferSvc = m_services.get<BufferService>();
  if (!bufferSvc) {
    return false;
  }
  FileOpenSettings settings = p_settings;
  settings.m_anchor = p_anchor;
  NodeIdentifier nodeId;
  if (auto *nbSvc = m_services.get<NotebookCoreService>()) {
    const QJsonObject resolved = nbSvc->resolvePathToNotebook(p_filePath);
    if (!resolved.isEmpty()) {
      nodeId.notebookId = resolved.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString();
      nodeId.relativePath = resolved.value(QStringLiteral("relativePath")).toString();
    }
  }
  if (!nodeId.isValid()) {
    nodeId.relativePath = p_filePath;
  }
  return bufferSvc->openBuffer(nodeId, settings).isValid();
}

bool RichTextViewWindowController::openRegisteredLink(const Buffer2 &p_buffer,
                                                      const QString &p_href,
                                                      const FileOpenSettings &p_settings) {
  if (!p_buffer.isValid() || p_buffer.isEncrypted() || !m_noteLinkController) {
    return false;
  }
  const QString destination = p_href.trimmed();
  if (destination.isEmpty()) {
    return false;
  }
  return m_noteLinkController->openRegisteredLink(p_buffer, destination, p_settings);
}

RichTextViewWindowController::ResolvedLink
RichTextViewWindowController::resolveLink(const QString &p_href,
                                          const QString &p_resourceBasePath) {
  ResolvedLink result;
  const QString trimmed = p_href.trimmed();
  if (trimmed.isEmpty()) {
    return result;
  }

  const QUrl parsed(trimmed);
  const QString scheme = parsed.scheme().toLower();
#ifdef Q_OS_WIN
  const bool isDrivePath =
      scheme.size() == 1 && trimmed.size() > 2 && trimmed.at(1) == QLatin1Char(':');
#else
  const bool isDrivePath = false;
#endif
  const bool isUncPath =
      trimmed.startsWith(QLatin1String("//")) || trimmed.startsWith(QLatin1String("\\\\"));
  if (!scheme.isEmpty() && !isDrivePath) {
    result.action = LinkAction::OpenExternalUrl;
    result.externalUrl = parsed;
    return result;
  }
  if (isUncPath) {
    // Never strip the UNC host via QUrl::path() and resolve against the local base dir.
    const QUrl uncUrl = QUrl::fromUserInput(trimmed);
    if (uncUrl.isValid() && !uncUrl.scheme().isEmpty()) {
      result.action = LinkAction::OpenExternalUrl;
      result.externalUrl = uncUrl;
    }
    return result;
  }

  const QString decodedFragment = parsed.fragment(QUrl::FullyDecoded);
  const qsizetype hashIdx = trimmed.indexOf(QLatin1Char('#'));
  const QString rawPath = hashIdx >= 0 ? trimmed.left(hashIdx) : trimmed;
  const QString decodedPath =
      isDrivePath ? QUrl::fromPercentEncoding(rawPath.toUtf8()) : parsed.path(QUrl::FullyDecoded);
  if (!isDrivePath && decodedPath.isEmpty() && parsed.query().isEmpty() && parsed.hasFragment()) {
    if (!decodedFragment.isEmpty()) {
      result.action = LinkAction::ScrollToAnchor;
      result.fragment = decodedFragment;
    }
    return result;
  }

  if (!decodedPath.isEmpty() && (isDrivePath || !p_resourceBasePath.isEmpty())) {
    const auto resolveCandidate = [&](const QString &p_candidatePath) -> bool {
      const QString fullPath =
          isDrivePath ? p_candidatePath : QDir(p_resourceBasePath).filePath(p_candidatePath);
      const QFileInfo fi(fullPath);
      if (fi.exists() && fi.isFile()) {
        result.action = LinkAction::OpenInternalFile;
        result.targetPath = fi.absoluteFilePath();
        result.fragment = decodedFragment;
        return true;
      }
      return false;
    };
    if (resolveCandidate(decodedPath)) {
      return result;
    }
    // Fallback for literal '%' filenames when decoded path does not exist.
    if (rawPath != decodedPath && !rawPath.isEmpty() && resolveCandidate(rawPath)) {
      return result;
    }
  }
  const QUrl userUrl = QUrl::fromUserInput(trimmed);
  if (userUrl.isValid() && !userUrl.scheme().isEmpty()) {
    result.action = LinkAction::OpenExternalUrl;
    result.externalUrl = userUrl;
  }
  return result;
}

bool RichTextViewWindowController::navigateToLinkAnchor(const QTextDocument *p_document,
                                                        const QString &p_anchor, int *p_outStart,
                                                        int *p_outEnd) {
  if (p_outStart) {
    *p_outStart = -1;
  }
  if (p_outEnd) {
    *p_outEnd = -1;
  }
  if (!p_document || !p_anchor.startsWith(QLatin1String("vhtml-link:"))) {
    return false;
  }
  const auto runs = extractRichTextLinkRuns(p_document);
  for (const auto &run : runs) {
    if (run.m_anchor == p_anchor) {
      if (p_outStart) {
        *p_outStart = run.m_start;
      }
      if (p_outEnd) {
        *p_outEnd = run.m_end;
      }
      return true;
    }
  }
  return false;
}

namespace {
int richHeadingSizeAdjustment(int p_level) {
  switch (p_level) {
  case 1:
    return 3;
  case 2:
    return 2;
  case 3:
    return 1;
  case 4:
    return 0;
  case 5:
  case 6:
    return -1;
  default:
    return 0;
  }
}

QTextCharFormat headingCharFormatForLevel(int p_level) {
  QTextCharFormat fmt;
  if (p_level > 0) {
    fmt.setFontWeight(QFont::Bold);
    fmt.setProperty(QTextFormat::FontSizeAdjustment, richHeadingSizeAdjustment(p_level));
  } else {
    fmt.setFontWeight(QFont::Normal);
    fmt.setProperty(QTextFormat::FontSizeAdjustment, 0);
  }
  return fmt;
}

void applyHeadingLevelToBlock(QTextCursor &p_edit, const QTextBlock &p_block, int p_level) {
  if (!p_block.isValid()) {
    return;
  }
  QTextBlockFormat bfmt = p_block.blockFormat();
  bfmt.setHeadingLevel(p_level);
  const QTextCharFormat charFmt = headingCharFormatForLevel(p_level);
  p_edit.setPosition(p_block.position());
  p_edit.setBlockFormat(bfmt);
  p_edit.mergeBlockCharFormat(charFmt);
  const int textLen = p_block.length() - 1;
  if (textLen > 0) {
    p_edit.setPosition(p_block.position());
    p_edit.setPosition(p_block.position() + textLen, QTextCursor::KeepAnchor);
    p_edit.mergeCharFormat(charFmt);
  }
}

bool isValidOutlineTopic(const QString &p_topic) {
  for (const QChar ch : p_topic) {
    if (ch == QLatin1Char('\n') || ch == QLatin1Char('\r') || ch == QChar::ParagraphSeparator ||
        ch == QChar::LineSeparator) {
      return false;
    }
  }
  return true;
}

bool isBlockInRootFrame(QTextDocument *p_document, const QTextBlock &p_block) {
  if (!p_document || !p_block.isValid()) {
    return false;
  }
  QTextCursor cur(p_block);
  return cur.currentFrame() == p_document->rootFrame();
}
} // namespace

QVector<RichTextViewWindowController::OutlineHeading>
RichTextViewWindowController::extractOutlineHeadings(QTextDocument *p_document,
                                                     quint64 *p_nextAnchorId) {
  QVector<OutlineHeading> headings;
  if (!p_document) {
    return headings;
  }

  for (QTextBlock b = p_document->firstBlock(); b.isValid(); b = b.next()) {
    const QTextBlockFormat bfmt = b.blockFormat();
    if (vte::VRichTextEditor::isCodeBlockFormat(bfmt)) {
      continue;
    }
    const int level = bfmt.headingLevel();
    if (level < 1 || level > 6) {
      continue;
    }
    QString name = b.text();
    name.replace(QChar::LineSeparator, QLatin1Char(' '));
    name = name.trimmed();
    OutlineHeading item;
    item.name = name;
    item.level = level;
    item.blockNumber = b.blockNumber();
    item.startPos = b.position();
    item.endPos = b.position() + b.length() - 1;
    item.inRootFrame = isBlockInRootFrame(p_document, b);
    if (p_nextAnchorId) {
      const quint64 id = (*p_nextAnchorId)++;
      if (auto *data = vte::TextBlockData::get(b)) {
        data->addFloatingAnchorId(id);
        item.anchorId = id;
      }
    }
    headings.append(item);
  }
  return headings;
}

int RichTextViewWindowController::findCurrentHeadingIndex(const QVector<OutlineHeading> &p_headings,
                                                          int p_cursorBlockNumber) {
  if (p_headings.isEmpty() || p_cursorBlockNumber < 0) {
    return -1;
  }
  int idx = -1;
  for (int i = 0; i < p_headings.size(); ++i) {
    if (p_headings.at(i).blockNumber <= p_cursorBlockNumber) {
      idx = i;
    } else {
      break;
    }
  }
  return idx;
}

RichTextViewWindowController::RichTextHeadingEditResult
RichTextViewWindowController::renameOutlineHeading(QTextDocument *p_document,
                                                   const QVector<OutlineHeading> &p_headings,
                                                   int p_headingIndex, const QString &p_topic,
                                                   int p_cursorPosition, int p_cursorAnchor,
                                                   int p_selectionStart, int p_selectionEnd) {
  RichTextHeadingEditResult result;
  result.cursorPosition = p_cursorPosition;
  result.cursorAnchor = p_cursorAnchor;
  result.selectionStart = p_selectionStart;
  result.selectionEnd = p_selectionEnd;
  if (!p_document || p_headingIndex < 0 || p_headingIndex >= p_headings.size() ||
      !isValidOutlineTopic(p_topic)) {
    return result;
  }
  const auto &target = p_headings.at(p_headingIndex);
  if (!target.inRootFrame) {
    return result;
  }
  const QTextBlock block = p_document->findBlockByNumber(target.blockNumber);
  if (!block.isValid() || block.position() != target.startPos ||
      block.blockFormat().headingLevel() != target.level ||
      vte::VRichTextEditor::isCodeBlockFormat(block.blockFormat()) ||
      !isBlockInRootFrame(p_document, block)) {
    return result;
  }
  const QString trimmedTopic = p_topic.trimmed();
  if (target.name == trimmedTopic && block.text() == p_topic) {
    return result;
  }

  QVector<QTextCursor> trackedHeadings;
  trackedHeadings.reserve(p_headings.size());
  for (const auto &h : p_headings) {
    QTextCursor tc(p_document);
    tc.setPosition(qBound(0, h.startPos, qMax(0, p_document->characterCount() - 1)));
    tc.setKeepPositionOnInsert(true);
    trackedHeadings.append(tc);
  }
  const int maxPos = qMax(0, p_document->characterCount() - 1);
  QTextCursor trackedPos(p_document);
  trackedPos.setPosition(qBound(0, p_cursorPosition, maxPos));
  QTextCursor trackedAnchor(p_document);
  trackedAnchor.setPosition(qBound(0, p_cursorAnchor, maxPos));
  QTextCursor trackedSelStart(p_document);
  QTextCursor trackedSelEnd(p_document);
  const bool hasSel = p_selectionStart >= 0 && p_selectionEnd > p_selectionStart;
  if (hasSel) {
    trackedSelStart.setPosition(qBound(0, p_selectionStart, maxPos));
    trackedSelEnd.setPosition(qBound(0, p_selectionEnd, maxPos));
  }

  const int blockStart = block.position();
  const int blockEnd = block.position() + block.length() - 1;
  QTextCharFormat charFmt = block.charFormat();
  if (block.length() > 1) {
    QTextCursor sample(p_document);
    sample.setPosition(blockStart + 1);
    charFmt = sample.charFormat();
  } else {
    charFmt.merge(headingCharFormatForLevel(target.level));
  }

  QTextCursor edit(p_document);
  edit.beginEditBlock();
  edit.setPosition(blockStart);
  edit.setPosition(blockEnd, QTextCursor::KeepAnchor);
  edit.insertText(p_topic, charFmt);
  edit.endEditBlock();

  result.changed = true;
  result.cursorPosition = trackedPos.position();
  result.cursorAnchor = trackedAnchor.position();
  if (hasSel && trackedSelEnd.position() > trackedSelStart.position()) {
    result.selectionStart = trackedSelStart.position();
    result.selectionEnd = trackedSelEnd.position();
  } else {
    result.selectionStart = -1;
    result.selectionEnd = -1;
  }
  result.headingPositions.reserve(trackedHeadings.size());
  for (const auto &tc : trackedHeadings) {
    result.headingPositions.append(tc.position());
  }
  return result;
}

RichTextViewWindowController::RichTextHeadingEditResult
RichTextViewWindowController::insertOutlineHeading(
    QTextDocument *p_document, const QVector<OutlineHeading> &p_headings, int p_beforeHeadingIndex,
    int p_parentHeadingIndex, int p_level, const QString &p_topic, int p_cursorPosition,
    int p_cursorAnchor, int p_selectionStart, int p_selectionEnd) {
  RichTextHeadingEditResult result;
  result.cursorPosition = p_cursorPosition;
  result.cursorAnchor = p_cursorAnchor;
  result.selectionStart = p_selectionStart;
  result.selectionEnd = p_selectionEnd;
  if (!p_document || p_beforeHeadingIndex < -1 || p_beforeHeadingIndex >= p_headings.size() ||
      p_parentHeadingIndex < -1 || p_parentHeadingIndex >= p_headings.size() || p_level < 1 ||
      p_level > 6 || !isValidOutlineTopic(p_topic)) {
    return result;
  }
  if (p_beforeHeadingIndex >= 0 && !p_headings.at(p_beforeHeadingIndex).inRootFrame) {
    return result;
  }
  if (p_parentHeadingIndex >= 0 && !p_headings.at(p_parentHeadingIndex).inRootFrame) {
    return result;
  }

  // Structural placement validation (mirrors OutlineSectionEditor::insertHeading):
  // verify the actual parent immediately preceding the insertion point matches
  // p_parentHeadingIndex and that the following heading is not deeper than p_level
  // (which would silently adopt it as a child of the new heading).
  const int before = p_beforeHeadingIndex < 0 ? p_headings.size() : p_beforeHeadingIndex;
  int actualParent = -1;
  for (int i = before - 1; i >= 0; --i) {
    if (p_headings.at(i).level < p_level) {
      actualParent = i;
      break;
    }
  }
  if (actualParent != p_parentHeadingIndex ||
      (before < p_headings.size() && p_headings.at(before).level > p_level)) {
    return result;
  }

  QTextBlock beforeBlock;
  if (before < p_headings.size()) {
    beforeBlock = p_document->findBlockByNumber(p_headings.at(before).blockNumber);
    if (!beforeBlock.isValid() || beforeBlock.position() != p_headings.at(before).startPos ||
        !isBlockInRootFrame(p_document, beforeBlock)) {
      return result;
    }
  }

  const int maxPos = qMax(0, p_document->characterCount() - 1);
  QVector<QTextCursor> trackedHeadings;
  trackedHeadings.reserve(p_headings.size());
  for (const auto &h : p_headings) {
    QTextCursor tc(p_document);
    tc.setPosition(qBound(0, h.startPos, maxPos));
    tc.setKeepPositionOnInsert(false);
    trackedHeadings.append(tc);
  }
  QTextCursor trackedPos(p_document);
  trackedPos.setPosition(qBound(0, p_cursorPosition, maxPos));
  QTextCursor trackedAnchor(p_document);
  trackedAnchor.setPosition(qBound(0, p_cursorAnchor, maxPos));
  QTextCursor trackedSelStart(p_document);
  QTextCursor trackedSelEnd(p_document);
  const bool hasSel = p_selectionStart >= 0 && p_selectionEnd > p_selectionStart;
  if (hasSel) {
    trackedSelStart.setPosition(qBound(0, p_selectionStart, maxPos));
    trackedSelEnd.setPosition(qBound(0, p_selectionEnd, maxPos));
  }

  QTextBlockFormat headingBlockFmt;
  headingBlockFmt.setHeadingLevel(p_level);
  const QTextCharFormat headingCharFmt = headingCharFormatForLevel(p_level);

  int insertedStartPos = -1;
  QTextCursor edit(p_document);
  edit.beginEditBlock();
  if (beforeBlock.isValid()) {
    const QTextBlockFormat origBeforeFmt = beforeBlock.blockFormat();
    const QTextCharFormat origBeforeCharFmt = beforeBlock.charFormat();
    insertedStartPos = beforeBlock.position();
    edit.setPosition(insertedStartPos);
    edit.insertBlock(origBeforeFmt, origBeforeCharFmt);
    // The new block is at insertedStartPos; original beforeBlock shifted down by 1.
    edit.setPosition(insertedStartPos);
    edit.setBlockFormat(headingBlockFmt);
    edit.setBlockCharFormat(headingCharFmt);
    if (!p_topic.isEmpty()) {
      edit.insertText(p_topic, headingCharFmt);
    }
  } else {
    const QTextBlock lastBlk = p_document->lastBlock();
    edit.setPosition(lastBlk.position() + lastBlk.length() - 1);
    edit.insertBlock(headingBlockFmt, headingCharFmt);
    insertedStartPos = edit.block().position();
    if (!p_topic.isEmpty()) {
      edit.insertText(p_topic, headingCharFmt);
    }
  }
  edit.endEditBlock();

  result.changed = true;
  result.cursorPosition = trackedPos.position();
  result.cursorAnchor = trackedAnchor.position();
  if (hasSel && trackedSelEnd.position() > trackedSelStart.position()) {
    result.selectionStart = trackedSelStart.position();
    result.selectionEnd = trackedSelEnd.position();
  } else {
    result.selectionStart = -1;
    result.selectionEnd = -1;
  }
  result.headingPositions.reserve(trackedHeadings.size() + 1);
  for (const auto &tc : trackedHeadings) {
    result.headingPositions.append(tc.position());
  }
  result.headingPositions.append(insertedStartPos);
  return result;
}

RichTextViewWindowController::RichTextHeadingEditResult
RichTextViewWindowController::moveOutlineHeadingSection(QTextDocument *p_document,
                                                        const QVector<OutlineHeading> &p_headings,
                                                        int p_sourceHeadingIndex,
                                                        int p_beforeHeadingIndex, int p_targetLevel,
                                                        int p_cursorPosition, int p_cursorAnchor,
                                                        int p_selectionStart, int p_selectionEnd) {
  RichTextHeadingEditResult result;
  result.cursorPosition = p_cursorPosition;
  result.cursorAnchor = p_cursorAnchor;
  result.selectionStart = p_selectionStart;
  result.selectionEnd = p_selectionEnd;
  if (!p_document || p_sourceHeadingIndex < 0 || p_sourceHeadingIndex >= p_headings.size() ||
      p_beforeHeadingIndex < -1 || p_beforeHeadingIndex >= p_headings.size() || p_targetLevel < 1 ||
      p_targetLevel > 6) {
    return result;
  }

  const int sourceLevel = p_headings.at(p_sourceHeadingIndex).level;
  int sourceEndHeading = p_sourceHeadingIndex + 1;
  while (sourceEndHeading < p_headings.size() &&
         p_headings.at(sourceEndHeading).level > sourceLevel) {
    ++sourceEndHeading;
  }
  if (p_beforeHeadingIndex >= p_sourceHeadingIndex && p_beforeHeadingIndex < sourceEndHeading) {
    return result;
  }

  // Validate every heading in the moved subtree AND the terminating boundary heading
  // (so a section cannot end inside a table cell!) AND the destination heading are all
  // in rootFrame() with valid shifted levels.
  const int levelDelta = p_targetLevel - sourceLevel;
  for (int i = p_sourceHeadingIndex; i < sourceEndHeading; ++i) {
    if (!p_headings.at(i).inRootFrame) {
      return result;
    }
    const int shifted = p_headings.at(i).level + levelDelta;
    if (shifted < 1 || shifted > 6) {
      return result;
    }
  }
  if (sourceEndHeading < p_headings.size() && !p_headings.at(sourceEndHeading).inRootFrame) {
    return result;
  }
  if (p_beforeHeadingIndex >= 0 && !p_headings.at(p_beforeHeadingIndex).inRootFrame) {
    return result;
  }

  const QTextBlock sourceFirstBlock =
      p_document->findBlockByNumber(p_headings.at(p_sourceHeadingIndex).blockNumber);
  if (!sourceFirstBlock.isValid() ||
      sourceFirstBlock.position() != p_headings.at(p_sourceHeadingIndex).startPos ||
      !isBlockInRootFrame(p_document, sourceFirstBlock)) {
    return result;
  }

  QTextBlock sectionLastBlock;
  if (sourceEndHeading < p_headings.size()) {
    const QTextBlock nextHeadingBlock =
        p_document->findBlockByNumber(p_headings.at(sourceEndHeading).blockNumber);
    if (!nextHeadingBlock.isValid() ||
        nextHeadingBlock.position() != p_headings.at(sourceEndHeading).startPos ||
        !isBlockInRootFrame(p_document, nextHeadingBlock)) {
      return result;
    }
    sectionLastBlock = nextHeadingBlock.previous();
  } else {
    sectionLastBlock = p_document->lastBlock();
  }
  if (!sectionLastBlock.isValid() ||
      sectionLastBlock.blockNumber() < sourceFirstBlock.blockNumber()) {
    return result;
  }

  // Reject if the section's last block is inside a child frame (e.g. a table at the
  // end of the section with no trailing root block) without complete frame containment:
  // if sectionLastBlock is in a child frame, expand to the frame's lastPosition if and
  // only if the entire child frame starts >= sourceFirstBlock.position().
  const int sectionStartPos = sourceFirstBlock.position();
  int sectionEndPos = sectionLastBlock.position() + sectionLastBlock.length() - 1;
  {
    QTextCursor endCheck(sectionLastBlock);
    QTextFrame *endFrame = endCheck.currentFrame();
    if (endFrame && endFrame != p_document->rootFrame()) {
      while (endFrame->parentFrame() && endFrame->parentFrame() != p_document->rootFrame()) {
        endFrame = endFrame->parentFrame();
      }
      if (endFrame->firstPosition() < sectionStartPos || endFrame->lastPosition() > sectionEndPos) {
        return result;
      }
    }
  }

  QTextBlock destBeforeBlock;
  if (p_beforeHeadingIndex >= 0) {
    destBeforeBlock =
        p_document->findBlockByNumber(p_headings.at(p_beforeHeadingIndex).blockNumber);
    if (!destBeforeBlock.isValid() ||
        destBeforeBlock.position() != p_headings.at(p_beforeHeadingIndex).startPos ||
        !isBlockInRootFrame(p_document, destBeforeBlock)) {
      return result;
    }
  }

  // No-op check: already at the target position with no level change.
  const bool samePosition = (p_beforeHeadingIndex == sourceEndHeading) ||
                            (p_beforeHeadingIndex == -1 && sourceEndHeading == p_headings.size());
  if (samePosition && levelDelta == 0) {
    return result;
  }

  // Build expected post-move heading order (indices into p_headings) so we can map
  // re-extracted heading positions back to input heading order.
  QVector<int> order;
  order.reserve(p_headings.size());
  for (int i = 0; i < p_headings.size(); ++i) {
    order.append(i);
  }
  int destOrderIdx = p_beforeHeadingIndex < 0 ? order.size() : p_beforeHeadingIndex;
  if (destOrderIdx < p_sourceHeadingIndex) {
    std::rotate(order.begin() + destOrderIdx, order.begin() + p_sourceHeadingIndex,
                order.begin() + sourceEndHeading);
  } else if (destOrderIdx > sourceEndHeading) {
    std::rotate(order.begin() + p_sourceHeadingIndex, order.begin() + sourceEndHeading,
                order.begin() + destOrderIdx);
  }

  // Record offsets for cursor/anchor/selection relative to the moved section if inside it,
  // or as live QTextCursors if outside it.
  const int maxPos = qMax(0, p_document->characterCount() - 1);
  auto clampPos = [maxPos](int p) { return qBound(0, p, maxPos); };
  const int origPos = clampPos(p_cursorPosition);
  const int origAnchor = clampPos(p_cursorAnchor);
  const bool hasSel = p_selectionStart >= 0 && p_selectionEnd > p_selectionStart;
  const int origSelStart = hasSel ? clampPos(p_selectionStart) : -1;
  const int origSelEnd = hasSel ? clampPos(p_selectionEnd) : -1;

  const bool posInSection = (origPos >= sectionStartPos && origPos <= sectionEndPos);
  const bool anchorInSection = (origAnchor >= sectionStartPos && origAnchor <= sectionEndPos);
  const bool selStartInSection =
      hasSel && (origSelStart >= sectionStartPos && origSelStart <= sectionEndPos);
  const bool selEndInSection =
      hasSel && (origSelEnd >= sectionStartPos && origSelEnd <= sectionEndPos);

  QTextCursor trackedPos(p_document);
  trackedPos.setPosition(origPos);
  QTextCursor trackedAnchor(p_document);
  trackedAnchor.setPosition(origAnchor);
  QTextCursor trackedSelStart(p_document);
  QTextCursor trackedSelEnd(p_document);
  if (hasSel) {
    trackedSelStart.setPosition(origSelStart);
    trackedSelEnd.setPosition(origSelEnd);
  }

  // Track destination block across removal of the source section.
  QTextCursor destTracker(p_document);
  if (destBeforeBlock.isValid()) {
    destTracker.setPosition(destBeforeBlock.position());
    destTracker.setKeepPositionOnInsert(false);
  }

  QTextCursor edit(p_document);
  edit.beginEditBlock();

  int insertedStartPos = sectionStartPos;
  int insertedEndPos = sectionEndPos;
  if (!samePosition) {
    // Capture the entire section as a rich QTextDocumentFragment.
    QTextCursor grab(p_document);
    grab.setPosition(sectionStartPos);
    grab.setPosition(sectionEndPos, QTextCursor::KeepAnchor);
    const QTextDocumentFragment fragment(grab);
    const QTextBlockFormat firstMovedBlockFmt = sourceFirstBlock.blockFormat();

    // Remove the source section including its owning paragraph separator.
    // When moving the final section and the preceding block belongs to a child frame
    // (e.g. a table), position sectionStartPos - 1 is the table's closing frame delimiter;
    // selecting across it would expand Qt's cursor to delete the entire table! In that case
    // clear the root paragraph in place (leaving the required empty trailing root block
    // after the table) rather than crossing the frame boundary.
    const int docEnd = p_document->characterCount() - 1;
    if (sectionEndPos < docEnd) {
      const QTextBlock nextBlk = sectionLastBlock.next();
      if (isBlockInRootFrame(p_document, nextBlk)) {
        const QTextBlockFormat nextFmt = nextBlk.blockFormat();
        edit.setPosition(sectionStartPos);
        edit.setPosition(sectionEndPos + 1, QTextCursor::KeepAnchor);
        edit.removeSelectedText();
        edit.setPosition(sectionStartPos);
        edit.setBlockFormat(nextFmt);
      } else {
        // Trailing neighbor is a child frame (table): remove section content without
        // crossing the frame-opening delimiter, resetting the surviving root block to normal.
        edit.setPosition(sectionStartPos);
        edit.setPosition(sectionEndPos, QTextCursor::KeepAnchor);
        edit.removeSelectedText();
        edit.setPosition(sectionStartPos);
        edit.setBlockFormat(QTextBlockFormat());
        edit.setBlockCharFormat(QTextCharFormat());
      }
    } else if (sectionStartPos > 0) {
      const QTextBlock prevBlk = sourceFirstBlock.previous();
      if (isBlockInRootFrame(p_document, prevBlk)) {
        const QTextBlockFormat prevFmt = prevBlk.blockFormat();
        edit.setPosition(sectionStartPos - 1);
        edit.setPosition(sectionEndPos, QTextCursor::KeepAnchor);
        edit.removeSelectedText();
        edit.setPosition(sectionStartPos - 1);
        edit.setBlockFormat(prevFmt);
      } else {
        // Preceding block is inside a child frame (table): clear the trailing root
        // blocks without touching sectionStartPos - 1 (the table's closing delimiter).
        edit.setPosition(sectionStartPos);
        edit.setPosition(sectionEndPos, QTextCursor::KeepAnchor);
        edit.removeSelectedText();
        edit.setPosition(sectionStartPos);
        edit.setBlockFormat(QTextBlockFormat());
        edit.setBlockCharFormat(QTextCharFormat());
      }
    } else {
      // Entire document is the section (should have been caught by samePosition).
      edit.endEditBlock();
      return result;
    }

    // Insert fragment at destination.
    // Always restore firstMovedBlockFmt on the leading inserted block (for BOTH
    // single-block and multi-block sections) while recording insertedEndPos FIRST,
    // because QTextDocumentFragment copied from a nonzero source position drops
    // its leading block's QTextBlockFormat on insertFragment().
    if (destBeforeBlock.isValid()) {
      const QTextBlock targetBlk = destTracker.block();
      const QTextBlockFormat targetOrigFmt = targetBlk.blockFormat();
      const QTextCharFormat targetOrigCharFmt = targetBlk.charFormat();
      insertedStartPos = targetBlk.position();
      edit.setPosition(insertedStartPos);
      edit.insertBlock(targetOrigFmt, targetOrigCharFmt);
      edit.setPosition(insertedStartPos);
      edit.setBlockFormat(firstMovedBlockFmt);
      edit.insertFragment(fragment);
      insertedEndPos = edit.position();
      edit.setPosition(insertedStartPos);
      edit.setBlockFormat(firstMovedBlockFmt);
    } else {
      const QTextBlock lastBlk = p_document->lastBlock();
      edit.setPosition(lastBlk.position() + lastBlk.length() - 1);
      edit.insertBlock(firstMovedBlockFmt);
      insertedStartPos = edit.block().position();
      edit.insertFragment(fragment);
      insertedEndPos = edit.position();
      edit.setPosition(insertedStartPos);
      edit.setBlockFormat(firstMovedBlockFmt);
    }
  }

  // Apply levelDelta ONLY when the level actually changed so pure reordering
  // preserves custom non-bold / custom-sized heading formatting.
  if (levelDelta != 0) {
    const QTextBlock endBlk = p_document->findBlock(insertedEndPos);
    for (QTextBlock b = p_document->findBlock(insertedStartPos); b.isValid(); b = b.next()) {
      const QTextBlockFormat bfmt = b.blockFormat();
      if (!vte::VRichTextEditor::isCodeBlockFormat(bfmt) && bfmt.headingLevel() >= 1 &&
          bfmt.headingLevel() <= 6 && isBlockInRootFrame(p_document, b)) {
        const int newLevel = qBound(1, bfmt.headingLevel() + levelDelta, 6);
        applyHeadingLevelToBlock(edit, b, newLevel);
      }
      if (b == endBlk) {
        break;
      }
    }
  }

  edit.endEditBlock();

  // Re-extract headings in document order and map back to input heading order.
  const auto afterHeadings = extractOutlineHeadings(p_document);
  if (afterHeadings.size() != order.size()) {
    // Structural mismatch: undo atomically and fail closed.
    p_document->undo();
    return result;
  }
  result.headingPositions.resize(p_headings.size());
  for (int i = 0; i < order.size(); ++i) {
    result.headingPositions[order.at(i)] = afterHeadings.at(i).startPos;
  }

  const int newMaxPos = qMax(0, p_document->characterCount() - 1);
  auto mapMovedPos = [&](int p_orig, bool p_inSection, const QTextCursor &p_tracked) {
    if (p_inSection) {
      return qBound(0, insertedStartPos + (p_orig - sectionStartPos), newMaxPos);
    }
    return qBound(0, p_tracked.position(), newMaxPos);
  };
  result.changed = true;
  result.cursorPosition = mapMovedPos(origPos, posInSection, trackedPos);
  result.cursorAnchor = mapMovedPos(origAnchor, anchorInSection, trackedAnchor);
  if (hasSel) {
    const int ns = mapMovedPos(origSelStart, selStartInSection, trackedSelStart);
    const int ne = mapMovedPos(origSelEnd, selEndInSection, trackedSelEnd);
    if (ne > ns) {
      result.selectionStart = ns;
      result.selectionEnd = ne;
    } else {
      result.selectionStart = -1;
      result.selectionEnd = -1;
    }
  }
  return result;
}
