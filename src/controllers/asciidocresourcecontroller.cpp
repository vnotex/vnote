#include "asciidocresourcecontroller.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImageReader>
#include <QMessageBox>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QQueue>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTextDocument>
#include <QTimer>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

#include <utility>

#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/notebookcoreservice.h>
#include <gui/services/themeservice.h>
#include <gui/utils/imageutils.h>
#include <utils/fileutils2.h>
#include <utils/pathutils.h>
#include <vtextedit/vasciidoceditor.h>
#include <vtextedit/vtextedit.h>
#include <widgets/dialogs/imageinsertdialog.h>
#include <widgets/dialogs/selectdialog.h>
#include <widgets/editors/linkinsertutils.h>

using namespace vnotex;

namespace {
constexpr int c_byteLimit = 32 * 1024 * 1024;
constexpr int c_timeoutMs = 15000;
constexpr int c_maxRedirects = 5;

struct Image {
  QByteArray bytes;
  QString mime;
};

Image validate(const QByteArray &p_bytes) {
  Image image;
  QByteArray mime;
  if (ImageUtils::protectedImageData(p_bytes, image.bytes, mime)) {
    image.mime = QString::fromLatin1(mime);
  }
  return image;
}

Image dataImage(const QString &p_source) {
  const auto comma = p_source.indexOf(u',');
  if (comma <= 5 || comma > 256 || p_source.size() > 257 + ((c_byteLimit + 2) / 3) * 12) {
    return {};
  }
  auto mime = p_source.mid(5, comma - 5).toLower();
  if (mime.endsWith(QLatin1String(";base64"))) {
    mime.chop(7);
  }
  // ImageUtils bounds the decoded payload and rejects broken Base64. Check percent escapes
  // separately: QByteArray::fromPercentEncoding accepts malformed escapes.
  static const QRegularExpression malformed(QStringLiteral("%(?![0-9A-Fa-f]{2})"));
  QByteArray bytes;
  if (p_source.contains(malformed) || !ImageUtils::decodeImageUrl(p_source, bytes)) {
    return {};
  }
  // The declared type must match the input, not a conversion (e.g. SVG becomes PNG).
  QBuffer input(&bytes);
  if (!input.open(QIODevice::ReadOnly)) {
    return {};
  }
  const auto format = QImageReader::imageFormat(&input).toLower();
  const auto actual = format == QByteArrayLiteral("svg")   ? QStringLiteral("image/svg+xml")
                      : format == QByteArrayLiteral("xpm") ? QStringLiteral("image/x-xpixmap")
                      : format == QByteArrayLiteral("jpg")
                          ? QStringLiteral("image/jpeg")
                          : QStringLiteral("image/") + QString::fromLatin1(format);
  return mime == actual ? validate(bytes) : Image();
}

bool localPath(const QString &p_path) {
  return !p_path.isEmpty() && !p_path.contains(QChar::Null) && !p_path.startsWith(u':') &&
         !p_path.startsWith(QLatin1String("//")) && !p_path.contains(u'\\') &&
         QDir::isAbsolutePath(p_path);
}

QString absoluteDirectory(const QString &p_path) {
  const auto path = QDir::fromNativeSeparators(p_path);
  return localPath(path) ? QDir::cleanPath(path) : QString();
}

// Use URL decoding once, before checking for absolute paths, drive/stream names and UNC paths.
// A literal space is legal in a native block image even though it isn't legal in a strict URL.
QString relativePath(QString p_target) {
  p_target.replace(u' ', QStringLiteral("%20"));
  const QUrl url(p_target, QUrl::StrictMode);
  if (!url.isValid() || !url.isRelative() || !url.authority().isEmpty() || url.hasQuery() ||
      url.hasFragment()) {
    return {};
  }
  const auto path = url.path(QUrl::FullyDecoded);
  static const QRegularExpression invalid(QStringLiteral("[\\x00-\\x1f\\\\:{}\\x7f]"));
  if (path.isEmpty() || path.startsWith(u'/') || path.contains(invalid)) {
    return {};
  }
  return path;
}

bool inside(const QString &p_root, const QString &p_path) {
  if (p_root.isEmpty() || !localPath(p_path)) {
    return false;
  }
  const auto relative = QDir(p_root).relativeFilePath(p_path);
  return QDir::isRelativePath(relative) && relative != QLatin1String("..") &&
         !relative.startsWith(QLatin1String("../"));
}

// A trusted root may itself have been opened via an alias. Below it, reject links (including
// NTFS junctions) before following them, and verify the canonical destination as well. An
// absent directory suffix is legal for imagesdir and the provider's lazily created folder.
bool contained(const QString &p_root, const QString &p_path, bool p_directory) {
  if (!inside(p_root, p_path)) {
    return false;
  }
  const auto root = QFileInfo(p_root).canonicalFilePath();
  if (root.isEmpty() || !QFileInfo(root).isDir()) {
    return false;
  }
  auto path = p_root;
  const auto parts = QDir(p_root).relativeFilePath(p_path).split(u'/', Qt::SkipEmptyParts);
  for (const auto &part : parts) {
    path = QDir(path).filePath(part);
    const QFileInfo info(path);
    if (info.isSymLink() || info.isJunction()) {
      return false;
    }
    if (!info.exists()) {
      return p_directory;
    }
    if ((!p_directory && path == p_path ? !info.isFile() : !info.isDir()) ||
        !inside(root, info.canonicalFilePath())) {
      return false;
    }
  }
  return p_directory || QFileInfo(path).isFile();
}

struct Location {
  QString base;
  QString root;

  QString directory(const QString &p_imagesDir) const {
    if (base.isEmpty() || !contained(root, base, true)) {
      return {};
    }
    if (p_imagesDir.isEmpty()) {
      return base;
    }
    const auto relative = relativePath(p_imagesDir);
    if (relative.isEmpty()) {
      return {};
    }
    const auto path = QDir::cleanPath(QDir(base).filePath(relative));
    return contained(root, path, true) ? path : QString();
  }

