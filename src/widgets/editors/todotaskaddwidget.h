#ifndef VNOTEX_TODOTASKADDWIDGET_H
#define VNOTEX_TODOTASKADDWIDGET_H

#include <QClipboard>
#include <QDate>
#include <QPoint>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <functional>
#include <optional>

class QKeyEvent;
class QLineEdit;
class QToolButton;

class QDialog;
class QMenu;
namespace vnotex {
class ServiceLocator;

bool containsLineBreak(const QString &p_text);
QString sanitizeSingleLine(QString p_text);
QStringList splitTaskLines(const QString &p_text);
QClipboard::Mode pasteModeForKey(const QKeyEvent *p_key);
void insertSanitizedSingleLine(QLineEdit *p_line, const QString &p_raw);
void pasteSingleLine(QLineEdit *p_line, QClipboard::Mode p_mode = QClipboard::Clipboard);
struct TodoListOption {
  QString m_label;
  QString m_key;
  bool m_checked = false;
};

QMenu *popupTodoListMenu(QWidget *p_anchor, const QVector<TodoListOption> &p_options,
                         const std::function<bool()> &p_stillValid,
                         const std::function<void(const QString &)> &p_onSelected);
QMenu *popupTodoDueMenu(QWidget *p_anchor, const QDate &p_today, const QDate &p_currentDue,
                        bool p_hasExplicitDue, bool p_allowClear,
                        const std::function<bool()> &p_stillValid,
                        const std::function<void(const QDate &)> &p_onDatePicked,
                        const std::function<void()> &p_onPickCustomDate);
QDialog *openTodoDueDatePicker(QWidget *p_parent, const QDate &p_today, const QDate &p_currentDue,
                               const std::function<bool()> &p_stillValid,
                               const std::function<void(const QDate &)> &p_onDatePicked);

class TodoTaskAddWidget : public QWidget {
  Q_OBJECT
public:
  using ListOption = TodoListOption;

  using ContextGuard = std::function<bool()>;

  explicit TodoTaskAddWidget(ServiceLocator &p_services, QWidget *p_parent = nullptr);

  QLineEdit *input() const;
  QToolButton *selectListButton() const;
  QToolButton *dueDateButton() const;

  QString text() const;
  void clearInput();
  void focusInput(Qt::FocusReason p_reason = Qt::OtherFocusReason);

  void setControlsVisible(bool p_visible);
  void setWritable(bool p_writable);
  void setInputToolTip(const QString &p_toolTip);

  void setSelectedListName(const QString &p_name);
  void setListOptionsProvider(std::function<QVector<ListOption>()> p_provider);

  QDate dueDate() const;
  QDate effectiveDueDate() const;
  void setDueDate(const QDate &p_date);
  void clearDueDate();
  void setDefaultDueDate(const QDate &p_date);
  void setToday(const QDate &p_today);
  void setAllowClearDueDate(bool p_allow);

  void setCanSubmitProvider(std::function<bool()> p_provider);
  void setContextGuardFactory(std::function<ContextGuard()> p_factory);

  bool shouldInterceptMiddlePress() const;
  void paste(QClipboard::Mode p_mode, std::optional<QPoint> p_cursorPos = std::nullopt);

signals:
  void taskSubmitted(const QString &p_title);
  void multipleTasksSubmitted(const QStringList &p_titles);
  void listSelected(const QString &p_listKey);
  void dueDateChanged(const QDate &p_dueDate);

protected:
  bool eventFilter(QObject *p_object, QEvent *p_event) override;

private:
  void refreshIcons();
  void refreshDueButton();
  void showListMenu();
  void showDueMenu();
  void pickDueDate();
  bool canSubmitTasks() const;
  ContextGuard captureContextGuard() const;

  ServiceLocator &m_services;
  QLineEdit *m_input = nullptr;
  QToolButton *m_selectList = nullptr;
  QToolButton *m_addDue = nullptr;

  QDate m_dueDate;
  QDate m_defaultDueDate;
  QDate m_today;
  bool m_allowClearDueDate = true;

  std::function<QVector<ListOption>()> m_listOptionsProvider;
  std::function<bool()> m_canSubmitProvider;
  std::function<ContextGuard()> m_contextGuardFactory;
};

} // namespace vnotex

#endif // VNOTEX_TODOTASKADDWIDGET_H
