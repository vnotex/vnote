#include <QtTest>

#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <zlib.h>

#include <controllers/themecontroller.h>
#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/servicelocator.h>
#include <core/services/configcoreservice.h>
#include <core/services/themepackageservice.h>
#include <gui/services/themeservice.h>

#include <vxcore/vxcore.h>

using namespace vnotex;

namespace {

void appendU16(QByteArray &p_buf, quint16 p_v) {
  p_buf.append(static_cast<char>(p_v & 0xFFu));
  p_buf.append(static_cast<char>((p_v >> 8) & 0xFFu));
}

void appendU32(QByteArray &p_buf, quint32 p_v) {
  p_buf.append(static_cast<char>(p_v & 0xFFu));
  p_buf.append(static_cast<char>((p_v >> 8) & 0xFFu));
  p_buf.append(static_cast<char>((p_v >> 16) & 0xFFu));
  p_buf.append(static_cast<char>((p_v >> 24) & 0xFFu));
}

QByteArray buildStoredZip(const QVector<QPair<QString, QByteArray>> &p_entries) {
  QByteArray zip;
  QByteArray centralDir;
  for (const auto &entry : p_entries) {
    const QByteArray nameUtf8 = entry.first.toUtf8();
    const QByteArray &data = entry.second;
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, reinterpret_cast<const Bytef *>(data.constData()),
                static_cast<uInt>(data.size()));
    const quint32 localOffset = static_cast<quint32>(zip.size());

    appendU32(zip, 0x04034b50u);
    appendU16(zip, 20);
    appendU16(zip, 0);
    appendU16(zip, 0);
    appendU16(zip, 0);
    appendU16(zip, 0);
    appendU32(zip, static_cast<quint32>(crc));
    appendU32(zip, static_cast<quint32>(data.size()));
    appendU32(zip, static_cast<quint32>(data.size()));
    appendU16(zip, static_cast<quint16>(nameUtf8.size()));
    appendU16(zip, 0);
    zip.append(nameUtf8);
    zip.append(data);

    appendU32(centralDir, 0x02014b50u);
    appendU16(centralDir, 0x031Eu);
    appendU16(centralDir, 20);
    appendU16(centralDir, 0);
    appendU16(centralDir, 0);
    appendU16(centralDir, 0);
    appendU16(centralDir, 0);
    appendU32(centralDir, static_cast<quint32>(crc));
    appendU32(centralDir, static_cast<quint32>(data.size()));
    appendU32(centralDir, static_cast<quint32>(data.size()));
    appendU16(centralDir, static_cast<quint16>(nameUtf8.size()));
    appendU16(centralDir, 0);
    appendU16(centralDir, 0);
    appendU16(centralDir, 0);
    appendU16(centralDir, 0);
    appendU32(centralDir, 0);
    appendU32(centralDir, localOffset);
    centralDir.append(nameUtf8);
  }
  const quint32 cdOffset = static_cast<quint32>(zip.size());
  zip.append(centralDir);
  appendU32(zip, 0x06054b50u);
  appendU16(zip, 0);
  appendU16(zip, 0);
  appendU16(zip, static_cast<quint16>(p_entries.size()));
  appendU16(zip, static_cast<quint16>(p_entries.size()));
  appendU32(zip, static_cast<quint32>(centralDir.size()));
  appendU32(zip, cdOffset);
  appendU16(zip, 0);
  return zip;
}

void writeFile(const QString &p_path, const QByteArray &p_data) {
  QDir().mkpath(QFileInfo(p_path).absolutePath());
  QFile f(p_path);
  QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(f.write(p_data), p_data.size());
  f.close();
}

