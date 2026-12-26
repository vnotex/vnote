#ifndef LINKINSERTUTILS_H
#define LINKINSERTUTILS_H

#include <QString>

namespace vnotex {
// Pure helpers for building links inserted into the editor.
// Kept dependency-free so they are unit-testable without the full editor.
namespace LinkInsertUtils {
// Append a heading anchor (URL fragment) to a relative link, preserving in-file
// navigation for "Insert As Relative Link" (issue #2656). Returns @p_relativeLink
// unchanged when @p_fragment is empty. @p_fragment must NOT include the leading '#'.
QString appendFragmentToLink(const QString &p_relativeLink, const QString &p_fragment);

// Compose the URL for an "Insert As Relative Link" paste.
//
// When the paste target is the file currently being edited AND the link carries
// a heading anchor, the file part is dropped so the result is a pure in-document
// reference ("#anchor") rather than a self-referential path
// ("CurrentFile.md#anchor"). Without a fragment the file part is kept, since a
// bare "#" would not be a usable link.
//
// @p_fragment must NOT include the leading '#'.
QString composeRelativeLink(const QString &p_relativeLink, const QString &p_fragment,
                            bool p_targetIsCurrentFile);

// Strip a leading section number prefix (e.g. "1. ", "1.2.3 ", "1.2) ") from a heading title
// used as link text so links stay stable if section numbers change. Preserves 4+ digit prefixes
// (e.g. "2026 Roadmap") and returns the original text when stripping would leave nothing.
QString stripHeadingSectionNumber(const QString &p_headingText);

// Choose link text for a link pointing to a heading in the current file:
// prefers @p_headingTitle (with section number stripped), falls back to @p_decodedFragment
// (with section number stripped), and finally @p_fallbackText.
QString resolveSelfHeadingLinkText(const QString &p_headingTitle, const QString &p_decodedFragment,
                                   const QString &p_fallbackText);
} // namespace LinkInsertUtils
} // namespace vnotex

#endif // LINKINSERTUTILS_H
