#include "linkinsertutils.h"

#include <QRegularExpression>

namespace vnotex {
namespace LinkInsertUtils {

QString appendFragmentToLink(const QString &p_relativeLink, const QString &p_fragment) {
  if (p_fragment.isEmpty()) {
    return p_relativeLink;
  }
  return p_relativeLink + QLatin1Char('#') + p_fragment;
}

QString composeRelativeLink(const QString &p_relativeLink, const QString &p_fragment,
                            bool p_targetIsCurrentFile) {
  if (p_targetIsCurrentFile && !p_fragment.isEmpty()) {
    // Self-reference: linking to a heading in the file being edited, so the
    // file part is redundant and only makes the link brittle across renames.
    return QLatin1Char('#') + p_fragment;
  }

  return appendFragmentToLink(p_relativeLink, p_fragment);
}

QString stripHeadingSectionNumber(const QString &p_headingText) {
  static const QRegularExpression prefixRe(QStringLiteral("^\\s*[0-9]{1,3}(?:\\.[0-9]+)*[.)]?\\s+"),
                                           QRegularExpression::UseUnicodePropertiesOption);
  const auto match = prefixRe.match(p_headingText);
  if (!match.hasMatch()) {
    return p_headingText;
  }
  const QString remainder = p_headingText.mid(match.capturedLength()).trimmed();
  return remainder.isEmpty() ? p_headingText : remainder;
}

QString resolveSelfHeadingLinkText(const QString &p_headingTitle, const QString &p_decodedFragment,
                                   const QString &p_fallbackText) {
  if (!p_headingTitle.isEmpty()) {
    return stripHeadingSectionNumber(p_headingTitle);
  }
  if (!p_decodedFragment.isEmpty()) {
    return stripHeadingSectionNumber(p_decodedFragment);
  }
  return p_fallbackText;
}

} // namespace LinkInsertUtils
} // namespace vnotex
