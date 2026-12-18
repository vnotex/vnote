#include "markdownimagetracker.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMessageBox>
#include <QScopeGuard>
#include <QSet>
#include <QUrl>

#include <memory>
#include <utility>

#include <cmark.h>
#include <vtextedit/htmlimgscanner.h>
#include <vtextedit/markdownutils.h>
#include <vtextedit/textutils.h>

#include <controllers/imagehostcontroller.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/markdowneditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/notearchiveassets.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notelinkservice.h>
#include <core/services/workspacecoreservice.h>
#include <imagehost/imagehostpath.h>
#include <utils/pathutils.h>

#include "viewwindow2.h"

using namespace vnotex;

namespace {
using Link = vte::MarkdownLink;

struct References {
  QSet<QString> urls;
  QSet<QString> paths;
  QStringList sources;
  bool ambiguous = false;

  void add(const QString &p_source, const QString &p_base, bool p_scanLinks = false,
           bool p_sibling = false) {
    if (p_source.contains(QChar::Null) || p_source.contains(QChar::ReplacementCharacter)) {
      ambiguous = true;
      return;
    }
    // New archives have same-named copies in their own folder; only a link back to the
    // original path in a legacy archive protects that original.
    if (!p_sibling)
      sources.append(p_source);
    if (p_scanLinks) {
      QString error;
      const auto links = NoteLinkService::parseMarkdownLinks(p_source, &error);
      if (!error.isEmpty()) {
        ambiguous = true;
        return;
      }
      for (const auto &link : links) {
        const QUrl url(link.url);
        if (!url.isLocalFile() && (!url.isRelative() || !url.authority().isEmpty()))
          continue;
        const auto path = url.isLocalFile() ? url.toLocalFile() : url.path(QUrl::FullyDecoded);
        const auto canonical = QFileInfo(QDir(p_base), path).canonicalFilePath();
        if (!canonical.isEmpty())
          paths.insert(PathUtils::normalizePath(canonical));
      }
    }
    const auto images = vte::MarkdownUtils::fetchImageLinks(p_source, p_base,
                                                            Link::LocalRelativeInternal |
                                                                Link::LocalRelativeExternal |
                                                                Link::LocalAbsolute | Link::Remote);
    for (const auto &image : images) {
      urls.insert(image.m_urlInLink);
      if (image.m_exists) {
        paths.insert(PathUtils::normalizePath(QFileInfo(image.m_path).canonicalFilePath()));
      }
      // Browsers can interpret HTML character references that cmark does not resolve.
      if (image.m_syntax == Link::Syntax::Html && image.m_urlInLink.contains(QLatin1Char('&'))) {
        ambiguous = true;
      }
    }
  }

  bool mentions(const QFileInfo &p_file) const {
    if (paths.contains(PathUtils::normalizePath(p_file.canonicalFilePath()))) {
      return true;
    }
    // Also protect ordinary links, task metadata and spellings missed by the Markdown scan.
    const auto name = p_file.fileName();
    const auto encoded = QString::fromLatin1(QUrl::toPercentEncoding(name));
    for (const auto &source : sources) {
      if (source.contains(name, Qt::CaseInsensitive) ||
          (encoded != name && source.contains(encoded, Qt::CaseInsensitive))) {
        return true;
      }
    }
    return false;
  }
};

bool readSource(const Buffer2 &p_buffer, const QString &p_path, QString &p_source) {
  QFile file(p_path);
  if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly)) {
    return false;
  }
  const auto bytes = file.readAll();
  if (file.error() != QFile::NoError) {
    return false;
  }
  p_source = p_buffer.decode(bytes);
  return bytes.isEmpty() || !p_source.isEmpty();
}

} // namespace

