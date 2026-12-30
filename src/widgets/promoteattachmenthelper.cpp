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

class SuffixPrefillLineEdit : public QLineEdit {
public:
  explicit SuffixPrefillLineEdit(QWidget *p_parent = nullptr) : QLineEdit(p_parent) {}

  void armFrontCaret() { m_placeCaretAtFront = true; }

protected:
  void focusInEvent(QFocusEvent *p_event) override {
    QLineEdit::focusInEvent(p_event);
    if (m_placeCaretAtFront) {
      m_placeCaretAtFront = false;
      deselect();
      setCursorPosition(0);
    }
  }

private:
  bool m_placeCaretAtFront = false;
};

} // namespace

QDialog *PromoteAttachmentHelper::createPromptDialog(QWidget *p_parent,
                                                     BufferService *p_bufferService,
                                                     bool p_encrypted,
                                                     const QString &p_defaultSuffix) {
  auto *dialog = new QDialog(p_parent);
  dialog->setObjectName(QLatin1String(kDialogObjectName));
  dialog->setWindowTitle(
      QCoreApplication::translate("vnotex::PromoteAttachmentHelper", "Promote as Attachment"));
  dialog->setWindowModality(Qt::ApplicationModal);
  dialog->setMinimumWidth(360);

  auto *layout = new QVBoxLayout(dialog);

  auto *label = new QLabel(
      p_encrypted
          ? QCoreApplication::translate("vnotex::PromoteAttachmentHelper",
                                        "Attachment file name (stored unencrypted)")
          : QCoreApplication::translate("vnotex::PromoteAttachmentHelper", "Attachment file name"),
      dialog);
  layout->addWidget(label);

  QString suffix = p_defaultSuffix.trimmed();
  while (suffix.startsWith(QLatin1Char('.'))) {
    suffix.remove(0, 1);
  }
  const QString prefilled = suffix.isEmpty() ? QString() : (QLatin1Char('.') + suffix);

  auto *lineEdit = new SuffixPrefillLineEdit(dialog);
  lineEdit->setObjectName(QLatin1String(kLineEditObjectName));
  if (!prefilled.isEmpty()) {
    lineEdit->setText(prefilled);
    lineEdit->setCursorPosition(0);
    lineEdit->armFrontCaret();
  }
  label->setBuddy(lineEdit);
  layout->addWidget(lineEdit);

  auto *buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
  buttonBox->setObjectName(QLatin1String(kButtonBoxObjectName));
  layout->addWidget(buttonBox);

  auto *okBtn = buttonBox->button(QDialogButtonBox::Ok);
  if (okBtn) {
    okBtn->setEnabled(false);
  }

  const auto isAcceptable = [prefilled](const QString &p_text) {
    const QString trimmed = p_text.trimmed();
    if (!prefilled.isEmpty() && trimmed == prefilled) {
      return false;
    }
    return AttachmentController::isValidAttachmentFileName(trimmed);
  };

  QObject::connect(lineEdit, &QLineEdit::textChanged, dialog,
                   [okBtn, isAcceptable](const QString &p_text) {
                     if (okBtn) {
                       okBtn->setEnabled(isAcceptable(p_text));
                     }
                   });
  QObject::connect(buttonBox, &QDialogButtonBox::accepted, dialog,
                   [dialog, lineEdit, isAcceptable]() {
                     if (isAcceptable(lineEdit->text())) {
                       dialog->accept();
                     }
                   });
  QObject::connect(buttonBox, &QDialogButtonBox::rejected, dialog, &QDialog::reject);

  if (p_encrypted && p_bufferService) {
    QObject::connect(p_bufferService->asQObject(), SIGNAL(protectedLockingChanged(bool)), dialog,
                     SLOT(reject()));
  }

  lineEdit->setFocus();
  if (!prefilled.isEmpty()) {
    lineEdit->setCursorPosition(0);
  }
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
                                                             bool p_encrypted,
                                                             const QString &p_defaultSuffix) {
  QPointer<QDialog> dialog(
      createPromptDialog(p_parent, p_bufferService, p_encrypted, p_defaultSuffix));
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
