#include <QApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QtTest>

#include <widgets/dialogs/linkinsertdialog.h>
#include <widgets/locationinputwithbrowsebutton.h>

using namespace vnotex;

namespace {

QFileDialog *findActiveFileDialog() {
  for (QWidget *w : QApplication::topLevelWidgets()) {
    if (auto *dlg = qobject_cast<QFileDialog *>(w)) {
      if (dlg->isVisible()) {
        return dlg;
      }
    }
  }
  return nullptr;
}

struct DialogCapture {
  bool opened = false;
  QFileDialog::FileMode fileMode = QFileDialog::AnyFile;
  QString windowTitle;
  QString directory;
  QStringList nameFilters;
};

// RAII timer helper that intercepts a modal non-native QFileDialog, captures its
// configuration, optionally selects a path and accepts, or rejects it. Destroying
// this guard automatically stops and destroys the timer.
class ScopedDialogInterceptor {
public:
  ScopedDialogInterceptor(DialogCapture *p_capture, const QString &p_selectPath, bool p_accept) {
    m_timer.setInterval(10);
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer,
                     [this, p_capture, p_selectPath, p_accept]() {
                       ++m_attempts;
                       auto *dlg = findActiveFileDialog();
                       if (!dlg) {
                         if (m_attempts > 200) {
                           m_timer.stop();
                         }
                         return;
                       }

                       m_timer.stop();
                       p_capture->opened = true;
                       p_capture->fileMode = dlg->fileMode();
                       p_capture->windowTitle = dlg->windowTitle();
                       p_capture->directory = dlg->directory().absolutePath();
                       p_capture->nameFilters = dlg->nameFilters();

                       if (p_accept) {
                         if (!p_selectPath.isEmpty()) {
                           dlg->selectFile(p_selectPath);
                         }
                         static_cast<QDialog *>(dlg)->accept();
                       } else {
                         dlg->reject();
                       }
                     });
    m_timer.start();
  }

  ~ScopedDialogInterceptor() { m_timer.stop(); }

private:
  QTimer m_timer;
  int m_attempts = 0;
};
} // namespace

class TestLocationInputWithBrowseButton : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void testDefaultAndNoneEmitClickedWithoutMenu();
  void testSingleFileBrowse();
  void testSingleFolderBrowse();
  void testCombinedFileAndFolderMenu();
  void testModeTransitionsAndRepeatedSetBrowseType();
  void testCancelPreservesTextAndSelectionUpdatesCache();
  void testNonExistentUrlDoesNotOverwriteBrowseCache();
  void testLinkInsertDialogBrowseFocusAndMnemonic();
};
void TestLocationInputWithBrowseButton::initTestCase() {
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
}

void TestLocationInputWithBrowseButton::testDefaultAndNoneEmitClickedWithoutMenu() {
  LocationInputWithBrowseButton widget;
  QCOMPARE(widget.browseType(),
           LocationInputWithBrowseButton::BrowseTypes(LocationInputWithBrowseButton::None));

  auto *btn = widget.findChild<QPushButton *>();
  QVERIFY(btn);
  QVERIFY(!btn->menu());

  QSignalSpy clickedSpy(&widget, &LocationInputWithBrowseButton::clicked);
  btn->click();
  QCOMPARE(clickedSpy.count(), 1);

  widget.setBrowseType(LocationInputWithBrowseButton::None);
  QCOMPARE(widget.browseType(),
           LocationInputWithBrowseButton::BrowseTypes(LocationInputWithBrowseButton::None));
  QVERIFY(!btn->menu());
  btn->click();
  QCOMPARE(clickedSpy.count(), 2);
}

