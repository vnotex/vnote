#include "todotaskaddwidget.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCalendarWidget>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <core/servicelocator.h>
#include <gui/services/themeservice.h>
#include <gui/utils/iconutils.h>

using namespace vnotex;

namespace {

template <typename Widget>
Widget *named(Widget *p_widget, const char *p_objectName, const QString &p_accessibleName) {
  p_widget->setObjectName(QString::fromLatin1(p_objectName));
  p_widget->setAccessibleName(p_accessibleName);
  return p_widget;
}

} // namespace

namespace vnotex {

bool containsLineBreak(const QString &p_text) {
  return p_text.contains(QLatin1Char('\n')) || p_text.contains(QLatin1Char('\r')) ||
         p_text.contains(QChar::ParagraphSeparator) || p_text.contains(QChar::LineSeparator);
}

QString sanitizeSingleLine(QString p_text) {
  p_text.replace(QLatin1String("\r\n"), QLatin1String(" "));
  for (QChar &ch : p_text) {
    if (ch == QLatin1Char('\r') || ch == QLatin1Char('\n') || ch == QChar::LineSeparator ||
        ch == QChar::ParagraphSeparator) {
      ch = QLatin1Char(' ');
    }
  }
  return p_text;
}

QStringList splitTaskLines(const QString &p_text) {
  QStringList lines;
  int start = 0;
  const int len = p_text.size();
  for (int i = 0; i <= len; ++i) {
    const bool atEnd = i == len;
    const bool isBreak =
        !atEnd &&
        (p_text.at(i) == QLatin1Char('\r') || p_text.at(i) == QLatin1Char('\n') ||
         p_text.at(i) == QChar::LineSeparator || p_text.at(i) == QChar::ParagraphSeparator);
    if (atEnd || isBreak) {
      const QString trimmed = p_text.mid(start, i - start).trimmed();
      if (!trimmed.isEmpty()) {
        lines.append(trimmed);
      }
      if (!atEnd && p_text.at(i) == QLatin1Char('\r') && i + 1 < len &&
          p_text.at(i + 1) == QLatin1Char('\n')) {
        ++i;
      }
      start = i + 1;
    }
  }
  return lines;
}

QClipboard::Mode pasteModeForKey(const QKeyEvent *p_key) {
  if (p_key && p_key->key() == Qt::Key_Insert &&
      (p_key->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) ==
          (Qt::ControlModifier | Qt::ShiftModifier) &&
      QApplication::clipboard() && QApplication::clipboard()->supportsSelection()) {
    return QClipboard::Selection;
  }
  return QClipboard::Clipboard;
}

void insertSanitizedSingleLine(QLineEdit *p_line, const QString &p_raw) {
  if (!p_line || !p_line->isEnabled() || p_line->isReadOnly()) {
    return;
  }
  const QString sanitized = sanitizeSingleLine(p_raw);
  if (sanitized.isEmpty() && !p_line->hasSelectedText()) {
    return;
  }
  // Break native undo coalescing before and after paste so undo/redo matches QLineEdit::paste().
  const int pos = p_line->cursorPosition();
  const int selStart = p_line->selectionStart();
  const int selLen = p_line->selectedText().size();
  const int textLen = p_line->text().size();
  if (textLen > 0) {
    p_line->setCursorPosition(pos == 0 ? 1 : 0);
    p_line->setCursorPosition(pos);
  }
  if (selStart >= 0 && selLen > 0) {
    if (pos == selStart) {
      p_line->setSelection(selStart + selLen, -selLen);
    } else {
      p_line->setSelection(selStart, selLen);
    }
  }
  const QPointer<QLineEdit> guarded(p_line);
  p_line->insert(sanitized);
  if (guarded) {
    const int afterPos = guarded->cursorPosition();
    if (guarded->text().size() > 0) {
      guarded->setCursorPosition(afterPos == 0 ? 1 : 0);
      guarded->setCursorPosition(afterPos);
    }
  }
}

void pasteSingleLine(QLineEdit *p_line, QClipboard::Mode p_mode) {
  if (!p_line || !p_line->isEnabled() || p_line->isReadOnly()) {
    return;
  }
  auto *clipboard = QApplication::clipboard();
  if (!clipboard) {
    return;
  }
  const QString raw = clipboard->text(p_mode);
  if (p_mode == QClipboard::Clipboard && !containsLineBreak(raw)) {
    p_line->paste();
    return;
  }
  insertSanitizedSingleLine(p_line, raw);
}

QMenu *popupTodoListMenu(QWidget *p_anchor, const QVector<TodoListOption> &p_options,
                         const std::function<bool()> &p_stillValid,
                         const std::function<void(const QString &)> &p_onSelected) {
  if (!p_anchor || p_options.isEmpty()) {
    return nullptr;
  }
  auto *menu = named(new QMenu(p_anchor), "todoSelectListMenu",
                     QCoreApplication::translate("vnotex::TodoEditor", "Select List"));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  auto *choices = new QActionGroup(menu);
  for (const auto &opt : p_options) {
    auto *action = menu->addAction(opt.m_label);
    action->setData(opt.m_key);
    action->setCheckable(true);
    action->setChecked(opt.m_checked);
    choices->addAction(action);
    const QString key = opt.m_key;
    QObject::connect(action, &QAction::triggered, p_anchor, [p_stillValid, p_onSelected, key]() {
      if (!p_stillValid || p_stillValid()) {
        p_onSelected(key);
      }
    });
  }
  menu->popup(p_anchor->mapToGlobal(QPoint(0, p_anchor->height())));
  return menu;
}

QMenu *popupTodoDueMenu(QWidget *p_anchor, const QDate &p_today, const QDate &p_currentDue,
                        bool p_hasExplicitDue, bool p_allowClear,
                        const std::function<bool()> &p_stillValid,
                        const std::function<void(const QDate &)> &p_onDatePicked,
                        const std::function<void()> &p_onPickCustomDate) {
  if (!p_anchor) {
    return nullptr;
  }
  const QDate today = p_today.isValid() ? p_today : QDate::currentDate();
  auto *menu = named(new QMenu(p_anchor), "todoAddDueMenu",
                     QCoreApplication::translate("vnotex::TodoEditor", "Add Due Date"));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  auto *choices = new QActionGroup(menu);
  choices->setExclusionPolicy(QActionGroup::ExclusionPolicy::Exclusive);
  const auto addDate = [&](const QString &p_label, const char *p_name, const QDate &p_date,
                           bool p_preset) {
    auto *action = menu->addAction(p_label);
    action->setObjectName(QString::fromLatin1(p_name));
    if (p_preset) {
      action->setCheckable(true);
      choices->addAction(action);
      action->setChecked(p_currentDue.isValid() && p_currentDue == p_date);
    }
    QObject::connect(action, &QAction::triggered, p_anchor,
                     [p_stillValid, p_onDatePicked, p_date]() {
                       if (!p_stillValid || p_stillValid()) {
                         p_onDatePicked(p_date);
                       }
                     });
  };
  addDate(QCoreApplication::translate("vnotex::TodoEditor", "Today"), "todoAddDueTodayAction",
          today, true);
  addDate(QCoreApplication::translate("vnotex::TodoEditor", "Tomorrow"), "todoAddDueTomorrowAction",
          today.addDays(1), true);
  addDate(QCoreApplication::translate("vnotex::TodoEditor", "Next Week"),
          "todoAddDueNextWeekAction", today.addDays(7), true);
  menu->addSeparator();
  auto *pick = menu->addAction(QCoreApplication::translate("vnotex::TodoEditor", "Pick A Date"));
  pick->setObjectName(QStringLiteral("todoPickAddDueDateAction"));
  QObject::connect(pick, &QAction::triggered, p_anchor, [p_stillValid, p_onPickCustomDate]() {
    if (!p_stillValid || p_stillValid()) {
      p_onPickCustomDate();
    }
  });
  if (p_hasExplicitDue && p_allowClear) {
    menu->addSeparator();
    addDate(QCoreApplication::translate("vnotex::TodoEditor", "Remove Due Date"),
            "todoClearAddDueAction", {}, false);
  }
  menu->popup(p_anchor->mapToGlobal(QPoint(0, p_anchor->height())));
  return menu;
}

QDialog *openTodoDueDatePicker(QWidget *p_parent, const QDate &p_today, const QDate &p_currentDue,
                               const std::function<bool()> &p_stillValid,
                               const std::function<void(const QDate &)> &p_onDatePicked) {
  const QDate today = p_today.isValid() ? p_today : QDate::currentDate();
  auto *dialog = named(new QDialog(p_parent), "todoAddDueDateDialog",
                       QCoreApplication::translate("vnotex::TodoEditor", "Pick A Date"));
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setWindowTitle(QCoreApplication::translate("vnotex::TodoEditor", "Pick A Date"));
  auto *layout = new QVBoxLayout(dialog);
  auto *calendar = named(new QCalendarWidget(dialog), "todoAddDueCalendar",
                         QCoreApplication::translate("vnotex::TodoEditor", "New task due date"));
  calendar->setSelectedDate(p_currentDue.isValid() ? p_currentDue : today);
  layout->addWidget(calendar);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
  named(buttons->button(QDialogButtonBox::Ok), "todoAddDueDateAccept",
        QCoreApplication::translate("vnotex::TodoEditor", "Set due date"));
  named(buttons->button(QDialogButtonBox::Cancel), "todoAddDueDateCancel",
        QCoreApplication::translate("vnotex::TodoEditor", "Cancel due date"));
  layout->addWidget(buttons);
  QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
  QObject::connect(dialog, &QDialog::accepted, p_parent,
                   [p_stillValid, p_onDatePicked, calendar]() {
                     if (!p_stillValid || p_stillValid()) {
                       p_onDatePicked(calendar->selectedDate());
                     }
                   });
  dialog->open();
  return dialog;
}

TodoTaskAddWidget::TodoTaskAddWidget(ServiceLocator &p_services, QWidget *p_parent)
    : QWidget(p_parent), m_services(p_services) {
  named(this, "todoQuickAddArea", QCoreApplication::translate("vnotex::TodoEditor", "Add a task"));

  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(8);

  m_input = named(new QLineEdit(this), "todoAddTask",
                  QCoreApplication::translate("vnotex::TodoEditor", "Add a task"));
  m_input->setPlaceholderText(QCoreApplication::translate("vnotex::TodoEditor", "Add a task"));
  m_input->setStyleSheet(QStringLiteral("QLineEdit { padding: 10px 12px; min-height: 20px; }"));
  m_input->installEventFilter(this);

  m_selectList = named(new QToolButton(this), "todoSelectList",
                       QCoreApplication::translate("vnotex::TodoEditor", "Select List"));
  m_addDue = named(new QToolButton(this), "todoAddDueDate",
                   QCoreApplication::translate("vnotex::TodoEditor", "Add Due Date"));
  for (auto *button : {m_selectList, m_addDue}) {
    button->setAutoRaise(true);
    button->setIconSize(QSize(20, 20));
    button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    button->setStyleSheet(QStringLiteral("QToolButton { padding: 8px; }"));
  }

  layout->addWidget(m_input, 1);
  layout->addWidget(m_selectList, 0, Qt::AlignVCenter);
  layout->addWidget(m_addDue, 0, Qt::AlignVCenter);

  refreshIcons();
  refreshDueButton();
  if (auto *theme = m_services.get<ThemeService>()) {
    connect(theme, &ThemeService::themeChanged, this, &TodoTaskAddWidget::refreshIcons);
  }

  connect(m_selectList, &QToolButton::clicked, this, &TodoTaskAddWidget::showListMenu);
  connect(m_addDue, &QToolButton::clicked, this, &TodoTaskAddWidget::showDueMenu);
  connect(m_input, &QLineEdit::returnPressed, this, [this]() {
    const QString title = m_input->text().trimmed();
    if (!title.isEmpty() && canSubmitTasks()) {
      emit taskSubmitted(title);
    }
  });
}

QLineEdit *TodoTaskAddWidget::input() const { return m_input; }

QToolButton *TodoTaskAddWidget::selectListButton() const { return m_selectList; }

QToolButton *TodoTaskAddWidget::dueDateButton() const { return m_addDue; }

QString TodoTaskAddWidget::text() const { return m_input->text(); }

void TodoTaskAddWidget::clearInput() { m_input->clear(); }

void TodoTaskAddWidget::focusInput(Qt::FocusReason p_reason) { m_input->setFocus(p_reason); }

void TodoTaskAddWidget::setControlsVisible(bool p_visible) {
  setVisible(p_visible);
  m_input->setVisible(p_visible);
  m_selectList->setVisible(p_visible);
  m_addDue->setVisible(p_visible);
}

void TodoTaskAddWidget::setWritable(bool p_writable) {
  m_selectList->setEnabled(p_writable);
  m_addDue->setEnabled(p_writable);
  m_input->setEnabled(p_writable);
}

void TodoTaskAddWidget::setInputToolTip(const QString &p_toolTip) {
  m_input->setToolTip(p_toolTip);
}

void TodoTaskAddWidget::setSelectedListName(const QString &p_name) {
  m_selectList->setToolTip(
      QCoreApplication::translate("vnotex::TodoEditor", "Select List\n%1").arg(p_name));
  m_selectList->setAccessibleDescription(p_name);
}

void TodoTaskAddWidget::setListOptionsProvider(std::function<QVector<ListOption>()> p_provider) {
  m_listOptionsProvider = std::move(p_provider);
}

QDate TodoTaskAddWidget::dueDate() const { return m_dueDate; }

QDate TodoTaskAddWidget::effectiveDueDate() const {
  return m_dueDate.isValid() ? m_dueDate : m_defaultDueDate;
}

void TodoTaskAddWidget::setDueDate(const QDate &p_date) {
  m_dueDate = p_date;
  refreshDueButton();
}

void TodoTaskAddWidget::clearDueDate() { setDueDate({}); }

void TodoTaskAddWidget::setDefaultDueDate(const QDate &p_date) {
  m_defaultDueDate = p_date;
  refreshDueButton();
}

void TodoTaskAddWidget::setToday(const QDate &p_today) { m_today = p_today; }

void TodoTaskAddWidget::setAllowClearDueDate(bool p_allow) { m_allowClearDueDate = p_allow; }

void TodoTaskAddWidget::setCanSubmitProvider(std::function<bool()> p_provider) {
  m_canSubmitProvider = std::move(p_provider);
}

void TodoTaskAddWidget::setContextGuardFactory(std::function<ContextGuard()> p_factory) {
  m_contextGuardFactory = std::move(p_factory);
}

bool TodoTaskAddWidget::shouldInterceptMiddlePress() const {
  return m_input && QApplication::clipboard() && QApplication::clipboard()->supportsSelection() &&
         !m_input->isReadOnly() && m_input->isEnabled() &&
         splitTaskLines(QApplication::clipboard()->text(QClipboard::Selection)).size() >= 2 &&
         canSubmitTasks();
}

void TodoTaskAddWidget::paste(QClipboard::Mode p_mode, std::optional<QPoint> p_cursorPos) {
  if (!m_input || !m_input->isEnabled() || m_input->isReadOnly()) {
    return;
  }
  auto *clipboard = QApplication::clipboard();
  if (!clipboard) {
    return;
  }
  const QString raw = clipboard->text(p_mode);
  const QStringList titles = splitTaskLines(raw);
  if (titles.size() < 2 || !canSubmitTasks()) {
    if (p_cursorPos) {
      m_input->setCursorPosition(m_input->cursorPositionAt(*p_cursorPos));
    }
    pasteSingleLine(m_input, p_mode);
    return;
  }
  const QPointer<TodoTaskAddWidget> self(this);
  const auto stillValid = captureContextGuard();
  const QDate capturedDue = m_dueDate;
  const QString capturedText = m_input->text();
  const int capturedCursor = m_input->cursorPosition();
  const bool capturedHasSelection = m_input->hasSelectedText();
  const int capturedSelStart = m_input->selectionStart();
  const int capturedSelEnd = m_input->selectionEnd();
  QPointer<QMessageBox> box = new QMessageBox(
      QMessageBox::Question,
      QCoreApplication::translate("vnotex::TodoEditor", "Paste Multiple Lines"),
      QCoreApplication::translate(
          "vnotex::TodoEditor",
          "The clipboard contains %n lines. Add them as separate tasks or paste as one task?",
          nullptr, titles.size()),
      QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, this);
  if (auto *yesBtn = box->button(QMessageBox::Yes)) {
    yesBtn->setText(
        QCoreApplication::translate("vnotex::TodoEditor", "Add %n Tasks", nullptr, titles.size()));
  }
  if (auto *noBtn = box->button(QMessageBox::No)) {
    noBtn->setText(QCoreApplication::translate("vnotex::TodoEditor", "One Task"));
  }
  box->setDefaultButton(QMessageBox::Yes);
  box->setEscapeButton(QMessageBox::Cancel);
  const int answer = box->exec();
  if (box) {
    delete box;
  }
  if (!self || !m_input || !m_input->isEnabled() || m_input->isReadOnly() ||
      m_dueDate != capturedDue || !stillValid()) {
    return;
  }
  auto restoreSelection = [&]() {
    if (m_input->text() != capturedText) {
      return;
    }
    if (capturedHasSelection) {
      if (m_input->hasSelectedText() && m_input->selectionStart() == capturedSelStart &&
          m_input->selectionEnd() == capturedSelEnd &&
          m_input->cursorPosition() == capturedCursor) {
        return;
      }
      const int anchor = (capturedCursor == capturedSelStart) ? capturedSelEnd : capturedSelStart;
      m_input->setSelection(anchor, capturedCursor - anchor);
    } else if (m_input->hasSelectedText() || m_input->cursorPosition() != capturedCursor) {
      m_input->setCursorPosition(capturedCursor);
    }
  };
  if (answer == QMessageBox::Yes) {
    emit multipleTasksSubmitted(titles);
  } else if (answer == QMessageBox::No) {
    if (p_cursorPos) {
      m_input->setCursorPosition(m_input->cursorPositionAt(*p_cursorPos));
    } else {
      restoreSelection();
    }
    insertSanitizedSingleLine(m_input, raw);
  } else {
    restoreSelection();
  }
}

bool TodoTaskAddWidget::eventFilter(QObject *p_object, QEvent *p_event) {
  if (p_object != m_input || !m_input) {
    return QWidget::eventFilter(p_object, p_event);
  }
  if (p_event->type() == QEvent::ShortcutOverride || p_event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(p_event);
    if (key->matches(QKeySequence::Paste) && m_input->isEnabled() && !m_input->isReadOnly()) {
      const QClipboard::Mode mode = pasteModeForKey(key);
      if (mode == QClipboard::Selection && QApplication::clipboard() &&
          !containsLineBreak(QApplication::clipboard()->text(mode))) {
        return QWidget::eventFilter(p_object, p_event);
      }
      key->accept();
      if (p_event->type() == QEvent::KeyPress) {
        paste(mode);
      }
      return true;
    }
  } else if (p_event->type() == QEvent::MouseButtonPress) {
    auto *mouse = static_cast<QMouseEvent *>(p_event);
    if (mouse->button() == Qt::MiddleButton && shouldInterceptMiddlePress()) {
      mouse->accept();
      return true;
    }
  } else if (p_event->type() == QEvent::MouseButtonRelease) {
    auto *mouse = static_cast<QMouseEvent *>(p_event);
    if (mouse->button() == Qt::MiddleButton && QApplication::clipboard() &&
        QApplication::clipboard()->supportsSelection() && !m_input->isReadOnly() &&
        m_input->isEnabled() &&
        containsLineBreak(QApplication::clipboard()->text(QClipboard::Selection))) {
      paste(QClipboard::Selection, mouse->position().toPoint());
      mouse->accept();
      return true;
    }
  } else if (p_event->type() == QEvent::ContextMenu) {
    auto *menuEvent = static_cast<QContextMenuEvent *>(p_event);
    auto *menu = m_input->createStandardContextMenu();
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const QString pasteLabel = QLineEdit::tr("&Paste");
    for (auto *action : menu->actions()) {
      const QString label = action->text().section(QLatin1Char('\t'), 0, 0);
      if (label == pasteLabel || action->shortcut() == QKeySequence::Paste) {
        action->disconnect(m_input);
        connect(action, &QAction::triggered, this, [this]() { paste(QClipboard::Clipboard); });
        break;
      }
    }
    menu->popup(menuEvent->globalPos());
    menuEvent->accept();
    return true;
  }
  return QWidget::eventFilter(p_object, p_event);
}

void TodoTaskAddWidget::refreshIcons() {
  auto *theme = m_services.get<ThemeService>();
  if (!theme) {
    return;
  }
  m_selectList->setIcon(
      IconUtils::fetchIconWithDisabledState(theme->getIconFile(QStringLiteral("list_tree.svg"))));
  m_addDue->setIcon(
      IconUtils::fetchIconWithDisabledState(theme->getIconFile(QStringLiteral("calendar.svg"))));
}

void TodoTaskAddWidget::refreshDueButton() {
  const QDate due = effectiveDueDate();
  const QString date = due.isValid() ? QLocale().toString(due, QLocale::ShortFormat) : QString();
  m_addDue->setToolTip(
      date.isEmpty()
          ? QCoreApplication::translate("vnotex::TodoEditor", "Add Due Date")
          : QCoreApplication::translate("vnotex::TodoEditor", "Add Due Date\n%1").arg(date));
  m_addDue->setAccessibleDescription(date);
}

void TodoTaskAddWidget::showListMenu() {
  if (!m_selectList->isEnabled() || !m_listOptionsProvider) {
    return;
  }
  const auto options = m_listOptionsProvider();
  const auto stillValid = captureContextGuard();
  popupTodoListMenu(m_selectList, options, stillValid,
                    [this](const QString &p_key) { emit listSelected(p_key); });
}

void TodoTaskAddWidget::showDueMenu() {
  if (!m_addDue->isEnabled()) {
    return;
  }
  const auto stillValid = captureContextGuard();
  popupTodoDueMenu(
      m_addDue, m_today, effectiveDueDate(), m_dueDate.isValid(), m_allowClearDueDate, stillValid,
      [this](const QDate &p_date) {
        setDueDate(p_date);
        emit dueDateChanged(m_dueDate);
      },
      [this]() { pickDueDate(); });
}

void TodoTaskAddWidget::pickDueDate() {
  if (!m_addDue->isEnabled()) {
    return;
  }
  const auto stillValid = captureContextGuard();
  openTodoDueDatePicker(this, m_today, effectiveDueDate(), stillValid, [this](const QDate &p_date) {
    setDueDate(p_date);
    emit dueDateChanged(m_dueDate);
  });
}

bool TodoTaskAddWidget::canSubmitTasks() const {
  return m_canSubmitProvider
             ? m_canSubmitProvider()
             : (isEnabled() && m_input && m_input->isEnabled() && !m_input->isReadOnly());
}

TodoTaskAddWidget::ContextGuard TodoTaskAddWidget::captureContextGuard() const {
  if (m_contextGuardFactory) {
    return m_contextGuardFactory();
  }
  return []() { return true; };
}

} // namespace vnotex
