#include "asciidocpreviewhelper.h"

#include <QEvent>
#include <QFutureWatcher>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPixmap>
#include <QTextDocument>
#include <QVariant>
#include <QtConcurrent/QtConcurrentRun>

#include <utility>

#include <vtextedit/vasciidoceditor.h>
#include <vtextedit/vtextedit.h>

#include "previewscaleutils.h"
#include <controllers/asciidocrendercontroller.h>
#include <controllers/asciidocresourcecontroller.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/markdowneditorconfig.h>
#include <core/markdownwebglobaloptions.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <gui/services/webviewjobs.h>
#include <gui/utils/imageutils.h>

using namespace vnotex;

namespace {
constexpr qint64 c_imageByteLimit = 32 * 1024 * 1024;
constexpr int c_plantUmlTimeoutMs = 30000;

bool isPlantUml(const QString &p_language) {
  return p_language == QStringLiteral("plantuml") || p_language == QStringLiteral("puml");
}

bool validServer(const QUrl &p_url) {
  return p_url.isValid() && p_url.scheme() == QStringLiteral("https") && !p_url.host().isEmpty() &&
         !p_url.authority().contains(QLatin1Char('@')) && !p_url.hasQuery() &&
         !p_url.hasFragment() && !p_url.toEncoded().contains("%00");
}

// Match plantuml/synchro2.js: raw DEFLATE, PlantUML's alphabet and zero-padded triples.
QString encodePlantUml(const QString &p_body) {
  const auto compressed = qCompress(p_body.toUtf8());
  // qCompress prefixes a four-byte size and wraps DEFLATE in a two-byte zlib
  // header and four-byte Adler-32 trailer.
  if (compressed.size() <= 10)
    return {};
  const auto raw = QByteArrayView(compressed).sliced(6, compressed.size() - 10);
  static constexpr char alphabet[] =
      "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_";
  QString encoded;
  encoded.reserve((raw.size() + 2) / 3 * 4);
  for (qsizetype i = 0; i < raw.size(); i += 3) {
    const unsigned a = uchar(raw[i]);
    const unsigned b = i + 1 < raw.size() ? uchar(raw[i + 1]) : 0;
    const unsigned c = i + 2 < raw.size() ? uchar(raw[i + 2]) : 0;
    encoded += QLatin1Char(alphabet[a >> 2]);
    encoded += QLatin1Char(alphabet[((a & 3) << 4) | (b >> 4)]);
    encoded += QLatin1Char(alphabet[((b & 15) << 2) | (c >> 6)]);
    encoded += QLatin1Char(alphabet[c & 63]);
  }
  return encoded;
}

// Only immutable data reaches the global pool. Closing the owner disconnects delivery without
// blocking the editor on a decoder (including QtSvg) already in flight.
template <typename Result, typename Completion>
void deliver(QObject *p_owner, const QFuture<Result> &p_future, Completion p_complete) {
  auto *watcher = new QFutureWatcher<Result>(p_owner);
  QObject::connect(watcher, &QFutureWatcherBase::finished, watcher,
                   [watcher, complete = std::move(p_complete)] {
                     watcher->deleteLater();
                     complete(watcher->future().takeResult());
                   });
  watcher->setFuture(p_future);
}

QImage decodeWebPreview(const QJsonObject &p_result) {
  const auto format = p_result.value(QStringLiteral("format")).toString();
  if (format != QStringLiteral("png") && format != QStringLiteral("svg"))
    return {};
  auto data = p_result.value(QStringLiteral("data")).toString().toUtf8();
  if (p_result.value(QStringLiteral("base64")).toBool())
    data = QByteArray::fromBase64(data, QByteArray::AbortOnBase64DecodingErrors);
  // Never send unvalidated SVG to a Qt image plugin, even from the restricted renderer.
  QByteArray raster, mime;
  if (!ImageUtils::protectedImageData(data, raster, mime) || mime != QByteArrayLiteral("image/png"))
    return {};
  auto image = QImage::fromData(raster, "PNG");
  const int width = p_result.value(QStringLiteral("logicalWidth")).toInt();
  const int height = p_result.value(QStringLiteral("logicalHeight")).toInt();
  if (!image.isNull() && width > 0 && height > 0) {
    // The web raster can be supersampled on top of the editor's screen scale. Keep the
    // worker's logical geometry for both QLabel and table-cell pixmaps.
    image.setDevicePixelRatio(qMax(1.0, qreal(image.width()) / width));
  }
  return image;
}

class DiagramPreview final : public QLabel {
public:
  DiagramPreview(QImage p_image, const QString &p_language, const QColor &p_background,
                 QWidget *p_parent)
      : QLabel(p_parent) {
    setObjectName(QStringLiteral("asciidocDiagramPreview"));
    setAccessibleName(p_language);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setScaledContents(true);
    setPixmap(QPixmap::fromImage(std::move(p_image)));
    if (p_background.isValid()) {
      auto colors = palette();
      colors.setColor(QPalette::Window, p_background);
      setPalette(colors);
      setAutoFillBackground(true);
    }
  }

