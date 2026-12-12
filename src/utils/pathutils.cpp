#include "pathutils.h"

#include <QDebug>
#include <QFileInfo>
#include <QImageReader>
#include <QRegularExpression>

using namespace vnotex;

const QString PathUtils::c_fileNameRegularExpression =
    QStringLiteral("\\A(?:[^\\\\/:\\*\\?\"<>\\|\\s]| )+\\z");

QString PathUtils::parentDirPath(const QString &p_path) {
  if (p_path.isEmpty()) {
    return p_path;
  }

  QFileInfo info(p_path);
  return cleanPath(info.absolutePath());
}

QString PathUtils::dirOrParentDirPath(const QString &p_path) {
  if (p_path.isEmpty()) {
    return p_path;
  }

  QFileInfo info(p_path);
  if (info.isDir()) {
    return p_path;
  } else {
    return info.absolutePath();
  }
}

bool PathUtils::isEmptyDir(const QString &p_path) {
  QFileInfo fi(p_path);
  if (!fi.exists()) {
    return true;
  }

  return fi.isDir() && QDir(p_path).isEmpty();
}

QString PathUtils::concatenateFilePath(const QString &p_dirPath, const QString &p_name) {
  QString dirPath = cleanPath(p_dirPath);
  if (p_name.isEmpty()) {
    return dirPath;
  }

  if (dirPath.isEmpty()) {
    return p_name;
  }

  return dirPath + "/" + p_name;
}

QString PathUtils::dirName(const QString &p_path) {
  Q_ASSERT(!QFileInfo::exists(p_path) || QFileInfo(p_path).isDir());
  return QDir(p_path).dirName();
}

QString PathUtils::fileName(const QString &p_path) {
  QFileInfo fi(p_path);
  return fi.fileName();
}

QString PathUtils::fileNameCheap(const QString &p_path) {
  int idx = p_path.lastIndexOf(QRegularExpression("[\\\\/]"));
  if (idx == -1) {
    return p_path;
  }
  return p_path.mid(idx + 1);
}

QString PathUtils::normalizePath(const QString &p_path) {
  Q_ASSERT(isLocalFile(p_path));

  auto absPath = QDir::cleanPath(QDir(p_path).absolutePath());
#if defined(Q_OS_WIN)
  return absPath.toLower();
#else
  return absPath;
#endif
}

bool PathUtils::areSamePaths(const QString &p_a, const QString &p_b) {
  return normalizePath(p_a) == normalizePath(p_b);
}

bool PathUtils::pathContains(const QString &p_dir, const QString &p_path) {
  auto rel = relativePath(p_dir, p_path);
  if (rel.startsWith(QStringLiteral("../")) || rel == QStringLiteral("..")) {
    return false;
  }

  if (QFileInfo(rel).isAbsolute()) {
    return false;
  }

  return true;
}

bool PathUtils::isLegalFileName(const QString &p_name) {
  QRegularExpression nameRe(c_fileNameRegularExpression);
  auto match = nameRe.match(p_name);
  return match.hasMatch();
}

bool PathUtils::isLegalPath(const QString &p_path) {
  // Ensure each part of the @p_path is a valid file name until we come to
  // an existing parent directory.
  if (p_path.isEmpty()) {
    return false;
  }

  if (QFileInfo::exists(p_path)) {
#if defined(Q_OS_WIN)
    // On Windows, "/" and ":" will also make exists() return true.
    if (p_path.startsWith('/') || p_path == ":") {
      return false;
    }
#endif
    return true;
  }

  bool ret = false;
  QString basePath = parentDirPath(p_path);
  QString name = dirName(p_path);
  QRegularExpression nameRegExp(c_fileNameRegularExpression);
  while (!name.isEmpty()) {
    auto match = nameRegExp.match(name);
    if (!match.hasMatch()) {
      break;
    }

    if (QFileInfo::exists(basePath)) {
      ret = true;
#if defined(Q_OS_WIN)
      // On Windows, "/" and ":" will also make exists() return true.
      if (basePath.startsWith('/') || basePath == ":") {
        ret = false;
      }
#endif
      break;
    }

    basePath = parentDirPath(basePath);
    name = dirName(basePath);
  }

  return ret;
}

QString PathUtils::relativePath(const QString &p_dir, const QString &p_path) {
  QDir dir(p_dir);
  return cleanPath(dir.relativeFilePath(p_path));
}

QUrl PathUtils::pathToUrl(const QString &p_path) {
  // Need to judge the path: Url, local file, resource file.
  QUrl url;
  QFileInfo pathInfo(p_path);
  if (pathInfo.exists()) {
    if (pathInfo.isNativePath()) {
      // Local file.
      url = QUrl::fromLocalFile(p_path);
    } else {
      // Resource file.
      url = QUrl(QStringLiteral("qrc") + p_path);
    }
  } else {
    // Url.
    url = QUrl(p_path);
  }

  return url;
}

QString PathUtils::urlToPath(const QUrl &p_url) {
  if (p_url.isLocalFile()) {
    return p_url.toLocalFile();
  } else {
    return p_url.toString();
  }
}

