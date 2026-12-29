#ifndef PROMOTEATTACHMENTHELPER_H
#define PROMOTEATTACHMENTHELPER_H

#include <QString>

#include <vtextedit/vtextedit.h>

class QDialog;
class QWidget;

namespace vte {
class VTextEditor;
}

namespace vnotex {

class BufferService;

namespace PromoteAttachmentHelper {

// Create a modal dialog prompting for the new attachment file name.
// Live-validates via AttachmentController::isValidAttachmentFileName().
// When @p_encrypted is true, discloses unencrypted storage and auto-rejects if
// protected notes lock (when @p_bufferService is non-null).
// When @p_defaultSuffix is non-empty (e.g. "md" or ".md"), prefills ".<suffix>" with the
// caret at position 0 ("|.md") and keeps OK disabled until a stem or different valid name is
// entered.
// Returns a QDialog parented to @p_parent (caller manages deletion via QPointer + qScopeGuard
// so parent destruction during exec() never double-deletes).
QDialog *createPromptDialog(QWidget *p_parent, BufferService *p_bufferService = nullptr,
                            bool p_encrypted = false, const QString &p_defaultSuffix = QString());
// Read the trimmed file name from a dialog created by createPromptDialog().
QString dialogFileName(const QDialog *p_dialog);

// Convenience wrapper that creates, executes, and reads the filename from the dialog.
// Returns empty string if cancelled.
QString promptForAttachmentFileName(QWidget *p_parent, BufferService *p_bufferService = nullptr,
                                    bool p_encrypted = false,
                                    const QString &p_defaultSuffix = QString());
// Extract normalized selected text from @p_textEdit using VTextEdit::selectedText()
// (preserving cursor-projection expansion and Vi visual-mode selection).
QString extractSelectedText(const vte::VTextEdit *p_textEdit);

// Replace the active selection in @p_editor with @p_replacement in one undo step,
// using VTextEdit's projection-aware removeSelectedText() + insertPlainText().
// Returns true if the document was modified.
bool replaceSelection(vte::VTextEditor *p_editor, const QString &p_replacement);

} // namespace PromoteAttachmentHelper

} // namespace vnotex

#endif // PROMOTEATTACHMENTHELPER_H
