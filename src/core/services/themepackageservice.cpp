#include "themepackageservice.h"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaType>
#include <QMutexLocker>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtConcurrent>

#include <cstring>
#include <functional>

#include <zlib.h>

#include "foldermetadatavalidator.h"
#include <utils/fileutils2.h>
#include <utils/pathutils.h>

using namespace vnotex;

namespace {

constexpr int c_requestTimeoutMs = 60 * 1000;
constexpr int c_apiTimeoutMs = 15 * 1000;
constexpr int c_cancelPollMs = 250;
constexpr qint64 c_maxApiBytes = 2 * 1024 * 1024;
constexpr qint64 c_maxArchiveBytes = 50 * 1024 * 1024;
constexpr qint64 c_maxExtractedBytes = 100 * 1024 * 1024;
constexpr int c_maxArchiveEntries = 2000;
constexpr qint64 c_maxSingleFileBytes = 50 * 1024 * 1024;
constexpr int c_maxPathDepth = 32;

const QString c_paletteFileName = QStringLiteral("palette.json");

// Little-endian helpers for ZIP binary structures.
quint16 readU16(const uchar *p_data) {
  return static_cast<quint16>(p_data[0]) | (static_cast<quint16>(p_data[1]) << 8);
}

quint32 readU32(const uchar *p_data) {
  return static_cast<quint32>(p_data[0]) | (static_cast<quint32>(p_data[1]) << 8) |
         (static_cast<quint32>(p_data[2]) << 16) | (static_cast<quint32>(p_data[3]) << 24);
}

bool containsCaseInsensitive(const QSet<QString> &p_set, const QString &p_name) {
  for (const QString &item : p_set) {
    if (item.compare(p_name, Qt::CaseInsensitive) == 0) {
      return true;
    }
  }
  return false;
}

bool isSkippedMetadataDir(const QString &p_name) {
  return p_name.compare(QStringLiteral(".git"), Qt::CaseInsensitive) == 0 ||
         p_name.compare(QStringLiteral(".github"), Qt::CaseInsensitive) == 0;
}
bool resolveExistingThemeName(const QString &p_themesRoot, const QString &p_candidateName,
                              QString *p_existingNameOut, QString *p_errorOut) {
  p_existingNameOut->clear();
  const QDir rootDir(p_themesRoot);
  const QStringList entries =
      rootDir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
  QStringList ciMatches;
  for (const QString &e : entries) {
    if (e.compare(p_candidateName, Qt::CaseInsensitive) == 0) {
      ciMatches.append(e);
    }
  }
  if (ciMatches.size() > 1) {
    *p_errorOut = QObject::tr("Ambiguous existing theme folders matching \"%1\": %2")
                      .arg(p_candidateName, ciMatches.join(QStringLiteral(", ")));
    return false;
  }
  if (!ciMatches.isEmpty()) {
    *p_existingNameOut = ciMatches.first();
  }
  return true;
}

QString canonicalOrAbsoluteClean(const QString &p_path) {
  const QFileInfo fi(p_path);
  const QString canonical = fi.canonicalFilePath();
  return QDir::cleanPath(canonical.isEmpty() ? fi.absoluteFilePath() : canonical);
}

bool pathsOverlap(const QString &p_a, const QString &p_b) {
  const QString a = canonicalOrAbsoluteClean(p_a);
  const QString b = canonicalOrAbsoluteClean(p_b);
#ifdef Q_OS_WIN
  const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
  const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
  if (a.compare(b, cs) == 0) {
    return true;
  }
  const QString aSlash = a.endsWith(QLatin1Char('/')) ? a : a + QLatin1Char('/');
  const QString bSlash = b.endsWith(QLatin1Char('/')) ? b : b + QLatin1Char('/');
  return a.startsWith(bSlash, cs) || b.startsWith(aSlash, cs);
}

bool isSafeRelativeZipPath(const QString &p_rawPath, QString *p_cleanRel) {
  if (p_rawPath.isEmpty()) {
    return false;
  }
  if (p_rawPath.contains(QChar(0))) {
    return false;
  }
  QString normalized = p_rawPath;
  normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));

  // Reject absolute paths and Windows drive-letter paths.
  if (normalized.startsWith(QLatin1Char('/'))) {
    return false;
  }
  if (normalized.size() >= 2 && normalized[1] == QLatin1Char(':')) {
    return false;
  }

  const QStringList parts = normalized.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  if (parts.isEmpty() || parts.size() > c_maxPathDepth) {
    return false;
  }
  for (const QString &part : parts) {
    if (part == QLatin1String(".") || part == QLatin1String("..")) {
      return false;
    }
    for (const QChar ch : part) {
      if (ch.unicode() < 0x20 || ch == QLatin1Char(':') || ch == QLatin1Char('*') ||
          ch == QLatin1Char('?') || ch == QLatin1Char('"') || ch == QLatin1Char('<') ||
          ch == QLatin1Char('>') || ch == QLatin1Char('|')) {
        return false;
      }
    }
  }
  *p_cleanRel = parts.join(QLatin1Char('/'));
  return true;
}

bool inflateRawDeflate(const uchar *p_src, quint32 p_srcSize, quint32 p_expectedUncompressedSize,
                       qint64 p_maxOutBytes, QByteArray *p_out, QString *p_error) {
  z_stream strm;
  std::memset(&strm, 0, sizeof(strm));
  // -MAX_WBITS selects raw DEFLATE (no zlib/gzip header), matching ZIP method 8.
  if (inflateInit2(&strm, -MAX_WBITS) != Z_OK) {
    *p_error = QObject::tr("Failed to initialize DEFLATE decompressor.");
    return false;
  }

  p_out->clear();
  if (p_expectedUncompressedSize > 0 && p_expectedUncompressedSize <= p_maxOutBytes) {
    p_out->reserve(static_cast<qsizetype>(p_expectedUncompressedSize));
  }

  strm.next_in = const_cast<Bytef *>(reinterpret_cast<const Bytef *>(p_src));
  strm.avail_in = p_srcSize;

  constexpr size_t kChunkSize = 32 * 1024;
  uchar buffer[kChunkSize];
  int ret = Z_OK;
  while (ret != Z_STREAM_END) {
    strm.next_out = buffer;
    strm.avail_out = static_cast<uInt>(kChunkSize);
    ret = inflate(&strm, Z_NO_FLUSH);
    if (ret != Z_OK && ret != Z_STREAM_END) {
      inflateEnd(&strm);
      *p_error = QObject::tr("Corrupt compressed data in theme archive.");
      return false;
    }
    const size_t produced = kChunkSize - strm.avail_out;
    if (p_out->size() + static_cast<qint64>(produced) > p_maxOutBytes) {
      inflateEnd(&strm);
      *p_error = QObject::tr("Theme archive exceeds the maximum allowed extracted size.");
      return false;
    }
    if (produced > 0) {
      p_out->append(reinterpret_cast<const char *>(buffer), static_cast<qsizetype>(produced));
    }
    if (ret != Z_STREAM_END && strm.avail_in == 0 && produced == 0) {
      inflateEnd(&strm);
      *p_error = QObject::tr("Truncated compressed stream in theme archive.");
      return false;
    }
  }

  inflateEnd(&strm);
  return true;
}

