#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <QtTest>

#include <QMessageBox>
#include <atomic>
#include <condition_variable>
#include <core/fileopensettings.h>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/searchcoreservice.h>
#include <core/services/searchservice.h>
#include <mutex>
#include <utils/fileoutlineextractor.h>
#include <vtextedit/typstruntime.h>
#include <vxcore/vxcore.h>
#include <widgets/dialogs/linkinsertdialog.h>
#include <widgets/locationinputsearchhelper.h>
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
                         if (m_attempts > 1000) {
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
                           if (auto *focused = dlg->focusWidget()) {
                             focused->clearFocus();
                           }
                           if (dlg->fileMode() == QFileDialog::Directory) {
                             dlg->setDirectory(p_selectPath);
                           } else {
                             dlg->selectFile(p_selectPath);
                           }
                           const QString expected = QDir::cleanPath(p_selectPath);
                           bool matched = false;
                           for (const QString &selected : dlg->selectedFiles()) {
                             if (QDir::cleanPath(selected) == expected) {
                               matched = true;
                               break;
                             }
                           }
                           if (!matched) {
                             p_capture->opened = false;
                             dlg->reject();
                             return;
                           }
                         }
                         dlg->QDialog::accept();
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

struct SearchTestFixture {
  VxCoreContextHandle ctx = nullptr;
  NotebookCoreService *notebookSvc = nullptr;
  SearchCoreService *searchCoreSvc = nullptr;
  SearchService *searchSvc = nullptr;
  ServiceLocator services;
  QTemporaryDir tempDir;
  QString nb1Id;
  QString nb1Root;
  QString nb2Id;
  QString nb2Root;
  QString dupNbId;
  QString dupNbRoot;

  bool init() {
    vxcore_set_test_mode(1);
    if (vxcore_context_create("{}", &ctx) != VXCORE_OK || !ctx) {
      return false;
    }
    if (!tempDir.isValid()) {
      return false;
    }

    notebookSvc = new NotebookCoreService(ctx);
    searchCoreSvc = new SearchCoreService(ctx);
    searchSvc = new SearchService(searchCoreSvc);
    services.registerService<NotebookCoreService>(notebookSvc);
    services.registerService<SearchCoreService>(searchCoreSvc);
    services.registerService<SearchService>(searchSvc);

    const QJsonArray existingNotebooks = notebookSvc->listNotebooks();
    for (const QJsonValue &val : existingNotebooks) {
      const QString existingId = val.toObject().value(QStringLiteral("id")).toString();
      if (!existingId.isEmpty()) {
        notebookSvc->closeNotebook(existingId);
      }
    }

    nb1Root = tempDir.filePath(QStringLiteral("nb_alpha"));
    QDir().mkpath(nb1Root);
    nb1Id = notebookSvc->createNotebook(nb1Root, QStringLiteral(R"({"name":"Alpha Notes"})"),
                                        NotebookType::Bundled);
    if (nb1Id.isEmpty()) {
      return false;
    }
    notebookSvc->createFolder(nb1Id, QString(), QStringLiteral("docs"));
    notebookSvc->createFolder(nb1Id, QStringLiteral("docs"), QStringLiteral("guide_dir"));
    notebookSvc->createFile(nb1Id, QStringLiteral("docs"), QStringLiteral("guide.md"));
    notebookSvc->createFile(nb1Id, QStringLiteral("docs"), QStringLiteral("my note #1.md"));
    notebookSvc->createFile(nb1Id, QString(), QStringLiteral("root_note.md"));

    nb2Root = tempDir.filePath(QStringLiteral("nb_beta"));
    QDir().mkpath(nb2Root);
    nb2Id = notebookSvc->createNotebook(nb2Root, QStringLiteral(R"({"name":"Second Notebook"})"),
                                        NotebookType::Bundled);
    if (nb2Id.isEmpty()) {
      return false;
    }
    notebookSvc->createFolder(nb2Id, QString(), QStringLiteral("beta_dir"));
    notebookSvc->createFile(nb2Id, QString(), QStringLiteral("beta_file.md"));

    dupNbRoot = tempDir.filePath(QStringLiteral("nb_dup"));
    QDir().mkpath(dupNbRoot);
    dupNbId = notebookSvc->createNotebook(dupNbRoot, QStringLiteral(R"({"name":"Alpha Notes"})"),
                                          NotebookType::Bundled);
    if (dupNbId.isEmpty()) {
      return false;
    }
    notebookSvc->createFile(dupNbId, QString(), QStringLiteral("dup_only_note.md"));
    return true;
  }

  ~SearchTestFixture() {
    delete searchSvc;
    delete searchCoreSvc;
    if (notebookSvc) {
      if (!nb1Id.isEmpty()) {
        notebookSvc->closeNotebook(nb1Id);
      }
      if (!nb2Id.isEmpty()) {
        notebookSvc->closeNotebook(nb2Id);
      }
      if (!dupNbId.isEmpty()) {
        notebookSvc->closeNotebook(dupNbId);
      }
      delete notebookSvc;
    }
    if (ctx) {
      vxcore_context_destroy(ctx);
    }
  }
};

QFrame *findCandidatePopup(LocationInputWithBrowseButton *p_input) {
  const auto frames = p_input->findChildren<QFrame *>();
  for (QFrame *f : frames) {
    if (f->windowFlags().testFlag(Qt::Tool)) {
      return f;
    }
  }
  return nullptr;
}

QListWidget *findCandidateList(LocationInputWithBrowseButton *p_input) {
  QFrame *popup = findCandidatePopup(p_input);
  return popup ? popup->findChild<QListWidget *>() : nullptr;
}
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
  void testSearchHelperParsingAndFiltering();
  void testSearchHelperRelativeLinkUrl();
  void testCandidatePopupUsageAndModalEscape();
  void testCandidatePopupNotebookAndNodeSearchAndModalKeys();
  void testCandidatePopupMouseClickInModalDialog();
  void testCandidatePopupBrowseTypeFiltering();
  void testCandidatePopupDuplicateNotebookNamePinnedId();
  void testCandidatePopupFailedPathResolution();
  void testCandidatePopupCancellationAndStaleness();
  void testCandidatePopupStaleRetirementFocusLossAndBrowseProvenance();
  void testNoContextAndReadOnlyHaveNoPopup();
  void testLinkInsertDialogRelativeVsAbsolutePolicy();
  void testAttachmentSearchAndSelectInLinkInsertDialog();
  void testAttachmentCreateWhenNoMatchAndLifecycle();
  void testAttachmentSearchEdgeCases();
  void testNoteCreationWhenNoMatchAndLifecycle();
  void testNoteCreationEdgeCasesAndContainment();
  void testTabAutoCompleteAndFolderChildrenListing();
  void testLinkInsertDialogAutoCompletedTextUpdatesWithUrl();
  void testFileOutlineExtractorMarkdownAndMindMap();
  void testFileOutlineExtractorAsciiDoc();
  void testHeadingSearchUnopenedAsciiDoc();
  void testFileOutlineExtractorRichText();
  void testHeadingSearchRichTextCurrentBufferAndUnopenedFile();
  void testLinkInsertDialogRichTextBareHeadingUnicode();
  void testLinkInsertDialogSelfHeadingTitleStripsSectionNumberAndExactAnchor();
  void testHeadingSearchBareCurrentBufferAndUnsavedWriter();
  void testHeadingSearchFileAndAttachmentEnterAndTabPaths();
  void testHeadingSearchFilenameWithHashAmbiguity();
  void testHeadingSearchCoalescingSingleSlotAndCancellation();
  void testHeadingSearchTypstEvaluatedAndDependencyInvalidation();
  void testLinkInsertDialogHeadingUrlAndText();
  void testHeadingSearchReviewRegressions();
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
    QCOMPARE(formLayout->itemAt(0, QFormLayout::FieldRole)->widget(), urlInput);
    QVERIFY(qobject_cast<QLineEdit *>(formLayout->itemAt(1, QFormLayout::FieldRole)->widget()));

    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QTRY_VERIFY(urlLineEdit->hasFocus());

#if !defined(Q_OS_MACOS)
    // Automatic label mnemonics are disabled by default on macOS.
    // Move focus to Text via Alt+T, then verify Alt+U returns focus to the URL input.
    QTest::keyClick(&dialog, Qt::Key_T, Qt::AltModifier);
    QTRY_VERIFY(!urlLineEdit->hasFocus());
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

void TestLocationInputWithBrowseButton::testSearchHelperParsingAndFiltering() {
  const QVector<LocationInputNotebook> notebooks = {
      {QStringLiteral("id-1"), QStringLiteral("Notes")},
      {QStringLiteral("id-2"), QStringLiteral("Notes Work")},
      {QStringLiteral("id-3"), QStringLiteral("My Notebook")},
      {QStringLiteral("id-4"), QStringLiteral("Notes")},
  };

  // Empty / whitespace -> Usage.
  QCOMPARE(LocationInputSearchHelper::parse(QString(), notebooks).mode,
           LocationInputParsedQuery::Mode::Usage);
  QCOMPARE(LocationInputSearchHelper::parse(QStringLiteral("   \t "), notebooks).mode,
           LocationInputParsedQuery::Mode::Usage);

  // Direct locations -> PassThrough.
  const QStringList directInputs = {
      QStringLiteral("https://example.com/a"),
      QStringLiteral("http://localhost:8080"),
      QStringLiteral("file:///C:/docs/a.md"),
      QStringLiteral("mailto:user@example.com"),
      QStringLiteral("C:\\Users\\test\\note.md"),
      QStringLiteral("C:/Users/test/note.md"),
      QStringLiteral("/usr/local/bin"),
      QStringLiteral("\\\\server\\share\\doc.md"),
      QStringLiteral("~/notes/a.md"),
      QStringLiteral("~\\notes\\a.md"),
      QStringLiteral("./rel.md"),
      QStringLiteral("../rel.md"),
      QStringLiteral(".\\rel.md"),
      QStringLiteral("..\\rel.md"),
      QStringLiteral("."),
      QStringLiteral(".."),
  };
  for (const QString &input : directInputs) {
    QVERIFY2(LocationInputSearchHelper::isDirectLocation(input), qPrintable(input));
    QCOMPARE(LocationInputSearchHelper::parse(input, notebooks).mode,
             LocationInputParsedQuery::Mode::PassThrough);
  }

  // Bare '#<filter>' is still recognized as a direct location for Tab-prefix guards,
  // but parses as Mode::HeadingSearch targeting the current buffer.
  QVERIFY(LocationInputSearchHelper::isDirectLocation(QStringLiteral("#heading-1")));
  {
    const auto parsed = LocationInputSearchHelper::parse(QStringLiteral("#heading-1"), notebooks);
    QCOMPARE(parsed.mode, LocationInputParsedQuery::Mode::HeadingSearch);
    QVERIFY(parsed.headingTargetIsCurrentBuffer);
    QCOMPARE(parsed.headingFilter, QStringLiteral("heading-1"));
  }
  // Pinned target + '#' -> HeadingSearch with literal target preserved.
  {
    const auto parsed = LocationInputSearchHelper::parse(QStringLiteral("/tmp/my note #1.md#intro"),
                                                         notebooks, QString(), QString(),
                                                         QStringLiteral("/tmp/my note #1.md"));
    QCOMPARE(parsed.mode, LocationInputParsedQuery::Mode::HeadingSearch);
    QVERIFY(!parsed.headingTargetIsCurrentBuffer);
    QCOMPARE(parsed.headingTarget, QStringLiteral("/tmp/my note #1.md"));
    QCOMPARE(parsed.headingFilter, QStringLiteral("intro"));
  }

  // '@' -> NotebookSelect.
  {
    const auto parsed = LocationInputSearchHelper::parse(QStringLiteral("@"), notebooks);
    QCOMPARE(parsed.mode, LocationInputParsedQuery::Mode::NotebookSelect);
    QCOMPARE(parsed.notebookFilter, QString());
  }
  {
    const auto parsed = LocationInputSearchHelper::parse(QStringLiteral("@work"), notebooks);
    QCOMPARE(parsed.mode, LocationInputParsedQuery::Mode::NotebookSelect);
    QCOMPARE(parsed.notebookFilter, QStringLiteral("work"));
  }

  // Notebook name with spaces and longest-prefix disambiguation.
  {
    const auto parsed =
        LocationInputSearchHelper::parse(QStringLiteral("@Notes Work plan"), notebooks);
    QCOMPARE(parsed.mode, LocationInputParsedQuery::Mode::NodeSearch);
    QCOMPARE(parsed.notebookId, QStringLiteral("id-2"));
    QCOMPARE(parsed.notebookName, QStringLiteral("Notes Work"));
    QCOMPARE(parsed.keyword, QStringLiteral("plan"));
  }
  {
    const auto parsed =
        LocationInputSearchHelper::parse(QStringLiteral("@my notebook "), notebooks);
    QCOMPARE(parsed.mode, LocationInputParsedQuery::Mode::NodeSearch);
    QCOMPARE(parsed.notebookId, QStringLiteral("id-3"));
    QCOMPARE(parsed.keyword, QString());
  }

  // Pinned-ID retention for duplicate notebook names.
  {
    const auto parsed = LocationInputSearchHelper::parse(
        QStringLiteral("@Notes alpha"), notebooks, QStringLiteral("id-4"), QStringLiteral("Notes"));
    QCOMPARE(parsed.mode, LocationInputParsedQuery::Mode::NodeSearch);
    QCOMPARE(parsed.notebookId, QStringLiteral("id-4"));
    QCOMPARE(parsed.keyword, QStringLiteral("alpha"));
  }

  // Plain keyword -> NodeSearch in default/current notebook.
  {
    const auto parsed = LocationInputSearchHelper::parse(QStringLiteral("guide"), notebooks);
    QCOMPARE(parsed.mode, LocationInputParsedQuery::Mode::NodeSearch);
    QCOMPARE(parsed.notebookId, QString());
    QCOMPARE(parsed.keyword, QStringLiteral("guide"));
  }

  // '!' -> AttachmentSearch.
  {
    const auto parsed = LocationInputSearchHelper::parse(QStringLiteral("!"), notebooks);
    QCOMPARE(parsed.mode, LocationInputParsedQuery::Mode::AttachmentSearch);
    QCOMPARE(parsed.keyword, QString());
  }
  {
    const auto parsed =
        LocationInputSearchHelper::parse(QStringLiteral("!  report.pdf "), notebooks);
    QCOMPARE(parsed.mode, LocationInputParsedQuery::Mode::AttachmentSearch);
    QCOMPARE(parsed.keyword, QStringLiteral("report.pdf"));
  }

  // Attachment filtering and filename validation.
  {
    const QStringList atts = {QStringLiteral("Report.pdf"), QStringLiteral("notes 1.txt"),
                              QStringLiteral("diagram.svg")};
    QCOMPARE(LocationInputSearchHelper::filterAttachments(atts, QString()).size(), 3);
    QCOMPARE(LocationInputSearchHelper::filterAttachments(atts, QStringLiteral("REP")),
             QStringList{QStringLiteral("Report.pdf")});
    QVERIFY(
        LocationInputSearchHelper::filterAttachments(atts, QStringLiteral("missing")).isEmpty());

    QVERIFY(LocationInputSearchHelper::isValidAttachmentFileName(QStringLiteral("spec.txt")));
    QVERIFY(LocationInputSearchHelper::isValidAttachmentFileName(QStringLiteral("my file 1.pdf")));
    QVERIFY(!LocationInputSearchHelper::isValidAttachmentFileName(QString()));
    QVERIFY(!LocationInputSearchHelper::isValidAttachmentFileName(QStringLiteral(".")));
    QVERIFY(!LocationInputSearchHelper::isValidAttachmentFileName(QStringLiteral("..")));
    QVERIFY(!LocationInputSearchHelper::isValidAttachmentFileName(QStringLiteral("a/b.txt")));
    QVERIFY(!LocationInputSearchHelper::isValidAttachmentFileName(QStringLiteral("a\\b.txt")));
    QVERIFY(!LocationInputSearchHelper::isValidAttachmentFileName(QStringLiteral("a:b.txt")));
    QVERIFY(!LocationInputSearchHelper::isValidAttachmentFileName(QStringLiteral("a*b.txt")));
  }

  // Note relative path normalization and validation.
  {
    QString parent;
    QString file;
    QCOMPARE(LocationInputSearchHelper::normalizeAndValidateNotePath(
                 QStringLiteral("  docs\\sub/new note.md "), &parent, &file),
             QStringLiteral("docs/sub/new note.md"));
    QCOMPARE(parent, QStringLiteral("docs/sub"));
    QCOMPARE(file, QStringLiteral("new note.md"));

    QCOMPARE(LocationInputSearchHelper::normalizeAndValidateNotePath(QStringLiteral("root.md"),
                                                                     &parent, &file),
             QStringLiteral("root.md"));
    QCOMPARE(parent, QString());
    QCOMPARE(file, QStringLiteral("root.md"));

    QVERIFY(LocationInputSearchHelper::normalizeAndValidateNotePath(QString()).isEmpty());
    QVERIFY(LocationInputSearchHelper::normalizeAndValidateNotePath(QStringLiteral("/abs.md"))
                .isEmpty());
    QVERIFY(
        LocationInputSearchHelper::normalizeAndValidateNotePath(QStringLiteral("docs/")).isEmpty());
    QVERIFY(LocationInputSearchHelper::normalizeAndValidateNotePath(QStringLiteral("docs//a.md"))
                .isEmpty());
    QVERIFY(LocationInputSearchHelper::normalizeAndValidateNotePath(QStringLiteral("../escape.md"))
                .isEmpty());
    QVERIFY(LocationInputSearchHelper::normalizeAndValidateNotePath(QStringLiteral("docs/../a.md"))
                .isEmpty());
    QVERIFY(LocationInputSearchHelper::normalizeAndValidateNotePath(QStringLiteral("docs/a:b.md"))
                .isEmpty());
  }

  // Folder prefix normalization (trailing '/' or '\').
  {
    QCOMPARE(LocationInputSearchHelper::normalizeAndValidateFolderPrefix(QStringLiteral("docs/")),
             QStringLiteral("docs"));
    QCOMPARE(LocationInputSearchHelper::normalizeAndValidateFolderPrefix(
                 QStringLiteral(" docs\\sub\\ ")),
             QStringLiteral("docs/sub"));
    QVERIFY(LocationInputSearchHelper::normalizeAndValidateFolderPrefix(QStringLiteral("docs"))
                .isEmpty());
    QVERIFY(
        LocationInputSearchHelper::normalizeAndValidateFolderPrefix(QStringLiteral("/")).isEmpty());
    QVERIFY(LocationInputSearchHelper::normalizeAndValidateFolderPrefix(QStringLiteral("../"))
                .isEmpty());
  }

  // Notebook filtering.
  QCOMPARE(LocationInputSearchHelper::filterNotebooks(notebooks, QString()).size(), 4);
  const auto filtered =
      LocationInputSearchHelper::filterNotebooks(notebooks, QStringLiteral("work"));
  QCOMPARE(filtered.size(), 1);
  QCOMPARE(filtered.first().id, QStringLiteral("id-2"));

  // Query JSON builder.
  const QString json =
      LocationInputSearchHelper::buildFileSearchQueryJson(QStringLiteral("guide"), true, false, 25);
  const QJsonObject obj = QJsonDocument::fromJson(json.toUtf8()).object();
  QCOMPARE(obj.value(QStringLiteral("pattern")).toString(), QStringLiteral("guide"));
  QCOMPARE(obj.value(QStringLiteral("includeFiles")).toBool(), true);
  QCOMPARE(obj.value(QStringLiteral("includeFolders")).toBool(), false);
  QCOMPARE(obj.value(QStringLiteral("matchTarget")).toString(), QStringLiteral("name"));
  QCOMPARE(obj.value(QStringLiteral("maxResults")).toInt(), 25);
}

