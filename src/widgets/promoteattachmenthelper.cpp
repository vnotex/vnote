#include "promoteattachmenthelper.h"

#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QVBoxLayout>

#include <vtextedit/vtexteditor.h>

#include <controllers/attachmentcontroller.h>
#include <core/services/bufferservice.h>

using namespace vnotex;

namespace {

constexpr const char *kDialogObjectName = "promoteAttachmentDialog";
constexpr const char *kLineEditObjectName = "fileNameLineEdit";
constexpr const char *kButtonBoxObjectName = "buttonBox";

QString trHelper(const char *p_text) {
  return QCoreApplication::translate("vnotex::PromoteAttachmentHelper", p_text);
}

} // namespace

QDialog *PromoteAttachmentHelper::createPromptDialog(QWidget *p_parent,
                                                     BufferService *p_bufferService,
                                                     bool p_encrypted) {
  auto *dialog = new QDialog(p_parent);
  dialog->setObjectName(QLatin1String(kDialogObjectName));
  dialog->setWindowTitle(trHelper("Promote as Attachment"));
  dialog->setWindowModality(Qt::ApplicationModal);
  dialog->setMinimumWidth(360);

  auto *layout = new QVBoxLayout(dialog);

  auto *label = new QLabel(p_encrypted ? trHelper("Attachment file name (stored unencrypted)")
                                       : trHelper("Attachment file name"),
                           dialog);
  layout->addWidget(label);

  auto *lineEdit = new QLineEdit(dialog);
  lineEdit->setObjectName(QLatin1String(kLineEditObjectName));
  label->setBuddy(lineEdit);
  layout->addWidget(lineEdit);

  auto *buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
  buttonBox->setObjectName(QLatin1String(kButtonBoxObjectName));
  layout->addWidget(buttonBox);

  auto *okBtn = buttonBox->button(QDialogButtonBox::Ok);
  if (okBtn) {
    okBtn->setEnabled(false);
  }

  QObject::connect(lineEdit, &QLineEdit::textChanged, dialog, [okBtn](const QString &p_text) {
    if (okBtn) {
      okBtn->setEnabled(AttachmentController::isValidAttachmentFileName(p_text.trimmed()));
    }
  });
  QObject::connect(buttonBox, &QDialogButtonBox::accepted, dialog, [dialog, lineEdit]() {
    if (AttachmentController::isValidAttachmentFileName(lineEdit->text().trimmed())) {
      dialog->accept();
    }
  });
  QObject::connect(buttonBox, &QDialogButtonBox::rejected, dialog, &QDialog::reject);

  if (p_encrypted && p_bufferService) {
    QObject::connect(p_bufferService->asQObject(), SIGNAL(protectedLockingChanged(bool)), dialog,
                     SLOT(reject()));
  }

  lineEdit->setFocus();
  return dialog;
}

QString PromoteAttachmentHelper::dialogFileName(const QDialog *p_dialog) {
  if (!p_dialog) {
    return QString();
  }
  const auto *lineEdit = p_dialog->findChild<QLineEdit *>(QLatin1String(kLineEditObjectName));
  return lineEdit ? lineEdit->text().trimmed() : QString();
}

QString PromoteAttachmentHelper::promptForAttachmentFileName(QWidget *p_parent,
                                                             BufferService *p_bufferService,
                                                             bool p_encrypted) {
  QPointer<QDialog> dialog(createPromptDialog(p_parent, p_bufferService, p_encrypted));
  const auto cleanup = qScopeGuard([dialog]() { delete dialog.data(); });
  if (dialog->exec() != QDialog::Accepted || !dialog) {
    return QString();
  }
  return dialogFileName(dialog.data());
}

QString PromoteAttachmentHelper::extractSelectedText(const vte::VTextEdit *p_textEdit) {
  if (!p_textEdit || !p_textEdit->hasSelection()) {
    return QString();
  }
  return AttachmentController::normalizeSelectedTextForAttachment(p_textEdit->selectedText());
}

bool PromoteAttachmentHelper::replaceSelection(vte::VTextEditor *p_editor,
                                               const QString &p_replacement) {
  if (!p_editor || p_editor->isReadOnly()) {
    return false;
  }
  auto *textEdit = p_editor->getTextEdit();
  if (!textEdit || !textEdit->hasSelection()) {
    return false;
  }
  auto editBlockCursor = textEdit->textCursor();
  editBlockCursor.beginEditBlock();
  textEdit->removeSelectedText();
  textEdit->clearOverriddenSelection();
  p_editor->enterInsertModeIfApplicable();
  textEdit->insertPlainText(p_replacement);
  editBlockCursor.endEditBlock();
  return true;
}