bool MarkdownImageTracker::isLastWindow(ServiceLocator &p_services, const QString &p_id) {
  auto *workspaces = p_services.get<WorkspaceCoreService>();
  if (!workspaces) {
    return true;
  }
  int owners = 0;
  for (const auto &workspace : workspaces->listWorkspaces()) {
    const auto ids = workspace.toObject().value(QStringLiteral("bufferIds")).toArray();
    for (const auto &id : ids) {
      if (id.toString() == p_id && ++owners > 1) {
        return false;
      }
    }
  }
  return true;
}

namespace {
struct Cleanup {
  QSet<QString> local;
  QHash<QString, ArchivedAsset> transfers;
  QStringList remote;
};
} // namespace

namespace vnotex {
class MarkdownImageSession final : public QObject {
  Q_OBJECT
public:
  using QObject::QObject;
  int views = 0;
  QString path;
  QSet<QString> tracked;
  QHash<QString, ArchivedAsset> archived;

  Cleanup collect(ServiceLocator &p_services, const Buffer2 &p_buffer, bool p_discard,
                  bool p_remote) const {
    auto *buffers = p_services.get<BufferService>();
    const auto id = p_buffer.id();
    if (views != 1 || (tracked.isEmpty() && archived.isEmpty()) || path.isEmpty() ||
        id != objectName() || p_buffer.isReadOnly() || buffers->isSaveQueueBusy(id) ||
        buffers->isContentReplacementActive(id) ||
        !MarkdownImageTracker::isLastWindow(p_services, id)) {
      return {};
    }
    const auto live = buffers->getBufferHandle(id);
    if (!live.isValid() || live.isEncrypted() || !live.isFileBacked() || live.isReadOnly() ||
        live.nodeId() != p_buffer.nodeId() || live.resolvedPath() != path) {
      return {};
    }
    const QFileInfo file(path);
    const auto base = file.absolutePath();
    QString saved;
    if (!readSource(live, path, saved)) {
      return {};
    }
    References refs;
    refs.add(saved, base, !archived.isEmpty());
    // Discard leaves draft bytes in core. Only the on-disk version survives that decision.
    if (!p_discard) {
      VxCoreError error = VXCORE_OK;
      const auto raw = live.getContentRaw(&error);
      if (error != VXCORE_OK) {
        return {};
      }
      const auto current = live.decode(raw);
      if (current != saved) {
        refs.add(current, base, !archived.isEmpty());
      }
    }
    auto obsolete = tracked;
    obsolete.subtract(refs.urls);
    if ((obsolete.isEmpty() && archived.isEmpty()) || refs.ambiguous) {
      return {};
    }
    // Legacy archives may still depend on the original folder.
    if (file.suffix().compare(QLatin1String("todo"), Qt::CaseInsensitive) == 0) {
      const auto prefix = file.completeBaseName() + QStringLiteral(".archived");
      const auto siblings =
          file.dir().entryInfoList({QStringLiteral("*.todo")}, QDir::Files | QDir::Hidden);
      for (const auto &sibling : siblings) {
        if (!sibling.completeBaseName().startsWith(prefix, Qt::CaseInsensitive)) {
          continue;
        }
        QString archive;
        if (sibling.isSymLink() || !readSource(live, sibling.absoluteFilePath(), archive)) {
          return {};
        }
        refs.add(archive, base, true, true);
        if (refs.ambiguous) {
          return {};
        }
      }
    }
    Cleanup result;
    if (p_remote) {
      result.remote = ImageHostPath::remoteUrlsToDelete(true, obsolete, refs.urls,
                                                        refs.sources.join(QLatin1Char('\n')));
    }
    auto *notebooks = p_services.get<NotebookCoreService>();
    const auto folder =
        notebooks ? NoteArchiveAssets::folder(*notebooks, live.nodeId()) : QString();
    if (!NoteArchiveAssets::safeFolder(base, folder)) {
      return result;
    }
    const bool indexed = live.isAttachmentSupported();
    QSet<QString> unindexed;
    if (indexed) {
      // An unavailable inventory also returns empty. Never treat that as permission to delete.
      for (const auto &entry : live.listUnindexedAttachments()) {
        unindexed.insert(entry.toString());
      }
    }
    for (const auto &copy : archived) {
      const QFileInfo asset(copy.sourcePath);
      if (PathUtils::areSamePaths(folder, asset.absolutePath()) && !refs.mentions(asset)) {
        result.transfers.insert(asset.fileName(), copy);
      }
    }
    for (const auto &destination : std::as_const(obsolete)) {
      const QUrl url(destination);
      const auto relative = url.path(QUrl::FullyDecoded);
      if (!url.isValid() || !url.isRelative() || !url.authority().isEmpty() ||
          relative.contains(QChar::Null) || relative.contains(QLatin1Char(':')) ||
          relative.contains(QLatin1Char('\\')) || QDir::isAbsolutePath(relative) ||
          relative.split(QLatin1Char('/')).contains(QLatin1String(".."))) {
        continue;
      }
      const QFileInfo asset(QDir(base), QDir::cleanPath(relative));
      if (!PathUtils::areSamePaths(folder, asset.absolutePath()) ||
          archived.contains(PathUtils::normalizePath(asset.absoluteFilePath())) ||
          (indexed && !unindexed.contains(asset.fileName())) || !asset.isFile() ||
          asset.isSymLink() || !PathUtils::isImageUrl(asset.fileName()) || refs.mentions(asset)) {
        continue;
      }
      const auto &node = live.nodeId();
      const auto local = file.dir().relativeFilePath(asset.absoluteFilePath());
      result.local.insert(node.notebookId.isEmpty() || node.parentPath().isEmpty()
                              ? local
                              : QDir(node.parentPath()).filePath(local));
    }
    return result;
  }
};
} // namespace vnotex

