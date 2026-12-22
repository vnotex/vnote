#include "notebookclient.h"

#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <memory>

#include "commandline.h"
#include "httpclient.h"
#include "operations.h"
#include "output.h"
#include <api/apiauth.h>
#include <api/apiprotocol.h>
#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/configcoreservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/nodetransferservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/searchcoreservice.h>
#include <core/services/searchservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <core/services/tagservice.h>
#include <core/storageownership.h>
#include <integrations/httpapi/apicredentialstore.h>
#include <integrations/httpapi/vnoteapibackend.h>
#include <integrations/owneripc/management.h>
#include <vxcore/notebook_json_keys.h>
#include <vxcore/vxcore.h>
#include <vxcore/vxcore_log.h>

using namespace vnotex;

namespace {
CliResult busy() {
  return {{}, 7, "storage_busy", "The profile or a notebook is in use or could not be locked."};
}

CliResult unavailable() {
  return {{}, 7, "profile_unavailable", "Could not open the VNote profile."};
}

class LocalClient final : public NotebookClient {
public:
  LocalClient(ServiceLocator &p_services, VNoteApiBackend &p_backend,
              const ApiPrincipal &p_principal, const ApiAuth *p_auth, const QByteArray &p_token)
      : m_services(p_services), m_backend(p_backend), m_principal(p_principal), m_auth(p_auth),
        m_token(p_token) {}

private:
  CliResult send(const QString &p_path, const QByteArray &p_body,
                 const Mutation *p_mutation) override {
    if (m_deadline.hasExpired()) {
      return apiFailure(503, "deadline_exceeded");
    }
    HttpRequest request;
    request.method =
        p_mutation ? p_mutation->method : QByteArray(p_body.isEmpty() ? "GET" : "POST");
    if (p_mutation && !p_mutation->version.isEmpty())
      request.headers.emplaceBack("If-Match", '"' + p_mutation->version.toLatin1() + '"');
    request.target = "/api/v1" + p_path.toLatin1();
    if (!p_body.isEmpty()) {
      request.body = p_body;
      request.headers.emplaceBack("Content-Type", "application/json");
    }
    apiprotocol::Route route;
    const bool management = p_path == QLatin1String("/owner");
    owneripc::ManagementRequest command;
    if (management) {
      if (m_auth)
        return apiFailure(403, "insufficient_scope");
      if (!owneripc::decodeManagement(p_body, command))
        return apiFailure(400, "invalid_request");
      route.mutation = command.mutates();
    } else {
      const auto error = apiprotocol::parseRoute(request, &route, false);
      if (error.status)
        return apiFailure(error.status, error.code);
    }
    if (route.mutation != bool(p_mutation) || route.local == apiprotocol::Route::Local::Operation ||
        (m_auth && route.command.kind == ApiCommandKind::TrashNote) ||
        route.command.view != ApiContentView::Saved) {
      return apiFailure(422, "unsupported_operation");
    }
    if (route.local == apiprotocol::Route::Local::Info) {
      auto info =
          apiprotocol::info(QUuid::createUuid().toString(QUuid::Id128), c_maxResponseBytes, false);
      QJsonArray capabilities{"savedContent", "search", "create", "append", "replace", "rename"};
      if (!m_auth)
        capabilities.append("trash");
      info.insert("capabilities", capabilities);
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
    const auto authorized =
        m_auth ? m_auth->authorizer(m_principal, route.command) : std::function<bool()>();
    context.authorized = [authorized, deadline = m_deadline, cancelled = context.cancelled] {
      return !cancelled->load() && !deadline.hasExpired() && (!authorized || authorized());
    };
    if (authorized && !authorized()) {
      return apiFailure(401, "invalid_token");
    }

    // Deadline cancellation is not rollback. Keep the owner event loop pumping until
    // an admitted mutation reports its actual commit/save facts, even after expiry.
    struct Pending {
      QEventLoop loop;
      std::optional<ApiResult> result;
    };
    const auto pending = std::make_shared<Pending>();
    QTimer timer;
    timer.setSingleShot(true);
    timer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&timer, &QTimer::timeout, &pending->loop, [&, cancelled = context.cancelled] {
      cancelled->store(true);
      if (!p_mutation)
        pending->loop.quit();
    });
    timer.start(int(remainingMs()));
    if (management) {
      pending->result = owneripc::manage({m_services, m_backend, context, true}, command);
    } else {
      m_backend.execute(std::move(route.command), context, [pending](ApiResult result) {
        pending->result = std::move(result);
        pending->loop.quit();
      });
    }
    if (!pending->result)
      pending->loop.exec();
    if (!pending->result)
      return p_mutation ? unknownOutcome() : apiFailure(503, "deadline_exceeded");
    auto &result = *pending->result;
    if (authorized && !authorized()) {
      if (result.committed || result.saved || result.data.value("recoveryRequired").toBool())
        return unknownOutcome();
      return apiFailure(401, "invalid_token");
    }
    if (p_mutation) {
      if (m_deadline.hasExpired() && !result.committed && !result.saved &&
          !result.data.value("recoveryRequired").toBool())
        result.error = {503, "deadline_exceeded", {}};
      QJsonObject operation{{"state", result.error.status ? "failed" : "succeeded"},
                            {"committed", result.committed},
                            {"saved", result.saved},
                            {"resource", result.data}};
      if (result.error.status)
        operation.insert("error",
                         QJsonObject{{"status", result.error.status}, {"code", result.error.code}});
      if (!m_token.isEmpty() &&
          QJsonDocument(operation).toJson(QJsonDocument::Compact).contains(m_token.sliced(33)))
        return unknownOutcome();
      return {operation};
    }
    if (m_deadline.hasExpired())
      return apiFailure(503, "deadline_exceeded");
    if (result.error.status)
      return apiFailure(result.error.status, result.error.code);
    const auto body = QJsonDocument(result.data).toJson(QJsonDocument::Compact);
    if (body.size() > c_maxResponseBytes) {
      return apiFailure(413, "response_too_large");
    }
    return decode(200, body, false, m_token);
  }