QByteArray paletteJson(const QString &p_displayName) {
  return QStringLiteral(
             R"({"metadata":{"display_name":"%1"},"palette":{},"base":{"normal":{"bg":"#ffffff","fg":"#000000","border":"#cccccc"},"disabled":{"fg":"#888888"},"hover":{"bg":"#eeeeee"},"icon":{"fg":"#000000","disabled":{"fg":"#888888"}}},"widgets":{}})")
      .arg(p_displayName)
      .toUtf8();
}

class LocalThemeServer : public QObject {
  Q_OBJECT
public:
  QHash<QString, QByteArray> routes;
  QStringList requests;

  void setGitHubCommit(const QString &p_repo, const QString &p_commit, const QByteArray &p_zip) {
    routes.insert(QStringLiteral("/repos/%1/commits?per_page=1").arg(p_repo),
                  QStringLiteral(R"([{"sha":"%1"}])").arg(p_commit).toUtf8());
    routes.insert(QStringLiteral("/%1/archive/%2.zip").arg(p_repo, p_commit), p_zip);
  }

  bool start() {
    connect(&m_server, &QTcpServer::newConnection, this, [this]() {
      while (QTcpSocket *sock = m_server.nextPendingConnection()) {
        connect(sock, &QTcpSocket::readyRead, sock, [this, sock]() {
          const QByteArray req = sock->readAll();
          const int lineEnd = req.indexOf("\r\n");
          const QList<QByteArray> parts = (lineEnd >= 0 ? req.left(lineEnd) : req).split(' ');
          const QString path = parts.size() >= 2 ? QString::fromUtf8(parts[1]) : QString();
          requests.append(path);
          const bool found = routes.contains(path);
          const QByteArray body = found ? routes.value(path) : QByteArray("not found");
          QByteArray raw = found ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 404 Not Found\r\n";
          raw += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
          raw += "Connection: close\r\n\r\n";
          raw += body;
          sock->write(raw);
          sock->flush();
          sock->disconnectFromHost();
          sock->deleteLater();
        });
      }
    });
    return m_server.listen(QHostAddress::LocalHost, 0);
  }

  QUrl baseUrl() const {
    return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort()));
  }

private:
  QTcpServer m_server;
};

} // namespace

class TestThemeController : public QObject {
  Q_OBJECT

private slots:
  void testCoreConfigRemoteThemesRoundTrip() {
    CoreConfig cfg(nullptr, nullptr);
    CoreConfig::RemoteTheme a;
    a.m_source = QStringLiteral("GitHub");
    a.m_repo = QStringLiteral("alice/theme-a");
    a.m_themes = {QStringLiteral("theme-a")};
    cfg.upsertRemoteTheme(a);

    CoreConfig::RemoteTheme aUpdated;
    aUpdated.m_source = QStringLiteral("github");
    aUpdated.m_repo = QStringLiteral("ALICE/theme-a");
    aUpdated.m_themes = {QStringLiteral("theme-a"), QStringLiteral("theme-a2")};
    cfg.upsertRemoteTheme(aUpdated);

    QCOMPARE(cfg.getRemoteThemes().size(), 1);
    QCOMPARE(cfg.getRemoteThemes().first().m_source, QStringLiteral("github"));
    QCOMPARE(cfg.getRemoteThemes().first().m_themes.size(), 2);

    const QJsonObject json = cfg.toJson();
    CoreConfig restored(nullptr, nullptr);
    restored.fromJson(json);
    QCOMPARE(restored.getRemoteThemes().size(), 1);
    QCOMPARE(restored.getRemoteThemes().first().m_source, QStringLiteral("github"));
    QCOMPARE(restored.getRemoteThemes().first().m_repo, QStringLiteral("ALICE/theme-a"));
    QCOMPARE(restored.getRemoteThemes().first().m_themes,
             (QStringList{QStringLiteral("theme-a"), QStringLiteral("theme-a2")}));
  }

