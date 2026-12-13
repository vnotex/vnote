#include <QtTest>

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QFile>
#include <QMap>
#include <QScopeGuard>
#include <QSet>
#include <QTemporaryDir>
#include <QTranslator>
#include <QTreeWidget>

#include <controllers/searchcontroller.h>
#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/mainconfig.h>
#include <core/nodeidentifier.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/configcoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/searchcoreservice.h>
#include <core/services/searchservice.h>
#include <unitedentry/findunitedentry.h>
#include <unitedentry/unitedentryalias.h>
#include <unitedentry/unitedentryhelper.h>
#include <unitedentry/unitedentrymgr.h>
#include <utils/processutils.h>
#include <vxcore/vxcore.h>

using namespace vnotex;

namespace tests {
namespace {
class ScopedIsolatedTempDir {
public:
  ScopedIsolatedTempDir() {
    if (!m_dir.isValid()) {
      return;
    }
    for (const auto &key : {QByteArray("TMP"), QByteArray("TEMP"), QByteArray("TMPDIR")}) {
      if (qEnvironmentVariableIsSet(key.constData())) {
        m_present.insert(key);
      }
      m_previous.insert(key, qgetenv(key.constData()));
      qputenv(key.constData(), QFile::encodeName(m_dir.path()));
    }
    m_active = true;
  }

  ~ScopedIsolatedTempDir() {
    if (!m_active) {
      return;
    }
    for (const auto &key : {QByteArray("TMP"), QByteArray("TEMP"), QByteArray("TMPDIR")}) {
      if (m_present.contains(key)) {
        qputenv(key.constData(), m_previous.value(key));
      } else {
        qunsetenv(key.constData());
      }
    }
  }

  bool isValid() const { return m_active && m_dir.isValid(); }

  QString filePath(const QString &p_name) const { return m_dir.filePath(p_name); }

private:
  QTemporaryDir m_dir;
  QMap<QByteArray, QByteArray> m_previous;
  QSet<QByteArray> m_present;
  bool m_active = false;
};
} // namespace

class TestFindUnitedEntry : public QObject {
  Q_OBJECT

private slots:
  void testScopeBuffer();
  void testScopeFolder();
  void testScopeNotebook();
  void testScopeAllNotebook();

  void testObjectContent();
  void testObjectNamePath();
  void testObjectTag();
  void testMultiObjectPriority();

  void testCaseSensitive();
  void testRegex();
  void testFilePattern();
  void testDefaultValues();

  void testContextGetterSetter();

