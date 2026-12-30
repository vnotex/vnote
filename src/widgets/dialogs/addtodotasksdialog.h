#ifndef VNOTEX_ADDTODOTASKSDIALOG_H
#define VNOTEX_ADDTODOTASKSDIALOG_H

#include <QDialog>
#include <QString>
#include <QStringList>

#include <functional>

class QDialogButtonBox;
class QLabel;
class QListWidget;
class QToolButton;

namespace vnotex {

class AddTodoTasksController;
class ServiceLocator;
struct AddTodoSelectionOptions {
  bool m_fromProtectedNote = false;
  std::function<bool()> m_sourceValid;
  QString m_defaultNotebookPathForTest;
  QString m_sourceFilePath;
  QString m_sourceNotebookId;
};

class AddTodoTasksDialog : public QDialog {
  Q_OBJECT
public:
  using SelectionOptions = AddTodoSelectionOptions;

  explicit AddTodoTasksDialog(ServiceLocator &p_services, AddTodoTasksController *p_controller,
                              const QStringList &p_initialTitles, bool p_fromProtectedNote = false,
                              std::function<bool()> p_sourceValid = {},
                              QWidget *p_parent = nullptr);

  static bool runFromSelection(ServiceLocator &p_services, const QString &p_selectedText,
                               QWidget *p_parent, const SelectionOptions &p_options = {});

public slots:
  void reject() override;
private slots:
  void handleProtectedLocking();

private:
  void setupUi(const QStringList &p_initialTitles, bool p_fromProtectedNote);
  void refreshIcons();
  void refreshHeaderAndButtons();
  void refreshListButton();
  void refreshDueButton();
  void setControlsEnabled(bool p_enabled);
  QStringList collectTitles() const;
  void showListMenu();
  void showDueMenu();
  void pickDueDate();
  void handleAccept();
  void handleSubmitFinished(bool p_saved, bool p_installed, const QString &p_error);

  ServiceLocator &m_services;
  AddTodoTasksController *m_controller = nullptr;
  std::function<bool()> m_sourceValid;
  bool m_fromProtectedNote = false;
  bool m_forceReject = false;

  QLabel *m_headerLabel = nullptr;
  QLabel *m_fileLabel = nullptr;
  QLabel *m_protectedWarning = nullptr;
  QListWidget *m_tasksList = nullptr;
  QToolButton *m_selectList = nullptr;
  QToolButton *m_addDue = nullptr;
  QLabel *m_errorLabel = nullptr;
  QDialogButtonBox *m_buttonBox = nullptr;
};

} // namespace vnotex

#endif // VNOTEX_ADDTODOTASKSDIALOG_H