void TestLocationInputWithBrowseButton::testSearchHelperRelativeLinkUrl() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString baseDir = tempDir.filePath(QStringLiteral("docs"));
  QVERIFY(QDir().mkpath(baseDir));

  // Spaces, literal %20, '#', and Unicode.
  const QString specialFile = QDir(baseDir).filePath(QStringLiteral("my %20 note #1 笔记.md"));
  const QUrl specialUrl = QUrl::fromLocalFile(specialFile);
  QCOMPARE(LocationInputSearchHelper::toRelativeLinkUrl(specialUrl, baseDir, false),
           QStringLiteral("my%20%2520%20note%20%231%20%E7%AC%94%E8%AE%B0.md"));
  QCOMPARE(LocationInputSearchHelper::toRelativeLinkUrl(specialUrl, baseDir, true),
           QStringLiteral("./my%20%2520%20note%20%231%20%E7%AC%94%E8%AE%B0.md"));

  // Preserves query and fragment on local file:// URL.
  QUrl withQueryFrag = QUrl::fromLocalFile(QDir(baseDir).filePath(QStringLiteral("sub/a b.md")));
  withQueryFrag.setQuery(QStringLiteral("v=1&x=2"));
  withQueryFrag.setFragment(QStringLiteral("sec-1"));
  QCOMPARE(LocationInputSearchHelper::toRelativeLinkUrl(withQueryFrag, baseDir, true),
           QStringLiteral("./sub/a%20b.md?v=1&x=2#sec-1"));

  // Parent-relative path does not get extra "./" prefix.
  const QUrl parentFile = QUrl::fromLocalFile(tempDir.filePath(QStringLiteral("top.md")));
  QCOMPARE(LocationInputSearchHelper::toRelativeLinkUrl(parentFile, baseDir, true),
           QStringLiteral("../top.md"));

#if defined(Q_OS_WIN)
  // Different drive falls back to absolute file:// URL.
  const QChar baseDrive = QDir::cleanPath(baseDir).at(0).toUpper();
  const QChar otherDrive = (baseDrive == QLatin1Char('Z')) ? QLatin1Char('Y') : QLatin1Char('Z');
  const QUrl otherDriveUrl =
      QUrl::fromLocalFile(QStringLiteral("%1:/other/file name.md").arg(otherDrive));
  QCOMPARE(LocationInputSearchHelper::toRelativeLinkUrl(otherDriveUrl, baseDir, true),
           otherDriveUrl.toString(QUrl::EncodeSpaces));
#endif
}

void TestLocationInputWithBrowseButton::testCandidatePopupUsageAndModalEscape() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  QDialog dialog;
  auto *layout = new QVBoxLayout(&dialog);
  auto *input = new LocationInputWithBrowseButton(&dialog);
  input->setSearchContext(&fixture.services, fixture.nb1Id);
  layout->addWidget(input);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->addWidget(buttons);

  auto *lineEdit = input->findChild<QLineEdit *>();
  QVERIFY(lineEdit);

  bool sawUsagePopup = false;
  bool firstEscDismissedPopupWithoutClosingDialog = false;

  QTimer::singleShot(30, &dialog, [&]() {
    lineEdit->setFocus();
    QApplication::processEvents();
    QFrame *popup = findCandidatePopup(input);
    QListWidget *list = findCandidateList(input);
    sawUsagePopup = popup && popup->isVisible() && list && list->count() >= 3;

    // First Escape dismisses popup only.
    QTest::keyClick(lineEdit, Qt::Key_Escape);
    QApplication::processEvents();
    firstEscDismissedPopupWithoutClosingDialog =
        dialog.isVisible() && (!popup || !popup->isVisible());

    // Second Escape rejects modal dialog.
    QTest::keyClick(lineEdit, Qt::Key_Escape);
  });

  QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Rejected));
  QVERIFY(sawUsagePopup);
  QVERIFY(firstEscDismissedPopupWithoutClosingDialog);
}

void TestLocationInputWithBrowseButton::testCandidatePopupNotebookAndNodeSearchAndModalKeys() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  QDialog dialog;
  auto *layout = new QVBoxLayout(&dialog);
  auto *input = new LocationInputWithBrowseButton(&dialog);
  input->setBrowseType(LocationInputWithBrowseButton::File | LocationInputWithBrowseButton::Folder);
  input->setSearchContext(&fixture.services, fixture.nb1Id);
  layout->addWidget(input);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->addWidget(buttons);

  auto *lineEdit = input->findChild<QLineEdit *>();
  QVERIFY(lineEdit);

  bool notebookConfirmedInModal = false;
  bool secondNotebookItemsShown = false;
  QString confirmedText;
  QString confirmedNotebookId;

  QTimer::singleShot(30, &dialog, [&]() {
    lineEdit->setFocus();
    QApplication::processEvents();

    // Type "@sec" to filter to "Second Notebook".
    lineEdit->setText(QStringLiteral("@sec"));
    QApplication::processEvents();
    QFrame *popup = findCandidatePopup(input);
    QListWidget *list = findCandidateList(input);
    if (!popup || !popup->isVisible() || !list || list->count() != 1) {
      dialog.reject();
      return;
    }

    // Press Return to confirm notebook; modal dialog must remain open and focused.
    QTest::keyClick(lineEdit, Qt::Key_Return);
    QApplication::processEvents();
    notebookConfirmedInModal = dialog.isVisible() && lineEdit->hasFocus() &&
                               lineEdit->text() == QStringLiteral("@Second Notebook ");

    // Wait for immediate search in Second Notebook to populate candidates.
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 3000) {
      QApplication::processEvents(QEventLoop::AllEvents, 20);
      if (popup->isVisible() && list->count() >= 2) {
        secondNotebookItemsShown = true;
        break;
      }
    }
    if (!secondNotebookItemsShown) {
      dialog.reject();
      return;
    }

    // Confirm the selected item with keypad Enter; modal dialog must stay open.
    QTest::keyClick(lineEdit, Qt::Key_Enter);
    QApplication::processEvents();
    confirmedText = input->text();
    confirmedNotebookId = input->selectedCandidateNotebookId();

    if (!dialog.isVisible() || popup->isVisible()) {
      dialog.reject();
      return;
    }

    // Subsequent Return with popup dismissed accepts the modal dialog.
    QTest::keyClick(lineEdit, Qt::Key_Return);
  });

  QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Accepted));
  QVERIFY(notebookConfirmedInModal);
  QVERIFY(secondNotebookItemsShown);
  QCOMPARE(confirmedNotebookId, fixture.nb2Id);
  QVERIFY(QDir::cleanPath(confirmedText).startsWith(QDir::cleanPath(fixture.nb2Root)));
}

void TestLocationInputWithBrowseButton::testCandidatePopupMouseClickInModalDialog() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  QDialog dialog;
  auto *layout = new QVBoxLayout(&dialog);
  auto *input = new LocationInputWithBrowseButton(&dialog);
  input->setBrowseType(LocationInputWithBrowseButton::File | LocationInputWithBrowseButton::Folder);
  input->setSearchContext(&fixture.services, fixture.nb1Id);
  layout->addWidget(input);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->addWidget(buttons);

  auto *lineEdit = input->findChild<QLineEdit *>();
  QVERIFY(lineEdit);

  bool clickedItemConfirmed = false;

  QTimer::singleShot(30, &dialog, [&]() {
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("root_note"));
    QApplication::processEvents();

    QFrame *popup = findCandidatePopup(input);
    QListWidget *list = findCandidateList(input);
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 3000) {
      QApplication::processEvents(QEventLoop::AllEvents, 20);
      if (popup && popup->isVisible() && list && list->count() == 1 &&
          list->item(0)->text().contains(QStringLiteral("root_note.md"))) {
        break;
      }
    }

    if (!popup || !popup->isVisible() || !list || list->count() != 1) {
      dialog.reject();
      return;
    }

    const QRect itemRect = list->visualItemRect(list->item(0));
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, itemRect.center());
    QApplication::processEvents();

    clickedItemConfirmed = !popup->isVisible() &&
                           input->text().endsWith(QStringLiteral("root_note.md")) &&
                           input->selectedCandidateNotebookId() == fixture.nb1Id;
    dialog.accept();
  });

  QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Accepted));
  QVERIFY(clickedItemConfirmed);
}

void TestLocationInputWithBrowseButton::testCandidatePopupBrowseTypeFiltering() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  auto runSearch = [&](LocationInputWithBrowseButton::BrowseTypes p_type, QStringList *p_out) {
    LocationInputWithBrowseButton widget;
    widget.setBrowseType(p_type);
    widget.setSearchContext(&fixture.services, fixture.nb1Id);
    widget.show();
    QVERIFY(QTest::qWaitForWindowExposed(&widget));

    auto *lineEdit = widget.findChild<QLineEdit *>();
    QVERIFY(lineEdit);
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("guide"));

    QTRY_VERIFY_WITH_TIMEOUT(
        [&]() {
          QFrame *popup = findCandidatePopup(&widget);
          QListWidget *list = findCandidateList(&widget);
          if (!popup || !popup->isVisible() || !list || list->count() == 0) {
            return false;
          }
          // Skip Usage rows shown on initial empty focus before debounced search completes.
          if (list->item(0)->flags() == Qt::NoItemFlags) {
            return false;
          }
          p_out->clear();
          for (int i = 0; i < list->count(); ++i) {
            p_out->append(list->item(i)->text());
          }
          return true;
        }(),
        3000);
  };

  QStringList bothItems;
  runSearch(LocationInputWithBrowseButton::File | LocationInputWithBrowseButton::Folder,
            &bothItems);
  QVERIFY(bothItems.contains(QStringLiteral("docs/guide.md")));
  QVERIFY(bothItems.contains(QStringLiteral("docs/guide_dir")));

  QStringList fileOnly;
  runSearch(LocationInputWithBrowseButton::File, &fileOnly);
  QVERIFY(fileOnly.contains(QStringLiteral("docs/guide.md")));
  QVERIFY(!fileOnly.contains(QStringLiteral("docs/guide_dir")));

  QStringList folderOnly;
  runSearch(LocationInputWithBrowseButton::Folder, &folderOnly);
  QVERIFY(!folderOnly.contains(QStringLiteral("docs/guide.md")));
  QVERIFY(folderOnly.contains(QStringLiteral("docs/guide_dir")));
}

void TestLocationInputWithBrowseButton::testCandidatePopupDuplicateNotebookNamePinnedId() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  LocationInputWithBrowseButton widget;
  widget.setBrowseType(LocationInputWithBrowseButton::File | LocationInputWithBrowseButton::Folder);
  widget.setSearchContext(&fixture.services, fixture.nb1Id);
  widget.show();
  QVERIFY(QTest::qWaitForWindowExposed(&widget));

  auto *lineEdit = widget.findChild<QLineEdit *>();
  QVERIFY(lineEdit);
  lineEdit->setFocus();
  lineEdit->setText(QStringLiteral("@Alpha"));
  QApplication::processEvents();

  QFrame *popup = findCandidatePopup(&widget);
  QListWidget *list = findCandidateList(&widget);
  QVERIFY(popup && popup->isVisible());
  QVERIFY(list && list->count() == 2);

  // Select the row corresponding to dupNbId (listNotebooks() order is unordered map order).
  int dupRow = -1;
  for (int i = 0; i < list->count(); ++i) {
    if (list->item(i)->data(Qt::UserRole + 1).toString() == fixture.dupNbId) {
      dupRow = i;
      break;
    }
  }
  QVERIFY(dupRow >= 0);
  for (int step = 0; step < dupRow; ++step) {
    QTest::keyClick(lineEdit, Qt::Key_Down);
  }
  QTest::keyClick(lineEdit, Qt::Key_Return);
  QCOMPARE(lineEdit->text(), QStringLiteral("@Alpha Notes "));

  // Must search dupNbId and surface dup_only_note.md.
  QTRY_VERIFY_WITH_TIMEOUT(
      [&]() {
        if (!popup->isVisible() || list->count() == 0) {
          return false;
        }
        for (int i = 0; i < list->count(); ++i) {
          if (list->item(i)->text() == QStringLiteral("dup_only_note.md")) {
            return true;
          }
        }
        return false;
      }(),
      3000);

  // Confirming must set selectedCandidateNotebookId to dupNbId.
  QTest::keyClick(lineEdit, Qt::Key_Return);
  QCOMPARE(widget.selectedCandidateNotebookId(), fixture.dupNbId);
  QVERIFY(QDir::cleanPath(widget.text()).startsWith(QDir::cleanPath(fixture.dupNbRoot)));
}

void TestLocationInputWithBrowseButton::testCandidatePopupFailedPathResolution() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  LocationInputWithBrowseButton widget;
  widget.setBrowseType(LocationInputWithBrowseButton::File);
  widget.setSearchContext(&fixture.services, fixture.nb2Id);
  widget.show();
  QVERIFY(QTest::qWaitForWindowExposed(&widget));

  auto *lineEdit = widget.findChild<QLineEdit *>();
  QVERIFY(lineEdit);
  lineEdit->setFocus();
  lineEdit->setText(QStringLiteral("beta_file"));

  QFrame *popup = findCandidatePopup(&widget);
  QListWidget *list = findCandidateList(&widget);
  QTRY_VERIFY_WITH_TIMEOUT(popup && popup->isVisible() && list && list->count() == 1, 3000);

  // Close notebook before confirming so buildAbsolutePath() fails.
  QVERIFY(fixture.notebookSvc->closeNotebook(fixture.nb2Id));
  QTest::keyClick(lineEdit, Qt::Key_Return);

  // Must NOT overwrite text with an unqualified relative path; must show error message row.
  QCOMPARE(widget.text(), QStringLiteral("beta_file"));
  QVERIFY(popup->isVisible());
  QCOMPARE(list->count(), 1);
  QVERIFY(list->item(0)->flags() == Qt::NoItemFlags);
}

void TestLocationInputWithBrowseButton::testCandidatePopupCancellationAndStaleness() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  auto *widget = new LocationInputWithBrowseButton(&host);
  auto *otherFocus = new QLineEdit(&host);
  widget->setBrowseType(LocationInputWithBrowseButton::File);
  widget->setSearchContext(&fixture.services, fixture.nb1Id);
  layout->addWidget(widget);
  layout->addWidget(otherFocus);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  host.activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(&host));

  auto *lineEdit = widget->findChild<QLineEdit *>();
  QVERIFY(lineEdit);
  lineEdit->setFocus();
  QTRY_VERIFY(lineEdit->hasFocus());
  QSignalSpy startedSpy(fixture.searchSvc, &SearchService::searchStarted);
  QSignalSpy finishedSpy(fixture.searchSvc, &SearchService::searchFinished);
  QSignalSpy cancelledSpy(fixture.searchSvc, &SearchService::searchCancelled);

  // Helper: connect a queued invalidator on searchStarted so invalidation runs right after
  // executeNodeSearch() stores m_activeSearchToken and before any terminal signal is delivered.
  auto verifyActiveSearchInvalidation = [&](const QString &p_query,
                                            const std::function<void()> &p_invalidate) {
    int widgetToken = 0;
    bool invalidated = false;
    bool terminalBeforeInvalidation = false;

    auto tokenFinished = [&](int p_tok) {
      for (const auto &args : finishedSpy) {
        if (args.at(0).toInt() == p_tok) {
          return true;
        }
      }
      return false;
    };
    auto tokenCancelled = [&](int p_tok) {
      for (const auto &args : cancelledSpy) {
        if (args.at(0).toInt() == p_tok) {
          return true;
        }
      }
      return false;
    };

    if (!lineEdit->hasFocus()) {
      lineEdit->setFocus();
      QTRY_VERIFY(lineEdit->hasFocus());
    }
    // Normalize to empty before subscribing so FocusIn/clear cannot emit an earlier token.
    lineEdit->clear();
    QApplication::processEvents();

    QMetaObject::Connection conn;
    conn = connect(fixture.searchSvc, &SearchService::searchStarted, &host, [&](int p_token) {
      if (widgetToken != 0) {
        return;
      }
      widgetToken = p_token;
      disconnect(conn);
      // searchStarted is emitted synchronously inside searchFiles(), before
      // executeNodeSearch() stores m_activeSearchToken. Schedule invalidation
      // via QueuedConnection so it runs right after executeNodeSearch() returns
      // and before worker completion is processed.
      QMetaObject::invokeMethod(
          &host,
          [&]() {
            terminalBeforeInvalidation = tokenFinished(widgetToken) || tokenCancelled(widgetToken);
            p_invalidate();
            invalidated = true;
          },
          Qt::QueuedConnection);
    });

    lineEdit->setText(p_query);

    QTRY_VERIFY_WITH_TIMEOUT(invalidated, 3000);
    QVERIFY(widgetToken > 0);
    QVERIFY(!terminalBeforeInvalidation);

    // Wait for the issued token to settle (either cancelled or finished late).
    QTRY_VERIFY_WITH_TIMEOUT(tokenCancelled(widgetToken) || tokenFinished(widgetToken), 3000);
    QApplication::processEvents();

    QFrame *popup = findCandidatePopup(widget);
    QVERIFY(!popup || !popup->isVisible());
  };

  // 0. Escape during debounce cancels pending search without letting it dispatch or show popup.
  {
    const int prevStarted = startedSpy.count();
    QVERIFY(lineEdit->hasFocus());
    lineEdit->setText(QStringLiteral("guide"));
    QTest::keyClick(lineEdit, Qt::Key_Escape);
    QTest::qWait(250);
    QCOMPARE(startedSpy.count(), prevStarted);
    QFrame *popup = findCandidatePopup(widget);
    QVERIFY(!popup || !popup->isVisible());
  }

  // 1. Direct URL replacement while widget search is active; unrelated search still finishes.
  const QString unrelatedQuery =
      LocationInputSearchHelper::buildFileSearchQueryJson(QStringLiteral("beta_file"), true, false);
  const int unrelatedToken = fixture.searchSvc->searchFiles(fixture.nb2Id, unrelatedQuery);
  QVERIFY(unrelatedToken > 0);

  verifyActiveSearchInvalidation(QStringLiteral("guide"), [&]() {
    lineEdit->setText(QStringLiteral("https://example.com/docs"));
  });

  QTRY_VERIFY_WITH_TIMEOUT(
      [&]() {
        for (const auto &args : finishedSpy) {
          if (args.at(0).toInt() == unrelatedToken) {
            return true;
          }
        }
        return false;
      }(),
      3000);

  // 2. Escape while widget search is active (popup is hidden while in-flight).
  verifyActiveSearchInvalidation(QStringLiteral("root_note"),
                                 [&]() { QTest::keyClick(lineEdit, Qt::Key_Escape); });

  // 3. Focus loss to another widget (with null m_browseMenu) while widget search is active.
  verifyActiveSearchInvalidation(QStringLiteral("docs"), [&]() {
    otherFocus->setFocus();
    QApplication::processEvents();
  });

  // 4. setReadOnly(true) while widget search is active.
  verifyActiveSearchInvalidation(QStringLiteral("guide"), [&]() { widget->setReadOnly(true); });
  widget->setReadOnly(false);

  // 5. setSearchContext(nullptr, {}) while widget search is active.
  verifyActiveSearchInvalidation(QStringLiteral("root_note"),
                                 [&]() { widget->setSearchContext(nullptr, QString()); });
}