// Non-following recursive copy that skips symlinks/reparse points and .git/.github.
bool copyTreeNonFollowing(const QString &p_srcDir, const QString &p_destDir, qint64 *p_totalBytes,
                          int *p_totalFiles, QString *p_error) {
  if (FolderMetadataValidator::isLinkOrReparsePoint(p_srcDir)) {
    *p_error = QObject::tr("Refusing to copy symbolic link or reparse point: %1").arg(p_srcDir);
    return false;
  }

  QDir src(p_srcDir);
  if (!src.exists()) {
    *p_error = QObject::tr("Source directory does not exist: %1").arg(p_srcDir);
    return false;
  }

  QDir dest(p_destDir);
  if (!dest.exists() && !QDir().mkpath(p_destDir)) {
    *p_error = QObject::tr("Failed to create staging directory: %1").arg(p_destDir);
    return false;
  }

  const QFileInfoList entries = src.entryInfoList(
      QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
  for (const QFileInfo &info : entries) {
    const QString name = info.fileName();
    if (isSkippedMetadataDir(name)) {
      continue;
    }

    const QString srcPath = info.absoluteFilePath();
    if (FolderMetadataValidator::isLinkOrReparsePoint(srcPath)) {
      *p_error = QObject::tr("Refusing to copy symbolic link or reparse point: %1").arg(name);
      return false;
    }

    const QString dstPath = PathUtils::concatenateFilePath(p_destDir, name);
    if (info.isDir()) {
      if (!copyTreeNonFollowing(srcPath, dstPath, p_totalBytes, p_totalFiles, p_error)) {
        return false;
      }
    } else if (info.isFile()) {
      ++(*p_totalFiles);
      if (*p_totalFiles > c_maxArchiveEntries) {
        *p_error = QObject::tr("Theme folder contains too many files.");
        return false;
      }
      *p_totalBytes += info.size();
      if (*p_totalBytes > c_maxExtractedBytes) {
        *p_error = QObject::tr("Theme folder exceeds the maximum allowed size.");
        return false;
      }
      if (!QFile::copy(srcPath, dstPath)) {
        *p_error = QObject::tr("Failed to copy theme file: %1").arg(name);
        return false;
      }
    } else {
      *p_error = QObject::tr("Unsupported special file in theme folder: %1").arg(name);
      return false;
    }
  }
  return true;
}

// Discover either single-theme at p_root (named p_singleThemeName) or 1-level
// multi-theme pack under p_root (each direct child passing strict validation).
bool discoverCandidates(const QString &p_root, const QString &p_singleThemeName,
                        QVector<QPair<QString, QString>> *p_candidates, QString *p_error) {
  p_candidates->clear();
  if (FolderMetadataValidator::isLinkOrReparsePoint(p_root)) {
    *p_error = QObject::tr("Refusing to read symbolic link or reparse point: %1").arg(p_root);
    return false;
  }

  if (ThemePackageService::isValidThemeFolderStrict(p_root)) {
    if (!ThemePackageService::isValidThemeName(p_singleThemeName)) {
      *p_error = QObject::tr("Invalid theme folder name: %1").arg(p_singleThemeName);
      return false;
    }
    p_candidates->append(qMakePair(p_singleThemeName, p_root));
    return true;
  }

  QDir rootDir(p_root);
  const QFileInfoList subdirs =
      rootDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  QSet<QString> seenLower;
  for (const QFileInfo &sub : subdirs) {
    const QString name = sub.fileName();
    if (isSkippedMetadataDir(name)) {
      continue;
    }
    const QString subPath = sub.absoluteFilePath();
    if (FolderMetadataValidator::isLinkOrReparsePoint(subPath)) {
      continue;
    }
    if (!ThemePackageService::isValidThemeFolderStrict(subPath)) {
      continue;
    }
    if (!ThemePackageService::isValidThemeName(name)) {
      *p_error = QObject::tr("Invalid theme folder name: %1").arg(name);
      return false;
    }
    const QString lowered = name.toLower();
    if (seenLower.contains(lowered)) {
      *p_error = QObject::tr("Duplicate theme name found in package: %1").arg(name);
      return false;
    }
    seenLower.insert(lowered);
    p_candidates->append(qMakePair(name, subPath));
  }

  if (p_candidates->isEmpty()) {
    *p_error = QObject::tr("Not a valid theme folder or theme pack: missing palette.json.");
    return false;
  }
  return true;
}

QNetworkRequest buildRequest(const QUrl &p_url) {
  QNetworkRequest req(p_url);
  req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("VNote"));
  req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
  req.setTransferTimeout(c_requestTimeoutMs);
  return req;
}

void waitForReply(QNetworkReply *p_reply, int p_timeoutMs,
                  const std::function<bool()> &p_isCancelled, bool *p_timedOut, bool *p_cancelled) {
  QEventLoop loop;
  QTimer timeout;
  timeout.setSingleShot(true);
  QObject::connect(&timeout, &QTimer::timeout, &loop, [&]() {
    *p_timedOut = true;
    p_reply->abort();
    loop.quit();
  });

  QTimer cancelPoll;
  cancelPoll.setInterval(c_cancelPollMs);
  QObject::connect(&cancelPoll, &QTimer::timeout, &loop, [&]() {
    if (p_isCancelled && p_isCancelled()) {
      *p_cancelled = true;
      p_reply->abort();
      loop.quit();
    }
  });

  QObject::connect(p_reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);

  timeout.start(p_timeoutMs);
  cancelPoll.start();
  loop.exec();
}

} // namespace

QStringList ThemePackageService::StagingBatch::themeNames() const {
  QStringList names;
  names.reserve(m_themes.size());
  for (const auto &t : m_themes) {
    names.append(t.m_name);
  }
  return names;
}

ThemePackageService::RemoteSource ThemePackageService::sourceFromString(const QString &p_source) {
  return p_source.trimmed().compare(QStringLiteral("github"), Qt::CaseInsensitive) == 0
             ? RemoteSource::GitHub
             : RemoteSource::Gitee;
}

QString ThemePackageService::sourceToString(RemoteSource p_source) {
  return p_source == RemoteSource::GitHub ? QStringLiteral("github") : QStringLiteral("gitee");
}

bool ThemePackageService::parseRepoSpec(const QString &p_input, QString *p_owner, QString *p_repo,
                                        QString *p_normalized) {
  const QString trimmed = p_input.trimmed();
  static const QRegularExpression re(
      QStringLiteral("^([A-Za-z0-9][A-Za-z0-9._-]{0,99})/([A-Za-z0-9][A-Za-z0-9._-]{0,99})$"));
  const auto match = re.match(trimmed);
  if (!match.hasMatch()) {
    return false;
  }
  const QString owner = match.captured(1);
  const QString repo = match.captured(2);
  if (owner == QLatin1String(".") || owner == QLatin1String("..") || repo == QLatin1String(".") ||
      repo == QLatin1String("..") || owner.contains(QStringLiteral("..")) ||
      repo.contains(QStringLiteral(".."))) {
    return false;
  }
  if (!isValidThemeName(repo)) {
    return false;
  }
  if (p_owner) {
    *p_owner = owner;
  }
  if (p_repo) {
    *p_repo = repo;
  }
  if (p_normalized) {
    *p_normalized = owner + QLatin1Char('/') + repo;
  }
  return true;
}

bool ThemePackageService::isValidThemeName(const QString &p_name) {
  if (p_name.isEmpty() || p_name == QLatin1String(".") || p_name == QLatin1String("..")) {
    return false;
  }
  if (p_name.startsWith(QLatin1Char('.')) || p_name.endsWith(QLatin1Char(' ')) ||
      p_name.endsWith(QLatin1Char('.'))) {
    return false;
  }
  for (const QChar ch : p_name) {
    if (ch.unicode() < 0x20 || ch == QLatin1Char('/') || ch == QLatin1Char('\\') ||
        ch == QLatin1Char(':') || ch == QLatin1Char('*') || ch == QLatin1Char('?') ||
        ch == QLatin1Char('"') || ch == QLatin1Char('<') || ch == QLatin1Char('>') ||
        ch == QLatin1Char('|')) {
      return false;
    }
  }
  return true;
}

bool ThemePackageService::isValidThemeFolderStrict(const QString &p_folder) {
  if (p_folder.isEmpty() || FolderMetadataValidator::isLinkOrReparsePoint(p_folder)) {
    return false;
  }
  const QFileInfo dirInfo(p_folder);
  if (!dirInfo.exists() || !dirInfo.isDir()) {
    return false;
  }
  const QString palettePath = PathUtils::concatenateFilePath(p_folder, c_paletteFileName);
  if (FolderMetadataValidator::isLinkOrReparsePoint(palettePath)) {
    return false;
  }
  const QFileInfo paletteInfo(palettePath);
  return paletteInfo.exists() && paletteInfo.isFile();
}