  Image read(const QString &p_target, bool p_picked) const {
    if (p_target.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)) {
      return dataImage(p_target);
    }
    QString path;
    // Only an explicit file selection may import a file from outside the document. The
    // reader, export and preview paths never enter this branch, even for a file: URL.
    if (p_picked) {
      const auto native = QDir::fromNativeSeparators(p_target);
      if (localPath(native)) {
        path = native;
      } else {
        const QUrl url(p_target, QUrl::StrictMode);
        if (url.isLocalFile() && url.authority().isEmpty()) {
          path = url.toLocalFile();
        }
      }
    }
    if (path.isEmpty()) {
      const auto relative = relativePath(p_target);
      if (relative.isEmpty() || base.isEmpty() || !contained(root, base, true)) {
        return {};
      }
      path = QDir::cleanPath(QDir(base).filePath(relative));
      if (!contained(root, path, false)) {
        return {};
      }
    }
    QByteArray bytes;
    return localPath(path) && ImageUtils::readImageFile(path, bytes) ? validate(bytes) : Image();
  }
};

QString storageFolder(NotebookCoreService *p_notebooks, const Buffer2 &p_buffer) {
  const auto &node = p_buffer.nodeId();
  if (!node.notebookId.isEmpty()) {
    return p_notebooks ? absoluteDirectory(
                             p_notebooks->getAttachmentsFolder(node.notebookId, node.relativePath))
                       : QString();
  }
  // Buffer2's folder getters create directories. Match ExternalBufferProvider's stem without
  // touching disk until the placement has passed the same checks as a resource read.
  const QFileInfo file(p_buffer.resolvedPath());
  auto stem = file.fileName();
  const auto dot = stem.lastIndexOf(u'.');
  if (dot > 0) {
    stem.truncate(dot);
  }
  return file.dir().filePath(stem + QStringLiteral("_assets"));
}

QString relativeTarget(const QString &p_base, const QString &p_path) {
  if (p_base.isEmpty() || !localPath(p_path)) {
    return {};
  }
  const auto path = QDir(p_base).relativeFilePath(p_path);
  return QDir::isRelativePath(path) ? QString::fromLatin1(QUrl::toPercentEncoding(path, "/"))
                                    : QString();
}

bool safeHttps(const QUrl &p_url) {
  return p_url.isValid() && p_url.scheme() == QLatin1String("https") && !p_url.host().isEmpty() &&
         p_url.userInfo().isEmpty() && !p_url.authority().contains(u'@') && !p_url.hasFragment() &&
         !p_url.toEncoded().contains("%00");
}

QString localFileWithOptionalFragment(const QUrl &p_url, bool p_allowFragment) {
  if (!p_url.isValid() || !p_url.isLocalFile() || !p_url.authority().isEmpty() ||
      p_url.hasQuery() || (!p_allowFragment && p_url.hasFragment())) {
    return {};
  }
  const auto path = p_url.toLocalFile();
  return localPath(path) && QFileInfo(path).isFile() ? path : QString();
}

QString localFile(const QUrl &p_url) { return localFileWithOptionalFragment(p_url, false); }

QString localLinkFile(const QUrl &p_url) { return localFileWithOptionalFragment(p_url, true); }

bool linkAllowed(const QUrl &p_url) {
  return !localLinkFile(p_url).isEmpty() ||
         (p_url.isValid() && !p_url.authority().contains(u'@') &&
          !p_url.toEncoded().contains("%00") &&
          ((p_url.scheme() == QLatin1String("mailto") && !p_url.path().isEmpty()) ||
           ((p_url.scheme() == QLatin1String("https") || p_url.scheme() == QLatin1String("http")) &&
            !p_url.host().isEmpty())));
}

// Preserve the specific insertion point across a dialog, a pending native parse and storage
// hooks. Native handleTypeAction owns the actual edit, including an active table cell.
struct Target {
  QPointer<vte::VAsciiDocEditor> editor;
  QPointer<QTextDocument> document;
  // QTextDocument::revision() also advances when the native parse rehighlights a block.
  quint64 sourceGeneration;
  int position;
  int anchor;
  quint64 tableActionTarget = 0;
  bool inWidget;
  quint64 serial;

  Target(vte::VAsciiDocEditor *p_editor, quint64 p_serial)
      : editor(p_editor), document(p_editor->document()),
        sourceGeneration(p_editor->sourceGeneration()),
        position(p_editor->getTextEdit()->textCursor().position()),
        anchor(p_editor->getTextEdit()->textCursor().anchor()),
        tableActionTarget(p_editor->beginTableAction()),
        inWidget(tableActionTarget != 0 || p_editor->hasActiveTableMimeTarget() ||
                 p_editor->getTextEdit()->isViewportWidgetFocused()),
        serial(p_serial) {}

  bool current() const {
    if (!editor || !document || editor->document() != document || editor->isReadOnly() ||
        !editor->isEnabled()) {
      return false;
    }
    if (inWidget) {
      // Authoritative table target validates cell/structure integrity at completion time;
      // pending cell edits may flush and advance outer sourceGeneration while a dialog is open.
      return tableActionTarget != 0;
    }
    if (editor->sourceGeneration() != sourceGeneration) {
      return false;
    }
    const auto cursor = editor->getTextEdit()->textCursor();
    return cursor.position() == position && cursor.anchor() == anchor;
  }
};

enum Choice { CopyImage, ReferenceImage, Link, RelativeLink, Attach, Text };

struct Item {
  QString label;
  QString path;
  Image image;
  QString destination;
  QString created;
};

