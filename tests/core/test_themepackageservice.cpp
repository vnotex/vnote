#include <QtTest>

#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <zlib.h>

#include <core/services/themepackageservice.h>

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

struct ZipEntrySpec {
  QString path;
  QByteArray data;
  quint16 method = 0; // 0 = stored, 8 = deflate
  quint32 extAttr = 0;
  quint16 versionMadeBy = 0x031Eu; // Unix
  bool corruptCrc = false;
};

QByteArray deflateRaw(const QByteArray &p_in) {
  z_stream strm;
  std::memset(&strm, 0, sizeof(strm));
  const int initRet =
      deflateInit2(&strm, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
  if (initRet != Z_OK) {
    qFatal("deflateInit2 failed: %d", initRet);
  }
  QByteArray out(static_cast<qsizetype>(deflateBound(&strm, static_cast<uLong>(p_in.size()))),
                 '\0');
  strm.next_in = const_cast<Bytef *>(reinterpret_cast<const Bytef *>(p_in.constData()));
  strm.avail_in = static_cast<uInt>(p_in.size());
  strm.next_out = reinterpret_cast<Bytef *>(out.data());
  strm.avail_out = static_cast<uInt>(out.size());
  const int ret = deflate(&strm, Z_FINISH);
  if (ret != Z_STREAM_END) {
    deflateEnd(&strm);
    qFatal("deflate failed: %d", ret);
  }
  out.resize(static_cast<qsizetype>(strm.total_out));
  deflateEnd(&strm);
  return out;
}

QByteArray buildZip(const QVector<ZipEntrySpec> &p_entries) {
  QByteArray zip;
  QByteArray centralDir;

  for (const auto &entry : p_entries) {
    const QByteArray nameUtf8 = entry.path.toUtf8();
    const QByteArray payload = entry.method == 8 ? deflateRaw(entry.data) : entry.data;
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, reinterpret_cast<const Bytef *>(entry.data.constData()),
                static_cast<uInt>(entry.data.size()));
    if (entry.corruptCrc) {
      crc ^= 0xDEADBEEFu;
    }

    const quint32 localOffset = static_cast<quint32>(zip.size());

    // Local file header
    appendU32(zip, 0x04034b50u);
    appendU16(zip, 20);
    appendU16(zip, 0);
    appendU16(zip, entry.method);
    appendU16(zip, 0);
    appendU16(zip, 0);
    appendU32(zip, static_cast<quint32>(crc));
    appendU32(zip, static_cast<quint32>(payload.size()));
    appendU32(zip, static_cast<quint32>(entry.data.size()));
    appendU16(zip, static_cast<quint16>(nameUtf8.size()));
    appendU16(zip, 0);
    zip.append(nameUtf8);
    zip.append(payload);

    // Central directory entry
    appendU32(centralDir, 0x02014b50u);
    appendU16(centralDir, entry.versionMadeBy);
    appendU16(centralDir, 20);
    appendU16(centralDir, 0);
    appendU16(centralDir, entry.method);
    appendU16(centralDir, 0);
    appendU16(centralDir, 0);
    appendU32(centralDir, static_cast<quint32>(crc));
    appendU32(centralDir, static_cast<quint32>(payload.size()));
    appendU32(centralDir, static_cast<quint32>(entry.data.size()));
    appendU16(centralDir, static_cast<quint16>(nameUtf8.size()));
    appendU16(centralDir, 0);
    appendU16(centralDir, 0);
    appendU16(centralDir, 0);
    appendU16(centralDir, 0);
    appendU32(centralDir, entry.extAttr);
    appendU32(centralDir, localOffset);
    centralDir.append(nameUtf8);
  }

  const quint32 cdOffset = static_cast<quint32>(zip.size());
  zip.append(centralDir);

  // EOCD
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

QByteArray minimalPaletteJson(const QString &p_displayName) {
  return QStringLiteral(R"({"metadata":{"display_name":"%1"},"palette":{},"base":{},"widgets":{}})")
      .arg(p_displayName)
      .toUtf8();
}

class MiniHttpServer : public QObject {
  Q_OBJECT
public:
  struct Response {
    int status = 200;
    QByteArray body;
    QByteArray contentType = "application/octet-stream";
    QByteArray location;
  };

  QHash<QString, Response> routes;

  bool start() {
    connect(&m_server, &QTcpServer::newConnection, this, &MiniHttpServer::onNewConnection);
    return m_server.listen(QHostAddress::LocalHost, 0);
  }

  QUrl baseUrl() const {
    return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort()));
  }

