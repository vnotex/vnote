#include <QtTest>

#include <QImage>
#include <QItemSelectionModel>
#include <QPainter>
#include <QStyleOptionViewItem>

#include <core/servicelocator.h>
#include <models/searchresultmodel.h>
#include <views/searchresultdelegate.h>
#include <views/searchresultview.h>
#include <widgets/locationlist2.h>

using namespace vnotex;

namespace {
SearchResult sampleResults() {
  SearchFileResult file;
  file.m_path = QStringLiteral("notes/sample.md");
  file.m_notebookId = QStringLiteral("test-notebook");
  file.m_matchCount = 2;
  file.m_lineMatches = {{1, QStringLiteral("first match"), {{6, 11}}},
                        {5, QStringLiteral("another match"), {{8, 13}}}};
  SearchResult results;
  results.m_fileResults.append(file);
  results.m_matchCount = 2;
  return results;
}
} // namespace

class TestSearchResultPresentation : public QObject {
  Q_OBJECT

private slots:
  void sharesStreamedResultsAndSelection();
  void opensOnClickOnlyInSidebar();
  void paintsLateMatchInNarrowSidebar();
};

void TestSearchResultPresentation::sharesStreamedResultsAndSelection() {
  ServiceLocator services;
  LocationList2 sidebar(services, nullptr, LocationList2::Presentation::Sidebar);
  LocationList2 wide(services, nullptr, LocationList2::Presentation::Wide, &sidebar);
  auto *sidebarView = sidebar.findChild<SearchResultView *>();
  auto *wideView = wide.findChild<SearchResultView *>();
  QVERIFY(sidebarView);
  QVERIFY(wideView);
  auto *model = sidebar.getModel();
  QCOMPARE(model, wide.getModel());
  QCOMPARE(sidebarView->selectionModel(), wideView->selectionModel());

  model->appendSearchResult(sampleResults());
  const QModelIndex group = model->index(0, 0);
  QVERIFY(sidebarView->isExpanded(group));
  const QModelIndex line = model->index(1, 0, group);
  QSignalSpy changed(&sidebar, &LocationList2::selectedResultsChanged);
  wideView->selectionModel()->select(line, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  QCOMPARE(changed.count(), 1);
  QCOMPARE(sidebarView->selectionModel()->selectedRows(), QModelIndexList{line});

  model->setSearchResult(sampleResults());
  QCOMPARE(changed.count(), 2);
  QVERIFY(changed.last().at(0).value<QModelIndexList>().isEmpty());
  QVERIFY(wideView->selectionModel()->selectedRows().isEmpty());
}

void TestSearchResultPresentation::opensOnClickOnlyInSidebar() {
  ServiceLocator services;
  LocationList2 sidebar(services, nullptr, LocationList2::Presentation::Sidebar);
  LocationList2 wide(services, nullptr, LocationList2::Presentation::Wide, &sidebar);
  auto *model = sidebar.getModel();
  model->setSearchResult(sampleResults());
  const QModelIndex group = model->index(0, 0);
  const QModelIndex first = model->index(0, 0, group);
  const QModelIndex second = model->index(1, 0, group);

  for (auto *panel : {&sidebar, &wide}) {
    auto *view = panel->findChild<SearchResultView *>();
    QVERIFY(view);
    panel->resize(320, 240);
    panel->show();
    QCoreApplication::processEvents();
    QVERIFY(view->visualRect(first).isValid());
    QSignalSpy activated(panel, &LocationList2::resultActivated);
    QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                      view->visualRect(first).center());
    const int clickCount = panel == &sidebar ? 1 : 0;
    QCOMPARE(activated.count(), clickCount);
    if (clickCount) {
      QCOMPARE(activated.last().at(0).value<QModelIndex>(), first);
    }

    QTest::keyClick(view, Qt::Key_Down);
    QCOMPARE(view->currentIndex(), second);
    QTest::keyClick(view, Qt::Key_Return);
    QCOMPARE(activated.count(), clickCount + 1);
    QCOMPARE(activated.last().at(0).value<QModelIndex>(), second);

    if (panel == &wide) {
      QTest::mouseDClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                         view->visualRect(first).center());
      QCOMPARE(activated.count(), 2);
      QCOMPARE(activated.last().at(0).value<QModelIndex>(), first);
    }
    panel->hide();
  }
}

void TestSearchResultPresentation::paintsLateMatchInNarrowSidebar() {
  SearchResultModel model;
  auto results = sampleResults();
  auto &line = results.m_fileResults[0].m_lineMatches[0];
  const QString prefix(200, QLatin1Char('x'));
  line.m_lineText = prefix + QStringLiteral(" match tail");
  line.m_segments = {{201, 206}};
  model.setSearchResult(results);
  const auto index = model.index(0, 0, model.index(0, 0));
  QCOMPARE(index.data().toString(), line.m_lineText);

  const auto paintsMatch = [&index](bool p_compact) {
    SearchResultDelegate delegate(nullptr, p_compact);
    QImage row(150, 25, QImage::Format_RGB32);
    row.fill(Qt::white);
    QStyleOptionViewItem option;
    option.rect = row.rect();
    option.font = QApplication::font();
    option.font.setStyleStrategy(QFont::NoAntialias);
    option.fontMetrics = QFontMetrics(option.font);
    option.palette.setColor(QPalette::Text, Qt::black);
    option.palette.setColor(QPalette::Highlight, Qt::red);
    QPainter painter(&row);
    delegate.paint(&painter, option, index);
    painter.end();
    for (int y = 0; y < row.height(); ++y) {
      for (int x = 0; x < row.width(); ++x) {
        const QColor pixel = row.pixelColor(x, y);
        if (pixel.red() > pixel.green() + 20 && pixel.red() > pixel.blue() + 20) {
          return true;
        }
      }
    }
    return false;
  };
  QVERIFY(paintsMatch(true));
  QVERIFY(!paintsMatch(false));
}

QTEST_MAIN(TestSearchResultPresentation)
#include "test_searchresultpresentation.moc"
