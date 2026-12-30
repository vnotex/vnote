#include "addtodotasksdialog.h"

#include <QCoreApplication>
#include <QDate>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <controllers/addtodotaskscontroller.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <gui/services/themeservice.h>
#include <gui/utils/iconutils.h>
#include <widgets/editors/todotaskaddwidget.h>
#include <widgets/messageboxhelper.h>

using namespace vnotex;

AddTodoTasksDialog::AddTodoTasksDialog(ServiceLocator &p_services,
                                       AddTodoTasksController *p_controller,
                                       const QStringList &p_initialTitles, bool p_fromProtectedNote,
                                       std::function<bool()> p_sourceValid, QWidget *p_parent)
    : QDialog(p_parent), m_services(p_services), m_controller(p_controller),
      m_sourceValid(std::move(p_sourceValid)), m_fromProtectedNote(p_fromProtectedNote) {
  setObjectName(QStringLiteral("addTodoTasksDialog"));
  setWindowTitle(tr("Add as TODO"));
  setWindowModality(Qt::ApplicationModal);
  setMinimumWidth(420);

  setupUi(p_initialTitles, p_fromProtectedNote);

  connect(m_controller, &AddTodoTasksController::submitFinished, this,
          &AddTodoTasksDialog::handleSubmitFinished);

  if (auto *theme = m_services.get<ThemeService>()) {
    connect(theme, &ThemeService::themeChanged, this, &AddTodoTasksDialog::refreshIcons);
  }
  if (m_fromProtectedNote) {
    if (auto *buffers = m_services.get<BufferService>()) {
      connect(buffers->asQObject(), SIGNAL(protectedLockingChanged(bool)), this,
              SLOT(handleProtectedLocking()));
    }
  }
}

void AddTodoTasksDialog::setupUi(const QStringList &p_initialTitles, bool p_fromProtectedNote) {
  auto *mainLayout = new QVBoxLayout(this);
  mainLayout->setSpacing(10);

  auto *headerRow = new QHBoxLayout();
  headerRow->setContentsMargins(0, 0, 0, 0);
  m_headerLabel = new QLabel(this);
  m_headerLabel->setObjectName(QStringLiteral("addTodoHeaderLabel"));
  headerRow->addWidget(m_headerLabel);
  headerRow->addStretch(1);

  m_fileLabel = new QLabel(QFileInfo(m_controller->getFilePath()).fileName(), this);
  m_fileLabel->setObjectName(QStringLiteral("addTodoFileLabel"));
  m_fileLabel->setProperty("MutedText", true);
  m_fileLabel->setToolTip(m_controller->getFilePath());
  headerRow->addWidget(m_fileLabel);
  mainLayout->addLayout(headerRow);

  if (p_fromProtectedNote) {
    m_protectedWarning = new QLabel(
        tr("This note is encrypted. Tasks added to the TODO file will be stored as plain text."),
        this);
    m_protectedWarning->setObjectName(QStringLiteral("addTodoProtectedWarning"));
    m_protectedWarning->setWordWrap(true);
    m_protectedWarning->setProperty("SeverityText", QStringLiteral("warning"));
    mainLayout->addWidget(m_protectedWarning);
  }

  m_tasksList = new QListWidget(this);
  m_tasksList->setObjectName(QStringLiteral("addTodoTasksList"));
  m_tasksList->setAccessibleName(tr("Tasks to create"));
  m_tasksList->setAlternatingRowColors(true);
  m_tasksList->setMinimumHeight(140);
  for (const auto &title : p_initialTitles) {
    auto *item = new QListWidgetItem(title, m_tasksList);
    item->setFlags(item->flags() | Qt::ItemIsEditable);
  }
  connect(m_tasksList, &QListWidget::itemChanged, this,
          &AddTodoTasksDialog::refreshHeaderAndButtons);
  mainLayout->addWidget(m_tasksList, 1);

  auto *controlsRow = new QHBoxLayout();
  controlsRow->setContentsMargins(0, 0, 0, 0);
  controlsRow->setSpacing(8);

  m_selectList = new QToolButton(this);
  m_selectList->setObjectName(QStringLiteral("addTodoSelectList"));
  m_selectList->setAccessibleName(QCoreApplication::translate("vnotex::TodoEditor", "Select List"));
  m_selectList->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  m_selectList->setIconSize(QSize(18, 18));
  connect(m_selectList, &QToolButton::clicked, this, &AddTodoTasksDialog::showListMenu);
  controlsRow->addWidget(m_selectList);

  m_addDue = new QToolButton(this);
  m_addDue->setObjectName(QStringLiteral("addTodoDueDate"));
  m_addDue->setAccessibleName(QCoreApplication::translate("vnotex::TodoEditor", "Add Due Date"));
  m_addDue->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  m_addDue->setIconSize(QSize(18, 18));
  connect(m_addDue, &QToolButton::clicked, this, &AddTodoTasksDialog::showDueMenu);
  controlsRow->addWidget(m_addDue);
  controlsRow->addStretch(1);
  mainLayout->addLayout(controlsRow);

  m_errorLabel = new QLabel(this);
  m_errorLabel->setObjectName(QStringLiteral("addTodoErrorLabel"));
  m_errorLabel->setWordWrap(true);
  m_errorLabel->setProperty("SeverityText", QStringLiteral("error"));
  m_errorLabel->setVisible(false);
  mainLayout->addWidget(m_errorLabel);

  m_buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  m_buttonBox->setObjectName(QStringLiteral("addTodoButtonBox"));
  if (auto *okBtn = m_buttonBox->button(QDialogButtonBox::Ok)) {
    okBtn->setObjectName(QStringLiteral("addTodoAccept"));
  }
  if (auto *cancelBtn = m_buttonBox->button(QDialogButtonBox::Cancel)) {
    cancelBtn->setObjectName(QStringLiteral("addTodoCancel"));
  }
  connect(m_buttonBox, &QDialogButtonBox::accepted, this, &AddTodoTasksDialog::handleAccept);
  connect(m_buttonBox, &QDialogButtonBox::rejected, this, &AddTodoTasksDialog::reject);
  mainLayout->addWidget(m_buttonBox);

  refreshIcons();
  refreshListButton();
  refreshDueButton();
  refreshHeaderAndButtons();
}

