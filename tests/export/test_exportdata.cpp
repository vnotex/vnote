// GUI-free export option persistence tests, including stable target format values,
// header/footer fields (issue #2524), equality and backward-compatible defaults.
#include <QtTest>

#include <QJsonObject>
#include <QPageLayout>

#include <export/exportdata.h>

namespace tests {

class TestExportData : public QObject {
  Q_OBJECT

private slots:
  void testDefaultFooterRight();
  void testRoundTrip();
  void testFromEmptyKeepsDefaults();
  void testOldConfigKeepsFooterDefault();
  void testEquality();
  void testExportOptionStyleEquality();
  void testExportOptionStyleRoundTrip();
  void testExportFormatPersistence_data();
  void testExportFormatPersistence();
  void testUnknownExportFormat_data();
  void testUnknownExportFormat();
  void testEmptyExportOptionKeepsFormat();
  void testHeadingFoldingRouteMatrix();
  void testIntermediateHtmlMarkerIsRuntimeOnly();
  void testCustomizedStylesPersistence_data();
  void testCustomizedStylesPersistence();
  void testCustomizedStylesDefaults_data();
  void testCustomizedStylesDefaults();
};

void TestExportData::testDefaultFooterRight() {
  vnotex::ExportPdfOption opt;
  // Preserves the historical page-number footer out of the box.
  QCOMPARE(opt.m_footerRight, QStringLiteral("[page]"));
  QVERIFY(opt.m_headerLeft.isEmpty());
  QVERIFY(opt.m_footerLeft.isEmpty());
}

void TestExportData::testRoundTrip() {
  vnotex::ExportPdfOption opt;
  opt.m_headerLeft = QStringLiteral("HL");
  opt.m_headerCenter = QStringLiteral("[title]");
  opt.m_headerRight = QStringLiteral("HR");
  opt.m_footerLeft = QStringLiteral("[date]");
  opt.m_footerCenter = QStringLiteral("中文");
  opt.m_footerRight = QStringLiteral("[page]/[topage]");

  vnotex::ExportPdfOption restored;
  restored.fromJson(opt.toJson());

  QCOMPARE(restored.m_headerLeft, opt.m_headerLeft);
  QCOMPARE(restored.m_headerCenter, opt.m_headerCenter);
  QCOMPARE(restored.m_headerRight, opt.m_headerRight);
  QCOMPARE(restored.m_footerLeft, opt.m_footerLeft);
  QCOMPARE(restored.m_footerCenter, opt.m_footerCenter);
  QCOMPARE(restored.m_footerRight, opt.m_footerRight);
  QVERIFY(restored == opt);
}

void TestExportData::testFromEmptyKeepsDefaults() {
  vnotex::ExportPdfOption opt;
  opt.fromJson(QJsonObject{});
  // Empty-object early return preserves ctor defaults.
  QCOMPARE(opt.m_footerRight, QStringLiteral("[page]"));
}

void TestExportData::testOldConfigKeepsFooterDefault() {
  // Simulate an old config that predates the header/footer keys.
  QJsonObject old;
  old["useWkhtmltopdf"] = true;
  old["addTableOfContents"] = false;

  vnotex::ExportPdfOption opt;
  opt.fromJson(old);

  // Missing footerRight key must NOT clear the default.
  QCOMPARE(opt.m_footerRight, QStringLiteral("[page]"));
  QVERIFY(opt.m_headerLeft.isEmpty());
}

void TestExportData::testEquality() {
  vnotex::ExportPdfOption a;
  vnotex::ExportPdfOption b;
  QVERIFY(a == b);

  b.m_headerCenter = QStringLiteral("x");
  QVERIFY(!(a == b));
}

void TestExportData::testExportOptionStyleEquality() {
  vnotex::ExportOption a;
  vnotex::ExportOption b;
  QVERIFY(a == b);

  b.m_renderingStyleFile = QStringLiteral("custom-render.css");
  QVERIFY(!(a == b));

  vnotex::ExportOption c;
  c.m_syntaxHighlightTheme = QStringLiteral("Breeze Dark");
  QVERIFY(!(a == c));
}

void TestExportData::testExportOptionStyleRoundTrip() {
  vnotex::ExportOption opt;
  opt.m_renderingStyleFile = QStringLiteral("custom-render.css");
  opt.m_syntaxHighlightTheme = QStringLiteral("Breeze Dark");

  vnotex::ExportOption restored;
  restored.fromJson(opt.toJson());

  QCOMPARE(restored.m_renderingStyleFile, opt.m_renderingStyleFile);
  QCOMPARE(restored.m_syntaxHighlightTheme, opt.m_syntaxHighlightTheme);
  QVERIFY(restored == opt);
  QVERIFY(!opt.toJson().contains(QStringLiteral("syntaxHighlightStyleFile")));
  auto legacy = opt.toJson();
  legacy.remove(QStringLiteral("syntaxHighlightTheme"));
  legacy.insert(QStringLiteral("syntaxHighlightStyleFile"), QStringLiteral("old/highlight.css"));
  restored.fromJson(legacy);
  QVERIFY(restored.m_syntaxHighlightTheme.isEmpty());
  legacy.insert(QStringLiteral("syntaxHighlightTheme"), opt.m_syntaxHighlightTheme);
  restored.fromJson(legacy);
  QCOMPARE(restored.m_syntaxHighlightTheme, opt.m_syntaxHighlightTheme);
}

void TestExportData::testExportFormatPersistence_data() {
  using vnotex::ExportFormat;
  QTest::addColumn<int>("format");
  QTest::addColumn<int>("persistedValue");
  QTest::addColumn<QString>("displayName");
  QTest::newRow("markdown") << int(ExportFormat::Markdown) << 0 << QStringLiteral("Markdown");
  QTest::newRow("html") << int(ExportFormat::HTML) << 1 << QStringLiteral("HTML");
  QTest::newRow("pdf") << int(ExportFormat::PDF) << 2 << QStringLiteral("PDF");
  QTest::newRow("custom") << int(ExportFormat::Custom) << 3 << QStringLiteral("Custom");
  QTest::newRow("typst") << int(ExportFormat::Typst) << 4 << QStringLiteral("Typst");
  QTest::newRow("mindmap") << int(ExportFormat::MindMap) << 5 << QStringLiteral("MindMap");
  QTest::newRow("asciidoc") << int(ExportFormat::AsciiDoc) << 6 << QStringLiteral("AsciiDoc");
}

void TestExportData::testExportFormatPersistence() {
  QFETCH(int, format);
  QFETCH(int, persistedValue);
  QFETCH(QString, displayName);
  QCOMPARE(format, persistedValue);

  vnotex::ExportOption option;
  option.m_targetFormat = static_cast<vnotex::ExportFormat>(format);
  option.m_exportAttachments = false;
  option.m_renderingStyleFile = QStringLiteral("retained-style.css");
  const auto json = option.toJson();
  QCOMPARE(json.value(QStringLiteral("targetFormat")).toInt(-1), persistedValue);
  QCOMPARE(vnotex::exportFormatString(option.m_targetFormat), displayName);

  vnotex::ExportOption restored;
  restored.fromJson(json);
  QCOMPARE(restored.m_targetFormat, option.m_targetFormat);
  QVERIFY(restored == option);
  QCOMPARE(restored.toJson(), json);
}

void TestExportData::testUnknownExportFormat_data() {
  QTest::addColumn<int>("format");
  QTest::newRow("negative") << -1;
  QTest::newRow("after-native-formats") << 7;
  QTest::newRow("future-format") << 999;
}

void TestExportData::testUnknownExportFormat() {
  QFETCH(int, format);
  vnotex::ExportOption option;
  option.m_targetFormat = vnotex::ExportFormat::Typst;
  option.fromJson(QJsonObject{{QStringLiteral("targetFormat"), format}});
  QCOMPARE(option.m_targetFormat, vnotex::ExportFormat::HTML);
  QCOMPARE(option.toJson().value(QStringLiteral("targetFormat")).toInt(-1), 1);
  QCOMPARE(vnotex::exportFormatString(static_cast<vnotex::ExportFormat>(format)),
           QStringLiteral("Unknown"));
}

void TestExportData::testEmptyExportOptionKeepsFormat() {
  vnotex::ExportOption option;
  option.fromJson(QJsonObject{});
  QCOMPARE(option.m_targetFormat, vnotex::ExportFormat::HTML);
  for (const auto format : {vnotex::ExportFormat::Typst, vnotex::ExportFormat::MindMap}) {
    option.m_targetFormat = format;
    option.fromJson(QJsonObject{});
    QCOMPARE(option.m_targetFormat, format);
  }
}

void TestExportData::testHeadingFoldingRouteMatrix() {
  vnotex::ExportOption option;
  option.m_targetFormat = vnotex::ExportFormat::HTML;
  QVERIFY(vnotex::isHeadingFoldingEnabledForExport(option, true));
  QVERIFY(!vnotex::isHeadingFoldingEnabledForExport(option, false));

  option.m_targetFormat = vnotex::ExportFormat::PDF;
  QVERIFY(!vnotex::isHeadingFoldingEnabledForExport(option, true));

  option.m_targetFormat = vnotex::ExportFormat::Custom;
  QVERIFY(!vnotex::isHeadingFoldingEnabledForExport(option, true));

  option.m_targetFormat = vnotex::ExportFormat::Markdown;
  QVERIFY(!vnotex::isHeadingFoldingEnabledForExport(option, true));

  option.m_targetFormat = vnotex::ExportFormat::HTML;
  option.m_intermediateHtml = true;
  QVERIFY(!vnotex::isHeadingFoldingEnabledForExport(option, true));
}

void TestExportData::testIntermediateHtmlMarkerIsRuntimeOnly() {
  vnotex::ExportOption marked;
  marked.m_intermediateHtml = true;
  const QJsonObject json = marked.toJson();
  QVERIFY(!json.contains(QStringLiteral("intermediateHtml")));

  vnotex::ExportOption restored;
  restored.fromJson(json);
  QVERIFY(!restored.m_intermediateHtml);
  QVERIFY(marked == restored);
}

void TestExportData::testCustomizedStylesPersistence_data() {
  QTest::addColumn<int>("choice");
  QTest::newRow("source-default") << -1;
  QTest::newRow("explicit-off") << 0;
  QTest::newRow("explicit-on") << 1;
}

void TestExportData::testCustomizedStylesPersistence() {
  QFETCH(int, choice);
  vnotex::ExportOption option;
  if (choice >= 0)
    option.m_htmlOption.m_applyCustomizedStyles = choice != 0;
  const auto htmlJson = option.m_htmlOption.toJson();
  QCOMPARE(htmlJson.contains(QStringLiteral("applyCustomizedStyles")), choice >= 0);
  if (choice >= 0)
    QCOMPARE(htmlJson.value(QStringLiteral("applyCustomizedStyles")).toBool(), choice != 0);

  vnotex::ExportOption restored;
  restored.fromJson(option.toJson());
  QVERIFY(restored == option);
  QVERIFY(restored.m_htmlOption.m_applyCustomizedStyles ==
          option.m_htmlOption.m_applyCustomizedStyles);
  QCOMPARE(restored.m_htmlOption.toJson(), htmlJson);

  auto different = option;
  different.m_htmlOption.m_applyCustomizedStyles = choice != 1;
  QVERIFY(!(different.m_htmlOption == option.m_htmlOption));
  QVERIFY(!(different == option));

  // An old preset restores automatic policy even when the object previously held a choice.
  auto legacy = htmlJson;
  legacy.remove(QStringLiteral("applyCustomizedStyles"));
  restored.m_htmlOption.m_applyCustomizedStyles = true;
  restored.m_htmlOption.fromJson(legacy);
  QVERIFY(!restored.m_htmlOption.m_applyCustomizedStyles.has_value());
  QVERIFY(!restored.m_htmlOption.toJson().contains(QStringLiteral("applyCustomizedStyles")));
  restored.m_htmlOption.m_applyCustomizedStyles = false;
  restored.m_htmlOption.fromJson({});
  QVERIFY(!restored.m_htmlOption.m_applyCustomizedStyles.has_value());
  for (const auto &invalid : {QJsonValue(QJsonValue::Null), QJsonValue(1), QJsonValue("true")}) {
    legacy[QStringLiteral("applyCustomizedStyles")] = invalid;
    restored.m_htmlOption.fromJson(legacy);
    QVERIFY(!restored.m_htmlOption.m_applyCustomizedStyles.has_value());
  }
}

void TestExportData::testCustomizedStylesDefaults_data() {
  QTest::addColumn<QString>("source");
  QTest::addColumn<bool>("enabled");
  QTest::newRow("markdown") << QStringLiteral("Markdown") << false;
  QTest::newRow("markdown-case-insensitive") << QStringLiteral("mArKdOwN") << false;
  QTest::newRow("typst") << QStringLiteral("Typst") << true;
  QTest::newRow("mindmap") << QStringLiteral("MindMap") << true;
  QTest::newRow("text") << QStringLiteral("Text") << true;
  QTest::newRow("others") << QStringLiteral("Others") << true;
  QTest::newRow("unknown") << QStringLiteral("unregistered-source") << true;
}

void TestExportData::testCustomizedStylesDefaults() {
  QFETCH(QString, source);
  QFETCH(bool, enabled);
  QCOMPARE(vnotex::ExportHtmlOption::defaultApplyCustomizedStyles(source), enabled);
  vnotex::ExportHtmlOption option;
  QVERIFY(!option.m_applyCustomizedStyles.has_value());
  QCOMPARE(option.m_applyCustomizedStyles.value_or(
               vnotex::ExportHtmlOption::defaultApplyCustomizedStyles(source)),
           enabled);
  for (const bool explicitChoice : {false, true}) {
    option.m_applyCustomizedStyles = explicitChoice;
    QCOMPARE(option.m_applyCustomizedStyles.value_or(
                 vnotex::ExportHtmlOption::defaultApplyCustomizedStyles(source)),
             explicitChoice);
  }
}

} // namespace tests

QTEST_GUILESS_MAIN(tests::TestExportData)
#include "test_exportdata.moc"
