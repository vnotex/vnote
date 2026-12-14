// Exercise production ViewWindow2 reload/save behavior with real notebook buffers.

#include <QApplication>
#include <QFile>
#include <QMenu>
#include <QMessageBox>
#include <QPointingDevice>
#include <QProxyStyle>
#include <QPushButton>
#include <QSignalSpy>
#include <QTabBar>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QWheelEvent>
#include <QtTest>

#include <core/nodeidentifier.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <temp_dir_fixture.h>
#include <vxcore/vxcore.h>

#include <widgets/viewsplit2.h>
#include <widgets/viewwindow2.h>

using namespace vnotex;

namespace tests {

// Minimal concrete ViewWindow2 subclass for testing reload().
// All pure virtuals are implemented as counters/state we can inspect.
class TestViewWindow2 : public vnotex::ViewWindow2 {
  Q_OBJECT
public:
  TestViewWindow2(vnotex::ServiceLocator &p_services, const vnotex::Buffer2 &p_buffer,
                  QWidget *p_parent = nullptr)
      : vnotex::ViewWindow2(p_services, p_buffer, p_parent),
        m_latestContent(p_buffer.decode(p_buffer.getContentRaw())) {}

  ~TestViewWindow2() override {
    if (auto *buffers = getServices().get<BufferService>()) {
      buffers->unregisterActiveWriter(getBuffer().id(), reinterpret_cast<quintptr>(this));
    }
  }

  // ============ Pure virtual implementations ============
  void setMode(vnotex::ViewWindowMode p_mode) override {
    ++setModeCallCount;
    m_mode = p_mode;
  }
  void syncEditorFromBuffer() override {
    ++syncEditorCallCount;
    m_latestContent = getBuffer().decode(getBuffer().getContentRaw());
  }
  void setModified(bool p_modified) override { m_editorDirty = p_modified; }
  QString getLatestContent() const override { return m_latestContent; }
  void scrollUp() override {}
  void scrollDown() override {}
  void zoom(bool) override {}

  // ============ Virtual overrides (for counter tracking) ============
  ViewPositionState capturePositionState() const override {
    ++captureScrollCallCount;
    ViewPositionState s;
    s.m_scrollValue = 0; // Make the state "valid" so restorePositionState() runs.
    s.m_cursorLine = fakeCursorLine;
    s.m_cursorPositionInBlock = fakeCursorOffset;
    return s;
  }
  void restorePositionState(const ViewPositionState &p_state) override {
    ++restoreScrollCallCount;
    restoredCursorLine = p_state.m_cursorLine;
    restoredCursorOffset = p_state.m_cursorPositionInBlock;
  }

  // ============ Test seams ============
  void setInitialMode(vnotex::ViewWindowMode p_mode) { m_mode = p_mode; }

  // ============ Helpers exposing protected state to tests ============
  vnotex::ViewWindowMode currentMode() const { return m_mode; }

  // ============ Counters ============
  mutable int setModeCallCount = 0;
  mutable int syncEditorCallCount = 0;
  mutable int captureScrollCallCount = 0;
  mutable int restoreScrollCallCount = 0;
  // Cursor channel: what capture reports, and what restore was handed back.
  int fakeCursorLine = -1;
  int fakeCursorOffset = -1;
  mutable int restoredCursorLine = -1;
  mutable int restoredCursorOffset = -1;
  QString m_latestContent;
};

class TestViewSplit2ReloadMenu : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();
  void cleanup();

  void testEmptyPathReturnsFalse();
  void testCleanReloadPicksUpDiskContent();
  void testDirtyCancelKeepsState();
  void testDirtyDiscardReplacesContent();
  void testDirtySaveSavesThenReloads();
  void testModePreservedAcrossReload();
  void testCursorStateHandedBackOnReload();
  void testCursorRestoreSkippedWhenReloadFails();
  void testTabWheelScrolling_data();
  void testTabWheelScrolling();
  void testTabWheelAccumulation();
  void testPinTabContextMenuAndButton();
  void testPinTabOrderingDragAndCloseProtection();

private:
  vnotex::Buffer2 openBuffer(const QString &p_relativePath);
  void writeFile(const QString &p_path, const QByteArray &p_content);
  QByteArray readFile(const QString &p_path);
  static QTimer *armMessageBoxClick(QMessageBox::StandardButton p_button);

  VxCoreContextHandle m_context = nullptr;
  vnotex::BufferService *m_bufferService = nullptr;
  vnotex::HookManager *m_hookMgr = nullptr;
  vnotex::NotebookCoreService *m_notebookService = nullptr;
  vnotex::ServiceLocator m_services;
  TempDirFixture m_tempDir;
  QString m_notebookId;
};