  void testEndToEndLocalRemoteUpdateAndOwnership() {
    // A shared vxcore test profile can have a current version stamp from a different
    // bundle, causing ConfigMgr2 to skip installing this fixture's themes.
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const auto root = QFile::encodeName(profile.path());
    QList<QPair<const char *, QByteArray>> previous;
    const auto restoreEnvironment = qScopeGuard([&previous]() {
      for (const auto &entry : previous) {
        if (entry.second.isNull()) {
          qunsetenv(entry.first);
        } else {
          qputenv(entry.first, entry.second);
        }
      }
    });
    for (const char *name : {"TMPDIR", "TMP", "TEMP"}) {
      previous.append({name, qgetenv(name)});
      QVERIFY(qputenv(name, root));
    }

    vxcore_set_test_mode(1);
    VxCoreContextHandle ctx = nullptr;
    QCOMPARE(vxcore_context_create("{}", &ctx), VXCORE_OK);
    auto cleanupCtx = qScopeGuard([&ctx]() { vxcore_context_destroy(ctx); });

    QTemporaryDir fixtureExtra;
    QVERIFY(fixtureExtra.isValid());
    writeFile(fixtureExtra.filePath("themes/aurora-light/palette.json"),
              paletteJson("Aurora Light"));
    QDir().mkpath(fixtureExtra.filePath("tasks"));
    QDir().mkpath(fixtureExtra.filePath("web"));
    QDir().mkpath(fixtureExtra.filePath("dicts"));
    QDir().mkpath(fixtureExtra.filePath("templates"));
    QDir().mkpath(fixtureExtra.filePath("docs"));

    ConfigCoreService configCore(ctx);
    ConfigMgr2 configMgr(&configCore);
    configMgr.setExtraDataSourceRootOverrideForTesting(fixtureExtra.path());
    configMgr.init();
    configMgr.initAfterQtAppStarted();
    configMgr.getCoreConfig().setRemoteThemes({});
    const QString themesDir = configCore.getDataPath(DataLocation::App) + QStringLiteral("/themes");
    const QString defaultPalettePath = themesDir + QStringLiteral("/aurora-light/palette.json");
    QVERIFY2(QFile::exists(defaultPalettePath), qPrintable(defaultPalettePath));

    QVERIFY(configMgr.isBundledThemeNamesKnown());
    QVERIFY(configMgr.getBundledThemeNames().contains(QStringLiteral("aurora-light")));

    ThemeService themeService(
        {QStringLiteral("aurora-light"), QString(), configCore.getDataPath(DataLocation::App)});
    ThemePackageService pkgService;

    LocalThemeServer server;
    QVERIFY(server.start());
    pkgService.testSetEndpointOverride(server.baseUrl());

    ServiceLocator services;
    services.registerService<ConfigMgr2>(&configMgr);
    services.registerService<ThemeService>(&themeService);
    services.registerService<ThemePackageService>(&pkgService);

    ThemeController controller(services);

    // 1. Add a local custom theme "local-custom".
    QTemporaryDir localSrc;
    QVERIFY(localSrc.isValid());
    writeFile(localSrc.filePath("local-custom/palette.json"), paletteJson("Local Custom v1"));
    {
      auto res = controller.addLocalTheme(localSrc.filePath("local-custom"));
      QCOMPARE(res.m_status, ThemeController::LocalAddResult::Status::Success);
      QCOMPARE(res.m_installedThemes, QStringList{QStringLiteral("local-custom")});
    }

    // Re-adding local-custom requires overwrite confirmation.
    writeFile(localSrc.filePath("local-custom/palette.json"), paletteJson("Local Custom v2"));
    {
      auto res = controller.addLocalTheme(localSrc.filePath("local-custom"));
      QCOMPARE(res.m_status, ThemeController::LocalAddResult::Status::NeedsOverwriteConfirmation);
      QCOMPARE(res.m_collidingThemes, QStringList{QStringLiteral("local-custom")});
      auto confirmed = controller.confirmLocalOverwrite(res.m_confirmationToken, true);
      QCOMPARE(confirmed.m_status, ThemeController::LocalAddResult::Status::Success);
    }

    // 2. Add a remote theme from GitHub ("alice/remote-one") and persist in CoreConfig.
    server.routes.insert(QStringLiteral("/alice/remote-one/archive/HEAD.zip"),
                         buildStoredZip({{QStringLiteral("remote-one-main/palette.json"),
                                          paletteJson("Remote 1")}}));
    {
      QSignalSpy spy(&controller, &ThemeController::addRemoteThemeFinished);
      QVERIFY(controller.startAddRemoteTheme(ThemePackageService::RemoteSource::GitHub,
                                             QStringLiteral("alice/remote-one")));
      QVERIFY(spy.wait(5000));
      QCOMPARE(configMgr.getCoreConfig().getRemoteThemes().size(), 1);
      QCOMPARE(configMgr.getCoreConfig().getRemoteThemes().first().m_repo,
               QStringLiteral("alice/remote-one"));
    }

    // 3. Another repo claiming "remote-one" is rejected on Add.
    server.routes.insert(QStringLiteral("/bob/pack/archive/HEAD.zip"),
                         buildStoredZip({{QStringLiteral("pack-main/remote-one/palette.json"),
                                          paletteJson("Hijack")}}));
    {
      QSignalSpy failSpy(&controller, &ThemeController::addRemoteThemeFailed);
      QVERIFY(controller.startAddRemoteTheme(ThemePackageService::RemoteSource::GitHub,
                                             QStringLiteral("bob/pack")));
      QVERIFY(failSpy.wait(5000));
      QVERIFY(failSpy.first().first().toString().contains(QStringLiteral("alice/remote-one")));
    }

    // 4. Delete "remote-one" locally to simulate synced config with missing theme,
    // then run Update — it should re-download and restore it without prompting.
    const QString remoteOneDir =
        configMgr.getConfigDataFolder(ConfigMgr2::Themes) + QStringLiteral("/remote-one");
    QVERIFY(QDir(remoteOneDir).removeRecursively());
    QVERIFY(!QDir(remoteOneDir).exists());
    {
      QSignalSpy updSpy(&controller, &ThemeController::updateRemoteThemesFinished);
      QSignalSpy promptSpy(&controller, &ThemeController::overwriteConfirmationRequested);
      QVERIFY(controller.startUpdateRemoteThemes());
      QVERIFY(updSpy.wait(5000));
      QCOMPARE(promptSpy.count(), 0);
      QVERIFY(QFile::exists(remoteOneDir + QStringLiteral("/palette.json")));
    }

    // 5. Now "alice/remote-one" turns into a pack that introduces "local-custom"
    // (an unrelated existing custom theme). Update MUST prompt before overwriting.
    server.routes.insert(
        QStringLiteral("/alice/remote-one/archive/HEAD.zip"),
        buildStoredZip({
            {QStringLiteral("remote-one-main/remote-one/palette.json"), paletteJson("Remote 1 v2")},
            {QStringLiteral("remote-one-main/local-custom/palette.json"),
             paletteJson("Overwritten By Pack")},
        }));
    {
      QSignalSpy updSpy(&controller, &ThemeController::updateRemoteThemesFinished);
      QSignalSpy promptSpy(&controller, &ThemeController::overwriteConfirmationRequested);
      QVERIFY(controller.startUpdateRemoteThemes());
      QVERIFY(promptSpy.wait(5000));
      QCOMPARE(promptSpy.count(), 1);
      const quint64 token = promptSpy.first().at(0).toULongLong();
      const QStringList colliding = promptSpy.first().at(2).toStringList();
      // Decline overwrite -> repo skipped, local-custom untouched.
      // confirmRemoteOverwrite finishes synchronously once staging is done.
      controller.confirmRemoteOverwrite(token, false);
      if (updSpy.isEmpty()) {
        QVERIFY(updSpy.wait(5000));
      }
      const auto summary = updSpy.first().at(0).value<ThemeController::UpdateSummary>();
      QCOMPARE(summary.m_skippedRepos, 1);
      QFile f(configMgr.getConfigDataFolder(ConfigMgr2::Themes) +
              QStringLiteral("/local-custom/palette.json"));
      QVERIFY(f.open(QIODevice::ReadOnly));
      QVERIFY(f.readAll().contains("Local Custom v2"));
    }

    // 6. Local Add overwriting "remote-one" revokes remote ownership:
    // a subsequent Update MUST prompt rather than silently overwriting the local version.
    server.routes.insert(QStringLiteral("/alice/remote-one/archive/HEAD.zip"),
                         buildStoredZip({{QStringLiteral("remote-one-main/palette.json"),
                                          paletteJson("Remote 1 v3")}}));
    writeFile(localSrc.filePath("remote-one/palette.json"), paletteJson("Local Replacement"));
    {
      auto res = controller.addLocalTheme(localSrc.filePath("remote-one"));
      QCOMPARE(res.m_status, ThemeController::LocalAddResult::Status::NeedsOverwriteConfirmation);
      auto confirmed = controller.confirmLocalOverwrite(res.m_confirmationToken, true);
      QCOMPARE(confirmed.m_status, ThemeController::LocalAddResult::Status::Success);
    }
    {
      QSignalSpy updSpy(&controller, &ThemeController::updateRemoteThemesFinished);
      QSignalSpy promptSpy(&controller, &ThemeController::overwriteConfirmationRequested);
      QVERIFY(controller.startUpdateRemoteThemes());
      QVERIFY(promptSpy.wait(5000));
      QCOMPARE(promptSpy.count(), 1);
      // Verify pending confirmation state is exposed for Settings close/reopen replay.
      QVERIFY(controller.hasPendingRemoteConfirmation());
      const auto info = controller.pendingRemoteConfirmation();
      QCOMPARE(info.m_repo, QStringLiteral("alice/remote-one"));
      QCOMPARE(info.m_collidingThemes, QStringList{QStringLiteral("remote-one")});
      controller.declinePendingRemoteConfirmations();
      if (updSpy.isEmpty()) {
        QVERIFY(updSpy.wait(5000));
      }
      QVERIFY(!controller.isBusy());
      QVERIFY(!controller.hasPendingRemoteConfirmation());
      QFile f(remoteOneDir + QStringLiteral("/palette.json"));
      QVERIFY(f.open(QIODevice::ReadOnly));
      QVERIFY(f.readAll().contains("Local Replacement"));
    }

    // 6b. Re-install remote-one so it is locally owned again, then run Update
    // with a second colliding theme ("local-custom"). While confirmation for
    // "local-custom" is pending, remove remote-one's provenance marker; accepting
    // the prompt MUST refuse to overwrite remote-one because its ownership was lost.
    server.routes.insert(QStringLiteral("/alice/remote-one/archive/HEAD.zip"),
                         buildStoredZip({{QStringLiteral("remote-one-main/palette.json"),
                                          paletteJson("Remote 1 v4")}}));
    {
      QSignalSpy promptSpy(&controller, &ThemeController::overwriteConfirmationRequested);
      QSignalSpy doneSpy(&controller, &ThemeController::addRemoteThemeFinished);
      QVERIFY(controller.startAddRemoteTheme(ThemePackageService::RemoteSource::GitHub,
                                             QStringLiteral("alice/remote-one")));
      QVERIFY(promptSpy.wait(5000));
      controller.confirmRemoteOverwrite(promptSpy.first().at(0).toULongLong(), true);
      if (doneSpy.isEmpty()) {
        QVERIFY(doneSpy.wait(5000));
      }
    }
    server.routes.insert(QStringLiteral("/alice/remote-one/archive/HEAD.zip"),
                         buildStoredZip({
                             {QStringLiteral("remote-one-main/remote-one/palette.json"),
                              paletteJson("Remote 1 Stale")},
                             {QStringLiteral("remote-one-main/local-custom/palette.json"),
                              paletteJson("Local Custom Stale")},
                         }));
    {
      QSignalSpy updSpy(&controller, &ThemeController::updateRemoteThemesFinished);
      QSignalSpy promptSpy(&controller, &ThemeController::overwriteConfirmationRequested);
      QVERIFY(controller.startUpdateRemoteThemes());
      QVERIFY(promptSpy.wait(5000));
      // Only local-custom was prompted; now delete remote-one's local origin marker.
      QCOMPARE(promptSpy.first().at(2).toStringList(), QStringList{QStringLiteral("local-custom")});
      QVERIFY(QFile::remove(remoteOneDir + QStringLiteral("/.vx_theme_origin.json")));
      controller.confirmRemoteOverwrite(promptSpy.first().at(0).toULongLong(), true);
      if (updSpy.isEmpty()) {
        QVERIFY(updSpy.wait(5000));
      }
      const auto summary = updSpy.first().at(0).value<ThemeController::UpdateSummary>();
      QCOMPARE(summary.m_updatedRepos, 0);
      QVERIFY(!summary.m_errors.isEmpty());
      // remote-one must remain intact (v4), not overwritten by "Remote 1 Stale".
      QFile f(remoteOneDir + QStringLiteral("/palette.json"));
      QVERIFY(f.open(QIODevice::ReadOnly));
      QVERIFY(f.readAll().contains("Remote 1 v4"));
    }

    // 7. Previewing a valid theme with no interface.qss returns empty string with loaded == true.
    {
      bool loaded = false;
      const QString qss =
          controller.buildPreviewStyleSheet(QStringLiteral("local-custom"), &loaded);
      QVERIFY(loaded);
      QVERIFY(qss.isEmpty());
    }

    // 8. Delete & Update scoping:
    // - Built-in "aurora-light" cannot be deleted and Update is disabled when no remote themes are
    //   missing.
    // - Installing a 2-theme remote pack ("carol/duo" -> duo-a, duo-b), replacing duo-b locally,
    //   switching active theme to duo-a, and deleting duo-a:
    //     * canUpdateTheme("duo-a") is true; canUpdateTheme("local-custom") is false when none
    //     missing.
    //     * planDeleteTheme("duo-a") only includes duo-a (preserves locally replaced duo-b) and
    //       marks carol/duo for CoreConfig removal.
    //     * deleteTheme(plan) switches active theme back to "aurora-light", removes duo-a and
    //       carol/duo from CoreConfig, and leaves duo-b intact.
    //     * Stale plan whose membership changed is rejected.
    QVERIFY(!controller.canDeleteTheme(QStringLiteral("aurora-light")));
    QVERIFY(controller.canDeleteTheme(QStringLiteral("local-custom")));

    // Clear alice/remote-one so hasMissingRemoteThemes() is deterministic.
    configMgr.getCoreConfig().setRemoteThemes({});
    QVERIFY(!controller.canUpdateTheme(QStringLiteral("aurora-light")));
    QVERIFY(!controller.canUpdateTheme(QStringLiteral("local-custom")));

    const QString firstCommit(40, QLatin1Char('a'));
    const QString nextCommit(40, QLatin1Char('b'));
    server.setGitHubCommit(
        QStringLiteral("carol/duo"), firstCommit,
        buildStoredZip({
            {QStringLiteral("duo-main/duo-a/palette.json"), paletteJson("Duo A")},
            {QStringLiteral("duo-main/duo-b/palette.json"), paletteJson("Duo B")},
        }));
    {
      QSignalSpy doneSpy(&controller, &ThemeController::addRemoteThemeFinished);
      QVERIFY(controller.startAddRemoteTheme(ThemePackageService::RemoteSource::GitHub,
                                             QStringLiteral("carol/duo")));
      QVERIFY(doneSpy.wait(5000));
    }
    QVERIFY(controller.isRemoteTheme(QStringLiteral("duo-a")));
    QVERIFY(controller.canUpdateTheme(QStringLiteral("duo-a")));
    QVERIFY(!controller.canUpdateTheme(QStringLiteral("aurora-light")));
    QVERIFY(!controller.canUpdateTheme(QStringLiteral("local-custom")));
    // A fresh controller must recognize the installed pack without retrieving the archive.
    {
      ThemeController reopened(services);
      QSignalSpy done(&reopened, &ThemeController::updateRemoteThemesFinished);
      QSignalSpy refreshed(&reopened, &ThemeController::themesListChanged);
      server.requests.clear();
      QVERIFY(reopened.startUpdateTheme(QStringLiteral("duo-a")));
      QVERIFY(done.wait(5000));
      const auto summary = done.first().first().value<ThemeController::UpdateSummary>();
      QCOMPARE(summary.m_upToDateRepos, 1);
      QCOMPARE(summary.m_updatedRepos, 0);
      QCOMPARE(summary.m_skippedRepos, 0);
      QVERIFY(summary.m_errors.isEmpty());
      QVERIFY(summary.m_installedThemes.isEmpty());
      QCOMPARE(refreshed.count(), 0);
      QCOMPARE(server.requests, QStringList{QStringLiteral("/repos/carol/duo/commits?per_page=1")});
    }

    // Restore missing or corrupt pack members even when every marker matches.
    for (bool removePalette : {true, false}) {
      const QString palette = themesDir + QStringLiteral("/duo-b/palette.json");
      if (removePalette) {
        QVERIFY(QFile::remove(palette));
      } else {
        writeFile(palette, QByteArray("{invalid json"));
      }
      QSignalSpy done(&controller, &ThemeController::updateRemoteThemesFinished);
      QVERIFY(controller.startUpdateTheme(QStringLiteral("duo-a")));
      QVERIFY(done.wait(5000));
      QCOMPARE(done.first().first().value<ThemeController::UpdateSummary>().m_updatedRepos, 1);
      QFile restored(palette);
      QVERIFY(restored.open(QIODevice::ReadOnly));
      QCOMPARE(restored.readAll(), paletteJson("Duo B"));
    }

    // Capture plan while both duo-a and duo-b are owned by carol/duo.
    const auto stalePlan = controller.planDeleteTheme(QStringLiteral("duo-a"));
    QVERIFY(stalePlan.m_ok);
    QCOMPARE(stalePlan.m_themesToDelete,
             (QStringList{QStringLiteral("duo-a"), QStringLiteral("duo-b")}));

    // Locally replace duo-b -> revokes remote ownership of duo-b.
    writeFile(localSrc.filePath("duo-b/palette.json"), paletteJson("Duo B Local"));
    {
      auto res = controller.addLocalTheme(localSrc.filePath("duo-b"));
      QCOMPARE(res.m_status, ThemeController::LocalAddResult::Status::NeedsOverwriteConfirmation);
      auto ok = controller.confirmLocalOverwrite(res.m_confirmationToken, true);
      QCOMPARE(ok.m_status, ThemeController::LocalAddResult::Status::Success);
    }
    // The remaining marker alone must not hide the collision with the local replacement.
    {
      QSignalSpy prompt(&controller, &ThemeController::overwriteConfirmationRequested);
      QSignalSpy done(&controller, &ThemeController::updateRemoteThemesFinished);
      QVERIFY(controller.startUpdateRemoteThemes());
      QVERIFY(prompt.wait(5000));
      QCOMPARE(prompt.first().at(2).toStringList(), QStringList{QStringLiteral("duo-b")});
      controller.confirmRemoteOverwrite(prompt.first().first().toULongLong(), false);
      QTRY_COMPARE(done.count(), 1);
      QCOMPARE(done.first().first().value<ThemeController::UpdateSummary>().m_skippedRepos, 1);
    }

    // Executing stalePlan must be rejected because membership changed.
    QVERIFY(!controller.deleteTheme(stalePlan).m_ok);

    // Fresh plan for duo-a includes only duo-a (preserving locally replaced duo-b).
    controller.applyTheme(QStringLiteral("duo-a"));
    QCOMPARE(controller.currentThemeName(), QStringLiteral("duo-a"));
    const auto freshPlan = controller.planDeleteTheme(QStringLiteral("duo-a"));
    QVERIFY(freshPlan.m_ok);
    QVERIFY(freshPlan.m_hasRemoteRepo);
    QCOMPARE(freshPlan.m_themesToDelete, QStringList{QStringLiteral("duo-a")});

    const auto delRes = controller.deleteTheme(freshPlan);
    QVERIFY2(delRes.m_ok, qPrintable(delRes.m_error));
    QVERIFY(delRes.m_switchedToDefault);
    QCOMPARE(controller.currentThemeName(), QStringLiteral("aurora-light"));
    QCOMPARE(configMgr.getCoreConfig().getTheme(), QStringLiteral("aurora-light"));
    QVERIFY(!QDir(themesDir + QStringLiteral("/duo-a")).exists());
    QVERIFY(QDir(themesDir + QStringLiteral("/duo-b")).exists());
    QVERIFY(configMgr.getCoreConfig().getRemoteThemes().isEmpty());

    // 9. Scoped Update via startUpdateTheme():
    // Configure two repos (repo-one installed, repo-two missing).
    // Selecting repo-one updates ONLY repo-one; selecting "aurora-light" syncs ONLY missing
    // repo-two.
    server.routes.insert(QStringLiteral("/u1/repo-one/archive/HEAD.zip"),
                         buildStoredZip({{QStringLiteral("repo-one-main/palette.json"),
                                          paletteJson("Repo One v1")}}));
    server.routes.insert(QStringLiteral("/u2/repo-two/archive/HEAD.zip"),
                         buildStoredZip({{QStringLiteral("repo-two-main/palette.json"),
                                          paletteJson("Repo Two v1")}}));
    {
      QSignalSpy doneSpy(&controller, &ThemeController::addRemoteThemeFinished);
      QVERIFY(controller.startAddRemoteTheme(ThemePackageService::RemoteSource::GitHub,
                                             QStringLiteral("u1/repo-one")));
      QVERIFY(doneSpy.wait(5000));
    }
    // Add repo-two to CoreConfig without installing it on disk (simulating synced missing theme).
    {
      CoreConfig::RemoteTheme missingEntry;
      missingEntry.m_source = QStringLiteral("github");
      missingEntry.m_repo = QStringLiteral("u2/repo-two");
      missingEntry.m_themes = {QStringLiteral("repo-two")};
      configMgr.getCoreConfig().upsertRemoteTheme(missingEntry);
    }
    QVERIFY(controller.hasMissingRemoteThemes());
    QVERIFY(controller.canUpdateTheme(QStringLiteral("aurora-light")));
    QVERIFY(controller.canUpdateTheme(QStringLiteral("repo-one")));

    // Selecting repo-one updates only repo-one (repo-two remains missing).
    // The legacy source/repo-only marker still establishes ownership, not freshness.
    server.setGitHubCommit(QStringLiteral("u1/repo-one"), firstCommit,
                           buildStoredZip({{QStringLiteral("repo-one-main/palette.json"),
                                            paletteJson("Repo One v2")}}));
    {
      QSignalSpy updSpy(&controller, &ThemeController::updateRemoteThemesFinished);
      QVERIFY(controller.startUpdateTheme(QStringLiteral("repo-one")));
      QVERIFY(updSpy.wait(5000));
      const auto summary = updSpy.first().at(0).value<ThemeController::UpdateSummary>();
      QCOMPARE(summary.m_totalRepos, 1);
      QCOMPARE(summary.m_updatedRepos, 1);
      QVERIFY(!QDir(themesDir + QStringLiteral("/repo-two")).exists());
    }

    // Selecting "aurora-light" syncs only missing repo-two.
    {
      QSignalSpy updSpy(&controller, &ThemeController::updateRemoteThemesFinished);
      QVERIFY(controller.startUpdateTheme(QStringLiteral("aurora-light")));
      QVERIFY(updSpy.wait(5000));
      const auto summary = updSpy.first().at(0).value<ThemeController::UpdateSummary>();
      QCOMPARE(summary.m_totalRepos, 1);
      QCOMPARE(summary.m_updatedRepos, 1);
      QVERIFY(QFile::exists(themesDir + QStringLiteral("/repo-two/palette.json")));
      QVERIFY(!controller.hasMissingRemoteThemes());
    }

    // Mixed update: skip the current repository and install the other one.
    server.setGitHubCommit(QStringLiteral("u2/repo-two"), firstCommit,
                           buildStoredZip({{QStringLiteral("repo-two-main/palette.json"),
                                            paletteJson("Repo Two v2")}}));
    {
      QSignalSpy done(&controller, &ThemeController::updateRemoteThemesFinished);
      QVERIFY(controller.startUpdateRemoteThemes());
      QVERIFY(done.wait(5000));
      const auto summary = done.first().first().value<ThemeController::UpdateSummary>();
      QCOMPARE(summary.m_totalRepos, 2);
      QCOMPARE(summary.m_upToDateRepos, 1);
      QCOMPARE(summary.m_updatedRepos, 1);
      QCOMPARE(summary.m_installedThemes, QStringList{QStringLiteral("repo-two")});
    }

    // A failed pinned download must not advance the marker; retry the same tip.
    server.setGitHubCommit(QStringLiteral("u1/repo-one"), nextCommit, QByteArray("invalid zip"));
    {
      QSignalSpy done(&controller, &ThemeController::updateRemoteThemesFinished);
      QVERIFY(controller.startUpdateTheme(QStringLiteral("repo-one")));
      QVERIFY(done.wait(5000));
      QVERIFY(!done.first().first().value<ThemeController::UpdateSummary>().m_errors.isEmpty());
    }
    server.setGitHubCommit(QStringLiteral("u1/repo-one"), nextCommit,
                           buildStoredZip({{QStringLiteral("repo-one-main/palette.json"),
                                            paletteJson("Repo One v3")}}));
    {
      QSignalSpy done(&controller, &ThemeController::updateRemoteThemesFinished);
      QVERIFY(controller.startUpdateTheme(QStringLiteral("repo-one")));
      QVERIFY(done.wait(5000));
      QCOMPARE(done.first().first().value<ThemeController::UpdateSummary>().m_updatedRepos, 1);
      QFile palette(themesDir + QStringLiteral("/repo-one/palette.json"));
      QVERIFY(palette.open(QIODevice::ReadOnly));
      QVERIFY(palette.readAll().contains("Repo One v3"));
    }

    QVERIFY(!controller.isRemoteTheme(QStringLiteral(" repo-one")));
    QVERIFY(!controller.canUpdateTheme(QStringLiteral(" repo-one")));
    // 10. Deleting active theme when aurora-light/palette.json is malformed must fail
    // without deleting the active custom theme.
    controller.applyTheme(QStringLiteral("repo-one"));
    QFile origDefault(defaultPalettePath);
    QVERIFY(origDefault.open(QIODevice::ReadOnly));
    const QByteArray savedDefaultBytes = origDefault.readAll();
    origDefault.close();
    writeFile(defaultPalettePath, QByteArray("{not valid json"));
    {
      const auto plan = controller.planDeleteTheme(QStringLiteral("repo-one"));
      QVERIFY(plan.m_ok);
      const auto failDel = controller.deleteTheme(plan);
      QVERIFY(!failDel.m_ok);
      QVERIFY(QDir(themesDir + QStringLiteral("/repo-one")).exists());
      QCOMPARE(controller.currentThemeName(), QStringLiteral("repo-one"));
    }
    writeFile(defaultPalettePath, savedDefaultBytes);
    controller.applyTheme(QStringLiteral("aurora-light"));
  }
};

QTEST_MAIN(TestThemeController)
#include "test_themecontroller.moc"
