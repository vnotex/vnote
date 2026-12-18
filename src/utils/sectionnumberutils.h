#ifndef SECTIONNUMBERUTILS_H
#define SECTIONNUMBERUTILS_H

#include <QRegularExpression>
#include <QStringList>
#include <QVector>

namespace vnotex {
class SectionNumberUtils {
public:
  struct Analysis {
    int m_firstNumberedHeading = -1;
    int m_baseLevel = 0;
    bool m_skip = true;
  };

  template <class T, class LevelFor>
  static Analysis analyzeStructure(const QVector<T> &p_headings, LevelFor p_levelFor,
                                   bool p_detectHeading1ForSectionNumber) {
    Analysis result;
    int first = -1;
    int h1Count = 0;
    for (int i = 0; i < p_headings.size(); ++i) {
      const int level = p_levelFor(p_headings[i]);
      if (level <= 0) {
        continue;
      }
      if (first < 0) {
        first = i;
      }
      if (!p_detectHeading1ForSectionNumber) {
        break;
      }
      if (level == 1) {
        ++h1Count;
      }
    }
    if (first < 0) {
      return result;
    }
    const bool exemptTitle =
        p_detectHeading1ForSectionNumber && p_levelFor(p_headings[first]) == 1 && h1Count == 1;
    for (int i = first + (exemptTitle ? 1 : 0); i < p_headings.size(); ++i) {
      const int level = p_levelFor(p_headings[i]);
      if (level <= 0) {
        continue;
      }
      if (result.m_firstNumberedHeading < 0) {
        result.m_firstNumberedHeading = i;
        result.m_baseLevel = level;
      } else {
        result.m_baseLevel = qMin(result.m_baseLevel, level);
      }
      result.m_skip = false;
    }
    return result;
  }

  template <class T>
  static Analysis analyze(const QVector<T> &p_headings, bool p_detectHeading1ForSectionNumber) {
    auto result = analyzeStructure(
        p_headings,
        [](const T &p_heading) { return p_heading.m_isPlaceholder ? 0 : p_heading.m_level; },
        p_detectHeading1ForSectionNumber);
    if (result.m_skip) {
      return result;
    }
    result.m_skip = true;
    int sampled = 0;
    for (int i = result.m_firstNumberedHeading; i < p_headings.size() && sampled < 5; ++i) {
      const auto &heading = p_headings[i];
      if (heading.m_isPlaceholder || heading.m_level <= 0) {
        continue;
      }
      ++sampled;
      if (!hasSectionNumberPrefix(heading.m_name)) {
        result.m_skip = false;
      }
    }
    return result;
  }

  // A zero level excludes a heading without consuming a number (e.g. an empty title).
  template <class T, class LevelFor>
  static QVector<QString> generate(const QVector<T> &p_headings, LevelFor p_levelFor,
                                   const QString &p_pattern, bool p_detectHeading1) {
    QVector<QString> result(p_headings.size());
    const auto analysis = analyzeStructure(p_headings, p_levelFor, p_detectHeading1);
    if (analysis.m_skip) {
      return result;
    }
    const auto pattern = normalizePattern(p_pattern);
    int maximumLevel = analysis.m_baseLevel;
    for (int i = analysis.m_firstNumberedHeading; i < p_headings.size(); ++i) {
      maximumLevel = qMax(maximumLevel, p_levelFor(p_headings[i]));
    }
    QVector<int> numbers(maximumLevel + 1, 0);
    for (int i = analysis.m_firstNumberedHeading; i < p_headings.size(); ++i) {
      const int level = p_levelFor(p_headings[i]);
      if (level > 0) {
        increaseSectionNumber(numbers, level, analysis.m_baseLevel);
        result[i] = joinSectionNumber(numbers, pattern);
      }
    }
    return result;
  }

  static bool hasSectionNumberPrefix(const QString &p_text) {
    return sectionNumberPrefixLength(p_text) > 0;
  }

  static int sectionNumberPrefixLength(QStringView p_text) {
    static const QRegularExpression prefix(
        QStringLiteral("^\\s*[0-9]+(?:\\.[0-9]+)*[.)]?(?:\\s+|$)"),
        QRegularExpression::UseUnicodePropertiesOption);
    return int(prefix.matchView(p_text).capturedLength());
  }

  static const QStringList &getSupportedPatterns() {
    static const QStringList patterns{QStringLiteral("1.1"), QStringLiteral("1.1."),
                                      QStringLiteral("1.1)")};
    return patterns;
  }

  static QString normalizePattern(const QString &p_pattern) {
    return getSupportedPatterns().contains(p_pattern) ? p_pattern : QStringLiteral("1.1.");
  }

  static void increaseSectionNumber(QVector<int> &p_numbers, int p_level, int p_baseLevel) {
    Q_ASSERT(p_baseLevel >= 1 && p_level >= p_baseLevel && p_level < p_numbers.size());
    for (int i = p_baseLevel; i < p_level; ++i) {
      if (p_numbers[i] == 0) {
        p_numbers[i] = 1;
      }
    }
    ++p_numbers[p_level];
    for (int i = p_level + 1; i < p_numbers.size(); ++i) {
      p_numbers[i] = 0;
    }
  }

  static QString joinSectionNumber(const QVector<int> &p_numbers, const QString &p_pattern) {
    QString result;
    for (auto number : p_numbers) {
      if (number != 0) {
        if (!result.isEmpty()) {
          result += QLatin1Char('.');
        }
        result += QString::number(number);
      } else if (!result.isEmpty()) {
        break;
      }
    }
    if (!result.isEmpty()) {
      if (p_pattern == QStringLiteral("1.1)")) {
        result += QLatin1Char(')');
      } else if (p_pattern != QStringLiteral("1.1")) {
        result += QLatin1Char('.');
      }
    }
    return result;
  }
};
} // namespace vnotex

#endif // SECTIONNUMBERUTILS_H