void TestViewSplit2ReloadMenu::initTestCase() {
  QVERIFY(m_tempDir.isValid());

  // CRITICAL: enable test mode BEFORE any vxcore_context_create.
  vxcore_set_test_mode(1);
  VxCoreError err = vxcore_context_create(nullptr, &m_context);
  QCOMPARE(err, VXCORE_OK);
  QVERIFY(m_context != nullptr);

  m_notebookService = new vnotex::NotebookCoreService(m_context, this);
  m_hookMgr = new vnotex::HookManager(this);
  m_bufferService =
      new vnotex::BufferService(m_context, m_hookMgr, vnotex::AutoSavePolicy::None, this);

  m_services.registerService<vnotex::BufferService>(m_bufferService);
  m_services.registerService<vnotex::NotebookCoreService>(m_notebookService);
  m_services.registerService<vnotex::HookManager>(m_hookMgr);

  const QString nbPath = m_tempDir.filePath(QStringLiteral("reload_menu_test"));
  const QString configJson =
      QStringLiteral(R"({"name": "Reload Menu Test", "description": "Test", "version": "1"})");
  m_notebookId =
      m_notebookService->createNotebook(nbPath, configJson, vnotex::NotebookType::Bundled);
  QVERIFY(!m_notebookId.isEmpty());
}

void TestViewSplit2ReloadMenu::cleanupTestCase() {
  m_bufferService->shutdown(2000);
  delete m_bufferService;
  m_bufferService = nullptr;

  delete m_hookMgr;
  m_hookMgr = nullptr;

  delete m_notebookService;
  m_notebookService = nullptr;

  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
}

void TestViewSplit2ReloadMenu::cleanup() {
  // Close all open buffers between tests.
  QJsonArray buffers = m_bufferService->listBuffers();
  for (const auto &bufVal : buffers) {
    QString id = bufVal.toObject()[QStringLiteral("id")].toString();
    if (!id.isEmpty()) {
      m_bufferService->closeBuffer(id);
    }
  }
}

vnotex::Buffer2 TestViewSplit2ReloadMenu::openBuffer(const QString &p_relativePath) {
  return m_bufferService->openBuffer(vnotex::NodeIdentifier{m_notebookId, p_relativePath});
}

void TestViewSplit2ReloadMenu::writeFile(const QString &p_path, const QByteArray &p_content) {
  QFile f(p_path);
  QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QVERIFY(f.write(p_content) == p_content.size());
  f.close();
}

QByteArray TestViewSplit2ReloadMenu::readFile(const QString &p_path) {
  QFile f(p_path);
  if (!f.open(QIODevice::ReadOnly)) {
    return {};
  }
  return f.readAll();
}

// Arms a one-shot timer that polls every 50ms for a visible QMessageBox at
// any QApplication top-level and clicks the requested standard button.
QTimer *TestViewSplit2ReloadMenu::armMessageBoxClick(QMessageBox::StandardButton p_button) {
  auto *timer = new QTimer();
  timer->setInterval(50);
  auto *tries = new int(0);
  QObject::connect(timer, &QTimer::timeout, [timer, tries, p_button]() {
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *w : widgets) {
      auto *box = qobject_cast<QMessageBox *>(w);
      if (box && box->isVisible()) {
        QAbstractButton *btn = box->button(p_button);
        if (btn) {
          btn->click();
          timer->stop();
          delete tries;
          timer->deleteLater();
          return;
        }
      }
    }
    if (++*tries > 120) { // ~6s timeout
      timer->stop();
      delete tries;
      timer->deleteLater();
    }
  });
  timer->start();
  return timer;
}

// =============================================================================
// Subtest 1: empty path -> false
// =============================================================================
void TestViewSplit2ReloadMenu::testEmptyPathReturnsFalse() {
  // Default-constructed Buffer2 has no resolved path.
  vnotex::Buffer2 emptyBuf;
  TestViewWindow2 view(m_services, emptyBuf);
  view.setInitialMode(vnotex::ViewWindowMode::Read);

  QVERIFY(!view.reload());

  // Nothing should have been touched.
  QCOMPARE(view.setModeCallCount, 0);
  QCOMPARE(view.syncEditorCallCount, 0);
  QCOMPARE(view.captureScrollCallCount, 0);
}

// =============================================================================
// Subtest 2: clean reload picks up externally-rewritten disk content
// =============================================================================
void TestViewSplit2ReloadMenu::testCleanReloadPicksUpDiskContent() {
  const QString relPath = QStringLiteral("clean_reload.md");
  const QString fileId = m_notebookService->createFile(m_notebookId, QString(), relPath);
  QVERIFY(!fileId.isEmpty());

  vnotex::Buffer2 buf = openBuffer(relPath);
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("original\n")));
  QVERIFY(buf.save());
  QVERIFY(!buf.isModified());

  const QString diskPath = buf.resolvedPath();
  QVERIFY(!diskPath.isEmpty());

  // Externally rewrite the file on disk.
  writeFile(diskPath, QByteArray("updated\n"));

  TestViewWindow2 view(m_services, buf);
  view.setInitialMode(vnotex::ViewWindowMode::Edit);

  const bool ok = view.reload();
  QVERIFY(ok);

  QCOMPARE(view.getBuffer().getContentRaw(), QByteArray("updated\n"));
  QVERIFY(!view.isModified());
  QCOMPARE(view.setModeCallCount, 0);        // Mode is preserved across reload.
  QVERIFY(view.captureScrollCallCount >= 1); // Scroll capture invoked.
  QCOMPARE(view.syncEditorCallCount, 1);     // Editor synced after reload.
  QVERIFY(view.restoreScrollCallCount >= 1); // Scroll restored after reload.
}