  void testResolveEntryNameExact();
  void testResolveEntryNameUniquePrefix();
  void testResolveEntryNameAmbiguous();
  void testResolveEntryNameNoMatch();
  void testResolveEntryNameEmptyInput();
  void testResolveEntryNameExactWinsOverPrefix();
  void testResolveEntryNameEmptyList();
  void testResolveEntryNameSingletonEmptyInput();
  void testResolveEntryNameAliasParticipation();
  void testParseAndResolveCase_data();
  void testParseAndResolveCase();
  void testCommandWhitespace();
  void testFilenameInput_data();
  void testFilenameInput();
  void testEntryListInput_data();
  void testEntryListInput();
  void testAliasTranslation_data();
  void testAliasTranslation();
  void testAliasStopDelegatesToRealEntry();
  void testCancelledSearchNotReusedAsSameSearch();
  void testAliasListAllJsonRoundTrip();
  void testListAllEmptyInputBehavior();
  void testListAllShowsTruncationNotice();
  void testListAllFolderSwitchRefreshesCandidates();
  void testListAllBufferMembershipChangeRefreshesCandidates();

private:
  static void setupParser(QCommandLineParser &p_parser);
};

void TestFindUnitedEntry::setupParser(QCommandLineParser &p_parser) {
  p_parser.addPositionalArgument(QStringLiteral("keywords"),
                                 QStringLiteral("Keywords to search for."));

  QCommandLineOption scopeOpt({QStringLiteral("s"), QStringLiteral("scope")},
                              QStringLiteral("Search scope."), QStringLiteral("search_scope"),
                              QStringLiteral("notebook"));
  p_parser.addOption(scopeOpt);

  QCommandLineOption objectOpt({QStringLiteral("b"), QStringLiteral("object")},
                               QStringLiteral("Search objects."), QStringLiteral("search_objects"));
  objectOpt.setDefaultValues({QStringLiteral("name"), QStringLiteral("content")});
  p_parser.addOption(objectOpt);

  p_parser.addOption(QCommandLineOption({QStringLiteral("p"), QStringLiteral("pattern")},
                                        QStringLiteral("Wildcard pattern of files to search."),
                                        QStringLiteral("file_pattern")));
  p_parser.addOption(QCommandLineOption({QStringLiteral("c"), QStringLiteral("case-sensitive")},
                                        QStringLiteral("Search in case sensitive.")));
  p_parser.addOption(QCommandLineOption({QStringLiteral("r"), QStringLiteral("regular-expression")},
                                        QStringLiteral("Search by regular expression.")));
}

void TestFindUnitedEntry::testScopeBuffer() {
  QCommandLineParser parser;
  setupParser(parser);
  QVERIFY(parser.parse({QStringLiteral("find"), QStringLiteral("-s"), QStringLiteral("buffer"),
                        QStringLiteral("myquery")}));

  const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
  QCOMPARE(params.scope, static_cast<int>(SearchController::Buffers));
  QCOMPARE(params.keyword, QStringLiteral("myquery"));
}

void TestFindUnitedEntry::testScopeFolder() {
  QCommandLineParser parser;
  setupParser(parser);
  QVERIFY(parser.parse({QStringLiteral("find"), QStringLiteral("-s"), QStringLiteral("folder"),
                        QStringLiteral("myquery")}));

  const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
  QCOMPARE(params.scope, static_cast<int>(SearchController::CurrentFolder));
}

void TestFindUnitedEntry::testScopeNotebook() {
  QCommandLineParser parser;
  setupParser(parser);
  QVERIFY(parser.parse({QStringLiteral("find"), QStringLiteral("-s"), QStringLiteral("notebook"),
                        QStringLiteral("myquery")}));

  const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
  QCOMPARE(params.scope, static_cast<int>(SearchController::CurrentNotebook));
}

void TestFindUnitedEntry::testScopeAllNotebook() {
  QCommandLineParser parser;
  setupParser(parser);
  QVERIFY(parser.parse({QStringLiteral("find"), QStringLiteral("-s"),
                        QStringLiteral("all_notebook"), QStringLiteral("myquery")}));

  const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
  QCOMPARE(params.scope, static_cast<int>(SearchController::AllNotebooks));
}

void TestFindUnitedEntry::testObjectContent() {
  QCommandLineParser parser;
  setupParser(parser);
  QVERIFY(parser.parse({QStringLiteral("find"), QStringLiteral("-b"), QStringLiteral("content"),
                        QStringLiteral("myquery")}));

  const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
  QCOMPARE(params.searchMode, static_cast<int>(SearchController::ContentSearch));
}

void TestFindUnitedEntry::testObjectNamePath() {
  {
    QCommandLineParser parser;
    setupParser(parser);
    QVERIFY(parser.parse({QStringLiteral("find"), QStringLiteral("-b"), QStringLiteral("name"),
                          QStringLiteral("myquery")}));

    const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
    QCOMPARE(params.searchMode, static_cast<int>(SearchController::FileNameSearch));
    QVERIFY(!params.fileSearchOptions.includeFolders);
    QCOMPARE(params.fileSearchOptions.matchTarget, SearchController::MatchName);
  }

  {
    QCommandLineParser parser;
    setupParser(parser);
    QVERIFY(parser.parse({QStringLiteral("find"), QStringLiteral("-b"), QStringLiteral("path"),
                          QStringLiteral("myquery")}));

    const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
    QCOMPARE(params.searchMode, static_cast<int>(SearchController::FileNameSearch));
    QVERIFY(!params.fileSearchOptions.includeFolders);
    QCOMPARE(params.fileSearchOptions.matchTarget, SearchController::MatchPath);
  }

  {
    QCommandLineParser parser;
    setupParser(parser);
    QVERIFY(
        parser.parse({QStringLiteral("find"), QStringLiteral("-b"), QStringLiteral("name"),
                      QStringLiteral("-b"), QStringLiteral("path"), QStringLiteral("myquery")}));

    const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
    QCOMPARE(params.searchMode, static_cast<int>(SearchController::FileNameSearch));
    QVERIFY(!params.fileSearchOptions.includeFolders);
    QCOMPARE(params.fileSearchOptions.matchTarget, SearchController::MatchNameAndPath);
  }
}

void TestFindUnitedEntry::testObjectTag() {
  QCommandLineParser parser;
  setupParser(parser);
  QVERIFY(parser.parse({QStringLiteral("find"), QStringLiteral("-b"), QStringLiteral("tag"),
                        QStringLiteral("myquery")}));

  const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
  QCOMPARE(params.searchMode, static_cast<int>(SearchController::TagSearch));
}

void TestFindUnitedEntry::testMultiObjectPriority() {
  QCommandLineParser parser;
  setupParser(parser);
  QVERIFY(
      parser.parse({QStringLiteral("find"), QStringLiteral("-b"), QStringLiteral("name"),
                    QStringLiteral("-b"), QStringLiteral("content"), QStringLiteral("myquery")}));

  const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
  QCOMPARE(params.searchMode, static_cast<int>(SearchController::ContentSearch));
}

void TestFindUnitedEntry::testCaseSensitive() {
  QCommandLineParser parser;
  setupParser(parser);
  QVERIFY(parser.parse({QStringLiteral("find"), QStringLiteral("-c"), QStringLiteral("myquery")}));

  const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
  QVERIFY(params.caseSensitive);
}

void TestFindUnitedEntry::testRegex() {
  QCommandLineParser parser;
  setupParser(parser);
  QVERIFY(parser.parse({QStringLiteral("find"), QStringLiteral("-r"), QStringLiteral("myquery")}));

  const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
  QVERIFY(params.useRegex);
}

void TestFindUnitedEntry::testFilePattern() {
  QCommandLineParser parser;
  setupParser(parser);
  QVERIFY(parser.parse({QStringLiteral("find"), QStringLiteral("-p"), QStringLiteral("*.md"),
                        QStringLiteral("myquery")}));

  const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
  QCOMPARE(params.filePattern, QStringLiteral("*.md"));
}

void TestFindUnitedEntry::testDefaultValues() {
  QCommandLineParser parser;
  setupParser(parser);
  QVERIFY(parser.parse({QStringLiteral("find"), QStringLiteral("myquery")}));

  const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
  QCOMPARE(params.scope, static_cast<int>(SearchController::CurrentNotebook));
  QCOMPARE(params.searchMode, static_cast<int>(SearchController::ContentSearch));
  QCOMPARE(params.keyword, QStringLiteral("myquery"));
  QVERIFY(!params.caseSensitive);
  QVERIFY(!params.useRegex);
  QVERIFY(params.filePattern.isEmpty());
}

void TestFindUnitedEntry::testContextGetterSetter() {
  ServiceLocator services;
  UnitedEntryMgr mgr(services);

  const QString notebookId = QStringLiteral("nb-1");
  NodeIdentifier folderId;
  folderId.notebookId = notebookId;
  folderId.relativePath = QStringLiteral("docs/sub");

  mgr.setCurrentNotebookId(notebookId);
  mgr.setCurrentFolderId(folderId);

  QCOMPARE(mgr.currentNotebookId(), notebookId);
  QCOMPARE(mgr.currentFolderId(), folderId);
}

void TestFindUnitedEntry::testResolveEntryNameExact() {
  const QList<QString> names{QStringLiteral("find"), QStringLiteral("help"),
                             QStringLiteral("history")};
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QStringLiteral("find")), QStringLiteral("find"));
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QStringLiteral("history")),
           QStringLiteral("history"));
}