bool ThemePackageService::extractZipArchive(const QByteArray &p_zipData, const QString &p_destDir,
                                            QString *p_error) {
  if (p_zipData.size() < 22) {
    *p_error = tr("Invalid or truncated ZIP archive.");
    return false;
  }
  if (p_zipData.size() > c_maxArchiveBytes) {
    *p_error = tr("Theme archive exceeds the maximum allowed size.");
    return false;
  }

  const auto *bytes = reinterpret_cast<const uchar *>(p_zipData.constData());
  const qsizetype size = p_zipData.size();

  // Locate End of Central Directory (EOCD) signature 0x06054b50 from the end.
  // Maximum comment length is 65535 bytes.
  const qsizetype minEocdPos = qMax<qsizetype>(0, size - 22 - 65535);
  qsizetype eocdPos = -1;
  for (qsizetype pos = size - 22; pos >= minEocdPos; --pos) {
    if (readU32(bytes + pos) == 0x06054b50u) {
      const quint16 commentLen = readU16(bytes + pos + 20);
      if (pos + 22 + commentLen == size) {
        eocdPos = pos;
        break;
      }
    }
  }
  if (eocdPos < 0) {
    *p_error = tr("Invalid ZIP archive: central directory not found.");
    return false;
  }

  const quint16 diskNum = readU16(bytes + eocdPos + 4);
  const quint16 cdDiskNum = readU16(bytes + eocdPos + 6);
  const quint16 diskEntries = readU16(bytes + eocdPos + 8);
  const quint16 totalEntries = readU16(bytes + eocdPos + 10);
  const quint32 cdSize = readU32(bytes + eocdPos + 12);
  const quint32 cdOffset = readU32(bytes + eocdPos + 16);

  if (diskNum != 0 || cdDiskNum != 0 || diskEntries != totalEntries) {
    *p_error = tr("Multi-disk ZIP archives are not supported.");
    return false;
  }
  if (totalEntries == 0xFFFFu || cdSize == 0xFFFFFFFFu || cdOffset == 0xFFFFFFFFu) {
    *p_error = tr("ZIP64 archives are not supported.");
    return false;
  }
  if (totalEntries > c_maxArchiveEntries) {
    *p_error = tr("Theme archive contains too many entries.");
    return false;
  }
  if (static_cast<qsizetype>(cdOffset) + static_cast<qsizetype>(cdSize) > eocdPos) {
    *p_error = tr("Corrupt ZIP central directory.");
    return false;
  }

  if (!QDir().mkpath(p_destDir)) {
    *p_error = tr("Failed to create extraction directory.");
    return false;
  }

  QSet<QString> seenPathsLower;
  qint64 totalExtracted = 0;
  qsizetype pos = cdOffset;
  const qsizetype cdEnd = static_cast<qsizetype>(cdOffset) + static_cast<qsizetype>(cdSize);

  for (quint16 i = 0; i < totalEntries; ++i) {
    if (pos + 46 > cdEnd || readU32(bytes + pos) != 0x02014b50u) {
      *p_error = tr("Corrupt ZIP central directory entry.");
      return false;
    }

    const quint16 versionMadeBy = readU16(bytes + pos + 4);
    const quint16 flags = readU16(bytes + pos + 8);
    const quint16 method = readU16(bytes + pos + 10);
    const quint32 expectedCrc = readU32(bytes + pos + 16);
    const quint32 compressedSize = readU32(bytes + pos + 20);
    const quint32 uncompressedSize = readU32(bytes + pos + 24);
    const quint16 nameLen = readU16(bytes + pos + 28);
    const quint16 extraLen = readU16(bytes + pos + 30);
    const quint16 commentLen = readU16(bytes + pos + 32);
    const quint32 extAttr = readU32(bytes + pos + 38);
    const quint32 localHeaderOffset = readU32(bytes + pos + 42);

    const qsizetype entryEnd = pos + 46 + nameLen + extraLen + commentLen;
    if (entryEnd > cdEnd) {
      *p_error = tr("Truncated ZIP central directory entry.");
      return false;
    }

    if ((flags & 0x0001u) != 0) {
      *p_error = tr("Encrypted ZIP archives are not supported.");
      return false;
    }

    // Reject Unix symlinks (S_IFLNK = 0120000 in upper 16 bits of external attr).
    const quint8 hostOs = static_cast<quint8>(versionMadeBy >> 8);
    if (hostOs == 3 || hostOs == 19) {
      const quint32 unixMode = (extAttr >> 16) & 0xF000u;
      if (unixMode == 0xA000u) {
        *p_error = tr("Symbolic links inside theme archives are not allowed.");
        return false;
      }
    }

    const QByteArray rawName(reinterpret_cast<const char *>(bytes + pos + 46), nameLen);
    const QString nameStr = QString::fromUtf8(rawName);
    const bool isDirEntry =
        nameStr.endsWith(QLatin1Char('/')) || nameStr.endsWith(QLatin1Char('\\'));

    QString cleanRel;
    if (!isSafeRelativeZipPath(nameStr, &cleanRel)) {
      *p_error = tr("Unsafe path in theme archive: %1").arg(nameStr);
      return false;
    }

    // Skip .git / .github entries silently.
    const QStringList segments = cleanRel.split(QLatin1Char('/'));
    bool skipMeta = false;
    for (const QString &seg : segments) {
      if (isSkippedMetadataDir(seg)) {
        skipMeta = true;
        break;
      }
    }
    pos = entryEnd;
    if (skipMeta) {
      continue;
    }

    const QString loweredRel = cleanRel.toLower();
    if (isDirEntry) {
      const QString dirPath = PathUtils::concatenateFilePath(p_destDir, cleanRel);
      if (!QDir().mkpath(dirPath)) {
        *p_error = tr("Failed to create directory during extraction: %1").arg(cleanRel);
        return false;
      }
      continue;
    }

    if (seenPathsLower.contains(loweredRel)) {
      *p_error = tr("Duplicate file path in theme archive: %1").arg(cleanRel);
      return false;
    }
    seenPathsLower.insert(loweredRel);

    if (uncompressedSize > c_maxSingleFileBytes) {
      *p_error = tr("File in theme archive exceeds the maximum allowed size: %1").arg(cleanRel);
      return false;
    }

    // Validate local file header.
    if (static_cast<qsizetype>(localHeaderOffset) + 30 > size ||
        readU32(bytes + localHeaderOffset) != 0x04034b50u) {
      *p_error = tr("Corrupt ZIP local file header.");
      return false;
    }
    const quint16 localNameLen = readU16(bytes + localHeaderOffset + 26);
    const quint16 localExtraLen = readU16(bytes + localHeaderOffset + 28);
    const qsizetype dataOffset =
        static_cast<qsizetype>(localHeaderOffset) + 30 + localNameLen + localExtraLen;
    if (dataOffset + static_cast<qsizetype>(compressedSize) > size) {
      *p_error = tr("Truncated file data in ZIP archive.");
      return false;
    }

    QByteArray fileData;
    const qint64 remainingBudget = c_maxExtractedBytes - totalExtracted;
    if (remainingBudget <= 0) {
      *p_error = tr("Theme archive exceeds the maximum allowed extracted size.");
      return false;
    }

    if (method == 0) {
      if (compressedSize != uncompressedSize) {
        *p_error = tr("Corrupt stored entry in ZIP archive: %1").arg(cleanRel);
        return false;
      }
      if (compressedSize > remainingBudget) {
        *p_error = tr("Theme archive exceeds the maximum allowed extracted size.");
        return false;
      }
      fileData = QByteArray(reinterpret_cast<const char *>(bytes + dataOffset),
                            static_cast<qsizetype>(compressedSize));
    } else if (method == 8) {
      if (!inflateRawDeflate(bytes + dataOffset, compressedSize, uncompressedSize,
                             qMin(c_maxSingleFileBytes, remainingBudget), &fileData, p_error)) {
        return false;
      }
      if (static_cast<quint32>(fileData.size()) != uncompressedSize) {
        *p_error = tr("Decompressed size mismatch in theme archive: %1").arg(cleanRel);
        return false;
      }
    } else {
      *p_error = tr("Unsupported compression method (%1) in theme archive.").arg(method);
      return false;
    }

    const uLong actualCrc = crc32(0L, Z_NULL, 0);
    const quint32 computedCrc =
        static_cast<quint32>(crc32(actualCrc, reinterpret_cast<const Bytef *>(fileData.constData()),
                                   static_cast<uInt>(fileData.size())));
    if (computedCrc != expectedCrc) {
      *p_error = tr("CRC-32 checksum mismatch in theme archive: %1").arg(cleanRel);
      return false;
    }

    totalExtracted += fileData.size();

    const QString outFilePath = PathUtils::concatenateFilePath(p_destDir, cleanRel);
    const QFileInfo outInfo(outFilePath);
    if (!QDir().mkpath(outInfo.absolutePath())) {
      *p_error = tr("Failed to create parent directory for %1").arg(cleanRel);
      return false;
    }
    QFile outFile(outFilePath);
    if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      *p_error = tr("Failed to write extracted file: %1").arg(cleanRel);
      return false;
    }
    if (outFile.write(fileData) != fileData.size()) {
      *p_error = tr("Failed to write full extracted file: %1").arg(cleanRel);
      return false;
    }
    outFile.close();
  }

  return true;
}

