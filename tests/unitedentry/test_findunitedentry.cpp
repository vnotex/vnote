#include <QtTest>

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QScopeGuard>
#include <QTranslator>

#include <controllers/searchcontroller.h>
#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/nodeidentifier.h>
#include <core/servicelocator.h>
#include <core/services/configcoreservice.h>
#include <unitedentry/findunitedentry.h>
#include <unitedentry/unitedentryalias.h>
#include <unitedentry/unitedentryhelper.h>
#include <unitedentry/unitedentrymgr.h>
#include <utils/processutils.h>
#include <vxcore/vxcore.h>

using namespace vnotex;

namespace tests {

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
                           {QStringLiteral("value"), QStringLiteral("find --scope notebook")}};
    // The configuration and alias may already exist when translators are installed.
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

} // namespace tests

QTEST_MAIN(tests::TestFindUnitedEntry)
#include "test_findunitedentry.moc"
