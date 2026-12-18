#include "markdownimagetracker.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMessageBox>
#include <QSet>
#include <QUrl>

#include <utility>

#include <controllers/imagehostcontroller.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/markdowneditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/workspacecoreservice.h>
#include <imagehost/imagehostpath.h>
#include <utils/pathutils.h>
#include <vtextedit/markdownutils.h>

#include "viewwindow2.h"

using namespace vnotex;

namespace {
using Link = vte::MarkdownLink;

struct References {
  QSet<QString> urls;
  QSet<QString> paths;
  QStringList sources;
  bool ambiguous = false;

  void add(const QString &p_source, const QString &p_base) {
    if (p_source.contains(QChar::Null) || p_source.contains(QChar::ReplacementCharacter)) {
      ambiguous = true;
      return;
    }
    sources.append(p_source);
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

// Never use Buffer2::getAssetsFolder() for a scan: it creates missing directories.
QString assetFolder(ServiceLocator &p_services, const Buffer2 &p_buffer, const QFileInfo &p_file) {
  const auto &node = p_buffer.nodeId();
  QString folder;
  if (node.notebookId.isEmpty()) {
    auto stem = p_file.completeBaseName();
    if (stem.isEmpty()) {
      stem = p_file.fileName();
    }
    folder = p_file.dir().filePath(stem + QStringLiteral("_assets"));
  } else if (auto *notebooks = p_services.get<NotebookCoreService>()) {
    folder = notebooks->getAttachmentsFolder(node.notebookId, node.relativePath);
  }
  const auto base = p_file.absolutePath();
  if (!QDir::isAbsolutePath(folder) || !PathUtils::pathContains(base, folder)) {
    return {};
  }
  // No redirected component, including an intermediate Windows junction.
  auto current = base;
  for (const auto &part : p_file.dir().relativeFilePath(folder).split(QLatin1Char('/'))) {
    const QFileInfo child(QDir(current), part);
    if (part == QLatin1String(".") || !child.isDir() || child.isSymLink() || child.isJunction()) {
      return {};
    }
    current = child.absoluteFilePath();
  }
  return current;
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

  Cleanup collect(ServiceLocator &p_services, const Buffer2 &p_buffer, bool p_discard,
                  bool p_remote) const {
    auto *buffers = p_services.get<BufferService>();
    const auto id = p_buffer.id();
    if (views != 1 || tracked.isEmpty() || path.isEmpty() || id != objectName() ||
        p_buffer.isReadOnly() || buffers->isSaveQueueBusy(id) ||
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
    refs.add(saved, base);
    // Discard leaves draft bytes in core. Only the on-disk version survives that decision.
    if (!p_discard) {
      VxCoreError error = VXCORE_OK;
      const auto raw = live.getContentRaw(&error);
      if (error != VXCORE_OK) {
        return {};
      }
      const auto current = live.decode(raw);
      if (current != saved) {
        refs.add(current, base);
      }
    }
    auto obsolete = tracked;
    obsolete.subtract(refs.urls);
    if (obsolete.isEmpty() || refs.ambiguous) {
      return {};
    }
    // Archive Completed Tasks moves Markdown into sibling files without copying the images.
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
        refs.add(archive, base);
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
    const auto folder = assetFolder(p_services, live, file);
    if (folder.isEmpty()) {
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

QStringList MarkdownImageTracker::excludedPaths(const QString &p_source) const {
  if (!m_session || m_session->path.isEmpty()) {
    return {};
  }
  const auto base = QFileInfo(m_session->path).absolutePath();
  const auto images = vte::MarkdownUtils::fetchImageLinks(
      p_source, base,
      Link::LocalRelativeInternal | Link::LocalRelativeExternal | Link::LocalAbsolute);
  QStringList paths;
  for (const auto &image : images) {
    paths.append(image.m_path);
  }
  for (const auto &url : std::as_const(m_session->tracked)) {
    const auto path = vte::MarkdownUtils::linkUrlToPath(base, url);
    const QFileInfo info(path);
    if (info.isAbsolute() && info.isNativePath()) {
      paths.append(path);
    }
  }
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
  if (confirm && !p_force) {
    approved = session->collect(m_services, buffer, p_discard, false).local;
    if (!approved.isEmpty()) {
      const auto view = QPointer<ViewWindow2>(&p_view);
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
  return [this, session, buffer, p_discard, confirm, approved = std::move(approved),
          host = QPointer<ImageHostController>(p_host)]() mutable {
    if (!session || session != m_session) {
      return;
    }
    const auto &settings = m_services.get<ConfigMgr2>()->getEditorConfig();
    const bool remote = host && settings.isClearObsoleteImageAtImageHostEnabled();
    const bool permissionRequired =
        confirm || settings.getMarkdownEditorConfig().getConfirmBeforeClearObsoleteImages();
    Cleanup cleanup;
    if (remote || !permissionRequired || !approved.isEmpty()) {
      cleanup = session->collect(m_services, buffer, p_discard, remote);
      if (permissionRequired) {
        cleanup.local.intersect(approved);
      }
    }
    // Closing views are deleted later; another split can close before the next event loop turn.
    unbind();
    for (const auto &id : std::as_const(cleanup.local)) {
      if (!buffer.deleteAsset(id)) {
        qWarning() << "Failed to delete obsolete image" << id;
      }
    }
    for (const auto &url : std::as_const(cleanup.remote)) {
      host->removeAsync(url);
    }
  };
}

#include "markdownimagetracker.moc"