const QStringList &ThemePackageService::allowedHosts(RemoteSource p_source) {
  static const QStringList giteeHosts{QStringLiteral("gitee.com"),
                                      QStringLiteral("raw.giteeusercontent.com")};
  static const QStringList githubHosts{QStringLiteral("github.com"),
                                       QStringLiteral("api.github.com"),
                                       QStringLiteral("codeload.github.com")};
  return p_source == RemoteSource::GitHub ? githubHosts : giteeHosts;
}

ThemePackageService::ThemePackageService(QObject *p_parent) : QObject(p_parent) {
  qRegisterMetaType<ThemePackageService::StageResult>("vnotex::ThemePackageService::StageResult");
}

ThemePackageService::~ThemePackageService() {
  cancel();
  waitForWorkers();
}

void ThemePackageService::testSetEndpointOverride(const QUrl &p_baseUrl) {
  m_endpointOverride = p_baseUrl;
}

ThemePackageService::StageResult
ThemePackageService::stageLocalTheme(const QString &p_sourceDir, const QString &p_themesRoot,
                                     const QSet<QString> &p_bundledThemes,
                                     bool p_bundledThemesKnown) const {
  StageResult res;
  if (!p_bundledThemesKnown) {
    res.m_error = tr("Cannot install theme: bundled theme protection list is unavailable.");
    return res;
  }

  const QString srcTrimmed = p_sourceDir.trimmed();
  if (srcTrimmed.isEmpty()) {
    res.m_error = tr("Please specify a local theme folder.");
    return res;
  }
  if (FolderMetadataValidator::isLinkOrReparsePoint(srcTrimmed)) {
    res.m_error = tr("Refusing to install from a symbolic link or reparse point.");
    return res;
  }
  const QFileInfo srcInfo(srcTrimmed);
  if (!srcInfo.exists() || !srcInfo.isDir()) {
    res.m_error = tr("The specified folder does not exist.");
    return res;
  }

  if (p_themesRoot.isEmpty()) {
    res.m_error = tr("Themes directory is not configured.");
    return res;
  }
  if (!QDir().mkpath(p_themesRoot)) {
    res.m_error = tr("Failed to create themes directory: %1").arg(p_themesRoot);
    return res;
  }

  if (pathsOverlap(srcTrimmed, p_themesRoot)) {
    res.m_error = tr("The source folder cannot overlap with VNote's themes directory.");
    return res;
  }

  const QString singleName = PathUtils::dirName(srcInfo.absoluteFilePath());
  QVector<QPair<QString, QString>> candidates;
  if (!discoverCandidates(srcInfo.absoluteFilePath(), singleName, &candidates, &res.m_error)) {
    return res;
  }

  // Reject bundled theme collisions upfront before copying.
  for (const auto &cand : candidates) {
    if (containsCaseInsensitive(p_bundledThemes, cand.first)) {
      res.m_error = tr("Cannot overwrite built-in theme \"%1\".").arg(cand.first);
      return res;
    }
  }

  // Stage directly inside p_themesRoot so final rename stays on the same filesystem.
  auto tempDir = QSharedPointer<QTemporaryDir>::create(
      PathUtils::concatenateFilePath(p_themesRoot, QStringLiteral(".vx_theme_stage_XXXXXX")));
  if (!tempDir->isValid()) {
    res.m_error = tr("Failed to create staging directory in themes folder.");
    return res;
  }

  auto batch = QSharedPointer<StagingBatch>::create();
  batch->m_tempDir = tempDir;
  batch->m_themesRoot = p_themesRoot;
  batch->m_isRemote = false;

  qint64 totalBytes = 0;
  int totalFiles = 0;
  for (const auto &cand : candidates) {
    const QString stagedPath = PathUtils::concatenateFilePath(tempDir->path(), cand.first);
    if (!copyTreeNonFollowing(cand.second, stagedPath, &totalBytes, &totalFiles, &res.m_error)) {
      return res;
    }
    if (!isValidThemeFolderStrict(stagedPath)) {
      res.m_error = tr("Staged theme \"%1\" is missing a valid palette.json.").arg(cand.first);
      return res;
    }
    batch->m_themes.append(StagedTheme{cand.first, stagedPath});

    QString existingName;
    if (!resolveExistingThemeName(p_themesRoot, cand.first, &existingName, &res.m_error)) {
      return res;
    }
    if (!existingName.isEmpty()) {
      batch->m_existingCustomThemes.append(existingName);
    }
  }

  res.m_ok = true;
  res.m_batch = batch;
  return res;
}

ThemePackageService::CommitResult
ThemePackageService::commitStagedBatch(const QSharedPointer<StagingBatch> &p_batch,
                                       const QSet<QString> &p_bundledThemes,
                                       bool p_bundledThemesKnown, bool p_overwriteAllCustom,
                                       const QSet<QString> &p_allowedOverwriteNames) const {
  CommitResult res;
  if (!p_bundledThemesKnown) {
    res.m_error = tr("Cannot install theme: bundled theme protection list is unavailable.");
    return res;
  }
  if (!p_batch || !p_batch->m_tempDir || !p_batch->m_tempDir->isValid() ||
      p_batch->m_themes.isEmpty()) {
    res.m_error = tr("No staged themes to install.");
    return res;
  }

  const QString themesRoot = p_batch->m_themesRoot;
  if (!QDir().mkpath(themesRoot)) {
    res.m_error = tr("Failed to create themes directory: %1").arg(themesRoot);
    return res;
  }

  // Preflight all candidates before mutating any destination folder.
  for (const auto &staged : p_batch->m_themes) {
    if (!isValidThemeName(staged.m_name)) {
      res.m_error = tr("Invalid theme name: %1").arg(staged.m_name);
      return res;
    }
    if (containsCaseInsensitive(p_bundledThemes, staged.m_name)) {
      res.m_error = tr("Cannot overwrite built-in theme \"%1\".").arg(staged.m_name);
      return res;
    }
    if (!isValidThemeFolderStrict(staged.m_stagedPath)) {
      res.m_error = tr("Staged theme \"%1\" is invalid.").arg(staged.m_name);
      return res;
    }
    if (FileUtils2::childExistsCaseInsensitive(themesRoot, staged.m_name)) {
      if (!p_overwriteAllCustom &&
          !containsCaseInsensitive(p_allowedOverwriteNames, staged.m_name)) {
        res.m_error = tr("Theme \"%1\" already exists.").arg(staged.m_name);
        return res;
      }
    }
  }

  struct AppliedEntry {
    QString destPath;
    QString originalExistingPath;
    QString backupPath;
    bool hadExisting = false;
  };
  QVector<AppliedEntry> applied;
  applied.reserve(p_batch->m_themes.size());

  QStringList retainedBackups;
  QStringList unremovedInstalls;
  auto rollback = [&]() {
    for (int i = applied.size() - 1; i >= 0; --i) {
      const auto &entry = applied[i];
      QString rmErr;
      const bool removed = FileUtils2::removeStagingDir(entry.destPath, &rmErr);
      if (!removed) {
        unremovedInstalls.append(rmErr.isEmpty()
                                     ? entry.destPath
                                     : QStringLiteral("%1 (%2)").arg(entry.destPath, rmErr));
      }
      if (entry.hadExisting && !entry.backupPath.isEmpty() && QFileInfo::exists(entry.backupPath)) {
        const QString restoreTarget =
            entry.originalExistingPath.isEmpty() ? entry.destPath : entry.originalExistingPath;
        if (!removed || !QDir().rename(entry.backupPath, restoreTarget)) {
          // Preserve the backup directory so user data is never silently lost.
          p_batch->m_tempDir->setAutoRemove(false);
          retainedBackups.append(entry.backupPath);
        }
      }
    }
    if (!unremovedInstalls.isEmpty()) {
      res.m_error +=
          QLatin1Char('\n') + tr("Could not remove partial installation(s) during rollback: %1")
                                  .arg(unremovedInstalls.join(QStringLiteral(", ")));
    }
    if (!retainedBackups.isEmpty()) {
      res.m_error +=
          QLatin1Char('\n') +
          tr("Could not restore all previous themes automatically; backup(s) retained at: %1")
              .arg(retainedBackups.join(QStringLiteral(", ")));
    }
  };

  QDir rootDir(themesRoot);
  for (const auto &staged : p_batch->m_themes) {
    const QString destPath = PathUtils::concatenateFilePath(themesRoot, staged.m_name);
    AppliedEntry record;
    record.destPath = destPath;

    QString existingName;
    if (!resolveExistingThemeName(themesRoot, staged.m_name, &existingName, &res.m_error)) {
      rollback();
      return res;
    }
    const QString existingPath = existingName.isEmpty()
                                     ? QString()
                                     : PathUtils::concatenateFilePath(themesRoot, existingName);

    if (!existingPath.isEmpty()) {
      // Match authorization against the actual resolved on-disk folder name.
      const bool authorized =
          p_overwriteAllCustom ||
          (FileUtils2::isPlatformNameCaseSensitive()
               ? p_allowedOverwriteNames.contains(existingName)
               : containsCaseInsensitive(p_allowedOverwriteNames, existingName));
      if (!authorized) {
        res.m_error = tr("Theme \"%1\" already exists.").arg(existingName);
        rollback();
        return res;
      }
      record.hadExisting = true;
      record.originalExistingPath = existingPath;
      record.backupPath = PathUtils::concatenateFilePath(
          p_batch->m_tempDir->path(),
          QStringLiteral("_backup_%1_%2")
              .arg(staged.m_name, QUuid::createUuid().toString(QUuid::Id128).left(8)));
      if (!QDir().rename(existingPath, record.backupPath)) {
        res.m_error =
            tr("Failed to back up existing theme \"%1\" before overwriting.").arg(staged.m_name);
        rollback();
        return res;
      }
    }

    if (!QDir().rename(staged.m_stagedPath, destPath)) {
      if (record.hadExisting && QFileInfo::exists(record.backupPath)) {
        if (!QDir().rename(record.backupPath, existingPath)) {
          p_batch->m_tempDir->setAutoRemove(false);
          retainedBackups.append(record.backupPath);
        }
      }
      res.m_error = tr("Failed to install theme \"%1\".").arg(staged.m_name);
      rollback();
      return res;
    }

    applied.append(record);
    res.m_installedThemes.append(staged.m_name);
  }

  // All entries installed cleanly; backups live inside p_batch->m_tempDir and
  // will be cleaned up when the batch is dropped.
  res.m_ok = true;
  return res;
}

