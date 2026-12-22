#include "notebookclient.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QScopeGuard>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <memory>

#include "commandline.h"
#include "output.h"
#include <api/apiauth.h>
#include <api/apiprotocol.h>
#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <core/services/configcoreservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/searchcoreservice.h>
#include <core/services/searchservice.h>
#include <core/storageownership.h>
#include <integrations/httpapi/apicredentialstore.h>
#include <integrations/httpapi/vnoteapibackend.h>
#include <vxcore/notebook_json_keys.h>
#include <vxcore/vxcore.h>
#include <vxcore/vxcore_log.h>

using namespace vnotex;

namespace {
CliResult busy() {
  return {{}, 7, "storage_busy", "The profile or a notebook is in use or could not be locked."};
}

CliResult unavailable() {
  return {{}, 7, "profile_unavailable", "Could not open the VNote profile for saved reads."};
}

class LocalClient final : public NotebookClient {
public:
  LocalClient(VNoteApiBackend &p_backend, const ApiPrincipal &p_principal, const ApiAuth *p_auth,
              const QByteArray &p_token)
      : m_backend(p_backend), m_principal(p_principal), m_auth(p_auth), m_token(p_token) {}

private:
  CliResult send(const QString &p_path, const QByteArray &p_body,
                 const Mutation *p_mutation) override {
    if (p_mutation) {
      return apiFailure(422, "unsupported_operation");
    }
    if (m_deadline.hasExpired()) {
      return apiFailure(503, "deadline_exceeded");
    }
    HttpRequest request;
    request.method = p_body.isEmpty() ? "GET" : "POST";
    request.target = "/api/v1" + p_path.toLatin1();
    if (!p_body.isEmpty()) {
      request.body = p_body;
      request.headers.emplaceBack("Content-Type", "application/json");
    }
    apiprotocol::Route route;
    const auto error = apiprotocol::parseRoute(request, &route, false);
    if (error.status) {
      return apiFailure(error.status, error.code);
    }
    if (route.mutation || route.local == apiprotocol::Route::Local::Operation ||
        route.command.view != ApiContentView::Saved) {
      return apiFailure(422, "unsupported_operation");
    }
    if (route.local == apiprotocol::Route::Local::Info) {
      auto info =
          apiprotocol::info(QUuid::createUuid().toString(QUuid::Id128), c_maxResponseBytes, false);
      info.insert("capabilities", QJsonArray{"savedContent", "search"});
      return {info};
    }
    const auto &ids = m_principal.notebookIds;
    if ((!route.command.notebookId.isEmpty() && !ids.contains(route.command.notebookId)) ||
        !std::all_of(route.command.notebookIds.cbegin(), route.command.notebookIds.cend(),
                     [&](const QString &id) { return ids.contains(id); })) {
      return apiFailure(404, "not_found");
    }
    ApiRequestContext context;
    context.principal = m_principal;
    context.requestId = QUuid::createUuid().toString(QUuid::Id128);
    context.cancelled = std::make_shared<std::atomic_bool>(false);
    if (m_auth) {
      context.authorized = m_auth->authorizer(m_principal, route.command);
    } else {
      context.authorized = [cancelled = context.cancelled] { return !cancelled->load(); };
    }
    if (!context.authorized()) {
      return apiFailure(401, "invalid_token");
    }

    // VNoteApiBackend delivers on this thread. Keep the completion alive even if
    // a cancelled search finishes after the command deadline.
    struct Read {
      QEventLoop loop;
      std::optional<ApiResult> result;
    };
    const auto read = std::make_shared<Read>();
    QTimer timer;
    timer.setSingleShot(true);
    timer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&timer, &QTimer::timeout, &read->loop, &QEventLoop::quit);
    timer.start(int(remainingMs()));
    m_backend.execute(std::move(route.command), context, [read](ApiResult result) {
      read->result = std::move(result);
      read->loop.quit();
    });
    if (!read->result && !m_deadline.hasExpired()) {
      read->loop.exec();
    }
    if (!read->result || m_deadline.hasExpired()) {
      context.cancelled->store(true);
      return apiFailure(503, "deadline_exceeded");
    }
    if (m_auth && !context.authorized()) {
      return apiFailure(401, "invalid_token");
    }
    const auto &result = *read->result;
    if (result.error.status) {
      return apiFailure(result.error.status, result.error.code);
    }
    const auto body = QJsonDocument(result.data).toJson(QJsonDocument::Compact);
    if (body.size() > c_maxResponseBytes) {
      return apiFailure(413, "response_too_large");
    }
    return decode(200, body, false, m_token);
  }