// Some clipboard providers offer encoded image bytes but not Qt's application/x-qt-image.
QString clipboardImageType(const QMimeData *p_mime) {
  const auto formats = p_mime->formats();
  for (const auto &format : formats) {
    if (format.startsWith(QLatin1String("image/"), Qt::CaseInsensitive)) {
      return format;
    }
  }
  return {};
}

// Only a failed insertion needs this comparison. In particular, an attachment hook can
// replace the provider's new file before returning control to us. Leave changed bytes alone.
bool unchanged(const Item &p_item, const QString &p_stored, bool p_attachment) {
  QFile stored(p_stored);
  if (!stored.open(QIODevice::ReadOnly)) {
    return false;
  }
  QFile source(p_item.path);
  if (p_attachment && !source.open(QIODevice::ReadOnly)) {
    return false;
  }
  const auto size = p_attachment ? source.size() : p_item.image.bytes.size();
  if (stored.size() != size) {
    return false;
  }
  char actual[16384], original[16384];
  for (qint64 offset = 0; offset < size;) {
    const auto length = qMin<qint64>(sizeof(actual), size - offset);
    if (stored.read(actual, length) != length ||
        (p_attachment && source.read(original, length) != length)) {
      return false;
    }
    const auto *expected = p_attachment ? original : p_item.image.bytes.constData() + offset;
    if (QByteArrayView(actual, length) != QByteArrayView(expected, length)) {
      return false;
    }
    offset += length;
  }
  return stored.atEnd() && (!p_attachment || source.atEnd());
}
} // namespace

QString AsciiDocResourceController::sourceImagePath(const QString &p_target,
                                                    const QString &p_baseDirectory) {
  const auto relative = relativePath(p_target);
  const auto base = absoluteDirectory(p_baseDirectory);
  if (relative.isEmpty() || base.isEmpty() ||
      !contained(base, QDir::cleanPath(QDir(base).filePath(relative)), false)) {
    return {};
  }
  return relative;
}

QByteArray AsciiDocResourceController::readSourceImage(const QString &p_path) {
  QByteArray bytes;
  if (!ImageUtils::readImageFile(p_path, bytes) || validate(bytes).bytes.isEmpty()) {
    return {};
  }
  // Keep the authored image format, not the preview's raster conversion.
  return bytes;
}

struct AsciiDocResourceController::State {
  AsciiDocResourceController *owner;
  ServiceLocator &services;
  QWidget *window;
  Buffer2 buffer;
  quint64 bufferEpoch = 0;
  QString sourcePath;
  Location location;
  bool exporting = false;
  QHash<QString, bool> permissions;
  QPointer<QMessageBox> prompt;
  QPointer<QDialog> dialog;
  QNetworkAccessManager *network = nullptr;
  QPointer<QNetworkReply> reply;
  quint64 localGeneration = 0;
  quint64 remoteGeneration = 0;
  quint64 insertion = 0;

  struct Request {
    QString target;
    ImageCallback callback;
    int revision;
    bool picked;
    quint64 insertion;
    QPointer<ImageInsertDialog> picker;
    quint64 sourceRevision;
  };
  // A remote approval or slow download must not stall local previews. Serial decoding in
  // each lane also bounds working memory when a document lists many large images.
  QQueue<Request> local;
  QQueue<Request> remote;

  State(AsciiDocResourceController *p_owner, ServiceLocator &p_services, QWidget *p_parent)
      : owner(p_owner), services(p_services), window(p_parent) {}

  bool available() const {
    if (exporting) {
      return true;
    }
    auto *buffers = services.get<BufferService>();
    if (!buffers || !buffer.isValid() || buffer.isEncrypted()) {
      return false;
    }
    const auto publication = buffers->snapshotPublication(buffer.id());
    if (!publication.live || publication.busy || publication.bufferEpoch != bufferEpoch) {
      return false;
    }
    const auto current = buffers->getBufferHandle(buffer.id());
    return current.isValid() && !current.isEncrypted() && current.nodeId() == buffer.nodeId() &&
           current.resolvedPath() == sourcePath &&
           absoluteDirectory(current.getResourceBasePath()) == location.base;
  }

  bool writable() const { return !exporting && available() && !buffer.isReadOnly(); }

  bool current(const Target &p_target) const {
    return p_target.serial == insertion && p_target.current() && writable();
  }

  void enqueue(const QString &p_target, ImageCallback p_callback, bool p_picked = false,
               ImageInsertDialog *p_picker = nullptr) {
    const bool web = p_target.startsWith(QLatin1String("https:"), Qt::CaseInsensitive);
    auto &queue = web ? remote : local;
    queue.enqueue({p_target, std::move(p_callback), exporting ? 0 : buffer.getRevision(), p_picked,
                   insertion, p_picker, p_picker ? p_picker->getImageSourceRevision() : 0});
    if (queue.size() == 1) {
      schedule(web);
    }
  }

  bool authorized(bool p_web) const {
    const auto &queue = p_web ? remote : local;
    if (queue.isEmpty() || (p_web && exporting) || !available()) {
      return false;
    }
    const auto &request = queue.head();
    if (request.picked && request.insertion != insertion) {
      return false;
    }
    if (request.sourceRevision &&
        (!request.picker || dialog != request.picker.data() ||
         request.picker->getImageSourceRevision() != request.sourceRevision)) {
      return false;
    }
    return exporting || buffer.getRevision() == request.revision;
  }

  quint64 &generation(bool p_web) { return p_web ? remoteGeneration : localGeneration; }