MarkdownImageTracker::MarkdownImageTracker(ServiceLocator &p_services) : m_services(p_services) {}
MarkdownImageTracker::~MarkdownImageTracker() { unbind(); }

void MarkdownImageTracker::unbind() {
  if (m_session && --m_session->views == 0) {
    delete m_session.data();
  }
  m_session.clear();
}

void MarkdownImageTracker::bind(const Buffer2 &p_buffer, const QString *p_source) {
  if (m_session || !p_buffer.isValid() || !p_buffer.isFileBacked() || p_buffer.isEncrypted()) {
    return;
  }
  auto *store = m_services.get<BufferService>()->asQObject();
  m_session = store->findChild<MarkdownImageSession *>(p_buffer.id(), Qt::FindDirectChildrenOnly);
  if (!m_session) {
    const auto path = p_buffer.resolvedPath();
    if (path.isEmpty()) {
      return;
    }
    m_session = new MarkdownImageSession(store);
    m_session->setObjectName(p_buffer.id());
    m_session->path = path;
    const auto source = p_source ? *p_source : p_buffer.decode(p_buffer.getContentRaw());
    const auto images = vte::MarkdownUtils::fetchImageLinks(
        source, QFileInfo(path).absolutePath(), Link::LocalRelativeInternal | Link::Remote);
    for (const auto &image : images) {
      track(image.m_urlInLink);
    }
  }
  ++m_session->views;
}

void MarkdownImageTracker::retarget(const Buffer2 &p_buffer) {
  if (m_session && m_session->objectName() == p_buffer.id()) {
    m_session->path = p_buffer.resolvedPath();
  }
}

void MarkdownImageTracker::track(const QString &p_url) {
  if (m_session && !p_url.isEmpty()) {
    m_session->tracked.insert(p_url);
  }
}

void MarkdownImageTracker::migrate(const QString &p_oldUrl, const QString &p_newUrl) {
  if (m_session) {
    m_session->tracked.remove(p_oldUrl);
    track(p_newUrl);
  }
}