  ServiceLocator &m_services;
  VNoteApiBackend &m_backend;
  ApiPrincipal m_principal;
  const ApiAuth *m_auth;
  QByteArray m_token;
};
} // namespace

CliResult vnotex::runProfileCommand(CommandLine &p_options) {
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
  if (!ownership.acquireProfile(app, local)) {
    if (p_options.backend != CommandLine::Backend::Auto || !ownership.desktopOwnsProfile())
      return busy();
    // This decision precedes all requests. A disabled listener, denial, timeout or
    // lost response never causes us to probe the other transport or open storage.
    p_options.backend =
        p_options.restricted ? CommandLine::Backend::Http : CommandLine::Backend::Ipc;
    return p_options.restricted ? runHttpCommand(p_options, &ownership) : runIpcCommand(p_options);
  }
  p_options.backend = CommandLine::Backend::Local;
  if (p_options.live || p_options.action == CommandLine::Action::GetOperation)
    return {{}, 8, "unsupported_mode", "Live reads and operation lookup require the desktop."};
  if (!ownership.attach(context))
    return busy();

  const bool management =
      p_options.management() || p_options.action == CommandLine::Action::TrashNote;
  if (management && p_options.restricted)
    return {{}, 4, "permission_denied", "Offline management and recycling require owner access."};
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
    if (p_options.mutates() && (!principal.scopes.contains("notes:write") ||
                                !principal.scopes.contains("notes:offline-write")))
      return {
          {}, 4, "offline_write_denied", "The client token must explicitly grant offline writes."};
    for (const auto &id : principal.notebookIds) {
      grants.append(id.toUtf8());
    }
    for (const auto &id : std::as_const(grants)) {
      ids.append(id.constData());
    }
  }
  const auto status =
      management ? vxcore_context_finish_owner_startup(context, p_options.registration())
                 : vxcore_context_finish_headless_startup(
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
    principal.scopes = {"notes:read", "notes:write", "notes:trash"};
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
  // No desktop sync, task handlers or UI. Keep the shared reservations and
  // save queue, but vxcore journals raw sidecars with the offline rename.
  std::optional<HookManager> hooks;
  std::optional<NotebookIoGate> gate;
  std::optional<SyncWorkQueueManager> queues;
  std::optional<BufferService> buffers;
  std::optional<CommentService> comments;
  std::optional<TagService> tags;
  std::optional<NodeTransferService> transfers;
  if (p_options.mutates() || management) {
    services.registerService(&hooks.emplace());
    services.registerService(&gate.emplace());
    services.registerService(&queues.emplace());
    notebooks.setHookManager(&*hooks);
    notebooks.setNotebookIoGate(&*gate);
    services.registerService(&buffers.emplace(context, &*hooks, &*gate, AutoSavePolicy::None));
    buffers->setSyncWorkQueueManager(&*queues);
    services.registerService(&comments.emplace(&notebooks, &*gate, management ? &*hooks : nullptr));
    if (management) {
      services.registerService(&tags.emplace(context, &*hooks));
      services.registerService(
          &transfers.emplace(&notebooks, &*buffers, &*comments, &*queues, &*gate, &*hooks));
    }
  }
  VNoteApiBackend backend(services, nullptr,
                          auth ? VNoteApiBackend::Mode::Offline
                               : VNoteApiBackend::Mode::OfflineOwner);
  LocalClient client(services, backend, principal, auth.get(), token);
  auto result = client.execute(p_options);
  backend.stop();
  // Drain the native search worker before releasing the profile or publishing data.
  search.reset();
  if (auth && !result.exitCode) {
    if (!auth->isAuthorized(principal, ApiCommand{})) {
      return p_options.mutates() ? unknownOutcome() : apiFailure(401, "invalid_token");
    }
    if (p_options.action == CommandLine::Action::ReadNote &&
        result.data.value("text").toString().contains(QString::fromLatin1(token.sliced(33)))) {
      return invalidResponse();
    }
  }
  return result;
}