void TestFindUnitedEntry::testResolveEntryNameUniquePrefix() {
  const QList<QString> names{QStringLiteral("find"), QStringLiteral("help"),
                             QStringLiteral("history")};
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QStringLiteral("fi")), QStringLiteral("find"));
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QStringLiteral("hi")),
           QStringLiteral("history"));
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QStringLiteral("he")), QStringLiteral("help"));
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QStringLiteral("f")), QStringLiteral("find"));
}

void TestFindUnitedEntry::testResolveEntryNameAmbiguous() {
  const QList<QString> names{QStringLiteral("find"), QStringLiteral("help"),
                             QStringLiteral("history")};
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QStringLiteral("h")), QString());
}

void TestFindUnitedEntry::testResolveEntryNameNoMatch() {
  const QList<QString> names{QStringLiteral("find"), QStringLiteral("help"),
                             QStringLiteral("history")};
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QStringLiteral("z")), QString());
}

void TestFindUnitedEntry::testResolveEntryNameEmptyInput() {
  const QList<QString> names{QStringLiteral("find"), QStringLiteral("help"),
                             QStringLiteral("history")};
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QString()), QString());
}

void TestFindUnitedEntry::testResolveEntryNameExactWinsOverPrefix() {
  const QList<QString> names{QStringLiteral("find"), QStringLiteral("finder")};
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QStringLiteral("find")), QStringLiteral("find"));
}

void TestFindUnitedEntry::testResolveEntryNameEmptyList() {
  const QList<QString> names;
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QStringLiteral("x")), QString());
}

void TestFindUnitedEntry::testResolveEntryNameSingletonEmptyInput() {
  const QList<QString> names{QStringLiteral("find")};
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QString()), QString());
}

void TestFindUnitedEntry::testResolveEntryNameAliasParticipation() {
  const QList<QString> names{QStringLiteral("find"), QStringLiteral("history"),
                             QStringLiteral("jump")};
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, QStringLiteral("j")), QStringLiteral("jump"));
}

void TestFindUnitedEntry::testParseAndResolveCase_data() {
  QTest::addColumn<QString>("input");
  QTest::addColumn<QString>("expected");
  QTest::newRow("all-names") << QStringLiteral("N") << QStringLiteral("N");
  QTest::newRow("current-names") << QStringLiteral("n") << QStringLiteral("n");
  QTest::newRow("all-content") << QStringLiteral("G") << QStringLiteral("G");
  QTest::newRow("current-content") << QStringLiteral("g") << QStringLiteral("g");
  QTest::newRow("uppercase-command") << QStringLiteral("HELP") << QStringLiteral("help");
  QTest::newRow("uppercase-prefix") << QStringLiteral("FI") << QStringLiteral("find");
  QTest::newRow("ambiguous-prefix") << QStringLiteral("H") << QString();
  QTest::newRow("unknown") << QStringLiteral("Z") << QString();
}

void TestFindUnitedEntry::testParseAndResolveCase() {
  QFETCH(QString, input);
  QFETCH(QString, expected);
  const QList<QString> names{QStringLiteral("find"),    QStringLiteral("help"),
                             QStringLiteral("history"), QStringLiteral("N"),
                             QStringLiteral("n"),       QStringLiteral("G"),
                             QStringLiteral("g")};
  const auto entry = UnitedEntryHelper::parseUserEntry(QLatin1Char('>') + input +
                                                       QStringLiteral(" MixedCase query "));
  QVERIFY(entry.m_isCommand);
  QCOMPARE(entry.m_name, input);
  QCOMPARE(entry.m_args, QStringLiteral("MixedCase query"));
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, entry.m_name), expected);

  const auto bareEntry = UnitedEntryHelper::parseUserEntry(QStringLiteral("  >") + input);
  QVERIFY(bareEntry.m_isCommand);
  QCOMPARE(bareEntry.m_name, input);
  QVERIFY(bareEntry.m_args.isEmpty());
  QCOMPARE(UnitedEntryMgr::resolveEntryName(names, bareEntry.m_name), expected);
}

void TestFindUnitedEntry::testCommandWhitespace() {
  const auto entry =
      UnitedEntryHelper::parseUserEntry(QStringLiteral(" \t> \tfind\tMixedCase query \t"));
  QVERIFY(entry.m_isCommand);
  QCOMPARE(entry.m_name, QStringLiteral("find"));
  QCOMPARE(entry.m_args, QStringLiteral("MixedCase query"));
}