void AddTodoTasksDialog::refreshIcons() {
  auto *theme = m_services.get<ThemeService>();
  if (!theme) {
    return;
  }
  m_selectList->setIcon(
      IconUtils::fetchIconWithDisabledState(theme->getIconFile(QStringLiteral("list_tree.svg"))));
  m_addDue->setIcon(
      IconUtils::fetchIconWithDisabledState(theme->getIconFile(QStringLiteral("calendar.svg"))));
}

void AddTodoTasksDialog::refreshHeaderAndButtons() {
  const int count = collectTitles().size();
  m_headerLabel->setText(tr("Tasks to create (%n)", "", count));
  if (auto *okBtn = m_buttonBox->button(QDialogButtonBox::Ok)) {
    okBtn->setEnabled(count > 0 && !m_controller->isSubmitting());
  }
}

void AddTodoTasksDialog::refreshListButton() {
  const QString name = m_controller->getSelectedListDisplayName();
  m_selectList->setText(name);
  m_selectList->setToolTip(
      QCoreApplication::translate("vnotex::TodoEditor", "Select List\n%1").arg(name));
  m_selectList->setAccessibleDescription(name);
}

void AddTodoTasksDialog::refreshDueButton() {
  const QDate due = m_controller->getDueDate();
  const QString date = due.isValid() ? QLocale().toString(due, QLocale::ShortFormat) : QString();
  m_addDue->setText(
      date.isEmpty() ? QCoreApplication::translate("vnotex::TodoEditor", "Add Due Date") : date);
  m_addDue->setToolTip(
      date.isEmpty()
          ? QCoreApplication::translate("vnotex::TodoEditor", "Add Due Date")
          : QCoreApplication::translate("vnotex::TodoEditor", "Add Due Date\n%1").arg(date));
  m_addDue->setAccessibleDescription(date);
}

