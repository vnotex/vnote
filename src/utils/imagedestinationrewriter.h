#ifndef IMAGEDESTINATIONREWRITER_H
#define IMAGEDESTINATIONREWRITER_H

#include <vtextedit/markdownutils.h>

namespace vnotex {
class MarkdownLinkRewriter;

// Enrich VTE's spanless reference images only when the parser identifies an unambiguous
// definition not used by ordinary links. Callers still own copy/skip policy.
QVector<vte::MarkdownLink> relativeImagesForRewrite(const QString &p_text, const QString &p_base,
                                                    bool p_includeExternal);

// VTE adapter. The same logical URL requires different spelling in Markdown and HTML.
bool addImageDestination(MarkdownLinkRewriter &p_edits, const vte::MarkdownLink &p_link,
                         const QString &p_url);

} // namespace vnotex

#endif // IMAGEDESTINATIONREWRITER_H
