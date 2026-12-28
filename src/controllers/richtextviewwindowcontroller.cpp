#include "richtextviewwindowcontroller.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextFrame>

#include <net/networkutils.h>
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
#include <utils/fileutils2.h>
#include <utils/pathutils.h>
#include <utils/sectionnumberutils.h>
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

QString suffixForRasterFormat(const QByteArray &p_format) {
  const QByteArray fmt = p_format.toLower();
  if (fmt == "jpg" || fmt == "jpeg") {
    return QStringLiteral("jpg");
  }
  if (fmt == "png" || fmt == "gif" || fmt == "webp" || fmt == "bmp" || fmt == "ico" ||
      fmt == "cur" || fmt == "pbm" || fmt == "pgm" || fmt == "ppm" || fmt == "xbm" ||
      fmt == "xpm") {
    return QString::fromLatin1(fmt);
  }
  return QStringLiteral("png");
}

bool decodeDataImageUriBytes(const QString &p_uri, QByteArray &p_outBytes) {
  p_outBytes.clear();
  if (p_uri.contains(QChar::Null)) {
    return false;
  }
  const int commaIdx = p_uri.indexOf(QLatin1Char(','));
  if (commaIdx < 0 || commaIdx > 256) {
    return false;
  }
  QString header = p_uri.left(commaIdx).toLower();
  const bool base64 = header.endsWith(QLatin1String(";base64"));
  if (base64) {
    header.chop(7);
  }
  if (!header.startsWith(QLatin1String("data:image/")) || header.contains(QLatin1Char(';')) ||
      header.size() <= 11) {
    return false;
  }
  // Bound encoded input before allocating the percent-decoded/base64 payload.
  const qint64 payloadLimit = base64 ? ((c_maxImageFileBytes + 2) / 3) * 4 : c_maxImageFileBytes;
  if (p_uri.size() - commaIdx - 1 > payloadLimit * 3) {
    return false;
  }
  const QByteArray encoded = p_uri.mid(commaIdx + 1).toUtf8();
  const QByteArray payload = QByteArray::fromPercentEncoding(encoded);
  if (payload.size() > payloadLimit) {
    return false;
  }
  if (base64) {
    auto decoded = QByteArray::fromBase64Encoding(payload, QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded || decoded.decoded.isEmpty() || decoded.decoded.size() > c_maxImageFileBytes) {
      return false;
    }
    p_outBytes = std::move(decoded.decoded);
  } else {
    if (payload.isEmpty() || payload.size() > c_maxImageFileBytes) {
      return false;
    }
    p_outBytes = payload;
  }
  return true;
}

bool isHttpOrHttpsUrl(const QUrl &p_url) {
  if (!p_url.isValid() || p_url.host().isEmpty()) {
    return false;
  }
  const QString scheme = p_url.scheme().toLower();
  return scheme == QLatin1String("http") || scheme == QLatin1String("https");
}