  void cancel(bool p_includingImports) {
    QList<ImageCallback> cancelled;
    QPointer<QMessageBox> box;
    QPointer<QNetworkReply> job;
    for (bool web : {false, true}) {
      auto &queue = web ? remote : local;
      if (queue.isEmpty()) {
        continue;
      }
      const bool retireHead = p_includingImports || !queue.head().picked;
      for (auto &request : queue) {
        if (p_includingImports || !request.picked) {
          cancelled.append(std::move(request.callback));
        }
      }
      queue.removeIf([p_includingImports](const Request &p_request) {
        return p_includingImports || !p_request.picked;
      });
      if (retireHead) {
        ++generation(web);
        if (web) {
          box = std::exchange(prompt, {});
          job = std::exchange(reply, {});
        }
        if (!queue.isEmpty()) {
          schedule(web);
        }
      }
    }
    if (!cancelled.isEmpty()) {
      // Never re-enter native preview reconciliation from the editor's contentsChange signal.
      QTimer::singleShot(
          0, owner,
          [guard = QPointer<AsciiDocResourceController>(owner), callbacks = std::move(cancelled)] {
            for (const auto &callback : callbacks) {
              if (!guard) {
                return;
              }
              callback({}, {});
            }
          });
    }
    if (job) {
      job->abort();
    }
    if (box) {
      box->reject();
    }
  }

  void schedule(bool p_web) {
    QTimer::singleShot(0, owner, [this, p_web, token = generation(p_web)] {
      if (token != generation(p_web)) {
        return;
      }
      if (!authorized(p_web)) {
        finish(p_web, {});
      } else if (p_web) {
        fetch(QUrl(remote.head().target, QUrl::StrictMode), 0);
      } else {
        decode(false, {});
      }
    });
  }

  void finish(bool p_web, const Image &p_image) {
    auto &queue = p_web ? remote : local;
    const bool valid = !p_image.bytes.isEmpty() && authorized(p_web);
    auto request = queue.dequeue();
    if (!queue.isEmpty()) {
      schedule(p_web);
    }
    if (valid) {
      request.callback(p_image.bytes, p_image.mime);
    } else {
      request.callback({}, {});
    }
  }

  void decode(bool p_web, QByteArray p_bytes) {
    auto *watcher = new QFutureWatcher<Image>(owner);
    QObject::connect(watcher, &QFutureWatcher<Image>::finished, owner,
                     [this, watcher, p_web, token = generation(p_web)] {
                       watcher->deleteLater();
                       if (token == generation(p_web)) {
                         finish(p_web, watcher->result());
                       }
                     });
    if (p_web) {
      watcher->setFuture(QtConcurrent::run(validate, std::move(p_bytes)));
    } else {
      const auto &request = local.head();
      watcher->setFuture(
          QtConcurrent::run([where = location, target = request.target, picked = request.picked] {
            return where.read(target, picked);
          }));
    }
  }

  void fetch(const QUrl &p_url, int p_redirects);
  void choose(const Target &p_target, const QList<QUrl> &p_urls, const QString &p_text);
  void imageDialog(const Target &p_target, const QString &p_source, const QImage &p_pixels,
                   const QByteArray &p_encoded = {});
  void prepare(const Target &p_target, Choice p_choice, const QList<QUrl> &p_urls);
  void prepareWithDocument(const Target &p_target, Choice p_choice, const QList<QUrl> &p_urls,
                           const vte::AsciiDocDocumentPtr &p_doc, bool p_docAttempted);
  void apply(const Target &p_target, Choice p_choice, QList<Item> p_items);
};

void AsciiDocResourceController::State::fetch(const QUrl &p_url, int p_redirects) {
  // Every hop must pass the full scheme/authority and live document checks independently.
  if (p_redirects > c_maxRedirects || !safeHttps(p_url) || !authorized(true)) {
    finish(true, {});
    return;
  }
  const auto origin = p_url.authority(QUrl::FullyEncoded);
  if (!permissions.contains(origin)) {
    if (!window || !window->isVisible()) {
      finish(true, {});
      return;
    }
    auto *box =
        new QMessageBox(QMessageBox::Question, tr("Remote Images"),
                        tr("Allow this document to load images from https://%1?").arg(origin),
                        QMessageBox::Yes | QMessageBox::No, dialog ? dialog.data() : window);
    box->setTextFormat(Qt::PlainText);
    box->setDefaultButton(QMessageBox::No);
    box->setAttribute(Qt::WA_DeleteOnClose);
    prompt = box;
    QObject::connect(box, &QDialog::finished, owner,
                     [this, token = remoteGeneration, origin, p_url, p_redirects](int p_answer) {
                       if (token != remoteGeneration) {
                         return;
                       }
                       prompt.clear();
                       permissions.insert(origin, p_answer == QMessageBox::Yes);
                       fetch(p_url, p_redirects);
                     });
    box->open();
    return;
  }
  if (!permissions.value(origin)) {
    finish(true, {});
    return;
  }
  if (!network) {
    network = new QNetworkAccessManager(owner);
  }
  QNetworkRequest request(p_url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::ManualRedirectPolicy);
  request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
  request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
  request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
  request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
  request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
  request.setTransferTimeout(c_timeoutMs);
  auto *job = network->get(request);
  reply = job;
  job->setReadBufferSize(64 * 1024);
  auto data = std::make_shared<QByteArray>();
  const auto receive = [job, data] {
    const auto available = job->bytesAvailable();
    if (available > c_byteLimit - data->size() ||
        job->header(QNetworkRequest::ContentLengthHeader).toLongLong() > c_byteLimit ||
        job->attribute(QNetworkRequest::OriginalContentLengthAttribute).toLongLong() >
            c_byteLimit) {
      if (!job->isFinished()) {
        job->abort();
      }
      return false;
    }
    if (available > 0) {
      const auto start = data->size();
      data->resize(start + available);
      if (job->read(data->data() + start, available) != available) {
        data->clear();
        job->abort();
        return false;
      }
    }
    return true;
  };
  QObject::connect(job, &QNetworkReply::readyRead, owner, receive);
  QObject::connect(
      job, &QNetworkReply::finished, owner,
      [this, job, data, receive, token = remoteGeneration, p_redirects] {
        job->deleteLater();
        if (token != remoteGeneration) {
          return;
        }
        reply.clear();
        const auto status = job->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto redirect = job->attribute(QNetworkRequest::RedirectionTargetAttribute);
        if (job->error() != QNetworkReply::NoError || !authorized(true) || !receive()) {
          finish(true, {});
        } else if (status >= 300 && status < 400 && redirect.isValid()) {
          fetch(job->url().resolved(redirect.toUrl()), p_redirects + 1);
        } else if (status >= 200 && status < 300) {
          decode(true, std::move(*data));
        } else {
          finish(true, {});
        }
      });
  QTimer::singleShot(c_timeoutMs, job, [job] {
    if (!job->isFinished()) {
      job->abort();
    }
  });
}