  int heightForWidth(int p_width) const override {
    const auto size = sizeHint();
    return qMax(1, qRound(qreal(size.height()) * p_width / qMax(1, size.width())));
  }
};
} // namespace

AsciiDocPreviewHelper::AsciiDocPreviewHelper(ServiceLocator &p_services, const Buffer2 &p_buffer,
                                             AsciiDocResourceController *p_resources,
                                             QObject *p_parent)
    : QObject(p_parent), m_services(p_services), m_buffers(p_services.get<BufferService>()),
      m_bufferId(p_buffer.isEncrypted() ? QString() : p_buffer.id()),
      m_bufferEpoch(m_buffers && !m_bufferId.isEmpty()
                        ? m_buffers->snapshotPublication(m_bufferId).bufferEpoch
                        : 0),
      m_resources(p_resources), m_plantUmlEndpoint(plantUmlEndpoint(p_services)) {
  m_refresh.setSingleShot(true);
  m_refresh.setInterval(50);
  connect(&m_refresh, &QTimer::timeout, this, &AsciiDocPreviewHelper::refresh);
}

AsciiDocPreviewHelper::~AsciiDocPreviewHelper() { invalidate(); }

void AsciiDocPreviewHelper::configure(vte::AsciiDocEditorConfig &p_config) {
  invalidate();
  using Config = vte::AsciiDocEditorConfig;
  p_config.m_inplacePreviewSources =
      Config::Image | Config::Source | Config::Stem | Config::Table | Config::Admonition;
  p_config.m_autoFoldPreviewedBlocks = true;
  p_config.m_tableEditingEnabled = true;

  const QPointer<AsciiDocPreviewHelper> self(this);
  p_config.m_imageReader = [self](const QString &p_target) {
    return self ? self->lookup({Request::Image, {}, p_target}) : QImage();
  };
  p_config.m_typedStemRenderer = [self](const QString &p_formula, bool p_block, bool p_ascii) {
    if (!self || p_ascii)
      return QImage();
    return self->lookup({p_block ? Request::BlockTex : Request::InlineTex, {}, p_formula});
  };
  p_config.m_previewFactory = [self](const vte::adoc::Block &p_block, const QString &p_source,
                                     QWidget *p_parent) -> QWidget * {
    // Leave images, STEM, sheets and admonitions to the native adapter. Ordinary listings
    // have no fallback widget and therefore cannot be accidentally auto-folded.
    if (!self || !self->m_editor || p_block.m_kind != vte::adoc::BlockKind::Source ||
        p_block.m_language.isEmpty() || p_block.m_bodyStart < p_block.m_start ||
        p_block.m_bodyEnd <= p_block.m_bodyStart || p_block.m_bodyEnd > p_block.m_end ||
        p_block.m_end - p_block.m_start != p_source.size())
      return nullptr;
    const auto language = p_block.m_language.trimmed().toLower();
    if (!AsciiDocRenderController::diagramLanguages().contains(language) ||
        (isPlantUml(language) && self->m_plantUmlEndpoint.isEmpty()))
      return nullptr;
    // p_source is the full block, while the parser offsets are document-relative UTF-16.
    const auto body = p_source.sliced(p_block.m_bodyStart - p_block.m_start,
                                      p_block.m_bodyEnd - p_block.m_bodyStart);
    auto image = self->lookup({Request::Diagram, language, body});
    if (image.isNull())
      return nullptr;
    QColor background;
    if (language != QStringLiteral("typst") && language != QStringLiteral("mathjax")) {
      background = self->m_editor->theme()->editorStyle(vte::Theme::Preview).backgroundColor();
    }
    return new DiagramPreview(std::move(image), language, background, p_parent);
  };
}