void TestLocationInputWithBrowseButton::
    testCandidatePopupStaleRetirementFocusLossAndBrowseProvenance() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  // 1. Previous-query results must retire immediately on query edit so Return during debounce
  //    cannot confirm a stale candidate.
  {
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    auto *input = new LocationInputWithBrowseButton(&host);
    auto *otherFocus = new QLineEdit(&host);
    // BrowseType::File -> m_browseMenu is nullptr.
    input->setBrowseType(LocationInputWithBrowseButton::File);
    input->setSearchContext(&fixture.services, fixture.nb1Id);
    layout->addWidget(input);
    layout->addWidget(otherFocus);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    auto *lineEdit = input->findChild<QLineEdit *>();
    QVERIFY(lineEdit);
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("guide"));

    QFrame *popup = findCandidatePopup(input);
    QListWidget *list = findCandidateList(input);
    QTRY_VERIFY_WITH_TIMEOUT(popup && popup->isVisible() && list && list->count() == 1 &&
                                 list->item(0)->text() == QStringLiteral("docs/guide.md"),
                             3000);

    // Change query -> old candidate row must be retired immediately (before debounce fires).
    lineEdit->setText(QStringLiteral("nonexistent_xyz"));
    QVERIFY(!popup->isVisible());
    QCOMPARE(list->count(), 0);
    QTest::keyClick(lineEdit, Qt::Key_Return);
    QCOMPARE(input->text(), QStringLiteral("nonexistent_xyz"));

    // Repopulate results, then move focus to otherFocus -> popup must dismiss even with null
    // m_browseMenu.
    lineEdit->setText(QStringLiteral("guide"));
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible() && list->count() == 1, 3000);
    otherFocus->setFocus();
    QTRY_VERIFY_WITH_TIMEOUT(!popup->isVisible(), 1000);
  }

  // 2. Browsing the exact same path that was previously confirmed via search must clear
  //    selectedCandidateNotebookId() even though QLineEdit::textChanged does not fire.
  {
    LocationInputWithBrowseButton widget(nullptr, fixture.nb2Root);
    widget.setBrowseType(LocationInputWithBrowseButton::File, QStringLiteral("Pick File"));
    widget.setSearchContext(&fixture.services, fixture.nb1Id);
    widget.show();
    QVERIFY(QTest::qWaitForWindowExposed(&widget));

    auto *lineEdit = widget.findChild<QLineEdit *>();
    QVERIFY(lineEdit);
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("@Second Notebook beta_file"));

    QFrame *popup = findCandidatePopup(&widget);
    QListWidget *list = findCandidateList(&widget);
    QTRY_VERIFY_WITH_TIMEOUT(popup && popup->isVisible() && list && list->count() == 1, 3000);
    QTest::keyClick(lineEdit, Qt::Key_Return);
    QCOMPARE(widget.selectedCandidateNotebookId(), fixture.nb2Id);
    const QString confirmedPath = widget.text();

    auto *btn = widget.findChild<QPushButton *>();
    QVERIFY(btn);

    // Cancel browse preserves provenance.
    {
      DialogCapture capture;
      ScopedDialogInterceptor interceptor(&capture, QString(), false);
      btn->click();
      QVERIFY(capture.opened);
    }
    QCOMPARE(widget.selectedCandidateNotebookId(), fixture.nb2Id);

    // Confirming the exact same path via Browse clears search-candidate provenance.
    {
      DialogCapture capture;
      ScopedDialogInterceptor interceptor(&capture, confirmedPath, true);
      btn->click();
      QVERIFY(capture.opened);
    }
    QCOMPARE(QDir::cleanPath(widget.text()), QDir::cleanPath(confirmedPath));
    QCOMPARE(widget.selectedCandidateNotebookId(), QString());
  }
}

void TestLocationInputWithBrowseButton::testNoContextAndReadOnlyHaveNoPopup() {
  LocationInputWithBrowseButton widget;
  widget.show();
  QVERIFY(QTest::qWaitForWindowExposed(&widget));

  auto *lineEdit = widget.findChild<QLineEdit *>();
  QVERIFY(lineEdit);
  lineEdit->setFocus();
  lineEdit->setText(QStringLiteral("@"));
  QTest::qWait(200);

  QVERIFY(findCandidatePopup(&widget) == nullptr);
}

void TestLocationInputWithBrowseButton::testLinkInsertDialogRelativeVsAbsolutePolicy() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  const QString docsDir = QDir(fixture.nb1Root).filePath(QStringLiteral("docs"));
  const QString sameNbSpecial =
      fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("docs/my note #1.md"));
  const QString otherNbFile =
      fixture.notebookSvc->buildAbsolutePath(fixture.nb2Id, QStringLiteral("beta_file.md"));
  QVERIFY(!sameNbSpecial.isEmpty());
  QVERIFY(!otherNbFile.isEmpty());

  // 1. Same-notebook candidate -> relative URL (with spaces/# encoded and prependDot).
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    QVERIFY(urlInput);
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    QVERIFY(lineEdit);
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("my note #1"));

    QFrame *popup = findCandidatePopup(urlInput);
    QListWidget *list = findCandidateList(urlInput);
    QTRY_VERIFY_WITH_TIMEOUT(popup && popup->isVisible() && list && list->count() == 1, 3000);
    QTest::keyClick(lineEdit, Qt::Key_Return);

    QCOMPARE(dialog.getLinkUrl(), QStringLiteral("./my%20note%20%231.md"));
  }

  // 2. Cross-notebook candidate -> absolute file:// URL.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("@Second Notebook beta_file"));

    QFrame *popup = findCandidatePopup(urlInput);
    QListWidget *list = findCandidateList(urlInput);
    QTRY_VERIFY_WITH_TIMEOUT(popup && popup->isVisible() && list && list->count() == 1, 3000);
    QTest::keyClick(lineEdit, Qt::Key_Return);

    QCOMPARE(dialog.getLinkUrl(), QUrl::fromLocalFile(otherNbFile).toString(QUrl::EncodeSpaces));
  }

  // 3. Typed/browsed path inside current notebook vs ancestor directory outside notebook root.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, false);
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();

    urlInput->setText(sameNbSpecial);
    QCOMPARE(dialog.getLinkUrl(), QStringLiteral("my%20note%20%231.md"));

    // Parent of nb1Root is an ancestor, NOT contained in nb1Root.
    urlInput->setText(fixture.tempDir.path());
    QCOMPARE(dialog.getLinkUrl(),
             QUrl::fromLocalFile(fixture.tempDir.path()).toString(QUrl::EncodeSpaces));
  }

  // 4. Explicit absolute mode (empty baseDir) keeps same-notebook candidate absolute.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, QString(), true);
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    urlInput->setText(sameNbSpecial);
    QCOMPARE(dialog.getLinkUrl(), QUrl::fromLocalFile(sameNbSpecial).toString(QUrl::EncodeSpaces));
  }

  // 5. File-only mode (Typst) excludes folders from search candidates.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), true);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id);
    dialog.setBrowseType(LocationInputWithBrowseButton::File);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    QCOMPARE(urlInput->browseType(),
             LocationInputWithBrowseButton::BrowseTypes(LocationInputWithBrowseButton::File));
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("guide"));

    QFrame *popup = findCandidatePopup(urlInput);
    QListWidget *list = findCandidateList(urlInput);
    QTRY_VERIFY_WITH_TIMEOUT(popup && popup->isVisible() && list && list->count() == 1, 3000);
    QCOMPARE(list->item(0)->text(), QStringLiteral("docs/guide.md"));
  }
}

void TestLocationInputWithBrowseButton::testAttachmentSearchAndSelectInLinkInsertDialog() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  HookManager hookMgr;
  NotebookIoGate ioGate;
  BufferService bufferSvc(fixture.ctx, &hookMgr, &ioGate, AutoSavePolicy::None);
  fixture.services.registerService<BufferService>(&bufferSvc);

  Buffer2 buf =
      bufferSvc.openBuffer(NodeIdentifier{fixture.nb1Id, QStringLiteral("docs/guide.md")});
  QVERIFY(buf.isValid());
  QVERIFY(buf.isAttachmentSupported());

  // Seed two attachments.
  QTemporaryDir seedDir;
  QVERIFY(seedDir.isValid());
  auto seedAttachment = [&](const QString &p_name) {
    const QString p = seedDir.filePath(p_name);
    QFile f(p);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("data");
    f.close();
    QCOMPARE(buf.insertAttachment(p), p_name);
  };
  seedAttachment(QStringLiteral("report.pdf"));
  seedAttachment(QStringLiteral("notes 1.txt"));

  const QString docsDir = QDir(fixture.nb1Root).filePath(QStringLiteral("docs"));
  LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
  dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true, buf.id());
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
  QVERIFY(urlInput);
  auto *lineEdit = urlInput->findChild<QLineEdit *>();
  QVERIFY(lineEdit);
  dialog.activateWindow();
  lineEdit->setFocus();
  QVERIFY(QTest::qWaitFor([&]() { return lineEdit->hasFocus(); }));
  QApplication::processEvents();

  // Usage popup includes '!' hint.
  QFrame *popup = findCandidatePopup(urlInput);
  QListWidget *list = findCandidateList(urlInput);
  QVERIFY(popup && popup->isVisible() && list);
  bool sawAttachmentHint = false;
  for (int i = 0; i < list->count(); ++i) {
    if (list->item(i)->text().startsWith(QStringLiteral("!:"))) {
      sawAttachmentHint = true;
    }
  }
  QVERIFY(sawAttachmentHint);

  // '!' lists all attachments.
  lineEdit->setText(QStringLiteral("!"));
  QApplication::processEvents();
  QVERIFY(popup->isVisible());
  QCOMPARE(list->count(), 2);

  // '!rep' filters to report.pdf; Enter selects it and resolves relative URL.
  lineEdit->setText(QStringLiteral("!rep"));
  QApplication::processEvents();
  QCOMPARE(list->count(), 1);
  QCOMPARE(list->item(0)->text(), QStringLiteral("report.pdf"));
  QTest::keyClick(lineEdit, Qt::Key_Return);
  QVERIFY(!popup->isVisible());
  QVERIFY(!urlInput->hasPendingAttachmentCreation());
  QCOMPARE(dialog.getLinkText(), QStringLiteral("report.pdf"));
  QVERIFY(dialog.getLinkUrl().startsWith(QStringLiteral("./")));
  QVERIFY(dialog.getLinkUrl().endsWith(QStringLiteral("/report.pdf")));

  // '!notes' selects 'notes 1.txt' with percent-encoded space.
  lineEdit->setText(QStringLiteral("!notes"));
  QApplication::processEvents();
  QCOMPARE(list->count(), 1);
  QTest::keyClick(lineEdit, Qt::Key_Return);
  QVERIFY(dialog.getLinkUrl().endsWith(QStringLiteral("/notes%201.txt")));

  bufferSvc.closeBuffer(buf.id());
}

void TestLocationInputWithBrowseButton::testAttachmentCreateWhenNoMatchAndLifecycle() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  HookManager hookMgr;
  NotebookIoGate ioGate;
  BufferService bufferSvc(fixture.ctx, &hookMgr, &ioGate, AutoSavePolicy::None);
  fixture.services.registerService<BufferService>(&bufferSvc);

  Buffer2 buf =
      bufferSvc.openBuffer(NodeIdentifier{fixture.nb1Id, QStringLiteral("docs/guide.md")});
  QVERIFY(buf.isValid());
  const QString docsDir = QDir(fixture.nb1Root).filePath(QStringLiteral("docs"));
  const QString attFolder =
      fixture.notebookSvc->getAttachmentsFolder(fixture.nb1Id, QStringLiteral("docs/guide.md"));
  QVERIFY(!attFolder.isEmpty());

  // 1. Confirming "Create attachment" does NOT create on disk before accept; rejecting leaves
  //    no file and no attachment metadata.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true, buf.id());
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    QVERIFY(urlInput && lineEdit);

    bool sawCreateRow = false;
    bool pendingBeforeReject = false;
    bool fileExistedBeforeReject = true;
    QTimer::singleShot(30, &dialog, [&]() {
      lineEdit->setFocus();
      lineEdit->setText(QStringLiteral("!draft.txt"));
      QApplication::processEvents();
      QListWidget *list = findCandidateList(urlInput);
      sawCreateRow =
          list && list->count() == 1 && list->item(0)->text().contains(QStringLiteral("draft.txt"));
      QTest::keyClick(lineEdit, Qt::Key_Return);
      pendingBeforeReject = urlInput->hasPendingAttachmentCreation();
      fileExistedBeforeReject =
          QFileInfo::exists(QDir(attFolder).filePath(QStringLiteral("draft.txt")));
      dialog.reject();
    });

    QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Rejected));
    QVERIFY(sawCreateRow);
    QVERIFY(pendingBeforeReject);
    QVERIFY(!fileExistedBeforeReject);
    QVERIFY(!QFileInfo::exists(QDir(attFolder).filePath(QStringLiteral("draft.txt"))));
    QVERIFY(buf.listAttachments().isEmpty());
  }

  // 2. Confirm create -> open Browse and Cancel preserves pending creation -> click OK button
  //    creates attachment, invokes callback, and returns relative URL.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true, buf.id());
    QString callbackName;
    QString callbackPath;
    dialog.setResourceCreatedCallback([&](const LocationCreatedResource &p_resource) {
      QCOMPARE(p_resource.kind, LocationCreatedResource::Kind::Attachment);
      callbackName = p_resource.relativePath;
      callbackPath = p_resource.absolutePath;
    });

    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    auto *box = dialog.findChild<QDialogButtonBox *>();
    QVERIFY(urlInput && lineEdit && box);
    QPushButton *okBtn = box->button(QDialogButtonBox::Ok);
    QVERIFY(okBtn);

    bool browseOpenedAndPreservedPending = false;
    QTimer::singleShot(30, &dialog, [&]() {
      lineEdit->setFocus();
      lineEdit->setText(QStringLiteral("!spec.txt"));
      QApplication::processEvents();
      QTest::keyClick(lineEdit, Qt::Key_Return);
      QVERIFY(urlInput->hasPendingAttachmentCreation());

      // Cancel Browse must preserve pending creation.
      urlInput->setBrowseType(LocationInputWithBrowseButton::File, QStringLiteral("Pick File"));
      auto *browseBtn = urlInput->findChild<QPushButton *>();
      {
        DialogCapture capture;
        ScopedDialogInterceptor interceptor(&capture, QString(), false);
        browseBtn->click();
        browseOpenedAndPreservedPending =
            capture.opened && urlInput->hasPendingAttachmentCreation();
      }

      // Click the actual OK button (exercises Dialog::acceptedButtonClicked()).
      okBtn->click();
    });

    QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Accepted));
    QVERIFY(browseOpenedAndPreservedPending);
    QCOMPARE(callbackName, QStringLiteral("spec.txt"));
    QVERIFY(QFileInfo::exists(callbackPath));
    QCOMPARE(dialog.getLinkText(), QStringLiteral("spec.txt"));
    QVERIFY(dialog.getLinkUrl().endsWith(QStringLiteral("/spec.txt")));
    QVERIFY(buf.listAttachments().contains(QJsonValue(QStringLiteral("spec.txt"))));
  }

  // 3. Manual edit after confirming create clears pending creation; OK does not create it.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true, buf.id());
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    auto *box = dialog.findChild<QDialogButtonBox *>();
    QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

    QTimer::singleShot(30, &dialog, [&]() {
      lineEdit->setFocus();
      lineEdit->setText(QStringLiteral("!not_created.txt"));
      QApplication::processEvents();
      QTest::keyClick(lineEdit, Qt::Key_Return);
      QVERIFY(urlInput->hasPendingAttachmentCreation());

      // Manually replace with a direct URL.
      lineEdit->setText(QStringLiteral("https://example.com/page"));
      QApplication::processEvents();
      QVERIFY(!urlInput->hasPendingAttachmentCreation());
      okBtn->click();
    });

    QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Accepted));
    QCOMPARE(dialog.getLinkUrl(), QStringLiteral("https://example.com/page"));
    QVERIFY(!QFileInfo::exists(QDir(attFolder).filePath(QStringLiteral("not_created.txt"))));
  }

  // 4. Unindexed collision: vxcore deduplicates filename; dialog link text & URL update to match.
  {
    QVERIFY(QDir().mkpath(attFolder));
    {
      QFile existing(QDir(attFolder).filePath(QStringLiteral("dup.txt")));
      QVERIFY(existing.open(QIODevice::WriteOnly));
      existing.write("unindexed");
    }

    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true, buf.id());
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    auto *box = dialog.findChild<QDialogButtonBox *>();
    QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

    QTimer::singleShot(30, &dialog, [&]() {
      lineEdit->setFocus();
      lineEdit->setText(QStringLiteral("!dup.txt"));
      QApplication::processEvents();
      QTest::keyClick(lineEdit, Qt::Key_Return);
      okBtn->click();
    });

    QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Accepted));
    const QString actualName = dialog.getLinkText();
    QVERIFY(!actualName.isEmpty());
    QVERIFY(actualName != QStringLiteral("dup.txt"));
    QVERIFY(dialog.getLinkUrl().endsWith(QLatin1Char('/') + actualName));
    QVERIFY(buf.listAttachments().contains(QJsonValue(actualName)));
  }

  // 5. Busy NotebookIoGate: commit fails, warning shown, dialog stays open until rejected.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true, buf.id());
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    auto *box = dialog.findChild<QDialogButtonBox *>();
    QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

    bool warningShown = false;
    bool stillVisibleAfterFail = false;
    QTimer dismissMsgTimer;
    dismissMsgTimer.setInterval(15);
    connect(&dismissMsgTimer, &QTimer::timeout, &dismissMsgTimer, [&]() {
      for (QWidget *w : QApplication::topLevelWidgets()) {
        if (auto *mb = qobject_cast<QMessageBox *>(w)) {
          if (mb->isVisible()) {
            warningShown = true;
            dismissMsgTimer.stop();
            mb->accept();
            return;
          }
        }
      }
    });

    QTimer::singleShot(30, &dialog, [&]() {
      lineEdit->setFocus();
      lineEdit->setText(QStringLiteral("!busy.txt"));
      QApplication::processEvents();
      QTest::keyClick(lineEdit, Qt::Key_Return);
      QVERIFY(urlInput->hasPendingAttachmentCreation());

      dismissMsgTimer.start();
      {
        NotebookIoGate::ScopedTryLock busyLock(ioGate, fixture.nb1Id, 0);
        QVERIFY(busyLock.isLocked());
        okBtn->click();
      }
      stillVisibleAfterFail = dialog.isVisible() && urlInput->hasPendingAttachmentCreation();
      dialog.reject();
    });

    QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Rejected));
    QVERIFY(warningShown);
    QVERIFY(stillVisibleAfterFail);
    QVERIFY(!buf.listAttachments().contains(QJsonValue(QStringLiteral("busy.txt"))));
  }

  // 6. Hook invalidating dialog during AttachmentAfterAdd: callback still records created
  //    attachment for caller rollback, and dialog does not accept.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true, buf.id());
    QString createdInHook;
    dialog.setResourceCreatedCallback([&](const LocationCreatedResource &p_resource) {
      createdInHook = p_resource.relativePath;
    });

    const int hookId =
        hookMgr.addAction(HookNames::AttachmentAfterAdd,
                          [&dialog](HookContext &, const QVariantMap &) { dialog.reject(); });

    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    auto *box = dialog.findChild<QDialogButtonBox *>();
    QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

    QTimer::singleShot(30, &dialog, [&]() {
      lineEdit->setFocus();
      lineEdit->setText(QStringLiteral("!hook_cancel.txt"));
      QApplication::processEvents();
      QTest::keyClick(lineEdit, Qt::Key_Return);
      okBtn->click();
    });

    QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Rejected));
    hookMgr.removeAction(hookId);
    QCOMPARE(createdInHook, QStringLiteral("hook_cancel.txt"));
    // Simulate caller rollback using recorded attachment name.
    QVERIFY(buf.deleteAttachment(createdInHook));
  }

  // 7. Hook destroying parent/dialog during AttachmentAfterAdd: no crash, callback still records
  //    created attachment for caller rollback, and rollback deletes it cleanly.
  {
    QPointer<QWidget> owner(new QWidget());
    QPointer<LinkInsertDialog> dialog(
        new LinkInsertDialog(QStringLiteral("Insert Link"), QString(), QString(), false, owner));
    dialog->setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true, buf.id());
    QString createdInHook;
    dialog->setResourceCreatedCallback([&](const LocationCreatedResource &p_resource) {
      createdInHook = p_resource.relativePath;
    });

    const int hookId =
        hookMgr.addAction(HookNames::AttachmentAfterAdd,
                          [&owner](HookContext &, const QVariantMap &) { delete owner.data(); });

    auto *urlInput = dialog->findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    auto *box = dialog->findChild<QDialogButtonBox *>();
    QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

    QTimer::singleShot(30, dialog, [&]() {
      lineEdit->setFocus();
      lineEdit->setText(QStringLiteral("!hook_destroy.txt"));
      QApplication::processEvents();
      QTest::keyClick(lineEdit, Qt::Key_Return);
      okBtn->click();
    });

    const int result = dialog->exec();
    hookMgr.removeAction(hookId);
    QVERIFY(!owner);
    QVERIFY(!dialog);
    QVERIFY(result != QDialog::Accepted);
    QCOMPARE(createdInHook, QStringLiteral("hook_destroy.txt"));
    QVERIFY(buf.deleteAttachment(createdInHook));
    QVERIFY(!buf.listAttachments().contains(QJsonValue(QStringLiteral("hook_destroy.txt"))));
  }

  bufferSvc.closeBuffer(buf.id());
}