void TestFindUnitedEntry::testFilenameInput_data() {
  QTest::addColumn<QString>("input");
  QTest::newRow("single-word") << QStringLiteral("  entry-probe  ");
  QTest::newRow("command-looking") << QStringLiteral("find xxxx");
  QTest::newRow("alias-looking") << QStringLiteral("N xxxx");
  QTest::newRow("scope-options") << QStringLiteral("-s notebook --object content");
  QTest::newRow("search-options") << QStringLiteral("-r -c -p *.md");
  QTest::newRow("whitespace-quotes") << QStringLiteral(" \talpha\tbeta  \"quoted\"  gamma \t");
  QTest::newRow("tab-only-separator") << QStringLiteral("alpha\tbeta");
  QTest::newRow("boundary-quotes") << QStringLiteral("\"quoted\"");
  QTest::newRow("embedded-marker") << QStringLiteral("alpha>beta");
}

void TestFindUnitedEntry::testFilenameInput() {
  QFETCH(QString, input);
  const auto entry = UnitedEntryHelper::parseUserEntry(input);
  QVERIFY(!entry.m_isCommand);
  QCOMPARE(entry.m_name, QStringLiteral("find"));

  auto args = ProcessUtils::parseCombinedArgString(entry.m_args);
  args.prepend(entry.m_name);
  QCommandLineParser parser;
  setupParser(parser);
  QVERIFY2(parser.parse(args), qPrintable(parser.errorText()));

  const auto params = FindUnitedEntry::mapArgsToSearchParams(parser);
  QCOMPARE(params.scope, static_cast<int>(SearchController::AllNotebooks));
  QCOMPARE(params.searchMode, static_cast<int>(SearchController::FileNameSearch));
  QCOMPARE(params.fileSearchOptions.matchTarget, SearchController::MatchName);
  QVERIFY(!params.fileSearchOptions.includeFolders);
  QCOMPARE(params.keyword, input.trimmed());
  QVERIFY(!params.useRegex);
  QVERIFY(!params.caseSensitive);
  QVERIFY(params.filePattern.isEmpty());
}

void TestFindUnitedEntry::testEntryListInput_data() {
  QTest::addColumn<QString>("input");
  QTest::addColumn<bool>("isCommand");
  QTest::newRow("empty") << QString() << false;
  QTest::newRow("whitespace") << QStringLiteral(" \t ") << false;
  QTest::newRow("marker") << QStringLiteral(">") << true;
  QTest::newRow("padded-marker") << QStringLiteral(" \t> \t ") << true;
}

void TestFindUnitedEntry::testEntryListInput() {
  QFETCH(QString, input);
  QFETCH(bool, isCommand);
  const auto entry = UnitedEntryHelper::parseUserEntry(input);
  QCOMPARE(entry.m_isCommand, isCommand);
  QVERIFY(entry.m_name.isEmpty());
  QVERIFY(entry.m_args.isEmpty());
}

void TestFindUnitedEntry::testAliasTranslation_data() {
  QTest::addColumn<QString>("catalog");
  QTest::addColumn<QString>("prefix");
  QTest::addColumn<QStringList>("descriptions");
  QTest::newRow("Chinese") << QStringLiteral("vnote_zh_CN") << QStringLiteral("[别名] ")
                           << QStringList{QStringLiteral("按名称搜索当前笔记本中的文件"),
                                          QStringLiteral("按名称搜索所有笔记本中的文件"),
                                          QStringLiteral("按内容搜索当前笔记本中的文件"),
                                          QStringLiteral("按内容搜索所有笔记本中的文件"),
                                          QStringLiteral("按内容搜索已打开缓冲区中的文件"),
                                          QStringLiteral("按名称搜索当前文件夹中的文件"),
                                          QStringLiteral("按标签搜索当前笔记本中的文件"),
                                          QStringLiteral("按标签搜索所有笔记本中的文件")};
  QTest::newRow("Japanese") << QStringLiteral("vnote_ja") << QStringLiteral("[エイリアス] ")
                            << QStringList{
                                   QStringLiteral("現在のノートブック内のファイルを名前で検索"),
                                   QStringLiteral("すべてのノートブック内のファイルを名前で検索"),
                                   QStringLiteral("現在のノートブック内のファイルを内容で検索"),
                                   QStringLiteral("すべてのノートブック内のファイルを内容で検索"),
                                   QStringLiteral("開いているバッファ内のファイルを内容で検索"),
                                   QStringLiteral("現在のフォルダー内のファイルを名前で検索"),
                                   QStringLiteral("現在のノートブック内のファイルをタグで検索"),
                                   QStringLiteral("すべてのノートブック内のファイルをタグで検索")};
  QTest::newRow("Korean") << QStringLiteral("vnote_ko") << QStringLiteral("[별칭] ")
                          << QStringList{QStringLiteral("현재 노트북에서 이름으로 파일 검색"),
                                         QStringLiteral("모든 노트북에서 이름으로 파일 검색"),
                                         QStringLiteral("현재 노트북에서 내용으로 파일 검색"),
                                         QStringLiteral("모든 노트북에서 내용으로 파일 검색"),
                                         QStringLiteral("열린 버퍼에서 내용으로 파일 검색"),
                                         QStringLiteral("현재 폴더에서 이름으로 파일 검색"),
                                         QStringLiteral("현재 노트북에서 태그로 파일 검색"),
                                         QStringLiteral("모든 노트북에서 태그로 파일 검색")};
}

