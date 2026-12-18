#ifndef MARKDOWNLINKREWRITER_H
#define MARKDOWNLINKREWRITER_H

#include <QMap>
#include <QString>
#include <QStringView>

class QTextDocument;
class QUrl;

namespace vnotex {
// All offsets are half-open UTF-16 spans in one immutable source snapshot. A shared
// definition may be submitted repeatedly; conflicting or overlapping edits reject the batch.
class MarkdownLinkRewriter {
public:
  explicit MarkdownLinkRewriter(const QString &p_source);

  const QString &source() const { return m_source; }
  bool isValid() const { return m_valid; }
  bool isEmpty() const { return m_edits.isEmpty(); }

  bool replace(int p_start, int p_end, const QString &p_spelling, QStringView p_expected = {});
  bool replaceDestination(int p_start, int p_end, const QString &p_url);

  // Replace only a parsed local path. Keep the author's brackets, query, fragment and
  // leading ./; percent-encode the new filesystem path even for unquoted HTML values.
  bool replacePath(int p_start, int p_end, const QUrl &p_url, const QString &p_path);

  // An optional late-bound directory applies only to replacePath() edits.
  QString rewritten(const QString &p_directory = {}) const;
  bool apply(QTextDocument *p_document) const;

  static QString spellDestination(QString p_url, QStringView p_original = {});
  static QString encodePath(const QString &p_path);
  static QString suffix(const QString &p_url);
  static QString relocatedUrl(const QString &p_old, const QString &p_base,
                              const QString &p_absolute);

private:
  enum class Prefix { None, Directory, DotDirectory };
  struct Edit {
    int end;
    QString text;
    Prefix prefix;
    QString replacement(const QString &p_directory) const;
  };
  bool validSpan(int p_start, int p_end) const;
  bool reject() {
    m_valid = false;
    return false;
  }
  bool add(int p_start, int p_end, const QString &p_text, Prefix p_prefix);

  QString m_source;
  QMap<int, Edit> m_edits;
  bool m_valid = true;
};
} // namespace vnotex

#endif // MARKDOWNLINKREWRITER_H