void TestLocationInputWithBrowseButton::testAttachmentSearchEdgeCases() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  HookManager hookMgr;
  NotebookIoGate ioGate;
  BufferService bufferSvc(fixture.ctx, &hookMgr, &ioGate, AutoSavePolicy::None);
  fixture.services.registerService<BufferService>(&bufferSvc);

  // 1. Empty bufferId -> unavailable message, no '!' usage hint.
  {
    LocationInputWithBrowseButton widget;
    widget.setSearchContext(&fixture.services, fixture.nb1Id);
    widget.show();
    QVERIFY(QTest::qWaitForWindowExposed(&widget));
    auto *lineEdit = widget.findChild<QLineEdit *>();
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("!foo.txt"));
    QApplication::processEvents();
    QListWidget *list = findCandidateList(&widget);
    QVERIFY(list && list->count() == 1);
    QCOMPARE(list->item(0)->flags(), Qt::NoItemFlags);
    QTest::keyClick(lineEdit, Qt::Key_Return);
    QCOMPARE(widget.text(), QStringLiteral("!foo.txt"));
  }

  // 2. Raw notebook -> attachments unsupported message.
  {
    const QString rawRoot = fixture.tempDir.filePath(QStringLiteral("nb_raw"));
    QDir().mkpath(rawRoot);
    const QString rawNbId = fixture.notebookSvc->createNotebook(
        rawRoot, QStringLiteral(R"({"name":"Raw Notebook"})"), NotebookType::Raw);
    QVERIFY(!rawNbId.isEmpty());
    fixture.notebookSvc->createFile(rawNbId, QString(), QStringLiteral("raw.md"));
    Buffer2 rawBuf = bufferSvc.openBuffer(NodeIdentifier{rawNbId, QStringLiteral("raw.md")});
    QVERIFY(rawBuf.isValid());
    QVERIFY(!rawBuf.isAttachmentSupported());

    LocationInputWithBrowseButton widget;
    widget.setSearchContext(&fixture.services, rawNbId, rawBuf.id());
    widget.show();
    QVERIFY(QTest::qWaitForWindowExposed(&widget));
    auto *lineEdit = widget.findChild<QLineEdit *>();
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("!test.txt"));
    QApplication::processEvents();
    QListWidget *list = findCandidateList(&widget);
    QVERIFY(list && list->count() == 1);
    QCOMPARE(list->item(0)->flags(), Qt::NoItemFlags);

    bufferSvc.closeBuffer(rawBuf.id());
    fixture.notebookSvc->closeNotebook(rawNbId);
  }

  // 3. Invalid filename and read-only buffer (can search existing, cannot create).
  {
    Buffer2 writableBuf =
        bufferSvc.openBuffer(NodeIdentifier{fixture.nb1Id, QStringLiteral("docs/guide.md")});
    QVERIFY(writableBuf.isValid());

    QTemporaryDir seedDir;
    QVERIFY(seedDir.isValid());
    const QString seedFile = seedDir.filePath(QStringLiteral("existing.txt"));
    {
      QFile f(seedFile);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("ok");
    }
    QCOMPARE(writableBuf.insertAttachment(seedFile), QStringLiteral("existing.txt"));

    // Invalid filename shows non-selectable message.
    {
      LocationInputWithBrowseButton widget;
      widget.setSearchContext(&fixture.services, fixture.nb1Id, writableBuf.id());
      widget.show();
      QVERIFY(QTest::qWaitForWindowExposed(&widget));
      auto *lineEdit = widget.findChild<QLineEdit *>();
      lineEdit->setFocus();
      lineEdit->setText(QStringLiteral("!bad/name.txt"));
      QApplication::processEvents();
      QListWidget *list = findCandidateList(&widget);
      QVERIFY(list && list->count() == 1);
      QCOMPARE(list->item(0)->flags(), Qt::NoItemFlags);
      QVERIFY(list->item(0)->text().contains(QStringLiteral("Invalid"), Qt::CaseInsensitive));
    }

    bufferSvc.closeBuffer(writableBuf.id());

    // Re-open as read-only: can select existing.txt, cannot create missing.txt.
    FileOpenSettings roSettings;
    roSettings.m_readOnly = true;
    Buffer2 roBuf = bufferSvc.openBuffer(
        NodeIdentifier{fixture.nb1Id, QStringLiteral("docs/guide.md")}, roSettings);
    QVERIFY(roBuf.isValid());
    QVERIFY(roBuf.isReadOnly());

    LocationInputWithBrowseButton widget;
    widget.setSearchContext(&fixture.services, fixture.nb1Id, roBuf.id());
    widget.show();
    QVERIFY(QTest::qWaitForWindowExposed(&widget));
    auto *lineEdit = widget.findChild<QLineEdit *>();
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("!existing"));
    QApplication::processEvents();
    QListWidget *list = findCandidateList(&widget);
    QVERIFY(list && list->count() == 1);
    QCOMPARE(list->item(0)->text(), QStringLiteral("existing.txt"));
    QVERIFY(list->item(0)->flags() != Qt::NoItemFlags);

    lineEdit->setText(QStringLiteral("!missing.txt"));
    QApplication::processEvents();
    QVERIFY(list && list->count() == 1);
    QCOMPARE(list->item(0)->flags(), Qt::NoItemFlags);
    QVERIFY(!list->item(0)->text().contains(QStringLiteral("Create"), Qt::CaseInsensitive));

    bufferSvc.closeBuffer(roBuf.id());
  }
}

void TestLocationInputWithBrowseButton::testNoteCreationWhenNoMatchAndLifecycle() {
  HookManager hookMgr;
  NotebookIoGate ioGate;
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  fixture.notebookSvc->setHookManager(&hookMgr);
  fixture.services.registerService<HookManager>(&hookMgr);
  fixture.services.registerService<NotebookIoGate>(&ioGate);
  const QString docsDir = QDir(fixture.nb1Root).filePath(QStringLiteral("docs"));

  // 1. Existing nested file path ("docs/guide.md") selects existing File, NOT CreateNote.
  //    Existing nested folder path ("docs/guide_dir") selects Folder when allowed, NOT File.
  {
    LocationInputWithBrowseButton widget;
    widget.setBrowseType(LocationInputWithBrowseButton::File);
    widget.setSearchContext(&fixture.services, fixture.nb1Id);
    widget.show();
    QVERIFY(QTest::qWaitForWindowExposed(&widget));
    auto *lineEdit = widget.findChild<QLineEdit *>();
    QVERIFY(lineEdit);
    lineEdit->setFocus();

    lineEdit->setText(QStringLiteral("docs/guide.md"));
    QFrame *popup = findCandidatePopup(&widget);
    QListWidget *list = findCandidateList(&widget);
    QTRY_VERIFY_WITH_TIMEOUT(popup && popup->isVisible() && list && list->count() == 1, 3000);
    QCOMPARE(list->item(0)->text(), QStringLiteral("docs/guide.md"));
    QTest::keyClick(lineEdit, Qt::Key_Return);
    QVERIFY(!widget.hasPendingCreation());
    QCOMPARE(QDir::cleanPath(widget.text()), QDir::cleanPath(fixture.notebookSvc->buildAbsolutePath(
                                                 fixture.nb1Id, QStringLiteral("docs/guide.md"))));

    // Existing folder in File-only mode must NOT be selectable or offered as CreateNote.
    lineEdit->setText(QStringLiteral("docs/guide_dir"));
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible() && list->count() == 1, 3000);
    QCOMPARE(list->item(0)->flags(), Qt::NoItemFlags);
    QVERIFY(!list->item(0)->text().contains(QStringLiteral("Create"), Qt::CaseInsensitive));

    // Existing folder in Folder-only mode IS selectable as Folder.
    widget.setBrowseType(LocationInputWithBrowseButton::Folder);
    lineEdit->clear();
    lineEdit->setText(QStringLiteral("docs/guide_dir"));
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible() && list->count() == 1 &&
                                 list->item(0)->text() == QStringLiteral("docs/guide_dir"),
                             3000);
    QVERIFY(list->item(0)->flags() != Qt::NoItemFlags);
  }

  // 2. Non-existent nested note in current notebook: deferred until accept, cancel leaves no
  //    folder or file on disk; Browse cancel preserves pending creation; OK creates folder+note.
  {
    const QString relPath = QStringLiteral("new_dir/sub_dir/plan.md");
    const QString absNotePath = fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, relPath);
    const QString absTopFolder =
        fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("new_dir"));

    // 2a. Confirm CreateNote then Reject -> nothing created on disk.
    {
      LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
      dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true);
      auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
      auto *lineEdit = urlInput->findChild<QLineEdit *>();

      bool sawCreateRow = false;
      bool pendingBeforeReject = false;
      QTimer::singleShot(30, &dialog, [&]() {
        lineEdit->setFocus();
        lineEdit->setText(relPath);
        QFrame *popup = findCandidatePopup(urlInput);
        QListWidget *list = findCandidateList(urlInput);
        QTRY_VERIFY_WITH_TIMEOUT(popup && popup->isVisible() && list && list->count() == 1, 3000);
        sawCreateRow = list->item(0)->text().contains(relPath);
        QTest::keyClick(lineEdit, Qt::Key_Return);
        pendingBeforeReject = urlInput->hasPendingNoteCreation();
        dialog.reject();
      });

      QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Rejected));
      QVERIFY(sawCreateRow);
      QVERIFY(pendingBeforeReject);
      QVERIFY(!QFileInfo::exists(absNotePath));
      QVERIFY(!QFileInfo::exists(absTopFolder));
    }

    // 2b. Confirm CreateNote -> Browse Cancel preserves pending -> OK creates folders+note & link.
    {
      LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
      dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true);
      LocationCreatedResource recorded;
      bool callbackCalled = false;
      dialog.setResourceCreatedCallback([&](const LocationCreatedResource &p_res) {
        callbackCalled = true;
        recorded = p_res;
      });

      auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
      auto *lineEdit = urlInput->findChild<QLineEdit *>();
      auto *box = dialog.findChild<QDialogButtonBox *>();
      QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

      bool browsePreservedPending = false;
      QTimer::singleShot(30, &dialog, [&]() {
        lineEdit->setFocus();
        lineEdit->setText(relPath);
        QFrame *popup = findCandidatePopup(urlInput);
        QListWidget *list = findCandidateList(urlInput);
        QTRY_VERIFY_WITH_TIMEOUT(popup && popup->isVisible() && list && list->count() == 1, 3000);
        QTest::keyClick(lineEdit, Qt::Key_Return);
        QVERIFY(urlInput->hasPendingNoteCreation());

        urlInput->setBrowseType(LocationInputWithBrowseButton::File, QStringLiteral("Pick File"));
        auto *browseBtn = urlInput->findChild<QPushButton *>();
        {
          DialogCapture capture;
          ScopedDialogInterceptor interceptor(&capture, QString(), false);
          browseBtn->click();
          browsePreservedPending = capture.opened && urlInput->hasPendingNoteCreation();
        }
        okBtn->click();
      });

      QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Accepted));
      QVERIFY(browsePreservedPending);
      QVERIFY(callbackCalled);
      QCOMPARE(recorded.kind, LocationCreatedResource::Kind::Note);
      QCOMPARE(recorded.notebookId, fixture.nb1Id);
      QCOMPARE(recorded.relativePath, relPath);
      QCOMPARE(recorded.createdTopFolder, QStringLiteral("new_dir"));
      QVERIFY(QFileInfo::exists(absNotePath));
      QCOMPARE(dialog.getLinkText(), QStringLiteral("plan.md"));
      QCOMPARE(dialog.getLinkUrl(), QStringLiteral("../new_dir/sub_dir/plan.md"));
    }
  }

  // 3. Create note under specified notebook ("@Second Notebook ...") -> absolute file:// URL.
  {
    const QString relPath = QStringLiteral("other_folder/remote_note.md");
    const QString expectedAbs = fixture.notebookSvc->buildAbsolutePath(fixture.nb2Id, relPath);

    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true);
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    auto *box = dialog.findChild<QDialogButtonBox *>();
    QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

    QTimer::singleShot(30, &dialog, [&]() {
      lineEdit->setFocus();
      lineEdit->setText(QStringLiteral("@Second Notebook ") + relPath);
      QFrame *popup = findCandidatePopup(urlInput);
      QListWidget *list = findCandidateList(urlInput);
      QTRY_VERIFY_WITH_TIMEOUT(popup && popup->isVisible() && list && list->count() == 1, 3000);
      QTest::keyClick(lineEdit, Qt::Key_Return);
      okBtn->click();
    });

    QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Accepted));
    QVERIFY(QFileInfo::exists(expectedAbs));
    QCOMPARE(dialog.getLinkUrl(), QUrl::fromLocalFile(expectedAbs).toString(QUrl::EncodeSpaces));
  }

  // 4. Busy NotebookIoGate: commit fails, warning shown, dialog stays open, nothing created.
  {
    const QString relPath = QStringLiteral("busy_folder/busy_note.md");
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true);
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    auto *box = dialog.findChild<QDialogButtonBox *>();
    QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

    bool warningShown = false;
    bool stillVisibleAfterFail = false;
    QTimer dismissMsgTimer;
    dismissMsgTimer.setInterval(15);
    connect(&dismissMsgTimer, &QTimer::timeout, &dismissMsgTimer, [&]() {
      for (QWidget *w : QApplication::topLevelWidgets()) {
        if (auto *mb = qobject_cast<QMessageBox *>(w)) {
          if (mb->isVisible()) {
            warningShown = true;
            dismissMsgTimer.stop();
            mb->accept();
            return;
          }
        }
      }
    });

    QTimer::singleShot(30, &dialog, [&]() {
      lineEdit->setFocus();
      lineEdit->setText(relPath);
      QFrame *popup = findCandidatePopup(urlInput);
      QListWidget *list = findCandidateList(urlInput);
      QTRY_VERIFY_WITH_TIMEOUT(popup && popup->isVisible() && list && list->count() == 1, 3000);
      QTest::keyClick(lineEdit, Qt::Key_Return);
      QVERIFY(urlInput->hasPendingNoteCreation());

      dismissMsgTimer.start();
      {
        NotebookIoGate::ScopedTryLock busyLock(ioGate, fixture.nb1Id, 0);
        QVERIFY(busyLock.isLocked());
        okBtn->click();
      }
      stillVisibleAfterFail = dialog.isVisible() && urlInput->hasPendingNoteCreation();
      dialog.reject();
    });

    QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Rejected));
    QVERIFY(warningShown);
    QVERIFY(stillVisibleAfterFail);
    QVERIFY(!QFileInfo::exists(fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, relPath)));
  }

  // 5. Hook destroying parent/dialog during NodeAfterCreate: callback still records created note
  //    including createdTopFolder, and rollbackCreatedResource deletes note & empty nested dirs
  //    while preserving pre-existing folders.
  {
    const QString relPath = QStringLiteral("docs/ephemeral_a/ephemeral_b/hook_note.md");
    QPointer<QWidget> owner(new QWidget());
    QPointer<LinkInsertDialog> dialog(
        new LinkInsertDialog(QStringLiteral("Insert Link"), QString(), QString(), false, owner));
    dialog->setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true);
    LocationCreatedResource recorded;
    bool callbackCalled = false;
    dialog->setResourceCreatedCallback([&](const LocationCreatedResource &p_res) {
      callbackCalled = true;
      recorded = p_res;
    });

    const int hookId =
        hookMgr.addAction(HookNames::NodeAfterCreate,
                          [&owner](HookContext &, const QVariantMap &) { delete owner.data(); });

    auto *urlInput = dialog->findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    auto *box = dialog->findChild<QDialogButtonBox *>();
    QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

    QTimer::singleShot(30, dialog, [&]() {
      lineEdit->setFocus();
      lineEdit->setText(relPath);
      QElapsedTimer timer;
      timer.start();
      while (timer.elapsed() < 3000) {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        QFrame *popup = findCandidatePopup(urlInput);
        QListWidget *list = findCandidateList(urlInput);
        if (popup && popup->isVisible() && list && list->count() == 1 &&
            list->item(0)->flags() != Qt::NoItemFlags) {
          break;
        }
      }
      QTest::keyClick(lineEdit, Qt::Key_Return);
      okBtn->click();
    });

    const int result = dialog->exec();
    hookMgr.removeAction(hookId);
    QVERIFY(!owner);
    QVERIFY(!dialog);
    QVERIFY(result != QDialog::Accepted);
    QVERIFY(callbackCalled);
    QCOMPARE(recorded.kind, LocationCreatedResource::Kind::Note);
    QCOMPARE(recorded.relativePath, relPath);
    QCOMPARE(recorded.createdTopFolder, QStringLiteral("docs/ephemeral_a"));

    QVERIFY(LocationInputSearchController::rollbackCreatedResource(&fixture.services, recorded));
    QVERIFY(!QFileInfo::exists(fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, relPath)));
    QVERIFY(!QFileInfo::exists(
        fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("docs/ephemeral_a"))));
    // Pre-existing 'docs' folder and 'docs/guide.md' must be preserved!
    QVERIFY(QFileInfo::exists(
        fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("docs/guide.md"))));
  }
}

