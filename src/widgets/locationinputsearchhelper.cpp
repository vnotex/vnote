#include "locationinputsearchhelper.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <utils/pathutils.h>
#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

bool LocationInputSearchHelper::isDirectLocation(const QString &p_text) {
  const QString trimmed = p_text.trimmed();
  if (trimmed.isEmpty()) {
    return false;
  }

  // URL scheme (http://, https://, file://, mailto:, etc.) or Windows drive letter (C:\, C:/).
  static const QRegularExpression schemeOrDriveRe(QStringLiteral("^[A-Za-z][A-Za-z0-9+.-]*:"));
  if (schemeOrDriveRe.match(trimmed).hasMatch()) {
    return true;
  }

  // Absolute, UNC, or home path.
  if (trimmed.startsWith(QLatin1Char('/')) || trimmed.startsWith(QLatin1Char('\\')) ||
      trimmed.startsWith(QStringLiteral("~/")) || trimmed.startsWith(QStringLiteral("~\\"))) {
    return true;
  }

  // Relative path or anchor.
  if (trimmed == QStringLiteral(".") || trimmed == QStringLiteral("..") ||
      trimmed.startsWith(QStringLiteral("./")) || trimmed.startsWith(QStringLiteral("../")) ||
      trimmed.startsWith(QStringLiteral(".\\")) || trimmed.startsWith(QStringLiteral("..\\")) ||
      trimmed.startsWith(QLatin1Char('#'))) {
    return true;
  }

  return false;
}

LocationInputParsedQuery LocationInputSearchHelper::parse(
    const QString &p_text, const QVector<LocationInputNotebook> &p_notebooks,
    const QString &p_pinnedNotebookId, const QString &p_pinnedNotebookName,
    const QString &p_pinnedTargetText) {
  LocationInputParsedQuery result;
  const QString trimmed = p_text.trimmed();
  if (trimmed.isEmpty()) {
    result.mode = LocationInputParsedQuery::Mode::Usage;
    return result;
  }

  // Pinned target (from confirming or Tab-completing a file/attachment) followed by '#'.
  if (!p_pinnedTargetText.isEmpty() && p_text.size() > p_pinnedTargetText.size() &&
      p_text.startsWith(p_pinnedTargetText) &&
      p_text.at(p_pinnedTargetText.size()) == QLatin1Char('#')) {
    result.mode = LocationInputParsedQuery::Mode::HeadingSearch;
    result.headingTarget = p_pinnedTargetText;
    result.headingFilter = p_text.mid(p_pinnedTargetText.size() + 1).trimmed();
    return result;
  }

  // Bare '#<filter>' searches headings in the current buffer.
  if (p_text.startsWith(QLatin1Char('#'))) {
    result.mode = LocationInputParsedQuery::Mode::HeadingSearch;
    result.headingTargetIsCurrentBuffer = true;
    result.headingFilter = p_text.mid(1).trimmed();
    return result;
  }

  if (p_text.startsWith(QLatin1Char('@'))) {
    const QString remainder = p_text.mid(1);

    // Pinned-ID retention for duplicate or case-equivalent notebook names.
    if (!p_pinnedNotebookId.isEmpty() && !p_pinnedNotebookName.isEmpty()) {
      const QString pinnedPrefix = p_pinnedNotebookName + QLatin1Char(' ');
      if (remainder.startsWith(pinnedPrefix, Qt::CaseSensitive)) {
        for (const auto &nb : p_notebooks) {
          if (nb.id == p_pinnedNotebookId) {
            result.mode = LocationInputParsedQuery::Mode::NodeSearch;
            result.notebookId = p_pinnedNotebookId;
            result.notebookName = p_pinnedNotebookName;
            result.keyword = remainder.mid(pinnedPrefix.size()).trimmed();
            return result;
          }
        }
      }
    }

    // Longest-prefix match on "<notebookName> " (case-insensitive, ties broken by order).
    const LocationInputNotebook *bestMatch = nullptr;
    for (const auto &nb : p_notebooks) {
      if (nb.name.isEmpty()) {
        continue;
      }
      const QString prefix = nb.name + QLatin1Char(' ');
      if (remainder.startsWith(prefix, Qt::CaseInsensitive)) {
        if (!bestMatch || nb.name.size() > bestMatch->name.size()) {
          bestMatch = &nb;
        }
      }
    }

    if (bestMatch) {
      result.mode = LocationInputParsedQuery::Mode::NodeSearch;
      result.notebookId = bestMatch->id;
      result.notebookName = bestMatch->name;
      result.keyword = remainder.mid(bestMatch->name.size() + 1).trimmed();
      return result;
    }

    result.mode = LocationInputParsedQuery::Mode::NotebookSelect;
    result.notebookFilter = remainder.trimmed();
    return result;
  }

  if (p_text.startsWith(QLatin1Char('!'))) {
    result.mode = LocationInputParsedQuery::Mode::AttachmentSearch;
    result.keyword = p_text.mid(1).trimmed();
    return result;
  }

  if (isDirectLocation(p_text)) {
    result.mode = LocationInputParsedQuery::Mode::PassThrough;
    return result;
  }

  result.mode = LocationInputParsedQuery::Mode::NodeSearch;
  result.keyword = trimmed;
  return result;
}