private slots:
  void onNewConnection() {
    while (QTcpSocket *sock = m_server.nextPendingConnection()) {
      connect(sock, &QTcpSocket::readyRead, sock, [this, sock]() {
        const QByteArray req = sock->readAll();
        const int lineEnd = req.indexOf("\r\n");
        const QByteArray firstLine = lineEnd >= 0 ? req.left(lineEnd) : req;
        const QList<QByteArray> parts = firstLine.split(' ');
        const QString path = parts.size() >= 2 ? QString::fromUtf8(parts[1]) : QString();

        Response resp = routes.value(path, Response{404, "not found", "text/plain", {}});
        QByteArray raw = "HTTP/1.1 " + QByteArray::number(resp.status) + " OK\r\n";
        raw += "Content-Type: " + resp.contentType + "\r\n";
        raw += "Content-Length: " + QByteArray::number(resp.body.size()) + "\r\n";
        if (!resp.location.isEmpty()) {
          raw += "Location: " + resp.location + "\r\n";
        }
        raw += "Connection: close\r\n\r\n";
        raw += resp.body;
        sock->write(raw);
        sock->flush();
        sock->disconnectFromHost();
        sock->deleteLater();
      });
    }
  }

private:
  QTcpServer m_server;
};

} // namespace

class TestThemePackageService : public QObject {
  Q_OBJECT

private slots:
  void testParseRepoSpec() {
    QString owner, repo, normalized;
    QVERIFY(ThemePackageService::parseRepoSpec("  uRick/vnote-idea-theme ", &owner, &repo,
                                               &normalized));
    QCOMPARE(owner, QStringLiteral("uRick"));
    QCOMPARE(repo, QStringLiteral("vnote-idea-theme"));
    QCOMPARE(normalized, QStringLiteral("uRick/vnote-idea-theme"));

    QVERIFY(!ThemePackageService::parseRepoSpec("", &owner, &repo));
    QVERIFY(!ThemePackageService::parseRepoSpec("onlyrepo", &owner, &repo));
    QVERIFY(!ThemePackageService::parseRepoSpec("a/b/c", &owner, &repo));
    QVERIFY(!ThemePackageService::parseRepoSpec("../evil", &owner, &repo));
    QVERIFY(!ThemePackageService::parseRepoSpec("user/..", &owner, &repo));
    QVERIFY(!ThemePackageService::parseRepoSpec("https://github.com/u/r", &owner, &repo));
    QVERIFY(!ThemePackageService::parseRepoSpec("user/repo with space", &owner, &repo));
  }

  void testExtractZipStoredAndDeflate() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QByteArray zip = buildZip({
        {QStringLiteral("repo-main/palette.json"), minimalPaletteJson("Demo"), 8},
        {QStringLiteral("repo-main/web.css"), QByteArray("body { color: red; }"), 0},
        {QStringLiteral("repo-main/.git/HEAD"), QByteArray("ref: refs/heads/main"), 0},
    });