void MarkdownImageTracker::trackArchive(const QVector<ArchivedAsset> &p_assets) {
  if (m_session) {
    for (const auto &asset : p_assets) {
      m_session->archived.insert(PathUtils::normalizePath(asset.sourcePath), asset);
    }
  }
}

std::optional<QStringList> MarkdownImageTracker::excludedPaths(const QStringList &p_sources,
                                                               const QString &p_base) const {
  if (p_base.isEmpty()) {
    return std::nullopt;
  }
  // Scan syntax only. fetchImageLinks() probes the filesystem before applying its
  // type filter, which can contact network shares mentioned in untrusted notes.
  QStringList paths;
  const auto addImage = [&](const QString &p_url) {
    const auto path = ViewWindow2::imagePathForAttachmentScan(p_url, p_base);
    if (!path.isEmpty()) {
      paths.append(path);
    }
    // Native Markdown previews can use literal '#' and '%' in addition to the
    // URL interpretation above. Keep those spellings without probing for existence.
    if (p_url.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)) {
      return;
    }
    const auto addNative = [&](const QString &p_spelling) {
      const auto native = QDir::fromNativeSeparators(p_spelling);
      if (native.isEmpty() || native.contains(QChar::Null) ||
          native.startsWith(QLatin1Char('\\')) || native.startsWith(QLatin1String("//")) ||
          (!QDir::isAbsolutePath(native) && !QUrl(native).isRelative())) {
        return;
      }
      const auto absolute = QDir(p_base).absoluteFilePath(native);
      if (absolute != path) {
        paths.append(absolute);
      }
    };
    const auto literal = vte::TextUtils::purifyUrl(p_url);
    addNative(literal);
    // The editor encodes spaces but can leave '#' literal in the filename.
    const auto decoded = vte::TextUtils::decodeUrl(p_url);
    if (decoded != literal) {
      addNative(decoded);
    }
  };
  for (const auto &source : p_sources) {
    if (source.isEmpty()) {
      continue;
    }
    const auto utf8 = source.toUtf8();
    const std::unique_ptr<cmark_node, decltype(&cmark_node_free)> root(
        cmark_parse_document(utf8.constData(), size_t(utf8.size()), CMARK_OPT_DEFAULT),
        cmark_node_free);
    if (!root) {
      return std::nullopt;
    }
    const std::unique_ptr<cmark_iter, decltype(&cmark_iter_free)> iter(cmark_iter_new(root.get()),
                                                                       cmark_iter_free);
    vte::RawTextState rawText;
    for (auto event = cmark_iter_next(iter.get()); event != CMARK_EVENT_DONE;
         event = cmark_iter_next(iter.get())) {
      if (event != CMARK_EVENT_ENTER) {
        continue;
      }
      auto *node = cmark_iter_get_node(iter.get());
      const auto type = cmark_node_get_type(node);
      if (type == CMARK_NODE_IMAGE) {
        addImage(QString::fromUtf8(cmark_node_get_url(node)));
      } else if (type == CMARK_NODE_HTML_INLINE || type == CMARK_NODE_HTML_BLOCK) {
        const auto html = QString::fromUtf8(cmark_node_get_literal(node));
        const auto tags = vte::scanHtmlImgTags(html, 0, &rawText);
        for (const auto &tag : tags) {
          addImage(tag.src());
        }
      }
    }
  }
  // Unlocked protected notes have no cleanup session. Inspect only the live text above.
  if (!m_session) {
    return paths;
  }
  for (const auto &url : std::as_const(m_session->tracked)) {
    addImage(url);
  }
  for (const auto &copy : std::as_const(m_session->archived))
    paths.append(copy.sourcePath);
  return paths;
}