ThemePackageService::RemoveResult
ThemePackageService::removeThemes(const QStringList &p_themeNames, const QString &p_themesRoot,
                                  const QSet<QString> &p_bundledThemes,
                                  bool p_bundledThemesKnown) const {
  RemoveResult res;
  if (!p_bundledThemesKnown) {
    res.m_error = tr("Cannot delete theme: bundled theme protection list is unavailable.");
    return res;
  }
  if (p_themeNames.isEmpty()) {
    res.m_error = tr("No theme specified for deletion.");
    return res;
  }
  if (p_themesRoot.isEmpty() || !QDir(p_themesRoot).exists()) {
    res.m_error = tr("Themes directory does not exist.");
    return res;
  }

  struct Target {
    QString name;
    QString fullPath;
  };
  QVector<Target> targets;
  QSet<QString> seenPaths;

  // Preflight every requested theme name before mutating anything.
  for (const QString &rawName : p_themeNames) {
    if (!isValidThemeName(rawName)) {
      res.m_error = tr("Invalid theme name: %1").arg(rawName);
      return res;
    }
    if (containsCaseInsensitive(p_bundledThemes, rawName)) {
      res.m_error = tr("Cannot delete built-in theme \"%1\".").arg(rawName);
      return res;
    }
    QString existingName;
    if (!resolveExistingThemeName(p_themesRoot, rawName, &existingName, &res.m_error)) {
      return res;
    }
    if (existingName.isEmpty()) {
      continue;
    }
    // On case-sensitive filesystems require exact match so we never delete a
    // different folder than the one confirmed.
    if (FileUtils2::isPlatformNameCaseSensitive() && existingName != rawName) {
      res.m_error = tr("Theme folder name mismatch: expected \"%1\", found \"%2\".")
                        .arg(rawName, existingName);
      return res;
    }
    if (containsCaseInsensitive(p_bundledThemes, existingName)) {
      res.m_error = tr("Cannot delete built-in theme \"%1\".").arg(existingName);
      return res;
    }
    const QString fullPath = PathUtils::concatenateFilePath(p_themesRoot, existingName);
    if (FolderMetadataValidator::isLinkOrReparsePoint(fullPath)) {
      res.m_error = tr("Refusing to delete symbolic link or reparse point: %1").arg(existingName);
      return res;
    }
    if (!isValidThemeFolderStrict(fullPath)) {
      res.m_error = tr("Refusing to delete \"%1\": not a valid theme folder.").arg(existingName);
      return res;
    }
    if (seenPaths.contains(fullPath)) {
      continue;
    }
    seenPaths.insert(fullPath);
    targets.append(Target{existingName, fullPath});
  }

  if (targets.isEmpty()) {
    res.m_ok = true;
    return res;
  }

  // Stage all removals by same-filesystem rename into a temporary trash folder
  // so a mid-batch failure rolls back cleanly without partial deletion.
  QTemporaryDir trashDir(
      PathUtils::concatenateFilePath(p_themesRoot, QStringLiteral(".vx_theme_trash_XXXXXX")));
  if (!trashDir.isValid()) {
    res.m_error = tr("Failed to create temporary trash directory in themes folder.");
    return res;
  }

  struct MovedTarget {
    QString name;
    QString originalPath;
    QString trashedPath;
  };
  QVector<MovedTarget> moved;
  moved.reserve(targets.size());

  auto rollback = [&]() {
    QStringList retained;
    for (int i = moved.size() - 1; i >= 0; --i) {
      if (!QDir().rename(moved[i].trashedPath, moved[i].originalPath)) {
        trashDir.setAutoRemove(false);
        retained.append(moved[i].trashedPath);
      }
    }
    if (!retained.isEmpty()) {
      res.m_error +=
          QLatin1Char('\n') + tr("Could not restore all themes after failure; retained at: %1")
                                  .arg(retained.join(QStringLiteral(", ")));
    }
  };

  for (const auto &t : targets) {
    const QString trashedPath = PathUtils::concatenateFilePath(
        trashDir.path(),
        QStringLiteral("%1_%2").arg(t.name, QUuid::createUuid().toString(QUuid::Id128).left(8)));
    if (!QDir().rename(t.fullPath, trashedPath)) {
      res.m_error = tr("Failed to remove theme \"%1\".").arg(t.name);
      rollback();
      return res;
    }
    moved.append(MovedTarget{t.name, t.fullPath, trashedPath});
  }

  // Logical commit point reached: all themes are out of p_themesRoot.
  for (const auto &m : moved) {
    res.m_removedThemes.append(m.name);
  }

  // Best-effort purge of trashDir (auto-removed on scope exit too).
  QString purgeErr;
  if (!FileUtils2::removeStagingDir(trashDir.path(), &purgeErr)) {
    qWarning() << "ThemePackageService: failed to purge trash dir" << trashDir.path() << ":"
               << purgeErr;
  }

  res.m_ok = true;
  return res;
}

bool ThemePackageService::isHostAllowed(RemoteSource p_source, const QUrl &p_url) const {
  if (!p_url.isValid()) {
    return false;
  }
  if (m_endpointOverride.isValid() && !m_endpointOverride.isEmpty()) {
    return p_url.scheme() == m_endpointOverride.scheme() &&
           p_url.host().compare(m_endpointOverride.host(), Qt::CaseInsensitive) == 0 &&
           p_url.port(-1) == m_endpointOverride.port(-1);
  }
  if (p_url.scheme() != QLatin1String("https")) {
    return false;
  }
  const QString host = p_url.host().toLower();
  const auto &hosts = allowedHosts(p_source);
  for (const QString &allowed : hosts) {
    if (host == allowed) {
      return true;
    }
  }
  return false;
}

QUrl ThemePackageService::buildGitHubArchiveUrl(const QString &p_owner, const QString &p_repo,
                                                const QString &p_ref) const {
  if (m_endpointOverride.isValid() && !m_endpointOverride.isEmpty()) {
    QUrl url = m_endpointOverride;
    url.setPath(QStringLiteral("/%1/%2/archive/%3.zip").arg(p_owner, p_repo, p_ref));
    return url;
  }
  return QUrl(
      QStringLiteral("https://github.com/%1/%2/archive/%3.zip").arg(p_owner, p_repo, p_ref));
}

QUrl ThemePackageService::buildGiteeApiUrl(const QString &p_owner, const QString &p_repo) const {
  if (m_endpointOverride.isValid() && !m_endpointOverride.isEmpty()) {
    QUrl url = m_endpointOverride;
    url.setPath(QStringLiteral("/api/v5/repos/%1/%2").arg(p_owner, p_repo));
    return url;
  }
  return QUrl(QStringLiteral("https://gitee.com/api/v5/repos/%1/%2").arg(p_owner, p_repo));
}

