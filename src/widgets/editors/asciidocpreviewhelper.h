#ifndef VNOTEX_ASCIIDOCPREVIEWHELPER_H
#define VNOTEX_ASCIIDOCPREVIEWHELPER_H

#include <QCache>
#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;

namespace vte {
class AsciiDocEditorConfig;
class VAsciiDocEditor;
} // namespace vte

namespace vnotex {
class AsciiDocResourceController;
class Buffer2;
class BufferService;
class ServiceLocator;
class WebViewJobSession;

// One editor binding. VTextEdit owns the widgets, their folding state and table editing;
// the host supplies passive pixels, never a replacement source document or layout.
class AsciiDocPreviewHelper final : public QObject {
  Q_OBJECT
public:
  AsciiDocPreviewHelper(ServiceLocator &p_services, const Buffer2 &p_buffer,
                        AsciiDocResourceController *p_resources, QObject *p_parent);
  ~AsciiDocPreviewHelper() override;

  void configure(vte::AsciiDocEditorConfig &p_config);
  void setEditor(vte::VAsciiDocEditor *p_editor);
  void setSession(WebViewJobSession *p_session);
  void invalidate();
  void setPlantUmlEnabled(bool p_enabled);

  // Reader and editor share this transport. The caller supplies a dedicated manager scoped
  // to the authorized document, and retires it on revocation. Errors return empty bytes.
  static QUrl plantUmlEndpoint(ServiceLocator &p_services);
  static void requestPlantUml(const QUrl &p_endpoint, const QString &p_body,
                              QNetworkAccessManager *p_manager,
                              std::function<void(const QByteArray &)> p_callback);

signals:
  // Connect directly to the binding's restricted viewer factory, including in Edit Only.
  void sessionRequested();

private:
  struct Request {
    enum Kind { Image, Diagram, InlineTex, BlockTex };
    Kind kind;
    QString language;
    QString source;
    qreal zoom = 1;
    qreal pixelRatio = 1;
    int width = 0;

    bool operator==(const Request &p_other) const {
      return kind == p_other.kind && language == p_other.language && source == p_other.source &&
             zoom == p_other.zoom && pixelRatio == p_other.pixelRatio && width == p_other.width;
    }
    friend size_t qHash(const Request &p_request, size_t p_seed = 0) noexcept {
      return qHashMulti(p_seed, int(p_request.kind), p_request.language, p_request.source,
                        p_request.zoom, p_request.pixelRatio, p_request.width);
    }
  };

  bool eventFilter(QObject *p_object, QEvent *p_event) override;
  bool checkBinding();
  QImage lookup(Request p_request);
  void dispatch();
  void submitWebJob(const Request &p_request);
  void accept(const Request &p_request, quint64 p_generation, const QImage &p_image);
  void scheduleRefresh();
  void refresh();

  ServiceLocator &m_services;
  const BufferService *m_buffers;
  const QString m_bufferId;
  const quint64 m_bufferEpoch;
  QPointer<AsciiDocResourceController> m_resources;
  QPointer<vte::VAsciiDocEditor> m_editor;
  QPointer<WebViewJobSession> m_session;
  bool m_sessionRequested = false;
  QNetworkAccessManager *m_plantUmlNetwork = nullptr;
  QUrl m_plantUmlEndpoint;
  QString m_scope;
  quint64 m_generation = 0;
  int m_revision = -1;
  QList<Request> m_queue;
  QSet<Request> m_requested;
  QHash<Request, QImage> m_arrived;
  QCache<Request, QImage> m_cache{64 * 1024 * 1024};
  QTimer m_refresh;
};
} // namespace vnotex

#endif // VNOTEX_ASCIIDOCPREVIEWHELPER_H