QString PathUtils::encodeSpacesInPath(const QString &p_path) {
  QString tmp(p_path);
  tmp.replace(QLatin1Char(' '), QStringLiteral("%20"));
  return tmp;
}

void PathUtils::prependDotIfRelative(QString &p_path) {
  if (QDir::isRelativePath(p_path) && !p_path.startsWith(QStringLiteral("."))) {
    p_path.prepend(QStringLiteral("./"));
  }
}

QString PathUtils::removeUrlParameters(const QString &p_url) {
  int idx = p_url.indexOf(QLatin1Char('?'));
  if (idx > -1) {
    return p_url.left(idx);
  }
  return p_url;
}

bool PathUtils::isImageUrl(const QString &p_url) {
  QFileInfo info(removeUrlParameters(p_url));
  return QImageReader::supportedImageFormats().contains(info.suffix().toLower().toLatin1());
}

bool PathUtils::isDir(const QString &p_path) { return QFileInfo(p_path).isDir(); }

bool PathUtils::isLocalFile(const QString &p_path) {
  if (p_path.isEmpty()) {
    return true;
  }

  QRegularExpression regExp("^(?:ftp|http|https)://");
  if (regExp.match(p_path).hasMatch()) {
    return false;
  }

  return true;
}

QString PathUtils::expandPath(const QString &p_path, QString *p_unresolvedVar) {
  if (p_unresolvedVar) {
    p_unresolvedVar->clear();
  }
  if (p_path.isEmpty()) {
    return p_path;
  }

  auto isEnvStart = [](QChar p_ch) {
    const ushort u = p_ch.unicode();
    return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || u == '_';
  };
  auto isPosixEnvChar = [&isEnvStart](QChar p_ch) {
    const ushort u = p_ch.unicode();
    return isEnvStart(p_ch) || (u >= '0' && u <= '9');
  };
  auto isWinEnvChar = [&isPosixEnvChar](QChar p_ch) {
    const ushort u = p_ch.unicode();
    return isPosixEnvChar(p_ch) || u == '(' || u == ')' || u == '.' || u == '-';
  };

  auto resolveVar = [p_unresolvedVar](const QString &p_varName, QString &p_outValue) -> bool {
    const QByteArray varUtf8 = p_varName.toUtf8();
    if (!qEnvironmentVariableIsSet(varUtf8.constData())) {
      if (p_unresolvedVar) {
        *p_unresolvedVar = p_varName;
      }
      return false;
    }
    p_outValue = qEnvironmentVariable(varUtf8.constData());
    if (p_outValue.isEmpty()) {
      if (p_unresolvedVar) {
        *p_unresolvedVar = p_varName;
      }
      return false;
    }
    return true;
  };

  QString result;
  result.reserve(p_path.size());
  int i = 0;
  const int len = p_path.size();

  // Leading tilde: "~", "~/...", or "~\...".
  if (p_path[0] == QLatin1Char('~') &&
      (len == 1 || p_path[1] == QLatin1Char('/') || p_path[1] == QLatin1Char('\\'))) {
    const QString home = QDir::homePath();
    if (home.isEmpty()) {
      if (p_unresolvedVar) {
        *p_unresolvedVar = QStringLiteral("~");
      }
      return QString();
    }
    result.append(home);
    if (len > 1) {
      result.append(QLatin1Char('/'));
      i = 2;
    } else {
      i = 1;
    }
  }

  while (i < len) {
    const QChar ch = p_path[i];
    if (ch == QLatin1Char('%')) {
      int j = i + 1;
      if (j < len && isEnvStart(p_path[j])) {
        ++j;
        while (j < len && isWinEnvChar(p_path[j])) {
          ++j;
        }
        if (j < len && p_path[j] == QLatin1Char('%')) {
          const QString varName = p_path.mid(i + 1, j - (i + 1));
          QString value;
          if (!resolveVar(varName, value)) {
            return QString();
          }
          result.append(value);
          i = j + 1;
          continue;
        }
      }
      result.append(ch);
      ++i;
    } else if (ch == QLatin1Char('$')) {
      if (i + 1 < len && p_path[i + 1] == QLatin1Char('{')) {
        int j = i + 2;
        if (j < len && isEnvStart(p_path[j])) {
          ++j;
          while (j < len && isPosixEnvChar(p_path[j])) {
            ++j;
          }
          if (j < len && p_path[j] == QLatin1Char('}')) {
            const QString varName = p_path.mid(i + 2, j - (i + 2));
            QString value;
            if (!resolveVar(varName, value)) {
              return QString();
            }
            result.append(value);
            i = j + 1;
            continue;
          }
        }
      } else if (i + 1 < len && isEnvStart(p_path[i + 1])) {
        int j = i + 2;
        while (j < len && isPosixEnvChar(p_path[j])) {
          ++j;
        }
        const QString varName = p_path.mid(i + 1, j - (i + 1));
        QString value;
        if (!resolveVar(varName, value)) {
          return QString();
        }
        result.append(value);
        i = j;
        continue;
      }
      result.append(ch);
      ++i;
    } else {
      result.append(ch);
      ++i;
    }
  }

  return QDir::cleanPath(result);
}