void TestLocationInputWithBrowseButton::testSingleFileBrowse() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString filePath = tempDir.filePath(QStringLiteral("sample.txt"));
  {
    QFile f(filePath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("hello");
  }

  LocationInputWithBrowseButton widget(nullptr, tempDir.path());
  widget.setBrowseType(LocationInputWithBrowseButton::File, QStringLiteral("Pick File"),
                       QStringLiteral("Text Files (*.txt)"));
  QCOMPARE(widget.browseType(),
           LocationInputWithBrowseButton::BrowseTypes(LocationInputWithBrowseButton::File));

  auto *btn = widget.findChild<QPushButton *>();
  QVERIFY(btn);
  QVERIFY(!btn->menu());

  QSignalSpy clickedSpy(&widget, &LocationInputWithBrowseButton::clicked);
  DialogCapture capture;
  ScopedDialogInterceptor interceptor(&capture, filePath, true);
  btn->click();

  QVERIFY(capture.opened);
  QCOMPARE(capture.fileMode, QFileDialog::ExistingFile);
  QCOMPARE(capture.windowTitle, QStringLiteral("Pick File"));
  QCOMPARE(QDir::cleanPath(capture.directory), QDir::cleanPath(tempDir.path()));
  QVERIFY(capture.nameFilters.contains(QStringLiteral("Text Files (*.txt)")));
  QCOMPARE(QDir::cleanPath(widget.text()), QDir::cleanPath(filePath));
  QCOMPARE(clickedSpy.count(), 0);
}

void TestLocationInputWithBrowseButton::testSingleFolderBrowse() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString subDir = tempDir.filePath(QStringLiteral("sub"));
  QVERIFY(QDir().mkpath(subDir));

  LocationInputWithBrowseButton widget(nullptr, tempDir.path());
  widget.setBrowseType(LocationInputWithBrowseButton::Folder, QStringLiteral("Pick Folder"));
  QCOMPARE(widget.browseType(),
           LocationInputWithBrowseButton::BrowseTypes(LocationInputWithBrowseButton::Folder));

  auto *btn = widget.findChild<QPushButton *>();
  QVERIFY(btn);
  QVERIFY(!btn->menu());

  QSignalSpy clickedSpy(&widget, &LocationInputWithBrowseButton::clicked);
  DialogCapture capture;
  ScopedDialogInterceptor interceptor(&capture, subDir, true);
  btn->click();

  QVERIFY(capture.opened);
  QCOMPARE(capture.fileMode, QFileDialog::Directory);
  QCOMPARE(capture.windowTitle, QStringLiteral("Pick Folder"));
  QCOMPARE(QDir::cleanPath(widget.text()), QDir::cleanPath(subDir));
  QCOMPARE(clickedSpy.count(), 0);
}

void TestLocationInputWithBrowseButton::testCombinedFileAndFolderMenu() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString filePath = tempDir.filePath(QStringLiteral("note.md"));
  {
    QFile f(filePath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("# title");
  }
  const QString subDir = tempDir.filePath(QStringLiteral("folder"));
  QVERIFY(QDir().mkpath(subDir));

  LocationInputWithBrowseButton widget(nullptr, tempDir.path());
  const auto both = LocationInputWithBrowseButton::File | LocationInputWithBrowseButton::Folder;
  widget.setBrowseType(both, QStringLiteral("Pick Target"), QStringLiteral("Markdown (*.md)"));
  QCOMPARE(widget.browseType(), both);

  auto *btn = widget.findChild<QPushButton *>();
  QVERIFY(btn);
  QMenu *menu = btn->menu();
  QVERIFY(menu);
  QCOMPARE(menu->actions().size(), 2);

  QSignalSpy clickedSpy(&widget, &LocationInputWithBrowseButton::clicked);

  // Trigger File action.
  {
    DialogCapture capture;
    ScopedDialogInterceptor interceptor(&capture, filePath, true);
    menu->actions().at(0)->trigger();

    QVERIFY(capture.opened);
    QCOMPARE(capture.fileMode, QFileDialog::ExistingFile);
    QCOMPARE(capture.windowTitle, QStringLiteral("Pick Target"));
    QVERIFY(capture.nameFilters.contains(QStringLiteral("Markdown (*.md)")));
    QCOMPARE(QDir::cleanPath(widget.text()), QDir::cleanPath(filePath));
  }

  // Trigger Folder action.
  {
    DialogCapture capture;
    ScopedDialogInterceptor interceptor(&capture, subDir, true);
    menu->actions().at(1)->trigger();

    QVERIFY(capture.opened);
    QCOMPARE(capture.fileMode, QFileDialog::Directory);
    QCOMPARE(capture.windowTitle, QStringLiteral("Pick Target"));
    QCOMPARE(QDir::cleanPath(widget.text()), QDir::cleanPath(subDir));
  }

  QCOMPARE(clickedSpy.count(), 0);
}

