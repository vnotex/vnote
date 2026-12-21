#ifndef RENDEREDDOCUMENTVIEWER_H
#define RENDEREDDOCUMENTVIEWER_H

#include "../navigationmode.h"
#include "../webviewer.h"

#include <QClipboard>
#include <QPointer>
#include <QUrl>

class QMenu;
class QNetworkAccessManager;

namespace vnotex {
class AsciiDocResourceController;
class EditorConfig;
class RenderedDocumentAdapter;
class ServiceLocator;
class WebEngineProfileService;
class WebViewJobSession;

class RenderedDocumentViewer : public WebViewer {
  Q_OBJECT
public:
  static RenderedDocumentViewer *createAsciiDoc(ServiceLocator &p_services,
                                                AsciiDocResourceController *p_resources,
                                                const QColor &p_background, qreal p_zoomFactor,
                                                QWidget *p_parent);
  ~RenderedDocumentViewer() override;
  RenderedDocumentAdapter *adapter() const { return m_adapter; }
  WebViewJobSession *jobSession() const { return m_jobSession; }
  void setReadMode(bool p_read);

  // A null string reports an unavailable or superseded DOM snapshot.
  void saveContent(const std::function<void(const QString &p_content)> &p_callback);

  // Asynchronous GUI-thread snapshot; superseded or unavailable requests deliver empty.
  void fetchNavigationTargets(NavigationTargetsCallback p_callback);

  // Revoke pending collections and activations without executing JavaScript.
  void invalidateNavigationTargets();
  void zoomIn();

  void zoomOut();

  void restoreZoom();

signals:
  void zoomFactorChanged(qreal p_factor);

  void editRequested();

  void exportRequested();

  // Validated raw href, never the browser-resolved absolute URL.
  void linkOpenRequested(const QString &p_link);

  void contextLinkOpenRequested(const QString &p_link);

  void contextMenuAboutToShow(QMenu *p_menu);

protected:
  void contextMenuEvent(QContextMenuEvent *p_event) Q_DECL_OVERRIDE;

  enum class Policy { Ordinary, Protected, StrictDocument };
  RenderedDocumentViewer(RenderedDocumentAdapter *p_adapter, ServiceLocator &p_services,
                         const QColor &p_background, qreal p_zoomFactor, QWidget *p_parent,
                         QWebEngineProfile *p_profile, Policy p_policy);
  virtual void addContextActions(QMenu *p_menu, QContextMenuEvent *p_event, bool p_onImage);
  void addStandardActions(QMenu *p_menu, bool p_edit, bool p_export);
  void copyImage();
  EditorConfig &getEditorConfig() const;

  quint64 m_navigationGeneration = 0;
  const Policy m_policy;
  ServiceLocator &m_services;

private:
  bool navigationReady() const;
  void bindPlantUml();
  void cancelPlantUml();
  void bindPreviewSession();
  void activateNavigationTarget(quint64 p_snapshot, int p_index);

  void handleCopyImageUrlAction();
  void removeHtmlFromImageData(QClipboard *p_clipboard, const QMimeData *p_mimeData);
  void crossCopySelection(int p_id, const QString &p_target);

  void hideUnusedActions();
  void handleClipboardChanged(QClipboard::Mode p_mode);

  void handleWebKeyPress(int p_key, bool p_ctrl, bool p_shift, bool p_meta);

  RenderedDocumentAdapter *m_adapter = nullptr;
  WebViewJobSession *m_jobSession = nullptr;
  QPointer<WebEngineProfileService> m_profiles;
  QPointer<QWebEngineProfile> m_documentProfile;
  QNetworkAccessManager *m_plantUmlManager = nullptr;
  bool m_copyImageUrlActionHooked = false;
  bool m_copyImageTriggered = false;
  bool m_readMode = false;
  quint64 m_copyRevision = 0;
};
} // namespace vnotex

#endif // RENDEREDDOCUMENTVIEWER_H