AsciiDocResourceController::AsciiDocResourceController(ServiceLocator &p_services,
                                                       const Buffer2 &p_buffer, QWidget *p_parent)
    : QObject(p_parent), m_state(std::make_unique<State>(this, p_services, p_parent)) {
  auto &state = *m_state;
  state.buffer = p_buffer;
  if (p_buffer.isValid() && !p_buffer.isEncrypted()) {
    if (auto *buffers = p_services.get<BufferService>()) {
      state.bufferEpoch = buffers->snapshotPublication(p_buffer.id()).bufferEpoch;
    }
    state.sourcePath = p_buffer.resolvedPath();
    state.location.base = absoluteDirectory(p_buffer.getResourceBasePath());
    state.location.root = state.location.base;
    const auto &id = p_buffer.nodeId().notebookId;
    if (!id.isEmpty()) {
      if (auto *notebooks = p_services.get<NotebookCoreService>()) {
        state.location.root =
            absoluteDirectory(notebooks->buildAbsolutePath(id, QStringLiteral(".")));
      }
    }
  }
}

AsciiDocResourceController::AsciiDocResourceController(ServiceLocator &p_services,
                                                       const QString &p_baseDirectory,
                                                       QWidget *p_parent,
                                                       const QString &p_notebookRoot)
    : QObject(p_parent), m_state(std::make_unique<State>(this, p_services, p_parent)) {
  m_state->exporting = true;
  m_state->location.base = absoluteDirectory(p_baseDirectory);
  m_state->location.root =
      p_notebookRoot.isEmpty() ? m_state->location.base : absoluteDirectory(p_notebookRoot);
}

AsciiDocResourceController::~AsciiDocResourceController() {
  // QObject children (including outstanding watchers) are destroyed after member storage.
  if (m_state->reply) {
    disconnect(m_state->reply, nullptr, this, nullptr);
    m_state->reply->abort();
  }
  if (m_state->prompt) {
    m_state->prompt->deleteLater();
  }
  if (m_state->dialog) {
    m_state->dialog->deleteLater();
  }
}

void AsciiDocResourceController::requestImage(const QString &p_target, ImageCallback p_callback) {
  if (p_callback) {
    m_state->enqueue(p_target, std::move(p_callback));
  }
}

void AsciiDocResourceController::cancelImageRequests() { m_state->cancel(false); }

void AsciiDocResourceController::invalidate() {
  ++m_state->insertion;
  auto dialog = std::exchange(m_state->dialog, {});
  m_state->cancel(true);
  if (dialog) {
    dialog->reject();
  }
}

void AsciiDocResourceController::insertImage(vte::VAsciiDocEditor *p_editor,
                                             const QMimeData *p_mime) {
  auto &state = *m_state;
  if (!p_editor || p_editor->isReadOnly() || state.dialog || !state.writable()) {
    return;
  }
  if (!state.buffer.isFileBacked()) {
    emit message(tr("Save the document before inserting an image file"));
    return;
  }
  QString source;
  QImage pixels;
  QByteArray encoded;
  if (p_mime) {
    const auto urls = p_mime->urls();
    if (!urls.isEmpty()) {
      source = urls.first().toString(QUrl::FullyEncoded);
    } else if (p_mime->hasImage()) {
      pixels = qvariant_cast<QImage>(p_mime->imageData());
      if (pixels.isNull()) {
        emit message(tr("Unable to read the clipboard image"));
        return;
      }
    } else if (const auto format = clipboardImageType(p_mime); !format.isEmpty()) {
      encoded = p_mime->data(format);
      if (encoded.isEmpty() || encoded.size() > c_byteLimit) {
        emit message(tr("Unable to read the clipboard image"));
        return;
      }
    } else {
      source = p_mime->text();
    }
  }
  const Target target(p_editor, ++state.insertion);
  if (!state.current(target)) {
    return;
  }
  state.imageDialog(target, source, pixels, encoded);
}

bool AsciiDocResourceController::insertMimeData(vte::VAsciiDocEditor *p_editor,
                                                const QMimeData *p_mime) {
  if (!p_mime || !p_editor) {
    return false;
  }
  // Snapshot the system MIME object before returning to the event loop. File managers often
  // advertise a thumbnail as well; prefer the original URLs in that case.
  auto urls = p_mime->urls();
  if (urls.isEmpty() && (p_mime->hasImage() || !clipboardImageType(p_mime).isEmpty())) {
    insertImage(p_editor, p_mime);
    return true;
  }
  const auto text = p_mime->text();
  if (urls.isEmpty()) {
    if (p_mime->hasHtml() || text.isEmpty() || text.contains(u'\n') || text.contains(u'\r')) {
      return false;
    }
    if (text.startsWith(QLatin1String("data:image/"), Qt::CaseInsensitive)) {
      insertImage(p_editor, p_mime);
      return true;
    }
    const auto path = QDir::fromNativeSeparators(text);
    const auto url = localPath(path) ? QUrl::fromLocalFile(path) : QUrl(text, QUrl::StrictMode);
    if (!linkAllowed(url)) {
      return false;
    }
    urls.append(url);
  }
  auto &state = *m_state;
  if (!state.dialog && !p_editor->isReadOnly() && state.writable()) {
    const Target target(p_editor, ++state.insertion);
    if (state.current(target)) {
      state.choose(target, urls, text);
    }
  }
  return true;
}