void AsciiDocPreviewHelper::setEditor(vte::VAsciiDocEditor *p_editor) {
  if (m_editor == p_editor)
    return;
  if (m_editor) {
    m_editor->removeEventFilter(this);
    disconnect(m_editor->document(), nullptr, this, nullptr);
    disconnect(m_editor, nullptr, this, nullptr);
    invalidate();
  }
  m_editor = p_editor;
  if (!m_editor)
    return;
  m_editor->installEventFilter(this);
  connect(m_editor, &QObject::destroyed, this, &AsciiDocPreviewHelper::invalidate);
  connect(m_editor->document(), &QTextDocument::contentsChange, this,
          [this](int, int p_removed, int p_added) {
            // The native parser clears currentDocument synchronously on a genuine edit,
            // including a same-text reload. Do not interpret a layout pass as a new source.
            if ((p_removed || p_added) && m_editor && !m_editor->currentDocument())
              invalidate();
          });
}

bool AsciiDocPreviewHelper::eventFilter(QObject *p_object, QEvent *p_event) {
  if (p_object == m_editor) {
    if (p_event->type() == QEvent::Hide)
      invalidate();
    else if (p_event->type() == QEvent::Show && m_editor->currentDocument())
      scheduleRefresh();
  }
  return false;
}

void AsciiDocPreviewHelper::setSession(WebViewJobSession *p_session) {
  // The ordinary shared Markdown session has a file base and a different network policy.
  // Only accept the private shell minted for this precise resource controller.
  if (p_session && (!m_resources || p_session->property("asciiDocResources").value<QObject *>() !=
                                        m_resources.data()))
    p_session = nullptr;
  if (m_session == p_session)
    return;
  if (m_session) {
    disconnect(m_session, nullptr, this, nullptr);
    invalidate();
  }
  m_session = p_session;
  if (!m_session)
    return;
  connect(m_session, &QObject::destroyed, this, &AsciiDocPreviewHelper::invalidate);
  connect(m_session, &WebViewJobSession::generationChanged, this, [this] {
    m_scope.clear(); // The session already retired the old page and all its jobs.
    invalidate();
  });
  connect(m_session, &WebViewJobSession::readyChanged, this, [this](bool p_ready) {
    if (p_ready && m_scope.isEmpty())
      scheduleRefresh();
  });
  if (m_session->isReady())
    scheduleRefresh();
}

void AsciiDocPreviewHelper::invalidate() {
  ++m_generation;
  m_sessionRequested = false;
  m_refresh.stop();
  m_revision = -1;
  m_queue.clear();
  m_requested.clear();
  m_arrived.clear();
  m_cache.clear();
  delete std::exchange(m_plantUmlNetwork, nullptr);
  auto session = m_session;
  const auto scope = std::exchange(m_scope, {});
  if (session && !scope.isEmpty()) {
    session->cancelOwner(this);
    // Cleanup is FIFO after the cancelled job drains, and belongs to the session, not us.
    if (session)
      session->submit(QStringLiteral("markdown.releaseScope"), {{QStringLiteral("scope"), scope}},
                      session, {});
  }
}

bool AsciiDocPreviewHelper::checkBinding() {
  if (!m_buffers || m_bufferId.isEmpty())
    return false;
  // A Buffer2 handle alone survives close. The publication identifies the actual open
  // buffer and provides a safe revision even while the save worker owns the core buffer.
  const auto publication = m_buffers->snapshotPublication(m_bufferId);
  if (!publication.live || publication.bufferEpoch != m_bufferEpoch) {
    invalidate();
    return false;
  }
  if (m_revision >= 0 && publication.coreRevision != m_revision) {
    // Saving this very draft can advance the core revision without a source edit. Never
    // publish old results; let the current native snapshot ask for what is still missing.
    const QPointer<AsciiDocPreviewHelper> self(this);
    invalidate();
    if (self)
      scheduleRefresh();
    return false;
  }
  m_revision = publication.coreRevision;
  return true;
}

QImage AsciiDocPreviewHelper::lookup(Request p_request) {
  if (!m_editor || !m_editor->isVisible() || !m_resources || m_bufferId.isEmpty() ||
      QStringView(p_request.source).trimmed().isEmpty())
    return {};
  if (p_request.kind != Request::Image && !isPlantUml(p_request.language)) {
    if (m_sessionRequested && !m_session)
      return {};
    p_request.zoom = PreviewScaleUtils::zoomRatio(m_editor->editorFontPointSize(),
                                                  m_editor->baseEditorFontPointSize());
    p_request.pixelRatio = m_editor->devicePixelRatioF();
    p_request.width = m_editor->getTextEdit()->viewport()->width();
  }
  const auto arrived = m_arrived.constFind(p_request);
  if (arrived != m_arrived.cend())
    return arrived.value();
  if (const auto *image = m_cache.object(p_request))
    return *image;
  // Includes failures for this source generation: another image's success must not start
  // an unbounded retry loop for a broken formula or a denied remote resource.
  if (!m_requested.contains(p_request)) {
    m_requested.insert(p_request);
    m_queue.append(std::move(p_request));
    if (m_queue.size() == 1)
      QMetaObject::invokeMethod(this, &AsciiDocPreviewHelper::dispatch, Qt::QueuedConnection);
  }
  return {};
}