// =============================================================================
// Subtest 3: dirty + Cancel keeps state
// =============================================================================
void TestViewSplit2ReloadMenu::testDirtyCancelKeepsState() {
  const QString relPath = QStringLiteral("dirty_cancel.md");
  const QString fileId = m_notebookService->createFile(m_notebookId, QString(), relPath);
  QVERIFY(!fileId.isEmpty());

  vnotex::Buffer2 buf = openBuffer(relPath);
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("original\n")));
  QVERIFY(buf.save());

  TestViewWindow2 view(m_services, buf);
  view.setInitialMode(vnotex::ViewWindowMode::Edit);

  // Mark dirty: edit buffer in-memory without saving.
  QVERIFY(view.getBuffer().setContentRaw(QByteArray("edited\n")));
  QVERIFY(view.isModified());

  // Pre-arm a timer to click Cancel on the next QMessageBox.
  armMessageBoxClick(QMessageBox::Cancel);

  const bool ok = view.reload();
  QVERIFY(!ok);
  QVERIFY(view.isModified()); // Cancel preserves dirty state.
  QCOMPARE(view.getBuffer().getContentRaw(), QByteArray("edited\n"));
  QCOMPARE(readFile(view.getBuffer().resolvedPath()), QByteArray("original\n"));
}

// =============================================================================
// Subtest 4: dirty + Discard replaces with disk content
// =============================================================================
void TestViewSplit2ReloadMenu::testDirtyDiscardReplacesContent() {
  const QString relPath = QStringLiteral("dirty_discard.md");
  const QString fileId = m_notebookService->createFile(m_notebookId, QString(), relPath);
  QVERIFY(!fileId.isEmpty());

  vnotex::Buffer2 buf = openBuffer(relPath);
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("original\n")));
  QVERIFY(buf.save());

  const QString diskPath = buf.resolvedPath();
  // Externally rewrite the file on disk to a different value.
  writeFile(diskPath, QByteArray("disk-version\n"));

  TestViewWindow2 view(m_services, buf);
  view.setInitialMode(vnotex::ViewWindowMode::Edit);

  // Mark dirty: edit buffer in-memory.
  QVERIFY(view.getBuffer().setContentRaw(QByteArray("edited\n")));
  QVERIFY(view.isModified());

  // Pre-arm a timer to click Discard.
  armMessageBoxClick(QMessageBox::Discard);

  const bool ok = view.reload();
  QVERIFY(ok);
  QCOMPARE(view.getBuffer().getContentRaw(), QByteArray("disk-version\n"));
  QVERIFY(!view.isModified());
}

// =============================================================================
// Subtest 5: dirty + Save then reloads
// =============================================================================
void TestViewSplit2ReloadMenu::testDirtySaveSavesThenReloads() {
  const QString relPath = QStringLiteral("dirty_save.md");
  const QString fileId = m_notebookService->createFile(m_notebookId, QString(), relPath);
  QVERIFY(!fileId.isEmpty());

  vnotex::Buffer2 buf = openBuffer(relPath);
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("original\n")));
  QVERIFY(buf.save());

  TestViewWindow2 view(m_services, buf);
  view.setInitialMode(vnotex::ViewWindowMode::Edit);

  // Edit in-memory: this is the content that Save should persist.
  QVERIFY(view.getBuffer().setContentRaw(QByteArray("saved-content\n")));
  QVERIFY(view.isModified());

  // Pre-arm a timer to click Save.
  armMessageBoxClick(QMessageBox::Save);

  const bool ok = view.reload();
  QVERIFY(ok);
  QVERIFY(!view.isModified());

  // After Save + reload: disk content matches what was in memory at save time;
  // buffer should also reflect this (re-read from disk).
  QCOMPARE(view.getBuffer().getContentRaw(), QByteArray("saved-content\n"));
  const QString diskPath = view.getBuffer().resolvedPath();
  QCOMPARE(readFile(diskPath), QByteArray("saved-content\n"));
}

// =============================================================================
// Subtest 6: mode is preserved across reload (setMode is never called)
// =============================================================================
void TestViewSplit2ReloadMenu::testModePreservedAcrossReload() {
  const QString relPath = QStringLiteral("mode_preserved.md");
  const QString fileId = m_notebookService->createFile(m_notebookId, QString(), relPath);
  QVERIFY(!fileId.isEmpty());

  vnotex::Buffer2 buf = openBuffer(relPath);
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("data\n")));
  QVERIFY(buf.save());

  TestViewWindow2 view(m_services, buf);
  view.setInitialMode(vnotex::ViewWindowMode::Edit);
  const auto originalMode = view.currentMode();
  QCOMPARE(originalMode, vnotex::ViewWindowMode::Edit);

  const bool ok = view.reload();
  QVERIFY(ok);

  // Critical invariant: setMode() must NOT be called by reload().
  QCOMPARE(view.setModeCallCount, 0);
  QCOMPARE(view.currentMode(), originalMode);
}