QUrl ThemePackageService::buildGiteeArchiveUrl(const QString &p_owner, const QString &p_repo,
                                               const QString &p_branch) const {
  const QString encodedBranch = QString::fromUtf8(QUrl::toPercentEncoding(p_branch));
  if (m_endpointOverride.isValid() && !m_endpointOverride.isEmpty()) {
    QUrl url = m_endpointOverride;
    url.setPath(
        QStringLiteral("/%1/%2/repository/archive/%3.zip").arg(p_owner, p_repo, encodedBranch));
    return url;
  }
  return QUrl(QStringLiteral("https://gitee.com/%1/%2/repository/archive/%3.zip")
                  .arg(p_owner, p_repo, encodedBranch));
}

QUrl ThemePackageService::buildGiteeTreeApiUrl(const QString &p_owner, const QString &p_repo,
                                               const QString &p_branch) const {
  const QString encodedBranch = QString::fromUtf8(QUrl::toPercentEncoding(p_branch));
  if (m_endpointOverride.isValid() && !m_endpointOverride.isEmpty()) {
    QUrl url = m_endpointOverride;
    url.setPath(
        QStringLiteral("/api/v5/repos/%1/%2/git/trees/%3").arg(p_owner, p_repo, encodedBranch));
    url.setQuery(QStringLiteral("recursive=1"));
    return url;
  }
  QUrl url(QStringLiteral("https://gitee.com/api/v5/repos/%1/%2/git/trees/%3")
               .arg(p_owner, p_repo, encodedBranch));
  url.setQuery(QStringLiteral("recursive=1"));
  return url;
}

QUrl ThemePackageService::buildGiteeRawFileUrl(const QString &p_owner, const QString &p_repo,
                                               const QString &p_branch,
                                               const QString &p_relPath) const {
  const QString encodedBranch = QString::fromUtf8(QUrl::toPercentEncoding(p_branch));
  QStringList encodedParts;
  const QStringList parts = p_relPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  encodedParts.reserve(parts.size());
  for (const QString &part : parts) {
    encodedParts.append(QString::fromUtf8(QUrl::toPercentEncoding(part)));
  }
  const QString encodedPath = encodedParts.join(QLatin1Char('/'));
  if (m_endpointOverride.isValid() && !m_endpointOverride.isEmpty()) {
    QUrl url = m_endpointOverride;
    url.setPath(
        QStringLiteral("/%1/%2/raw/%3/%4").arg(p_owner, p_repo, encodedBranch, encodedPath));
    return url;
  }
  return QUrl(QStringLiteral("https://gitee.com/%1/%2/raw/%3/%4")
                  .arg(p_owner, p_repo, encodedBranch, encodedPath));
}

bool ThemePackageService::downloadBytes(QNetworkAccessManager &p_nam, RemoteSource p_source,
                                        const QUrl &p_url, qint64 p_maxBytes, QByteArray *p_outData,
                                        QString *p_error) const {
  QUrl currentUrl = p_url;
  for (int hop = 0; hop <= c_maxRedirects; ++hop) {
    if (isCancelled()) {
      *p_error = tr("Cancelled.");
      return false;
    }
    if (!isHostAllowed(p_source, currentUrl)) {
      *p_error = tr("Refusing to contact unexpected host: %1").arg(currentUrl.host());
      return false;
    }

    QNetworkReply *reply = p_nam.get(buildRequest(currentUrl));
    QByteArray buffer;
    bool overflow = false;
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [&]() {
      const QByteArray chunk = reply->readAll();
      if (buffer.size() + chunk.size() > p_maxBytes) {
        overflow = true;
        reply->abort();
        return;
      }
      buffer.append(chunk);
    });

    bool timedOut = false;
    bool cancelled = false;
    const int timeoutMs = p_maxBytes <= c_maxApiBytes ? c_apiTimeoutMs : c_requestTimeoutMs;
    waitForReply(reply, timeoutMs, [this]() { return isCancelled(); }, &timedOut, &cancelled);

    if (cancelled || isCancelled()) {
      reply->deleteLater();
      *p_error = tr("Cancelled.");
      return false;
    }
    if (overflow) {
      reply->deleteLater();
      *p_error = tr("Downloaded file exceeds the maximum allowed size.");
      return false;
    }
    if (timedOut) {
      reply->deleteLater();
      *p_error = tr("The request to %1 timed out.").arg(currentUrl.host());
      return false;
    }

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QUrl redirectTarget =
        reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();

    if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) &&
        redirectTarget.isValid() && !redirectTarget.isEmpty()) {
      reply->deleteLater();
      if (hop == c_maxRedirects) {
        *p_error = tr("Too many redirects while downloading theme.");
        return false;
      }
      currentUrl = currentUrl.resolved(redirectTarget);
      continue;
    }

    if (reply->error() != QNetworkReply::NoError) {
      *p_error = reply->errorString();
      reply->deleteLater();
      return false;
    }
    if (status < 200 || status >= 300) {
      *p_error = tr("Server returned HTTP %1.").arg(status);
      reply->deleteLater();
      return false;
    }

    const QByteArray tail = reply->readAll();
    if (buffer.size() + tail.size() > p_maxBytes) {
      reply->deleteLater();
      *p_error = tr("Downloaded file exceeds the maximum allowed size.");
      return false;
    }
    buffer.append(tail);
    reply->deleteLater();

    *p_outData = std::move(buffer);
    return true;
  }

  *p_error = tr("Too many redirects while downloading theme.");
  return false;
}

QString ThemePackageService::resolveRemoteCommit(QNetworkAccessManager &p_nam,
                                                 RemoteSource p_source, const QString &p_owner,
                                                 const QString &p_repo,
                                                 const QString &p_branch) const {
  // Request just the tip, not the full diff of a potentially large commit.
  QUrl url;
  if (p_source == RemoteSource::GitHub) {
    url = m_endpointOverride.isEmpty() ? QUrl(QStringLiteral("https://api.github.com"))
                                       : m_endpointOverride;
    url.setPath(QStringLiteral("/repos/%1/%2/commits").arg(p_owner, p_repo));
    url.setQuery(QStringLiteral("per_page=1"));
  } else {
    url = buildGiteeApiUrl(p_owner, p_repo);
    url.setPath(url.path() + QStringLiteral("/commits"));
    url.setQuery(QStringLiteral("per_page=1&sha=") +
                 QString::fromLatin1(QUrl::toPercentEncoding(p_branch)));
  }

  QByteArray body;
  QString error;
  if (!downloadBytes(p_nam, p_source, url, c_maxApiBytes, &body, &error)) {
    return {};
  }
  const auto commits = QJsonDocument::fromJson(body).array();
  if (commits.size() != 1) {
    return {};
  }
  const QString sha = commits.at(0).toObject().value(QStringLiteral("sha")).toString();
  static const QRegularExpression fullSha(QStringLiteral("\\A[0-9a-fA-F]{40}\\z"));
  return fullSha.match(sha).hasMatch() ? sha.toLower() : QString();
}