  VNoteApiBackend &m_backend;
  ApiPrincipal m_principal;
  const ApiAuth *m_auth;
  QByteArray m_token;
};
} // namespace

CliResult vnotex::runLocalCommand(const CommandLine &p_options) {
  QElapsedTimer elapsed;
  elapsed.start();
  // The CLI owns its diagnostics. Native startup logs can contain notebook paths.
  vxcore_log_set_level(VXCORE_LOG_LEVEL_OFF);
  const auto previous =
      qInstallMessageHandler([](QtMsgType, const QMessageLogContext &, const QString &) {});
  const auto restore = qScopeGuard([previous] { qInstallMessageHandler(previous); });
  vxcore_set_app_info(ConfigMgr2::c_orgName.toUtf8().constData(),
                      ConfigMgr2::c_appName.toUtf8().constData());
  StorageOwnership ownership(StorageOwnership::Role::Local);
  VxCoreContextHandle context = nullptr;
  if (vxcore_context_begin_startup(&context) != VXCORE_OK) {
    return unavailable();
  }
  const auto destroy = qScopeGuard([&] { vxcore_context_destroy(context); });
  ConfigCoreService config(context);
  const auto app = config.getDataPath(DataLocation::App);
  const auto local = config.getDataPath(DataLocation::Local);
  if (!ownership.acquireProfile(app, local) || !ownership.attach(context)) {
    return busy();
  }

  ApiPrincipal principal;
  QByteArray token;
  std::unique_ptr<ApiCredentialStore> store;
  std::unique_ptr<ApiAuth> auth;
  QList<QByteArray> grants;
  QList<const char *> ids;
  if (p_options.restricted) {
    token = qgetenv("VNOTE_API_TOKEN");
    const auto directory = ApiCredentialStore::directoryForProfile(app, local);
    if (directory.isEmpty() || token.isEmpty()) {
      return apiFailure(401, "invalid_token");
    }
    store = std::make_unique<ApiCredentialStore>(directory, ApiCredentialStore::Mode::Offline);
    auth = std::make_unique<ApiAuth>(*store);
    QString error;
    if (!auth->load(&error)) {
      return apiFailure(401, "invalid_token");
    }
    const auto identity = auth->authenticate(token);
    if (!identity) {
      return apiFailure(401, "invalid_token");
    }
    principal = *identity;
    if (!principal.scopes.contains("notes:offline") || !principal.scopes.contains("notes:read")) {
      return {
          {}, 4, "offline_denied", "The client token must grant saved reads and offline access."};
    }
    for (const auto &id : principal.notebookIds) {
      grants.append(id.toUtf8());
    }
    for (const auto &id : std::as_const(grants)) {
      ids.append(id.constData());
    }
  }
  const auto status = vxcore_context_finish_headless_startup(
      context, p_options.restricted ? ids.constData() : nullptr, ids.size());
  if (status != VXCORE_OK) {
    return status == VXCORE_ERR_BUSY ? busy() : unavailable();
  }

  ServiceLocator services;
  NotebookCoreService notebooks(context);
  FileTypeCoreService types(context, QStringLiteral("en_US"));
  services.registerService(&config);
  services.registerService(&notebooks);
  services.registerService(&types);
  if (!auth) {
    principal.tokenId = QStringLiteral("local-owner");
    principal.scopes = {"notes:read"};
    for (const auto &entry : notebooks.listNotebooks()) {
      const auto id = entry.toObject().value(QLatin1String(vxcore::kJsonKeyId)).toString();
      if (isCliId(id)) {
        principal.notebookIds.insert(id);
      }
    }
  }
  SearchCoreService searchCore(context);
  std::unique_ptr<SearchService> search;
  if (p_options.action == CommandLine::Action::Search) {
    search = std::make_unique<SearchService>(&searchCore);
    services.registerService(search.get());
  }
  VNoteApiBackend backend(services);
  LocalClient client(backend, principal, auth.get(), token);
  auto result = client.execute(p_options, elapsed.elapsed());
  backend.stop();
  // Drain the native search worker before releasing the profile or publishing data.
  search.reset();
  if (auth && !result.exitCode) {
    if (!auth->isAuthorized(principal, ApiCommand{})) {
      return apiFailure(401, "invalid_token");
    }
    if (p_options.action == CommandLine::Action::ReadNote &&
        result.data.value("text").toString().contains(QString::fromLatin1(token.sliced(33)))) {
      return invalidResponse();
    }
  }
  return result;
}
