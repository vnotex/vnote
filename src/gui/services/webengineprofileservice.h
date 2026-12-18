#ifndef WEBENGINEPROFILESERVICE_H
#define WEBENGINEPROFILESERVICE_H

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QtGlobal>

#include <functional>
#include <memory>

#include "core/noncopyable.h"

class QWebEngineProfile;

namespace vnotex {

class Buffer2;
class ConfigMgr2;
class HtmlTemplateService;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
class VxPdfSchemeHandler;
#endif

// Owns a named (non off-the-record) QtWebEngine profile with a disk HTTP cache, so that
// remote resources (mainly images) survive tab close and application restart.
//
// It also owns the `vxpdf://` scheme handler (Qt >= 6.9 only), because a URL scheme
// handler is installed per profile and must outlive every page using it.
//
// Lifetime: the profile must outlive every QWebEnginePage created with it. Declare this
// service before the main window so that destruction order tears the window down first.
class WebEngineProfileService : public QObject, private Noncopyable {
  Q_OBJECT

public:
  // @p_configMgr and @p_templateService may be null (tests): the vxpdf handler is
  // then not installed and the PDF viewer simply has nothing to load.
  WebEngineProfileService(const QString &p_cacheRoot, ConfigMgr2 *p_configMgr,
                          HtmlTemplateService *p_templateService, QObject *p_parent = nullptr);

  ~WebEngineProfileService() override;

  struct DocumentPage {
    QWebEngineProfile *profile = nullptr;
    QString token;
    QString nonce;
    QUrl url;
    // GUI-thread-only, weakly bound to this profile and its original authorization.
    // Encrypted profiles additionally acquire a current lease for each check.
    std::function<bool()> isAuthorized;
  };
  struct ProtectedPage : DocumentPage {};

  // Register before QApplication.
  static void registerProtectedScheme();
  // Default owner is this service. Revoke first, destroy every page, then
  // destroy the profile. Each profile accepts one document generation only.
  ProtectedPage createProtectedProfile(const Buffer2 &p_buffer, QObject *p_parent = nullptr);
  bool setProtectedDocument(QWebEngineProfile *p_profile, const QString &p_html,
                            const QHash<QString, QByteArray> &p_resources);
  void revokeProtectedProfile(QWebEngineProfile *p_profile);

  // Ordinary documents have a separate binding and no buffer, lease or /files/ route.
  // As above: publish one shell, revoke, delete all pages, then delete the profile.
  DocumentPage createDocumentProfile(QObject *p_parent = nullptr);
  bool setDocumentShell(QWebEngineProfile *p_profile, const QString &p_html,
                        const QHash<QString, QByteArray> &p_resources);
  void revokeDocumentProfile(QWebEngineProfile *p_profile);

  QWebEngineProfile *profile() const;

  // Registers @p_absPath with the vxpdf handler and returns the token to embed in a
  // `vxpdf://pdf/document/<token>` URL. Empty when the handler is unavailable.
  QString registerPdfDocument(const QString &p_absPath);

  // Register an owned memory body without a document file.
  QString registerPdfDocument(QByteArray p_content);

  void unregisterPdfDocument(const QString &p_token);

  bool hasPdfDocument(const QString &p_token) const;

  // Path derivation helpers (free of Qt WebEngine, testable).
  static QString webCachePath(const QString &p_root);

  static QString webStoragePath(const QString &p_root);

signals:
  // State is already closed when observers retire their asynchronous work.
  void protectedProfileRevoked(QWebEngineProfile *p_profile);
  void documentProfileRevoked(QWebEngineProfile *p_profile);

private:
  void createRestrictedProfile(DocumentPage &p_page, const Buffer2 *p_protectedBuffer,
                               QObject *p_parent, quint64 p_generation = 0);
  struct ProtectedProfiles;
  std::unique_ptr<ProtectedProfiles> m_protectedProfiles;

  QWebEngineProfile *m_profile = nullptr;

#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
  VxPdfSchemeHandler *m_pdfSchemeHandler = nullptr;
#endif
};

} // namespace vnotex

#endif // WEBENGINEPROFILESERVICE_H
