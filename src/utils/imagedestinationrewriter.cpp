#include "imagedestinationrewriter.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QUrl>

#include <vtextedit/htmlimgscanner.h>

#include <core/services/notelinkservice.h>
#include <utils/markdownlinkrewriter.h>
#include <utils/pathutils.h>

using namespace vnotex;

QVector<vte::MarkdownLink> vnotex::relativeImagesForRewrite(const QString &p_text,
                                                            const QString &p_base,
                                                            bool p_includeExternal) {
  using Link = vte::MarkdownLink;
  Link::TypeFlags flags = Link::LocalRelativeInternal;
  if (p_includeExternal)
    flags |= Link::LocalRelativeExternal;
  auto images = vte::MarkdownUtils::fetchImageLinks(p_text, p_base, flags);
  // The file component, not a query or fragment, determines the copied bytes. Resolve
  // an otherwise missing local image without allowing a new escape from the source root.
  for (auto &image : images) {
    if (image.m_exists || MarkdownLinkRewriter::suffix(image.m_urlInLink).isEmpty())
      continue;
    const QUrl url(image.m_urlInLink);
    const auto path = url.path(QUrl::FullyDecoded);
    if (!url.isRelative() || !url.authority().isEmpty() || path.isEmpty() ||
        path.contains(QChar::Null) || !QDir::isRelativePath(path) || p_base.isEmpty())
      continue;
    const QFileInfo file(QDir(p_base), path);
    if (PathUtils::pathContains(p_base, file.absoluteFilePath()) && file.isFile()) {
      image.m_path = QDir::cleanPath(file.absoluteFilePath());
      image.m_exists = true;
    }
  }
  if (images.isEmpty() || images.constLast().hasUrlSpan())
    return images;

  // VTE puts spanless images last. Only the native parser knows which (possibly duplicate)
  // definition won. Match the exact occurrence, never search the text for a cleaned URL.
  const auto links = NoteLinkService::parseMarkdownLinks(p_text);
  QSet<int> shared;
  QHash<int, const NoteLinkOccurrence *> definitions;
  for (const auto &link : links) {
    if (!link.isReference || link.destinationStart < 0 ||
        link.destinationEnd <= link.destinationStart || link.destinationEnd > p_text.size())
      continue;
    if (link.isImage)
      definitions.insert(link.sourceStart, &link);
    else
      shared.insert(link.destinationStart);
  }
  for (auto it = images.end(); it != images.begin();) {
    --it;
    if (it->hasUrlSpan())
      break;
    const auto *link = definitions.value(it->m_regionStart);
    if (link && link->sourceEnd == it->m_regionEnd && link->url == it->m_urlInLink &&
        !shared.contains(link->destinationStart)) {
      it->m_urlStart = link->destinationStart;
      it->m_urlEnd = link->destinationEnd;
    }
  }
  return images;
}

bool vnotex::addImageDestination(MarkdownLinkRewriter &p_edits, const vte::MarkdownLink &p_link,
                                 const QString &p_url) {
  if (!p_link.hasUrlSpan())
    return false;
  // A local relocation keeps this occurrence's suffix, never a remote download's credentials.
  const auto url = p_link.m_type.testFlag(vte::MarkdownLink::Remote)
                       ? p_url
                       : p_url + MarkdownLinkRewriter::suffix(p_link.m_urlInLink);
  if (p_link.m_syntax == vte::MarkdownLink::Syntax::Markdown)
    return p_edits.replaceDestination(p_link.m_urlStart, p_link.m_urlEnd, url);

  // Always replace the whole attribute: an unquoted src may need quotes after relocation.
  vte::RawTextState state;
  const auto tags = vte::scanHtmlImgTags(
      p_edits.source().mid(p_link.m_regionStart, p_link.m_regionEnd - p_link.m_regionStart),
      p_link.m_regionStart, &state);
  if (tags.size() != 1)
    return false;
  const auto *src = tags.first().attr("src");
  return src && src->m_valueStart == p_link.m_urlStart && src->m_valueEnd == p_link.m_urlEnd &&
         p_edits.replace(src->m_attrStart, src->m_attrEnd, vte::spellHtmlSrcAttr(url));
}