void TestLocationInputWithBrowseButton::testNoteCreationEdgeCasesAndContainment() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  // 1. Read-only notebook does NOT offer CreateNote.
  {
    const QString roRoot = fixture.tempDir.filePath(QStringLiteral("nb_ro"));
    QDir().mkpath(roRoot);
    const QString roId = fixture.notebookSvc->createNotebook(
        roRoot, QStringLiteral(R"({"name":"ReadOnly NB"})"), NotebookType::Bundled);
    QVERIFY(!roId.isEmpty());
    QVERIFY(fixture.notebookSvc->closeNotebook(roId));
    const QString reopenedRoId =
        fixture.notebookSvc->openNotebookEx(roRoot, QStringLiteral(R"({"readOnly":true})"));
    QVERIFY(!reopenedRoId.isEmpty());

    LocationInputSearchController controller;
    controller.setContext(&fixture.services, reopenedRoId);
    QVector<LocationSearchCandidate> lastCandidates;
    connect(&controller, &LocationInputSearchController::candidatesReady, &controller,
            [&](const QVector<LocationSearchCandidate> &p_cands) { lastCandidates = p_cands; });

    controller.requestCandidates(QStringLiteral("cannot_create.md"), true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
    QCOMPARE(lastCandidates.size(), 1);
    QCOMPARE(lastCandidates.first().kind, LocationSearchCandidate::Kind::Message);

    fixture.notebookSvc->closeNotebook(reopenedRoId);
  }

  // 2. Folder-only browse mode does NOT offer CreateNote.
  {
    LocationInputSearchController controller;
    controller.setContext(&fixture.services, fixture.nb1Id);
    controller.setBrowsePermissions(false, true);
    QVector<LocationSearchCandidate> lastCandidates;
    connect(&controller, &LocationInputSearchController::candidatesReady, &controller,
            [&](const QVector<LocationSearchCandidate> &p_cands) { lastCandidates = p_cands; });

    controller.requestCandidates(QStringLiteral("only_folders.md"), true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
    QCOMPARE(lastCandidates.size(), 1);
    QCOMPARE(lastCandidates.first().kind, LocationSearchCandidate::Kind::Message);
  }

  // 3. Unindexed on-disk file collision does NOT offer CreateNote and commitPendingCreation
  //    refuses to overwrite if created concurrently.
  {
    const QString collisionRel = QStringLiteral("unindexed_existing.md");
    const QString collisionAbs = QDir(fixture.nb1Root).filePath(collisionRel);
    {
      QFile f(collisionAbs);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("keep me");
    }

    LocationInputSearchController controller;
    controller.setContext(&fixture.services, fixture.nb1Id);
    QVector<LocationSearchCandidate> lastCandidates;
    connect(&controller, &LocationInputSearchController::candidatesReady, &controller,
            [&](const QVector<LocationSearchCandidate> &p_cands) { lastCandidates = p_cands; });

    controller.requestCandidates(collisionRel, true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
    QCOMPARE(lastCandidates.size(), 1);
    QCOMPARE(lastCandidates.first().kind, LocationSearchCandidate::Kind::Message);

    // Concurrent collision after confirming CreateNote: commitPendingCreation must fail and
    // preserve existing file bytes.
    const QString raceRel = QStringLiteral("race_note.md");
    const QString raceAbs = QDir(fixture.nb1Root).filePath(raceRel);
    lastCandidates.clear();
    controller.requestCandidates(raceRel, true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
    QCOMPARE(lastCandidates.first().kind, LocationSearchCandidate::Kind::CreateNote);
    QVERIFY(controller.confirmCandidate(lastCandidates.first()).accepted);

    {
      QFile f(raceAbs);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("preexisting");
    }
    QString errMsg;
    QVERIFY(!controller.commitPendingCreation(&errMsg));
    QVERIFY(!errMsg.isEmpty());
    QFile check(raceAbs);
    QVERIFY(check.open(QIODevice::ReadOnly));
    QCOMPARE(check.readAll(), QByteArray("preexisting"));
  }

  // 4. Rollback must preserve newly created parent folder if an unindexed disk file exists inside.
  {
    LocationInputSearchController controller;
    controller.setContext(&fixture.services, fixture.nb1Id);
    QVector<LocationSearchCandidate> lastCandidates;
    connect(&controller, &LocationInputSearchController::candidatesReady, &controller,
            [&](const QVector<LocationSearchCandidate> &p_cands) { lastCandidates = p_cands; });

    LocationCreatedResource recorded;
    controller.setResourceCreatedCallback(
        [&](const LocationCreatedResource &p_res) { recorded = p_res; });

    const QString nestedRel = QStringLiteral("keep_parent/empty_child/temp_note.md");
    controller.requestCandidates(nestedRel, true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
    QCOMPARE(lastCandidates.first().kind, LocationSearchCandidate::Kind::CreateNote);
    QVERIFY(controller.confirmCandidate(lastCandidates.first()).accepted);
    QVERIFY(controller.commitPendingCreation());

    // Place an unindexed file in keep_parent; rollback should delete temp_note.md and
    // empty_child, but preserve keep_parent and the unindexed file.
    const QString unindexedFile =
        QDir(fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("keep_parent")))
            .filePath(QStringLiteral("keep_unindexed.txt"));
    {
      QFile f(unindexedFile);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("important");
    }

    QVERIFY(LocationInputSearchController::rollbackCreatedResource(&fixture.services, recorded));
    QVERIFY(!QFileInfo::exists(fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, nestedRel)));
    QVERIFY(!QFileInfo::exists(fixture.notebookSvc->buildAbsolutePath(
        fixture.nb1Id, QStringLiteral("keep_parent/empty_child"))));
    QVERIFY(QFileInfo::exists(unindexedFile));
  }

  // 5. Ancestor replaced by a regular file between confirmation and commit fails safely.
  {
    LocationInputSearchController controller;
    controller.setContext(&fixture.services, fixture.nb1Id);
    QVector<LocationSearchCandidate> lastCandidates;
    connect(&controller, &LocationInputSearchController::candidatesReady, &controller,
            [&](const QVector<LocationSearchCandidate> &p_cands) { lastCandidates = p_cands; });

    const QString relPath = QStringLiteral("replaced_ancestor/note.md");
    controller.requestCandidates(relPath, true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
    QCOMPARE(lastCandidates.first().kind, LocationSearchCandidate::Kind::CreateNote);
    QVERIFY(controller.confirmCandidate(lastCandidates.first()).accepted);

    const QString blockerFile = QDir(fixture.nb1Root).filePath(QStringLiteral("replaced_ancestor"));
    {
      QFile f(blockerFile);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("file-not-dir");
    }

    QString errMsg;
    QVERIFY(!controller.commitPendingCreation(&errMsg));
    QVERIFY(!errMsg.isEmpty());
    QVERIFY(QFileInfo(blockerFile).isFile());
  }
}

void TestLocationInputWithBrowseButton::testTabAutoCompleteAndFolderChildrenListing() {
  HookManager hookMgr;
  NotebookIoGate ioGate;
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  BufferService bufferSvc(fixture.ctx, &hookMgr, &ioGate, AutoSavePolicy::None);
  fixture.services.registerService<BufferService>(&bufferSvc);

  // Seed special-prefix root files in nb1 to test ambiguous unprefixed Tab completion.
  fixture.notebookSvc->createFile(fixture.nb1Id, QString(), QStringLiteral("#hash_note.md"));
  fixture.notebookSvc->createFile(fixture.nb1Id, QString(), QStringLiteral("!bang_note.md"));

  // 1. Folder Tab completion -> trailing '/' lists direct children -> incremental subfolder filter
  //    -> nested empty folder -> Tab on CreateNote does not arm pending creation -> Enter arms it.
  {
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    auto *input = new LocationInputWithBrowseButton(&host);
    auto *nextFocus = new QLineEdit(&host);
    input->setBrowseType(LocationInputWithBrowseButton::File |
                         LocationInputWithBrowseButton::Folder);
    input->setSearchContext(&fixture.services, fixture.nb1Id);
    layout->addWidget(input);
    layout->addWidget(nextFocus);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    auto *lineEdit = input->findChild<QLineEdit *>();
    QVERIFY(lineEdit);
    lineEdit->setFocus();
    QApplication::processEvents();

    // Empty field shows non-selectable Usage popup: Tab must NOT be swallowed (moves focus).
    QFrame *popup = findCandidatePopup(input);
    QListWidget *list = findCandidateList(input);
    QVERIFY(popup && popup->isVisible() && list && list->count() >= 3);
    QTest::keyClick(lineEdit, Qt::Key_Tab);
    QApplication::processEvents();
    QVERIFY(!lineEdit->hasFocus());

    // Focus back and search "docs" -> select folder "docs" -> press Tab -> "docs/" & direct
    // children listed.
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("docs"));
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible() && list->count() >= 1 &&
                                 list->item(0)->text() == QStringLiteral("docs"),
                             3000);
    QTest::keyClick(lineEdit, Qt::Key_Tab);
    QCOMPARE(lineEdit->text(), QStringLiteral("docs/"));
    QVERIFY(!input->hasPendingCreation());
    QVERIFY(popup->isVisible());
    QCOMPARE(list->count(), 3); // guide_dir, guide.md, my note #1.md

    // Incremental filter inside docs/: "docs/g" -> matches guide_dir and guide.md.
    lineEdit->setText(QStringLiteral("docs/g"));
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible() && list->count() == 2, 3000);
    QCOMPARE(list->item(0)->text(), QStringLiteral("docs/guide_dir"));
    QCOMPARE(list->item(1)->text(), QStringLiteral("docs/guide.md"));

    // Tab on docs/guide_dir -> "docs/guide_dir/" and shows empty folder message.
    QTest::keyClick(lineEdit, Qt::Key_Tab);
    QCOMPARE(lineEdit->text(), QStringLiteral("docs/guide_dir/"));
    QVERIFY(popup->isVisible());
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->item(0)->flags(), Qt::NoItemFlags);
    QVERIFY(list->item(0)->text().contains(QStringLiteral("empty"), Qt::CaseInsensitive));

    // Typing a new note name inside empty folder -> CreateNote; Tab keeps search mode without
    // arming pending creation; Enter arms pending creation.
    lineEdit->setText(QStringLiteral("docs/guide_dir/new_child.md"));
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible() && list->count() == 1 &&
                                 list->item(0)->flags() != Qt::NoItemFlags,
                             3000);
    QTest::keyClick(lineEdit, Qt::Key_Tab);
    QCOMPARE(lineEdit->text(), QStringLiteral("docs/guide_dir/new_child.md"));
    QVERIFY(!input->hasPendingCreation());

    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible() && list->count() == 1 &&
                                 list->item(0)->flags() != Qt::NoItemFlags,
                             3000);
    QTest::keyClick(lineEdit, Qt::Key_Return);
    QVERIFY(input->hasPendingNoteCreation());
    QCOMPARE(input->pendingNoteRelativePath(), QStringLiteral("docs/guide_dir/new_child.md"));

    // Tab on File candidate completes to relative path without expanding to absolute path.
    lineEdit->setText(QStringLiteral("guide.md"));
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible() && list->count() == 1 &&
                                 list->item(0)->text() == QStringLiteral("docs/guide.md"),
                             3000);
    QTest::keyClick(lineEdit, Qt::Key_Tab);
    QCOMPARE(lineEdit->text(), QStringLiteral("docs/guide.md"));
    QVERIFY(!QDir::isAbsolutePath(lineEdit->text()));

    // Shift+Tab must NOT be swallowed even with selectable candidate visible.
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible() && list->count() == 1 &&
                                 list->item(0)->flags() != Qt::NoItemFlags,
                             3000);
    QTest::keyClick(lineEdit, Qt::Key_Backtab);
    QApplication::processEvents();
    QVERIFY(!lineEdit->hasFocus());
  }

  // 2. Tab on Notebook & cross-notebook Folder preserves "@Second Notebook " prefix.
  {
    LocationInputWithBrowseButton widget;
    widget.setBrowseType(LocationInputWithBrowseButton::File |
                         LocationInputWithBrowseButton::Folder);
    widget.setSearchContext(&fixture.services, fixture.nb1Id);
    widget.show();
    QVERIFY(QTest::qWaitForWindowExposed(&widget));

    auto *lineEdit = widget.findChild<QLineEdit *>();
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("@Sec"));
    QApplication::processEvents();
    QFrame *popup = findCandidatePopup(&widget);
    QListWidget *list = findCandidateList(&widget);
    QVERIFY(popup && popup->isVisible() && list && list->count() == 1);

    QTest::keyClick(lineEdit, Qt::Key_Tab);
    QCOMPARE(lineEdit->text(), QStringLiteral("@Second Notebook "));

    lineEdit->setText(QStringLiteral("@Second Notebook beta_dir"));
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible() && list->count() == 1 &&
                                 list->item(0)->text() == QStringLiteral("beta_dir"),
                             3000);
    QTest::keyClick(lineEdit, Qt::Key_Tab);
    QCOMPARE(lineEdit->text(), QStringLiteral("@Second Notebook beta_dir/"));
    QVERIFY(popup->isVisible());
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->item(0)->flags(), Qt::NoItemFlags);
  }

  // 3. Tab on Attachment ("!rep") completes to "!report.pdf" without exiting '!' mode.
  {
    Buffer2 buf =
        bufferSvc.openBuffer(NodeIdentifier{fixture.nb1Id, QStringLiteral("docs/guide.md")});
    QVERIFY(buf.isValid());
    QTemporaryDir seedDir;
    QVERIFY(seedDir.isValid());
    const QString seedFile = seedDir.filePath(QStringLiteral("report.pdf"));
    {
      QFile f(seedFile);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("pdf");
    }
    QCOMPARE(buf.insertAttachment(seedFile), QStringLiteral("report.pdf"));

    LocationInputWithBrowseButton widget;
    widget.setSearchContext(&fixture.services, fixture.nb1Id, buf.id());
    widget.show();
    QVERIFY(QTest::qWaitForWindowExposed(&widget));

    auto *lineEdit = widget.findChild<QLineEdit *>();
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("!rep"));
    QApplication::processEvents();
    QTest::keyClick(lineEdit, Qt::Key_Tab);
    QCOMPARE(lineEdit->text(), QStringLiteral("!report.pdf"));
    QVERIFY(!widget.hasPendingCreation());

    bufferSvc.closeBuffer(buf.id());
  }

  // 4. Unprefixed legal filenames starting with '#' or '!' get explicit "@<notebook> " prefix
  //    on Tab so reparsing stays in NodeSearch (does not switch to PassThrough or Attachment).
  {
    LocationInputSearchController controller;
    controller.setContext(&fixture.services, fixture.nb1Id);
    QVector<LocationSearchCandidate> lastCandidates;
    connect(&controller, &LocationInputSearchController::candidatesReady, &controller,
            [&](const QVector<LocationSearchCandidate> &p_cands) { lastCandidates = p_cands; });

    controller.requestCandidates(QStringLiteral("hash_note"), true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
    QCOMPARE(lastCandidates.first().relativePath, QStringLiteral("#hash_note.md"));
    const auto hashDone = controller.completeCandidate(lastCandidates.first());
    QVERIFY(hashDone.accepted);
    QCOMPARE(hashDone.updatedInputText, QStringLiteral("@Alpha Notes #hash_note.md"));

    // Reparsing the completed text stays in NodeSearch on nb1Id.
    lastCandidates.clear();
    controller.requestCandidates(hashDone.updatedInputText, true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
    QCOMPARE(lastCandidates.first().kind, LocationSearchCandidate::Kind::File);
    QCOMPARE(lastCandidates.first().notebookId, fixture.nb1Id);
    QCOMPARE(lastCandidates.first().relativePath, QStringLiteral("#hash_note.md"));

    // Same for "!bang_note.md".
    lastCandidates.clear();
    controller.requestCandidates(QStringLiteral("bang_note"), true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
    QCOMPARE(lastCandidates.first().relativePath, QStringLiteral("!bang_note.md"));
    const auto bangDone = controller.completeCandidate(lastCandidates.first());
    QVERIFY(bangDone.accepted);
    QCOMPARE(bangDone.updatedInputText, QStringLiteral("@Alpha Notes !bang_note.md"));
  }

  // 5. Overlapping notebook names ("Notes" vs "Notes Work"): completing a file named
  //    "Work plan.md" inside "Notes" pins "Notes" ID so reparsing does not switch to "Notes Work".
  {
    const QString nbARoot = fixture.tempDir.filePath(QStringLiteral("nb_notes"));
    const QString nbBRoot = fixture.tempDir.filePath(QStringLiteral("nb_notes_work"));
    QDir().mkpath(nbARoot);
    QDir().mkpath(nbBRoot);
    const QString nbAId = fixture.notebookSvc->createNotebook(
        nbARoot, QStringLiteral(R"({"name":"Notes"})"), NotebookType::Bundled);
    const QString nbBId = fixture.notebookSvc->createNotebook(
        nbBRoot, QStringLiteral(R"({"name":"Notes Work"})"), NotebookType::Bundled);
    QVERIFY(!nbAId.isEmpty() && !nbBId.isEmpty());
    fixture.notebookSvc->createFile(nbAId, QString(), QStringLiteral("Work plan.md"));

    LocationInputSearchController controller;
    controller.setContext(&fixture.services, fixture.nb1Id);
    QVector<LocationSearchCandidate> lastCandidates;
    connect(&controller, &LocationInputSearchController::candidatesReady, &controller,
            [&](const QVector<LocationSearchCandidate> &p_cands) { lastCandidates = p_cands; });

    controller.requestCandidates(QStringLiteral("@Notes plan"), true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
    QCOMPARE(lastCandidates.first().notebookId, nbAId);
    QCOMPARE(lastCandidates.first().relativePath, QStringLiteral("Work plan.md"));

    const auto done = controller.completeCandidate(lastCandidates.first());
    QVERIFY(done.accepted);
    QCOMPARE(done.updatedInputText, QStringLiteral("@Notes Work plan.md"));

    // Reparsing must stay pinned to nbAId ("Notes"), NOT switch to nbBId ("Notes Work").
    lastCandidates.clear();
    controller.requestCandidates(done.updatedInputText, true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
    QCOMPARE(lastCandidates.first().kind, LocationSearchCandidate::Kind::File);
    QCOMPARE(lastCandidates.first().notebookId, nbAId);
    QCOMPARE(lastCandidates.first().relativePath, QStringLiteral("Work plan.md"));

    fixture.notebookSvc->closeNotebook(nbAId);
    fixture.notebookSvc->closeNotebook(nbBId);
  }
}

void TestLocationInputWithBrowseButton::testLinkInsertDialogAutoCompletedTextUpdatesWithUrl() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  const QString docsDir = QDir(fixture.nb1Root).filePath(QStringLiteral("docs"));

  // 1. Typing incrementally through folders ("docs/g" -> "docs/guide_dir/final_note.md") updates
  //    auto-completed Link Text instead of staying stuck on "g", and committing updates it too.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true);
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    auto *box = dialog.findChild<QDialogButtonBox *>();
    QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

    QTimer::singleShot(30, &dialog, [&]() {
      lineEdit->setFocus();
      lineEdit->setText(QStringLiteral("docs/g"));
      QApplication::processEvents();
      QCOMPARE(dialog.getLinkText(), QStringLiteral("g"));

      lineEdit->setText(QStringLiteral("docs/guide_dir/final_note.md"));
      QApplication::processEvents();
      QCOMPARE(dialog.getLinkText(), QStringLiteral("final_note.md"));

      QTest::keyClick(lineEdit, Qt::Key_Return);
      QVERIFY(urlInput->hasPendingNoteCreation());
      QCOMPARE(dialog.getLinkText(), QStringLiteral("final_note.md"));
      okBtn->click();
    });

    QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Accepted));
    QCOMPARE(dialog.getLinkText(), QStringLiteral("final_note.md"));
    QCOMPARE(dialog.getLinkUrl(), QStringLiteral("./guide_dir/final_note.md"));
  }

  // 2. Pre-populated or user-edited Link Text is preserved when URL changes.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QStringLiteral("Custom Title"),
                            QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true);
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    urlInput->setText(QStringLiteral("docs/guide.md"));
    QCOMPARE(dialog.getLinkText(), QStringLiteral("Custom Title"));
  }
}