void TestFindUnitedEntry::testAliasTranslation() {
  QFETCH(QString, catalog);
  QFETCH(QString, prefix);
  QFETCH(QStringList, descriptions);
  const QStringList sources{QStringLiteral("Search for files by name in current notebook"),
                            QStringLiteral("Search for files by name in all notebooks"),
                            QStringLiteral("Search for files by content in current notebook"),
                            QStringLiteral("Search for files by content in all notebooks"),
                            QStringLiteral("Search for files by content in open buffers"),
                            QStringLiteral("Search for files by name in current folder"),
                            QStringLiteral("Search for files by tag in current notebook"),
                            QStringLiteral("Search for files by tag in all notebooks")};
  QTranslator translator;
  QVERIFY(translator.load(catalog, QString::fromUtf8(VNOTE_TRANSLATIONS_DIR)));
  const auto removeTranslator =
      qScopeGuard([&]() { QCoreApplication::removeTranslator(&translator); });
  for (qsizetype i = 0; i < sources.size(); ++i) {
    const QJsonObject json{{QStringLiteral("name"), QStringLiteral("n")},
                           {QStringLiteral("description"), sources.at(i)},
                           {QStringLiteral("value"), QStringLiteral("find --scope notebook")},
                           {QStringLiteral("list_all"), false}};
    UnitedEntryAlias alias(json, nullptr);
    QCOMPARE(alias.description(), QStringLiteral("[Alias] ") + sources.at(i));
    QVERIFY(QCoreApplication::installTranslator(&translator));
    QCOMPARE(alias.description(), prefix + descriptions.at(i));
    QCOMPARE(alias.toJson(), json);
    UnitedEntryAlias reloaded(alias.toJson(), nullptr);
    QCOMPARE(reloaded.description(), prefix + descriptions.at(i));
    UnitedEntryAlias custom(QStringLiteral("mine"), QStringLiteral("My search 日本語"),
                            QStringLiteral("history"), nullptr);
    QCOMPARE(custom.description(), prefix + QStringLiteral("My search 日本語"));
    UnitedEntryAlias blank(QStringLiteral("blank"), QString(), QStringLiteral("history"), nullptr);
    QCOMPARE(blank.description(), prefix);
    QVERIFY(QCoreApplication::removeTranslator(&translator));
    QCOMPARE(alias.description(), QStringLiteral("[Alias] ") + sources.at(i));
  }
}

void TestFindUnitedEntry::testAliasStopDelegatesToRealEntry() {
  vxcore_set_test_mode(1);
  VxCoreContextHandle ctx = nullptr;
  QCOMPARE(vxcore_context_create(nullptr, &ctx), VXCORE_OK);
  const auto destroyCtx = qScopeGuard([ctx]() { vxcore_context_destroy(ctx); });

  ConfigCoreService configCore(ctx);
  ConfigMgr2 configMgr(&configCore);
  configMgr.init();

  ServiceLocator services;
  services.registerService<ConfigMgr2>(&configMgr);

  UnitedEntryMgr mgr(services);
  mgr.init();

  auto findEntry = mgr.findEntry(QStringLiteral("find"));
  auto alias = mgr.findEntry(QStringLiteral("f"));
  QVERIFY(findEntry != nullptr);
  QVERIFY(alias != nullptr);

  QSignalSpy aliasFinished(alias.data(), &IUnitedEntry::finished);
  QSharedPointer<QWidget> popupWidget;
  alias->process(QStringLiteral(".png"),
                 [&popupWidget](const QSharedPointer<QWidget> &p_w) { popupWidget = p_w; });
  QVERIFY(alias->isOngoing());
  QVERIFY(findEntry->isOngoing());
  QCOMPARE(aliasFinished.count(), 0);

  alias->stop();
  QVERIFY(!alias->isOngoing());
  QVERIFY(!findEntry->isOngoing());
  QCOMPARE(aliasFinished.count(), 1);
}

void TestFindUnitedEntry::testCancelledSearchNotReusedAsSameSearch() {
  ServiceLocator services;
  UnitedEntryMgr mgr(services);
  auto findEntry = QSharedPointer<FindUnitedEntry>::create(services, &mgr);

  QSignalSpy finishedSpy(findEntry.data(), &IUnitedEntry::finished);
  QSharedPointer<QWidget> popupWidget;
  auto popupFn = [&popupWidget](const QSharedPointer<QWidget> &p_w) { popupWidget = p_w; };

  // Start search for ".png" and cancel during the debounce window.
  findEntry->process(QStringLiteral(".png"), popupFn);
  QVERIFY(findEntry->isOngoing());
  findEntry->stop();
  QVERIFY(!findEntry->isOngoing());
  QCOMPARE(finishedSpy.count(), 1);

  // Re-submitting identical parameters must NOT hit sameSearch cache; it must start a fresh
  // debounce/search cycle (remaining ongoing after process() returns).
  findEntry->process(QStringLiteral(".png"), popupFn);
  QVERIFY(findEntry->isOngoing());
  QCOMPARE(finishedSpy.count(), 1);

  // Clean up pending debounce timer.
  findEntry->stop();
  QVERIFY(!findEntry->isOngoing());
  QCOMPARE(finishedSpy.count(), 2);
}