void TestLocationInputWithBrowseButton::testModeTransitionsAndRepeatedSetBrowseType() {
  LocationInputWithBrowseButton widget;
  auto *btn = widget.findChild<QPushButton *>();
  QVERIFY(btn);

  const auto both = LocationInputWithBrowseButton::File | LocationInputWithBrowseButton::Folder;

  // Repeated combined calls must not duplicate actions.
  widget.setBrowseType(both, QStringLiteral("First"));
  QVERIFY(btn->menu());
  QCOMPARE(btn->menu()->actions().size(), 2);

  widget.setBrowseType(both, QStringLiteral("Second"));
  QVERIFY(btn->menu());
  QCOMPARE(btn->menu()->actions().size(), 2);

  // Transition to File detaches menu.
  widget.setBrowseType(LocationInputWithBrowseButton::File);
  QVERIFY(!btn->menu());

  // Transition back to combined reattaches menu with 2 actions.
  widget.setBrowseType(both);
  QVERIFY(btn->menu());
  QCOMPARE(btn->menu()->actions().size(), 2);

  // Transition to Folder detaches menu.
  widget.setBrowseType(LocationInputWithBrowseButton::Folder);
  QVERIFY(!btn->menu());

  // Transition to None detaches menu and restores clicked() emission.
  widget.setBrowseType(both);
  QVERIFY(btn->menu());
  widget.setBrowseType(LocationInputWithBrowseButton::None);
  QVERIFY(!btn->menu());

  QSignalSpy clickedSpy(&widget, &LocationInputWithBrowseButton::clicked);
  btn->click();
  QCOMPARE(clickedSpy.count(), 1);
}

void TestLocationInputWithBrowseButton::testCancelPreservesTextAndSelectionUpdatesCache() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString subDir = tempDir.filePath(QStringLiteral("cached"));
  QVERIFY(QDir().mkpath(subDir));
  const QString filePath = QDir(subDir).filePath(QStringLiteral("item.txt"));
  {
    QFile f(filePath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("x");
  }

  // Cancel preserves existing text.
  LocationInputWithBrowseButton widget(nullptr, tempDir.path());
  widget.setText(QStringLiteral("existing/path"));
  widget.setBrowseType(LocationInputWithBrowseButton::File, QStringLiteral("Cancel Test"));

  auto *btn = widget.findChild<QPushButton *>();
  QVERIFY(btn);
  {
    DialogCapture capture;
    ScopedDialogInterceptor interceptor(&capture, QString(), false);
    btn->click();
    QVERIFY(capture.opened);
    QCOMPARE(widget.text(), QStringLiteral("existing/path"));
  }

  // Successful selection updates static s_lastBrowsePath used by subsequent widgets without
  // defaultPath.
  {
    DialogCapture capture;
    ScopedDialogInterceptor interceptor(&capture, filePath, true);
    btn->click();
    QVERIFY(capture.opened);
    QCOMPARE(QDir::cleanPath(widget.text()), QDir::cleanPath(filePath));
  }

  LocationInputWithBrowseButton secondWidget;
  secondWidget.setBrowseType(LocationInputWithBrowseButton::File, QStringLiteral("Cache Check"));
  auto *secondBtn = secondWidget.findChild<QPushButton *>();
  QVERIFY(secondBtn);
  {
    DialogCapture capture;
    ScopedDialogInterceptor interceptor(&capture, QString(), false);
    secondBtn->click();
    QVERIFY(capture.opened);
    QCOMPARE(QDir::cleanPath(capture.directory), QDir::cleanPath(subDir));
  }
}

void TestLocationInputWithBrowseButton::testNonExistentUrlDoesNotOverwriteBrowseCache() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString subDir = tempDir.filePath(QStringLiteral("keep_cache"));
  QVERIFY(QDir().mkpath(subDir));

  LocationInputWithBrowseButton seed;
  seed.setText(subDir);

  // Setting an HTTP URL must not clobber s_lastBrowsePath.
  LocationInputWithBrowseButton urlWidget;
  urlWidget.setText(QStringLiteral("https://example.com/path/to/page"));
  urlWidget.setBrowseType(LocationInputWithBrowseButton::File, QStringLiteral("URL Cache Check"));

  auto *btn = urlWidget.findChild<QPushButton *>();
  QVERIFY(btn);
  DialogCapture capture;
  ScopedDialogInterceptor interceptor(&capture, QString(), false);
  btn->click();

  QVERIFY(capture.opened);
  QCOMPARE(QDir::cleanPath(capture.directory), QDir::cleanPath(subDir));
}