QVector<LocationInputNotebook>
LocationInputSearchHelper::filterNotebooks(const QVector<LocationInputNotebook> &p_notebooks,
                                           const QString &p_filter) {
  if (p_filter.isEmpty()) {
    return p_notebooks;
  }

  QVector<LocationInputNotebook> filtered;
  filtered.reserve(p_notebooks.size());
  for (const auto &nb : p_notebooks) {
    if (nb.name.contains(p_filter, Qt::CaseInsensitive)) {
      filtered.append(nb);
    }
  }
  return filtered;
}

QStringList LocationInputSearchHelper::filterAttachments(const QStringList &p_attachments,
                                                         const QString &p_filter) {
  if (p_filter.isEmpty()) {
    return p_attachments;
  }

  QStringList filtered;
  filtered.reserve(p_attachments.size());
  for (const QString &att : p_attachments) {
    if (att.contains(p_filter, Qt::CaseInsensitive)) {
      filtered.append(att);
    }
  }
  return filtered;
}

QVector<FileOutlineItem>
LocationInputSearchHelper::filterHeadings(const QVector<FileOutlineItem> &p_headings,
                                          const QString &p_filter) {
  if (p_filter.isEmpty()) {
    return p_headings;
  }

  QVector<FileOutlineItem> filtered;
  filtered.reserve(p_headings.size());
  for (const auto &item : p_headings) {
    if (item.title.contains(p_filter, Qt::CaseInsensitive) ||
        item.anchor.contains(p_filter, Qt::CaseInsensitive)) {
      filtered.append(item);
    }
  }
  return filtered;
}

bool LocationInputSearchHelper::splitLocalPathAndFragment(const QString &p_text,
                                                          const QString &p_selectedFilePath,
                                                          const QString &p_selectedFragment,
                                                          QString *p_outFilePath,
                                                          QString *p_outFragment) {
  if (p_outFilePath) {
    p_outFilePath->clear();
  }
  if (p_outFragment) {
    p_outFragment->clear();
  }
  if (p_text.isEmpty()) {
    return false;
  }

  // 1. Exact provenance match (unambiguous even when filenames contain '#').
  if (!p_selectedFilePath.isEmpty()) {
    if (!p_selectedFragment.isEmpty() &&
        p_text == p_selectedFilePath + QLatin1Char('#') + p_selectedFragment) {
      if (p_outFilePath) {
        *p_outFilePath = p_selectedFilePath;
      }
      if (p_outFragment) {
        *p_outFragment = p_selectedFragment;
      }
      return true;
    }
    if (p_text.size() > p_selectedFilePath.size() && p_text.startsWith(p_selectedFilePath) &&
        p_text.at(p_selectedFilePath.size()) == QLatin1Char('#')) {
      if (p_outFilePath) {
        *p_outFilePath = p_selectedFilePath;
      }
      if (p_outFragment) {
        *p_outFragment = p_text.mid(p_selectedFilePath.size() + 1);
      }
      return true;
    }
    if (p_text == p_selectedFilePath) {
      return false;
    }
  }

  // 2. Without provenance, never split if the whole text is a literal existing local file.
  if (QFileInfo(p_text).isFile()) {
    return false;
  }

  // 3. Otherwise try splitting at '#' from right to left and accept the first existing file prefix.
  int hashPos = p_text.lastIndexOf(QLatin1Char('#'));
  while (hashPos > 0) {
    const QString candidatePath = p_text.left(hashPos);
    if (QFileInfo(candidatePath).isFile()) {
      if (p_outFilePath) {
        *p_outFilePath = candidatePath;
      }
      if (p_outFragment) {
        *p_outFragment = p_text.mid(hashPos + 1);
      }
      return true;
    }
    hashPos = p_text.lastIndexOf(QLatin1Char('#'), hashPos - 1);
  }
  return false;
}