    QString err;
    QVERIFY2(ThemePackageService::extractZipArchive(zip, tmp.path(), &err), qPrintable(err));
    QVERIFY(QFile::exists(tmp.filePath("repo-main/palette.json")));
    QVERIFY(QFile::exists(tmp.filePath("repo-main/web.css")));
    QVERIFY(!QFile::exists(tmp.filePath("repo-main/.git/HEAD")));
  }

  void testExtractZipRejectsHazards() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QString err;

    // Zip-slip
    const QByteArray slipZip = buildZip({{QStringLiteral("../escape.txt"), QByteArray("bad"), 0}});
    QVERIFY(!ThemePackageService::extractZipArchive(slipZip, tmp.path(), &err));

    // Absolute path
    const QByteArray absZip = buildZip({{QStringLiteral("/etc/passwd"), QByteArray("bad"), 0}});
    QVERIFY(!ThemePackageService::extractZipArchive(absZip, tmp.path(), &err));

    // Symlink external attr
    const QByteArray symZip = buildZip(
        {{QStringLiteral("repo-main/link"), QByteArray("/tmp"), 0, (0120777u << 16), 0x031Eu}});
    QVERIFY(!ThemePackageService::extractZipArchive(symZip, tmp.path(), &err));

    // CRC-32 mismatch
    const QByteArray badCrcZip = buildZip(
        {{QStringLiteral("repo-main/palette.json"), minimalPaletteJson("X"), 8, 0, 0x031Eu, true}});
    QVERIFY(!ThemePackageService::extractZipArchive(badCrcZip, tmp.path(), &err));

    // Duplicate case-insensitive destination
    const QByteArray dupZip = buildZip({
        {QStringLiteral("repo-main/File.txt"), QByteArray("a"), 0},
        {QStringLiteral("repo-main/file.txt"), QByteArray("b"), 0},
    });
    QVERIFY(!ThemePackageService::extractZipArchive(dupZip, tmp.path(), &err));
  }

  void testLocalSingleAndMultiPackAndProtection() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString themesRoot = tmp.filePath("themes");
    QDir().mkpath(themesRoot);

    const QSet<QString> bundled{QStringLiteral("pure"), QStringLiteral("vue-light")};
    ThemePackageService svc;

    // Fail-closed when bundled theme list is unknown.
    const QString singleSrc = tmp.filePath("src/my-dark");
    writeFile(singleSrc + "/palette.json", minimalPaletteJson("My Dark"));
    writeFile(singleSrc + "/.git/config", QByteArray("[core]"));
    {
      auto res = svc.stageLocalTheme(singleSrc, themesRoot, bundled, false);
      QVERIFY(!res.m_ok);
    }

    // Single theme install + .git stripped.
    {
      auto stage = svc.stageLocalTheme(singleSrc, themesRoot, bundled, true);
      QVERIFY2(stage.m_ok, qPrintable(stage.m_error));
      QCOMPARE(stage.m_batch->themeNames(), QStringList{QStringLiteral("my-dark")});
      QVERIFY(stage.m_batch->m_existingCustomThemes.isEmpty());

      auto commit = svc.commitStagedBatch(stage.m_batch, bundled, true, false);
      QVERIFY2(commit.m_ok, qPrintable(commit.m_error));
      QVERIFY(QFile::exists(themesRoot + "/my-dark/palette.json"));
      QVERIFY(!QFile::exists(themesRoot + "/my-dark/.git/config"));
    }

    // Bundled theme collision rejected.
    const QString bundledSrc = tmp.filePath("src/pure");
    writeFile(bundledSrc + "/palette.json", minimalPaletteJson("Fake Pure"));
    {
      auto stage = svc.stageLocalTheme(bundledSrc, themesRoot, bundled, true);
      QVERIFY(!stage.m_ok);
      QVERIFY(stage.m_error.contains(QStringLiteral("pure")));
    }

    // Overlapping parent source (contains themesRoot) rejected.
    {
      auto stage = svc.stageLocalTheme(tmp.path(), themesRoot, bundled, true);
      QVERIFY(!stage.m_ok);
    }

    // 1-level multi-theme pack install + custom collision detection & overwrite.
    const QString packSrc = tmp.filePath("src/pack");
    writeFile(packSrc + "/my-dark/palette.json", minimalPaletteJson("My Dark v2"));
    writeFile(packSrc + "/my-light/palette.json", minimalPaletteJson("My Light"));
    {
      auto stage = svc.stageLocalTheme(packSrc, themesRoot, bundled, true);
      QVERIFY2(stage.m_ok, qPrintable(stage.m_error));
      QCOMPARE(stage.m_batch->themeNames(),
               (QStringList{QStringLiteral("my-dark"), QStringLiteral("my-light")}));
      QCOMPARE(stage.m_batch->m_existingCustomThemes, QStringList{QStringLiteral("my-dark")});

      // Commit without overwrite fails cleanly.
      auto refused = svc.commitStagedBatch(stage.m_batch, bundled, true, false);
      QVERIFY(!refused.m_ok);

      // Commit with overwrite succeeds and replaces my-dark.
      auto commit = svc.commitStagedBatch(stage.m_batch, bundled, true, true);
      QVERIFY2(commit.m_ok, qPrintable(commit.m_error));
      QFile f(themesRoot + "/my-dark/palette.json");
      QVERIFY(f.open(QIODevice::ReadOnly));
      QVERIFY(f.readAll().contains("My Dark v2"));
      QVERIFY(QFile::exists(themesRoot + "/my-light/palette.json"));
    }
  }

  void testRemoteGitHubAndGiteeFlow() {
    MiniHttpServer server;
    QVERIFY(server.start());

    const QByteArray ghZip = buildZip({
        {QStringLiteral("cool-theme-main/palette.json"), minimalPaletteJson("Cool Theme"), 8},
        {QStringLiteral("cool-theme-main/web.css"), QByteArray("body{}"), 8},
    });
    // Malformed metadata must not become a URL ref or an installed revision.
    server.routes.insert(QStringLiteral("/repos/alice/cool-theme/commits?per_page=1"),
                         {200, QByteArray(R"([{"sha":"bad/ref"}])"), "application/json"});
    server.routes.insert(QStringLiteral("/alice/cool-theme/archive/HEAD.zip"),
                         {302, {}, "text/plain", "/codeload/cool-theme.zip"});
    server.routes.insert(QStringLiteral("/codeload/cool-theme.zip"), {200, ghZip});

    const QByteArray giteeZip = buildZip({
        {QStringLiteral("pack-master/theme-a/palette.json"), minimalPaletteJson("Theme A"), 8},
        {QStringLiteral("pack-master/theme-b/palette.json"), minimalPaletteJson("Theme B"), 8},
    });
    server.routes.insert(QStringLiteral("/api/v5/repos/bob/pack"),
                         {200, QByteArray(R"({"default_branch":"master"})"), "application/json"});
    server.routes.insert(QStringLiteral("/bob/pack/repository/archive/master.zip"),
                         {200, giteeZip});

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString themesRoot = tmp.filePath("themes");
    QDir().mkpath(themesRoot);
    const QSet<QString> bundled{QStringLiteral("pure")};

    ThemePackageService svc;
    svc.testSetEndpointOverride(server.baseUrl());

    // GitHub single-theme repo with redirect
    {
      QSignalSpy spy(&svc, &ThemePackageService::remoteThemeStaged);
      const quint64 opId =
          svc.startStageRemoteTheme(ThemePackageService::RemoteSource::GitHub,
                                    QStringLiteral("alice/cool-theme"), themesRoot, bundled, true);
      QVERIFY(opId > 0);
      QVERIFY(spy.wait(5000));
      QCOMPARE(spy.count(), 1);
      const auto res = spy.first().at(1).value<ThemePackageService::StageResult>();
      QVERIFY2(res.m_ok, qPrintable(res.m_error));
      QVERIFY(res.m_batch->m_commit.isEmpty());
      QCOMPARE(res.m_batch->themeNames(), QStringList{QStringLiteral("cool-theme")});
      auto commit = svc.commitStagedBatch(res.m_batch, bundled, true, false);
      QVERIFY2(commit.m_ok, qPrintable(commit.m_error));
      QVERIFY(QFile::exists(themesRoot + "/cool-theme/palette.json"));
    }

    // Gitee multi-theme pack repo
    {
      QSignalSpy spy(&svc, &ThemePackageService::remoteThemeStaged);
      const quint64 opId =
          svc.startStageRemoteTheme(ThemePackageService::RemoteSource::Gitee,
                                    QStringLiteral("bob/pack"), themesRoot, bundled, true);
      QVERIFY(opId > 0);
      QVERIFY(spy.wait(5000));
      const auto res = spy.first().at(1).value<ThemePackageService::StageResult>();
      QVERIFY2(res.m_ok, qPrintable(res.m_error));
      QCOMPARE(res.m_batch->themeNames(),
               (QStringList{QStringLiteral("theme-a"), QStringLiteral("theme-b")}));
      auto commit = svc.commitStagedBatch(res.m_batch, bundled, true, false);
      QVERIFY2(commit.m_ok, qPrintable(commit.m_error));
      QVERIFY(QFile::exists(themesRoot + "/theme-a/palette.json"));
      QVERIFY(QFile::exists(themesRoot + "/theme-b/palette.json"));
    }

    // Gitee login-HTML archive response falls back to git/trees API + raw files
    server.routes.insert(QStringLiteral("/api/v5/repos/kwonder/vnote-theme-cerulean-glaze"),
                         {200, QByteArray(R"({"default_branch":"main"})"), "application/json"});
    const QString sha(40, QLatin1Char('a'));
    server.routes.insert(
        QStringLiteral(
            "/api/v5/repos/kwonder/vnote-theme-cerulean-glaze/commits?per_page=1&sha=main"),
        {200, QStringLiteral(R"([{"sha":"%1"}])").arg(sha).toUtf8(), "application/json"});
    server.routes.insert(
        QStringLiteral("/kwonder/vnote-theme-cerulean-glaze/repository/archive/%1.zip").arg(sha),
        {200, QByteArray("<!DOCTYPE html><html><body>Please login</body></html>"), "text/html"});
    server.routes.insert(
        QStringLiteral("/api/v5/repos/kwonder/vnote-theme-cerulean-glaze/git/trees/%1?recursive=1")
            .arg(sha),
        {200,
         QByteArray(R"({"tree":[)"
                    R"({"path":"README.md","type":"blob"},)"
                    R"({"path":"cerulean-glaze","type":"tree"},)"
                    R"({"path":"cerulean-glaze/palette.json","type":"blob"},)"
                    R"({"path":"cerulean-glaze/web.css","type":"blob"},)"
                    R"({"path":"screenshots/preview.png","type":"blob"}]})"),
         "application/json"});
    server.routes.insert(
        QStringLiteral("/kwonder/vnote-theme-cerulean-glaze/raw/%1/cerulean-glaze/palette.json")
            .arg(sha),
        {302, {}, "text/html", "/raw-cdn/palette.json"});
    server.routes.insert(QStringLiteral("/raw-cdn/palette.json"),
                         {200, minimalPaletteJson("Cerulean Glaze"), "application/json"});
    server.routes.insert(
        QStringLiteral("/kwonder/vnote-theme-cerulean-glaze/raw/%1/cerulean-glaze/web.css")
            .arg(sha),
        {200, QByteArray("body { color: #0077aa; }"), "text/css"});
    {
      QSignalSpy spy(&svc, &ThemePackageService::remoteThemeStaged);
      const quint64 opId = svc.startStageRemoteTheme(
          ThemePackageService::RemoteSource::Gitee,
          QStringLiteral("kwonder/vnote-theme-cerulean-glaze"), themesRoot, bundled, true);
      QVERIFY(opId > 0);
      QVERIFY(spy.wait(5000));
      const auto res = spy.first().at(1).value<ThemePackageService::StageResult>();
      QVERIFY2(res.m_ok, qPrintable(res.m_error));
      QCOMPARE(res.m_batch->m_commit, sha);
      QCOMPARE(res.m_batch->themeNames(), QStringList{QStringLiteral("cerulean-glaze")});
      auto commit = svc.commitStagedBatch(res.m_batch, bundled, true, false);
      QVERIFY2(commit.m_ok, qPrintable(commit.m_error));
      QVERIFY(QFile::exists(themesRoot + "/cerulean-glaze/palette.json"));
      QVERIFY(QFile::exists(themesRoot + "/cerulean-glaze/web.css"));
      // Unrelated screenshots must not be downloaded into the theme folder.
      QVERIFY(!QFile::exists(themesRoot + "/screenshots/preview.png"));
    }

    // Gitee HTTP error on archive must NOT trigger tree fallback.
    server.routes.insert(QStringLiteral("/api/v5/repos/err/repo"),
                         {200, QByteArray(R"({"default_branch":"main"})"), "application/json"});
    server.routes.insert(QStringLiteral("/err/repo/repository/archive/main.zip"),
                         {500, QByteArray("server error"), "text/plain"});
    server.routes.insert(QStringLiteral("/api/v5/repos/err/repo/git/trees/main?recursive=1"),
                         {200, QByteArray(R"({"tree":[{"path":"palette.json","type":"blob"}]})"),
                          "application/json"});
    server.routes.insert(QStringLiteral("/err/repo/raw/main/palette.json"),
                         {200, minimalPaletteJson("Should Not Fallback"), "application/json"});
    {
      QSignalSpy spy(&svc, &ThemePackageService::remoteThemeStaged);
      const quint64 opId =
          svc.startStageRemoteTheme(ThemePackageService::RemoteSource::Gitee,
                                    QStringLiteral("err/repo"), themesRoot, bundled, true);
      QVERIFY(opId > 0);
      QVERIFY(spy.wait(5000));
      const auto res = spy.first().at(1).value<ThemePackageService::StageResult>();
      QVERIFY(!res.m_ok);
    }

    // Gitee raw endpoint returning HTML for palette.json must be rejected.
    server.routes.insert(QStringLiteral("/api/v5/repos/html/repo"),
                         {200, QByteArray(R"({"default_branch":"main"})"), "application/json"});
    server.routes.insert(QStringLiteral("/html/repo/repository/archive/main.zip"),
                         {200, QByteArray("<html>login</html>"), "text/html"});
    server.routes.insert(QStringLiteral("/api/v5/repos/html/repo/git/trees/main?recursive=1"),
                         {200, QByteArray(R"({"tree":[{"path":"palette.json","type":"blob"}]})"),
                          "application/json"});
    server.routes.insert(QStringLiteral("/html/repo/raw/main/palette.json"),
                         {200, QByteArray("<html>error page</html>"), "text/html"});
    {
      QSignalSpy spy(&svc, &ThemePackageService::remoteThemeStaged);
      const quint64 opId =
          svc.startStageRemoteTheme(ThemePackageService::RemoteSource::Gitee,
                                    QStringLiteral("html/repo"), themesRoot, bundled, true);
      QVERIFY(opId > 0);
      QVERIFY(spy.wait(5000));
      const auto res = spy.first().at(1).value<ThemePackageService::StageResult>();
      QVERIFY(!res.m_ok);
      QVERIFY(res.m_error.contains(QStringLiteral("JSON")));
    }

    // Production Gitee allowlist includes raw.giteeusercontent.com CDN.
    QVERIFY(ThemePackageService::allowedHosts(ThemePackageService::RemoteSource::Gitee)
                .contains(QStringLiteral("raw.giteeusercontent.com")));
  }

  void testRemoveThemesProtectionAndRollback() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString themesRoot = tmp.filePath("themes");
    writeFile(themesRoot + "/pure/palette.json", minimalPaletteJson("Pure"));
    writeFile(themesRoot + "/custom-a/palette.json", minimalPaletteJson("Custom A"));
    writeFile(themesRoot + "/custom-b/palette.json", minimalPaletteJson("Custom B"));

    const QSet<QString> bundled{QStringLiteral("pure")};
    ThemePackageService svc;

    // Fail-closed when bundled list unknown.
    QVERIFY(!svc.removeThemes({QStringLiteral("custom-a")}, themesRoot, bundled, false).m_ok);
    QVERIFY(QDir(themesRoot + "/custom-a").exists());

    // Bundled theme rejected (case-insensitive) and leaves other batch targets intact.
    QVERIFY(!svc.removeThemes({QStringLiteral("custom-a"), QStringLiteral("PURE")}, themesRoot,
                              bundled, true)
                 .m_ok);
    QVERIFY(QDir(themesRoot + "/custom-a").exists());
    QVERIFY(QDir(themesRoot + "/pure").exists());

    // Valid multi-theme removal + already-missing target skipped cleanly.
    const auto rm = svc.removeThemes(
        {QStringLiteral("custom-a"), QStringLiteral("custom-b"), QStringLiteral("nonexistent")},
        themesRoot, bundled, true);
    QVERIFY2(rm.m_ok, qPrintable(rm.m_error));
    QCOMPARE(rm.m_removedThemes,
             (QStringList{QStringLiteral("custom-a"), QStringLiteral("custom-b")}));
    QVERIFY(!QDir(themesRoot + "/custom-a").exists());
    QVERIFY(!QDir(themesRoot + "/custom-b").exists());
    QVERIFY(QDir(themesRoot + "/pure").exists());

    // Non-theme directory (missing palette.json) is refused.
    QDir().mkpath(themesRoot + "/not-a-theme");
    QVERIFY(!svc.removeThemes({QStringLiteral("not-a-theme")}, themesRoot, bundled, true).m_ok);
    QVERIFY(QDir(themesRoot + "/not-a-theme").exists());
  }
};

QTEST_MAIN(TestThemePackageService)
#include "test_themepackageservice.moc"