void TestFindUnitedEntry::testAliasListAllJsonRoundTrip() {
  const QJsonObject absentJson{{QStringLiteral("name"), QStringLiteral("n")},
                               {QStringLiteral("description"), QStringLiteral("desc")},
                               {QStringLiteral("value"), QStringLiteral("find --scope notebook")}};
  UnitedEntryAlias absent(absentJson, nullptr);
  QVERIFY(!absent.listAll());
  QCOMPARE(absent.toJson().value(QStringLiteral("list_all")).toBool(true), false);

  const QJsonObject falseJson{{QStringLiteral("name"), QStringLiteral("n")},
                              {QStringLiteral("description"), QStringLiteral("desc")},
                              {QStringLiteral("value"), QStringLiteral("find --scope notebook")},
                              {QStringLiteral("list_all"), false}};
  UnitedEntryAlias explicitFalse(falseJson, nullptr);
  QVERIFY(!explicitFalse.listAll());
  QCOMPARE(explicitFalse.toJson(), falseJson);

  const QJsonObject trueJson{
      {QStringLiteral("name"), QStringLiteral("f")},
      {QStringLiteral("description"), QStringLiteral("desc")},
      {QStringLiteral("value"), QStringLiteral("find --scope folder --object name")},
      {QStringLiteral("list_all"), true}};
  UnitedEntryAlias explicitTrue(trueJson, nullptr);
  QVERIFY(explicitTrue.listAll());
  QCOMPARE(explicitTrue.toJson(), trueJson);

  UnitedEntryAlias reloaded(explicitTrue.toJson(), nullptr);
  QVERIFY(reloaded.listAll());
  QCOMPARE(reloaded.toJson(), trueJson);
}

void TestFindUnitedEntry::testListAllEmptyInputBehavior() {
  ScopedIsolatedTempDir isolatedTemp;
  QVERIFY(isolatedTemp.isValid());

  vxcore_set_test_mode(1);
  VxCoreContextHandle ctx = nullptr;
  QCOMPARE(vxcore_context_create(nullptr, &ctx), VXCORE_OK);
  const auto destroyCtx = qScopeGuard([ctx]() { vxcore_context_destroy(ctx); });

  ConfigCoreService configCore(ctx);
  ConfigMgr2 configMgr(&configCore);
  configMgr.init();

  auto aliases = configMgr.getCoreConfig().getUnitedEntryAlias();
  aliases.append(
      QJsonObject{{QStringLiteral("name"), QStringLiteral("bc")},
                  {QStringLiteral("description"), QStringLiteral("Content list_all")},
                  {QStringLiteral("value"), QStringLiteral("find --scope buffer --object content")},
                  {QStringLiteral("list_all"), true}});
  aliases.append(
      QJsonObject{{QStringLiteral("name"), QStringLiteral("ta")},
                  {QStringLiteral("description"), QStringLiteral("Tag list_all")},
                  {QStringLiteral("value"), QStringLiteral("find --scope notebook --object tag")},
                  {QStringLiteral("list_all"), true}});
  configMgr.getCoreConfig().setUnitedEntryAlias(aliases);

  ServiceLocator services;
  services.registerService<ConfigMgr2>(&configMgr);

  UnitedEntryMgr mgr(services);
  mgr.init();

  QSharedPointer<QWidget> popupWidget;
  auto popupFn = [&popupWidget](const QSharedPointer<QWidget> &p_w) { popupWidget = p_w; };

  // Default 'f' has list_all=true -> empty input starts search and shows result tree.
  auto fAlias = mgr.findEntry(QStringLiteral("f"));
  QVERIFY(fAlias != nullptr);
  fAlias->process(QString(), popupFn);
  QVERIFY(fAlias->isOngoing());
  QVERIFY(qobject_cast<QTreeWidget *>(popupWidget.data()) != nullptr);
  fAlias->stop();
  QVERIFY(!fAlias->isOngoing());

  // Direct 'find' immediately after 'f' must reset isListAll() to false and show help label.
  auto findEntry = mgr.findEntry(QStringLiteral("find"));
  QVERIFY(findEntry != nullptr);
  popupWidget.clear();
  findEntry->process(QStringLiteral("--scope folder --object name"), popupFn);
  QVERIFY(!findEntry->isOngoing());
  QVERIFY(qobject_cast<QLabel *>(popupWidget.data()) != nullptr);

  // Default 'n' has list_all=false -> empty input shows help label.
  auto nAlias = mgr.findEntry(QStringLiteral("n"));
  QVERIFY(nAlias != nullptr);
  popupWidget.clear();
  nAlias->process(QString(), popupFn);
  QVERIFY(!nAlias->isOngoing());
  QVERIFY(qobject_cast<QLabel *>(popupWidget.data()) != nullptr);

  // ContentSearch with list_all=true still shows help label because empty content cannot match.
  auto bcAlias = mgr.findEntry(QStringLiteral("bc"));
  QVERIFY(bcAlias != nullptr);
  popupWidget.clear();
  bcAlias->process(QString(), popupFn);
  QVERIFY(!bcAlias->isOngoing());
  QVERIFY(qobject_cast<QLabel *>(popupWidget.data()) != nullptr);

  // TagSearch with list_all=true starts search and shows result tree.
  auto taAlias = mgr.findEntry(QStringLiteral("ta"));
  QVERIFY(taAlias != nullptr);
  popupWidget.clear();
  taAlias->process(QString(), popupFn);
  QVERIFY(taAlias->isOngoing());
  QVERIFY(qobject_cast<QTreeWidget *>(popupWidget.data()) != nullptr);
  taAlias->stop();
  QVERIFY(!taAlias->isOngoing());
}

