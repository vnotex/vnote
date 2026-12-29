#include <QtTest>

#include <QApplication>
#include <QComboBox>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>
#include <QWidget>
#include <QWindowStateChangeEvent>

#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <core/services/configcoreservice.h>
#include <gui/services/themeservice.h>
#include <unitedentry/entrypopup.h>
#include <unitedentry/unitedentry.h>
#include <unitedentry/unitedentrymgr.h>
#include <vxcore/vxcore.h>

using namespace vnotex;

namespace tests {

namespace {

EntryPopup *findEntryPopup() {
  for (QWidget *w : QApplication::topLevelWidgets()) {
    if (auto *popup = qobject_cast<EntryPopup *>(w)) {
      return popup;
    }
  }
  return nullptr;
}

struct UnitedEntryFixture {
  VxCoreContextHandle ctx = nullptr;
  std::unique_ptr<ConfigCoreService> configCore;
  std::unique_ptr<ConfigMgr2> configMgr;
  std::unique_ptr<ThemeService> themeService;
  ServiceLocator services;
  std::unique_ptr<UnitedEntryMgr> mgr;
  std::unique_ptr<QWidget> host;
  QLineEdit *otherInput = nullptr;
  UnitedEntry *entry = nullptr;
  EntryPopup *popup = nullptr;

  bool init() {
    vxcore_set_test_mode(1);
    if (vxcore_context_create(nullptr, &ctx) != VXCORE_OK) {
      return false;
    }
    configCore = std::make_unique<ConfigCoreService>(ctx);
    configMgr = std::make_unique<ConfigMgr2>(configCore.get());
    configMgr->init();

    ThemeServiceConfig themeCfg;
    themeService = std::make_unique<ThemeService>(themeCfg);

    services.registerService<ConfigMgr2>(configMgr.get());
    services.registerService<ThemeService>(themeService.get());

    mgr = std::make_unique<UnitedEntryMgr>(services);
    mgr->init();

    host = std::make_unique<QWidget>();
    host->resize(640, 480);
    auto *layout = new QVBoxLayout(host.get());
    otherInput = new QLineEdit(host.get());
    entry = new UnitedEntry(services, mgr.get(), QSize(16, 16), host.get());
    layout->addWidget(otherInput);
    layout->addWidget(entry);

    host->show();
    host->raise();
    host->activateWindow();
    if (!QTest::qWaitForWindowExposed(host.get())) {
      return false;
    }

    popup = findEntryPopup();
    return popup != nullptr;
  }

  void activateAndEnsureVisible() {
    entry->activate();
    auto *le = entry->findChild<QLineEdit *>();
    if (le) {
      le->setFocus();
    }
    QApplication::processEvents();
  }

  QLineEdit *entryLineEdit() const { return entry->findChild<QLineEdit *>(); }