void TestLocationInputWithBrowseButton::testFileOutlineExtractorMarkdownAndMindMap() {
  // Markdown: duplicate headings and nested levels match HeadingSlugger / MarkdownHtmlRenderer.
  {
    const QByteArray md = "# Intro\n\n## Details\n\n## Details\n\n### Sub Section\n";
    QString err;
    const auto items =
        FileOutlineExtractor::extractFromBytes(FileOutlineExtractor::Format::Markdown, md, &err);
    QVERIFY(err.isEmpty());
    QCOMPARE(items.size(), 4);
    QCOMPARE(items[0].title, QStringLiteral("Intro"));
    QCOMPARE(items[0].anchor, QStringLiteral("intro"));
    QCOMPARE(items[0].level, 1);
    QCOMPARE(items[1].anchor, QStringLiteral("details"));
    QCOMPARE(items[2].anchor, QStringLiteral("details-1"));
    QCOMPARE(items[3].anchor, QStringLiteral("sub-section"));
    QCOMPARE(items[3].level, 3);
  }

  // MindMap: preorder traversal with stable node IDs (not slugified topics) and orphans.
  {
    const QByteArray mm = R"({
      "schemaVersion": 1,
      "rootId": "r1",
      "orphanIds": ["o1"],
      "nodes": [
        {"id": "r1", "topic": "Root Topic", "children": ["c1", "c2"]},
        {"id": "c1", "topic": "First Child", "children": []},
        {"id": "c2", "topic": "", "children": []},
        {"id": "o1", "topic": "Orphan Root", "children": []}
      ],
      "crossLinks": []
    })";
    QString err;
    const auto items =
        FileOutlineExtractor::extractFromBytes(FileOutlineExtractor::Format::MindMap, mm, &err);
    QVERIFY(err.isEmpty());
    QCOMPARE(items.size(), 4);
    QCOMPARE(items[0].title, QStringLiteral("Root Topic"));
    QCOMPARE(items[0].anchor, QStringLiteral("r1"));
    QCOMPARE(items[0].level, 1);
    QCOMPARE(items[1].title, QStringLiteral("First Child"));
    QCOMPARE(items[1].anchor, QStringLiteral("c1"));
    QCOMPARE(items[1].level, 2);
    QCOMPARE(items[2].title, QStringLiteral("(untitled)"));
    QCOMPARE(items[2].anchor, QStringLiteral("c2"));
    QCOMPARE(items[3].title, QStringLiteral("Orphan Root"));
    QCOMPARE(items[3].anchor, QStringLiteral("o1"));
    QCOMPARE(items[3].level, 1);
  }
}

void TestLocationInputWithBrowseButton::testFileOutlineExtractorAsciiDoc() {
  using Format = FileOutlineExtractor::Format;
  QCOMPARE(FileOutlineExtractor::detectFormat({}, nullptr, QStringLiteral("aSCiIDoc")),
           Format::AsciiDoc);
  for (const auto &path :
       {QStringLiteral("note.ADOC"), QStringLiteral("note.asciidoc"), QStringLiteral("note.Asc")}) {
    QCOMPARE(FileOutlineExtractor::detectFormat(path), Format::AsciiDoc);
  }
  // An available registry that has no association wins over all suffix fallbacks.
  FileTypeCoreService noMappings(nullptr, QStringLiteral("en_US"));
  QCOMPARE(FileOutlineExtractor::detectFormat(QStringLiteral("note.asc"), &noMappings),
           Format::Unsupported);

  QString error;
  const QByteArray source = QStringLiteral("= Caf\u00e9\r\n\r\n[[_doctitle]]\r\n== First\r\n\r\n"
                                           "=== Nested\r\n\r\n----\r\n== Not a section\r\n----\r\n")
                                .toUtf8();
  const auto items = FileOutlineExtractor::extractFromBytes(Format::AsciiDoc, source, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(items.size(), 3);
  QCOMPARE(items[0].title, QStringLiteral("Caf\u00e9"));
  QCOMPARE(items[0].anchor, QStringLiteral("_doctitle"));
  QCOMPARE(items[0].level, 1);
  QCOMPARE(items[1].title, QStringLiteral("First"));
  QCOMPARE(items[1].anchor, QStringLiteral("_doctitle-2"));
  QCOMPARE(items[1].level, 2);
  QCOMPARE(items[2].anchor, QStringLiteral("_nested"));
  QCOMPARE(items[2].level, 3);

  const auto untitled =
      FileOutlineExtractor::extractFromBytes(Format::AsciiDoc, "== First\n\n=== Nested\n", &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(untitled.size(), 2);
  QCOMPARE(untitled[0].anchor, QStringLiteral("_first"));
  QCOMPARE(untitled[0].level, 1);
  QCOMPARE(untitled[1].anchor, items[2].anchor);
  QCOMPARE(untitled[1].level, 2);
  QVERIFY(FileOutlineExtractor::extractFromBytes(Format::AsciiDoc, {}, &error).isEmpty());
  QVERIFY(error.isEmpty());
}

void TestLocationInputWithBrowseButton::testHeadingSearchUnopenedAsciiDoc() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());
  FileTypeCoreService fileTypeSvc(fixture.ctx, QStringLiteral("en_US"));
  fixture.services.registerService<FileTypeCoreService>(&fileTypeSvc);
  const QString path = fixture.tempDir.filePath(QStringLiteral("guide.adoc"));
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  const QByteArray source = "= Guide\n\n[[stable-id]]\n== Setup Instructions\n\n== Other\n";
  QCOMPARE(file.write(source), source.size());
  file.close();

  QVector<LocationSearchCandidate> candidates;
  LocationInputSearchController controller;
  controller.setContext(&fixture.services, fixture.nb1Id);
  connect(&controller, &LocationInputSearchController::candidatesReady,
          [&](const QVector<LocationSearchCandidate> &p_items) { candidates = p_items; });
  controller.requestCandidates(path + QStringLiteral("#setup"), true);
  QTRY_VERIFY_WITH_TIMEOUT(!candidates.isEmpty() &&
                               candidates.first().kind == LocationSearchCandidate::Kind::Heading,
                           3000);
  QCOMPARE(candidates.size(), 1);
  QCOMPARE(candidates.first().headingTitle, QStringLiteral("Setup Instructions"));
  QCOMPARE(candidates.first().headingAnchor, QStringLiteral("stable-id"));
  QCOMPARE(candidates.first().headingLevel, 2);
  const auto confirmed = controller.confirmCandidate(candidates.first());
  QVERIFY(confirmed.accepted);
  QCOMPARE(confirmed.updatedInputText, path + QStringLiteral("#stable-id"));

  QVERIFY(file.open(QIODevice::WriteOnly));
  QVERIFY(file.resize(FileOutlineExtractor::kMaxFileSizeBytes + 1));
  file.close();
  QString error;
  QVERIFY(
      FileOutlineExtractor::extractFromFile(path, FileOutlineExtractor::Format::AsciiDoc, &error)
          .isEmpty());
  QVERIFY(!error.isEmpty());
}

void TestLocationInputWithBrowseButton::testFileOutlineExtractorRichText() {
  using Format = FileOutlineExtractor::Format;
  QCOMPARE(FileOutlineExtractor::detectFormat({}, nullptr, QStringLiteral("rIcHtExT")),
           Format::RichText);
  QCOMPARE(FileOutlineExtractor::detectFormat(QStringLiteral("note.VHTML")), Format::RichText);
  QCOMPARE(FileOutlineExtractor::detectFormat(QStringLiteral("page.html")), Format::Unsupported);
  // An available registry that has no association wins over all suffix fallbacks.
  FileTypeCoreService noMappings(nullptr, QStringLiteral("en_US"));
  QCOMPARE(FileOutlineExtractor::detectFormat(QStringLiteral("note.vhtml"), &noMappings),
           Format::Unsupported);

  const QByteArray html = QStringLiteral("<!DOCTYPE HTML><html><body>"
                                         "<h1>Caf\u00e9</h1>"
                                         "<h2>   </h2>"
                                         "<h2>1. Same Title</h2>"
                                         "<h3>2. Same<br/>Title</h3>"
                                         "<h4>!!!</h4>"
                                         "<pre><h1>Not a heading</h1></pre>"
                                         "<p>Paragraph</p>"
                                         "<h6>Deepest</h6>"
                                         "</body></html>")
                              .toUtf8();

  QString error;
  const auto items = FileOutlineExtractor::extractFromBytes(Format::RichText, html, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(items.size(), 5);
  QCOMPARE(items[0].title, QStringLiteral("Caf\u00e9"));
  QCOMPARE(items[0].anchor, QStringLiteral("caf\u00e9"));
  QCOMPARE(items[0].level, 1);
  QCOMPARE(items[1].title, QStringLiteral("1. Same Title"));
  QCOMPARE(items[1].anchor, QStringLiteral("same-title"));
  QCOMPARE(items[1].level, 2);
  QCOMPARE(items[2].title, QStringLiteral("2. Same Title"));
  QCOMPARE(items[2].anchor, QStringLiteral("same-title-1"));
  QCOMPARE(items[2].level, 3);
  QCOMPARE(items[3].title, QStringLiteral("!!!"));
  QCOMPARE(items[3].anchor, QStringLiteral("!!!"));
  QCOMPARE(items[3].level, 4);
  QCOMPARE(items[4].title, QStringLiteral("Deepest"));
  QCOMPARE(items[4].anchor, QStringLiteral("deepest"));
  QCOMPARE(items[4].level, 6);

  // Worker-thread extraction actually runs off the GUI thread and matches GUI-thread output.
  const Qt::HANDLE mainThreadId = QThread::currentThreadId();
  struct WorkerOutput {
    QVector<FileOutlineItem> items;
    QString error;
    Qt::HANDLE threadId = nullptr;
  };
  QFutureWatcher<WorkerOutput> watcher;
  bool finished = false;
  QObject::connect(&watcher, &QFutureWatcher<WorkerOutput>::finished, &watcher,
                   [&finished]() { finished = true; });
  watcher.setFuture(QtConcurrent::run([html]() {
    WorkerOutput out;
    out.threadId = QThread::currentThreadId();
    out.items = FileOutlineExtractor::extractFromBytes(Format::RichText, html, &out.error);
    return out;
  }));
  QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
  const WorkerOutput workerResult = watcher.result();
  QVERIFY(workerResult.threadId != mainThreadId);
  QVERIFY2(workerResult.error.isEmpty(), qPrintable(workerResult.error));
  QCOMPARE(workerResult.items, items);

  // Malformed HTML is parsed tolerantly to match RichTextViewWindow loading.
  const auto malformed = FileOutlineExtractor::extractFromBytes(
      Format::RichText, QByteArray("<h1>Unclosed Heading"), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(malformed.size(), 1);
  QCOMPARE(malformed[0].title, QStringLiteral("Unclosed Heading"));
  QCOMPARE(malformed[0].anchor, QStringLiteral("unclosed-heading"));

  // Empty / whitespace-only returns empty without error; NUL bytes fail closed.
  QVERIFY(FileOutlineExtractor::extractFromBytes(Format::RichText, {}, &error).isEmpty());
  QVERIFY(error.isEmpty());
  QVERIFY(FileOutlineExtractor::extractFromBytes(Format::RichText, QByteArray("   \n\t "), &error)
              .isEmpty());
  QVERIFY(error.isEmpty());
  QByteArray withNul("<h1>Bad</h1>");
  withNul.append('\0');
  QVERIFY(FileOutlineExtractor::extractFromBytes(Format::RichText, withNul, &error).isEmpty());
  QVERIFY(!error.isEmpty());
}

void TestLocationInputWithBrowseButton::testHeadingSearchRichTextCurrentBufferAndUnopenedFile() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  HookManager hookMgr;
  NotebookIoGate ioGate;
  BufferService bufferSvc(fixture.ctx, &hookMgr, &ioGate, AutoSavePolicy::None);
  FileTypeCoreService fileTypeSvc(fixture.ctx, QStringLiteral("en_US"));
  fixture.services.registerService<HookManager>(&hookMgr);
  fixture.services.registerService<BufferService>(&bufferSvc);
  fixture.services.registerService<FileTypeCoreService>(&fileTypeSvc);

  const QString noteAbsPath =
      fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("docs/rich.vhtml"));
  {
    QFile f(noteAbsPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("<html><body><h1>Saved Rich Heading</h1></body></html>");
  }

  Buffer2 buf = bufferSvc.openBuffer({fixture.nb1Id, QStringLiteral("docs/rich.vhtml")});
  QVERIFY(buf.isValid());

  // 1. Bare '#' reads unsaved active writer content for the open RichText buffer.
  QString unsavedHtml =
      QStringLiteral("<html><body><h1>Saved Rich Heading</h1><h2>Unsaved Rich Section</h2>"
                     "<pre><h2>Code Not Heading</h2></pre></body></html>");
  bool captureOk = true;
  constexpr quintptr kWriterKey = 77;
  bufferSvc.registerActiveWriter(buf.id(), kWriterKey, [&unsavedHtml, &captureOk]() -> QString {
    if (!captureOk) {
      throw std::runtime_error("capture failed");
    }
    return unsavedHtml;
  });

  LocationInputSearchController controller;
  controller.setContext(&fixture.services, fixture.nb1Id, buf.id());

  QVector<LocationSearchCandidate> lastCandidates;
  QObject::connect(&controller, &LocationInputSearchController::candidatesReady,
                   [&](const QVector<LocationSearchCandidate> &p_c) { lastCandidates = p_c; });

  controller.requestCandidates(QStringLiteral("#"), true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() && lastCandidates.first().kind ==
                                                            LocationSearchCandidate::Kind::Heading,
                           3000);
  QCOMPARE(lastCandidates.size(), 2);
  QCOMPARE(lastCandidates[0].headingTitle, QStringLiteral("Saved Rich Heading"));
  QCOMPARE(lastCandidates[0].headingAnchor, QStringLiteral("saved-rich-heading"));
  QCOMPARE(lastCandidates[1].headingTitle, QStringLiteral("Unsaved Rich Section"));
  QCOMPARE(lastCandidates[1].headingAnchor, QStringLiteral("unsaved-rich-section"));

  const auto confirmed = controller.confirmCandidate(lastCandidates[1]);
  QVERIFY(confirmed.accepted);
  QCOMPARE(confirmed.updatedInputText, QStringLiteral("#unsaved-rich-section"));

  // 2. Active writer capture failure fails closed (does not fall back to stale core bytes).
  captureOk = false;
  lastCandidates.clear();
  controller.requestCandidates(QStringLiteral("#"), true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
  QCOMPARE(lastCandidates.first().kind, LocationSearchCandidate::Kind::Message);
  bufferSvc.unregisterActiveWriter(buf.id(), kWriterKey);

  // 3. Unopened .vhtml file target extracts headings from disk.
  const QString diskPath = fixture.tempDir.filePath(QStringLiteral("external.vhtml"));
  {
    QFile f(diskPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("<html><body><h1>External Title</h1><h2>Setup Steps</h2></body></html>");
  }
  lastCandidates.clear();
  controller.requestCandidates(diskPath + QStringLiteral("#setup"), true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() && lastCandidates.first().kind ==
                                                            LocationSearchCandidate::Kind::Heading,
                           3000);
  QCOMPARE(lastCandidates.size(), 1);
  QCOMPARE(lastCandidates[0].headingTitle, QStringLiteral("Setup Steps"));
  QCOMPARE(lastCandidates[0].headingAnchor, QStringLiteral("setup-steps"));
  const auto diskConfirmed = controller.confirmCandidate(lastCandidates[0]);
  QVERIFY(diskConfirmed.accepted);
  QCOMPARE(diskConfirmed.updatedInputText, diskPath + QStringLiteral("#setup-steps"));

  // 4. Oversized .vhtml file fails closed.
  {
    QFile f(diskPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QVERIFY(f.resize(FileOutlineExtractor::kMaxFileSizeBytes + 1));
  }
  QString sizeError;
  QVERIFY(FileOutlineExtractor::extractFromFile(diskPath, FileOutlineExtractor::Format::RichText,
                                                &sizeError)
              .isEmpty());
  QVERIFY(!sizeError.isEmpty());
}

void TestLocationInputWithBrowseButton::testLinkInsertDialogRichTextBareHeadingUnicode() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  HookManager hookMgr;
  NotebookIoGate ioGate;
  BufferService bufferSvc(fixture.ctx, &hookMgr, &ioGate, AutoSavePolicy::None);
  FileTypeCoreService fileTypeSvc(fixture.ctx, QStringLiteral("en_US"));
  fixture.services.registerService<HookManager>(&hookMgr);
  fixture.services.registerService<BufferService>(&bufferSvc);
  fixture.services.registerService<FileTypeCoreService>(&fileTypeSvc);

  const QString docsDir = QDir(fixture.nb1Root).filePath(QStringLiteral("docs"));
  const QString richNoteAbs =
      fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("docs/unicode.vhtml"));
  {
    QFile f(richNoteAbs);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(QStringLiteral("<html><body><h1>Caf\u00e9 Menu</h1><h2>Section Two</h2></body></html>")
                .toUtf8());
  }

  Buffer2 buf = bufferSvc.openBuffer({fixture.nb1Id, QStringLiteral("docs/unicode.vhtml")});
  QVERIFY(buf.isValid());

  LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
  dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, false, buf.id());
  auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
  auto *lineEdit = urlInput->findChild<QLineEdit *>();
  auto *box = dialog.findChild<QDialogButtonBox *>();
  QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

  QTimer::singleShot(30, &dialog, [&]() {
    const auto rejectIfStillOpen = qScopeGuard([&dialog]() {
      if (dialog.isVisible()) {
        dialog.reject();
      }
    });
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("#"));
    QTRY_VERIFY_WITH_TIMEOUT(dialog.findChild<QListWidget *>() &&
                                 dialog.findChild<QListWidget *>()->isVisible() &&
                                 dialog.findChild<QListWidget *>()->count() == 2 &&
                                 dialog.findChild<QListWidget *>()->item(0)->text().contains(
                                     QStringLiteral("Caf\u00e9 Menu")),
                             3000);
    QTest::keyClick(lineEdit, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(dialog.getLinkText(), QStringLiteral("Caf\u00e9 Menu"));
    okBtn->click();
  });
  QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Accepted));
  QCOMPARE(dialog.getLinkText(), QStringLiteral("Caf\u00e9 Menu"));
  QCOMPARE(dialog.getLinkUrl(), QStringLiteral("#caf%C3%A9-menu"));
}