void TestFindUnitedEntry::testListAllFolderSwitchRefreshesCandidates() {
  ScopedIsolatedTempDir isolatedTemp;
  QVERIFY(isolatedTemp.isValid());

  vxcore_set_test_mode(1);
  VxCoreContextHandle ctx = nullptr;
  QCOMPARE(vxcore_context_create(nullptr, &ctx), VXCORE_OK);
  const auto destroyCtx = qScopeGuard([ctx]() { vxcore_context_destroy(ctx); });

  ConfigCoreService configCore(ctx);
  ConfigMgr2 configMgr(&configCore);
  configMgr.init();
  NotebookCoreService notebookSvc(ctx);
  SearchCoreService searchCoreSvc(ctx);
  SearchService searchSvc(&searchCoreSvc);

  const QString notebookId =
      notebookSvc.createNotebook(isolatedTemp.filePath(QStringLiteral("nb_folder_list_all")),
                                 QStringLiteral("{\"name\":\"TestNb\"}"), NotebookType::Bundled);
  QVERIFY(!notebookId.isEmpty());
  QVERIFY(!notebookSvc.createFolder(notebookId, QString(), QStringLiteral("folderA")).isEmpty());
  QVERIFY(!notebookSvc.createFolder(notebookId, QString(), QStringLiteral("folderB")).isEmpty());
  QVERIFY(!notebookSvc.createFile(notebookId, QStringLiteral("folderA"), QStringLiteral("alpha.md"))
               .isEmpty());
  QVERIFY(!notebookSvc.createFile(notebookId, QStringLiteral("folderB"), QStringLiteral("beta.md"))
               .isEmpty());

  ServiceLocator services;
  services.registerService<ConfigMgr2>(&configMgr);
  services.registerService<NotebookCoreService>(&notebookSvc);
  services.registerService<SearchService>(&searchSvc);

  UnitedEntryMgr mgr(services);
  mgr.init();
  mgr.setCurrentNotebookId(notebookId);

  auto fAlias = mgr.findEntry(QStringLiteral("f"));
  QVERIFY(fAlias != nullptr);

  auto collectNodeIds = [](const QSharedPointer<QWidget> &p_widget) {
    QList<NodeIdentifier> ids;
    auto *tree = qobject_cast<QTreeWidget *>(p_widget.data());
    if (!tree) {
      return ids;
    }
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
      ids.append(tree->topLevelItem(i)->data(0, Qt::UserRole).value<NodeIdentifier>());
    }
    return ids;
  };

  QSharedPointer<QWidget> popupWidget;
  auto popupFn = [&popupWidget](const QSharedPointer<QWidget> &p_w) { popupWidget = p_w; };

  // First empty invocation in folderA must list folderA/alpha.md.
  mgr.setCurrentFolderId(NodeIdentifier{notebookId, QStringLiteral("folderA")});
  QSignalSpy finishedSpy(fAlias.data(), &IUnitedEntry::finished);
  fAlias->process(QString(), popupFn);
  QVERIFY(finishedSpy.wait(5000));
  QVERIFY(!fAlias->isOngoing());
  const auto folderAIds = collectNodeIds(popupWidget);
  QCOMPARE(folderAIds.size(), 1);
  QCOMPARE(folderAIds.at(0), NodeIdentifier({notebookId, QStringLiteral("folderA/alpha.md")}));

  // Switch to folderB and repeat empty invocation: must refresh and list folderB/beta.md.
  mgr.setCurrentFolderId(NodeIdentifier{notebookId, QStringLiteral("folderB")});
  finishedSpy.clear();
  fAlias->process(QString(), popupFn);
  QVERIFY(finishedSpy.wait(5000));
  QVERIFY(!fAlias->isOngoing());
  const auto folderBIds = collectNodeIds(popupWidget);
  QCOMPARE(folderBIds.size(), 1);
  QCOMPARE(folderBIds.at(0), NodeIdentifier({notebookId, QStringLiteral("folderB/beta.md")}));
}

void TestFindUnitedEntry::testListAllBufferMembershipChangeRefreshesCandidates() {
  ScopedIsolatedTempDir isolatedTemp;
  QVERIFY(isolatedTemp.isValid());

  vxcore_set_test_mode(1);
  VxCoreContextHandle ctx = nullptr;
  QCOMPARE(vxcore_context_create(nullptr, &ctx), VXCORE_OK);
  const auto destroyCtx = qScopeGuard([ctx]() { vxcore_context_destroy(ctx); });

  ConfigCoreService configCore(ctx);
  ConfigMgr2 configMgr(&configCore);
  configMgr.init();

  auto aliases = configMgr.getCoreConfig().getUnitedEntryAlias();
  aliases.append(
      QJsonObject{{QStringLiteral("name"), QStringLiteral("bf")},
                  {QStringLiteral("description"), QStringLiteral("Open buffer names")},
                  {QStringLiteral("value"), QStringLiteral("find --scope buffer --object name")},
                  {QStringLiteral("list_all"), true}});
  configMgr.getCoreConfig().setUnitedEntryAlias(aliases);

  NotebookCoreService notebookSvc(ctx);
  SearchCoreService searchCoreSvc(ctx);
  SearchService searchSvc(&searchCoreSvc);
  HookManager hookMgr;
  BufferService bufferSvc(ctx, &hookMgr, AutoSavePolicy::None);

  const QString notebookId =
      notebookSvc.createNotebook(isolatedTemp.filePath(QStringLiteral("nb_buffer_list_all")),
                                 QStringLiteral("{\"name\":\"TestNb\"}"), NotebookType::Bundled);
  QVERIFY(!notebookId.isEmpty());
  QVERIFY(!notebookSvc.createFile(notebookId, QString(), QStringLiteral("buf1.md")).isEmpty());
  QVERIFY(!notebookSvc.createFile(notebookId, QString(), QStringLiteral("buf2.md")).isEmpty());

  ServiceLocator services;
  services.registerService<ConfigMgr2>(&configMgr);
  services.registerService<NotebookCoreService>(&notebookSvc);
  services.registerService<SearchService>(&searchSvc);
  services.registerService<BufferService>(&bufferSvc);

  UnitedEntryMgr mgr(services);
  mgr.init();
  mgr.setCurrentNotebookId(notebookId);

  auto bfAlias = mgr.findEntry(QStringLiteral("bf"));
  QVERIFY(bfAlias != nullptr);

  auto collectNodeIds = [](const QSharedPointer<QWidget> &p_widget) {
    QList<NodeIdentifier> ids;
    auto *tree = qobject_cast<QTreeWidget *>(p_widget.data());
    if (!tree) {
      return ids;
    }
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
      ids.append(tree->topLevelItem(i)->data(0, Qt::UserRole).value<NodeIdentifier>());
    }
    return ids;
  };

  QSharedPointer<QWidget> popupWidget;
  auto popupFn = [&popupWidget](const QSharedPointer<QWidget> &p_w) { popupWidget = p_w; };

  const NodeIdentifier buf1Node{notebookId, QStringLiteral("buf1.md")};
  const NodeIdentifier buf2Node{notebookId, QStringLiteral("buf2.md")};

  Buffer2 buf1 = bufferSvc.openBuffer(buf1Node);
  QVERIFY(buf1.isValid());

  QSignalSpy finishedSpy(bfAlias.data(), &IUnitedEntry::finished);
  bfAlias->process(QString(), popupFn);
  QVERIFY(finishedSpy.wait(5000));
  QVERIFY(!bfAlias->isOngoing());
  const auto firstIds = collectNodeIds(popupWidget);
  QCOMPARE(firstIds.size(), 1);
  QCOMPARE(firstIds.at(0), buf1Node);

  // Change open-buffer membership: close buf1, open buf2, and repeat empty invocation.
  QVERIFY(bufferSvc.closeBuffer(buf1.id()));
  Buffer2 buf2 = bufferSvc.openBuffer(buf2Node);
  QVERIFY(buf2.isValid());

  finishedSpy.clear();
  bfAlias->process(QString(), popupFn);
  QVERIFY(finishedSpy.wait(5000));
  QVERIFY(!bfAlias->isOngoing());
  const auto secondIds = collectNodeIds(popupWidget);
  QCOMPARE(secondIds.size(), 1);
  QCOMPARE(secondIds.at(0), buf2Node);

  bufferSvc.shutdown();
}