void TestLocationInputWithBrowseButton::testLinkInsertDialogBrowseFocusAndMnemonic() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString filePath = tempDir.filePath(QStringLiteral("doc.md"));
  {
    QFile f(filePath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("hello");
  }
  const QString subDir = tempDir.filePath(QStringLiteral("sub folder"));
  QVERIFY(QDir().mkpath(subDir));

  // Seed browse cache so dialogs open in tempDir.
  LocationInputWithBrowseButton seeder;
  seeder.setText(tempDir.path());

  // 1. Standard mode: File | Folder browse menu updates URL, auto-completes text, enables OK.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    QVERIFY(urlInput);
    QCOMPARE(urlInput->browseType(),
             LocationInputWithBrowseButton::File | LocationInputWithBrowseButton::Folder);

    auto *browseBtn = urlInput->findChild<QPushButton *>();
    QVERIFY(browseBtn);
    QMenu *menu = browseBtn->menu();
    QVERIFY(menu);
    QCOMPARE(menu->actions().size(), 2);

    auto *okBtn = dialog.getDialogButtonBox()->button(QDialogButtonBox::Ok);
    QVERIFY(okBtn);
    QVERIFY(!okBtn->isEnabled());

    // Select a file via menu action 0.
    {
      DialogCapture capture;
      ScopedDialogInterceptor interceptor(&capture, filePath, true);
      menu->actions().at(0)->trigger();
      QVERIFY(capture.opened);
      QCOMPARE(capture.fileMode, QFileDialog::ExistingFile);
    }
    QCOMPARE(dialog.getLinkUrl(), QUrl::fromLocalFile(filePath).toString(QUrl::EncodeSpaces));
    QCOMPARE(dialog.getLinkText(), QStringLiteral("doc.md"));
    QVERIFY(okBtn->isEnabled());

    // Cancel preserves current URL.
    const QString prevUrl = dialog.getLinkUrl();
    {
      DialogCapture capture;
      ScopedDialogInterceptor interceptor(&capture, QString(), false);
      menu->actions().at(1)->trigger();
      QVERIFY(capture.opened);
      QCOMPARE(capture.fileMode, QFileDialog::Directory);
    }
    QCOMPARE(dialog.getLinkUrl(), prevUrl);

    // Select a folder via menu action 1.
    {
      DialogCapture capture;
      ScopedDialogInterceptor interceptor(&capture, subDir, true);
      menu->actions().at(1)->trigger();
      QVERIFY(capture.opened);
      QCOMPARE(capture.fileMode, QFileDialog::Directory);
    }
    QCOMPARE(dialog.getLinkUrl(), QUrl::fromLocalFile(subDir).toString(QUrl::EncodeSpaces));

    // Verify label buddy, focus proxy, and focus policy are wired to the internal QLineEdit.
    auto *urlLineEdit = urlInput->findChild<QLineEdit *>();
    QVERIFY(urlLineEdit);
    QCOMPARE(urlInput->focusProxy(), urlLineEdit);
    QCOMPARE(urlInput->focusPolicy(), urlLineEdit->focusPolicy());
    auto *formLayout = dialog.findChild<QFormLayout *>();
    QVERIFY(formLayout);
    auto *urlLabel = qobject_cast<QLabel *>(formLayout->labelForField(urlInput));
    QVERIFY(urlLabel);
    QCOMPARE(urlLabel->buddy(), urlInput);

#if !defined(Q_OS_MACOS)
    // Automatic label mnemonics are disabled by default on macOS.
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QVERIFY(!urlLineEdit->hasFocus());
    QTest::keyClick(&dialog, Qt::Key_U, Qt::AltModifier);
    QTRY_VERIFY(urlLineEdit->hasFocus());
#endif
  }

  // 2. URL-only mode: showing focuses and selects all text in the internal QLineEdit.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(),
                            QStringLiteral("https://example.com"), true);
    dialog.setUrlOnly(true);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    QVERIFY(urlInput);
    auto *urlLineEdit = urlInput->findChild<QLineEdit *>();
    QVERIFY(urlLineEdit);
    QTRY_VERIFY(urlLineEdit->hasFocus());
    QCOMPARE(urlLineEdit->selectedText(), QStringLiteral("https://example.com"));
  }
}

QTEST_MAIN(TestLocationInputWithBrowseButton)
#include "test_locationinputwithbrowsebutton.moc"