void AddTodoTasksDialog::setControlsEnabled(bool p_enabled) {
  m_tasksList->setEnabled(p_enabled);
  m_selectList->setEnabled(p_enabled);
  m_addDue->setEnabled(p_enabled);
  if (auto *okBtn = m_buttonBox->button(QDialogButtonBox::Ok)) {
    okBtn->setEnabled(p_enabled && !collectTitles().isEmpty());
  }
  if (auto *cancelBtn = m_buttonBox->button(QDialogButtonBox::Cancel)) {
    cancelBtn->setEnabled(p_enabled);
  }
}

QStringList AddTodoTasksDialog::collectTitles() const {
  QStringList titles;
  for (int i = 0; i < m_tasksList->count(); ++i) {
    const QString text = sanitizeSingleLine(m_tasksList->item(i)->text()).trimmed();
    if (!text.isEmpty()) {
      titles.append(text);
    }
  }
  return titles;
}

void AddTodoTasksDialog::showListMenu() {
  if (!m_selectList->isEnabled()) {
    return;
  }
  const auto destinations = m_controller->getListDestinations();
  QVector<TodoListOption> options;
  options.reserve(destinations.size());
  for (const auto &dest : destinations) {
    options.append({dest.m_label, dest.m_key, dest.m_checked});
  }
  const QPointer<AddTodoTasksDialog> self(this);
  popupTodoListMenu(
      m_selectList, options, [self]() { return self && !self->m_controller->isSubmitting(); },
      [this](const QString &p_key) {
        m_controller->setSelectedListKey(p_key);
        refreshListButton();
      });
}

void AddTodoTasksDialog::showDueMenu() {
  if (!m_addDue->isEnabled()) {
    return;
  }
  const QPointer<AddTodoTasksDialog> self(this);
  const QDate today = QDate::currentDate();
  const QDate currentDue = m_controller->getDueDate();
  popupTodoDueMenu(
      m_addDue, today, currentDue, currentDue.isValid(), true,
      [self]() { return self && !self->m_controller->isSubmitting(); },
      [this](const QDate &p_date) {
        m_controller->setDueDate(p_date);
        refreshDueButton();
      },
      [this]() { pickDueDate(); });
}

void AddTodoTasksDialog::pickDueDate() {
  if (!m_addDue->isEnabled()) {
    return;
  }
  const QPointer<AddTodoTasksDialog> self(this);
  openTodoDueDatePicker(
      this, QDate::currentDate(), m_controller->getDueDate(),
      [self]() { return self && !self->m_controller->isSubmitting(); },
      [this](const QDate &p_date) {
        m_controller->setDueDate(p_date);
        refreshDueButton();
      });
}

void AddTodoTasksDialog::handleAccept() {
  if (m_controller->isSubmitting()) {
    return;
  }
  if (m_sourceValid && !m_sourceValid()) {
    m_tasksList->clear();
    m_forceReject = true;
    QDialog::reject();
    return;
  }
  const QStringList titles = collectTitles();
  if (titles.isEmpty()) {
    return;
  }
  m_errorLabel->setVisible(false);
  m_errorLabel->clear();
  setControlsEnabled(false);

  QString error;
  if (!m_controller->submitTasks(titles, &error)) {
    setControlsEnabled(true);
    m_errorLabel->setText(error.isEmpty() ? tr("The tasks could not be added.") : error);
    m_errorLabel->setVisible(true);
  }
}

void AddTodoTasksDialog::handleSubmitFinished(bool p_saved, bool p_installed,
                                              const QString &p_error) {
  if (p_saved) {
    if (!p_error.isEmpty()) {
      MessageBoxHelper::notify(MessageBoxHelper::Warning, p_error, this);
    }
    QDialog::accept();
    return;
  }
  if (p_installed) {
    // Edits are already installed in the buffer; close to prevent duplicate retries.
    MessageBoxHelper::notify(
        MessageBoxHelper::Warning,
        p_error.isEmpty() ? tr("The tasks were added but could not be saved.") : p_error, this);
    QDialog::accept();
    return;
  }
  setControlsEnabled(true);
  m_errorLabel->setText(p_error.isEmpty() ? tr("The tasks could not be added.") : p_error);
  m_errorLabel->setVisible(true);
}