// =============================================================================
// Subtest 8: the captured caret is handed back to restorePositionState()
// =============================================================================
void TestViewSplit2ReloadMenu::testCursorStateHandedBackOnReload() {
  const QString relPath = QStringLiteral("cursor_roundtrip.md");
  const QString fileId = m_notebookService->createFile(m_notebookId, QString(), relPath);
  QVERIFY(!fileId.isEmpty());

  vnotex::Buffer2 buf = openBuffer(relPath);
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("line0\nline1\nline2\n")));
  QVERIFY(buf.save());

  writeFile(buf.resolvedPath(), QByteArray("line0\nline1-updated\nline2\n"));

  TestViewWindow2 view(m_services, buf);
  view.setInitialMode(vnotex::ViewWindowMode::Edit);
  view.fakeCursorLine = 1;
  view.fakeCursorOffset = 3;

  QVERIFY(view.reload());

  QCOMPARE(view.captureScrollCallCount, 1);
  QCOMPARE(view.restoreScrollCallCount, 1);
  QCOMPARE(view.restoredCursorLine, 1);
  QCOMPARE(view.restoredCursorOffset, 3);
}

// =============================================================================
// Subtest 9: a failed reload restores nothing (editor content is untouched)
// =============================================================================
void TestViewSplit2ReloadMenu::testCursorRestoreSkippedWhenReloadFails() {
  const QString relPath = QStringLiteral("cursor_reload_fail.md");
  const QString fileId = m_notebookService->createFile(m_notebookId, QString(), relPath);
  QVERIFY(!fileId.isEmpty());

  vnotex::Buffer2 buf = openBuffer(relPath);
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("data\n")));
  QVERIFY(buf.save());

  const QString diskPath = buf.resolvedPath();
  QVERIFY(!diskPath.isEmpty());

  TestViewWindow2 view(m_services, buf);
  view.setInitialMode(vnotex::ViewWindowMode::Edit);
  view.fakeCursorLine = 0;
  view.fakeCursorOffset = 2;

  // Invalidate the backing file; the resolved path stays non-empty so reload()
  // gets past its guard and fails inside Buffer2::reload().
  QVERIFY(QFile::remove(diskPath));

  QVERIFY(!view.reload());

  QCOMPARE(view.syncEditorCallCount, 0);
  QCOMPARE(view.restoreScrollCallCount, 0);
  QCOMPARE(view.restoredCursorLine, -1);
  QCOMPARE(view.restoredCursorOffset, -1);
}

namespace {
class NoTabWheelStyle : public QProxyStyle {
public:
  NoTabWheelStyle() : QProxyStyle(QStringLiteral("Fusion")) {}
  int styleHint(StyleHint p_hint, const QStyleOption *p_option, const QWidget *p_widget,
                QStyleHintReturn *p_return) const override {
    return p_hint == SH_TabBar_AllowWheelScrolling
               ? 0
               : QProxyStyle::styleHint(p_hint, p_option, p_widget, p_return);
  }
};

void populateTabs(ViewSplit2 &p_split) {
  for (int i = 0; i < 8; ++i) {
    p_split.addTab(new QWidget(&p_split), QStringLiteral("Document %1 with a long title").arg(i));
  }
  p_split.resize(420, 180);
  p_split.show();
}

void sendTabWheel(QTabBar *p_bar, QPoint p_angle, QPoint p_pixels = {}, bool p_precise = false,
                  bool p_inverted = false, Qt::ScrollPhase p_phase = Qt::NoScrollPhase) {
  static const QPointingDevice mouse(
      QStringLiteral("tab-test mouse"), 1, QInputDevice::DeviceType::Mouse,
      QPointingDevice::PointerType::Generic, QInputDevice::Capability::Position, 1, 0);
  static const QPointingDevice preciseMouse(
      QStringLiteral("tab-test precise mouse"), 2, QInputDevice::DeviceType::Mouse,
      QPointingDevice::PointerType::Generic,
      QInputDevice::Capability::Position | QInputDevice::Capability::PixelScroll, 1, 0);
  const QPoint pos = p_bar->rect().center();
  QWheelEvent event(pos, p_bar->mapToGlobal(pos), p_pixels, p_angle, Qt::NoButton, Qt::NoModifier,
                    p_phase, p_inverted, Qt::MouseEventNotSynthesized,
                    p_precise ? &preciseMouse : &mouse);
  QApplication::sendEvent(p_bar, &event);
}
} // namespace