void AsciiDocPreviewHelper::dispatch() {
  if (m_queue.isEmpty() || !m_editor || !m_editor->isVisible() || !m_editor->currentDocument() ||
      !m_resources || !checkBinding())
    return;
  const auto queue = std::exchange(m_queue, {});
  const auto generation = m_generation;
  const QPointer<AsciiDocPreviewHelper> self(this);
  for (const auto &request : queue) {
    if (!self || generation != m_generation || !m_resources)
      return;
    if (request.kind == Request::Image || isPlantUml(request.language)) {
      const auto receive = [self, generation, request](const QByteArray &p_data) {
        if (!self || generation != self->m_generation ||
            (request.kind == Request::Image && !self->checkBinding()) || p_data.isEmpty())
          return;
        // Both resource transports supply validated passive raster bytes only.
        deliver(self, QtConcurrent::run([p_data] { return QImage::fromData(p_data); }),
                [self, generation, request](const QImage &p_image) {
                  self->accept(request, generation, p_image);
                });
      };
      if (request.kind == Request::Image) {
        m_resources->requestImage(request.source, [receive](const QByteArray &p_data,
                                                            const QString &) { receive(p_data); });
      } else if (!m_plantUmlEndpoint.isEmpty() &&
                 m_plantUmlEndpoint == plantUmlEndpoint(m_services)) {
        if (!m_plantUmlNetwork)
          m_plantUmlNetwork = new QNetworkAccessManager(this);
        requestPlantUml(m_plantUmlEndpoint, request.source, m_plantUmlNetwork, receive);
      }
      continue;
    }
    if (!m_session && !m_sessionRequested) {
      m_sessionRequested = true;
      emit sessionRequested();
      if (!self || generation != m_generation || !checkBinding())
        return;
    }
    if (m_session)
      submitWebJob(request);
    else
      m_requested.remove(request);
  }
}

void AsciiDocPreviewHelper::submitWebJob(const Request &p_request) {
  if (m_scope.isEmpty())
    m_scope = QStringLiteral("asciidoc:%1:%2").arg(m_session->generation()).arg(m_generation);
  QJsonObject args{{QStringLiteral("scope"), m_scope},
                   {QStringLiteral("zoom"), p_request.zoom},
                   {QStringLiteral("devicePixelRatio"), p_request.pixelRatio},
                   {QStringLiteral("width"), p_request.width}};
  const bool diagram = p_request.kind == Request::Diagram;
  if (diagram) {
    args.insert(QStringLiteral("language"), p_request.language == QStringLiteral("wave")
                                                ? QStringLiteral("wavedrom")
                                                : p_request.language);
    args.insert(QStringLiteral("source"), p_request.source);
  } else {
    const auto guard =
        p_request.kind == Request::BlockTex ? QStringLiteral("$$") : QStringLiteral("$");
    args.insert(QStringLiteral("source"), guard + p_request.source + guard);
  }
  m_session->submit(
      diagram ? QStringLiteral("markdown.previewGraph") : QStringLiteral("markdown.previewMath"),
      args, this, [this, generation = m_generation, p_request](const WebViewJobResult &p_result) {
        if (generation != m_generation || p_result.status != WebViewJobResult::Status::Success ||
            !p_result.value.isObject())
          return;
        deliver(this, QtConcurrent::run(decodeWebPreview, p_result.value.toObject()),
                [this, generation, p_request](const QImage &p_image) {
                  accept(p_request, generation, p_image);
                });
      });
}

void AsciiDocPreviewHelper::accept(const Request &p_request, quint64 p_generation,
                                   const QImage &p_image) {
  if (p_generation != m_generation || p_image.isNull() || !m_resources || !m_editor ||
      !m_editor->isVisible() || !m_editor->currentDocument() ||
      (isPlantUml(p_request.language) && m_plantUmlEndpoint != plantUmlEndpoint(m_services)))
    return;
  m_requested.remove(p_request);
  m_arrived.insert(p_request, p_image);
  scheduleRefresh();
}

void AsciiDocPreviewHelper::scheduleRefresh() {
  if (!m_refresh.isActive())
    m_refresh.start();
}