void AsciiDocResourceController::State::choose(const Target &p_target, const QList<QUrl> &p_urls,
                                               const QString &p_text) {
  bool images = true;
  bool files = true;
  bool linkFiles = true;
  bool links = true;
  for (const auto &url : p_urls) {
    const bool file = !localFile(url).isEmpty();
    const bool linkFile = !localLinkFile(url).isEmpty();
    files = files && file;
    linkFiles = linkFiles && linkFile;
    images = images && ((file || safeHttps(url)) && PathUtils::isImageUrl(url.path()));
    links = links && linkAllowed(url);
  }
  auto *theme = services.get<ThemeService>();
  const auto color = [theme](const QString &p_token) {
    return theme ? theme->paletteColor(p_token) : QString();
  };
  auto *picker = new SelectDialog(
      tr("Insert Resource"), color(QStringLiteral("widgets#quickselector#item_icon#fg")),
      color(QStringLiteral("widgets#quickselector#item_icon#border")), window);
  picker->setAttribute(Qt::WA_DeleteOnClose);
  if (images && buffer.isFileBacked()) {
    picker->addSelection(tr("Insert As Image"), CopyImage);
  }
  if (images && files && !location.base.isEmpty()) {
    picker->addSelection(tr("Insert As Relative Image Link"), ReferenceImage);
  }
  if (links) {
    picker->addSelection(tr("Insert As Link"), Link);
  }
  if (linkFiles && !location.base.isEmpty()) {
    picker->addSelection(tr("Insert As Relative Link"), RelativeLink);
  }
  if (files && !location.base.isEmpty() && buffer.isAttachmentSupported()) {
    picker->addSelection(tr("Attach And Insert Link"), Attach);
  }
  if (!p_target.inWidget) {
    picker->addSelection(tr("Insert As Text"), Text);
  }
  dialog = picker;
  QObject::connect(
      picker, &QDialog::finished, owner, [this, picker, p_target, p_urls, p_text](int p_result) {
        if (dialog != picker) {
          return;
        }
        dialog.clear();
        if (p_result != QDialog::Accepted || !current(p_target)) {
          return;
        }
        if (picker->getSelection() < 0) {
          return;
        }
        const auto kind = static_cast<Choice>(picker->getSelection());
        if (kind == Text) {
          const auto text = !p_text.isEmpty() && p_urls.size() == 1
                                ? p_text
                                : QUrl::toStringList(p_urls, QUrl::FullyEncoded).join(u'\n');
          p_target.editor->insertText(text);
        } else if (kind == CopyImage && p_urls.size() == 1) {
          const auto &url = p_urls.first();
          imageDialog(p_target,
                      url.isLocalFile() ? url.toLocalFile() : url.toString(QUrl::FullyEncoded), {});
        } else {
          QTimer::singleShot(0, owner, [this, p_target, kind, p_urls] {
            if (current(p_target)) {
              prepare(p_target, kind, p_urls);
            }
          });
        }
      });
  picker->open();
}

void AsciiDocResourceController::State::imageDialog(const Target &p_target, const QString &p_source,
                                                    const QImage &p_pixels,
                                                    const QByteArray &p_encoded) {
  auto *picker = new ImageInsertDialog(tr("Insert Image"), {}, {}, {}, services.get<ConfigMgr2>(),
                                       true, window);
  picker->setAttribute(Qt::WA_DeleteOnClose);
  picker->setAsciiDocMode();
  dialog = picker;
  QObject::connect(picker, &ImageInsertDialog::imageSourceRequested, owner,
                   [this, p_target, picker](const QString &p_path) {
                     if (dialog != picker || !current(p_target)) {
                       return;
                     }
                     picker->clearInformationText();
                     const auto revision = picker->getImageSourceRevision();
                     enqueue(
                         p_path,
                         [guard = QPointer<ImageInsertDialog>(picker), revision,
                          p_path](const QByteArray &p_data, const QString &) {
                           if (!guard || guard->getImageSourceRevision() != revision ||
                               guard->getImagePath() != p_path) {
                             return;
                           }
                           if (p_data.isEmpty()) {
                             guard->setInformationText(
                                 tr("The image is unavailable, unsafe or too large."),
                                 Dialog::InformationLevel::Warning);
                           } else {
                             guard->setSourceImageData(p_data);
                           }
                         },
                         true, picker);
                   });
  QObject::connect(picker, &QDialog::finished, owner, [this, picker, p_target](int p_result) {
    if (dialog != picker) {
      return;
    }
    dialog.clear();
    if (p_result != QDialog::Accepted || !current(p_target) || picker->getImage().isNull()) {
      return;
    }
    Item item;
    item.label = picker->getImageAltText();
    item.image = validate(picker->getImageData());
    if (item.image.bytes.isEmpty()) {
      emit owner->message(tr("The image is unavailable, unsafe or too large."));
      return;
    }
    // Let Qt restore the active cell before delegating to native table actions.
    QTimer::singleShot(
        0, owner, [this, p_target, item = std::move(item)] { apply(p_target, CopyImage, {item}); });
  });
  if (!p_pixels.isNull()) {
    picker->setImageSource(ImageInsertDialog::ImageData);
    picker->setImage(p_pixels);
    if (picker->getImage().isNull()) {
      picker->setInformationText(tr("Image dimensions exceed the supported limit"),
                                 Dialog::InformationLevel::Warning);
    }
  } else if (!p_encoded.isEmpty()) {
    picker->setSourceImageData(p_encoded);
    if (picker->getImage().isNull()) {
      picker->setInformationText(tr("Unable to read the clipboard image"),
                                 Dialog::InformationLevel::Warning);
    }
  } else if (!p_source.isEmpty()) {
    picker->setImagePath(p_source);
  }
  picker->open();
}