void TestViewSplit2ReloadMenu::testTabWheelScrolling_data() {
  QTest::addColumn<bool>("rtl");
  QTest::addColumn<QPoint>("angle");
  QTest::addColumn<QPoint>("pixels");
  QTest::addColumn<bool>("precise");
  QTest::addColumn<bool>("inverted");
  QTest::newRow("vertical-notch") << false << QPoint(0, -120) << QPoint() << false << false;
  QTest::newRow("cocoa-estimated-pixels")
      << false << QPoint(0, -120) << QPoint(0, -10) << false << false;
  QTest::newRow("cocoa-natural-scrolling")
      << false << QPoint(0, -120) << QPoint(0, -10) << false << true;
  QTest::newRow("horizontal-notch") << false << QPoint(-120, 0) << QPoint() << false << false;
  QTest::newRow("rtl-horizontal-notch") << true << QPoint(120, 0) << QPoint() << false << false;
  QTest::newRow("precise-horizontal") << false << QPoint(-80, 0) << QPoint(-40, 0) << true << false;
  QTest::newRow("precise-vertical") << false << QPoint(0, -80) << QPoint(0, -40) << true << false;
  QTest::newRow("rtl-precise-horizontal") << true << QPoint(80, 0) << QPoint(40, 0) << true << true;
}

void TestViewSplit2ReloadMenu::testTabWheelScrolling() {
  QFETCH(bool, rtl);
  QFETCH(QPoint, angle);
  QFETCH(QPoint, pixels);
  QFETCH(bool, precise);
  QFETCH(bool, inverted);
  NoTabWheelStyle style;
  ServiceLocator services;
  ViewSplit2 split(services, QStringLiteral("wheel-test"));
  auto *bar = split.tabBar();
  bar->setStyle(&style);
  split.setLayoutDirection(rtl ? Qt::RightToLeft : Qt::LeftToRight);
  populateTabs(split);
  auto *forward = bar->findChild<QToolButton *>(QStringLiteral("ScrollRightButton"));
  auto *backward = bar->findChild<QToolButton *>(QStringLiteral("ScrollLeftButton"));
  QVERIFY(forward && backward);
  QTRY_VERIFY(forward->isVisible() && forward->isEnabled());
  const auto initial = bar->tabRect(0);
  QSignalSpy selection(bar, &QTabBar::currentChanged);

  sendTabWheel(bar, angle, pixels, precise, inverted);
  const auto scrolled = bar->tabRect(0);
  QVERIFY(rtl ? scrolled.x() > initial.x() : scrolled.x() < initial.x());
  sendTabWheel(bar, -angle, -pixels, precise, inverted);
  QCOMPARE(bar->tabRect(0), initial);

  for (int i = 0; i < 20; ++i) {
    sendTabWheel(bar, angle, pixels, precise, inverted);
  }
  QVERIFY(!forward->isEnabled());
  const auto end = bar->tabRect(bar->count() - 1);
  QVERIFY(bar->rect().contains(end.center()));
  sendTabWheel(bar, angle, pixels, precise, inverted);
  QCOMPARE(bar->tabRect(bar->count() - 1), end);
  for (int i = 0; i < 20; ++i) {
    sendTabWheel(bar, -angle, -pixels, precise, inverted);
  }
  QCOMPARE(bar->tabRect(0), initial);
  QCOMPARE(bar->currentIndex(), 0);
  QCOMPARE(selection.count(), 0);
}

void TestViewSplit2ReloadMenu::testTabWheelAccumulation() {
  ServiceLocator services;
  ViewSplit2 split(services, QStringLiteral("wheel-accumulation"));
  populateTabs(split);
  auto *bar = split.tabBar();
  auto *forward = bar->findChild<QToolButton *>(QStringLiteral("ScrollRightButton"));
  QVERIFY(forward);
  QTRY_VERIFY(forward->isVisible() && forward->isEnabled());
  const auto initial = bar->tabRect(0);
  QSignalSpy selection(bar, &QTabBar::currentChanged);
  sendTabWheel(bar, QPoint(0, -60));
  QCOMPARE(bar->tabRect(0), initial);
  sendTabWheel(bar, QPoint(0, -60));
  QVERIFY(bar->tabRect(0).x() < initial.x());
  sendTabWheel(bar, QPoint(0, 120));
  QCOMPARE(bar->tabRect(0), initial);

  sendTabWheel(bar, QPoint(0, -60));
  sendTabWheel(bar, {}, QPoint(0, -20), true, false, Qt::ScrollBegin);
  QCOMPARE(bar->tabRect(0), initial);
  sendTabWheel(bar, {}, QPoint(0, -20), true, false, Qt::ScrollMomentum);
  QVERIFY(bar->tabRect(0).x() < initial.x());
  const auto scrolled = bar->tabRect(0);
  sendTabWheel(bar, {}, QPoint(0, -20), true);
  sendTabWheel(bar, {}, QPoint(0, 20), true);
  QCOMPARE(bar->tabRect(0), scrolled);
  sendTabWheel(bar, {}, QPoint(0, 20), true);
  QCOMPARE(bar->tabRect(0), initial);
  sendTabWheel(bar, {}, QPoint(0, -20), true);
  sendTabWheel(bar, {}, {}, true, false, Qt::ScrollEnd);
  sendTabWheel(bar, {}, QPoint(0, -20), true);
  QCOMPARE(bar->tabRect(0), initial);
  sendTabWheel(bar, {}, QPoint(0, -40), true, false, Qt::ScrollBegin);
  QVERIFY(bar->tabRect(0).x() < initial.x());

  while (split.count() > 1) {
    auto *page = split.widget(split.count() - 1);
    split.removeTab(split.count() - 1);
    delete page;
  }
  QTRY_VERIFY(!forward->isVisible());
  const auto fitting = bar->tabRect(0);
  sendTabWheel(bar, QPoint(0, -120));
  QCOMPARE(bar->tabRect(0), fitting);
  QCOMPARE(bar->currentIndex(), 0);
  QCOMPARE(selection.count(), 0);
}