void AsciiDocPreviewHelper::refresh() {
  if (!m_editor || !m_editor->isVisible() || !m_editor->currentDocument() || !m_resources ||
      !checkBinding())
    return;
  const auto generation = m_generation;
  const QPointer<AsciiDocPreviewHelper> self(this);
  m_editor->refreshPendingPreviews();
  if (!self || generation != m_generation)
    return;
  // Publish the entire burst before applying the byte budget. Otherwise a large image
  // could evict an earlier result before VTextEdit has had one chance to consume it.
  for (auto it = m_arrived.begin(); it != m_arrived.end(); ++it) {
    const auto cost = it.value().sizeInBytes();
    m_cache.insert(it.key(), new QImage(std::move(it.value())), cost);
  }
  m_arrived.clear();
}

QUrl AsciiDocPreviewHelper::plantUmlEndpoint(ServiceLocator &p_services) {
  auto *config = p_services.get<ConfigMgr2>();
  if (!config)
    return {};
  const auto &settings = config->getEditorConfig().getMarkdownEditorConfig();
  if (!settings.getWebPlantUml())
    return {};
  QUrl endpoint(MarkdownWebGlobalOptions::plantUmlService(settings.getPlantUmlWebService()),
                QUrl::StrictMode);
  if (!validServer(endpoint))
    return {};
  auto path = endpoint.path(QUrl::FullyEncoded);
  while (path.endsWith(QLatin1Char('/')))
    path.chop(1);
  if (!path.endsWith(QStringLiteral("/png")))
    path += QStringLiteral("/png");
  endpoint.setPath(path, QUrl::StrictMode);
  return endpoint;
}

bool AsciiDocPreviewHelper::updatePlantUmlEndpoint() {
  const auto endpoint = plantUmlEndpoint(m_services);
  if (m_plantUmlEndpoint == endpoint)
    return false;
  m_plantUmlEndpoint = endpoint;
  invalidate();
  return true;
}

void AsciiDocPreviewHelper::requestPlantUml(const QUrl &p_endpoint, const QString &p_body,
                                            QNetworkAccessManager *p_manager,
                                            std::function<void(const QByteArray &)> p_callback) {
  if (!p_manager || !validServer(p_endpoint) ||
      !p_endpoint.path().endsWith(QStringLiteral("/png")) ||
      QStringView(p_body).trimmed().isEmpty()) {
    p_callback({});
    return;
  }
  const auto encoded = encodePlantUml(p_body);
  if (encoded.isEmpty()) {
    p_callback({});
    return;
  }
  // The public service redirects POST to its HTML viewer. Request the image
  // directly as Markdown does; the reversible URL must not be logged or cached.
  auto url = p_endpoint;
  url.setPath(url.path(QUrl::FullyEncoded) + QLatin1Char('/') + encoded, QUrl::StrictMode);
  QNetworkRequest request(url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::ManualRedirectPolicy);
  request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
  request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
  request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
  request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
  request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
  request.setRawHeader("Accept", "image/png");
  request.setRawHeader("Accept-Encoding", "identity");
  request.setTransferTimeout(c_plantUmlTimeoutMs);
  auto *reply = p_manager->get(request);
  reply->setReadBufferSize(c_imageByteLimit + 1);
  connect(reply, &QNetworkReply::readyRead, reply, [reply] {
    if (reply->bytesAvailable() > c_imageByteLimit ||
        reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > c_imageByteLimit)
      reply->abort();
  });
  QTimer::singleShot(c_plantUmlTimeoutMs, reply, [reply] {
    if (!reply->isFinished())
      reply->abort();
  });
  connect(reply, &QNetworkReply::finished, p_manager,
          [reply, p_manager, complete = std::move(p_callback)] {
            reply->deleteLater();
            const auto mime = reply->header(QNetworkRequest::ContentTypeHeader)
                                  .toString()
                                  .section(QLatin1Char(';'), 0, 0)
                                  .trimmed();
            if (reply->error() != QNetworkReply::NoError ||
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 ||
                mime.compare(QStringLiteral("image/png"), Qt::CaseInsensitive) != 0 ||
                reply->bytesAvailable() > c_imageByteLimit) {
              complete({});
              return;
            }
            auto validated = QtConcurrent::run([data = reply->readAll()] {
              QByteArray raster, type;
              if (!data.startsWith(QByteArrayLiteral("\x89PNG\r\n\x1a\n")) ||
                  !ImageUtils::protectedImageData(data, raster, type) ||
                  type != QByteArrayLiteral("image/png"))
                return QByteArray();
              return raster;
            });
            deliver(p_manager, validated, complete);
          });
}