void AddTodoTasksDialog::reject() {
  if (!m_forceReject && m_controller && m_controller->isSubmitting()) {
    return;
  }
  if (m_fromProtectedNote && m_tasksList) {
    m_tasksList->clear();
  }
  QDialog::reject();
}

void AddTodoTasksDialog::handleProtectedLocking() {
  if (m_tasksList) {
    m_tasksList->clear();
  }
  if (m_controller && m_controller->isSubmitting()) {
    m_controller->cancelPendingEdit();
  }
  m_forceReject = true;
  QDialog::reject();
}

bool AddTodoTasksDialog::runFromSelection(ServiceLocator &p_services, const QString &p_selectedText,
                                          QWidget *p_parent, const SelectionOptions &p_options) {
  if (p_options.m_sourceValid && !p_options.m_sourceValid()) {
    return false;
  }
  const QStringList lines = splitTaskLines(p_selectedText);
  if (lines.isEmpty()) {
    return false;
  }

  const QPointer<QWidget> parent(p_parent);
  QStringList titles = lines;
  if (lines.size() >= 2) {
    QPointer<QMessageBox> box = new QMessageBox(
        QMessageBox::Question, tr("Add Multiple Tasks"),
        tr("The selected text contains %n lines. Create separate tasks or one task?", "",
           lines.size()),
        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, p_parent);
    if (auto *yesBtn = box->button(QMessageBox::Yes)) {
      yesBtn->setText(
          QCoreApplication::translate("vnotex::TodoEditor", "Add %n Tasks", nullptr, lines.size()));
    }
    if (auto *noBtn = box->button(QMessageBox::No)) {
      noBtn->setText(QCoreApplication::translate("vnotex::TodoEditor", "One Task"));
    }
    box->setDefaultButton(QMessageBox::Yes);
    box->setEscapeButton(QMessageBox::Cancel);
    if (p_options.m_fromProtectedNote) {
      if (auto *buffers = p_services.get<BufferService>()) {
        QObject::connect(buffers->asQObject(), SIGNAL(protectedLockingChanged(bool)), box,
                         SLOT(reject()));
      }
    }
    const int answer = box->exec();
    if (box) {
      delete box;
    }
    if (p_parent && !parent) {
      return false;
    }
    if (p_options.m_sourceValid && !p_options.m_sourceValid()) {
      return false;
    }
    if (answer == QMessageBox::No) {
      titles = {sanitizeSingleLine(p_selectedText).trimmed()};
    } else if (answer != QMessageBox::Yes) {
      return false;
    }
  }

  AddTodoTasksController controller(p_services);
  if (!p_options.m_defaultNotebookPathForTest.isEmpty()) {
    controller.setDefaultNotebookPathForTest(p_options.m_defaultNotebookPathForTest);
  }
  if (!p_options.m_sourceFilePath.isEmpty()) {
    controller.setSourceFile(p_options.m_sourceFilePath, p_options.m_sourceNotebookId);
  }
  QString error;
  if (!controller.loadBackend(&error)) {
    if (!p_parent || parent) {
      MessageBoxHelper::notify(MessageBoxHelper::Warning,
                               error.isEmpty() ? tr("The TODO file could not be loaded.") : error,
                               parent);
    }
    return false;
  }
  if ((p_parent && !parent) || (p_options.m_sourceValid && !p_options.m_sourceValid())) {
    return false;
  }

  QPointer<AddTodoTasksDialog> dialog =
      new AddTodoTasksDialog(p_services, &controller, titles, p_options.m_fromProtectedNote,
                             p_options.m_sourceValid, parent);
  const int result = dialog->exec();
  if (dialog) {
    delete dialog;
  }
  return result == QDialog::Accepted;
}