std::function<void()> MarkdownImageTracker::prepareCleanup(ViewWindow2 &p_view, bool p_force,
                                                           bool p_discard,
                                                           ImageHostController *p_host) {
  if (!m_session) {
    return {};
  }
  const auto session = m_session;
  auto buffer = p_view.getBuffer();
  const auto &config = m_services.get<ConfigMgr2>()->getEditorConfig();
  const bool confirm = config.getMarkdownEditorConfig().getConfirmBeforeClearObsoleteImages();
  QSet<QString> approved;
  const QPointer<ViewWindow2> view(&p_view);
  if (confirm && !p_force) {
    approved = session->collect(m_services, buffer, p_discard, false).local;
    if (!approved.isEmpty()) {
      QPointer<QMessageBox> prompt =
          new QMessageBox(QMessageBox::Warning, QObject::tr("Unused Images"),
                          QObject::tr("Delete unused images from %1's assets folder?")
                              .arg(QFileInfo(session->path).fileName()),
                          QMessageBox::Yes | QMessageBox::No, &p_view);
      prompt->setTextFormat(Qt::PlainText);
      prompt->setDefaultButton(QMessageBox::No);
      QStringList files = approved.values();
      files.sort();
      prompt->setDetailedText(files.join(QLatin1Char('\n')));
      if (prompt->exec() != QMessageBox::Yes) {
        approved.clear();
      }
      delete prompt.data();
      if (!view || !session || session != m_session) {
        return {};
      }
    }
  }
  // No permission is retained by the session. A vetoed replacement drops this callback.
  return [this, view, session, buffer, p_discard, confirm, approved = std::move(approved),
          host = QPointer<ImageHostController>(p_host)]() mutable {
    if (!view || !session || session != m_session) {
      return;
    }
    const auto &settings = m_services.get<ConfigMgr2>()->getEditorConfig();
    const bool remote = host && settings.isClearObsoleteImageAtImageHostEnabled();
    const bool permissionRequired =
        confirm || settings.getMarkdownEditorConfig().getConfirmBeforeClearObsoleteImages();
    Cleanup cleanup;
    if (remote || !permissionRequired || !approved.isEmpty() || !session->archived.isEmpty()) {
      cleanup = session->collect(m_services, buffer, p_discard, remote);
      if (permissionRequired) {
        cleanup.local.intersect(approved);
      }
    }
    // The archive confirmation authorized moving these files. Do not ask to delete them
    // as unused images, and never fall back to that path if a receipt becomes stale.
    auto *buffers = m_services.get<BufferService>();
    const auto store = QPointer<QObject>(buffers->asQObject());
    auto *services = &m_services;
    // Closing views are deleted later; another split can close before the next event loop turn.
    const auto detach = qScopeGuard([this, view, session]() {
      if (view && session && session == m_session)
        unbind();
    });
    for (const auto &id : std::as_const(cleanup.local)) {
      if (!buffer.deleteAsset(id)) {
        qWarning() << "Failed to delete obsolete image" << id;
      }
    }
    for (const auto &url : std::as_const(cleanup.remote)) {
      host->removeAsync(url);
    }
    for (auto it = cleanup.transfers.cbegin(); it != cleanup.transfers.cend(); ++it) {
      if (!view || !store || !session)
        break;
      const auto &copy = it.value();
      const auto name = it.key();
      const auto validate = [&]() {
        if (!view || !session || !copy.unchanged() ||
            !session->collect(*services, buffer, p_discard, false).transfers.contains(name))
          return false;
        if (!buffer.isAttachmentSupported())
          return !copy.indexed;
        return copy.indexed ? buffer.listAttachments().contains(name)
                            : buffer.listUnindexedAttachments().contains(name);
      };
      if (copy.indexed) {
        buffers->deleteAttachment(buffer, name, validate);
      } else {
        const auto local = QDir(buffer.getResourceBasePath()).relativeFilePath(copy.sourcePath);
        const auto &node = buffer.nodeId();
        const auto asset = node.notebookId.isEmpty() || node.parentPath().isEmpty()
                               ? local
                               : QDir(node.parentPath()).filePath(local);
        buffers->deleteAsset(buffer, asset, validate);
      }
    }
  };
}

#include "markdownimagetracker.moc"