void TestViewSplit2ReloadMenu::testPinTabContextMenuAndButton() {
  class CloseSideProxyStyle : public QProxyStyle {
  public:
    explicit CloseSideProxyStyle(QTabBar::ButtonPosition p_side) : m_side(p_side) {}
    int styleHint(StyleHint p_hint, const QStyleOption *p_opt, const QWidget *p_widget,
                  QStyleHintReturn *p_ret) const override {
      if (p_hint == SH_TabBar_CloseButtonPosition) {
        return static_cast<int>(m_side);
      }
      return QProxyStyle::styleHint(p_hint, p_opt, p_widget, p_ret);
    }

  private:
    QTabBar::ButtonPosition m_side;
  };

  for (const auto closeSide : {QTabBar::RightSide, QTabBar::LeftSide}) {
    const auto pinSide = closeSide == QTabBar::RightSide ? QTabBar::LeftSide : QTabBar::RightSide;

    ViewSplit2 split(m_services, QStringLiteral("pin-ui-test"));
    CloseSideProxyStyle proxyStyle(closeSide);
    split.setStyle(&proxyStyle);
    split.tabBar()->setStyle(&proxyStyle);

    const QString suffix =
        closeSide == QTabBar::RightSide ? QStringLiteral("r") : QStringLiteral("l");
    const QString fileA = QStringLiteral("pin_a_%1.md").arg(suffix);
    const QString fileB = QStringLiteral("pin_b_%1.md").arg(suffix);
    m_notebookService->createFile(m_notebookId, QString(), fileA);
    m_notebookService->createFile(m_notebookId, QString(), fileB);
    auto *w0 = new TestViewWindow2(m_services, openBuffer(fileA));
    auto *w1 = new TestViewWindow2(m_services, openBuffer(fileB));
    split.addViewWindow(w0);
    split.addViewWindow(w1);
    split.resize(640, 320);
    split.show();
    QVERIFY(QTest::qWaitForWindowExposed(&split));

    QSignalSpy pinSpy(&split, &ViewSplit2::viewWindowPinRequested);

    // Trigger "Pin Tab" from the context menu on tab 1.
    QTimer menuTimer;
    menuTimer.setSingleShot(true);
    bool sawPinAction = false;
    bool closeTabEnabledWhenUnpinned = false;
    connect(&menuTimer, &QTimer::timeout, &split, [&]() {
      for (auto *widget : QApplication::topLevelWidgets()) {
        auto *menu = qobject_cast<QMenu *>(widget);
        if (!menu || !menu->isVisible()) {
          continue;
        }
        for (auto *act : menu->actions()) {
          const QString text = act->text().remove(QLatin1Char('&'));
          if (text == QLatin1String("Pin Tab")) {
            sawPinAction = true;
            act->trigger();
          } else if (text == QLatin1String("Close Tab") ||
                     text.startsWith(QLatin1String("Close Tab\t"))) {
            closeTabEnabledWhenUnpinned = act->isEnabled();
          }
        }
        menu->close();
        break;
      }
    });
    menuTimer.start(20);
    emit split.tabBar()->customContextMenuRequested(split.tabBar()->tabRect(1).center());
    QVERIFY(sawPinAction);
    QVERIFY(closeTabEnabledWhenUnpinned);
    QCOMPARE(pinSpy.count(), 1);
    QCOMPARE(pinSpy.at(0).at(1).value<ViewWindow2 *>(), w1);
    QCOMPARE(pinSpy.at(0).at(2).toBool(), true);

    // Apply pin: w1 moves to index 0, native close button hidden, pin button shown on opposite
    // side.
    split.setViewWindowPinned(w1, true);
    QCOMPARE(split.indexOf(w1), 0);
    QVERIFY(w1->isPinned());
    auto *closeBtn = split.tabBar()->tabButton(0, closeSide);
    QVERIFY(closeBtn);
    QVERIFY(!closeBtn->isVisible());
    QCOMPARE(closeBtn->width(), 0);
    auto *pinBtn = qobject_cast<QToolButton *>(split.tabBar()->tabButton(0, pinSide));
    QVERIFY(pinBtn);
    QCOMPARE(pinBtn->toolTip(), QStringLiteral("Unpin Tab"));
    const QPointer<QToolButton> firstPinBtn(pinBtn);

    // Context menu on pinned tab 0 shows "Unpin Tab", disables "Close Tab" and "Close Tabs To The
    // Left", and enables "Close Tabs To The Right" (because w0 at index 1 is unpinned).
    bool sawUnpinAction = false;
    bool closeTabEnabledWhenPinned = true;
    bool closeLeftEnabled = true;
    bool closeRightEnabled = false;
    QTimer pinnedMenuTimer;
    pinnedMenuTimer.setSingleShot(true);
    connect(&pinnedMenuTimer, &QTimer::timeout, &split, [&]() {
      for (auto *widget : QApplication::topLevelWidgets()) {
        auto *menu = qobject_cast<QMenu *>(widget);
        if (!menu || !menu->isVisible()) {
          continue;
        }
        for (auto *act : menu->actions()) {
          const QString text = act->text().remove(QLatin1Char('&'));
          if (text == QLatin1String("Unpin Tab")) {
            sawUnpinAction = true;
          } else if (text.startsWith(QLatin1String("Close Tab\t")) ||
                     text == QLatin1String("Close Tab")) {
            closeTabEnabledWhenPinned = act->isEnabled();
          } else if (text.startsWith(QLatin1String("Close Tabs To The Left"))) {
            closeLeftEnabled = act->isEnabled();
          } else if (text.startsWith(QLatin1String("Close Tabs To The Right"))) {
            closeRightEnabled = act->isEnabled();
          }
        }
        menu->close();
        break;
      }
    });
    pinnedMenuTimer.start(20);
    emit split.tabBar()->customContextMenuRequested(split.tabBar()->tabRect(0).center());
    QVERIFY(sawUnpinAction);
    QVERIFY(!closeTabEnabledWhenPinned);
    QVERIFY(!closeLeftEnabled);
    QVERIFY(closeRightEnabled);

    // Clicking the pin button requests unpin.
    pinSpy.clear();
    pinBtn->click();
    QCOMPARE(pinSpy.count(), 1);
    QCOMPARE(pinSpy.at(0).at(1).value<ViewWindow2 *>(), w1);
    QCOMPARE(pinSpy.at(0).at(2).toBool(), false);

    // Unpin destroys the custom pin button (no leak) and restores the native close button.
    split.setViewWindowPinned(w1, false);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(firstPinBtn.isNull());
    QVERIFY(!split.tabBar()->tabButton(split.indexOf(w1), pinSide));
    QVERIFY(closeBtn->isVisible());
    QVERIFY(closeBtn->width() > 0);

    // Repeated pin/unpin cycle still works cleanly without leaking buttons.
    split.setViewWindowPinned(w1, true);
    QPointer<QToolButton> secondPinBtn(
        qobject_cast<QToolButton *>(split.tabBar()->tabButton(split.indexOf(w1), pinSide)));
    QVERIFY(secondPinBtn);
    split.setViewWindowPinned(w1, false);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(secondPinBtn.isNull());
  }
}

