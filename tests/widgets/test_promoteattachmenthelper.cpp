#include <QtTest>

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>

#include <vxcore/vxcore.h>

#include <vtextedit/texteditorconfig.h>
#include <vtextedit/vtextedit.h>
#include <vtextedit/vtexteditor.h>

#include <controllers/attachmentcontroller.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <widgets/promoteattachmenthelper.h>

using namespace vnotex;

class TestPromoteAttachmentHelper : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QVERIFY(m_tempDir.isValid());
    vxcore_set_test_mode(1);
    QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);
    QVERIFY(m_context != nullptr);

    m_notebooks = new NotebookCoreService(m_context, this);
    m_hooks = new HookManager(this);
    m_buffers = new BufferService(m_context, m_hooks, &m_ioGate, AutoSavePolicy::AutoSave, this);

    m_services.registerService(m_notebooks);
    m_services.registerService(m_hooks);
    m_services.registerService(m_buffers);

    const QString nbPath = m_tempDir.filePath(QStringLiteral("promote_widget_nb"));
    m_notebookId = m_notebooks->createNotebook(
        nbPath, QStringLiteral(R"({"name":"Promote","description":"Test","version":"1"})"),
        NotebookType::Bundled);
    QVERIFY(!m_notebookId.isEmpty());
    QVERIFY(!m_notebooks->createFile(m_notebookId, QString(), QStringLiteral("note.md")).isEmpty());
  }

  void cleanupTestCase() {
    delete m_buffers;
    delete m_hooks;
    delete m_notebooks;
    if (m_context) {
      vxcore_context_destroy(m_context);
      m_context = nullptr;
    }
  }

  void dialogLiveValidationAndEncryptedDisclosure() {
    {
      QScopedPointer<QDialog> dlg(
          PromoteAttachmentHelper::createPromptDialog(nullptr, m_buffers, false));
      QCOMPARE(dlg->objectName(), QStringLiteral("promoteAttachmentDialog"));
      auto *label = dlg->findChild<QLabel *>();
      QVERIFY(label != nullptr);
      QCOMPARE(label->text(), QStringLiteral("Attachment file name"));
      auto *edit = dlg->findChild<QLineEdit *>(QStringLiteral("fileNameLineEdit"));
      auto *box = dlg->findChild<QDialogButtonBox *>(QStringLiteral("buttonBox"));
      QVERIFY(edit != nullptr && box != nullptr);
      auto *ok = box->button(QDialogButtonBox::Ok);
      QVERIFY(ok != nullptr && !ok->isEnabled());

      edit->setText(QStringLiteral("   "));
      QVERIFY(!ok->isEnabled());
      edit->setText(QStringLiteral("comments.json"));
      QVERIFY(!ok->isEnabled());
      edit->setText(QStringLiteral("dir/file.txt"));
      QVERIFY(!ok->isEnabled());
      edit->setText(QStringLiteral(".."));
      QVERIFY(!ok->isEnabled());
      edit->setText(QStringLiteral("  snippet.txt  "));
      QVERIFY(ok->isEnabled());
      QCOMPARE(PromoteAttachmentHelper::dialogFileName(dlg.data()), QStringLiteral("snippet.txt"));
    }

    {
      QScopedPointer<QDialog> dlg(
          PromoteAttachmentHelper::createPromptDialog(nullptr, m_buffers, true));
      auto *label = dlg->findChild<QLabel *>();
      QVERIFY(label != nullptr);
      QVERIFY(label->text().contains(QStringLiteral("unencrypted"), Qt::CaseInsensitive));
    }
  }

  void dialogPrefillsDefaultSuffixWithCaretAtFront() {
    QScopedPointer<QDialog> dlg(PromoteAttachmentHelper::createPromptDialog(
        nullptr, m_buffers, false, QStringLiteral("md")));
    dlg->show();
    QVERIFY(QTest::qWaitForWindowExposed(dlg.data()));

    auto *edit = dlg->findChild<QLineEdit *>(QStringLiteral("fileNameLineEdit"));
    auto *box = dlg->findChild<QDialogButtonBox *>(QStringLiteral("buttonBox"));
    QVERIFY(edit != nullptr && box != nullptr);
    auto *ok = box->button(QDialogButtonBox::Ok);
    QVERIFY(ok != nullptr);

    QCOMPARE(edit->text(), QStringLiteral(".md"));
    QCOMPARE(edit->cursorPosition(), 0);
    QVERIFY(!edit->hasSelectedText());
    QVERIFY(!ok->isEnabled());

    QTest::keyClicks(edit, QStringLiteral("snippet"));
    QCOMPARE(edit->text(), QStringLiteral("snippet.md"));
    QVERIFY(ok->isEnabled());
    QCOMPARE(PromoteAttachmentHelper::dialogFileName(dlg.data()), QStringLiteral("snippet.md"));
  }

  void dialogSurvivesParentDestructionDuringExec() {
    auto *parent = new QWidget();
    QTimer::singleShot(0, parent, [parent]() { delete parent; });
    const QString result =
        PromoteAttachmentHelper::promptForAttachmentFileName(parent, m_buffers, false);
    QVERIFY(result.isEmpty());
  }

  void extractAndReplaceSelectionSingleUndoStep() {
    auto config = QSharedPointer<vte::TextEditorConfig>::create();
    auto paras = QSharedPointer<vte::TextEditorParameters>::create();
    vte::VTextEditor editor(config, paras);
    editor.setText(QStringLiteral("Before\nLine 1\nLine 2\nAfter"));

    auto *textEdit = editor.getTextEdit();
    QTextCursor cur = textEdit->textCursor();
    cur.setPosition(7);
    cur.setPosition(20, QTextCursor::KeepAnchor);
    textEdit->setTextCursor(cur);

    const QString extracted = PromoteAttachmentHelper::extractSelectedText(textEdit);
    QCOMPARE(extracted, QStringLiteral("Line 1\nLine 2"));

    Buffer2 buf = m_buffers->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("note.md")});
    QVERIFY(buf.isValid());
    QVERIFY(buf.isAttachmentSupported());

    const auto res = AttachmentController::createAttachmentWithContent(
        &m_services, buf, QStringLiteral("note#1].txt"), extracted);
    QVERIFY2(res.isSuccess(), qPrintable(res.errorMessage));
    QCOMPARE(res.filename, QStringLiteral("note#1].txt"));
    QVERIFY(QFileInfo::exists(res.absolutePath));
    {
      QFile f(res.absolutePath);
      QVERIFY(f.open(QIODevice::ReadOnly));
      QCOMPARE(QString::fromUtf8(f.readAll()), QStringLiteral("Line 1\nLine 2"));
    }

    const QString link = AttachmentController::formatMarkdownAttachmentLink(
        buf.getResourceBasePath(), res.absolutePath, res.filename, false);
    QVERIFY(link.startsWith(QStringLiteral("[note#1\\].txt](")));
    QVERIFY(link.endsWith(QStringLiteral("note%231%5D.txt)")));

    QVERIFY(PromoteAttachmentHelper::replaceSelection(&editor, link));
    QCOMPARE(editor.getText(), QStringLiteral("Before\n") + link + QStringLiteral("\nAfter"));

    // One undo restores the original selection text while the attachment survives.
    textEdit->undo();
    QCOMPARE(editor.getText(), QStringLiteral("Before\nLine 1\nLine 2\nAfter"));
    QVERIFY(QFileInfo::exists(res.absolutePath));

    m_buffers->closeBuffer(buf.id());
  }

  void extractAndReplaceOverriddenSelection() {
    auto config = QSharedPointer<vte::TextEditorConfig>::create();
    auto paras = QSharedPointer<vte::TextEditorParameters>::create();
    vte::VTextEditor editor(config, paras);
    editor.setText(QStringLiteral("ABC"));

    auto *textEdit = editor.getTextEdit();
    // Native QTextCursor is collapsed at position 1, while Vi-style overridden selection spans "B".
    QTextCursor cur = textEdit->textCursor();
    cur.setPosition(1);
    textEdit->setTextCursor(cur);
    QVERIFY(!textEdit->textCursor().hasSelection());
    textEdit->setOverriddenSelection(1, 2);
    QVERIFY(textEdit->hasSelection());
    QCOMPARE(PromoteAttachmentHelper::extractSelectedText(textEdit), QStringLiteral("B"));
    QVERIFY(PromoteAttachmentHelper::replaceSelection(&editor, QStringLiteral("[b.txt](b.txt)")));
    QVERIFY(!textEdit->hasSelection());
    QCOMPARE(editor.getText(), QStringLiteral("A[b.txt](b.txt)C"));
    textEdit->undo();
    QCOMPARE(editor.getText(), QStringLiteral("ABC"));
  }

private:
  QTemporaryDir m_tempDir;
  VxCoreContextHandle m_context = nullptr;
  ServiceLocator m_services;
  NotebookCoreService *m_notebooks = nullptr;
  HookManager *m_hooks = nullptr;
  NotebookIoGate m_ioGate;
  BufferService *m_buffers = nullptr;
  QString m_notebookId;
};

QTEST_MAIN(TestPromoteAttachmentHelper)
#include "test_promoteattachmenthelper.moc"