bool ThemePackageService::resolveGiteeDefaultBranch(QNetworkAccessManager &p_nam,
                                                    const QString &p_owner, const QString &p_repo,
                                                    QString *p_branch, QString *p_error) const {
  QByteArray apiBody;
  if (!downloadBytes(p_nam, RemoteSource::Gitee, buildGiteeApiUrl(p_owner, p_repo), c_maxApiBytes,
                     &apiBody, p_error)) {
    return false;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(apiBody);
  if (!doc.isObject()) {
    *p_error = tr("Invalid repository metadata response from Gitee.");
    return false;
  }
  const QString branch = doc.object().value(QStringLiteral("default_branch")).toString().trimmed();
  if (branch.isEmpty() || branch.contains(QLatin1Char('/')) || branch.contains(QLatin1Char('\\')) ||
      branch.contains(QStringLiteral(".."))) {
    *p_error = tr("Could not determine the default branch for Gitee repository %1/%2.")
                   .arg(p_owner, p_repo);
    return false;
  }
  *p_branch = branch;
  return true;
}

void ThemePackageService::emitProgress(quint64 p_opId, const QString &p_message, int p_done,
                                       int p_total) const {
  auto *self = const_cast<ThemePackageService *>(this);
  QMetaObject::invokeMethod(
      self,
      [self, p_opId, p_message, p_done, p_total]() {
        emit self->remoteProgress(p_opId, p_message, p_done, p_total);
      },
      Qt::QueuedConnection);
}

bool ThemePackageService::downloadGiteeTreeFallback(quint64 p_opId, QNetworkAccessManager &p_nam,
                                                    const QString &p_owner, const QString &p_repo,
                                                    const QString &p_branch,
                                                    const QString &p_destDir,
                                                    QString *p_error) const {
  qInfo() << "ThemePackageService: falling back to Gitee git/trees API for"
          << QStringLiteral("%1/%2").arg(p_owner, p_repo) << "branch" << p_branch;
  emitProgress(p_opId, tr("Fetching file list from Gitee (%1/%2)...").arg(p_owner, p_repo), 0, 0);
  QByteArray treeBody;
  if (!downloadBytes(p_nam, RemoteSource::Gitee, buildGiteeTreeApiUrl(p_owner, p_repo, p_branch),
                     c_maxApiBytes, &treeBody, p_error)) {
    qWarning() << "ThemePackageService: Gitee git/trees failed:" << *p_error;
    return false;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(treeBody);
  if (!doc.isObject()) {
    *p_error = tr("Invalid repository tree response from Gitee.");
    return false;
  }
  const QJsonArray tree = doc.object().value(QStringLiteral("tree")).toArray();
  if (tree.isEmpty()) {
    *p_error = tr("Gitee repository tree is empty.");
    return false;
  }

  // Collect all safe blob paths first so we can filter to only the theme root
  // (or valid 1-level theme subdirectories) and avoid downloading unrelated
  // screenshots/docs.
  QStringList allBlobPaths;
  bool rootHasPalette = false;
  QSet<QString> themeSubdirs;
  for (const QJsonValue &val : tree) {
    if (!val.isObject()) {
      continue;
    }
    const QJsonObject item = val.toObject();
    if (item.value(QStringLiteral("type")).toString() != QLatin1String("blob")) {
      continue;
    }
    const QString rawPath = item.value(QStringLiteral("path")).toString();
    QString cleanRel;
    if (!isSafeRelativeZipPath(rawPath, &cleanRel)) {
      *p_error = tr("Unsafe path in Gitee repository tree: %1").arg(rawPath);
      return false;
    }
    const QStringList segments = cleanRel.split(QLatin1Char('/'));
    bool skipMeta = false;
    for (const QString &seg : segments) {
      if (isSkippedMetadataDir(seg)) {
        skipMeta = true;
        break;
      }
    }
    if (skipMeta) {
      continue;
    }
    allBlobPaths.append(cleanRel);
    if (segments.size() == 1 && segments.first() == c_paletteFileName) {
      rootHasPalette = true;
    } else if (segments.size() == 2 && segments[1] == c_paletteFileName) {
      themeSubdirs.insert(segments[0]);
    }
  }

  if (!rootHasPalette && themeSubdirs.isEmpty()) {
    *p_error = tr("Not a valid theme folder or theme pack: missing palette.json.");
    return false;
  }

  QStringList filesToDownload;
  for (const QString &rel : allBlobPaths) {
    if (rootHasPalette) {
      filesToDownload.append(rel);
    } else {
      const int slash = rel.indexOf(QLatin1Char('/'));
      if (slash > 0 && themeSubdirs.contains(rel.left(slash))) {
        filesToDownload.append(rel);
      }
    }
  }

  if (filesToDownload.size() > c_maxArchiveEntries) {
    *p_error = tr("Theme repository contains too many files.");
    return false;
  }

  if (!QDir().mkpath(p_destDir)) {
    *p_error = tr("Failed to create staging directory.");
    return false;
  }

  QSet<QString> seenPathsLower;
  qint64 totalBytes = 0;
  const int fileCount = filesToDownload.size();
  int fileIdx = 0;
  for (const QString &rel : filesToDownload) {
    if (isCancelled()) {
      *p_error = tr("Cancelled.");
      return false;
    }
    ++fileIdx;
    emitProgress(p_opId, tr("Downloading %1 (%2/%3)...").arg(rel).arg(fileIdx).arg(fileCount),
                 fileIdx - 1, fileCount);
    const QString lowered = rel.toLower();
    if (seenPathsLower.contains(lowered)) {
      *p_error = tr("Duplicate file path in theme repository: %1").arg(rel);
      return false;
    }
    seenPathsLower.insert(lowered);

    const qint64 remaining = c_maxExtractedBytes - totalBytes;
    if (remaining <= 0) {
      *p_error = tr("Theme repository exceeds the maximum allowed size.");
      return false;
    }

    QByteArray fileData;
    if (!downloadBytes(p_nam, RemoteSource::Gitee,
                       buildGiteeRawFileUrl(p_owner, p_repo, p_branch, rel),
                       qMin(c_maxSingleFileBytes, remaining), &fileData, p_error)) {
      return false;
    }
    if (QFileInfo(rel).fileName() == c_paletteFileName) {
      QJsonParseError parseErr;
      const QJsonDocument paletteDoc = QJsonDocument::fromJson(fileData, &parseErr);
      if (parseErr.error != QJsonParseError::NoError || !paletteDoc.isObject()) {
        *p_error = tr("Downloaded palette.json is not valid JSON (%1).").arg(rel);
        return false;
      }
    }
    totalBytes += fileData.size();

    const QString outFilePath = PathUtils::concatenateFilePath(p_destDir, rel);
    if (!QDir().mkpath(QFileInfo(outFilePath).absolutePath())) {
      *p_error = tr("Failed to create parent directory for %1").arg(rel);
      return false;
    }
    QFile outFile(outFilePath);
    if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      *p_error = tr("Failed to write downloaded file: %1").arg(rel);
      return false;
    }
    if (outFile.write(fileData) != fileData.size() || !outFile.flush()) {
      *p_error = tr("Failed to write full downloaded file: %1").arg(rel);
      return false;
    }
    outFile.close();
  }

  return true;
}

ThemePackageService::StageResult ThemePackageService::downloadAndStageRemoteSync(
    quint64 p_opId, const RemoteRepoSpec &p_spec, const QString &p_themesRoot,
    const QSet<QString> &p_bundledThemes, bool p_bundledThemesKnown) const {
  StageResult res;
  if (!p_bundledThemesKnown) {
    res.m_error = tr("Cannot install theme: bundled theme protection list is unavailable.");
    return res;
  }

  QString owner;
  QString repoName;
  QString normalizedRepo;
  const auto source = p_spec.m_source;
  if (!parseRepoSpec(p_spec.m_repo, &owner, &repoName, &normalizedRepo)) {
    res.m_error =
        tr("Invalid repository format \"%1\". Expected \"user/repo\".").arg(p_spec.m_repo);
    return res;
  }

  if (p_themesRoot.isEmpty() || !QDir().mkpath(p_themesRoot)) {
    res.m_error = tr("Failed to prepare themes directory.");
    return res;
  }

  qInfo() << "ThemePackageService: checking remote theme" << sourceToString(source)
          << normalizedRepo;
  QNetworkAccessManager nam;
  QString branch = QStringLiteral("HEAD");
  if (source == RemoteSource::Gitee) {
    emitProgress(p_opId, tr("Resolving repository on Gitee (%1)...").arg(normalizedRepo), 0, 0);
    if (!resolveGiteeDefaultBranch(nam, owner, repoName, &branch, &res.m_error)) {
      qWarning() << "ThemePackageService: Gitee default branch resolution failed for"
                 << normalizedRepo << ":" << res.m_error;
      res.m_cancelled = isCancelled();
      return res;
    }
  }

  // Check palettes on the worker only for a matching revision. A broken or
  // incomplete local installation still needs the normal repair download.
  const auto palettesIntact = [&]() {
    const QDir root(p_themesRoot);
    for (const QString &name : p_spec.m_installedThemes) {
      const QString folder = root.filePath(name);
      if (isCancelled() || !isValidThemeName(name) || !isValidThemeFolderStrict(folder)) {
        return false;
      }
      QFile palette(QDir(folder).filePath(c_paletteFileName));
      if (!palette.open(QIODevice::ReadOnly) || palette.size() > c_maxSingleFileBytes ||
          !QJsonDocument::fromJson(palette.readAll()).isObject()) {
        return false;
      }
    }
    return !p_spec.m_installedThemes.isEmpty();
  };

  // Metadata may be unavailable (e.g. API rate limits). Keep the original branch
  // download in that case, but never claim a revision for an unpinned package.
  const QString commit = resolveRemoteCommit(nam, source, owner, repoName, branch);
  if (isCancelled()) {
    res.m_cancelled = true;
    res.m_error = tr("Cancelled.");
    return res;
  }
  if (!commit.isEmpty() && commit == p_spec.m_installedCommit && palettesIntact()) {
    res.m_ok = true;
    res.m_upToDate = true;
    return res;
  }

  const QString &ref = commit.isEmpty() ? branch : commit;
  QUrl archiveUrl;
  if (source == RemoteSource::GitHub) {
    emitProgress(p_opId, tr("Downloading archive from GitHub (%1)...").arg(normalizedRepo), 0, 0);
    archiveUrl = buildGitHubArchiveUrl(owner, repoName, ref);
  } else {
    emitProgress(p_opId, tr("Downloading archive from Gitee (%1)...").arg(normalizedRepo), 0, 0);
    archiveUrl = buildGiteeArchiveUrl(owner, repoName, ref);
  }

  QByteArray zipData;
  if (!downloadBytes(nam, source, archiveUrl, c_maxArchiveBytes, &zipData, &res.m_error)) {
    qWarning() << "ThemePackageService: archive download failed for" << normalizedRepo << ":"
               << res.m_error;
    res.m_cancelled = isCancelled();
    return res;
  }
  if (isCancelled()) {
    res.m_cancelled = true;
    res.m_error = tr("Cancelled.");
    return res;
  }

  // Gitee requires login for /repository/archive/<branch>.zip and returns an
  // HTML login page (HTTP 200) instead of a ZIP. Only fall back when the
  // archive request succeeded with a non-ZIP body; transport/HTTP errors fail
  // immediately above.
  const bool looksLikeZip = zipData.size() >= 4 && zipData[0] == 'P' && zipData[1] == 'K' &&
                            (zipData[2] == 3 || zipData[2] == 5);
  if (!looksLikeZip && source == RemoteSource::GitHub) {
    res.m_error = tr("Downloaded file is not a valid ZIP archive.");
    return res;
  }
  auto tempDir = QSharedPointer<QTemporaryDir>::create(
      PathUtils::concatenateFilePath(p_themesRoot, QStringLiteral(".vx_theme_stage_XXXXXX")));
  if (!tempDir->isValid()) {
    res.m_error = tr("Failed to create staging directory in themes folder.");
    return res;
  }

  const QString extractRoot =
      PathUtils::concatenateFilePath(tempDir->path(), QStringLiteral("raw"));
  QString contentRoot = extractRoot;
  if (looksLikeZip) {
    if (!extractZipArchive(zipData, extractRoot, &res.m_error)) {
      return res;
    }
    // GitHub and Gitee wrap archive contents in a single top-level directory
    // (e.g. "<repo>-<branch>/"). Unwrap it if there is exactly one top-level dir
    // and no top-level files.
    QDir rawDir(extractRoot);
    const QFileInfoList topEntries =
        rawDir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    if (topEntries.size() == 1 && topEntries.first().isDir()) {
      contentRoot = topEntries.first().absoluteFilePath();
    }
  } else {
    res.m_error.clear();
    if (!downloadGiteeTreeFallback(p_opId, nam, owner, repoName, ref, extractRoot, &res.m_error)) {
      res.m_cancelled = isCancelled();
      return res;
    }
  }

  QVector<QPair<QString, QString>> candidates;
  if (!discoverCandidates(contentRoot, repoName, &candidates, &res.m_error)) {
    return res;
  }

  for (const auto &cand : candidates) {
    if (containsCaseInsensitive(p_bundledThemes, cand.first)) {
      res.m_error = tr("Cannot overwrite built-in theme \"%1\".").arg(cand.first);
      return res;
    }
  }

  auto batch = QSharedPointer<StagingBatch>::create();
  batch->m_tempDir = tempDir;
  batch->m_themesRoot = p_themesRoot;
  batch->m_isRemote = true;
  batch->m_source = source;
  batch->m_commit = commit;
  batch->m_repo = normalizedRepo;

  // Move each candidate into a dedicated staged slot inside tempDir so commit
  // can rename each theme folder directly.
  const QString readyRoot =
      PathUtils::concatenateFilePath(tempDir->path(), QStringLiteral("ready"));
  if (!QDir().mkpath(readyRoot)) {
    res.m_error = tr("Failed to prepare staged theme directory.");
    return res;
  }

  for (const auto &cand : candidates) {
    const QString stagedPath = PathUtils::concatenateFilePath(readyRoot, cand.first);
    if (!QDir().rename(cand.second, stagedPath)) {
      res.m_error = tr("Failed to stage theme \"%1\".").arg(cand.first);
      return res;
    }
    batch->m_themes.append(StagedTheme{cand.first, stagedPath});
    QString existingName;
    if (!resolveExistingThemeName(p_themesRoot, cand.first, &existingName, &res.m_error)) {
      return res;
    }
    if (!existingName.isEmpty()) {
      batch->m_existingCustomThemes.append(existingName);
    }
  }

  res.m_ok = true;
  res.m_batch = batch;
  return res;
}

quint64 ThemePackageService::startStageRemoteTheme(RemoteSource p_source, const QString &p_repo,
                                                   const QString &p_themesRoot,
                                                   const QSet<QString> &p_bundledThemes,
                                                   bool p_bundledThemesKnown) {
  bool expected = false;
  if (!m_busy.compare_exchange_strong(expected, true)) {
    return 0;
  }
  m_cancelled.store(false);
  const quint64 opId = m_nextOpId.fetch_add(1);

  auto future = QtConcurrent::run([this, opId, p_source, p_repo, p_themesRoot, p_bundledThemes,
                                   p_bundledThemesKnown]() {
    StageResult result = downloadAndStageRemoteSync(opId, {p_source, p_repo, {}, {}}, p_themesRoot,
                                                    p_bundledThemes, p_bundledThemesKnown);
    if (!result.m_ok && !result.m_cancelled) {
      qWarning() << "ThemePackageService: remote theme staging failed for" << p_repo << ":"
                 << result.m_error;
    }
    m_busy.store(false);
    QMetaObject::invokeMethod(
        this, [this, opId, result]() { emit remoteThemeStaged(opId, result); },
        Qt::QueuedConnection);
  });
  trackWorker(future);
  return opId;
}

quint64 ThemePackageService::startStageRemoteBatch(const QVector<RemoteRepoSpec> &p_repos,
                                                   const QString &p_themesRoot,
                                                   const QSet<QString> &p_bundledThemes,
                                                   bool p_bundledThemesKnown) {
  bool expected = false;
  if (!m_busy.compare_exchange_strong(expected, true)) {
    return 0;
  }
  m_cancelled.store(false);
  const quint64 opId = m_nextOpId.fetch_add(1);

  auto future = QtConcurrent::run([this, opId, p_repos, p_themesRoot, p_bundledThemes,
                                   p_bundledThemesKnown]() {
    const int total = p_repos.size();
    bool cancelled = false;
    for (int i = 0; i < total; ++i) {
      if (isCancelled()) {
        cancelled = true;
        break;
      }
      const auto &spec = p_repos[i];
      StageResult result = downloadAndStageRemoteSync(opId, spec, p_themesRoot, p_bundledThemes,
                                                      p_bundledThemesKnown);
      if (result.m_cancelled || isCancelled()) {
        cancelled = true;
        break;
      }
      if (!result.m_ok) {
        qWarning() << "ThemePackageService: batch remote theme staging failed for" << spec.m_repo
                   << ":" << result.m_error;
      }
      QMetaObject::invokeMethod(
          this, [this, opId, i, total, result]() { emit remoteRepoStaged(opId, i, total, result); },
          Qt::QueuedConnection);
    }
    m_busy.store(false);
    QMetaObject::invokeMethod(
        this, [this, opId, cancelled]() { emit remoteBatchFinished(opId, cancelled); },
        Qt::QueuedConnection);
  });
  trackWorker(future);
  return opId;
}

void ThemePackageService::cancel() { m_cancelled.store(true); }

void ThemePackageService::trackWorker(const QFuture<void> &p_worker) {
  QMutexLocker lock(&m_workerMutex);
  m_workers.erase(std::remove_if(m_workers.begin(), m_workers.end(),
                                 [](const QFuture<void> &p_f) { return p_f.isFinished(); }),
                  m_workers.end());
  m_workers.append(p_worker);
}

void ThemePackageService::waitForWorkers() {
  QVector<QFuture<void>> pending;
  {
    QMutexLocker lock(&m_workerMutex);
    pending.swap(m_workers);
  }
  for (auto &f : pending) {
    f.waitForFinished();
  }
}