void TestViewSplit2ReloadMenu::testPinTabOrderingDragAndCloseProtection() {
  ViewSplit2 split(m_services, QStringLiteral("pin-order-test"));
  for (int i = 0; i < 4; ++i) {
    m_notebookService->createFile(m_notebookId, QString(), QStringLiteral("ord_%1.md").arg(i));
  }
  auto *w0 = new TestViewWindow2(m_services, openBuffer(QStringLiteral("ord_0.md")));
  auto *w1 = new TestViewWindow2(m_services, openBuffer(QStringLiteral("ord_1.md")));
  auto *w2 = new TestViewWindow2(m_services, openBuffer(QStringLiteral("ord_2.md")));
  auto *w3 = new TestViewWindow2(m_services, openBuffer(QStringLiteral("ord_3.md")));
  split.addViewWindow(w0);
  split.addViewWindow(w1);
  split.addViewWindow(w2);
  split.addViewWindow(w3);
  split.resize(640, 320);
  split.show();
  QVERIFY(QTest::qWaitForWindowExposed(&split));

  // Pin w2 then w3 -> order becomes [w2, w3, w0, w1].
  split.setViewWindowPinned(w2, true);
  split.setViewWindowPinned(w3, true);
  QCOMPARE(split.pinnedTabCount(), 2);
  QCOMPARE(split.indexOf(w2), 0);
  QCOMPARE(split.indexOf(w3), 1);
  QCOMPARE(split.indexOf(w0), 2);
  QCOMPARE(split.indexOf(w1), 3);

  // Programmatic boundary-crossing moveTab normalizes immediately in both directions.
  split.tabBar()->moveTab(0, 3); // Pinned w2 moved into unpinned region -> snaps to index 1.
  QCOMPARE(split.indexOf(w3), 0);
  QCOMPARE(split.indexOf(w2), 1);
  QCOMPARE(split.indexOf(w0), 2);
  QCOMPARE(split.indexOf(w1), 3);

  split.tabBar()->moveTab(3, 0); // Unpinned w1 moved into pinned region -> snaps to index 2.
  QCOMPARE(split.indexOf(w3), 0);
  QCOMPARE(split.indexOf(w2), 1);
  QCOMPARE(split.indexOf(w1), 2);
  QCOMPARE(split.indexOf(w0), 3);

  // Simulated mouse drag crossing boundary defers normalization until after release
  // (including release outside the tab strip), preserves selection, and emits final order once.
  split.setCurrentViewWindow(w2);
  QSignalSpy orderSpy(&split, &ViewSplit2::bufferOrderChanged);
  auto *bar = split.tabBar();
  const QPoint pressPos = bar->tabRect(1).center();
  QMouseEvent pressEvt(QEvent::MouseButtonPress, pressPos, bar->mapToGlobal(pressPos),
                       Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QCoreApplication::sendEvent(bar, &pressEvt);
  bar->moveTab(1, 3);
  QCOMPARE(orderSpy.count(), 0); // Deferred while drag is active.
  const QPoint outsidePos(-50, -50);
  QMouseEvent releaseEvt(QEvent::MouseButtonRelease, outsidePos, bar->mapToGlobal(outsidePos),
                         Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QCoreApplication::sendEvent(bar, &releaseEvt);
  QTRY_COMPARE(orderSpy.count(), 1);
  QCOMPARE(split.indexOf(w3), 0);
  QCOMPARE(split.indexOf(w2), 1);
  QCOMPARE(split.getCurrentViewWindow(), w2);

  // Subsequent drag inside pinned group still works cleanly.
  orderSpy.clear();
  QMouseEvent pressEvt2(QEvent::MouseButtonPress, bar->tabRect(0).center(),
                        bar->mapToGlobal(bar->tabRect(0).center()), Qt::LeftButton, Qt::LeftButton,
                        Qt::NoModifier);
  QCoreApplication::sendEvent(bar, &pressEvt2);
  bar->moveTab(0, 1);
  QMouseEvent releaseEvt2(QEvent::MouseButtonRelease, bar->tabRect(1).center(),
                          bar->mapToGlobal(bar->tabRect(1).center()), Qt::LeftButton, Qt::NoButton,
                          Qt::NoModifier);
  QCoreApplication::sendEvent(bar, &releaseEvt2);
  QTRY_COMPARE(orderSpy.count(), 1);
  QCOMPARE(split.indexOf(w2), 0);
  QCOMPARE(split.indexOf(w3), 1);

  // Close protection: middle-click, double-click, and tabCloseRequested ignore pinned tabs.
  QSignalSpy closeSpy(&split, &ViewSplit2::viewWindowCloseRequested);
  const QPoint pinnedCenter = bar->tabRect(0).center();
  QMouseEvent midEvt(QEvent::MouseButtonRelease, pinnedCenter, bar->mapToGlobal(pinnedCenter),
                     Qt::MiddleButton, Qt::NoButton, Qt::NoModifier);
  QCoreApplication::sendEvent(bar, &midEvt);
  QMouseEvent dblEvt(QEvent::MouseButtonDblClick, pinnedCenter, bar->mapToGlobal(pinnedCenter),
                     Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QCoreApplication::sendEvent(bar, &dblEvt);
  emit split.tabCloseRequested(0);
  QCOMPARE(closeSpy.count(), 0);

  // Unpinned tab still emits viewWindowCloseRequested on middle-click.
  const QPoint unpinnedCenter = bar->tabRect(2).center();
  QMouseEvent midUnpinned(QEvent::MouseButtonRelease, unpinnedCenter,
                          bar->mapToGlobal(unpinnedCenter), Qt::MiddleButton, Qt::NoButton,
                          Qt::NoModifier);
  QCoreApplication::sendEvent(bar, &midUnpinned);
  QCOMPARE(closeSpy.count(), 1);
  QCOMPARE(closeSpy.at(0).at(0).value<ViewWindow2 *>(), w1);

  // Unpinning w2 moves it to index 1 (start of unpinned group).
  split.setViewWindowPinned(w2, false);
  QCOMPARE(split.pinnedTabCount(), 1);
  QCOMPARE(split.indexOf(w3), 0);
  QCOMPARE(split.indexOf(w2), 1);

  // Detached split clears pinned state on addViewWindow.
  ViewSplit2 detachedSplit(m_services, QStringLiteral("pin-detached-test"), nullptr, true);
  split.takeViewWindow(w3);
  QVERIFY(w3->isPinned());
  detachedSplit.addViewWindow(w3);
  QVERIFY(!w3->isPinned());
  detachedSplit.setViewWindowPinned(w3, true);
  QVERIFY(!w3->isPinned());
}

} // namespace tests

QTEST_MAIN(tests::TestViewSplit2ReloadMenu)
#include "test_viewsplit2_reload_menu.moc"