void AsciiDocResourceController::State::prepare(const Target &p_target, Choice p_choice,
                                                const QList<QUrl> &p_urls) {
  prepareWithDocument(p_target, p_choice, p_urls, nullptr, false);
}

void AsciiDocResourceController::State::prepareWithDocument(const Target &p_target, Choice p_choice,
                                                            const QList<QUrl> &p_urls,
                                                            const vte::AsciiDocDocumentPtr &p_doc,
                                                            bool p_docAttempted) {
  const bool linkChoice = (p_choice == Link || p_choice == RelativeLink);
  bool needsSelfHeadingDoc = false;
  if (linkChoice && !sourcePath.isEmpty()) {
    for (const auto &url : p_urls) {
      const QString path = localLinkFile(url);
      if (!path.isEmpty() && url.hasFragment() && PathUtils::areSamePaths(sourcePath, path)) {
        needsSelfHeadingDoc = true;
        break;
      }
    }
  }
  const auto currentDoc =
      p_doc ? p_doc : (p_target.editor ? p_target.editor->currentDocument() : nullptr);
  if (!p_docAttempted && needsSelfHeadingDoc && p_target.editor && !currentDoc) {
    QObject::connect(
        p_target.editor, &vte::VAsciiDocEditor::documentReady, owner,
        [this, p_target, p_choice, p_urls](const vte::AsciiDocDocumentPtr &p_readyDoc, quint64) {
          if (current(p_target)) {
            prepareWithDocument(p_target, p_choice, p_urls, p_readyDoc, true);
          }
        },
        Qt::SingleShotConnection);
    p_target.editor->requestDocument();
    return;
  }
  QList<Item> items;
  items.reserve(p_urls.size());
  const auto doc = currentDoc;
  const auto docIds = doc ? doc->effectiveHeadingIds() : QStringList{};
  for (const auto &url : p_urls) {
    Item item;
    item.path = linkChoice ? localLinkFile(url) : localFile(url);
    item.label = item.path.isEmpty() ? url.toDisplayString() : QFileInfo(item.path).fileName();
    const bool sameFile = linkChoice && !item.path.isEmpty() && !sourcePath.isEmpty() &&
                          PathUtils::areSamePaths(sourcePath, item.path);
    const QString encodedFragment = url.fragment(QUrl::FullyEncoded);
    if (sameFile && !encodedFragment.isEmpty()) {
      const QString decodedFrag = url.fragment(QUrl::FullyDecoded);
      QString headingTitle;
      if (doc) {
        const int idx = docIds.indexOf(decodedFrag);
        if (idx >= 0 && idx < doc->headings().size()) {
          headingTitle = doc->headings().at(idx).m_title;
        }
      }
      item.label =
          LinkInsertUtils::resolveSelfHeadingLinkText(headingTitle, decodedFrag, item.label);
    }
    if (p_choice == Link && linkAllowed(url)) {
      item.destination = url.toString(QUrl::FullyEncoded);
    } else if (p_choice == RelativeLink) {
      const QString rel = relativeTarget(location.base, item.path);
      item.destination = rel.isEmpty()
                             ? QString()
                             : LinkInsertUtils::composeRelativeLink(rel, encodedFragment, sameFile);
    } else if (p_choice == CopyImage || p_choice == ReferenceImage) {
      item.label.clear();
    }
    items.append(std::move(item));
  }
  if (p_choice != CopyImage) {
    apply(p_target, p_choice, std::move(items));
    return;
  }
  // Validate the complete batch before creating any files. Local and network completions may
  // arrive in either order, so keep the original positions rather than appending on delivery.
  struct Batch {
    QList<Item> items;
    qsizetype remaining;
  };
  auto batch = std::make_shared<Batch>(Batch{std::move(items), p_urls.size()});
  for (qsizetype i = 0; i < p_urls.size(); ++i) {
    const auto &url = p_urls.at(i);
    enqueue(
        url.toString(QUrl::FullyEncoded),
        [this, p_target, batch, i](const QByteArray &p_data, const QString &p_mime) {
          if (!current(p_target) || batch->remaining == 0) {
            return;
          }
          if (p_data.isEmpty()) {
            batch->remaining = 0;
            batch->items.clear();
            emit owner->message(tr("The image is unavailable, unsafe or too large."));
            return;
          }
          batch->items[i].image = {p_data, p_mime};
          if (--batch->remaining == 0) {
            apply(p_target, CopyImage, std::move(batch->items));
          }
        },
        true);
  }
}