void TestLocationInputWithBrowseButton::
    testLinkInsertDialogSelfHeadingTitleStripsSectionNumberAndExactAnchor() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  HookManager hookMgr;
  NotebookIoGate ioGate;
  BufferService bufferSvc(fixture.ctx, &hookMgr, &ioGate, AutoSavePolicy::None);
  FileTypeCoreService fileTypeSvc(fixture.ctx, QStringLiteral("en_US"));
  fixture.services.registerService<HookManager>(&hookMgr);
  fixture.services.registerService<BufferService>(&bufferSvc);
  fixture.services.registerService<FileTypeCoreService>(&fileTypeSvc);

  const QString docsDir = QDir(fixture.nb1Root).filePath(QStringLiteral("docs"));
  const QString currentAbs =
      fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("docs/current.md"));
  const QString otherAbs =
      fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("docs/other.md"));
  {
    QFile f(currentAbs);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("# 1.2. Deep Dive\n\n## 2026 Roadmap\n");
  }
  {
    QFile f(otherAbs);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("# 3.1. Remote Section\n");
  }
  Buffer2 curBuf = bufferSvc.openBuffer({fixture.nb1Id, QStringLiteral("docs/current.md")});
  QVERIFY(curBuf.isValid());

  // 1. Direct clipboard-style file:// URL pointing to current file heading resolves heading text
  //    without section number once search context is installed, while leaving URL intact.
  {
    QUrl selfUrl = QUrl::fromLocalFile(currentAbs);
    selfUrl.setFragment(QStringLiteral("deep-dive"), QUrl::DecodedMode);
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(),
                            selfUrl.toString(QUrl::FullyEncoded), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, false, curBuf.id());
    QCOMPARE(dialog.getLinkText(), QStringLiteral("Deep Dive"));
  }

  // 2. Explicit user-provided link text is never overwritten.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QStringLiteral("Custom Label"),
                            QStringLiteral("#deep-dive"), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, false, curBuf.id());
    QCOMPARE(dialog.getLinkText(), QStringLiteral("Custom Label"));
  }

  // 3. Typing an exact anchor ('#deep-dive') and confirming with Enter/Tab refreshes heading text
  //    with section number stripped, and selecting an other-file numbered heading strips it too.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, false, curBuf.id());
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    QTimer::singleShot(30, &dialog, [&]() {
      const auto rejectIfStillOpen = qScopeGuard([&dialog]() {
        if (dialog.isVisible()) {
          dialog.reject();
        }
      });
      lineEdit->setFocus();
      lineEdit->setText(QStringLiteral("#deep-dive"));
      QTRY_VERIFY_WITH_TIMEOUT(dialog.findChild<QListWidget *>() &&
                                   dialog.findChild<QListWidget *>()->isVisible() &&
                                   dialog.findChild<QListWidget *>()->count() == 1,
                               3000);
      QTest::keyClick(lineEdit, Qt::Key_Return);
      QApplication::processEvents();
      QCOMPARE(dialog.getLinkText(), QStringLiteral("Deep Dive"));

      // Other-file heading selection also strips leading section numbers.
      lineEdit->setText(otherAbs + QStringLiteral("#remote"));
      QTRY_VERIFY_WITH_TIMEOUT(dialog.findChild<QListWidget *>() &&
                                   dialog.findChild<QListWidget *>()->isVisible() &&
                                   dialog.findChild<QListWidget *>()->count() == 1,
                               3000);
      QTest::keyClick(lineEdit, Qt::Key_Return);
      QApplication::processEvents();
      QCOMPARE(dialog.getLinkText(), QStringLiteral("Remote Section"));

      // Exact-anchor Tab completion also refreshes heading text.
      lineEdit->setText(QStringLiteral("#deep-dive"));
      QTRY_VERIFY_WITH_TIMEOUT(dialog.findChild<QListWidget *>() &&
                                   dialog.findChild<QListWidget *>()->isVisible() &&
                                   dialog.findChild<QListWidget *>()->count() == 1,
                               3000);
      QTest::keyClick(lineEdit, Qt::Key_Tab);
      QApplication::processEvents();
      QCOMPARE(dialog.getLinkText(), QStringLiteral("Deep Dive"));
      dialog.accept();
    });
    QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Accepted));
    QCOMPARE(dialog.getLinkText(), QStringLiteral("Deep Dive"));
  }

  // 4. Relative self-file URLs resolve via setSelfLinkBaseDir even when relativeBaseDir is empty
  //    (Typst-style), and auto-generated initial labels refresh when URL changes.
  {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QStringLiteral("current.md"),
                            QStringLiteral("current.md#deep-dive"), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, QString(), false,
                                    curBuf.id());
    dialog.setSelfLinkBaseDir(docsDir);
    dialog.setInitialLinkTextAutoGenerated();
    QCOMPARE(dialog.getLinkText(), QStringLiteral("Deep Dive"));
    auto *lineEdit = dialog.findChild<LocationInputWithBrowseButton *>()->findChild<QLineEdit *>();
    lineEdit->setText(QStringLiteral("./current.md#2026-roadmap"));
    QCOMPARE(dialog.getLinkText(), QStringLiteral("2026 Roadmap"));
  }

  // 5. Literal filename containing '#' (e.g. "current.md#notes.md") must NOT be misclassified
  //    as a heading in "current.md".
  {
    const QString literalHashFile = fixture.notebookSvc->buildAbsolutePath(
        fixture.nb1Id, QStringLiteral("docs/current.md#notes.md"));
    QFile f(literalHashFile);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("# Notes\n");
    f.close();
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), literalHashFile, false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, false, curBuf.id());
    QCOMPARE(dialog.getLinkText(), QStringLiteral("current.md#notes.md"));
  }

  // 6. Auto-generated non-heading labels ("other.md", "other.md#section", "my note.md") must
  //    stay intact when setInitialLinkTextAutoGenerated() is called (and keep OK enabled).
  for (const auto &pair : QVector<QPair<QString, QString>>{
           {QStringLiteral("other.md"), QStringLiteral("other.md")},
           {QStringLiteral("other.md#remote-section"), QStringLiteral("other.md")},
           {QStringLiteral("my%20note.md"), QStringLiteral("my note.md")}}) {
    LinkInsertDialog dialog(QStringLiteral("Insert Link"), pair.second, pair.first, false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, false, curBuf.id());
    dialog.setInitialLinkTextAutoGenerated();
    QCOMPARE(dialog.getLinkText(), pair.second);
    auto *box = dialog.findChild<QDialogButtonBox *>();
    QVERIFY(box->button(QDialogButtonBox::Ok)->isEnabled());
  }
}

void TestLocationInputWithBrowseButton::testHeadingSearchBareCurrentBufferAndUnsavedWriter() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  HookManager hookMgr;
  NotebookIoGate ioGate;
  BufferService bufferSvc(fixture.ctx, &hookMgr, &ioGate, AutoSavePolicy::None);
  FileTypeCoreService fileTypeSvc(fixture.ctx, QStringLiteral("en_US"));
  fixture.services.registerService<HookManager>(&hookMgr);
  fixture.services.registerService<BufferService>(&bufferSvc);
  fixture.services.registerService<FileTypeCoreService>(&fileTypeSvc);

  const QString noteAbsPath =
      fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("docs/guide.md"));
  {
    QFile f(noteAbsPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("# Saved Heading\n");
  }

  Buffer2 buf = bufferSvc.openBuffer({fixture.nb1Id, QStringLiteral("docs/guide.md")});
  QVERIFY(buf.isValid());

  // Register an active writer with unsaved edits (core bytes still have only "# Saved Heading").
  QString unsavedText = QStringLiteral("# Saved Heading\n\n## Unsaved Draft\n");
  bool captureOk = true;
  constexpr quintptr kWriterKey = 1;
  bufferSvc.registerActiveWriter(buf.id(), kWriterKey, [&unsavedText, &captureOk]() -> QString {
    if (!captureOk) {
      throw std::runtime_error("capture failed");
    }
    return unsavedText;
  });

  LocationInputSearchController controller;
  controller.setContext(&fixture.services, fixture.nb1Id, buf.id());

  QVector<LocationSearchCandidate> lastCandidates;
  QObject::connect(&controller, &LocationInputSearchController::candidatesReady,
                   [&](const QVector<LocationSearchCandidate> &p_c) { lastCandidates = p_c; });

  // 1. Bare '#' finds unsaved heading from active writer.
  controller.requestCandidates(QStringLiteral("#unsaved"), true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() && lastCandidates.first().kind ==
                                                            LocationSearchCandidate::Kind::Heading,
                           3000);
  QCOMPARE(lastCandidates.size(), 1);
  QCOMPARE(lastCandidates.first().headingTitle, QStringLiteral("Unsaved Draft"));
  QCOMPARE(lastCandidates.first().headingAnchor, QStringLiteral("unsaved-draft"));

  // Confirming bare heading produces "#unsaved-draft".
  const auto confirmed = controller.confirmCandidate(lastCandidates.first());
  QVERIFY(confirmed.accepted);
  QCOMPARE(confirmed.updatedInputText, QStringLiteral("#unsaved-draft"));
  QCOMPARE(controller.selectedHeadingAnchor(), QStringLiteral("unsaved-draft"));
  QCOMPARE(controller.selectedHeadingTitle(), QStringLiteral("Unsaved Draft"));

  // 2. When active writer capture fails, fail closed (do NOT fall back to stale core bytes).
  captureOk = false;
  lastCandidates.clear();
  controller.requestCandidates(QStringLiteral("#"), true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
  QCOMPARE(lastCandidates.first().kind, LocationSearchCandidate::Kind::Message);

  // 3. Without active writer, non-UTF-8 buffer encoding override is honored.
  bufferSvc.unregisterActiveWriter(buf.id(), kWriterKey);
  // Latin-1 encoded heading: "# Café\n" (0xE9 = é in ISO-8859-1).
  QVERIFY(buf.setContentRaw(QByteArray("# Caf\xe9\n")));
  bufferSvc.setBufferEncoding(buf.id(), QStringLiteral("ISO-8859-1"));
  lastCandidates.clear();
  controller.requestCandidates(QStringLiteral("#caf"), true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() && lastCandidates.first().kind ==
                                                            LocationSearchCandidate::Kind::Heading,
                           3000);
  QCOMPARE(lastCandidates.first().headingTitle, QStringLiteral("Caf\u00e9"));
  QCOMPARE(lastCandidates.first().headingAnchor, QStringLiteral("caf\u00e9"));
}

void TestLocationInputWithBrowseButton::testHeadingSearchFileAndAttachmentEnterAndTabPaths() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  HookManager hookMgr;
  NotebookIoGate ioGate;
  BufferService bufferSvc(fixture.ctx, &hookMgr, &ioGate, AutoSavePolicy::None);
  FileTypeCoreService fileTypeSvc(fixture.ctx, QStringLiteral("en_US"));
  fixture.services.registerService<HookManager>(&hookMgr);
  fixture.services.registerService<BufferService>(&bufferSvc);
  fixture.services.registerService<FileTypeCoreService>(&fileTypeSvc);

  const QString guideAbs =
      fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("docs/guide.md"));
  {
    QFile f(guideAbs);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("# Alpha Section\n\n## Beta Details\n");
  }

  // Create an open current note and attach a MindMap attachment to it.
  Buffer2 curBuf = bufferSvc.openBuffer({fixture.nb1Id, QStringLiteral("root_note.md")});
  QVERIFY(curBuf.isValid());
  const QString attSrc = fixture.tempDir.filePath(QStringLiteral("map.emind"));
  {
    QFile f(attSrc);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(
        R"({"schemaVersion":1,"rootId":"n-root","nodes":[{"id":"n-root","topic":"Map Root","children":["n-1"]},{"id":"n-1","topic":"Branch One","children":[]}],"crossLinks":[]})");
  }
  const QString attName = curBuf.insertAttachment(attSrc);
  QVERIFY(!attName.isEmpty());

  LocationInputSearchController controller;
  controller.setContext(&fixture.services, fixture.nb1Id, curBuf.id());

  QVector<LocationSearchCandidate> lastCandidates;
  QObject::connect(&controller, &LocationInputSearchController::candidatesReady,
                   [&](const QVector<LocationSearchCandidate> &p_c) { lastCandidates = p_c; });

  // 1. Notebook -> File (Enter) -> '#' -> Heading.
  controller.requestCandidates(QStringLiteral("docs/guide.md"), true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() &&
                               lastCandidates.first().kind == LocationSearchCandidate::Kind::File,
                           3000);
  const auto confirmedFile = controller.confirmCandidate(lastCandidates.first());
  QVERIFY(confirmedFile.accepted);
  QCOMPARE(confirmedFile.updatedInputText, guideAbs);

  // Appending '#' preserves provenance and enters heading search.
  const QString withHash = confirmedFile.updatedInputText + QStringLiteral("#beta");
  controller.onInputTextEdited(withHash);
  lastCandidates.clear();
  controller.requestCandidates(withHash, true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() && lastCandidates.first().kind ==
                                                            LocationSearchCandidate::Kind::Heading,
                           3000);
  QCOMPARE(lastCandidates.size(), 1);
  QCOMPARE(lastCandidates.first().headingAnchor, QStringLiteral("beta-details"));
  const auto confirmedHeading = controller.confirmCandidate(lastCandidates.first());
  QVERIFY(confirmedHeading.accepted);
  QCOMPARE(confirmedHeading.updatedInputText, guideAbs + QStringLiteral("#beta-details"));
  QCOMPARE(controller.selectedCandidateNotebookId(), fixture.nb1Id);

  // 2. File (Tab) -> '#' -> Heading.
  controller.clearSelectionProvenance();
  lastCandidates.clear();
  controller.requestCandidates(QStringLiteral("docs/guide.md"), true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() &&
                               lastCandidates.first().kind == LocationSearchCandidate::Kind::File,
                           3000);
  const auto tabbedFile = controller.completeCandidate(lastCandidates.first());
  QVERIFY(tabbedFile.accepted);
  const QString tabbedWithHash = tabbedFile.updatedInputText + QStringLiteral("#alpha");
  controller.onInputTextEdited(tabbedWithHash);
  lastCandidates.clear();
  controller.requestCandidates(tabbedWithHash, true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() && lastCandidates.first().kind ==
                                                            LocationSearchCandidate::Kind::Heading,
                           3000);
  QCOMPARE(lastCandidates.first().headingAnchor, QStringLiteral("alpha-section"));

  // 3. Attachment (Tab) -> '#' -> MindMap node ID anchor.
  controller.clearSelectionProvenance();
  lastCandidates.clear();
  controller.requestCandidates(QStringLiteral("!map"), true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() &&
                               lastCandidates.first().kind ==
                                   LocationSearchCandidate::Kind::Attachment,
                           3000);
  const auto tabbedAtt = controller.completeCandidate(lastCandidates.first());
  QVERIFY(tabbedAtt.accepted);
  const QString attWithHash = tabbedAtt.updatedInputText + QStringLiteral("#branch");
  controller.onInputTextEdited(attWithHash);
  lastCandidates.clear();
  controller.requestCandidates(attWithHash, true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() && lastCandidates.first().kind ==
                                                            LocationSearchCandidate::Kind::Heading,
                           3000);
  QCOMPARE(lastCandidates.first().headingTitle, QStringLiteral("Branch One"));
  QCOMPARE(lastCandidates.first().headingAnchor, QStringLiteral("n-1"));
}

void TestLocationInputWithBrowseButton::testHeadingSearchFilenameWithHashAmbiguity() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  FileTypeCoreService fileTypeSvc(fixture.ctx, QStringLiteral("en_US"));
  fixture.services.registerService<FileTypeCoreService>(&fileTypeSvc);

  // Both "docs/guide.md" and "docs/guide.md#notes.md" exist simultaneously.
  fixture.notebookSvc->createFile(fixture.nb1Id, QStringLiteral("docs"),
                                  QStringLiteral("guide.md#notes.md"));
  const QString guideAbs =
      fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("docs/guide.md"));
  const QString hashFileAbs = fixture.notebookSvc->buildAbsolutePath(
      fixture.nb1Id, QStringLiteral("docs/guide.md#notes.md"));
  {
    QFile f(guideAbs);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("# Guide Heading\n");
  }
  {
    QFile f(hashFileAbs);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("# Notes File Heading\n");
  }

  // Without provenance, splitLocalPathAndFragment must NOT split an existing literal file.
  QString splitPath;
  QString splitFrag;
  QVERIFY(!LocationInputSearchHelper::splitLocalPathAndFragment(hashFileAbs, QString(), QString(),
                                                                &splitPath, &splitFrag));
  // Appending a real fragment DOES split at the last '#' matching hashFileAbs.
  QVERIFY(LocationInputSearchHelper::splitLocalPathAndFragment(
      hashFileAbs + QStringLiteral("#notes-file-heading"), QString(), QString(), &splitPath,
      &splitFrag));
  QCOMPARE(splitPath, hashFileAbs);
  QCOMPARE(splitFrag, QStringLiteral("notes-file-heading"));

  LocationInputSearchController controller;
  controller.setContext(&fixture.services, fixture.nb1Id);
  QVector<LocationSearchCandidate> lastCandidates;
  QObject::connect(&controller, &LocationInputSearchController::candidatesReady,
                   [&](const QVector<LocationSearchCandidate> &p_c) { lastCandidates = p_c; });

  // Tab-completing "docs/guide.md#notes.md" must NOT prematurely enter heading mode for guide.md.
  LocationSearchCandidate hashFileCand;
  hashFileCand.kind = LocationSearchCandidate::Kind::File;
  hashFileCand.notebookId = fixture.nb1Id;
  hashFileCand.relativePath = QStringLiteral("docs/guide.md#notes.md");
  const auto tabbed = controller.completeCandidate(hashFileCand);
  QVERIFY(tabbed.accepted);
  QCOMPARE(tabbed.updatedInputText, QStringLiteral("docs/guide.md#notes.md"));
  controller.requestCandidates(tabbed.updatedInputText, true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty(), 3000);
  QCOMPARE(lastCandidates.first().kind, LocationSearchCandidate::Kind::File);

  // Appending '#' after the completed literal filename enters heading mode for guide.md#notes.md.
  const QString afterHash = tabbed.updatedInputText + QStringLiteral("#");
  controller.onInputTextEdited(afterHash);
  lastCandidates.clear();
  controller.requestCandidates(afterHash, true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() && lastCandidates.first().kind ==
                                                            LocationSearchCandidate::Kind::Heading,
                           3000);
  QCOMPARE(lastCandidates.first().headingTitle, QStringLiteral("Notes File Heading"));
}