QUrl parsePlainTextResourceUrl(const QString &p_text) {
  const QString trimmed = p_text.trimmed();
  if (trimmed.isEmpty() || trimmed.contains(QLatin1Char('\n')) ||
      trimmed.contains(QLatin1Char('\r')) || trimmed.contains(QChar(0x2029))) {
    return QUrl();
  }
  if (QFileInfo::exists(trimmed)) {
    return QUrl::fromLocalFile(trimmed);
  }
  const QUrl url(trimmed);
  if (isHttpOrHttpsUrl(url)) {
    return url;
  }
  return QUrl();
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

bool isValidBoundedPassiveRaster(const QByteArray &p_bytes) {
  if (p_bytes.isEmpty() || p_bytes.size() > c_maxImageFileBytes) {
    return false;
  }
  QBuffer buf;
  buf.setData(p_bytes);
  if (!buf.open(QIODevice::ReadOnly)) {
    return false;
  }
  QImageReader reader(&buf);
  // Probe format BEFORE size() so Qt's SVG handler is never invoked.
  const QByteArray format = reader.format();
  if (!isAllowedPassiveRasterFormat(format)) {
    return false;
  }
  const QSize sz = reader.size();
  return sz.isValid() && sz.width() > 0 && sz.height() > 0 && sz.width() <= c_maxImageDimension &&
         sz.height() <= c_maxImageDimension;
}

bool readContainedResourceBytes(const QString &p_resourceBasePath, const QUrl &p_url,
                                QByteArray &p_outBytes) {
  p_outBytes.clear();
  if (p_resourceBasePath.isEmpty() || !p_url.isValid()) {
    return false;
  }

  // Accept ONLY opaque note-relative URLs: "vxnote://note/<relpath>".
  const QUrl base = vte::VRichTextEditor::opaqueResourceBaseUrl();
  if (p_url.scheme().compare(base.scheme(), Qt::CaseInsensitive) != 0 ||
      p_url.host().compare(base.host(), Qt::CaseInsensitive) != 0) {
    return false;
  }

  QString relPath = p_url.path(QUrl::FullyDecoded);
  if (relPath.startsWith(QLatin1Char('/'))) {
    relPath.remove(0, 1);
  }
  if (hasUnsafeRelativeSegments(relPath)) {
    return false;
  }

  const QString canonicalBase = QFileInfo(p_resourceBasePath).canonicalFilePath();
  if (canonicalBase.isEmpty()) {
    return false;
  }

  const QString candidatePath = QDir(canonicalBase).filePath(relPath);
  const QFileInfo candidateInfo(candidatePath);
  if (!candidateInfo.exists() || !candidateInfo.isFile()) {
    return false;
  }

  const QString canonicalCandidate = candidateInfo.canonicalFilePath();
  if (!isPathStrictlyInside(canonicalBase, canonicalCandidate)) {
    return false;
  }

  if (candidateInfo.size() <= 0 || candidateInfo.size() > c_maxImageFileBytes) {
    return false;
  }

  QFile file(canonicalCandidate);
  if (!file.open(QIODevice::ReadOnly)) {
    return false;
  }
  const QByteArray bytes = file.read(c_maxImageFileBytes + 1);
  if (file.error() != QFileDevice::NoError || bytes.isEmpty() ||
      bytes.size() > c_maxImageFileBytes) {
    return false;
  }
  p_outBytes = bytes;
  return true;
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
  QFile file(p_sourcePath);
  if (!file.open(QIODevice::ReadOnly)) {
    if (p_error) {
      *p_error = tr("Failed to read image file: %1").arg(p_sourcePath);
    }
    return QString();
  }
  const QByteArray bytes = file.read(c_maxImageFileBytes + 1);
  if (bytes.size() > c_maxImageFileBytes || decodeBoundedImage(bytes).isNull()) {
    if (p_error) {
      *p_error = tr("Unsupported or invalid image file (only passive raster images up to 32 MiB "
                    "are supported).");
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

  QByteArray fmt;
  if (decodeBoundedImage(p_data, &fmt).isNull()) {
    if (p_error) {
      *p_error = tr("Unsupported or invalid image data (only passive raster images up to 32 MiB "
                    "are supported).");
    }
    return QString();
  }

  const QString suffix = suffixForRasterFormat(fmt);
  const QString hint = p_suggestedName.trimmed();
  const QString name = FileUtils2::generateRandomFileName(hint, suffix);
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

bool RichTextViewWindowController::readImageData(const QString &p_source, QByteArray &p_outBytes,
                                                 QByteArray *p_outFormat, QString *p_error) {
  p_outBytes.clear();
  if (p_outFormat) {
    p_outFormat->clear();
  }
  if (p_error) {
    p_error->clear();
  }

  const QString trimmed = p_source.trimmed();
  if (trimmed.isEmpty() || trimmed.contains(QChar::Null)) {
    if (p_error) {
      *p_error = tr("Image source is empty or invalid.");
    }
    return false;
  }

  QByteArray raw;
  if (trimmed.startsWith(QLatin1String("data:image/"), Qt::CaseInsensitive)) {
    if (!decodeDataImageUriBytes(trimmed, raw)) {
      if (p_error) {
        *p_error = tr("Unsupported or invalid image data URL.");
      }
      return false;
    }
  } else {
    QUrl url;
    if (QFileInfo::exists(trimmed)) {
      url = QUrl::fromLocalFile(trimmed);
    } else {
      url = QUrl::fromUserInput(trimmed);
    }
    if (!url.isValid()) {
      if (p_error) {
        *p_error = tr("Invalid image URL: %1").arg(trimmed);
      }
      return false;
    }
    if (url.isLocalFile()) {
      const QString localPath = url.toLocalFile();
      const QFileInfo fi(localPath);
      if (!fi.exists() || !fi.isFile() || fi.size() <= 0 || fi.size() > c_maxImageFileBytes) {
        if (p_error) {
          *p_error = tr("Image file is missing, empty, or exceeds the 32 MiB limit.");
        }
        return false;
      }
      QFile file(localPath);
      if (!file.open(QIODevice::ReadOnly)) {
        if (p_error) {
          *p_error = tr("Failed to read image file: %1").arg(localPath);
        }
        return false;
      }
      raw = file.read(c_maxImageFileBytes + 1);
      if (file.error() != QFileDevice::NoError || raw.size() > c_maxImageFileBytes) {
        if (p_error) {
          *p_error = tr("Image file exceeds the 32 MiB limit.");
        }
        return false;
      }
    } else if (isHttpOrHttpsUrl(url)) {
      // Synchronous request pumps events; NetworkAccess buffers the full response before we
      // enforce the 32 MiB passive-raster limit below.
      auto reply = NetworkAccess::request(url);
      if (reply.m_error != QNetworkReply::NoError || reply.m_data.isEmpty()) {
        if (p_error) {
          *p_error = tr("Failed to download image: %1").arg(trimmed);
        }
        return false;
      }
      raw = std::move(reply.m_data);
    } else {
      if (p_error) {
        *p_error = tr("Unsupported image URL scheme: %1").arg(url.scheme());
      }
      return false;
    }
  }

  QByteArray fmt;
  if (decodeBoundedImage(raw, &fmt).isNull()) {
    if (p_error) {
      *p_error = tr("Unsupported or invalid image data (only passive raster images up to 32 MiB "
                    "are supported).");
    }
    return false;
  }

  p_outBytes = std::move(raw);
  if (p_outFormat) {
    *p_outFormat = fmt;
  }
  return true;
}

bool RichTextViewWindowController::rollbackAssetIfCurrent(ServiceLocator *p_services,
                                                          const InsertionIdentity &p_id,
                                                          const QString &p_relativePath) {
  if (!p_services || p_id.bufferId.isEmpty() || p_relativePath.isEmpty()) {
    return false;
  }
  auto *bufSvc = p_services->get<BufferService>();
  if (!bufSvc) {
    return false;
  }
  const Buffer2 current = bufSvc->getBufferHandle(p_id.bufferId);
  if (!current.isValid() || current.isReadOnly() || current.isEncrypted() ||
      current.nodeId() != p_id.nodeId || current.resolvedPath() != p_id.resolvedPath ||
      current.getResourceBasePath() != p_id.resourceBasePath) {
    return false;
  }
  Buffer2 target = p_id.bufferSnapshot;
  return target.isValid() && target.deleteAsset(p_relativePath);
}

QString RichTextViewWindowController::importAttachment(Buffer2 &p_buffer,
                                                       const QString &p_sourcePath,
                                                       QString *p_outAbsPath, QString *p_error) {
  if (p_outAbsPath) {
    p_outAbsPath->clear();
  }
  if (p_error) {
    p_error->clear();
  }
  if (!p_buffer.isValid() || p_buffer.isEncrypted() || p_buffer.isReadOnly() ||
      !p_buffer.isAttachmentSupported()) {
    if (p_error) {
      *p_error = tr("Attachments are not supported for this note.");
    }
    return QString();
  }
  const QFileInfo fi(p_sourcePath);
  if (!fi.exists() || !fi.isFile()) {
    if (p_error) {
      *p_error = tr("Attachment source file does not exist: %1").arg(p_sourcePath);
    }
    return QString();
  }
  const QString attachmentsFolder = p_buffer.getAttachmentsFolder();
  if (!attachmentsFolder.isEmpty() && PathUtils::pathContains(attachmentsFolder, p_sourcePath)) {
    if (p_error) {
      *p_error = tr("File is already inside the note's attachments folder.");
    }
    return QString();
  }
  const QString filename = p_buffer.insertAttachment(p_sourcePath);
  if (filename.isEmpty()) {
    if (p_error) {
      *p_error = tr("Failed to attach file: %1").arg(fi.fileName());
    }
    return QString();
  }
  if (p_outAbsPath) {
    const QString folder = p_buffer.getAttachmentsFolder();
    if (!folder.isEmpty()) {
      *p_outAbsPath = QDir(folder).filePath(filename);
    }
  }
  return filename;
}

bool RichTextViewWindowController::rollbackAttachmentIfCurrent(ServiceLocator *p_services,
                                                               const InsertionIdentity &p_id,
                                                               const QString &p_filename) {
  if (!p_services || p_id.bufferId.isEmpty() || p_filename.isEmpty()) {
    return false;
  }
  auto *bufSvc = p_services->get<BufferService>();
  if (!bufSvc) {
    return false;
  }
  const Buffer2 current = bufSvc->getBufferHandle(p_id.bufferId);
  if (!current.isValid() || current.isReadOnly() || current.isEncrypted() ||
      current.nodeId() != p_id.nodeId || current.resolvedPath() != p_id.resolvedPath ||
      (!p_id.attachmentsFolder.isEmpty() &&
       current.getAttachmentsFolder() != p_id.attachmentsFolder)) {
    return false;
  }
  Buffer2 target = p_id.bufferSnapshot;
  return target.isValid() && target.deleteAttachment(p_filename);
}

QString RichTextViewWindowController::getRelativeLink(const QString &p_resourceBasePath,
                                                      const QString &p_targetPath) {
  if (p_resourceBasePath.isEmpty() || p_targetPath.isEmpty()) {
    return QString();
  }
  if (!PathUtils::isLocalFile(p_targetPath)) {
    return p_targetPath;
  }
  const QString rel =
      QDir::fromNativeSeparators(PathUtils::relativePath(p_resourceBasePath, p_targetPath));
  if (QDir::isAbsolutePath(rel) || rel.startsWith(QLatin1String("//"))) {
    return QUrl::fromLocalFile(p_targetPath).toString(QUrl::FullyEncoded);
  }
  QUrl link;
  link.setPath(rel, QUrl::DecodedMode);
  return link.toString(QUrl::FullyEncoded);
}

bool RichTextViewWindowController::isCurrentFile(const Buffer2 &p_buffer,
                                                 const QString &p_filePath) {
  if (p_filePath.isEmpty() || !p_buffer.isValid()) {
    return false;
  }
  const QString currentPath = p_buffer.resolvedPath();
  return !currentPath.isEmpty() && PathUtils::areSamePaths(currentPath, p_filePath);
}

QString RichTextViewWindowController::extractSingleImageFromHtml(const QString &p_html) {
  QString s = p_html;
  if (s.trimmed().isEmpty()) {
    return QString();
  }
  // Strip HTML comments (e.g. Windows CF_HTML <!--StartFragment--> / <!--EndFragment-->),
  // DOCTYPE, and <head>...</head>.
  static const QRegularExpression commentRe(QStringLiteral("<!--.*?-->"),
                                            QRegularExpression::DotMatchesEverythingOption);
  s.remove(commentRe);
  static const QRegularExpression doctypeRe(QStringLiteral("<!DOCTYPE[^>]*>"),
                                            QRegularExpression::CaseInsensitiveOption);
  s.remove(doctypeRe);
  static const QRegularExpression headRe(QStringLiteral("<head\\b[^>]*>.*?</head>"),
                                         QRegularExpression::CaseInsensitiveOption |
                                             QRegularExpression::DotMatchesEverythingOption);
  s.remove(headRe);
  // Strip harmless document/metadata wrapper tags (html, body, meta).
  static const QRegularExpression wrapperRe(QStringLiteral("</?(?:html|body|meta)\\b[^>]*>"),
                                            QRegularExpression::CaseInsensitiveOption);
  s.remove(wrapperRe);

  s = s.trimmed();
  if (s.isEmpty()) {
    return QString();
  }

  // The remaining content must be EXCLUSIVELY one <img ...> tag (no surrounding text, no other
  // tags, no second <img>).
  static const QRegularExpression singleImgRe(QStringLiteral("^<img\\b([^>]*)/?>$"),
                                              QRegularExpression::CaseInsensitiveOption |
                                                  QRegularExpression::DotMatchesEverythingOption);
  const QRegularExpressionMatch imgMatch = singleImgRe.match(s);
  if (!imgMatch.hasMatch()) {
    return QString();
  }

  const QString attrs = imgMatch.captured(1);
  static const QRegularExpression srcRe(
      QStringLiteral("(?:^|\\s)src\\s*=\\s*(?:\"([^\"]+)\"|'([^']+)'|([^\\s\"'=<>`]+))"),
      QRegularExpression::CaseInsensitiveOption);
  const QRegularExpressionMatch srcMatch = srcRe.match(attrs);
  if (!srcMatch.hasMatch()) {
    return QString();
  }

  QString src = srcMatch.captured(1);
  if (src.isEmpty()) {
    src = srcMatch.captured(2);
  }
  if (src.isEmpty()) {
    src = srcMatch.captured(3);
  }
  // Decode common HTML entities in src attribute (&amp;, &quot;, etc.).
  src.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
  src.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
  src.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
  src.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
  src.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
  return src.trimmed();
}

RichTextViewWindowController::MimeClassification
RichTextViewWindowController::classifyMimeData(const MimeSnapshot &p_snapshot) {
  MimeClassification out;

  const QString singleImgSrc =
      p_snapshot.hasHtml ? extractSingleImageFromHtml(p_snapshot.html) : QString();
  const bool hasGeneralHtml =
      p_snapshot.hasHtml && !p_snapshot.html.trimmed().isEmpty() && singleImgSrc.isEmpty();

  // 1. Explicit URL list (e.g. file-manager drag/copy) takes precedence over thumbnails or
  //    single-image HTML, EXCEPT when general formatted HTML is present alongside non-local URLs
  //    (e.g. dragging/copying a formatted hyperlink from a browser).
  if (!p_snapshot.urls.isEmpty()) {
    bool allLocal = true;
    for (const QUrl &u : p_snapshot.urls) {
      if (!u.isValid() || !u.isLocalFile()) {
        allLocal = false;
        break;
      }
    }
    if (!hasGeneralHtml || allLocal) {
      out.urls = p_snapshot.urls;
      out.kind = (p_snapshot.urls.size() > 1) ? MimeKind::MultipleUrls : MimeKind::SingleUrl;
      return out;
    }
    // General HTML + non-local URL (formatted browser hyperlink): preserve native HTML paste/drop.
    return out;
  }

  // 2. General HTML (mixed text+image, multiple images, formatted rich text, hyperlinks):
  //    MUST pass through to native QTextEdit rich-text paste/drop even if the clipboard also
  //    carries image pixels or a URL-shaped plain-text representation.
  if (hasGeneralHtml) {
    return out;
  }

  // 3. Single-<img> HTML (e.g. "Copy Image" from a browser).
  if (!singleImgSrc.isEmpty()) {
    out.kind = MimeKind::HtmlImage;
    out.htmlImageSrc = singleImgSrc;
    out.hasImagePixels = p_snapshot.hasImage && !p_snapshot.image.isNull();
    return out;
  }

  // 4. Raw image pixels (e.g. screenshot).
  if (p_snapshot.hasImage && !p_snapshot.image.isNull()) {
    out.kind = MimeKind::ImagePixels;
    out.hasImagePixels = true;
    return out;
  }

  // 5. Plain-text URL or existing local file path (only when no general HTML is present).
  if (p_snapshot.hasText) {
    const QUrl textUrl = parsePlainTextResourceUrl(p_snapshot.text);
    if (textUrl.isValid()) {
      out.kind = MimeKind::SingleUrl;
      out.urls.append(textUrl);
      return out;
    }
  }

  return out;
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
  if (p_encrypted || p_type != QTextDocument::ImageResource) {
    return QVariant();
  }
  QByteArray bytes;
  if (!readContainedResourceBytes(p_resourceBasePath, p_url, bytes)) {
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

bool RichTextViewWindowController::loadImageResourceBytes(const QString &p_resourceBasePath,
                                                          bool p_encrypted, const QString &p_src,
                                                          QByteArray &p_outBytes) {
  p_outBytes.clear();
  const QString trimmed = p_src.trimmed();
  if (p_encrypted || trimmed.isEmpty() || trimmed.contains(QChar::Null)) {
    return false;
  }

  QByteArray raw;
  if (trimmed.startsWith(QLatin1String("data:image/"), Qt::CaseInsensitive)) {
    if (!decodeDataImageUriBytes(trimmed, raw)) {
      return false;
    }
  } else {
    const QUrl srcUrl(trimmed);
    if (!srcUrl.isValid() || !srcUrl.isRelative() || !srcUrl.authority().isEmpty() ||
        srcUrl.hasQuery() || srcUrl.hasFragment()) {
      return false;
    }
    // Validate the original decoded relative path BEFORE QUrl::resolved() can normalize "..".
    const QString rawRelPath = srcUrl.path(QUrl::FullyDecoded);
    if (hasUnsafeRelativeSegments(rawRelPath)) {
      return false;
    }
    const QUrl resolved = vte::VRichTextEditor::opaqueResourceBaseUrl().resolved(srcUrl);
    if (!readContainedResourceBytes(p_resourceBasePath, resolved, raw)) {
      return false;
    }
  }

  if (!isValidBoundedPassiveRaster(raw)) {
    raw.fill('\0');
    return false;
  }
  p_outBytes = std::move(raw);
  return true;
}

bool RichTextViewWindowController::loadImageResourceBytes(const Buffer2 &p_buffer,
                                                          const QString &p_src,
                                                          QByteArray &p_outBytes) {
  p_outBytes.clear();
  if (!p_buffer.isValid() || p_buffer.isEncrypted()) {
    return false;
  }
  return loadImageResourceBytes(p_buffer.getResourceBasePath(), p_buffer.isEncrypted(), p_src,
                                p_outBytes);
}

QString RichTextViewWindowController::assetUrlForBuffer(const Buffer2 &p_buffer,
                                                        const QString &p_assetRelPath) {
  if (p_assetRelPath.isEmpty() || !p_buffer.isValid()) {
    return p_assetRelPath;
  }
  const QString assetsFolder = p_buffer.getAssetsFolder();
  const QString resourceBase = p_buffer.getResourceBasePath();
  if (assetsFolder.isEmpty() || resourceBase.isEmpty()) {
    return p_assetRelPath;
  }
  const QString absPath = QDir::isAbsolutePath(p_assetRelPath)
                              ? p_assetRelPath
                              : QDir(assetsFolder).filePath(QFileInfo(p_assetRelPath).fileName());
  const QString relUrl = getRelativeLink(resourceBase, absPath);
  return relUrl.isEmpty() ? p_assetRelPath : relUrl;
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
  // Heading links copied from rich text notes use absolute file URLs. Keep remote file
  // hosts, UNC paths and ordinary external links on the external-confirmation path.
  if (parsed.isLocalFile() && parsed.host().isEmpty() && !parsed.fragment().isEmpty() &&
      !parsed.hasQuery() && parsed.path().endsWith(QLatin1String(".vhtml"), Qt::CaseInsensitive)) {
    const QString path = QDir::fromNativeSeparators(parsed.toLocalFile());
    if (!path.startsWith(QLatin1String("//")) && QDir::isAbsolutePath(path) &&
        QFileInfo(path).isFile()) {
      result.action = LinkAction::OpenInternalFile;
      result.targetPath = path;
      result.fragment = parsed.fragment(QUrl::FullyDecoded);
      return result;
    }
  }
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

QString RichTextViewWindowController::formatLinkHoverText(const QString &p_href,
                                                          const QString &p_resourceBasePath) {
  const QString trimmed = p_href.trimmed();
  if (trimmed.isEmpty()) {
    return QString();
  }
  const ResolvedLink resolved = resolveLink(trimmed, p_resourceBasePath);
  switch (resolved.action) {
  case LinkAction::OpenInternalFile: {
    QUrl fileUrl = QUrl::fromLocalFile(resolved.targetPath);
    if (!resolved.fragment.isEmpty()) {
      fileUrl.setFragment(resolved.fragment);
    }
    return fileUrl.toString(QUrl::FullyDecoded);
  }
  case LinkAction::OpenExternalUrl:
    return resolved.externalUrl.toString(QUrl::FullyDecoded);
  case LinkAction::ScrollToAnchor:
    return QLatin1Char('#') + resolved.fragment;
  case LinkAction::Ignore:
    return trimmed;
  }
  return trimmed;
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

namespace {
int numberedLevel(const RichTextViewWindowController::OutlineHeading &p_heading) {
  return p_heading.name.isEmpty() ? 0 : p_heading.level;
}
} // namespace

bool RichTextViewWindowController::headingsHaveSectionNumbers(
    const QVector<OutlineHeading> &p_headings, bool p_detectHeading1) {
  const auto analysis =
      SectionNumberUtils::analyzeStructure(p_headings, numberedLevel, p_detectHeading1);
  if (analysis.m_skip) {
    return false;
  }
  for (int i = analysis.m_firstNumberedHeading; i < p_headings.size(); ++i) {
    if (numberedLevel(p_headings[i]) &&
        !SectionNumberUtils::hasSectionNumberPrefix(p_headings[i].name)) {
      return false;
    }
  }
  return true;
}

bool RichTextViewWindowController::numberHeadings(QTextDocument *p_document,
                                                  const QVector<OutlineHeading> &p_headings,
                                                  const EditorConfig &p_config,
                                                  bool p_joinPrevious) {
  const auto numbers =
      SectionNumberUtils::generate(p_headings, numberedLevel, p_config.getSectionNumberPattern(),
                                   p_config.getDetectHeading1ForSectionNumber());
  QTextCursor edit(p_document);
  bool changed = false;
  // Work backwards so a replacement never invalidates another heading's start position.
  for (int i = numbers.size() - 1; i >= 0; --i) {
    if (numbers[i].isEmpty()) {
      continue;
    }
    const auto &heading = p_headings[i];
    const auto text = p_document->findBlock(heading.startPos).text();
    // Outline titles are trimmed and flatten soft breaks. Match the original first line
    // so a numeric title or Shift+Enter cannot be consumed as separator whitespace.
    const auto lineEnd = text.indexOf(QChar::LineSeparator);
    const auto firstLine = QStringView(text).left(lineEnd < 0 ? text.size() : lineEnd);
    int length = SectionNumberUtils::sectionNumberPrefixLength(firstLine);
    if (length == firstLine.size() && !firstLine.isEmpty() && !firstLine.back().isSpace()) {
      length = 0;
    }
    const QString replacement = numbers[i] + QLatin1Char(' ');
    if (firstLine.left(length) == replacement) {
      continue;
    }
    if (!changed) {
      if (p_joinPrevious) {
        edit.joinPreviousEditBlock();
      } else {
        edit.beginEditBlock();
      }
      changed = true;
    }
    edit.setPosition(heading.startPos);
    edit.setPosition(heading.startPos + length, QTextCursor::KeepAnchor);
    edit.insertText(replacement, headingCharFormatForLevel(heading.level));
  }
  if (changed) {
    edit.endEditBlock();
  }
  return changed;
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