void TestFindUnitedEntry::testListAllShowsTruncationNotice() {
  ScopedIsolatedTempDir isolatedTemp;
  QVERIFY(isolatedTemp.isValid());

  vxcore_set_test_mode(1);
  VxCoreContextHandle ctx = nullptr;
  QCOMPARE(vxcore_context_create(nullptr, &ctx), VXCORE_OK);
  const auto destroyCtx = qScopeGuard([ctx]() { vxcore_context_destroy(ctx); });

  ConfigCoreService configCore(ctx);
  ConfigMgr2 configMgr(&configCore);
  configMgr.init();
  configMgr.getCoreConfig().setSearchMaxResults(1);

  NotebookCoreService notebookSvc(ctx);
  SearchCoreService searchCoreSvc(ctx);
  SearchService searchSvc(&searchCoreSvc);

  const QString notebookId =
      notebookSvc.createNotebook(isolatedTemp.filePath(QStringLiteral("nb_trunc_list_all")),
                                 QStringLiteral("{\"name\":\"TestNb\"}"), NotebookType::Bundled);
  QVERIFY(!notebookId.isEmpty());
  QVERIFY(!notebookSvc.createFolder(notebookId, QString(), QStringLiteral("folderA")).isEmpty());
  QVERIFY(!notebookSvc.createFile(notebookId, QStringLiteral("folderA"), QStringLiteral("a.md"))
               .isEmpty());
  QVERIFY(!notebookSvc.createFile(notebookId, QStringLiteral("folderA"), QStringLiteral("b.md"))
               .isEmpty());

  ServiceLocator services;
  services.registerService<ConfigMgr2>(&configMgr);
  services.registerService<NotebookCoreService>(&notebookSvc);
  services.registerService<SearchService>(&searchSvc);

  UnitedEntryMgr mgr(services);
  mgr.init();
  mgr.setCurrentNotebookId(notebookId);
  mgr.setCurrentFolderId(NodeIdentifier{notebookId, QStringLiteral("folderA")});

  auto fAlias = mgr.findEntry(QStringLiteral("f"));
  QVERIFY(fAlias != nullptr);

  QSharedPointer<QWidget> popupWidget;
  auto popupFn = [&popupWidget](const QSharedPointer<QWidget> &p_w) { popupWidget = p_w; };

  QSignalSpy finishedSpy(fAlias.data(), &IUnitedEntry::finished);
  fAlias->process(QString(), popupFn);
  QVERIFY(finishedSpy.wait(5000));
  QVERIFY(!fAlias->isOngoing());

  auto *tree = qobject_cast<QTreeWidget *>(popupWidget.data());
  QVERIFY(tree != nullptr);
  // 1 candidate row (capped by searchMaxResults=1) + 1 non-selectable truncation notice row.
  QCOMPARE(tree->topLevelItemCount(), 2);
  const auto candidateId = tree->topLevelItem(0)->data(0, Qt::UserRole).value<NodeIdentifier>();
  QVERIFY(candidateId.isValid());
  auto *noticeItem = tree->topLevelItem(1);
  QVERIFY(!noticeItem->data(0, Qt::UserRole).value<NodeIdentifier>().isValid());
  QVERIFY(noticeItem->text(0).contains(QStringLiteral("1")));
  QCOMPARE(noticeItem->flags(), Qt::ItemFlags(Qt::ItemIsEnabled));
}

} // namespace tests

QTEST_MAIN(tests::TestFindUnitedEntry)
#include "test_findunitedentry.moc"