void TestLocationInputWithBrowseButton::testHeadingSearchCoalescingSingleSlotAndCancellation() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  FileTypeCoreService fileTypeSvc(fixture.ctx, QStringLiteral("en_US"));
  fixture.services.registerService<FileTypeCoreService>(&fileTypeSvc);

  const QString fileA = fixture.tempDir.filePath(QStringLiteral("a.md"));
  const QString fileB = fixture.tempDir.filePath(QStringLiteral("b.md"));
  const QString fileC = fixture.tempDir.filePath(QStringLiteral("c.md"));
  for (const QString &p : {fileA, fileB, fileC}) {
    QFile f(p);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("# Heading\n");
  }

  std::mutex mtx;
  std::condition_variable cv;
  bool releaseFirst = false;
  bool firstEntered = false;
  std::atomic<int> activeWorkers{0};
  std::atomic<int> maxConcurrent{0};
  QStringList executedPaths;

  LocationInputSearchController controller;
  controller.setContext(&fixture.services, fixture.nb1Id);
  controller.setSyncOutlineWorkerForTesting([&](FileOutlineExtractor::Format, const QString &p_path,
                                                const QByteArray &, bool,
                                                QString *) -> QVector<FileOutlineItem> {
    const int cur = ++activeWorkers;
    int prevMax = maxConcurrent.load();
    while (cur > prevMax && !maxConcurrent.compare_exchange_weak(prevMax, cur)) {
    }
    {
      std::unique_lock<std::mutex> lock(mtx);
      executedPaths.append(p_path);
      if (p_path == fileA) {
        firstEntered = true;
        cv.notify_all();
        cv.wait(lock, [&]() { return releaseFirst; });
      }
    }
    --activeWorkers;
    return {{QFileInfo(p_path).baseName() + QStringLiteral(" Title"),
             QFileInfo(p_path).baseName() + QStringLiteral("-title"), 1}};
  });

  QVector<LocationSearchCandidate> lastCandidates;
  QObject::connect(&controller, &LocationInputSearchController::candidatesReady,
                   [&](const QVector<LocationSearchCandidate> &p_c) { lastCandidates = p_c; });

  // Start A, wait until worker is inside A.
  controller.requestCandidates(fileA + QStringLiteral("#"), true);
  QVERIFY(controller.isSearchPending());
  {
    std::unique_lock<std::mutex> lock(mtx);
    QVERIFY(cv.wait_for(lock, std::chrono::seconds(3), [&]() { return firstEntered; }));
  }

  // Rapid filter typing on A must coalesce (not enqueue a second job).
  controller.requestCandidates(fileA + QStringLiteral("#a"), true);
  // Switch target A -> B -> C while A is still running: B must be replaced by C.
  controller.requestCandidates(fileB + QStringLiteral("#"), true);
  controller.requestCandidates(fileC + QStringLiteral("#"), true);

  // Release A; only C should run next and deliver results.
  {
    std::lock_guard<std::mutex> lock(mtx);
    releaseFirst = true;
  }
  cv.notify_all();

  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() &&
                               lastCandidates.first().kind ==
                                   LocationSearchCandidate::Kind::Heading &&
                               lastCandidates.first().headingAnchor == QStringLiteral("c-title"),
                           3000);
  QCOMPARE(maxConcurrent.load(), 1);
  QCOMPARE(executedPaths, QStringList({fileA, fileC}));

  // Cancel mid-flight must suppress late delivery.
  {
    std::lock_guard<std::mutex> lock(mtx);
    releaseFirst = false;
    firstEntered = false;
  }
  const QString fileD = fixture.tempDir.filePath(QStringLiteral("d.md"));
  {
    QFile f(fileD);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("# D\n");
  }
  controller.setSyncOutlineWorkerForTesting([&](FileOutlineExtractor::Format, const QString &,
                                                const QByteArray &, bool,
                                                QString *) -> QVector<FileOutlineItem> {
    std::unique_lock<std::mutex> lock(mtx);
    firstEntered = true;
    cv.notify_all();
    cv.wait(lock, [&]() { return releaseFirst; });
    return {{QStringLiteral("Late Heading"), QStringLiteral("late-heading"), 1}};
  });
  lastCandidates.clear();
  controller.requestCandidates(fileD + QStringLiteral("#"), true);
  QVERIFY(controller.isSearchPending());
  {
    std::unique_lock<std::mutex> lock(mtx);
    QVERIFY(cv.wait_for(lock, std::chrono::seconds(3), [&]() { return firstEntered; }));
  }
  controller.cancelPendingSearch();
  QVERIFY(!controller.isSearchPending());
  {
    std::lock_guard<std::mutex> lock(mtx);
    releaseFirst = true;
  }
  cv.notify_all();
  QTest::qWait(100);
  QVERIFY(lastCandidates.isEmpty());
}

void TestLocationInputWithBrowseButton::testHeadingSearchTypstEvaluatedAndDependencyInvalidation() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  vte::TypstRuntime typstRuntime;
  if (!typstRuntime.isAvailable()) {
    QSKIP("Typst runtime is unavailable in this test environment");
  }

  FileTypeCoreService fileTypeSvc(fixture.ctx, QStringLiteral("en_US"));
  fixture.services.registerService<FileTypeCoreService>(&fileTypeSvc);
  fixture.services.registerService<vte::TypstRuntime>(&typstRuntime);

  const QString mainTyp = fixture.tempDir.filePath(QStringLiteral("main.typst"));
  const QString partTyp = fixture.tempDir.filePath(QStringLiteral("part.typ"));
  {
    QFile f(partTyp);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("== Included V1\n");
  }
  {
    QFile f(mainTyp);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("= *Evaluated* #(\"Title\")\n"
            "#heading(outlined: false)[Hidden]\n"
            "#include \"part.typ\"\n");
  }

  LocationInputSearchController controller;
  controller.setContext(&fixture.services, fixture.nb1Id);
  QVector<LocationSearchCandidate> lastCandidates;
  QObject::connect(&controller, &LocationInputSearchController::candidatesReady,
                   [&](const QVector<LocationSearchCandidate> &p_c) { lastCandidates = p_c; });

  // 1. Evaluated Typst outline matches compiled headings (excludes outlined:false, includes
  // part.typ).
  controller.requestCandidates(mainTyp + QStringLiteral("#"), true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() && lastCandidates.first().kind ==
                                                            LocationSearchCandidate::Kind::Heading,
                           10000);
  QCOMPARE(lastCandidates.size(), 2);
  QCOMPARE(lastCandidates[0].headingTitle, QStringLiteral("Evaluated Title"));
  QCOMPARE(lastCandidates[0].headingAnchor, QStringLiteral("evaluated-title"));
  QCOMPARE(lastCandidates[1].headingTitle, QStringLiteral("Included V1"));
  QCOMPARE(lastCandidates[1].headingAnchor, QStringLiteral("included-v1"));

  // 2. Modifying only the included file invalidates the cached Typst outline.
  QTest::qWait(20);
  {
    QFile f(partTyp);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("== Included V2 Updated\n");
  }
  lastCandidates.clear();
  controller.requestCandidates(mainTyp + QStringLiteral("#v2"), true);
  QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() && lastCandidates.first().kind ==
                                                            LocationSearchCandidate::Kind::Heading,
                           10000);
  QCOMPARE(lastCandidates.size(), 1);
  QCOMPARE(lastCandidates[0].headingTitle, QStringLiteral("Included V2 Updated"));
  QCOMPARE(lastCandidates[0].headingAnchor, QStringLiteral("included-v2-updated"));
}

void TestLocationInputWithBrowseButton::testLinkInsertDialogHeadingUrlAndText() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  HookManager hookMgr;
  NotebookIoGate ioGate;
  BufferService bufferSvc(fixture.ctx, &hookMgr, &ioGate, AutoSavePolicy::None);
  FileTypeCoreService fileTypeSvc(fixture.ctx, QStringLiteral("en_US"));
  fixture.services.registerService<HookManager>(&hookMgr);
  fixture.services.registerService<BufferService>(&bufferSvc);
  fixture.services.registerService<FileTypeCoreService>(&fileTypeSvc);

  const QString docsDir = QDir(fixture.nb1Root).filePath(QStringLiteral("docs"));
  const QString hashNoteAbs =
      fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("docs/my note #1.md"));
  {
    QFile f(hashNoteAbs);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("# First Section\n\n## Deep Dive\n");
  }

  LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
  dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, docsDir, true);
  auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
  auto *lineEdit = urlInput->findChild<QLineEdit *>();
  auto *box = dialog.findChild<QDialogButtonBox *>();
  QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

  QTimer::singleShot(30, &dialog, [&]() {
    lineEdit->setFocus();
    lineEdit->setText(QStringLiteral("docs/my note #1.md"));
    QApplication::processEvents();
    QTest::keyClick(lineEdit, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(urlInput->text(), hashNoteAbs);

    // Append '#' to search headings in the selected file (whose filename contains '#').
    lineEdit->setText(hashNoteAbs + QStringLiteral("#deep"));
    QTRY_VERIFY_WITH_TIMEOUT(dialog.findChild<QListWidget *>() &&
                                 dialog.findChild<QListWidget *>()->isVisible() &&
                                 dialog.findChild<QListWidget *>()->count() == 1 &&
                                 dialog.findChild<QListWidget *>()->item(0)->text().contains(
                                     QStringLiteral("Deep Dive")),
                             3000);
    QTest::keyClick(lineEdit, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(dialog.getLinkText(), QStringLiteral("Deep Dive"));
    okBtn->click();
  });

  QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Accepted));
  QCOMPARE(dialog.getLinkText(), QStringLiteral("Deep Dive"));
  QCOMPARE(dialog.getLinkUrl(), QStringLiteral("./my%20note%20%231.md#deep-dive"));
}

void TestLocationInputWithBrowseButton::testHeadingSearchReviewRegressions() {
  SearchTestFixture fixture;
  QVERIFY(fixture.init());

  HookManager hookMgr;
  NotebookIoGate ioGate;
  BufferService bufferSvc(fixture.ctx, &hookMgr, &ioGate, AutoSavePolicy::None);
  FileTypeCoreService fileTypeSvc(fixture.ctx, QStringLiteral("en_US"));
  fixture.services.registerService<HookManager>(&hookMgr);
  fixture.services.registerService<BufferService>(&bufferSvc);
  fixture.services.registerService<FileTypeCoreService>(&fileTypeSvc);

  const QString fileA = fixture.tempDir.filePath(QStringLiteral("reg_a.md"));
  const QString fileB = fixture.tempDir.filePath(QStringLiteral("reg_b.md"));
  {
    QFile f(fileA);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("# Heading From A\n");
  }
  {
    QFile f(fileB);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("# Heading From B\n");
  }

  // 1. Stale heading rows are dismissed immediately when switching to an uncached target,
  //    and heading candidates carry their own target path (cannot misbind to B).
  {
    std::mutex mtx;
    std::condition_variable cv;
    bool releaseB = false;
    bool enteredB = false;

    LocationInputSearchController controller;
    controller.setContext(&fixture.services, fixture.nb1Id);
    controller.setSyncOutlineWorkerForTesting([&](FileOutlineExtractor::Format,
                                                  const QString &p_path, const QByteArray &, bool,
                                                  QString *) -> QVector<FileOutlineItem> {
      if (p_path == fileB) {
        std::unique_lock<std::mutex> lock(mtx);
        enteredB = true;
        cv.notify_all();
        cv.wait(lock, [&]() { return releaseB; });
        return {{QStringLiteral("Heading From B"), QStringLiteral("heading-from-b"), 1}};
      }
      return {{QStringLiteral("Heading From A"), QStringLiteral("heading-from-a"), 1}};
    });

    QVector<LocationSearchCandidate> lastCandidates;
    int dismissCount = 0;
    QObject::connect(&controller, &LocationInputSearchController::candidatesReady,
                     [&](const QVector<LocationSearchCandidate> &p_c) { lastCandidates = p_c; });
    QObject::connect(&controller, &LocationInputSearchController::dismissRequested,
                     [&]() { ++dismissCount; });

    controller.requestCandidates(fileA + QStringLiteral("#"), true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() &&
                                 lastCandidates.first().kind ==
                                     LocationSearchCandidate::Kind::Heading,
                             3000);
    const auto candidateFromA = lastCandidates.first();
    QCOMPARE(candidateFromA.headingTargetPath, fileA);

    const int dismissBefore = dismissCount;
    controller.requestCandidates(fileB + QStringLiteral("#"), true);
    QVERIFY(dismissCount > dismissBefore);
    {
      std::unique_lock<std::mutex> lock(mtx);
      QVERIFY(cv.wait_for(lock, std::chrono::seconds(3), [&]() { return enteredB; }));
    }
    // Even if a stale candidate from A were confirmed, it must still resolve to A, never B.
    const auto confirmed = controller.confirmCandidate(candidateFromA);
    QVERIFY(confirmed.accepted);
    QCOMPARE(confirmed.updatedInputText, fileA + QStringLiteral("#heading-from-a"));

    {
      std::lock_guard<std::mutex> lock(mtx);
      releaseB = true;
    }
    cv.notify_all();
    QTest::qWait(50);
  }

  // 2. Bare pre-encoded fragment URLs are NOT double-encoded by LinkInsertDialog::getLinkUrl(),
  //    while decoded Unicode heading selections ARE percent-encoded once.
  {
    LinkInsertDialog preEncoded(QStringLiteral("Insert Link"), QStringLiteral("Sec"),
                                QStringLiteral("#%E7%AB%A0%E8%8A%82"), false);
    QCOMPARE(preEncoded.getLinkUrl(), QStringLiteral("#%E7%AB%A0%E8%8A%82"));

    const QString cnNote =
        fixture.notebookSvc->buildAbsolutePath(fixture.nb1Id, QStringLiteral("docs/guide.md"));
    {
      QFile f(cnNote);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("# \xE7\xAB\xA0\xE8\x8A\x82 1\n"); // "# 章节 1\n"
    }
    Buffer2 buf = bufferSvc.openBuffer({fixture.nb1Id, QStringLiteral("docs/guide.md")});
    QVERIFY(buf.isValid());

    LinkInsertDialog dialog(QStringLiteral("Insert Link"), QString(), QString(), false);
    dialog.setLocationSearchContext(&fixture.services, fixture.nb1Id, QString(), false, buf.id());
    auto *urlInput = dialog.findChild<LocationInputWithBrowseButton *>();
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    auto *box = dialog.findChild<QDialogButtonBox *>();
    QPushButton *okBtn = box->button(QDialogButtonBox::Ok);

    QTimer::singleShot(30, &dialog, [&]() {
      lineEdit->setFocus();
      lineEdit->setText(QStringLiteral("#"));
      QTRY_VERIFY_WITH_TIMEOUT(dialog.findChild<QListWidget *>() &&
                                   dialog.findChild<QListWidget *>()->isVisible() &&
                                   dialog.findChild<QListWidget *>()->count() == 1,
                               3000);
      // 4. Tab-selecting a heading must dismiss the popup cleanly.
      QTest::keyClick(lineEdit, Qt::Key_Tab);
      QApplication::processEvents();
      QVERIFY(!dialog.findChild<QListWidget *>()->isVisible());
      okBtn->click();
    });
    QCOMPARE(dialog.exec(), static_cast<int>(QDialog::Accepted));
    QCOMPARE(dialog.getLinkUrl(), QStringLiteral("#%E7%AB%A0%E8%8A%82-1"));
  }

  // 5. Extremely large heading level does not cause unbounded indent allocation.
  {
    LocationInputSearchController controller;
    controller.setContext(&fixture.services, fixture.nb1Id);
    controller.setSyncOutlineWorkerForTesting([](FileOutlineExtractor::Format, const QString &,
                                                 const QByteArray &, bool,
                                                 QString *) -> QVector<FileOutlineItem> {
      return {{QStringLiteral("Huge"), QStringLiteral("huge"), 1000000}};
    });
    QVector<LocationSearchCandidate> lastCandidates;
    QObject::connect(&controller, &LocationInputSearchController::candidatesReady,
                     [&](const QVector<LocationSearchCandidate> &p_c) { lastCandidates = p_c; });
    controller.requestCandidates(fileA + QStringLiteral("#"), true);
    QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() &&
                                 lastCandidates.first().kind ==
                                     LocationSearchCandidate::Kind::Heading,
                             3000);
    QVERIFY(lastCandidates.first().displayText.size() < 64);
    QCOMPARE(lastCandidates.first().headingLevel, 1000000);
  }

  // 3. Context change during Typst compilation does not leak the single-slot execution flag.
  {
    vte::TypstRuntime typstRuntime;
    if (typstRuntime.isAvailable()) {
      fixture.services.registerService<vte::TypstRuntime>(&typstRuntime);
      const QString typPath = fixture.tempDir.filePath(QStringLiteral("ctx_switch.typst"));
      {
        QFile f(typPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("= Typst Context Heading\n");
      }
      LocationInputSearchController controller;
      controller.setContext(&fixture.services, fixture.nb1Id);
      QVector<LocationSearchCandidate> lastCandidates;
      QObject::connect(&controller, &LocationInputSearchController::candidatesReady,
                       [&](const QVector<LocationSearchCandidate> &p_c) { lastCandidates = p_c; });
      controller.requestCandidates(typPath + QStringLiteral("#"), true);
      // Immediately switch context mid-compilation.
      controller.setContext(&fixture.services, fixture.nb1Id);
      // Subsequent heading search must still complete (slot was not leaked).
      lastCandidates.clear();
      controller.requestCandidates(fileA + QStringLiteral("#"), true);
      QTRY_VERIFY_WITH_TIMEOUT(!lastCandidates.isEmpty() &&
                                   lastCandidates.first().kind ==
                                       LocationSearchCandidate::Kind::Heading,
                               10000);
      QCOMPARE(lastCandidates.first().headingTitle, QStringLiteral("Heading From A"));
    }
  }
}

int main(int argc, char *argv[]) {
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  TestLocationInputWithBrowseButton tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_locationinputwithbrowsebutton.moc"