bool LocationInputSearchHelper::isValidAttachmentFileName(const QString &p_name) {
  if (p_name.isEmpty() || p_name == QLatin1String(".") || p_name == QLatin1String("..") ||
      p_name.contains(QChar::Null)) {
    return false;
  }
  return PathUtils::isLegalFileName(p_name);
}

QString LocationInputSearchHelper::normalizeAndValidateNotePath(const QString &p_rawPath,
                                                                QString *p_parentFolderPath,
                                                                QString *p_fileName) {
  if (p_parentFolderPath) {
    p_parentFolderPath->clear();
  }
  if (p_fileName) {
    p_fileName->clear();
  }

  QString normalized = p_rawPath.trimmed();
  normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
  if (normalized.isEmpty() || normalized.startsWith(QLatin1Char('/')) ||
      normalized.endsWith(QLatin1Char('/'))) {
    return QString();
  }

  const QStringList segments = normalized.split(QLatin1Char('/'), Qt::KeepEmptyParts);
  if (segments.isEmpty()) {
    return QString();
  }
  for (const QString &seg : segments) {
    if (!isValidAttachmentFileName(seg)) {
      return QString();
    }
  }

  if (p_fileName) {
    *p_fileName = segments.last();
  }
  if (p_parentFolderPath && segments.size() > 1) {
    *p_parentFolderPath = segments.mid(0, segments.size() - 1).join(QLatin1Char('/'));
  }
  return normalized;
}

QString LocationInputSearchHelper::normalizeAndValidateFolderPrefix(const QString &p_rawPath) {
  QString normalized = p_rawPath.trimmed();
  normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
  if (!normalized.endsWith(QLatin1Char('/'))) {
    return QString();
  }
  normalized.chop(1);
  return normalizeAndValidateNotePath(normalized);
}

QString LocationInputSearchHelper::buildFileSearchQueryJson(const QString &p_keyword,
                                                            bool p_includeFiles,
                                                            bool p_includeFolders,
                                                            int p_maxResults) {
  QJsonObject obj;
  obj.insert(QStringLiteral("pattern"), p_keyword);
  obj.insert(QStringLiteral("includeFiles"), p_includeFiles);
  obj.insert(QStringLiteral("includeFolders"), p_includeFolders);
  obj.insert(QString::fromLatin1(vxcore::kJsonKeyMatchTarget), QStringLiteral("name"));
  obj.insert(QStringLiteral("maxResults"), p_maxResults);
  return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

QString LocationInputSearchHelper::toRelativeLinkUrl(const QUrl &p_localFileUrl,
                                                     const QString &p_baseDir, bool p_prependDot) {
  if (!p_localFileUrl.isLocalFile() || p_baseDir.isEmpty()) {
    return p_localFileUrl.toString(QUrl::EncodeSpaces);
  }

  QString relative =
      QDir::fromNativeSeparators(PathUtils::relativePath(p_baseDir, p_localFileUrl.toLocalFile()));
  if (QDir::isAbsolutePath(relative)) {
    return p_localFileUrl.toString(QUrl::EncodeSpaces);
  }

  if (p_prependDot && !relative.startsWith(QLatin1Char('.'))) {
    relative.prepend(QStringLiteral("./"));
  }

  QUrl link;
  link.setPath(relative, QUrl::DecodedMode);
  if (p_localFileUrl.hasQuery()) {
    link.setQuery(p_localFileUrl.query(QUrl::FullyEncoded), QUrl::StrictMode);
  }
  if (p_localFileUrl.hasFragment()) {
    link.setFragment(p_localFileUrl.fragment(QUrl::FullyEncoded), QUrl::StrictMode);
  }
  return link.toString(QUrl::FullyEncoded);
}
