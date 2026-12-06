#include <QtTest>

#include <QCalendarWidget>
#include <QDate>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QSignalSpy>
#include <QToolButton>
#include <QVariantMap>

#include <core/hookcontext.h>
#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/hookmanager.h>
#include <widgets/dashboard/calendarsticker.h>

using namespace vnotex;

namespace tests {

class TestCalendarSticker : public QObject {
  Q_OBJECT

private slots:
  void init();
  void cleanup();

  void test_todayButtonInNavigationBar();
  void test_todayButtonSelectsTodayFromOtherDate();
  void test_todayButtonRestoresCurrentMonthWhenTodayAlreadySelected();

private:
  HookManager *m_hookManager = nullptr;
  ServiceLocator *m_services = nullptr;
};

void TestCalendarSticker::init() {
  m_hookManager = new HookManager();
  m_services = new ServiceLocator();
  m_services->registerService<HookManager>(m_hookManager);
}

void TestCalendarSticker::cleanup() {
  delete m_services;
  m_services = nullptr;
  delete m_hookManager;
  m_hookManager = nullptr;
}

void TestCalendarSticker::test_todayButtonInNavigationBar() {
  CalendarSticker sticker(*m_services);
  auto *calendar = sticker.findChild<QCalendarWidget *>();
  QVERIFY(calendar != nullptr);

  auto *navBar = calendar->findChild<QWidget *>(QStringLiteral("qt_calendar_navigationbar"));
  QVERIFY(navBar != nullptr);
  auto *navLayout = qobject_cast<QHBoxLayout *>(navBar->layout());
  QVERIFY(navLayout != nullptr);

  auto *todayBtn = navBar->findChild<QToolButton *>(QStringLiteral("calendarTodayButton"));
  QVERIFY(todayBtn != nullptr);
  QVERIFY(!todayBtn->icon().isNull());
  QVERIFY(todayBtn->text().isEmpty());
  QCOMPARE(todayBtn->accessibleName(), QStringLiteral("Today"));
  QCOMPARE(todayBtn->toolTip(), QStringLiteral("Today"));
  QVERIFY(todayBtn->autoRaise());

  auto *yearBtn = navBar->findChild<QWidget *>(QStringLiteral("qt_calendar_yearbutton"));
  auto *nextBtn = navBar->findChild<QWidget *>(QStringLiteral("qt_calendar_nextmonth"));
  QVERIFY(yearBtn != nullptr);
  QVERIFY(nextBtn != nullptr);
  const int yearIdx = navLayout->indexOf(yearBtn);
  const int todayIdx = navLayout->indexOf(todayBtn);
  const int nextIdx = navLayout->indexOf(nextBtn);
  QVERIFY(yearIdx >= 0);
  QVERIFY(todayIdx > yearIdx);
  QVERIFY(todayIdx < nextIdx);
  // Positioned in the centered group before the right stretch item.
  QVERIFY(navLayout->itemAt(todayIdx + 1) != nullptr);
  QVERIFY(navLayout->itemAt(todayIdx + 1)->spacerItem() != nullptr);
}

void TestCalendarSticker::test_todayButtonSelectsTodayFromOtherDate() {
  CalendarSticker sticker(*m_services);
  auto *calendar = sticker.findChild<QCalendarWidget *>();
  QVERIFY(calendar != nullptr);
  auto *todayBtn = sticker.findChild<QToolButton *>(QStringLiteral("calendarTodayButton"));
  QVERIFY(todayBtn != nullptr);

  const QDate today = QDate::currentDate();
  const QDate otherDate = today.addMonths(-2);
  QJsonObject settings;
  settings[QStringLiteral("selectedDate")] = otherDate.toString(Qt::ISODate);
  sticker.loadSettings(settings);
  QCOMPARE(calendar->selectedDate(), otherDate);

  QStringList changedDates;
  QStringList clickedDates;
  m_hookManager->addAction(HookNames::DashboardCalendarDateChanged,
                           [&changedDates](HookContext &, const QVariantMap &p_args) {
                             changedDates.append(p_args.value(QStringLiteral("date")).toString());
                           });
  m_hookManager->addAction(HookNames::DashboardCalendarDateClicked,
                           [&clickedDates](HookContext &, const QVariantMap &p_args) {
                             clickedDates.append(p_args.value(QStringLiteral("date")).toString());
                           });
  QSignalSpy settingsSpy(&sticker, &Sticker::settingsChanged);

  todayBtn->click();

  const QDate expectedToday = QDate::currentDate();
  const QString expectedIso = expectedToday.toString(QStringLiteral("yyyy-MM-dd"));
  QCOMPARE(calendar->selectedDate(), expectedToday);
  QCOMPARE(calendar->yearShown(), expectedToday.year());
  QCOMPARE(calendar->monthShown(), expectedToday.month());
  QCOMPARE(changedDates, QStringList{expectedIso});
  QCOMPARE(clickedDates, QStringList{expectedIso});
  QCOMPARE(settingsSpy.count(), 1);
  QCOMPARE(sticker.saveSettings().value(QStringLiteral("selectedDate")).toString(), expectedIso);
}

void TestCalendarSticker::test_todayButtonRestoresCurrentMonthWhenTodayAlreadySelected() {
  CalendarSticker sticker(*m_services);
  auto *calendar = sticker.findChild<QCalendarWidget *>();
  QVERIFY(calendar != nullptr);
  auto *todayBtn = sticker.findChild<QToolButton *>(QStringLiteral("calendarTodayButton"));
  QVERIFY(todayBtn != nullptr);

  const QDate today = QDate::currentDate();
  const QDate otherMonth = today.addMonths(-3);
  QCOMPARE(calendar->selectedDate(), today);

  // Page away from today's month without changing selectedDate().
  calendar->setCurrentPage(otherMonth.year(), otherMonth.month());
  QCOMPARE(calendar->selectedDate(), today);
  QCOMPARE(calendar->yearShown(), otherMonth.year());
  QCOMPARE(calendar->monthShown(), otherMonth.month());

  QStringList changedDates;
  QStringList clickedDates;
  m_hookManager->addAction(HookNames::DashboardCalendarDateChanged,
                           [&changedDates](HookContext &, const QVariantMap &p_args) {
                             changedDates.append(p_args.value(QStringLiteral("date")).toString());
                           });
  m_hookManager->addAction(HookNames::DashboardCalendarDateClicked,
                           [&clickedDates](HookContext &, const QVariantMap &p_args) {
                             clickedDates.append(p_args.value(QStringLiteral("date")).toString());
                           });
  QSignalSpy settingsSpy(&sticker, &Sticker::settingsChanged);

  todayBtn->click();

  const QDate expectedToday = QDate::currentDate();
  const QString expectedIso = expectedToday.toString(QStringLiteral("yyyy-MM-dd"));
  QCOMPARE(calendar->selectedDate(), expectedToday);
  QCOMPARE(calendar->yearShown(), expectedToday.year());
  QCOMPARE(calendar->monthShown(), expectedToday.month());
  QVERIFY(changedDates.isEmpty());
  QCOMPARE(clickedDates, QStringList{expectedIso});
  QCOMPARE(settingsSpy.count(), 0);
}

} // namespace tests

QTEST_MAIN(tests::TestCalendarSticker)
#include "test_calendarsticker.moc"