void AsciiDocResourceController::State::apply(const Target &p_target, Choice p_choice,
                                              QList<Item> p_items) {
  if (!current(p_target) || p_items.isEmpty()) {
    return;
  }
  const bool image = p_choice == CopyImage || p_choice == ReferenceImage;
  const bool attachment = p_choice == Attach;
  const bool storing = attachment || p_choice == CopyImage;
  auto base = location.base;
  if (image) {
    const auto document = p_target.editor->currentDocument();
    if (!document) {
      // Never assume an absent parser result means an empty imagesdir. Await the current
      // metadata, but never replay this operation at a later cursor or on a different note.
      QObject::connect(
          p_target.editor, &vte::VAsciiDocEditor::documentReady, owner,
          [this, p_target, p_choice,
           items = std::move(p_items)](const vte::AsciiDocDocumentPtr &p_doc, quint64) mutable {
            if (p_doc && current(p_target)) {
              apply(p_target, p_choice, std::move(items));
            } else if (!p_doc && current(p_target)) {
              emit owner->message(tr("Unable to resolve the document's image directory"));
            }
          },
          Qt::SingleShotConnection);
      p_target.editor->requestDocument();
      return;
    }
    base = location.directory(document->imagesDir());
    if (base.isEmpty()) {
      emit owner->message(tr("The imagesdir attribute must resolve to a local directory inside "
                             "the note directory or notebook"));
      return;
    }
  }
  const auto target = p_target;
  const QPointer<AsciiDocResourceController> guard(owner);
  const auto root = location.root;
  const auto path = sourcePath;
  const auto epoch = bufferEpoch;
  auto handle = buffer;
  auto *buffers = services.get<BufferService>();
  const QPointer<QObject> lifetime(buffers->asQObject());
  const QPointer<NotebookCoreService> notebooks(services.get<NotebookCoreService>());
  const auto folder = storing ? storageFolder(notebooks, handle) : QString();
  if (storing && (!handle.isFileBacked() || !contained(root, folder, true) ||
                  (attachment && !handle.isAttachmentSupported()))) {
    emit owner->message(tr("The resource folder is not available inside this note or notebook"));
    return;
  }
  for (auto &item : p_items) {
    if (p_choice == ReferenceImage && contained(root, item.path, false)) {
      item.destination = relativeTarget(base, item.path);
    }
    if ((!storing && item.destination.isEmpty()) ||
        (attachment && (item.path.isEmpty() || inside(folder, item.path) ||
                        inside(folder, QFileInfo(item.path).canonicalFilePath())))) {
      emit owner->message(tr("The selected resource cannot be inserted"));
      return;
    }
  }

  // Storage hooks can reenter, close, retarget or replace this window. Retain only provider
  // identifiers returned by successful creates, and never delete via a retargeted handle.
  const auto sameStorage = [&] {
    if (!lifetime) {
      return false;
    }
    const auto publication = buffers->snapshotPublication(handle.id());
    if (!publication.live || publication.busy || publication.bufferEpoch != epoch) {
      return false;
    }
    const auto live = buffers->getBufferHandle(handle.id());
    return live.isValid() && !live.isEncrypted() && !live.isReadOnly() &&
           live.nodeId() == handle.nodeId() && live.resolvedPath() == path &&
           storageFolder(notebooks, live) == folder && contained(root, folder, true);
  };
  const auto rollback = qScopeGuard([&] {
    for (auto it = p_items.crbegin(); it != p_items.crend(); ++it) {
      if (it->created.isEmpty()) {
        continue;
      }
      const auto stored = QDir(folder).filePath(QFileInfo(it->created).fileName());
      if (!sameStorage() || !contained(root, stored, false) ||
          !unchanged(*it, stored, attachment) ||
          !(attachment ? handle.deleteAttachment(it->created) : handle.deleteAsset(it->created))) {
        qWarning() << "Unable to roll back AsciiDoc resource" << it->created;
        if (guard) {
          emit guard->message(tr("Unable to remove an uncommitted resource: %1").arg(it->created));
        }
      }
    }
  });
  if (storing) {
    for (auto &item : p_items) {
      if (!sameStorage()) {
        return;
      }
      if (attachment) {
        item.created = handle.insertAttachment(item.path);
      } else {
        const auto suffix = item.image.mime.section(u'/', 1);
        const auto name = FileUtils2::generateUniqueFileName(folder, {}, suffix);
        const QFileInfo candidate(QDir(folder), name);
        if (candidate.isSymLink() || candidate.isJunction()) {
          emit guard->message(tr("The selected resource cannot be inserted"));
          return;
        }
        item.created = handle.insertAssetRaw(name, item.image.bytes);
      }
      if (!guard || !lifetime || !current(target)) {
        return;
      }
      const auto stored = QDir(folder).filePath(QFileInfo(item.created).fileName());
      if (item.created.isEmpty() || !sameStorage() || !contained(root, stored, false)) {
        emit guard->message(tr("Unable to store the selected resource"));
        return;
      }
      item.destination = relativeTarget(base, stored);
      if (item.destination.isEmpty()) {
        emit guard->message(tr("The selected resource cannot be inserted"));
        return;
      }
    }
  }
  if (!current(target) ||
      (!target.inWidget && target.editor->getTextEdit()->isViewportWidgetFocused())) {
    return;
  }
  const auto action = image ? vte::AsciiDocAction::Image : vte::AsciiDocAction::Link;
  if (target.inWidget) {
    QList<QPair<vte::AsciiDocAction, QVariant>> actions;
    actions.reserve(p_items.size());
    for (const auto &item : p_items) {
      actions.append({action, QStringList{item.label, item.destination}});
    }
    if (!guard || !target.editor || target.serial != insertion || !writable() ||
        !target.editor->completeTableActions(target.tableActionTarget, actions)) {
      if (guard) {
        emit guard->message(tr("The selected resource cannot be inserted here"));
      }
      return;
    }
    for (auto &item : p_items) {
      item.created.clear();
    }
    return;
  }
  auto cursor = target.editor->getTextEdit()->textCursor();
  const bool batch = p_items.size() > 1;
  if (batch) {
    cursor.beginEditBlock();
  }
  const auto endEdit = qScopeGuard([&] {
    if (batch && target.document) {
      cursor.endEditBlock();
    }
  });
  bool first = true;
  for (auto &item : p_items) {
    if (!guard || !target.editor || target.serial != insertion || !writable()) {
      return;
    }
    if (!first && batch && !image) {
      target.editor->insertText(QStringLiteral(" "));
    }
    first = false;
    if (!guard || !target.editor || target.serial != insertion ||
        !target.editor->handleTypeAction(action, QStringList{item.label, item.destination})) {
      if (guard) {
        emit guard->message(tr("The selected resource cannot be inserted here"));
      }
      return;
    }
    // Undo/redo, passthrough and attribute substitutions can all keep this file live.
    // Once the native action has accepted it, no automatic cleanup is safe.
    item.created.clear();
  }
}
