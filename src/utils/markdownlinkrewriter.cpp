#include "markdownlinkrewriter.h"

#include <QDir>
#include <QTextCursor>
#include <QTextDocument>
#include <QUrl>

#include <iterator>

using namespace vnotex;

bool MarkdownLinkRewriter::validSpan(int p_start, int p_end) const {
  return m_valid && p_start >= 0 && p_start < p_end && p_end <= m_source.size();
}

MarkdownLinkRewriter::MarkdownLinkRewriter(const QString &p_source) : m_source(p_source) {}

bool MarkdownLinkRewriter::add(int p_start, int p_end, const QString &p_text, Prefix p_prefix) {
  if (!validSpan(p_start, p_end))
    return reject();
  const auto next = m_edits.lowerBound(p_start);
  if (next != m_edits.end() && next.key() == p_start) {
    m_valid = next->end == p_end && next->text == p_text && next->prefix == p_prefix;
    return m_valid;
  }
  if ((next != m_edits.end() && p_end > next.key()) ||
      (next != m_edits.begin() && std::prev(next)->end > p_start))
    return reject();
  m_edits.insert(next, p_start, {p_end, p_text, p_prefix});
  return true;
}

bool MarkdownLinkRewriter::replace(int p_start, int p_end, const QString &p_spelling,
                                   QStringView p_expected) {
  if (!p_expected.isNull() && (!validSpan(p_start, p_end) ||
                               QStringView(m_source).mid(p_start, p_end - p_start) != p_expected))
    return reject();
  return add(p_start, p_end, p_spelling, Prefix::None);
}

bool MarkdownLinkRewriter::replaceDestination(int p_start, int p_end, const QString &p_url) {
  if (!validSpan(p_start, p_end))
    return reject();
  return replace(p_start, p_end,
                 spellDestination(p_url, QStringView(m_source).mid(p_start, p_end - p_start)));
}

bool MarkdownLinkRewriter::replacePath(int p_start, int p_end, const QUrl &p_url,
                                       const QString &p_path) {
  if (!validSpan(p_start, p_end) || p_path.isEmpty())
    return reject();
  if (m_source.at(p_start) == QLatin1Char('<') && m_source.at(p_end - 1) == QLatin1Char('>')) {
    ++p_start;
    --p_end;
  }
  const auto raw = QStringView(m_source).mid(p_start, p_end - p_start);
  if (p_url.hasQuery() || p_url.hasFragment()) {
    const auto offset = raw.indexOf(p_url.hasQuery() ? QLatin1Char('?') : QLatin1Char('#'));
    if (offset < 0)
      return reject();
    p_end = p_start + offset;
  }
  return add(p_start, p_end, encodePath(p_path),
             raw.startsWith(QLatin1String("./")) ? Prefix::DotDirectory : Prefix::Directory);
}

QString MarkdownLinkRewriter::Edit::replacement(const QString &p_directory) const {
  if (prefix == Prefix::None)
    return text;
  return (prefix == Prefix::DotDirectory ? QStringLiteral("./") : QString()) + p_directory + text;
}

QString MarkdownLinkRewriter::rewritten(const QString &p_directory) const {
  if (!m_valid || m_edits.isEmpty())
    return m_source;
  const auto directory =
      p_directory.isEmpty() ? QString() : encodePath(p_directory) + QLatin1Char('/');
  QString result = m_source;
  for (auto it = m_edits.cend(); it != m_edits.cbegin();) {
    --it;
    result.replace(it.key(), it->end - it.key(), it->replacement(directory));
  }
  return result;
}

bool MarkdownLinkRewriter::apply(QTextDocument *p_document) const {
  if (!m_valid || m_edits.isEmpty() || !p_document || p_document->toPlainText() != m_source)
    return false;
  QTextCursor cursor(p_document);
  cursor.beginEditBlock();
  for (auto it = m_edits.cend(); it != m_edits.cbegin();) {
    --it;
    cursor.setPosition(it.key());
    cursor.setPosition(it->end, QTextCursor::KeepAnchor);
    cursor.insertText(it->replacement({}));
  }
  cursor.endEditBlock();
  return true;
}

QString MarkdownLinkRewriter::spellDestination(QString p_url, QStringView p_original) {
  p_url.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
  p_url.replace(QLatin1Char('<'), QStringLiteral("\\<"));
  p_url.replace(QLatin1Char('>'), QStringLiteral("\\>"));
  if (p_original.startsWith(QLatin1Char('<')) || p_url.contains(QLatin1Char(' ')) ||
      p_url.contains(QLatin1Char('(')) || p_url.contains(QLatin1Char(')')))
    return QLatin1Char('<') + p_url + QLatin1Char('>');
  return p_url;
}

QString MarkdownLinkRewriter::encodePath(const QString &p_path) {
  return QString::fromLatin1(QUrl::toPercentEncoding(p_path, "/"));
}

QString MarkdownLinkRewriter::suffix(const QString &p_url) {
  const auto query = p_url.indexOf(QLatin1Char('?'));
  const auto fragment = p_url.indexOf(QLatin1Char('#'));
  const auto start = query < 0 || (fragment >= 0 && fragment < query) ? fragment : query;
  return start < 0 ? QString() : p_url.mid(start);
}

// Registered links retain their URL form and identity. Unlike a new asset path,
// the existing query/fragment are already spelled as URL components.
QString MarkdownLinkRewriter::relocatedUrl(const QString &p_old, const QString &p_base,
                                           const QString &p_absolute) {
  const auto tail = suffix(p_old);
  const QUrl old(p_old, QUrl::StrictMode);
  if (old.isLocalFile())
    return QUrl::fromLocalFile(p_absolute).toString(QUrl::FullyEncoded) + tail;
  QUrl destination;
  if (QDir::isAbsolutePath(old.path(QUrl::FullyDecoded))) {
    destination.setPath(QDir::fromNativeSeparators(p_absolute));
  } else {
    destination.setPath(QDir::fromNativeSeparators(QDir(p_base).relativeFilePath(p_absolute)));
  }
  return destination.toString(QUrl::FullyEncoded) + tail;
}