  ~UnitedEntryFixture() {
    // Ensure application state signal is reset to Active before teardown.
    emit qApp->applicationStateChanged(Qt::ApplicationActive);
    host.reset();
    mgr.reset();
    themeService.reset();
    configMgr.reset();
    configCore.reset();
    if (ctx) {
      vxcore_context_destroy(ctx);
      ctx = nullptr;
    }
  }
};

} // namespace

class TestUnitedEntry : public QObject {
  Q_OBJECT

private slots:
  void testMinimizeHidesPopupAndRestoreReshows();
  void testAppDeactivationHidesPopupAndActivationReshows();
  void testAppActiveWhileStillMinimizedDoesNotReshow();
  void testHostHideHidesPopupAndShowReshows();
  void testChildHideHidesPopupAndShowReshows();
  void testDelayedFocusReturnRestoresPopup();
  void testFocusToUnrelatedWidgetDeactivatesAndDoesNotResurrect();
  void testDebouncedProcessInputWhileMinimizedStaysHiddenAndUpdatesContent();
};

void TestUnitedEntry::testMinimizeHidesPopupAndRestoreReshows() {
  UnitedEntryFixture fx;
  QVERIFY(fx.init());

  fx.activateAndEnsureVisible();
  QVERIFY(fx.popup->isVisible());

  fx.host->showMinimized();
  QTRY_VERIFY(!fx.popup->isVisible());

  fx.host->showNormal();
  fx.host->activateWindow();
  fx.entryLineEdit()->setFocus();
  QTRY_VERIFY(fx.popup->isVisible());
}

void TestUnitedEntry::testAppDeactivationHidesPopupAndActivationReshows() {
  UnitedEntryFixture fx;
  QVERIFY(fx.init());

  fx.activateAndEnsureVisible();
  QVERIFY(fx.popup->isVisible());

  emit qApp->applicationStateChanged(Qt::ApplicationInactive);
  QVERIFY(!fx.popup->isVisible());

  emit qApp->applicationStateChanged(Qt::ApplicationActive);
  fx.host->activateWindow();
  fx.entryLineEdit()->setFocus();
  QTRY_VERIFY(fx.popup->isVisible());
}

void TestUnitedEntry::testAppActiveWhileStillMinimizedDoesNotReshow() {
  UnitedEntryFixture fx;
  QVERIFY(fx.init());

  fx.activateAndEnsureVisible();
  QVERIFY(fx.popup->isVisible());

  // Order 1: minimize + app inactive, then app active while STILL minimized.
  fx.host->showMinimized();
  emit qApp->applicationStateChanged(Qt::ApplicationInactive);
  QTRY_VERIFY(!fx.popup->isVisible());

  emit qApp->applicationStateChanged(Qt::ApplicationActive);
  QApplication::processEvents();
  QTest::qWait(50);
  QVERIFY(!fx.popup->isVisible());

  // Once unminimized, popup restores.
  fx.host->showNormal();
  fx.host->activateWindow();
  fx.entryLineEdit()->setFocus();
  QTRY_VERIFY(fx.popup->isVisible());

  // Order 2: app inactive, host transitions out of minimized while app remains
  // inactive (tested via QWindowStateChangeEvent so Win32 ShowWindow does not
  // natively activate the app and emit ApplicationActive).
  emit qApp->applicationStateChanged(Qt::ApplicationInactive);
  QVERIFY(!fx.popup->isVisible());

  QWindowStateChangeEvent unminEvent(Qt::WindowMinimized);
  QCoreApplication::sendEvent(fx.host.get(), &unminEvent);
  QApplication::processEvents();
  QTest::qWait(50);
  QVERIFY(!fx.popup->isVisible());

  // Once app becomes active, popup restores.
  emit qApp->applicationStateChanged(Qt::ApplicationActive);
  fx.host->activateWindow();
  fx.entryLineEdit()->setFocus();
  QTRY_VERIFY(fx.popup->isVisible());
}

void TestUnitedEntry::testHostHideHidesPopupAndShowReshows() {
  UnitedEntryFixture fx;
  QVERIFY(fx.init());

  fx.activateAndEnsureVisible();
  QVERIFY(fx.popup->isVisible());

  // Simulates minimize to system tray.
  fx.host->hide();
  QTRY_VERIFY(!fx.popup->isVisible());

  fx.host->show();
  fx.host->activateWindow();
  fx.entryLineEdit()->setFocus();
  QTRY_VERIFY(fx.popup->isVisible());
}

void TestUnitedEntry::testChildHideHidesPopupAndShowReshows() {
  UnitedEntryFixture fx;
  QVERIFY(fx.init());

  fx.activateAndEnsureVisible();
  QVERIFY(fx.popup->isVisible());

  fx.entry->hide();
  QTRY_VERIFY(!fx.popup->isVisible());

  fx.entry->show();
  fx.host->activateWindow();
  fx.entryLineEdit()->setFocus();
  QTRY_VERIFY(fx.popup->isVisible());
}

void TestUnitedEntry::testDelayedFocusReturnRestoresPopup() {
  UnitedEntryFixture fx;
  QVERIFY(fx.init());

  fx.activateAndEnsureVisible();
  QVERIFY(fx.popup->isVisible());

  // Suspend via app deactivation while focus is cleared (as happens when OS
  // deactivates the window before restoring focus on reactivation).
  emit qApp->applicationStateChanged(Qt::ApplicationInactive);
  fx.entryLineEdit()->clearFocus();
  QVERIFY(!fx.popup->isVisible());

  // App becomes active before focus has returned to the input: restore must wait,
  // even if a debounced processInput() fires while waiting for focus.
  emit qApp->applicationStateChanged(Qt::ApplicationActive);
  fx.entryLineEdit()->setText(QStringLiteral(">delayed "));
  QTest::qWait(450);
  QVERIFY(!fx.popup->isVisible());

  // Focus returns to the already-activated input: retry triggers restoration
  // with the updated content.
  fx.host->activateWindow();
  fx.entryLineEdit()->setFocus();
  QTRY_VERIFY(fx.popup->isVisible());

  auto *label = fx.popup->findChild<QLabel *>();
  QVERIFY(label != nullptr);
  QVERIFY(label->text().contains(QStringLiteral("delayed")));
}

void TestUnitedEntry::testFocusToUnrelatedWidgetDeactivatesAndDoesNotResurrect() {
  UnitedEntryFixture fx;
  QVERIFY(fx.init());

  fx.activateAndEnsureVisible();
  QVERIFY(fx.popup->isVisible());

  emit qApp->applicationStateChanged(Qt::ApplicationInactive);
  QVERIFY(!fx.popup->isVisible());

  // User clicks an unrelated widget when returning to the app.
  emit qApp->applicationStateChanged(Qt::ApplicationActive);
  fx.otherInput->setFocus();
  QApplication::processEvents();
  QTest::qWait(50);
  QVERIFY(!fx.popup->isVisible());
}

void TestUnitedEntry::testDebouncedProcessInputWhileMinimizedStaysHiddenAndUpdatesContent() {
  UnitedEntryFixture fx;
  QVERIFY(fx.init());

  fx.activateAndEnsureVisible();
  QVERIFY(fx.popup->isVisible());

  fx.host->showMinimized();
  QTRY_VERIFY(!fx.popup->isVisible());

  // Trigger the 300ms debounce timer -> processInput() -> popupWidget() while minimized.
  fx.entryLineEdit()->setText(QStringLiteral(">nosuchentry "));
  QTest::qWait(450);

  // Popup must stay hidden while host is minimized.
  QVERIFY(!fx.popup->isVisible());

  // Restoring the host shows the popup with the newly updated content.
  fx.host->showNormal();
  fx.host->activateWindow();
  fx.entryLineEdit()->setFocus();
  QTRY_VERIFY(fx.popup->isVisible());

  auto *label = fx.popup->findChild<QLabel *>();
  QVERIFY(label != nullptr);
  QVERIFY(label->text().contains(QStringLiteral("nosuchentry")));
}

} // namespace tests

QTEST_MAIN(tests::TestUnitedEntry)
#include "test_unitedentry.moc"
