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

#include <vtextedit/richtexteditorconfig.h>
#include <vtextedit/textblockdata.h>
#include <vtextedit/theme.h>
#include <vtextedit/vrichtexteditor.h>

#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/editorconfig.h>
#include <core/fileopensettings.h>
#include <core/richtexteditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/sessionconfig.h>
#include <utils/editorthemecache.h>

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
    : QObject(p_parent), m_services(p_services) {}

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

bool RichTextViewWindowController::openInternalFile(const QString &p_filePath) const {
  if (p_filePath.isEmpty()) {
    return false;
  }
  auto *bufferSvc = m_services.get<BufferService>();
  if (!bufferSvc) {
    return false;
  }
  FileOpenSettings settings;
  NodeIdentifier nodeId;
  nodeId.relativePath = p_filePath;
  return bufferSvc->openBuffer(nodeId, settings).isValid();
}

RichTextViewWindowController::ResolvedLink
RichTextViewWindowController::resolveLink(const QString &p_href,
                                          const QString &p_resourceBasePath) {
  ResolvedLink result;
  const QString trimmed = p_href.trimmed();
  if (trimmed.isEmpty()) {
    return result;
  }

  const QUrl url = QUrl::fromUserInput(trimmed);
  const QString scheme = QUrl(trimmed).scheme().toLower();
  if (!scheme.isEmpty() && scheme != QLatin1String("file")) {
    result.action = LinkAction::OpenExternalUrl;
    result.externalUrl = QUrl(trimmed);
    return result;
  }

  if (scheme == QLatin1String("file")) {
    result.action = LinkAction::OpenExternalUrl;
    result.externalUrl = QUrl(trimmed);
    return result;
  }

  if (!p_resourceBasePath.isEmpty()) {
    const QString candidate = QDir(p_resourceBasePath).filePath(trimmed);
    const QFileInfo fi(candidate);
    if (fi.exists() && fi.isFile()) {
      result.action = LinkAction::OpenInternalFile;
      result.targetPath = fi.absoluteFilePath();
      return result;
    }
  }

  if (url.isValid() && !url.scheme().isEmpty()) {
    result.action = LinkAction::OpenExternalUrl;
    result.externalUrl = url;
  }
  return result;
}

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
    if (name.isEmpty()) {
      continue;
    }
    OutlineHeading item;
    item.name = name;
    item.level = level;
    item.blockNumber = b.blockNumber();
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
