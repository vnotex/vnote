#include <QtTest>

#include "../helpers/test_environment.h"

#ifdef Q_OS_WIN
#include <QtCore/qt_windows.h>
#endif

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCalendarWidget>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDateEdit>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontInfo>
#include <QImage>
#include <QInputMethodEvent>
#include <QItemSelectionModel>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMutex>
#include <QMutexLocker>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QProcess>
#include <QProxyStyle>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSemaphore>
#include <QShortcut>
#include <QSplitter>
#include <QStandardPaths>
#include <QStyleHints>
#include <QStyleOption>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextLayout>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTranslator>
#include <QWheelEvent>
#include <QWindow>

#include <controllers/addtodotaskscontroller.h>
#include <controllers/newnotecontroller.h>
#include <controllers/todostickercontroller.h>
#include <controllers/todoviewwindowcontroller.h>
#include <controllers/viewareacontroller.h>
#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/editorconfig.h>
#include <core/hookcontext.h>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/mainconfig.h>
#include <core/markdowneditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/configcoreservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/memorybuffersource.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/notelinkservice.h>
#include <core/services/noteoperationservice.h>
#include <core/services/notificationservice.h>
#include <core/services/searchcoreservice.h>
#include <core/services/searchservice.h>
#include <core/services/snippetcoreservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <core/services/templateservice.h>
#include <core/services/workspacecoreservice.h>
#include <core/sessionconfig.h>
#include <core/tododocument.h>
#include <core/widgetconfig.h>
#include <gui/services/navigationmodeservice.h>
#include <gui/services/themeservice.h>
#include <gui/services/viewwindowfactory.h>
#include <models/todomodels.h>
#include <vtextedit/markdownhighlighter.h>
#include <vtextedit/previewmgr.h>
#include <vtextedit/vtextedit.h>
#include <vxcore/notebook_json_keys.h>
#include <vxcore/vxcore.h>
#include <widgets/attachmentpopup2.h>
#include <widgets/dashboard/calendarsticker.h>
#include <widgets/dashboard/todosticker.h>
#include <widgets/dialogs/addtodotasksdialog.h>
#include <widgets/dialogs/imageinsertdialog.h>
#include <widgets/dialogs/linkinsertdialog.h>
#include <widgets/dialogs/newnotedialog2.h>
#include <widgets/editors/simplemarkdowneditor.h>
#include <widgets/editors/todoeditor.h>
#include <widgets/editors/todotaskaddwidget.h>
#include <widgets/editors/todotaskview.h>
#include <widgets/graphviewwindow.h>
#include <widgets/inlinebanner.h>
#include <widgets/linkpreviewoverlay.h>
#include <widgets/locationinputwithbrowsebutton.h>
#include <widgets/plaintextedit.h>
#include <widgets/textviewwindow2.h>
#include <widgets/todoviewwindow.h>
#include <widgets/viewarea2.h>
#include <widgets/viewsplit2.h>

#include <cmath>
#include <functional>
#include <memory>
#include <stdexcept>
#include <thread>

using namespace vnotex;

namespace tests {
class TodoDesktopSink : public QObject {
  Q_OBJECT
public:
  QList<QUrl> opened;
public slots:
  void open(const QUrl &p_url) { opened.append(p_url); }
};

namespace {
const QByteArray c_source =
    "<!-- todo: {\"version\":1} -->\n\n"
    "<!-- File-scoped author comment -->\n\n"
    "# Default\n<!-- todo-group: {\"id\":\"default\",\"default\":true} -->\n\n"
    "<!-- Default group comment -->\n\n"
    "## Work\n<!-- todo-list: {\"id\":\"work\"} -->\n\n"
    "> Team commitments\n\n"
    "- [ ] Alpha\n  <!-- todo-item: "
    "{\"id\":\"alpha\",\"tags\":[\"work\"],\"private\":\"opaque-metadata-only\"} -->\n\n"
    "  > Existing **note**\n\n"
    "  - [x] First step\n  - [ ] Second step\n\n"
    "<!-- Work-scoped separator between root task lists -->\n\n"
    "+ [ ] Beta\n  <!-- todo-item: {\"id\":\"beta\",\"important\":true} -->\n\n"
    "- [x] Done\n  <!-- todo-item: {\"id\":\"done\"} -->\n\n"
    "## Personal\n<!-- todo-list: {\"id\":\"personal\"} -->\n\n"
    "- [ ] Gamma\n  <!-- todo-item: {\"id\":\"gamma\",\"tags\":[\"home\"]} -->\n";

QByteArray readBytes(const QString &p_path) {
  QFile file(p_path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeBytes(const QString &p_path, const QByteArray &p_bytes) {
  QFile file(p_path);
  return file.open(QIODevice::WriteOnly) && file.write(p_bytes) == p_bytes.size();
}

bool activate(QWidget *p_widget) {
  const QPointer<QWidget> widget(p_widget);
  if (!QTest::qWaitFor([&] { return widget && widget->isVisible(); }))
    return false;
  auto *host = p_widget->window();
  if (!QTest::qWaitForWindowExposed(host))
    return false;
#ifdef Q_OS_WIN
  if (!SetWindowPos(reinterpret_cast<HWND>(host->winId()), HWND_TOPMOST, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE))
    return false;
#endif
  host->raise();
  host->activateWindow();
  QApplication::setActiveWindow(host);
  p_widget->setFocus(Qt::OtherFocusReason);
  return QTest::qWaitFor([=] {
    return host->isActiveWindow() && QGuiApplication::focusWindow() && p_widget->hasFocus();
  });
}

template <typename T> T *control(QObject *p_parent, const char *p_name) {
  return p_parent->findChild<T *>(QString::fromLatin1(p_name));
}

void pressRedoShortcut(QWidget *p_widget) {
#ifdef Q_OS_MACOS
  QTest::keyClick(p_widget, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
#else
  QTest::keyClick(p_widget, Qt::Key_Y, Qt::ControlModifier);
#endif
}

void movePointer(QWidget *p_widget, const QPoint &p_position) {
  const auto global = p_widget->mapToGlobal(p_position);
  // Use one QPA stream; native cursor moves can arrive after newer synthetic events.
  auto *window = p_widget->window();
  QTest::mouseMove(window->windowHandle(), window->mapFromGlobal(global));
}

bool chooseCombo(QComboBox *p_combo, int p_row) {
  if (!p_combo || p_row < 0 || p_row >= p_combo->count() || !activate(p_combo))
    return false;
  p_combo->showPopup();
  const auto index = p_combo->model()->index(p_row, 0);
  p_combo->view()->scrollTo(index);
  QTest::mouseClick(p_combo->view()->viewport(), Qt::LeftButton, Qt::NoModifier,
                    p_combo->view()->visualRect(index).center());
  return p_combo->currentIndex() == p_row;
}

bool typeText(QLineEdit *p_edit, const QString &p_text, bool p_replace = true) {
  if (!p_edit || !activate(p_edit))
    return false;
  if (p_replace)
    p_edit->selectAll();
  QTest::keyClicks(p_edit, p_text);
  return p_edit->text() == p_text && p_edit->hasFocus();
}

void replaceDocument(SimpleMarkdownEditor *p_editor, const QString &p_text) {
  QTextCursor cursor(p_editor->document());
  cursor.beginEditBlock();
  cursor.select(QTextCursor::Document);
  cursor.insertText(p_text);
  cursor.endEditBlock();
  p_editor->getTextEdit()->setTextCursor(cursor);
}

QStringList taskTitles(TodoViewWindow *p_window) {
  QStringList titles;
  auto *model = p_window->getController()->getTaskModel();
  for (int row = 0; row < model->rowCount(); ++row) {
    const auto index = model->index(row);
    if (!index.data(TodoTaskModel::SectionRole).toBool())
      titles.append(index.data(TodoTaskModel::TitleRole).toString());
  }
  return titles;
}

bool openTask(TodoViewWindow *p_window, const QString &p_key) {
  auto *view = control<QListView>(p_window, "todoTasks");
  auto *model = p_window->getController()->getTaskModel();
  const auto index = model->index(model->rowForKey(p_key));
  if (!view || !index.isValid() || !activate(view))
    return false;
  view->setCurrentIndex(index);
  view->scrollTo(index);
  QTest::keyClick(view, Qt::Key_Return);
  return QTest::qWaitFor([=] {
    auto *details = control<QWidget>(p_window, "todoDetails");
    return details && details->isVisible() &&
           p_window->getController()->getSelectedItemKey() == p_key;
  });
}

QVector<NavigationTarget> navigationTargets(TodoViewWindow *p_window) {
  QVector<NavigationTarget> targets;
  p_window->fetchNavigationTargets(
      [&](QVector<NavigationTarget> p_targets) { targets = std::move(p_targets); });
  return targets;
}

NavigationTarget rowTarget(TodoViewWindow *p_window, QListView *p_view, int p_row) {
  const auto rect =
      p_view->visualRect(p_view->model()->index(p_row, 0)).intersected(p_view->viewport()->rect());
  for (auto &target : navigationTargets(p_window)) {
    if (target.m_widget == p_view->viewport() && target.m_rect == rect) {
      return target;
    }
  }
  return {};
}

bool activateTodoHint(QWidget *p_surface, const QRect &p_rect) {
  // Pane switches post layout requests; collect hints only after the native geometry settles.
  QCoreApplication::processEvents();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
  auto *focus = QApplication::focusWidget();
  if (!focus) {
    return false;
  }
  QTest::keyClick(focus, Qt::Key_G, Qt::ControlModifier);
  QTest::keyClick(focus, Qt::Key_W);
  QString keys;
  for (auto *label : p_surface->findChildren<QLabel *>(QString(), Qt::FindDirectChildrenOnly)) {
    if (label->isVisible() && label->testAttribute(Qt::WA_TransparentForMouseEvents) &&
        label->text().size() == 2 && p_rect.contains(label->pos())) {
      keys = label->text();
      break;
    }
  }
  if (keys.isEmpty()) {
    QTest::keyClick(focus, Qt::Key_Escape);
    return false;
  }
  QTest::keyClicks(focus, keys);
  return true;
}

double colorLuminance(const QColor &p_color) {
  const auto linear = [](double p_value) {
    return p_value <= 0.04045 ? p_value / 12.92 : std::pow((p_value + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * linear(p_color.redF()) + 0.7152 * linear(p_color.greenF()) +
         0.0722 * linear(p_color.blueF());
}

double colorContrast(const QColor &p_first, const QColor &p_second) {
  const auto first = colorLuminance(p_first);
  const auto second = colorLuminance(p_second);
  return (qMax(first, second) + 0.05) / (qMin(first, second) + 0.05);
}

struct SelectedTitleSample {
  QColor foreground;
  QColor background;
  double contrast = 1;

  QString description() const {
    return QStringLiteral("Selected title foreground=%1 background=%2 contrast=%3")
        .arg(foreground.name(), background.name())
        .arg(contrast);
  }
};

SelectedTitleSample selectedTitleSample(QListView *p_view, const QModelIndex &p_index) {
  SelectedTitleSample sample;
  const auto image = p_view->viewport()->grab().toImage();
  const auto row = p_view->visualRect(p_index);
  if (image.isNull() || !row.isValid())
    return sample;
  const qreal scale = image.devicePixelRatio();
  sample.background =
      image.pixelColor(qRound((row.right() - 2) * scale), qRound(row.center().y() * scale));
  const auto background = colorLuminance(sample.background);
  const QRect title(qRound((row.left() + 40) * scale), qRound((row.top() + 4) * scale),
                    qRound(qMax(1, row.width() - 96) * scale),
                    qRound(qMin(row.height() / 2 - 4, p_view->fontMetrics().height() + 4) * scale));
  const auto pixels = title.intersected(image.rect());
  for (int y = pixels.top(); y <= pixels.bottom(); ++y) {
    for (int x = pixels.left(); x <= pixels.right(); ++x) {
      const auto color = image.pixelColor(x, y);
      const auto value = colorLuminance(color);
      const auto contrast = (qMax(value, background) + 0.05) / (qMin(value, background) + 0.05);
      if (contrast > sample.contrast) {
        sample.contrast = contrast;
        sample.foreground = color;
      }
    }
  }
  return sample;
}

enum class TaskControl { Check, Star, MyDay };

QPoint taskControlPoint(QListView *p_view, const QModelIndex &p_index,
                        TaskControl p_control = TaskControl::Check) {
  const auto row = p_view->visualRect(p_index);
  const int side = qMax(20, p_view->fontMetrics().height());
  const int star = row.right() - 16 - side / 2;
  return QPoint(p_control == TaskControl::Check   ? row.left() + 16 + side / 2
                : p_control == TaskControl::MyDay ? star - side - 12
                                                  : star,
                row.center().y());
}

class SingleClickTaskStyle final : public QProxyStyle {
public:
  SingleClickTaskStyle() : QProxyStyle(QStringLiteral("Fusion")) {}
  int styleHint(StyleHint p_hint, const QStyleOption *p_option = nullptr,
                const QWidget *p_widget = nullptr,
                QStyleHintReturn *p_return = nullptr) const override {
    return p_hint == QStyle::SH_ItemView_ActivateItemOnSingleClick
               ? 1
               : QProxyStyle::styleHint(p_hint, p_option, p_widget, p_return);
  }
};

class SaveGateBarrier {
public:
  SaveGateBarrier(NotebookIoGate &p_gate, const QString &p_notebookId)
      : m_thread([this, &p_gate, p_notebookId]() {
          NotebookIoGate::ScopedLock lock(p_gate, p_notebookId);
          m_started.release();
          m_release.acquire();
        }) {
    m_started.acquire();
  }
  ~SaveGateBarrier() { release(); }
  void release() {
    if (m_thread.joinable()) {
      m_release.release();
      m_thread.join();
    }
  }

private:
  QSemaphore m_started;
  QSemaphore m_release;
  std::thread m_thread;
};

// Real dialogs run nested event loops. An unanswered modal fails, then closes,
// rather than hanging the native test process indefinitely.
class DialogAnswers {
public:
  explicit DialogAnswers(QList<QMessageBox::StandardButton> p_answers,
                         std::function<void(QMessageBox *)> p_inspect = {})
      : m_answers(std::move(p_answers)), m_inspect(std::move(p_inspect)) {
    m_elapsed.start();
    m_timer.setInterval(10);
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] {
      for (auto *widget : QApplication::topLevelWidgets()) {
        auto *box = qobject_cast<QMessageBox *>(widget);
        if (!box || !box->isVisible() || m_answered.contains(box))
          continue;
        if (m_count < m_answers.size()) {
          if (auto *button = box->button(m_answers[m_count])) {
            m_answered.append(box);
            ++m_count;
            if (m_inspect)
              m_inspect(box);
            button->click();
            return;
          }
        }
      }
      if (m_elapsed.elapsed() < 5000)
        return;
      m_timedOut = true;
      QTest::qFail("Unanswered native confirmation dialog", __FILE__, __LINE__);
      for (auto *widget : QApplication::topLevelWidgets()) {
        if (auto *dialog = qobject_cast<QDialog *>(widget); dialog && dialog->isVisible())
          dialog->reject();
      }
      m_timer.stop();
    });
    m_timer.start();
  }
  bool accepted() {
    m_timer.stop();
    return !m_timedOut && m_count == m_answers.size();
  }

private:
  QList<QMessageBox::StandardButton> m_answers;
  std::function<void(QMessageBox *)> m_inspect;
  QList<QPointer<QMessageBox>> m_answered;
  QElapsedTimer m_elapsed;
  QTimer m_timer;
  int m_count = 0;
  bool m_timedOut = false;
};

bool answerDialog(const char *p_name, const std::function<bool(QDialog *)> &p_fill,
                  const std::function<void()> &p_open) {
  bool answered = false;
  QElapsedTimer elapsed;
  elapsed.start();
  QTimer timer;
  timer.setInterval(10);
  QObject::connect(&timer, &QTimer::timeout, &timer, [&] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (dialog && dialog->objectName() == QLatin1String(p_name)) {
      timer.stop();
      answered = p_fill(dialog);
      if (!answered || dialog->isVisible()) {
        answered = false;
        dialog->reject();
      }
    } else if (elapsed.elapsed() > 5000) {
      if (dialog)
        dialog->reject();
      timer.stop();
    }
  });
  timer.start();
  p_open();
  return answered;
}

bool pickListIcon(QDialog *p_dialog, const QString &p_query, bool p_mouse = false) {
  auto *input = control<QLineEdit>(p_dialog, "todoListIconSearch");
  auto *choices = control<QListView>(p_dialog, "emojiChoices");
  if (!input || !choices || !typeText(input, p_query) || !choices->currentIndex().isValid())
    return false;
  if (p_mouse) {
    QTest::mouseClick(choices->viewport(), Qt::LeftButton, Qt::NoModifier,
                      choices->visualRect(choices->currentIndex()).center());
  } else {
    QTest::keyClick(input, Qt::Key_Return);
  }
  return p_dialog->result() == QDialog::Accepted;
}

bool answerNewList(const QString &p_title, const std::function<void()> &p_open) {
  return answerDialog(
      "todoNewListDialog",
      [&](QDialog *p_dialog) {
        auto *name = control<QLineEdit>(p_dialog, "todoNewListName");
        auto *group = control<QComboBox>(p_dialog, "todoNewListGroup");
        auto *accept = control<QPushButton>(p_dialog, "todoNewListAccept");
        if (!name || !group || !accept || !group->currentData().toString().isEmpty() ||
            group->itemText(0) != QLatin1String("No group") ||
            !group->itemData(0).toString().isEmpty())
          return false;
        name->setText(p_title);
        accept->click();
        return true;
      },
      p_open);
}

bool chooseOpenMenu(const char *p_actionName) {
  if (!QTest::qWaitFor([] { return qobject_cast<QMenu *>(QApplication::activePopupWidget()); }))
    return false;
  auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  for (auto *action : menu->actions()) {
    if (action->objectName() == QLatin1String(p_actionName) && action->isEnabled()) {
      QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier,
                        menu->actionGeometry(action).center());
      return true;
    }
  }
  menu->close();
  return false;
}

bool chooseButtonMenu(QAbstractButton *p_button, const char *p_actionName) {
  if (!p_button || !p_button->isEnabled() || !activate(p_button))
    return false;
  QTest::mouseClick(p_button, Qt::LeftButton);
  return chooseOpenMenu(p_actionName);
}

QMenu *openQuickAddListMenu(TodoViewWindow *p_window) {
  auto *button = control<QToolButton>(p_window, "todoSelectList");
  if (!button || !button->isEnabled() || !activate(button))
    return nullptr;
  QTest::mouseClick(button, Qt::LeftButton);
  if (!QTest::qWaitFor([] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        return menu && menu->objectName() == QLatin1String("todoSelectListMenu");
      }))
    return nullptr;
  return qobject_cast<QMenu *>(QApplication::activePopupWidget());
}

QAction *quickAddListAction(QMenu *p_menu, const QString &p_key) {
  if (p_menu) {
    for (auto *action : p_menu->actions()) {
      if (!action->isSeparator() && action->data().toString() == p_key)
        return action;
    }
  }
  return nullptr;
}

bool chooseQuickAddList(TodoViewWindow *p_window, const QString &p_key) {
  auto *menu = openQuickAddListMenu(p_window);
  auto *action = quickAddListAction(menu, p_key);
  if (!action || !action->isEnabled()) {
    if (menu)
      menu->close();
    return false;
  }
  QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
  return true;
}

QDialog *openQuickAddDatePicker(TodoViewWindow *p_window) {
  if (!chooseButtonMenu(control<QToolButton>(p_window, "todoAddDueDate"),
                        "todoPickAddDueDateAction"))
    return nullptr;
  if (!QTest::qWaitFor([] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        return dialog && dialog->objectName() == QLatin1String("todoAddDueDateDialog");
      }))
    return nullptr;
  return qobject_cast<QDialog *>(QApplication::activeModalWidget());
}

QMenu *openTaskMenu(TodoViewWindow *p_window, const QString &p_key) {
  auto *tasks = control<QListView>(p_window, "todoTasks");
  if (!tasks || !activate(tasks))
    return nullptr;
  QPoint point;
  {
    auto *model = p_window->getController()->getTaskModel();
    const auto index = model->index(model->rowForKey(p_key));
    if (!index.isValid())
      return nullptr;
    tasks->scrollTo(index);
    point = tasks->visualRect(index).center();
  }
  QContextMenuEvent event(QContextMenuEvent::Mouse, point, tasks->viewport()->mapToGlobal(point));
  QCoreApplication::sendEvent(tasks->viewport(), &event);
  if (!QTest::qWaitFor([] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        return menu && menu->objectName() == QLatin1String("todoTaskMenu");
      }))
    return nullptr;
  return qobject_cast<QMenu *>(QApplication::activePopupWidget());
}

bool chooseTaskMenu(TodoViewWindow *p_window, const QString &p_key, const char *p_actionName) {
  return openTaskMenu(p_window, p_key) && chooseOpenMenu(p_actionName);
}

bool chooseOpenTaskDestination(const QString &p_key) {
  auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  auto *move = menu ? control<QAction>(menu, "todoMoveTaskAction") : nullptr;
  if (!move || !move->isEnabled() || !move->menu())
    return false;
  auto *submenu = move->menu();
  menu->setActiveAction(move);
  QTest::keyClick(menu, menu->layoutDirection() == Qt::RightToLeft ? Qt::Key_Left : Qt::Key_Right);
  if (!QTest::qWaitFor([=] { return submenu->isVisible(); }))
    return false;
  for (auto *action : submenu->actions()) {
    if (action->data().toString() == p_key && action->isEnabled()) {
      QTest::mouseClick(submenu, Qt::LeftButton, Qt::NoModifier,
                        submenu->actionGeometry(action).center());
      return true;
    }
  }
  menu->close();
  return false;
}

bool chooseOpenSort(const char *p_actionName) {
  auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  auto *sort = menu ? control<QAction>(menu, "todoSortByAction") : nullptr;
  if (!sort || !sort->isEnabled() || !sort->menu())
    return false;
  auto *submenu = sort->menu();
  menu->setActiveAction(sort);
  QTest::keyClick(menu, menu->layoutDirection() == Qt::RightToLeft ? Qt::Key_Left : Qt::Key_Right);
  if (!QTest::qWaitFor([=] { return submenu->isVisible(); }))
    return false;
  auto *action = control<QAction>(submenu, p_actionName);
  if (!action || !action->isEnabled()) {
    menu->close();
    return false;
  }
  QTest::mouseClick(submenu, Qt::LeftButton, Qt::NoModifier,
                    submenu->actionGeometry(action).center());
  return true;
}

bool chooseSortMenu(TodoViewWindow *p_window, const char *p_actionName) {
  auto *button = control<QPushButton>(p_window, "todoListMore");
  if (!button || !button->isEnabled() || !activate(button))
    return false;
  QTest::mouseClick(button, Qt::LeftButton);
  return chooseOpenSort(p_actionName);
}

bool showLists(TodoViewWindow *p_window) {
  auto *lists = control<QListView>(p_window, "todoLists");
  auto *button = control<QPushButton>(p_window, "todoListsButton");
  if (!lists || !button)
    return false;
  if (!QTest::qWaitFor([=] { return lists->isVisible() || button->isVisible(); }))
    return false;
  if (!lists->isVisible()) {
    if (!activate(button))
      return false;
    QTest::mouseClick(button, Qt::LeftButton);
  }
  return QTest::qWaitFor([=] { return lists->isVisible(); });
}

bool dropOnSidebar(QListView *p_lists, const QMimeData *p_mime, const QPoint &p_position) {
  QDragEnterEvent enter(p_position, Qt::MoveAction, p_mime, Qt::LeftButton, Qt::NoModifier);
  QCoreApplication::sendEvent(p_lists->viewport(), &enter);
  if (!enter.isAccepted())
    return false;
  QDragMoveEvent move(p_position, Qt::MoveAction, p_mime, Qt::LeftButton, Qt::NoModifier);
  QCoreApplication::sendEvent(p_lists->viewport(), &move);
  if (!move.isAccepted()) {
    QDragLeaveEvent leave;
    QCoreApplication::sendEvent(p_lists->viewport(), &leave);
    return false;
  }
  QDropEvent drop(QPointF(p_position), Qt::MoveAction, p_mime, Qt::LeftButton, Qt::NoModifier);
  QCoreApplication::sendEvent(p_lists->viewport(), &drop);
  return drop.isAccepted();
}

bool dropOnSidebar(QListView *p_lists, const QModelIndex &p_from, const QPoint &p_position) {
  std::unique_ptr<QMimeData> mime(p_lists->model()->mimeData({p_from}));
  return mime && dropOnSidebar(p_lists, mime.get(), p_position);
}

bool openGroupMenu(TodoViewWindow *p_window) {
  if (!showLists(p_window))
    return false;
  auto *lists = control<QListView>(p_window, "todoLists");
  const auto key = p_window->getTodoEditor()->selectedGroupKey();
  const auto index = p_window->getController()->getListModel()->index(
      p_window->getController()->getListModel()->rowForGroup(key));
  if (!index.isValid() || !activate(lists))
    return false;
  lists->scrollTo(index);
  const auto point = lists->visualRect(index).center();
  QContextMenuEvent event(QContextMenuEvent::Mouse, point, lists->viewport()->mapToGlobal(point));
  QCoreApplication::sendEvent(lists->viewport(), &event);
  return QTest::qWaitFor([] { return qobject_cast<QMenu *>(QApplication::activePopupWidget()); });
}

bool chooseGroupMenu(TodoViewWindow *p_window, const char *p_actionName) {
  return openGroupMenu(p_window) && chooseOpenMenu(p_actionName);
}

bool toggleGroupInSidebar(TodoViewWindow *p_window) {
  auto *editor = p_window->getTodoEditor();
  editor->focusGroup(editor->selectedGroupKey());
  auto *lists = control<QListView>(p_window, "todoLists");
  if (!lists || !activate(lists))
    return false;
  QTest::keyClick(lists, Qt::Key_Space);
  return true;
}

bool chooseOpenGroupDestination(const QString &p_key) {
  auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  if (!menu)
    return false;
  auto *move = control<QAction>(menu, "todoMoveListGroupAction");
  if (!move || !move->isEnabled() || !move->menu())
    return false;
  auto *submenu = move->menu();
  menu->setActiveAction(move);
  QTest::keyClick(menu, Qt::Key_Right);
  if (!QTest::qWaitFor([=] { return submenu->isVisible(); }))
    return false;
  for (auto *action : submenu->actions()) {
    if (action->data().toString() == p_key && action->isEnabled()) {
      QTest::mouseClick(submenu, Qt::LeftButton, Qt::NoModifier,
                        submenu->actionGeometry(action).center());
      return true;
    }
  }
  return false;
}

bool chooseMenu(QWidget *p_widget, const QPoint &p_point, const QString &p_label) {
  bool chosen = false;
  QElapsedTimer elapsed;
  elapsed.start();
  QTimer timer;
  timer.setInterval(10);
  auto triggerMenu = [&](QMenu *p_menu) -> bool {
    for (auto *action : p_menu->actions()) {
      const QString text = action->text().section(QLatin1Char('\t'), 0, 0).remove(QLatin1Char('&'));
      if (text == p_label && action->isEnabled()) {
        chosen = true;
        timer.stop();
        QTest::mouseClick(p_menu, Qt::LeftButton, Qt::NoModifier,
                          p_menu->actionGeometry(action).center());
        return true;
      }
    }
    return false;
  };
  QObject::connect(&timer, &QTimer::timeout, &timer, [&] {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (menu) {
      if (triggerMenu(menu)) {
        return;
      }
      if (elapsed.elapsed() > 5000)
        menu->close();
    }
    if (elapsed.elapsed() > 5000)
      timer.stop();
  });
  timer.start();
  QContextMenuEvent event(QContextMenuEvent::Mouse, p_point, p_widget->mapToGlobal(p_point));
  QCoreApplication::sendEvent(p_widget, &event);
  // TodoEditor's menus use popup(), whereas standard text menus may exec().
  // When sendEvent returned with a popup menu open, click on the main stack
  // instead of nesting modal dialogs inside QTimer::timeout.
  if (!chosen) {
    if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
      if (triggerMenu(menu)) {
        return true;
      }
    }
  }
  return QTest::qWaitFor([&] { return chosen || !timer.isActive(); }, 6000) && chosen;
}

struct Store {
  QMutex mutex;
  QByteArray bytes = c_source;
  VxCoreError saveError = VXCORE_OK;
  VxCoreError loadError = VXCORE_OK;
  int saves = 0;

  QByteArray snapshot() {
    QMutexLocker lock(&mutex);
    return bytes;
  }
};

MemoryBufferSource memorySource(const QString &p_name, const QByteArray &p_source = c_source) {
  MemoryBufferSource source;
  source.address =
      QStringLiteral("vx://memory/todo-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
  source.displayName = p_name;
  source.editorType = QStringLiteral("todo");
  source.content = p_source;
  return source;
}

MemoryBufferSource storedSource(const std::shared_ptr<Store> &p_store) {
  auto source = memorySource(QStringLiteral("Callback planner"));
  source.load = [p_store](QByteArray &p_bytes) {
    QMutexLocker lock(&p_store->mutex);
    p_bytes = p_store->bytes;
    return p_store->loadError;
  };
  source.save = [p_store](QByteArrayView p_bytes) {
    QMutexLocker lock(&p_store->mutex);
    ++p_store->saves;
    if (p_store->saveError == VXCORE_OK)
      p_store->bytes = QByteArray(p_bytes.data(), p_bytes.size());
    return p_store->saveError;
  };
  return source;
}
} // namespace

class TestTodoViewWindow : public QObject {
  Q_OBJECT
private slots:
  void initTestCase();
  void cleanupTestCase();
  void init();
  void cleanup();
  void factoryAndDefaultMode_data();
  void factoryAndDefaultMode();
  void replacementAndActivationModes_data();
  void replacementAndActivationModes();
  void externalDispatchPrecedence_data();
  void externalDispatchPrecedence();
  void newNoteDialogCreatesTodo();
  void emptyAndAllTasksQuickAdd();
  void defaultTasksAcrossLanguages_data();
  void defaultTasksAcrossLanguages();
  void dedicatedTasksSidebar();
  void userNamedTasksDoesNotBecomeDefault();
  void smartQuickAdd_data();
  void smartQuickAdd();
  void quickAddDestination_data();
  void quickAddDestination();
  void quickAddDateMenuAndPicker();
  void quickAddPopupsRejectStaleOwner_data();
  void quickAddPopupsRejectStaleOwner();
  void myDayQuickAddBeforeTimer();
  void plannedQuickAddBeforeTimer();
  void myDayActionsBeforeTimer_data();
  void myDayActionsBeforeTimer();
  void nativeTypingSharesSourceUndo();
  void completionCheckmarkContrast();
  void selectedTaskTitleContrast();
  void immediateNotesDatesAndSteps();
  void inlineStepTypingAndActions();
  void dueDateMenuAndPicker();
  void detailsGesturesRejectStaleOwner();
  void filteringSortingAndDayRollover();
  void globalSortOrderPersists();
  void completedToggleKeepsNativeSelection_data();
  void completedToggleKeepsNativeSelection();
  void nativeMoveReorderAndDeletion();
  void taskMenuTogglesAndDueDates();
  void taskMenuMoveOwnershipAndAdmission();
  void taskMenuGoToList_data();
  void taskMenuGoToList();
  void taskMenuNavigationRejectsStaleOwner_data();
  void taskMenuNavigationRejectsStaleOwner();
  void taskMenuGesturesRejectStaleOwner();
  void taskMenuDuplicate();
  void taskMenuCopyTitle();
  void taskMenuAndListShortcuts();
  void taskShortcutsStayScoped();
  void nativeListActions();
  void listNameCommitBoundaries();
  void listNameDraftHistory_data();
  void listNameDraftHistory();
  void emptyListNameCancels_data();
  void emptyListNameCancels();
  void descriptionDialogRejectsStaleOwner_data();
  void descriptionDialogRejectsStaleOwner();
  void listIconsPersistAndUndo();
  void listIconPickerRejectsStaleOwner_data();
  void listIconPickerRejectsStaleOwner();
  void sidebarDropEvents_data();
  void sidebarDropEvents();
  void sidebarGroupDropEvents_data();
  void sidebarGroupDropEvents();
  void sidebarMenusAndDuplication_data();
  void sidebarMenusAndDuplication();
  void nativeGroupsWideAndNarrow_data();
  void nativeGroupsWideAndNarrow();
  void rootListsWideAndNarrow_data();
  void rootListsWideAndNarrow();
  void keyboardGroupsSkipDefault_data();
  void keyboardGroupsSkipDefault();
  void keyboardListsSkipDefault_data();
  void keyboardListsSkipDefault();
  void implicitDefaultAndGroupRecreation();
  void groupDialogsRejectForeignReload();
  void deletionConfirmationRejectsForeignReload();
  void invalidSourceRecovery_data();
  void invalidSourceRecovery();
  void repeatedSaveAutosaveAndReopen_data();
  void repeatedSaveAutosaveAndReopen();
  void autosaveIgnoresGlobalPolicy_data();
  void autosaveIgnoresGlobalPolicy();
  void saveAndReloadFailuresRetainDraft();
  void dirtyReplacement_data();
  void dirtyReplacement();
  void readOnlyNavigation_data();
  void readOnlyNavigation();
  void navigationModeListsAndTasks_data();
  void navigationModeListsAndTasks();
  void navigationModeRejectsStaleTargets_data();
  void navigationModeRejectsStaleTargets();
  void navigationModeVisibleRows();
  void navigationModeTitleCommitRetiresTarget();
  void sharedBufferRejectsStaleGestures();
  void foreignReloadAndSameTypeReplacement();
  void noteFontTracksDetailsLabel();
  void nativeLayoutsKeyboardAndTheme();
  void bottomControlBarsStayAligned();
  void zoomGesturesAreIgnored();
  void paneWidthsSurviveLayoutChanges();
  void taskClickTogglesDetails_data();
  void taskClickTogglesDetails();
  void groupSourceNavigation_data();
  void groupSourceNavigation();
  void sourcePositionNavigation_data();
  void sourcePositionNavigation();
  void tasksOnlyNavigation_data();
  void tasksOnlyNavigation();
  void tasksOnlyFindAndReplace();
  void unavailableSourceIsNotEmpty();
  void draftDueSurvivesProjections();
  void storedMyDayRemainsVisible();
  void ownPendingSaveKeepsNewerEdits();
  void manualSaveJoinsPriorAutosave_data();
  void manualSaveJoinsPriorAutosave();
  void activeStaleSnapshotCannotAuthorizeHistory();
  void foreignPendingSplitWaitsForPublication();
  void foreignMemoryPublicationRetiresHistory_data();
  void foreignMemoryPublicationRetiresHistory();
  void ownMemoryCompletionKeepsNewerEdits();
  void archiveCompletedTasks_data();
  void archiveCompletedTasks();
  void archiveAssets_data();
  void archiveAssets();
  void archiveCancellationAndStaleConfirmation_data();
  void archiveCancellationAndStaleConfirmation();
  void archiveAdmissionAndFailures_data();
  void archiveAdmissionAndFailures();
  void archiveOwnerRetirement_data();
  void archiveOwnerRetirement();
  void archiveSkipsDanglingDestination_data();
  void archiveSkipsDanglingDestination();
  void archiveNameExhaustion();
  void stickerNotebookResolution_data();
  void stickerNotebookResolution();
  void stickerBackingFilePersistsAndShares();
  void stickerDefaultLocationNotification();
  void stickerInteractionAndSharedDraft();
  void stickerExistingFilesRemainUntouched_data();
  void stickerExistingFilesRemainUntouched();
  void stickerCreatesMissingBackingFile_data();
  void stickerCreatesMissingBackingFile();
  void stickerRecreatesMissingBodyFromLiveDraft();
  void stickerCompletionKeepsLegacyListSelection_data();
  void stickerCompletionKeepsLegacyListSelection();
  void stickerSmartViews_data();
  void stickerSmartViews();
  void stickerQuickAdd_data();
  void stickerQuickAdd();
  void stickerQuickAddRetainsRejectedDrafts();
  void stickerQuickAddPendingState_data();
  void stickerQuickAddPendingState();
  void stickerQuickAddReadOnlyAndInvalid_data();
  void stickerQuickAddReadOnlyAndInvalid();
  void calendarSelectsStickerDueDate();
  void stickerTaskActivation_data();
  void stickerTaskActivation();
  void stickerSharedTaskControls_data();
  void stickerSharedTaskControls();
  void stickerMyDayCapturesDisplayedDate();
  void stickerSharedControlRejectsReset_data();
  void stickerSharedControlRejectsReset();
  void pasteReplacesNewlinesWithSpaces_data();
  void pasteReplacesNewlinesWithSpaces();
  void pasteMultipleLinesAddsMultipleTasks_data();
  void pasteMultipleLinesAddsMultipleTasks();
  void taskAddWidgetStandaloneReuse();
  void addTodoTasksControllerBackendAndSubmit();
  void addTodoTasksDialogFromSelection();
  void addAsTodoContextMenuAction();
  void pasteNewlineUndoAndSelectionBoundaries();
  void pasteNewlinesInDialogsAndSticker();
  void reportViewAndMoreMenuCopyExport();
  void noteImagesUseTodoAssetsAndSourceHistory();
  void attachmentScanResolvesEachTaskNote();
  void noteImageCleanup_data();
  void noteImageCleanup();
  void noteImagesSharedAcrossSplits();
  void noteImageCleanupSkipsPendingSave();
  void noteLinkInsertContextAttachmentsAndGuards();
  void noteLinkActivationUsesPreviewForCtrlClickAndTabForContextMenu();
  void toolbarExposesOnlyAttachmentsAndGraph();
  void deferredAnchorRevealsAfterPublicationAndCancelsOnReplacement();
  void lazyNoteEditorDefersConstructionPreservesTabOrderAndContextOnReplacement();
  void taskTitleWordWrapsAndRelayoutsOnResize();

private:
  Buffer2 openNote(const QString &p_name, const QByteArray &p_source = c_source,
                   const FileOpenSettings &p_settings = {});
  TodoViewWindow *current() const;
  void createArea();
  void focusTasks(TodoViewWindow *p_window);
  bool selectView(TodoViewWindow *p_window, TodoViewKind p_kind, const QString &p_listKey = {});
  bool quickAdd(TodoViewWindow *p_window, const QString &p_title);
  QString absolute(const QString &p_name) const;

  VxCoreContextHandle m_context = nullptr;
  std::unique_ptr<QTemporaryDir> m_directory;
  std::unique_ptr<QTemporaryDir> m_resourceDirectory;
  QList<QPair<QByteArray, QByteArray>> m_environment;
  QStringList m_searchPaths;
  QStringList m_libraryPaths;
  QPalette m_palette;
  QString m_styleSheet;
  Qt::ColorScheme m_colorScheme = Qt::ColorScheme::Unknown;
  std::unique_ptr<QMimeData> m_clipboard;
  std::unique_ptr<ServiceLocator> m_services;
  std::unique_ptr<ConfigCoreService> m_configCore;
  std::unique_ptr<ConfigMgr2> m_config;
  std::unique_ptr<HookManager> m_hooks;
  std::unique_ptr<NotebookIoGate> m_gate;
  std::unique_ptr<SyncWorkQueueManager> m_queues;
  std::unique_ptr<NotebookCoreService> m_notebooks;
  std::unique_ptr<BufferService> m_buffers;
  std::unique_ptr<NoteLinkService> m_links;
  std::unique_ptr<WorkspaceCoreService> m_workspaces;
  std::unique_ptr<FileTypeCoreService> m_fileTypes;
  std::unique_ptr<SnippetCoreService> m_snippets;
  std::unique_ptr<TemplateService> m_templates;
  std::unique_ptr<ThemeService> m_theme;
  std::unique_ptr<ViewWindowFactory> m_factory;
  std::unique_ptr<ViewArea2> m_area;
  QString m_notebook;
};

void TestTodoViewWindow::initTestCase() {
  QStandardPaths::setTestModeEnabled(true);
  vxcore_set_test_mode(1);
#ifdef Q_OS_WIN
  QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));
#endif
  m_resourceDirectory = std::make_unique<QTemporaryDir>();
  QVERIFY(m_resourceDirectory->isValid());
  QList<QPair<QByteArray, QByteArray>> savedEnv;
  const auto restoreEnv = qScopeGuard([&] {
    for (const auto &entry : savedEnv) {
      if (entry.second.isNull())
        qunsetenv(entry.first.constData());
      else
        qputenv(entry.first.constData(), entry.second);
    }
  });
  for (const char *name : {"TMP", "TEMP", "TMPDIR"}) {
    savedEnv.append({QByteArray(name), qgetenv(name)});
    QVERIFY(qputenv(name, QFile::encodeName(m_resourceDirectory->path())));
  }
  VxCoreContextHandle resourceContext = nullptr;
  QCOMPARE(vxcore_context_create(nullptr, &resourceContext), VXCORE_OK);
  const auto destroy = qScopeGuard([&] { vxcore_context_destroy(resourceContext); });
  ConfigCoreService configCore(resourceContext);
  ConfigMgr2 config(&configCore);
  config.init();
  const QString rcc = QStringLiteral(VNOTE_TEST_EXTRA_RCC);
  QVERIFY2(QFileInfo::exists(rcc), qPrintable(rcc));
  const QStringList savedSearchPaths = QDir::searchPaths(QStringLiteral("app"));
  const auto restoreSearchPaths =
      qScopeGuard([&] { QDir::setSearchPaths(QStringLiteral("app"), savedSearchPaths); });
  QDir::setSearchPaths(QStringLiteral("app"), {QFileInfo(rcc).absolutePath()});
  config.initAfterQtAppStarted();
  QVERIFY(config.extraDataCopyFailures().isEmpty());
}

void TestTodoViewWindow::cleanupTestCase() { m_resourceDirectory.reset(); }

void TestTodoViewWindow::init() {
  m_directory = std::make_unique<QTemporaryDir>();
  QVERIFY(m_directory->isValid());
  for (const char *name : {"TMP", "TEMP", "TMPDIR"}) {
    m_environment.append({QByteArray(name), qgetenv(name)});
    QVERIFY(qputenv(name, QFile::encodeName(m_directory->path())));
  }
  m_searchPaths = QDir::searchPaths(QStringLiteral("app"));
  m_libraryPaths = QCoreApplication::libraryPaths();
  m_palette = qApp->palette();
  m_styleSheet = qApp->styleSheet();
  m_colorScheme = QGuiApplication::styleHints()->colorScheme();
  m_clipboard = std::make_unique<QMimeData>();
  if (const auto *mime = QApplication::clipboard()->mimeData()) {
    for (const auto &format : mime->formats())
      m_clipboard->setData(format, mime->data(format));
  }
  vxcore_set_test_mode(1);
  QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);
  m_configCore = std::make_unique<ConfigCoreService>(m_context);
  m_config = std::make_unique<ConfigMgr2>(m_configCore.get());
  m_config->init();
  TestEnvironment{}.apply(*m_config);
  const QString rcc = QStringLiteral(VNOTE_TEST_EXTRA_RCC);
  QVERIFY2(QFileInfo::exists(rcc), qPrintable(rcc));
  QDir::setSearchPaths(QStringLiteral("app"), {QFileInfo(rcc).absolutePath()});
  // Extra resources are installed once in initTestCase(); ThemeService reads VNOTE_SRC_DIR.
  m_hooks = std::make_unique<HookManager>();
  m_gate = std::make_unique<NotebookIoGate>();
  m_queues = std::make_unique<SyncWorkQueueManager>();
  m_notebooks = std::make_unique<NotebookCoreService>(m_context);
  m_notebooks->setHookManager(m_hooks.get());
  m_notebooks->setNotebookIoGate(m_gate.get());
  m_buffers =
      std::make_unique<BufferService>(m_context, m_hooks.get(), m_gate.get(), AutoSavePolicy::None);
  // Gesture/undo tests drive saves explicitly, avoiding a timer boundary during typing.
  auto *timer = m_buffers->asQObject()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
  QVERIFY(timer);
  timer->setInterval(60 * 60 * 1000);
  m_buffers->setSyncWorkQueueManager(m_queues.get());
  m_workspaces = std::make_unique<WorkspaceCoreService>(m_context);
  m_workspaces->setHookManager(m_hooks.get());
  m_fileTypes = std::make_unique<FileTypeCoreService>(m_context, QStringLiteral("en_US"));
  m_snippets = std::make_unique<SnippetCoreService>(m_context);
  m_templates = std::make_unique<TemplateService>(m_config.get());
  ThemeServiceConfig theme;
  theme.themeName = QStringLiteral("pure");
  theme.locale = QStringLiteral("en_US");
  theme.appDataPath = QStringLiteral(VNOTE_SRC_DIR "/data/extra");
  m_theme = std::make_unique<ThemeService>(theme);
  m_factory = std::make_unique<ViewWindowFactory>();
  m_factory->registerBuiltInCreators();
  m_services = std::make_unique<ServiceLocator>();
  m_services->registerService(m_configCore.get());
  m_services->registerService(m_config.get());
  m_services->registerService(m_hooks.get());
  m_services->registerService(m_gate.get());
  m_services->registerService(m_queues.get());
  m_services->registerService(m_notebooks.get());
  m_services->registerService(m_buffers.get());
  m_services->registerService(m_workspaces.get());
  m_services->registerService(m_fileTypes.get());
  m_services->registerService(m_snippets.get());
  m_services->registerService(m_templates.get());
  m_services->registerService(m_theme.get());
  m_links = std::make_unique<NoteLinkService>(*m_services);
  m_services->registerService(m_links.get());
  m_services->registerService(m_factory.get());
  m_notebook = m_notebooks->createNotebook(m_directory->filePath(QStringLiteral("notebook")),
                                           QStringLiteral("{\"name\":\"TODO native tests\"}"),
                                           NotebookType::Bundled);
  QVERIFY(!m_notebook.isEmpty());
}

void TestTodoViewWindow::cleanup() {
  if (m_buffers)
    m_buffers->setAutoSavePolicy(AutoSavePolicy::None);
  if (m_area) {
    m_area->getController()->setShouldPropagateToCore(false);
    m_area->getController()->closeAll(m_area->getVisibleWorkspaceIds().toVector(), true);
  }
  const bool drained = !m_buffers || m_buffers->shutdown(10000);
  // Notebook close dispatches hooks installed by the still-live area controller.
  if (m_notebooks && !m_notebook.isEmpty())
    m_notebooks->closeNotebook(m_notebook);
  m_area.reset();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  m_links.reset();
  m_services.reset();
  m_factory.reset();
  m_templates.reset();
  m_theme.reset();
  m_snippets.reset();
  m_fileTypes.reset();
  m_workspaces.reset();
  m_buffers.reset();
  m_notebooks.reset();
  m_queues.reset();
  m_gate.reset();
  m_hooks.reset();
  m_config.reset();
  m_configCore.reset();
  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
  m_notebook.clear();
  QDir::setSearchPaths(QStringLiteral("app"), m_searchPaths);
  QCoreApplication::setLibraryPaths(m_libraryPaths);
  qApp->setStyleSheet(m_styleSheet);
  qApp->setPalette(m_palette);
  QGuiApplication::styleHints()->setColorScheme(m_colorScheme);
  if (m_clipboard)
    QApplication::clipboard()->setMimeData(m_clipboard.release());
  for (const auto &entry : m_environment) {
    if (entry.second.isNull())
      qunsetenv(entry.first.constData());
    else
      qputenv(entry.first.constData(), entry.second);
  }
  m_environment.clear();
  m_directory.reset();
  QVERIFY2(drained, "TODO fixture failed to drain its BufferService save queue");
}

void TestTodoViewWindow::createArea() {
  if (m_area)
    return;
  m_area = std::make_unique<ViewArea2>(*m_services);
  m_area->resize(1000, 760);
  m_area->show();
  QVERIFY(QTest::qWaitForWindowExposed(m_area.get()));
  m_area->activateWindow();
  QApplication::setActiveWindow(m_area.get());
}

QString TestTodoViewWindow::absolute(const QString &p_name) const {
  return m_notebooks->buildAbsolutePath(m_notebook, p_name);
}

Buffer2 TestTodoViewWindow::openNote(const QString &p_name, const QByteArray &p_source,
                                     const FileOpenSettings &p_settings) {
  if (m_notebooks->createFile(m_notebook, QString(), p_name).isEmpty() ||
      !writeBytes(absolute(p_name), p_source))
    return {};
  return m_buffers->openBuffer({m_notebook, p_name}, p_settings);
}

TodoViewWindow *TestTodoViewWindow::current() const {
  return m_area ? qobject_cast<TodoViewWindow *>(m_area->getCurrentViewWindow()) : nullptr;
}

void TestTodoViewWindow::focusTasks(TodoViewWindow *p_window) {
  QVERIFY(p_window);
  auto *tasks = control<QListView>(p_window, "todoTasks");
  QVERIFY(tasks);
  QVERIFY(activate(tasks));
  QTRY_VERIFY(tasks->hasFocus());
}

bool TestTodoViewWindow::selectView(TodoViewWindow *p_window, TodoViewKind p_kind,
                                    const QString &p_listKey) {
  auto *controller = p_window->getController();
  const int row = controller->getListModel()->rowForView(p_kind, p_listKey);
  auto *lists = control<QListView>(p_window, "todoLists");
  if (row < 0 || !showLists(p_window))
    return false;
  if (lists->isRowHidden(row)) {
    const auto *group = controller->getListModel()->groupAt(row);
    if (!group)
      return false;
    p_window->getTodoEditor()->focusGroup(group->m_key);
    QTest::keyClick(lists, Qt::Key_Right);
  }
  if (!activate(lists))
    return false;
  const auto index = lists->model()->index(row, 0);
  lists->scrollTo(index);
  QTest::mouseClick(lists->viewport(), Qt::LeftButton, Qt::NoModifier,
                    lists->visualRect(index).center());
  return controller->getProjection().m_view == p_kind &&
         (p_kind != TodoViewKind::List || controller->getProjection().m_listKey == p_listKey);
}

bool TestTodoViewWindow::quickAdd(TodoViewWindow *p_window, const QString &p_title) {
  auto *add = control<QLineEdit>(p_window, "todoAddTask");
  if (!typeText(add, p_title))
    return false;
  QTest::keyClick(add, Qt::Key_Return);
  return add->text().isEmpty() && add->hasFocus();
}

void TestTodoViewWindow::factoryAndDefaultMode_data() {
  QTest::addColumn<bool>("memory");
  QTest::addColumn<bool>("configuredRead");
  for (const bool memory : {false, true}) {
    for (const bool configuredRead : {false, true}) {
      const QByteArray name = QByteArray(memory ? "memory-" : "file-") +
                              (configuredRead ? "configured-read" : "configured-edit");
      QTest::newRow(name.constData()) << memory << configuredRead;
    }
  }
}

void TestTodoViewWindow::factoryAndDefaultMode() {
  QFETCH(bool, memory);
  QFETCH(bool, configuredRead);
  createArea();
  const auto configuredMode = configuredRead ? ViewWindowMode::Read : ViewWindowMode::Edit;
  m_config->getCoreConfig().setDefaultOpenMode(configuredMode);
  m_config->getCoreConfig().setAlwaysOpenNotesInNewTabs(true);
  QVERIFY(m_factory->hasCreator(QStringLiteral("TODO")));
  // Share the expensive isolated runtime setup, not buffer or viewer identities.
  for (const auto requestedMode :
       {ViewWindowMode::Invalid, ViewWindowMode::Read, ViewWindowMode::Edit}) {
    for (const bool forcedMode : {false, true}) {
      if (requestedMode == ViewWindowMode::Invalid && forcedMode)
        continue;
      FileOpenSettings settings;
      if (requestedMode != ViewWindowMode::Invalid)
        settings.m_mode = requestedMode;
      settings.m_forceMode = forcedMode;
      const auto name =
          QStringLiteral("planner-%1-%2.ToDo").arg(int(requestedMode)).arg(forcedMode);
      const auto buffer = memory ? m_buffers->openMemoryBuffer(memorySource(name), settings)
                                 : openNote(name, c_source, settings);
      QVERIFY(buffer.isValid());
      auto *window = current();
      QVERIFY(window);
      QCOMPARE(window->getBuffer().id(), buffer.id());
      QCOMPARE(window->getMode(),
               requestedMode == ViewWindowMode::Invalid ? configuredMode : requestedMode);
      QCOMPARE(window->getLatestContent().toUtf8(), c_source);
      QTRY_VERIFY(window->getTodoEditor()->isVisible());
      QVERIFY(!window->isModified());
      QCOMPARE(window->getController()->getDocument().m_lists.size(), 2);
      QCOMPARE(window->getController()->getTaskModel()->getActiveCount(), 2);
      QCOMPARE(buffer.isMemoryBacked(), memory);
      if (memory) {
        QVERIFY(buffer.resolvedPath().isEmpty());
        QVERIFY(!buffer.canSave() && !buffer.canReload());
        QCOMPARE(buffer.editorType(), QStringLiteral("todo"));
      }
    }
  }
  const auto buffer = current()->getBuffer();
  // The actual factory must also pass its mode, not silently use the constructor default.
  std::unique_ptr<ViewWindow2> direct(m_factory->create(QStringLiteral("TODO"), *m_services, buffer,
                                                        nullptr, ViewWindowMode::Read));
  QVERIFY(qobject_cast<TodoViewWindow *>(direct.get()));
  QCOMPARE(direct->getMode(), ViewWindowMode::Read);
  QVERIFY(direct->aboutToClose(true));
}

void TestTodoViewWindow::replacementAndActivationModes_data() {
  QTest::addColumn<bool>("configuredRead");
  QTest::newRow("read-to-edit") << true;
  QTest::newRow("edit-to-read") << false;
}

void TestTodoViewWindow::replacementAndActivationModes() {
  QFETCH(bool, configuredRead);
  createArea();
  auto &config = m_config->getCoreConfig();
  const auto initialMode = configuredRead ? ViewWindowMode::Read : ViewWindowMode::Edit;
  const auto replacementMode = configuredRead ? ViewWindowMode::Edit : ViewWindowMode::Read;
  config.setAlwaysOpenNotesInNewTabs(false);
  config.setDefaultOpenMode(initialMode);
  const FileOpenSettings ordinary;
  QVERIFY(openNote(QStringLiteral("mode-first.todo"), c_source, ordinary).isValid());
  auto *window = current();
  QVERIFY(window);
  QCOMPARE(window->getMode(), initialMode);

  config.setDefaultOpenMode(replacementMode);
  const QByteArray incoming = "# Default\n\n## Incoming\n\n- [ ] Replacement task\n";
  const auto replacement = openNote(QStringLiteral("mode-replacement.todo"), incoming, ordinary);
  QVERIFY(replacement.isValid());
  QCOMPARE(current(), window);
  QCOMPARE(m_area->getCurrentViewSplit()->getViewWindowCount(), 1);
  QCOMPARE(window->getBuffer().id(), replacement.id());
  QCOMPARE(window->getMode(), replacementMode);
  QCOMPARE(window->getLatestContent().toUtf8(), incoming);
  QTRY_VERIFY(window->getTodoEditor()->isVisible());
  QCOMPARE(window->getController()->getTaskModel()->getActiveCount(), 1);
  QVERIFY(!window->isModified());

  window->setMode(initialMode);
  config.setAlwaysOpenNotesInNewTabs(true);
  QVERIFY(openNote(QStringLiteral("mode-other.todo"), c_source, ordinary).isValid());
  QVERIFY(current() && current() != window);
  QCOMPARE(current()->getMode(), replacementMode);
  QVERIFY(m_buffers->openBuffer(replacement.nodeId(), ordinary).isValid());
  QCOMPARE(current(), window);
  QCOMPARE(m_area->getCurrentViewSplit()->getViewWindowCount(), 2);
  QCOMPARE(window->getMode(), initialMode);
  QCOMPARE(window->getLatestContent().toUtf8(), incoming);
  QTRY_VERIFY(window->getTodoEditor()->isVisible());
  QVERIFY(!window->isModified());
}

void TestTodoViewWindow::externalDispatchPrecedence_data() {
  QTest::addColumn<bool>("forced");
  QTest::addColumn<bool>("internal");
  QTest::newRow("external-before-default-edit") << false << false;
  QTest::newRow("forced-read-does-not-override-external") << true << false;
  QTest::newRow("explicit-internal-forced-read") << true << true;
}

void TestTodoViewWindow::externalDispatchPrecedence() {
  QFETCH(bool, forced);
  QFETCH(bool, internal);
  createArea();
  SessionConfig::ExternalProgram program;
  program.m_name = SessionConfig::ExternalProgram::c_systemProgramName;
  program.m_suffixes = {QStringLiteral("todo")};
  m_config->getSessionConfig().setExternalPrograms({program});
  TodoDesktopSink desktop;
  QDesktopServices::setUrlHandler(QStringLiteral("file"), &desktop, "open");
  const auto restore =
      qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("file")); });
  FileOpenSettings settings;
  settings.m_forceMode = forced;
  settings.m_useInternalViewer = internal;
  settings.m_mode = ViewWindowMode::Read;
  const auto buffer = openNote(QStringLiteral("external.todo"), c_source, settings);
  if (internal) {
    QVERIFY(buffer.isValid());
    QVERIFY(current());
    QCOMPARE(current()->getMode(), ViewWindowMode::Read);
    QVERIFY(desktop.opened.isEmpty());
  } else {
    QCOMPARE(desktop.opened,
             QList<QUrl>{QUrl::fromLocalFile(absolute(QStringLiteral("external.todo")))});
    QVERIFY(!current());
    QVERIFY(m_area->findChildren<TodoViewWindow *>().isEmpty());
  }
}

void TestTodoViewWindow::newNoteDialogCreatesTodo() {
  NewNoteDialog2 dialog(*m_services, {m_notebook, QString()});
  auto *types = control<QComboBox>(&dialog, "newNoteFileTypeCombo");
  auto *name = control<QLineEdit>(&dialog, "newNoteNameEdit");
  auto *encrypted = control<QCheckBox>(&dialog, "newNoteEncryptCheckBox");
  auto *buttons = dialog.findChild<QDialogButtonBox *>();
  QVERIFY(types && name && encrypted && buttons);
  QVERIFY(dialog.findChild<NewNoteController *>());
  const int todo = types->findData(QStringLiteral("TODO"));
  QVERIFY(todo >= 0);
  QCOMPARE(types->itemText(todo), QStringLiteral("TODO"));
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  types->setCurrentIndex(todo);
  QVERIFY(name->text().endsWith(QLatin1String(".todo")));
  QCOMPARE(m_fileTypes->getFileTypeByName(QStringLiteral("TODO")).preferredSuffix(),
           QStringLiteral("todo"));
  QVERIFY(!encrypted->isEnabled());
  QVERIFY(typeText(name, QStringLiteral("Created planner.todo")));
  QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
  QTRY_COMPARE(dialog.result(), int(QDialog::Accepted));
  const auto node = dialog.getNewNodeId();
  QCOMPARE(node.notebookId, m_notebook);
  QCOMPARE(node.relativePath, QStringLiteral("Created planner.todo"));
  QVERIFY(QFileInfo::exists(absolute(node.relativePath)));
  QCOMPARE(readBytes(absolute(node.relativePath)), QByteArray());
  QCOMPARE(m_config->getWidgetConfig().getNewNoteDefaultFileTypeName(), QStringLiteral("TODO"));
  createArea();
  QVERIFY(m_buffers->openBuffer(node).isValid());
  QVERIFY(current());
  QVERIFY(current()->getController()->getDocument().isValid());
  QVERIFY(!current()->isModified());
  NewNoteDialog2 remembered(*m_services, {m_notebook, QString()});
  QCOMPARE(control<QComboBox>(&remembered, "newNoteFileTypeCombo")->currentData().toString(),
           QStringLiteral("TODO"));
}

void TestTodoViewWindow::emptyAndAllTasksQuickAdd() {
  createArea();
  const auto buffer = openNote(QStringLiteral("empty.todo"), QByteArray());
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  QVERIFY(window->getController()->getDocument().m_lists.isEmpty());
  QVERIFY(!window->isModified());
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
  QCOMPARE(window->getLatestContent(), QStringLiteral(""));
  auto *add = control<QLineEdit>(window, "todoAddTask");
  QVERIFY(add);
  QVERIFY(typeText(add, QStringLiteral("   ")));
  QTest::keyClick(add, Qt::Key_Return);
  QVERIFY(!window->isModified());
  QVERIFY(quickAdd(window, QStringLiteral("First task")));
  auto *controller = window->getController();
  QCOMPARE(controller->getDocument().m_lists.size(), 1);
  QCOMPARE(controller->getDocument().m_groups.size(), 1);
  QVERIFY(controller->getDocument().m_groups.first().m_isDefault);
  QVERIFY(window->getLatestContent().contains(QStringLiteral("# Default\n")));
  QVERIFY(window->getLatestContent().contains(QStringLiteral("## Tasks\n")));
  QVERIFY(window->getLatestContent().contains(QStringLiteral("todo-group:")));
  QCOMPARE(controller->getDocument().m_lists.first().m_title, QStringLiteral("Tasks"));
  QCOMPARE(controller->getDocument().m_lists.first().m_items.first().m_fields.m_title,
           QStringLiteral("First task"));
  auto *lists = controller->getListModel();
  QCOMPARE(lists->rowCount(), 6);
  QCOMPARE(lists->rowForView(TodoViewKind::All), 3);
  QCOMPARE(lists->rowForView(TodoViewKind::Tasks), 4);
  QCOMPARE(lists->rowForView(TodoViewKind::Report), 5);
  QVERIFY(controller->getDocument().defaultTaskList());
  QCOMPARE(lists->rowForKey(controller->getDocument().defaultTaskList()->m_key),
           lists->rowForView(TodoViewKind::Tasks));
  window->undo();
  QCOMPARE(window->getLatestContent(), QStringLiteral(""));
  QCOMPARE(lists->rowCount(), 6);
  QCOMPARE(lists->rowForView(TodoViewKind::Tasks), 4);
  window->redo();
  QCOMPARE(lists->rowCount(), 6);
  QVERIFY(controller->getDocument().defaultTaskList());
  QCOMPARE(lists->rowForKey(controller->getDocument().defaultTaskList()->m_key),
           lists->rowForView(TodoViewKind::Tasks));
  auto *newList = control<QPushButton>(window, "todoNewList");
  QVERIFY(newList);
  QVERIFY(answerNewList(QStringLiteral("Other"), [&] { newList->click(); }));
  QCOMPARE(controller->getDocument().m_lists.size(), 2);
  const auto destinationKey = controller->getProjection().m_listKey;
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  auto *destination = control<QToolButton>(window, "todoSelectList");
  QVERIFY(destination && destination->isVisible());
  QVERIFY(chooseQuickAddList(window, destinationKey));
  QVERIFY(quickAdd(window, QStringLiteral("From Tasks")));
  QCOMPARE(controller->getDocument().findList(destinationKey)->m_items.last().m_fields.m_title,
           QStringLiteral("From Tasks"));
  QVERIFY(taskTitles(window).contains(QStringLiteral("First task")));
  QVERIFY(!taskTitles(window).contains(QStringLiteral("From Tasks")));
  QCOMPARE(lists->rowCount(), 7);
  QCOMPARE(lists->index(3).data(TodoListModel::IncompleteCountRole).toInt(), 2);
  QCOMPARE(lists->index(4).data(TodoListModel::IncompleteCountRole).toInt(), 1);
  auto *quickAddArea = control<QWidget>(window, "todoQuickAddArea");
  auto *due = control<QToolButton>(window, "todoAddDueDate");
  QVERIFY(quickAddArea && due);
  QVERIFY(typeText(add, QStringLiteral("Pending task")));
  const auto before = window->getLatestContent();
  QVERIFY(selectView(window, TodoViewKind::All));
  QCOMPARE(control<QLabel>(window, "todoViewTitle")->text(), QStringLiteral("All Tasks"));
  QVERIFY(quickAddArea->isHidden());
  QVERIFY(!add->isEnabled() && !destination->isEnabled() && !due->isEnabled());
  add->returnPressed();
  QCOMPARE(window->getLatestContent(), before);
  QVERIFY(taskTitles(window).contains(QStringLiteral("First task")));
  QVERIFY(taskTitles(window).contains(QStringLiteral("From Tasks")));
  QVERIFY(selectView(window, TodoViewKind::List, destinationKey));
  QVERIFY(add->isVisible() && destination->isVisible() && due->isVisible());
  QVERIFY(add->isEnabled() && destination->isEnabled() && due->isEnabled());
  QCOMPARE(add->text(), QStringLiteral("Pending task"));
  QVERIFY(taskTitles(window).contains(QStringLiteral("From Tasks")));
  QVERIFY(window->save());
  QVERIFY(window->reload());
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("First task")}));
  QCOMPARE(lists->rowCount(), 7);
  QCOMPARE(lists->rowForView(TodoViewKind::Tasks), 4);
  QVERIFY(controller->getDocument().defaultTaskList());
  QCOMPARE(lists->rowForKey(controller->getDocument().defaultTaskList()->m_key),
           lists->rowForView(TodoViewKind::Tasks));
}

void TestTodoViewWindow::defaultTasksAcrossLanguages_data() {
  QTest::addColumn<QByteArray>("source");
  QTest::addColumn<bool>("ungroup");
  const QByteArray tasks = "## Tasks\n<!-- todo-list: {\"id\":\"tasks\",\"default\":true} -->\n";
  QTest::newRow("empty") << QByteArray() << false;
  QTest::newRow("implicit-group") << tasks << false;
  QTest::newRow("ungroup") << ("# Work\n<!-- todo-group: {\"id\":\"work\"} -->\n\n" + tasks)
                           << true;
}

void TestTodoViewWindow::defaultTasksAcrossLanguages() {
  QFETCH(QByteArray, source);
  QFETCH(bool, ungroup);
  QTranslator translator;
  QVERIFY(translator.load(QStringLiteral(VNOTE_TRANSLATIONS_DIR "/vnote_zh_CN.qm")));
  QVERIFY(QCoreApplication::installTranslator(&translator));
  auto cleanup = qScopeGuard([&] { QCoreApplication::removeTranslator(&translator); });
  const auto translated = QStringLiteral("任务");
  createArea();
  const auto name = QStringLiteral("languages.todo");
  QVERIFY(openNote(name, source).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *controller = window->getController();
  if (ungroup) {
    QVERIFY(controller->ungroupLists(QStringLiteral("id:work")));
  } else if (!source.isEmpty()) {
    const auto *implicit = controller->getDocument().defaultGroup();
    QVERIFY(implicit && implicit->m_implicit);
    QCOMPARE(implicit->m_title, QStringLiteral("Default"));
  }
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QVERIFY(quickAdd(window, QStringLiteral("First")));
  const auto *group = controller->getDocument().defaultGroup();
  QVERIFY(group && !group->m_implicit);
  QCOMPARE(group->m_title, QStringLiteral("Default"));
  const auto groupKey = group->m_key;
  const auto *list = controller->getDocument().defaultTaskList();
  QVERIFY(list);
  const auto key = list->m_key;
  QCOMPARE(list->m_title, QStringLiteral("Tasks"));
  auto *heading = control<QLabel>(window, "todoViewTitle");
  QVERIFY(heading);
  QCOMPARE(heading->text(), translated);
  QCOMPARE(controller->getTaskModel()->index(0).data(TodoTaskModel::SourceListNameRole).toString(),
           translated);
  QCOMPARE(controller->exportViewTitle(key), translated);
  controller->setSearch(translated);
  QCOMPARE(taskTitles(window), QStringList{QStringLiteral("First")});
  QVERIFY(controller->exportCurrentViewAsPlainText().contains(QStringLiteral("First")));
  controller->setSearch({});
  QVERIFY(window->save());
  const auto saved = readBytes(absolute(name));
  QVERIFY(saved.contains("# Default"));
  QVERIFY(saved.contains("## Tasks"));

  QVERIFY(QCoreApplication::removeTranslator(&translator));
  cleanup.dismiss();
  QVERIFY(window->reload());
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QCOMPARE(heading->text(), QStringLiteral("Tasks"));
  QVERIFY(quickAdd(window, QStringLiteral("Second")));
  const auto &document = controller->getDocument();
  QCOMPARE(document.m_groups.size(), 1);
  QVERIFY(document.defaultGroup());
  QCOMPARE(document.defaultGroup()->m_key, groupKey);
  QCOMPARE(document.m_lists.size(), 1);
  QVERIFY(document.defaultTaskList());
  QCOMPARE(document.defaultTaskList()->m_key, key);
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("First"), QStringLiteral("Second")}));
}

void TestTodoViewWindow::dedicatedTasksSidebar() {
  createArea();
  const auto today = QDate::currentDate();
  const auto source =
      QStringLiteral("# Default\n<!-- todo-group: {\"id\":\"default\",\"default\":true} -->\n\n"
                     "## Tasks\n<!-- todo-list: {\"id\":\"inbox\",\"default\":true} -->\n\n"
                     "- [ ] Default task\n  <!-- todo-item: "
                     "{\"id\":\"default-task\",\"important\":true,\"due\":\"%1\",\"myDay\":\"%1\","
                     "\"tags\":[\"shared\"]} -->\n\n"
                     "- [x] Completed\n  <!-- todo-item: {\"id\":\"completed\"} -->\n\n"
                     "## Other\n<!-- todo-list: {\"id\":\"other\"} -->\n\n"
                     "- [ ] Other task\n  <!-- todo-item: "
                     "{\"id\":\"other-task\",\"important\":true,\"due\":\"%1\",\"myDay\":\"%1\","
                     "\"tags\":[\"shared\"]} -->\n\n"
                     "## Tasks\n<!-- todo-list: {\"id\":\"custom\"} -->\n\n"
                     "- [ ] Custom task\n  <!-- todo-item: "
                     "{\"id\":\"custom-task\",\"important\":true,\"due\":\"%1\",\"myDay\":\"%1\","
                     "\"tags\":[\"shared\"]} -->\n")
          .arg(today.toString(Qt::ISODate))
          .toUtf8();
  QVERIFY(openNote(QStringLiteral("dedicated-tasks.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::Tasks));
  auto *controller = window->getController();
  auto *lists = controller->getListModel();
  auto *tasks = controller->getTaskModel();
  QCOMPARE(controller->getProjection().m_view, TodoViewKind::Tasks);
  QVERIFY(controller->getProjection().m_listKey.isEmpty());
  QCOMPARE(lists->rowForView(TodoViewKind::All), 3);
  QCOMPARE(lists->rowForView(TodoViewKind::Tasks), 4);
  QCOMPARE(lists->index(3).data(TodoListModel::TitleRole).toString(), QStringLiteral("All Tasks"));
  QCOMPARE(lists->index(3).data(TodoListModel::IncompleteCountRole).toInt(), 3);
  QCOMPARE(lists->index(4).data(TodoListModel::TitleRole).toString(), QStringLiteral("Tasks"));
  QCOMPARE(lists->index(4).data(TodoListModel::IncompleteCountRole).toInt(), 1);
  QCOMPARE(lists->rowCount(), 8);
  QCOMPARE(lists->rowForKey(QStringLiteral("id:inbox")), lists->rowForView(TodoViewKind::Tasks));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Default task")}));
  QCOMPARE(tasks->getActiveCount(), 1);
  QCOMPARE(tasks->getCompletedCount(), 1);
  controller->setCompletedExpanded(true);
  QCOMPARE(taskTitles(window),
           QStringList({QStringLiteral("Default task"), QStringLiteral("Completed")}));
  controller->setCompletedExpanded(false);

  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:custom")));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Custom task")}));
  QCOMPARE(controller->getProjection().m_listKey, QStringLiteral("id:custom"));
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:other")));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Other task")}));
  controller->setView(TodoViewKind::List, QStringLiteral("id:inbox"));
  QCOMPARE(controller->getProjection().m_view, TodoViewKind::Tasks);
  QVERIFY(controller->getProjection().m_listKey.isEmpty());
  QCOMPARE(control<QListView>(window, "todoLists")->currentIndex().row(), 4);
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Default task")}));

  const QStringList crossListTitles = {
      QStringLiteral("Custom task"), QStringLiteral("Default task"), QStringLiteral("Other task")};
  const auto sortedTitles = [&] {
    auto titles = taskTitles(window);
    titles.sort();
    return titles;
  };
  auto *search = control<QLineEdit>(window, "todoSearch");
  QVERIFY(typeText(search, QStringLiteral("task")));
  QCOMPARE(sortedTitles(), crossListTitles);
  QCOMPARE(lists->index(3).data(TodoListModel::IncompleteCountRole).toInt(), 3);
  QCOMPARE(lists->index(4).data(TodoListModel::IncompleteCountRole).toInt(), 1);
  search->clear();
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Default task")}));
  controller->setTagFilter(QStringLiteral("shared"));
  QCOMPARE(sortedTitles(), crossListTitles);
  controller->setTagFilter({});
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Default task")}));
  for (const auto view :
       {TodoViewKind::MyDay, TodoViewKind::Important, TodoViewKind::Planned, TodoViewKind::All}) {
    QVERIFY(selectView(window, view));
    QCOMPARE(sortedTitles(), crossListTitles);
    QCOMPARE(lists->index(lists->rowForView(view)).data(TodoListModel::IncompleteCountRole).toInt(),
             3);
  }
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Default task")}));
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(!window->isModified());
}

void TestTodoViewWindow::userNamedTasksDoesNotBecomeDefault() {
  createArea();
  const QByteArray source = "## Tasks\n<!-- todo-list: {\"id\":\"custom\"} -->\n\n"
                            "- [ ] User task\n  <!-- todo-item: {\"id\":\"user-task\"} -->\n";
  QVERIFY(openNote(QStringLiteral("user-tasks.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::Tasks));
  auto *controller = window->getController();
  auto *lists = controller->getListModel();
  QVERIFY(!controller->getDocument().defaultTaskList());
  QVERIFY(taskTitles(window).isEmpty());
  QCOMPARE(lists->index(3).data(TodoListModel::IncompleteCountRole).toInt(), 1);
  QCOMPARE(lists->index(4).data(TodoListModel::IncompleteCountRole).toInt(), 0);
  QCOMPARE(lists->rowCount(), 7);
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:custom")));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("User task")}));
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QVERIFY(quickAdd(window, QStringLiteral("Default task")));
  const auto *backing = controller->getDocument().defaultTaskList();
  QVERIFY(backing && backing->m_key != QLatin1String("id:custom"));
  const auto backingKey = backing->m_key;
  QCOMPARE(lists->rowCount(), 7);
  QCOMPARE(lists->rowForKey(backingKey), lists->rowForView(TodoViewKind::Tasks));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Default task")}));
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:custom"))->m_items.size(), 1);
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(!controller->getDocument().defaultTaskList());
  QCOMPARE(lists->rowCount(), 7);
  QVERIFY(taskTitles(window).isEmpty());
  window->redo();
  QVERIFY(controller->getDocument().defaultTaskList());
  QCOMPARE(controller->getDocument().defaultTaskList()->m_key, backingKey);
  QCOMPARE(lists->rowCount(), 7);
  QVERIFY(window->save());
  QVERIFY(window->reload());
  QVERIFY(controller->getDocument().defaultTaskList());
  QCOMPARE(controller->getDocument().defaultTaskList()->m_key, backingKey);
  QCOMPARE(lists->rowForView(TodoViewKind::Tasks), 4);
  QCOMPARE(lists->rowForKey(backingKey), lists->rowForView(TodoViewKind::Tasks));
  QCOMPARE(lists->rowCount(), 7);
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Default task")}));
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:custom")));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("User task")}));
}

void TestTodoViewWindow::quickAddDestination_data() {
  QTest::addColumn<QString>("projection");
  QTest::addColumn<int>("choice");
  QTest::newRow("follow-real-list") << QStringLiteral("work") << -1;
  QTest::newRow("follow-tasks") << QStringLiteral("tasks") << -1;
  QTest::newRow("search-restores-current-list") << QStringLiteral("search") << -1;
  QTest::newRow("tag-restores-current-list") << QStringLiteral("tag") << -1;
  QTest::newRow("search-retains-explicit-list") << QStringLiteral("search") << 1;
  QTest::newRow("tag-retains-explicit-list") << QStringLiteral("tag") << 1;
  QTest::newRow("explicit-list-in-tasks") << QStringLiteral("tasks") << 1;
  QTest::newRow("smart-to-list-resets-explicit-list") << QStringLiteral("work") << 1;
  QTest::newRow("list-to-list-resets-explicit-tasks") << QStringLiteral("work") << 0;
  QTest::newRow("smart-to-smart-resets-explicit-list") << QStringLiteral("myday") << 1;
}

void TestTodoViewWindow::quickAddDestination() {
  QFETCH(QString, projection);
  QFETCH(int, choice);
  createArea();
  QVERIFY(openNote(QStringLiteral("quick-destination.todo")).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::Tasks));
  auto *controller = window->getController();
  auto *input = control<QLineEdit>(window, "todoAddTask");
  auto *destination = control<QToolButton>(window, "todoSelectList");
  QVERIFY(input && destination);
  QVERIFY(!controller->getDocument().defaultTaskList());
  const auto original = window->getLatestContent();
  QVERIFY(destination->toolTip().contains(QStringLiteral("Tasks")));
  QCOMPARE(controller->getListModel()
               ->index(controller->getListModel()->rowForView(TodoViewKind::Tasks))
               .data(TodoListModel::TitleRole)
               .toString(),
           QStringLiteral("Tasks"));
  const bool filtered = projection == QLatin1String("search") || projection == QLatin1String("tag");
  if (filtered)
    QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  else if (choice == 0)
    QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:personal")));
  if (choice >= 0)
    QVERIFY(chooseQuickAddList(window, choice == 0 ? QString() : QStringLiteral("id:personal")));
  const auto title = QStringLiteral("Destination draft");
  QVERIFY(typeText(input, title));
  if (projection == QLatin1String("myday")) {
    QVERIFY(selectView(window, TodoViewKind::MyDay));
  } else if (projection == QLatin1String("work")) {
    QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  } else if (filtered) {
    if (projection == QLatin1String("search"))
      QVERIFY(typeText(control<QLineEdit>(window, "todoSearch"), QStringLiteral("a")));
    else if (projection == QLatin1String("tag"))
      controller->setTagFilter(QStringLiteral("work"));
  }
  QCOMPARE(input->text(), title);
  if (filtered) {
    auto *due = control<QToolButton>(window, "todoAddDueDate");
    QVERIFY(due);
    QVERIFY(!control<QPushButton>(window, "todoAddButton"));
    QVERIFY(input->isHidden() && destination->isHidden() && due->isHidden());
    QVERIFY(!input->isEnabled() && !destination->isEnabled() && !due->isEnabled());
    QCOMPARE(window->getLatestContent(), original);
    controller->setSearch({});
    controller->setTagFilter({});
    QVERIFY(input->isVisible() && destination->isVisible() && due->isVisible());
    QCOMPARE(input->text(), title);
  }
  const auto following =
      projection == QLatin1String("myday") || projection == QLatin1String("tasks")
          ? QString()
          : QStringLiteral("id:work");
  const auto expected = choice == 1 && (filtered || projection == QLatin1String("tasks"))
                            ? QStringLiteral("id:personal")
                            : following;
  const auto expectedName = expected.isEmpty()
                                ? QStringLiteral("Tasks")
                                : controller->getDocument().findList(expected)->m_title;
  QVERIFY(destination->toolTip().contains(expectedName));
  QPointer<QMenu> menu = openQuickAddListMenu(window);
  const auto closePopup = qScopeGuard([&] {
    if (menu)
      menu->close();
  });
  QVERIFY(menu);
  auto *defaultAction = quickAddListAction(menu, QString());
  auto *selected = quickAddListAction(menu, expected);
  QVERIFY(defaultAction && selected);
  QCOMPARE(defaultAction->text(), QStringLiteral("Tasks"));
  QVERIFY(selected->isCheckable() && selected->isChecked());
  int checked = 0;
  for (auto *action : menu->actions()) {
    if (!action->isSeparator()) {
      QVERIFY(action->isCheckable());
      checked += action->isChecked() ? 1 : 0;
    }
  }
  QCOMPARE(checked, 1);
  QTest::keyClick(menu, Qt::Key_Escape);
  QVERIFY(!controller->getDocument().defaultTaskList());
  QCOMPARE(window->getLatestContent(), original);

  // A rejected empty submission must retain the explicit pending destination.
  const auto tooltip = destination->toolTip();
  QVERIFY(typeText(input, QStringLiteral("   ")));
  QTest::keyClick(input, Qt::Key_Return);
  QCOMPARE(input->text(), QStringLiteral("   "));
  QCOMPARE(destination->toolTip(), tooltip);
  QCOMPARE(window->getLatestContent(), original);
  QVERIFY(quickAdd(window, title));
  const auto *createdList = expected.isEmpty() ? controller->getDocument().defaultTaskList()
                                               : controller->getDocument().findList(expected);
  QVERIFY(createdList && !createdList->m_items.isEmpty());
  QCOMPARE(createdList->m_items.last().m_fields.m_title, title);
  if (!expected.isEmpty())
    QVERIFY(!controller->getDocument().defaultTaskList());

  // Success clears an override: the next draft follows the still-open projection.
  const auto nextTitle = QStringLiteral("Following draft");
  QVERIFY(quickAdd(window, nextTitle));
  createdList = following.isEmpty() ? controller->getDocument().defaultTaskList()
                                    : controller->getDocument().findList(following);
  QVERIFY(createdList && !createdList->m_items.isEmpty());
  QCOMPARE(createdList->m_items.last().m_fields.m_title, nextTitle);
  const auto followingName = following.isEmpty() ? QStringLiteral("Tasks") : createdList->m_title;
  QVERIFY(destination->toolTip().contains(followingName));
}

void TestTodoViewWindow::quickAddDateMenuAndPicker() {
  createArea();
  QVERIFY(openNote(QStringLiteral("quick-date.todo")).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::Tasks));
  auto *controller = window->getController();
  auto *input = control<QLineEdit>(window, "todoAddTask");
  auto *due = control<QToolButton>(window, "todoAddDueDate");
  QVERIFY(input && due);
  QVERIFY(!control<QPushButton>(window, "todoAddButton"));
  const auto original = window->getLatestContent();
  const auto noDateTooltip = due->toolTip();
  const auto today = QDate::currentDate();
  const auto todayShort = QLocale().toString(today, QLocale::ShortFormat);
  QVERIFY(selectView(window, TodoViewKind::Planned));
  QVERIFY(due->toolTip().contains(todayShort));
  const auto todayTooltip = due->toolTip();
  QVERIFY(typeText(input, QStringLiteral("Calendar draft")));
  for (const auto &entry : QList<QPair<const char *, int>>{{"todoAddDueTodayAction", 0},
                                                           {"todoAddDueTomorrowAction", 1},
                                                           {"todoAddDueNextWeekAction", 7}}) {
    QVERIFY(chooseButtonMenu(due, entry.first));
    QVERIFY(due->toolTip().contains(
        QLocale().toString(today.addDays(entry.second), QLocale::ShortFormat)));
    QCOMPARE(window->getLatestContent(), original);
  }
  const auto verifyDueMenu = [&](const char *p_expectedChecked, bool p_expectRemove) {
    QVERIFY(activate(due));
    QTest::mouseClick(due, Qt::LeftButton);
    QTRY_VERIFY(qobject_cast<QMenu *>(QApplication::activePopupWidget()));
    QPointer<QMenu> menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    const auto closeMenu = qScopeGuard([&] {
      if (menu) {
        menu->close();
      }
    });
    QVERIFY(menu && menu->objectName() == QLatin1String("todoAddDueMenu"));
    const auto actions = menu->actions();
    QVERIFY(actions.size() >= 5);
    QCOMPARE(actions[0]->objectName(), QStringLiteral("todoAddDueTodayAction"));
    QCOMPARE(actions[1]->objectName(), QStringLiteral("todoAddDueTomorrowAction"));
    QCOMPARE(actions[2]->objectName(), QStringLiteral("todoAddDueNextWeekAction"));
    QVERIFY(actions[3]->isSeparator());
    QCOMPARE(actions[4]->objectName(), QStringLiteral("todoPickAddDueDateAction"));
    QVERIFY(!actions[4]->isCheckable());
    auto *group = actions[0]->actionGroup();
    QVERIFY(group && group->exclusionPolicy() == QActionGroup::ExclusionPolicy::Exclusive);
    for (int i = 0; i < 3; ++i) {
      QVERIFY(actions[i]->isCheckable());
      QCOMPARE(actions[i]->actionGroup(), group);
      const bool expected =
          p_expectedChecked && actions[i]->objectName() == QLatin1String(p_expectedChecked);
      QCOMPARE(actions[i]->isChecked(), expected);
    }
    auto *clear = control<QAction>(menu, "todoClearAddDueAction");
    QCOMPARE(clear != nullptr, p_expectRemove);
    if (clear) {
      QVERIFY(!clear->isCheckable());
      QCOMPARE(clear->actionGroup(), nullptr);
    }
    QTest::keyClick(menu, Qt::Key_Escape);
  };
  // Unfiltered Planned hides "Remove Due Date" even when an explicit date is selected, and checks
  // the matching preset.
  verifyDueMenu("todoAddDueNextWeekAction", false);
  // Clearing an explicit date works in non-Planned views.
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  verifyDueMenu("todoAddDueNextWeekAction", true);
  QVERIFY(chooseButtonMenu(due, "todoClearAddDueAction"));
  QCOMPARE(due->toolTip(), noDateTooltip);
  verifyDueMenu(nullptr, false);
  QVERIFY(selectView(window, TodoViewKind::Planned));
  QCOMPARE(due->toolTip(), todayTooltip);
  verifyDueMenu("todoAddDueTodayAction", false);
  QPointer<QDialog> dialog = openQuickAddDatePicker(window);
  const auto closePicker = qScopeGuard([&] {
    if (dialog)
      dialog->reject();
  });
  QVERIFY(dialog);
  auto *calendar = control<QCalendarWidget>(dialog, "todoAddDueCalendar");
  auto *cancel = control<QPushButton>(dialog, "todoAddDueDateCancel");
  QVERIFY(calendar && cancel);
  QCOMPARE(calendar->selectedDate(), today);
  auto *days = calendar->findChild<QAbstractItemView *>();
  QVERIFY(days && activate(days));
  QTest::keyClick(days, Qt::Key_Right);
  QCOMPARE(calendar->selectedDate(), today.addDays(1));
  QTest::mouseClick(cancel, Qt::LeftButton);
  QTRY_VERIFY(!dialog || !dialog->isVisible());
  QCOMPARE(due->toolTip(), todayTooltip);
  QCOMPARE(input->text(), QStringLiteral("Calendar draft"));
  QCOMPARE(window->getLatestContent(), original);

  dialog = openQuickAddDatePicker(window);
  QVERIFY(dialog);
  calendar = control<QCalendarWidget>(dialog, "todoAddDueCalendar");
  auto *accept = control<QPushButton>(dialog, "todoAddDueDateAccept");
  QVERIFY(calendar && accept);
  QCOMPARE(calendar->selectedDate(), today);
  days = calendar->findChild<QAbstractItemView *>();
  QVERIFY(days && activate(days));
  QTest::keyClick(days, Qt::Key_Right);
  QCOMPARE(calendar->selectedDate(), today.addDays(1));
  QTest::mouseClick(accept, Qt::LeftButton);
  QTRY_VERIFY(!dialog || !dialog->isVisible());
  QVERIFY(due->toolTip().contains(QLocale().toString(today.addDays(1), QLocale::ShortFormat)));
  QCOMPARE(window->getLatestContent(), original);
  QVERIFY(activate(input));
  QTest::keyClick(input, Qt::Key_Return);
  QVERIFY(input->text().isEmpty());
  const auto *created = controller->getDocument().findItem(controller->getSelectedItemKey());
  QVERIFY(created);
  QCOMPARE(created->m_fields.m_title, QStringLiteral("Calendar draft"));
  QCOMPARE(created->m_fields.m_due, today.addDays(1));
  QCOMPARE(due->toolTip(), todayTooltip);
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QCOMPARE(due->toolTip(), noDateTooltip);
  QVERIFY(quickAdd(window, QStringLiteral("Undated after calendar")));
  created = controller->getDocument().findItem(controller->getSelectedItemKey());
  QVERIFY(created && !created->m_fields.m_due.isValid());
}

void TestTodoViewWindow::quickAddPopupsRejectStaleOwner_data() {
  QTest::addColumn<QString>("popup");
  QTest::addColumn<QString>("transition");
  for (const auto &popup :
       {QStringLiteral("list"), QStringLiteral("date"), QStringLiteral("calendar")}) {
    for (const auto &transition :
         {QStringLiteral("selection"), QStringLiteral("read"), QStringLiteral("reload")}) {
      QTest::newRow(qPrintable(popup + QLatin1Char('-') + transition)) << popup << transition;
    }
  }
}

void TestTodoViewWindow::quickAddPopupsRejectStaleOwner() {
  QFETCH(QString, popup);
  QFETCH(QString, transition);
  createArea();
  const auto filename = QStringLiteral("stale-quick-add.todo");
  QVERIFY(openNote(filename).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::Tasks));
  auto *controller = window->getController();
  auto *destination = control<QToolButton>(window, "todoSelectList");
  auto *due = control<QToolButton>(window, "todoAddDueDate");
  auto *input = control<QLineEdit>(window, "todoAddTask");
  QVERIFY(destination && due && input);
  const auto today = QDate::currentDate();
  QVERIFY(chooseQuickAddList(window, QStringLiteral("id:personal")));
  QVERIFY(chooseButtonMenu(due, "todoAddDueTodayAction"));
  QVERIFY(typeText(input, QStringLiteral("Pending draft")));
  QPointer<QMenu> menu;
  QPointer<QAction> action;
  QPointer<QDialog> dialog;
  const auto closePopup = qScopeGuard([&] {
    if (dialog)
      dialog->reject();
    if (menu)
      menu->close();
  });
  if (popup == QLatin1String("list")) {
    menu = openQuickAddListMenu(window);
    QVERIFY(menu);
    action = quickAddListAction(menu, QStringLiteral("id:work"));
    QVERIFY(action && action->isEnabled());
  } else if (popup == QLatin1String("date")) {
    QVERIFY(activate(due));
    QTest::mouseClick(due, Qt::LeftButton);
    QTRY_VERIFY(qobject_cast<QMenu *>(QApplication::activePopupWidget()));
    menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    QCOMPARE(menu->objectName(), QStringLiteral("todoAddDueMenu"));
    action = control<QAction>(menu, "todoAddDueTomorrowAction");
    QVERIFY(action && action->isEnabled());
  } else {
    dialog = openQuickAddDatePicker(window);
    QVERIFY(dialog);
    auto *calendar = control<QCalendarWidget>(dialog, "todoAddDueCalendar");
    QVERIFY(calendar);
    auto *days = calendar->findChild<QAbstractItemView *>();
    QVERIFY(days && activate(days));
    QTest::keyClick(days, Qt::Key_Right);
    QCOMPARE(calendar->selectedDate(), today.addDays(1));
  }

  auto expected = c_source;
  if (transition == QLatin1String("selection")) {
    controller->setSelectedItemKey(QStringLiteral("id:beta"));
  } else if (transition == QLatin1String("read")) {
    window->setMode(ViewWindowMode::Read);
  } else {
    expected.replace("Alpha", "Foreign replacement Alpha");
    QVERIFY(writeBytes(absolute(filename), expected));
    QVERIFY(window->reload());
  }
  const auto destinationTooltip = destination->toolTip();
  const auto dateTooltip = due->toolTip();
  const auto undoSteps = window->getSourceDocument()->availableUndoSteps();
  // A dismissed popup is already safe. If still visible, use its actual stale control.
  if (dialog && dialog->isVisible()) {
    auto *accept = control<QPushButton>(dialog, "todoAddDueDateAccept");
    QVERIFY(accept);
    QTest::mouseClick(accept, Qt::LeftButton);
  } else if (menu && menu->isVisible() && action) {
    QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
  }
  QCOMPARE(destination->toolTip(), destinationTooltip);
  QCOMPARE(due->toolTip(), dateTooltip);
  QCOMPARE(window->getLatestContent().toUtf8(), expected);
  QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);
  if (dialog)
    dialog->reject();
  if (menu)
    menu->close();
  if (transition == QLatin1String("read"))
    window->setMode(ViewWindowMode::Edit);
  QCOMPARE(input->text(), QStringLiteral("Pending draft"));
  QVERIFY(quickAdd(window, QStringLiteral("After stale popup")));
  const auto *list = controller->getDocument().findList(QStringLiteral("id:personal"));
  QVERIFY(list && !list->m_items.isEmpty());
  QCOMPARE(list->m_items.last().m_fields.m_title, QStringLiteral("After stale popup"));
  QCOMPARE(list->m_items.last().m_fields.m_due, today);
}

void TestTodoViewWindow::smartQuickAdd_data() {
  QTest::addColumn<int>("kind");
  QTest::addColumn<bool>("filtered");
  for (const auto kind : {TodoViewKind::MyDay, TodoViewKind::Important, TodoViewKind::Planned}) {
    const QByteArray label = QByteArray::number(int(kind));
    QTest::newRow((label + "-ordinary").constData()) << int(kind) << false;
    QTest::newRow((label + "-search").constData()) << int(kind) << true;
  }
}

void TestTodoViewWindow::smartQuickAdd() {
  QFETCH(int, kind);
  QFETCH(bool, filtered);
  createArea();
  QVERIFY(openNote(QStringLiteral("smart.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  QVERIFY(selectView(window, static_cast<TodoViewKind>(kind)));
  auto *controller = window->getController();
  const auto today = controller->getProjection().m_today;
  auto *destination = control<QToolButton>(window, "todoSelectList");
  QVERIFY(destination && destination->isVisible());
  QVERIFY(chooseQuickAddList(window, QStringLiteral("id:personal")));
  if (filtered) {
    const auto before = window->getLatestContent();
    auto *search = control<QLineEdit>(window, "todoSearch");
    QVERIFY(typeText(search, QStringLiteral("no-match")));
    QVERIFY(destination->isHidden());
    QVERIFY(control<QLineEdit>(window, "todoAddTask")->isHidden());
    QVERIFY(control<QToolButton>(window, "todoAddDueDate")->isHidden());
    QVERIFY(!control<QPushButton>(window, "todoAddButton"));
    QCOMPARE(window->getLatestContent(), before);
    search->clear();
    QVERIFY(destination->isVisible());
  }
  if (kind == int(TodoViewKind::Planned)) {
    auto *due = control<QToolButton>(window, "todoAddDueDate");
    QVERIFY(due);
    QVERIFY(due->toolTip().contains(QLocale().toString(today, QLocale::ShortFormat)));
    QVERIFY(quickAdd(window, QStringLiteral("Default planned addition")));
    const auto *defaultAddedList =
        controller->getDocument().findList(QStringLiteral("id:personal"));
    QVERIFY(defaultAddedList && defaultAddedList->m_items.size() == 2);
    QCOMPARE(defaultAddedList->m_items.last().m_fields.m_title,
             QStringLiteral("Default planned addition"));
    QCOMPARE(defaultAddedList->m_items.last().m_fields.m_due, today);
    QVERIFY(taskTitles(window).contains(QStringLiteral("Default planned addition")));
    window->undo();
    QCOMPARE(controller->getDocument().findList(QStringLiteral("id:personal"))->m_items.size(), 1);
    QVERIFY(chooseQuickAddList(window, QStringLiteral("id:personal")));
    QVERIFY(chooseButtonMenu(due, "todoAddDueNextWeekAction"));
  }
  QVERIFY(quickAdd(window, QStringLiteral("Smart addition")));
  const auto *list = controller->getDocument().findList(QStringLiteral("id:personal"));
  QVERIFY(list && list->m_items.size() == 2);
  const auto fields = list->m_items.last().m_fields;
  QCOMPARE(fields.m_title, QStringLiteral("Smart addition"));
  QCOMPARE(fields.m_important, kind == int(TodoViewKind::Important));
  QCOMPARE(fields.m_myDay, kind == int(TodoViewKind::MyDay) ? today : QDate());
  QCOMPARE(fields.m_due, kind == int(TodoViewKind::Planned) ? today.addDays(7) : QDate());
  QVERIFY(fields.m_tags.isEmpty());
  QVERIFY(taskTitles(window).contains(QStringLiteral("Smart addition")));
  window->undo();
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:personal"))->m_items.size(), 1);
}

void TestTodoViewWindow::myDayQuickAddBeforeTimer() {
  createArea();
  QVERIFY(openNote(QStringLiteral("midnight-add.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *controller = window->getController();
  const auto today = QDate::currentDate();
  const auto yesterday = today.addDays(-1);
  auto fields = controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
  fields.m_myDay = yesterday;
  QVERIFY(controller->updateTask(QStringLiteral("id:alpha"), fields));
  fields = controller->getDocument().findItem(QStringLiteral("id:beta"))->m_fields;
  fields.m_myDay = today;
  QVERIFY(controller->updateTask(QStringLiteral("id:beta"), fields));
  QVERIFY(selectView(window, TodoViewKind::MyDay));
  QVERIFY(chooseQuickAddList(window, QStringLiteral("id:personal")));
  auto *add = control<QLineEdit>(window, "todoAddTask");
  QVERIFY(add && typeText(add, QStringLiteral("After midnight")));
  // Leave focus in quick-add, with yesterday's projection and no timer delivery.
  controller->setToday(yesterday);
  const auto before = window->getLatestContent();
  QTest::keyClick(add, Qt::Key_Return);
  const auto *list = controller->getDocument().findList(QStringLiteral("id:personal"));
  QVERIFY(list && list->m_items.size() == 2);
  const auto &added = list->m_items.last();
  QCOMPARE(added.m_fields.m_title, QStringLiteral("After midnight"));
  QCOMPARE(added.m_fields.m_myDay, today);
  QCOMPARE(controller->getProjection().m_today, today);
  QCOMPARE(controller->getProjection().m_view, TodoViewKind::MyDay);
  QCOMPARE(controller->getSelectedItemKey(), added.m_key);
  QCOMPARE(taskTitles(window),
           QStringList({QStringLiteral("Beta"), QStringLiteral("After midnight")}));
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_myDay,
           yesterday);
  window->undo();
  QCOMPARE(window->getLatestContent(), before);
  QCOMPARE(taskTitles(window), QStringList{QStringLiteral("Beta")});
}

void TestTodoViewWindow::plannedQuickAddBeforeTimer() {
  createArea();
  QVERIFY(openNote(QStringLiteral("midnight-planned.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *controller = window->getController();
  const auto today = QDate::currentDate();
  const auto yesterday = today.addDays(-1);
  QVERIFY(selectView(window, TodoViewKind::Planned));
  QVERIFY(chooseQuickAddList(window, QStringLiteral("id:personal")));
  auto *add = control<QLineEdit>(window, "todoAddTask");
  auto *due = control<QToolButton>(window, "todoAddDueDate");
  QVERIFY(add && due && typeText(add, QStringLiteral("After midnight planned")));
  // Leave focus in quick-add, with yesterday's projection and no timer delivery.
  controller->setToday(yesterday);
  QVERIFY(due->toolTip().contains(QLocale().toString(yesterday, QLocale::ShortFormat)));
  const auto before = window->getLatestContent();
  QTest::keyClick(add, Qt::Key_Return);
  const auto *list = controller->getDocument().findList(QStringLiteral("id:personal"));
  QVERIFY(list && list->m_items.size() == 2);
  const auto &added = list->m_items.last();
  QCOMPARE(added.m_fields.m_title, QStringLiteral("After midnight planned"));
  QCOMPARE(added.m_fields.m_due, today);
  QCOMPARE(controller->getProjection().m_today, today);
  QCOMPARE(controller->getProjection().m_view, TodoViewKind::Planned);
  QCOMPARE(controller->getSelectedItemKey(), added.m_key);
  QVERIFY(due->toolTip().contains(QLocale().toString(today, QLocale::ShortFormat)));
  window->undo();
  QCOMPARE(window->getLatestContent(), before);
}

void TestTodoViewWindow::myDayActionsBeforeTimer_data() {
  QTest::addColumn<int>("controlPart");
  QTest::addColumn<bool>("included");
  const char *names[] = {"details", "row", "shortcut", "menu"};
  for (int controlPart = 0; controlPart < 4; ++controlPart) {
    for (bool included : {false, true}) {
      const auto name = QByteArray(names[controlPart]) + (included ? "-remove" : "-add");
      QTest::newRow(name.constData()) << controlPart << included;
    }
  }
}

void TestTodoViewWindow::myDayActionsBeforeTimer() {
  QFETCH(int, controlPart);
  QFETCH(bool, included);
  createArea();
  QVERIFY(openNote(QStringLiteral("midnight-actions.todo")).isValid());
  auto *window = current();
  const auto key = QStringLiteral("id:alpha");
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")) &&
          openTask(window, key));
  auto *controller = window->getController();
  const auto today = QDate::currentDate();
  const auto yesterday = today.addDays(-1);
  auto fields = controller->getDocument().findItem(key)->m_fields;
  fields.m_myDay = included ? yesterday : yesterday.addDays(-1);
  QVERIFY(controller->updateTask(key, fields));
  auto *tasks = control<TodoTaskView>(window, "todoTasks");
  auto *day = control<QToolButton>(window, "todoMyDay");
  QVERIFY(tasks && day && activate(tasks));
  controller->setToday(yesterday);
  const auto before = window->getLatestContent();
  QPointer<QMenu> menu;
  const auto closeMenu = qScopeGuard([&] {
    if (menu)
      menu->close();
  });
  if (controlPart == 0) {
    day->click();
  } else if (controlPart == 1) {
    auto *model = controller->getTaskModel();
    const auto index = model->index(model->rowForKey(key));
    QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier,
                      taskControlPoint(tasks, index, TaskControl::MyDay));
  } else if (controlPart == 2) {
    QTest::keyClick(tasks, Qt::Key_T, Qt::ControlModifier);
  } else {
    menu = openTaskMenu(window, key);
    QVERIFY(menu);
    auto *action = control<QAction>(menu, "todoToggleMyDayAction");
    QVERIFY(action);
    QCOMPARE(controller->getProjection().m_today, yesterday);
    action->trigger();
  }
  QCOMPARE(controller->getDocument().findItem(key)->m_fields.m_myDay, included ? QDate() : today);
  QCOMPARE(controller->getProjection().m_today, today);
  QCOMPARE(controller->getSelectedItemKey(), key);
  const auto index = controller->getTaskModel()->index(controller->getTaskModel()->rowForKey(key));
  QCOMPARE(index.data(TodoTaskModel::InMyDayRole).toBool(), !included);
  QCOMPARE(day->isChecked(), !included);
  if (menu)
    menu->close();
  window->undo();
  QCOMPARE(window->getLatestContent(), before);
}

void TestTodoViewWindow::nativeTypingSharesSourceUndo() {
  createArea();
  const QByteArray source = "# Default\n\n## Tasks\n\n- [ ] Original\n";
  QVERIFY(openNote(QStringLiteral("history.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *controller = window->getController();
  const auto oldKey = controller->getDocument().m_lists.first().m_items.first().m_key;
  QVERIFY(oldKey.startsWith(QLatin1String("source:")));
  QVERIFY(openTask(window, oldKey));
  auto *title = control<QLineEdit>(window, "todoTitle");
  QVERIFY(typeText(title, QStringLiteral("Typed title")));
  QCOMPARE(title->cursorPosition(), int(QStringLiteral("Typed title").size()));
  const auto key = controller->getSelectedItemKey();
  QVERIFY(key.startsWith(QLatin1String("id:")));
  QCOMPARE(controller->getDocument().findItem(key)->m_fields.m_title,
           QStringLiteral("Typed title"));
  const auto typed = window->getLatestContent();
  QVERIFY(typed.contains(QLatin1String("todo-item:")));
  QTest::keyClick(title, Qt::Key_Z, Qt::ControlModifier);
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QCOMPARE(title->text(), QStringLiteral("Original"));
  QVERIFY(title->hasFocus());
  pressRedoShortcut(title);
  QCOMPARE(window->getLatestContent(), typed);
  QCOMPARE(title->text(), QStringLiteral("Typed title"));
  // Focus changes delimit typing even when the owner and field are unchanged.
  auto *search = control<QLineEdit>(window, "todoSearch");
  QVERIFY(search && activate(search));
  QVERIFY(typeText(title, QStringLiteral("Separate typing group")));
  window->undo();
  QCOMPARE(window->getLatestContent(), typed);
  QCOMPARE(title->text(), QStringLiteral("Typed title"));
  // Existing titles may be transiently empty without deleting the task.
  QVERIFY(activate(search));
  QVERIFY(activate(title));
  title->selectAll();
  QTest::keyClick(title, Qt::Key_Backspace);
  QVERIFY(controller->getDocument().isValid());
  QVERIFY(controller->getDocument().findItem(key)->m_fields.m_title.isEmpty());
  window->undo();
  QCOMPARE(window->getLatestContent(), typed);
  auto *important = control<QToolButton>(window, "todoImportant");
  QVERIFY(important && activate(important));
  QTest::keyClick(important, Qt::Key_Space);
  QVERIFY(controller->getDocument().findItem(key)->m_fields.m_important);
  const auto starred = window->getLatestContent();
  QTest::keyClick(important, Qt::Key_Z, Qt::ControlModifier);
  QCOMPARE(window->getLatestContent(), typed);
  pressRedoShortcut(important);
  QCOMPARE(window->getLatestContent(), starred);
  QCOMPARE(controller->getSelectedItemKey(), key);
  QVERIFY(openTask(window, key));
  QVERIFY(activate(title));
  QVERIFY(chooseMenu(title, title->rect().center(), QStringLiteral("Undo")));
  QCOMPARE(window->getLatestContent(), typed);
  QVERIFY(title->hasFocus());
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), source);
}

void TestTodoViewWindow::completionCheckmarkContrast() {
  qApp->setStyleSheet(m_theme->fetchQtStyleSheet());
  connect(m_theme.get(), &ThemeService::themeChanged, this,
          [this]() { qApp->setStyleSheet(m_theme->fetchQtStyleSheet()); });
  createArea();
  QVERIFY(openNote(QStringLiteral("checkmark.todo")).isValid());
  auto *window = current();
  const auto key = QStringLiteral("id:alpha");
  QVERIFY(window && openTask(window, key));
  auto *checked = control<QCheckBox>(window, "todoChecked");
  auto *title = control<QLineEdit>(window, "todoTitle");
  auto *details = control<QWidget>(window, "todoDetails");
  QVERIFY(checked && title && details);
  const auto source = window->getLatestContent();
  const auto luminance = [](const QColor &p_color) {
    const auto linear = [](double p_value) {
      return p_value <= 0.04045 ? p_value / 12.92 : std::pow((p_value + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(p_color.redF()) + 0.7152 * linear(p_color.greenF()) +
           0.0722 * linear(p_color.blueF());
  };
  for (const auto &theme :
       {QStringLiteral("pure"), QStringLiteral("everforest-dark"), QStringLiteral("native")}) {
    m_theme->switchTheme(theme);
    QVERIFY(activate(title));
    movePointer(title, title->rect().center());
    // Composite the transparent checkbox over its actual themed parent, not an isolated grab.
    const auto background = details->grab().toImage();
    const auto center = checked->mapTo(details, checked->rect().center());
    const qreal scale = background.devicePixelRatio();
    const auto backgroundColor =
        background.pixelColor(qRound(center.x() * scale), qRound(center.y() * scale));
    const auto originalPalette = checked->palette();
    auto palette = originalPalette;
    // A native/stylesheet palette can provide no usable highlight contrast.
    palette.setColor(QPalette::Highlight, backgroundColor);
    palette.setColor(QPalette::HighlightedText, backgroundColor);
    checked->setPalette(palette);
    const auto uncheckedImage = details->grab().toImage();
    QTest::mouseClick(checked, Qt::LeftButton);
    QVERIFY(window->getController()->getDocument().findItem(key)->m_fields.m_checked);
    QVERIFY(activate(title));
    movePointer(title, title->rect().center());
    const auto checkedImage = details->grab().toImage();
    // Only the center quarter: the outline and outer keyboard focus ring cannot satisfy this.
    const int radius = qMin(checked->width(), checked->height()) / 8;
    const QRect interior(qRound((center.x() - radius) * scale),
                         qRound((center.y() - radius) * scale), qRound(2 * radius * scale),
                         qRound(2 * radius * scale));
    double contrast = 1;
    for (int y = interior.top(); y <= interior.bottom(); ++y) {
      for (int x = interior.left(); x <= interior.right(); ++x) {
        const auto before = luminance(uncheckedImage.pixelColor(x, y));
        const auto after = luminance(checkedImage.pixelColor(x, y));
        contrast = qMax(contrast, (qMax(before, after) + 0.05) / (qMin(before, after) + 0.05));
      }
    }
    QVERIFY2(contrast >= 4.5,
             qPrintable(QStringLiteral("%1 checkmark contrast: %2").arg(theme).arg(contrast)));
    window->undo();
    QVERIFY(!window->getController()->getDocument().findItem(key)->m_fields.m_checked);
    QCOMPARE(window->getLatestContent(), source);
    checked->setPalette(originalPalette);
  }
}

void TestTodoViewWindow::selectedTaskTitleContrast() {
  auto palette =
      QJsonDocument::fromJson(
          readBytes(QStringLiteral(VNOTE_SRC_DIR "/data/extra/themes/pure/palette.json")))
          .object();
  QVERIFY(!palette.isEmpty());
  auto metadata = palette.value(QStringLiteral("metadata")).toObject();
  metadata.insert(QStringLiteral("backfill-system-palette"), false);
  palette.insert(QStringLiteral("metadata"), metadata);
  const auto themeRoot = m_directory->filePath(QStringLiteral("selection-theme"));
  const auto themeFolder = themeRoot + QStringLiteral("/themes/contrast");
  QVERIFY(QDir().mkpath(themeFolder));
  const auto writeSelectionColors = [&](const QColor &p_foreground, const QColor &p_background) {
    auto base = palette.value(QStringLiteral("base")).toObject();
    auto content = base.value(QStringLiteral("content")).toObject();
    auto selected = content.value(QStringLiteral("selected")).toObject();
    selected.insert(QStringLiteral("active"),
                    QJsonObject{{QStringLiteral("fg"), p_foreground.name()},
                                {QStringLiteral("bg"), p_background.name()}});
    content.insert(QStringLiteral("selected"), selected);
    base.insert(QStringLiteral("content"), content);
    palette.insert(QStringLiteral("base"), base);
    return writeBytes(themeFolder + QStringLiteral("/palette.json"),
                      QJsonDocument(palette).toJson());
  };
  struct SelectionColors {
    QColor foreground;
    QColor background;
    QColor expected;
  };
  const SelectionColors colors[] = {
      {Qt::white, QColor(48, 140, 198), Qt::black},
      {QColor(51, 51, 51), QColor(34, 34, 34), Qt::white},
      {QColor(34, 34, 34), QColor(238, 238, 238), QColor(34, 34, 34)},
      {QColor(238, 238, 238), QColor(51, 51, 51), QColor(238, 238, 238)}};
  QVERIFY(writeSelectionColors(colors[0].foreground, colors[0].background));
  ThemeServiceConfig config;
  config.themeName = QStringLiteral("contrast");
  config.appDataPath = themeRoot;
  ThemeService theme(config);
  ServiceLocator services;
  services.registerService(&theme);
  TodoTaskModel model(services);
  TodoProjection projection;
  projection.m_view = TodoViewKind::All;
  model.setSnapshot(TodoDocument::parse(QString::fromUtf8(c_source)), projection, true, 1);
  TodoTaskView tasks(services);
  tasks.setModel(&model);
  // Large glyph interiors let us check the exact ink as well as its raster contrast.
  auto font = tasks.font();
  font.setPixelSize(24);
  tasks.setFont(font);
  tasks.resize(600, 180);
  tasks.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tasks));
  QVERIFY(activate(&tasks));
  const auto index = model.index(model.rowForKey(QStringLiteral("id:alpha")));
  QVERIFY(index.isValid());
  tasks.setCurrentIndex(index);
  tasks.scrollTo(index);
  for (const auto &pair : colors) {
    // The first pair exercises construction; subsequent pairs exercise cache refresh.
    if (&pair != &colors[0]) {
      QVERIFY(writeSelectionColors(pair.foreground, pair.background));
      theme.refreshCurrentTheme();
    }
    QCOMPARE(
        QColor(theme.paletteColor(QStringLiteral("widgets#qlistview#item#selected#active#fg"))),
        pair.foreground);
    QCOMPARE(
        QColor(theme.paletteColor(QStringLiteral("widgets#qlistview#item#selected#active#bg"))),
        pair.background);
    if (pair.foreground != pair.expected) {
      QVERIFY(colorContrast(pair.foreground, pair.background) < 4.5);
    } else {
      QVERIFY(colorContrast(pair.foreground, pair.background) >= 4.5);
    }
    SelectedTitleSample sample;
    QTRY_VERIFY2((sample = selectedTitleSample(&tasks, index)).contrast >= 4.5,
                 qPrintable(sample.description()));
    QCOMPARE(sample.background, pair.background);
    QCOMPARE(sample.foreground, pair.expected);
  }
}

void TestTodoViewWindow::immediateNotesDatesAndSteps() {
  createArea();
  auto source = c_source;
  source.replace("[\"work\"]", "[\"work\",\"WORK\",\" spaced \" ]");
  QVERIFY(openNote(QStringLiteral("details.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window && openTask(window, QStringLiteral("id:alpha")));
  auto *controller = window->getController();
  const auto fields = [&] {
    return controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
  };
  QCOMPARE(fields().m_tags, QStringList({QStringLiteral("work"), QStringLiteral("WORK"),
                                         QStringLiteral(" spaced ")}));
  auto *note = control<SimpleMarkdownEditor>(window, "todoNote");
  QVERIFY(note);
  QVERIFY(!note->document()->isUndoRedoEnabled());
  QVERIFY(activate(note->getTextEdit()));
  QString markdown = QStringLiteral("**Q4** and [proposal](proposal.md)\n\n- [ ] Note checklist");
  replaceDocument(note, markdown);
  QTRY_COMPARE(fields().m_note, markdown);
  QTest::keyClicks(note->getTextEdit(), " while typing");
  markdown += QStringLiteral(" while typing");
  QCOMPARE(fields().m_note, markdown);
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_steps.size(), 2);
  QCOMPARE(fields().m_tags.size(), 3); // Unrelated edits do not canonicalize imported tags.
  QVERIFY(window->getLatestContent().contains(QLatin1String("  > - [ ] Note checklist")));
  const int caret = note->getTextEdit()->textCursor().position();
  QCoreApplication::processEvents();
  QCOMPARE(note->getTextEdit()->textCursor().position(), caret);
  QVERIFY(note->getTextEdit()->hasFocus());
  QTest::keyClick(note->getTextEdit(), Qt::Key_Z, Qt::ControlModifier);
  QCOMPARE(fields().m_note, QStringLiteral("Existing **note**"));
  QCOMPARE(note->toPlainText(), QStringLiteral("Existing **note**"));
  QVERIFY(note->getTextEdit()->hasFocus());
  pressRedoShortcut(note->getTextEdit());
  QCOMPARE(fields().m_note, markdown);
  auto *due = control<QPushButton>(window, "todoDue");
  auto *myDay = control<QToolButton>(window, "todoMyDay");
  QVERIFY(due && myDay);
  QVERIFY(chooseButtonMenu(due, "todoDueTomorrowAction"));
  QCOMPARE(fields().m_due, controller->getProjection().m_today.addDays(1));
  myDay->click();
  QCOMPARE(fields().m_myDay, controller->getProjection().m_today);
  QVERIFY(chooseButtonMenu(due, "todoClearDueAction"));
  QVERIFY(!fields().m_due.isValid());
  QCOMPARE(fields().m_myDay, controller->getProjection().m_today);
  auto *addStep = control<QLineEdit>(window, "todoAddStep");
  QVERIFY(typeText(addStep, QStringLiteral("Third step")));
  QTest::keyClick(addStep, Qt::Key_Return);
  auto *steps = control<QWidget>(window, "todoSteps");
  QVERIFY(steps);
  auto *stepTitle = control<QLineEdit>(steps, "todoStepTitle_2");
  auto *stepChecked = control<QCheckBox>(steps, "todoStepChecked_2");
  QVERIFY(stepTitle && stepChecked);
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_steps.size(), 3);
  QVERIFY(typeText(stepTitle, QStringLiteral("Renamed step")));
  stepChecked->setChecked(true);
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_steps.last().m_title,
           QStringLiteral("Renamed step"));
  QVERIFY(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_steps.last().m_checked);
  QVERIFY(!fields().m_checked);
  QVERIFY(chooseButtonMenu(control<QToolButton>(steps, "todoStepMore_2"), "todoDeleteStepAction"));
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_steps.size(), 2);
  window->undo();
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_steps.size(), 3);
  QCOMPARE(fields().m_tags, QStringList({QStringLiteral("work"), QStringLiteral("WORK"),
                                         QStringLiteral(" spaced ")}));
}

void TestTodoViewWindow::inlineStepTypingAndActions() {
  createArea();
  QVERIFY(openNote(QStringLiteral("inline-steps.todo")).isValid());
  auto *window = current();
  const auto key = QStringLiteral("id:alpha");
  QVERIFY(window && openTask(window, key));
  auto *controller = window->getController();
  const auto original = window->getLatestContent();
  QPointer<QLineEdit> title = control<QLineEdit>(window, "todoStepTitle_1");
  auto *completedTitle = control<QLineEdit>(window, "todoStepTitle_0");
  QVERIFY(completedTitle && completedTitle->font().strikeOut());
  QVERIFY(title && !title->font().strikeOut());
  QVERIFY(typeText(title, QStringLiteral("Typed inline step")));
  QCOMPARE(control<QLineEdit>(window, "todoStepTitle_1"), title.data());
  QCOMPARE(title->cursorPosition(), int(QStringLiteral("Typed inline step").size()));
  QVERIFY(title->hasFocus());
  QCOMPARE(controller->getDocument().findItem(key)->m_steps[1].m_title,
           QStringLiteral("Typed inline step"));
  const auto typed = window->getLatestContent();
  QTest::keyClick(title, Qt::Key_Z, Qt::ControlModifier);
  QCOMPARE(window->getLatestContent(), original);
  QVERIFY(title && title->hasFocus());
  QCOMPARE(title->text(), QStringLiteral("Second step"));
  pressRedoShortcut(title);
  QCOMPARE(window->getLatestContent(), typed);
  QVERIFY(activate(control<QLineEdit>(window, "todoTitle")));
  QVERIFY(typeText(title, QStringLiteral("Separate typing group")));
  window->undo();
  QCOMPARE(window->getLatestContent(), typed);

  QVERIFY(chooseButtonMenu(control<QToolButton>(window, "todoStepMore_1"),
                           "todoToggleStepCompletedAction"));
  QVERIFY(controller->getDocument().findItem(key)->m_steps[1].m_checked);
  QVERIFY(title && title->font().strikeOut());
  window->undo();
  QVERIFY(title && !title->font().strikeOut());
  window->redo();
  QVERIFY(title && title->font().strikeOut());
  QVERIFY(!controller->getDocument().findItem(key)->m_fields.m_checked);
  auto *more = control<QToolButton>(window, "todoStepMore_1");
  QVERIFY(more && activate(more));
  QTest::mouseClick(more, Qt::LeftButton);
  QTRY_VERIFY(qobject_cast<QMenu *>(QApplication::activePopupWidget()));
  auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  auto *promote = control<QAction>(menu, "todoPromoteStepAction");
  QVERIFY(!promote || !promote->isEnabled());
  QVERIFY(chooseOpenMenu("todoToggleStepCompletedAction"));
  QVERIFY(!controller->getDocument().findItem(key)->m_steps[1].m_checked);
  QVERIFY(title && !title->font().strikeOut());
  QCOMPARE(window->getLatestContent(), typed);

  QVERIFY(chooseButtonMenu(control<QToolButton>(window, "todoStepMore_0"), "todoDeleteStepAction"));
  QCOMPARE(controller->getDocument().findItem(key)->m_steps.size(), 1);
  QCOMPARE(controller->getDocument().findItem(key)->m_steps[0].m_title,
           QStringLiteral("Typed inline step"));
  window->undo();
  QCOMPARE(window->getLatestContent(), typed);

  const auto parentFields = controller->getDocument().findItem(key)->m_fields;
  const auto taskCount =
      controller->getDocument().findList(QStringLiteral("id:work"))->m_items.size();
  QVERIFY(
      chooseButtonMenu(control<QToolButton>(window, "todoStepMore_1"), "todoPromoteStepAction"));
  const auto *parent = controller->getDocument().findItem(key);
  QVERIFY(parent);
  QCOMPARE(parent->m_steps.size(), 1);
  QCOMPARE(parent->m_steps[0].m_title, QStringLiteral("First step"));
  QCOMPARE(parent->m_fields.m_note, parentFields.m_note);
  QCOMPARE(parent->m_fields.m_tags, parentFields.m_tags);
  QCOMPARE(controller->getSelectedItemKey(), key);
  const auto *list = controller->getDocument().findList(QStringLiteral("id:work"));
  QCOMPARE(list->m_items.size(), taskCount + 1);
  const auto &promoted = list->m_items.last();
  QCOMPARE(promoted.m_fields.m_title, QStringLiteral("Typed inline step"));
  QVERIFY(!promoted.m_id.isEmpty() && promoted.m_id != parent->m_id);
  QVERIFY(promoted.m_createdAt.isValid());
  QVERIFY(!promoted.m_fields.m_checked && !promoted.m_fields.m_important);
  QVERIFY(!promoted.m_fields.m_due.isValid() && !promoted.m_fields.m_myDay.isValid());
  QVERIFY(promoted.m_fields.m_note.isEmpty() && promoted.m_fields.m_tags.isEmpty());
  QVERIFY(promoted.m_steps.isEmpty());
  const auto promotedSource = window->getLatestContent();
  window->undo();
  QCOMPARE(window->getLatestContent(), typed);
  window->redo();
  QCOMPARE(window->getLatestContent(), promotedSource);
  QCOMPARE(controller->getSelectedItemKey(), key);
}

void TestTodoViewWindow::dueDateMenuAndPicker() {
  createArea();
  QVERIFY(openNote(QStringLiteral("due-picker.todo")).isValid());
  auto *window = current();
  QVERIFY(window && openTask(window, QStringLiteral("id:alpha")));
  auto *controller = window->getController();
  const auto dueDate = [&] {
    return controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_due;
  };
  auto *due = control<QPushButton>(window, "todoDue");
  QVERIFY(due);
  const auto original = window->getLatestContent();
  const QDate today(2040, 2, 28);
  controller->setToday(today);
  const char *presets[] = {"todoDueTodayAction", "todoDueTomorrowAction", "todoDueNextWeekAction"};
  const int offsets[] = {0, 1, 7};
  for (int i = 0; i < 3; ++i) {
    QVERIFY(chooseButtonMenu(due, presets[i]));
    QCOMPARE(dueDate(), today.addDays(offsets[i]));
    window->undo();
    QCOMPARE(window->getLatestContent(), original);
  }
  const auto verifyDueMenu = [&](const char *p_expectedChecked, bool p_expectRemove) {
    QVERIFY(activate(due));
    QTest::mouseClick(due, Qt::LeftButton);
    QTRY_VERIFY(qobject_cast<QMenu *>(QApplication::activePopupWidget()));
    QPointer<QMenu> menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    const auto closeMenu = qScopeGuard([&] {
      if (menu) {
        menu->close();
      }
    });
    QVERIFY(menu && menu->objectName() == QLatin1String("todoDueMenu"));
    const auto actions = menu->actions();
    QVERIFY(actions.size() >= 5);
    QCOMPARE(actions[0]->objectName(), QStringLiteral("todoDueTodayAction"));
    QCOMPARE(actions[1]->objectName(), QStringLiteral("todoDueTomorrowAction"));
    QCOMPARE(actions[2]->objectName(), QStringLiteral("todoDueNextWeekAction"));
    QVERIFY(actions[3]->isSeparator());
    QCOMPARE(actions[4]->objectName(), QStringLiteral("todoPickDueDateAction"));
    QVERIFY(!actions[4]->isCheckable());
    auto *group = actions[0]->actionGroup();
    QVERIFY(group && group->exclusionPolicy() == QActionGroup::ExclusionPolicy::Exclusive);
    for (int i = 0; i < 3; ++i) {
      QVERIFY(actions[i]->isCheckable());
      QCOMPARE(actions[i]->actionGroup(), group);
      const bool expected =
          p_expectedChecked && actions[i]->objectName() == QLatin1String(p_expectedChecked);
      QCOMPARE(actions[i]->isChecked(), expected);
    }
    auto *clear = control<QAction>(menu, "todoClearDueAction");
    QCOMPARE(clear != nullptr, p_expectRemove);
    if (clear) {
      QVERIFY(!clear->isCheckable());
      QCOMPARE(clear->actionGroup(), nullptr);
    }
    QTest::keyClick(menu, Qt::Key_Escape);
  };
  verifyDueMenu(nullptr, false);
  controller->setToday(today.addDays(1));
  QVERIFY(chooseButtonMenu(due, "todoDueTodayAction"));
  QCOMPARE(dueDate(), today.addDays(1));
  verifyDueMenu("todoDueTodayAction", true);
  QVERIFY(chooseButtonMenu(due, "todoClearDueAction"));
  QVERIFY(!dueDate().isValid());
  verifyDueMenu(nullptr, false);
  window->undo();
  window->undo();
  QCOMPARE(window->getLatestContent(), original);

  const auto openPicker = [&]() -> QDialog * {
    if (!chooseButtonMenu(due, "todoPickDueDateAction"))
      return nullptr;
    if (!QTest::qWaitFor([] {
          auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
          return dialog && dialog->objectName() == QLatin1String("todoDueDateDialog");
        }))
      return nullptr;
    return qobject_cast<QDialog *>(QApplication::activeModalWidget());
  };
  QPointer<QDialog> dialog = openPicker();
  const auto closePicker = qScopeGuard([&] {
    if (dialog)
      dialog->reject();
  });
  QVERIFY(dialog);
  auto *calendar = control<QCalendarWidget>(dialog, "todoDueCalendar");
  auto *cancel = control<QPushButton>(dialog, "todoDueDateCancel");
  QVERIFY(calendar && cancel);
  QCOMPARE(calendar->selectedDate(), today.addDays(1));
  const QDate picked(2041, 12, 31);
  calendar->setSelectedDate(picked);
  QCOMPARE(window->getLatestContent(), original);
  const auto undoSteps = window->getSourceDocument()->availableUndoSteps();
  QTest::mouseClick(cancel, Qt::LeftButton);
  QTRY_VERIFY(!dialog || !dialog->isVisible());
  QCOMPARE(window->getLatestContent(), original);
  QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);

  dialog = openPicker();
  QVERIFY(dialog);
  calendar = control<QCalendarWidget>(dialog, "todoDueCalendar");
  auto *accept = control<QPushButton>(dialog, "todoDueDateAccept");
  QVERIFY(calendar && accept);
  calendar->setSelectedDate(picked);
  QCOMPARE(window->getLatestContent(), original);
  QTest::mouseClick(accept, Qt::LeftButton);
  QTRY_VERIFY(!dialog || !dialog->isVisible());
  QCOMPARE(dueDate(), picked);
  verifyDueMenu(nullptr, true);
  const auto dated = window->getLatestContent();
  window->undo();
  QCOMPARE(window->getLatestContent(), original);
  window->redo();
  QCOMPARE(window->getLatestContent(), dated);

  dialog = openPicker();
  QVERIFY(dialog);
  calendar = control<QCalendarWidget>(dialog, "todoDueCalendar");
  cancel = control<QPushButton>(dialog, "todoDueDateCancel");
  QVERIFY(calendar && cancel);
  QCOMPARE(calendar->selectedDate(), picked);
  calendar->setSelectedDate(picked.addDays(10));
  QTest::mouseClick(cancel, Qt::LeftButton);
  QTRY_VERIFY(!dialog || !dialog->isVisible());
  QCOMPARE(window->getLatestContent(), dated);
  QVERIFY(chooseButtonMenu(due, "todoClearDueAction"));
  QVERIFY(!dueDate().isValid());
  window->undo();
  QCOMPARE(window->getLatestContent(), dated);
}

void TestTodoViewWindow::detailsGesturesRejectStaleOwner() {
  createArea();
  const auto filename = QStringLiteral("stale-details.todo");
  QVERIFY(openNote(filename).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *controller = window->getController();
  // Reuse the isolated profile; each scenario restores its source and editability.
  for (const char *name :
       {"todoToggleStepCompletedAction", "todoPromoteStepAction", "todoDeleteStepAction",
        "todoDueTomorrowAction", "todoPickDueDateAction"}) {
    const auto actionName = QString::fromLatin1(name);
    for (int change = 0; change < 4; ++change) {
      qInfo() << "Stale details gesture:" << actionName << "transition:" << change;
      QVERIFY(openTask(window, QStringLiteral("id:alpha")));
      const bool picker = actionName == QLatin1String("todoPickDueDateAction");
      const bool step = actionName.contains(QLatin1String("Step"));
      QPointer<QAction> action;
      QPointer<QMenu> menu;
      QPointer<QDialog> dialog;
      const auto closePopup = qScopeGuard([&] {
        if (dialog)
          dialog->reject();
        if (menu)
          menu->close();
      });
      if (picker) {
        QVERIFY(chooseButtonMenu(control<QPushButton>(window, "todoDue"), "todoPickDueDateAction"));
        QTRY_VERIFY(qobject_cast<QDialog *>(QApplication::activeModalWidget()));
        dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        auto *calendar = control<QCalendarWidget>(dialog, "todoDueCalendar");
        QVERIFY(calendar);
        calendar->setSelectedDate(QDate(2040, 2, 29));
      } else {
        QAbstractButton *button =
            step ? static_cast<QAbstractButton *>(control<QToolButton>(window, "todoStepMore_1"))
                 : static_cast<QAbstractButton *>(control<QPushButton>(window, "todoDue"));
        QVERIFY(button && activate(button));
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY(qobject_cast<QMenu *>(QApplication::activePopupWidget()));
        menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        action = menu->findChild<QAction *>(actionName);
        QVERIFY(action && action->isEnabled());
      }
      auto expected = c_source;
      if (change == 0) {
        expected.replace("Second step", "Foreign replacement step");
        QVERIFY(writeBytes(absolute(filename), expected));
        QVERIFY(window->reload());
      } else if (change == 1) {
        controller->setSelectedItemKey(QStringLiteral("id:beta"));
      } else if (change == 2) {
        window->setMode(ViewWindowMode::Read);
      } else {
        auto fields = controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
        fields.m_title = QStringLiteral("Changed while details gesture was open");
        QVERIFY(controller->updateTask(QStringLiteral("id:alpha"), fields));
        expected = window->getLatestContent().toUtf8();
      }
      const auto undoSteps = window->getSourceDocument()->availableUndoSteps();
      if (picker && dialog) {
        // Even a queued acceptance must not authorize the obsolete gesture.
        dialog->accept();
      } else if (action) {
        action->trigger();
      }
      QCOMPARE(window->getLatestContent().toUtf8(), expected);
      QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);
      QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_steps.size(), 2);
      QVERIFY(!controller->getDocument()
                   .findItem(QStringLiteral("id:alpha"))
                   ->m_fields.m_due.isValid());
      QVERIFY(
          !controller->getDocument().findItem(QStringLiteral("id:beta"))->m_fields.m_due.isValid());
      if (change != 3)
        QVERIFY(!window->isModified());
      if (dialog)
        dialog->reject();
      if (menu)
        menu->close();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      if (change == 0) {
        QVERIFY(writeBytes(absolute(filename), c_source));
        QVERIFY(window->reload());
      } else if (change == 2) {
        window->setMode(ViewWindowMode::Edit);
      } else if (change == 3) {
        window->undo();
      }
      QCOMPARE(window->getLatestContent().toUtf8(), c_source);
      if (change == 3)
        QVERIFY(window->save());
      QCOMPARE(readBytes(absolute(filename)), c_source);
      QVERIFY(!window->isModified());
    }
  }
}

void TestTodoViewWindow::globalSortOrderPersists() {
  createArea();
  const auto firstBuffer = openNote(QStringLiteral("sort-first.todo"));
  QVERIFY(firstBuffer.isValid());
  auto *first = current();
  QVERIFY(first);
  const auto secondBuffer = openNote(QStringLiteral("sort-second.todo"));
  QVERIFY(secondBuffer.isValid());
  auto *second = current();
  QVERIFY(second && second != first);

  const auto checkMenu = [&](TodoViewWindow *p_window, const char *p_checked,
                             bool p_sortCompleted = true) {
    auto *button = control<QPushButton>(p_window, "todoListMore");
    QVERIFY(button && activate(button));
    QTest::mouseClick(button, Qt::LeftButton);
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    QVERIFY(menu);
    auto *sort = control<QAction>(menu, "todoSortByAction");
    QVERIFY(sort && sort->menu());
    auto *sortCompleted = control<QAction>(sort->menu(), "todoSortCompletedByCompletionDateAction");
    QVERIFY(sortCompleted && sortCompleted->isCheckable());
    QCOMPARE(sortCompleted->isChecked(), p_sortCompleted);
    int checked = 0;
    for (auto *action : sort->menu()->actions()) {
      if (action == sortCompleted) {
        continue;
      }
      if (action->isChecked()) {
        ++checked;
        QCOMPARE(action->objectName(), QString::fromLatin1(p_checked));
      }
    }
    QCOMPARE(checked, 1);
    menu->close();
  };
  checkMenu(second, "todoSortManualAction", true);
  QVERIFY(chooseSortMenu(second, "todoSortImportanceAction"));
  QCOMPARE(taskTitles(first).first(), QStringLiteral("Beta"));
  QCOMPARE(taskTitles(second).first(), QStringLiteral("Beta"));
  checkMenu(second, "todoSortImportanceAction");
  QVERIFY(selectView(second, TodoViewKind::List, QStringLiteral("id:personal")));
  checkMenu(second, "todoSortImportanceAction");
  QVERIFY(selectView(second, TodoViewKind::List, QStringLiteral("id:work")));
  QCOMPARE(taskTitles(second).first(), QStringLiteral("Beta"));

  second->setMode(ViewWindowMode::Read);
  QVERIFY(chooseSortMenu(second, "todoSortNameAction"));
  QVERIFY(chooseSortMenu(second, "todoSortNameAction"));
  QCOMPARE(second->getController()->getProjection().m_sort, TodoSortOrder::Title);
  checkMenu(second, "todoSortNameAction");
  QCOMPARE(taskTitles(first).first(), QStringLiteral("Alpha"));
  QVERIFY(chooseSortMenu(second, "todoSortManualAction"));
  second->setMode(ViewWindowMode::Edit);
  QVERIFY(second->getController()->getTaskModel()->isReorderingEnabled());
  checkMenu(second, "todoSortManualAction");
  QVERIFY(chooseSortMenu(second, "todoSortImportanceAction"));
  QVERIFY(chooseSortMenu(second, "todoSortCompletedByCompletionDateAction"));
  QVERIFY(!first->getController()->getProjection().m_sortCompletedByCompletionDate);
  QVERIFY(!second->getController()->getProjection().m_sortCompletedByCompletionDate);
  checkMenu(second, "todoSortImportanceAction", false);
  for (auto *window : {first, second}) {
    QCOMPARE(window->getLatestContent().toUtf8(), c_source);
    QVERIFY(!window->isModified());
    QVERIFY(!window->getSourceDocument()->isUndoAvailable());
  }
  QCOMPARE(readBytes(absolute(QStringLiteral("sort-first.todo"))), c_source);
  QCOMPARE(readBytes(absolute(QStringLiteral("sort-second.todo"))), c_source);
  const auto persistedSort = [&] {
    return m_configCore->getConfigByName(DataLocation::App, "vnotex")
        .value(QStringLiteral("editor"))
        .toObject()
        .value(QStringLiteral("todoEditor"))
        .toObject()
        .value(QStringLiteral("sortOrder"))
        .toString();
  };
  const auto persistedSortCompleted = [&] {
    return m_configCore->getConfigByName(DataLocation::App, "vnotex")
        .value(QStringLiteral("editor"))
        .toObject()
        .value(QStringLiteral("todoEditor"))
        .toObject()
        .value(QStringLiteral("sortCompletedByCompletionDate"))
        .toBool(true);
  };
  QTRY_COMPARE(persistedSort(), QStringLiteral("importance"));
  QTRY_COMPARE(persistedSortCompleted(), false);

  // Rebinding resets the controller projection, but must restore the global preference.
  m_config->getCoreConfig().setAlwaysOpenNotesInNewTabs(false);
  FileOpenSettings settings;
  settings.m_mode = ViewWindowMode::Edit;
  const auto replacement = openNote(QStringLiteral("sort-replacement.todo"), c_source, settings);
  QVERIFY(replacement.isValid());
  QCOMPARE(current(), second);
  QCOMPARE(taskTitles(second).first(), QStringLiteral("Beta"));
  checkMenu(second, "todoSortImportanceAction", false);
  QVERIFY(second->reload());
  QCOMPARE(taskTitles(second).first(), QStringLiteral("Beta"));
  QVERIFY(m_area->getController()->closeViewWindow(second->getViewWindowId(), false));
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QVERIFY(m_buffers->openBuffer(replacement.nodeId()).isValid());
  second = current();
  QVERIFY(second);
  QCOMPARE(taskTitles(second).first(), QStringLiteral("Beta"));
  checkMenu(second, "todoSortImportanceAction", false);
}

void TestTodoViewWindow::filteringSortingAndDayRollover() {
  createArea();
  QVERIFY(openNote(QStringLiteral("filters.todo")).isValid());
  auto *window = current();
  QVERIFY(window && openTask(window, QStringLiteral("id:alpha")));
  auto *controller = window->getController();
  auto alpha = controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
  alpha.m_due = QDate(2026, 11, 13);
  alpha.m_myDay = QDate(2026, 11, 12);
  QVERIFY(controller->updateTask(QStringLiteral("id:alpha"), alpha));
  controller->setToday(QDate(2026, 11, 12));
  const auto before = window->getLatestContent();
  const auto undoSteps = window->getSourceDocument()->availableUndoSteps();
  QVERIFY(selectView(window, TodoViewKind::MyDay));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Alpha")}));
  controller->setToday(QDate(2026, 11, 13));
  QVERIFY(taskTitles(window).isEmpty());
  QVERIFY(selectView(window, TodoViewKind::Planned));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Alpha")}));
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:personal")));
  auto *search = control<QLineEdit>(window, "todoSearch");
  QVERIFY(typeText(search, QStringLiteral("First step")));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Alpha")}));
  QVERIFY(openTask(window, QStringLiteral("id:alpha")));
  QVERIFY(typeText(search, QStringLiteral("Gamma")));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Gamma")}));
  QCOMPARE(controller->getProjection().m_search, QStringLiteral("Gamma"));
  search->clear();
  QCOMPARE(controller->getProjection().m_view, TodoViewKind::List);
  QCOMPARE(controller->getProjection().m_listKey, QStringLiteral("id:personal"));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Gamma")}));
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QVERIFY(typeText(search, QStringLiteral("a")));
  QVERIFY(chooseSortMenu(window, "todoSortImportanceAction"));
  QCOMPARE(taskTitles(window).first(), QStringLiteral("Beta"));
  QVERIFY(!controller->getTaskModel()->isReorderingEnabled());
  QVERIFY(chooseSortMenu(window, "todoSortNameAction"));
  QCOMPARE(taskTitles(window),
           QStringList({QStringLiteral("Alpha"), QStringLiteral("Beta"), QStringLiteral("Gamma")}));
  QVERIFY(chooseSortMenu(window, "todoSortManualAction"));
  QCOMPARE(controller->getProjection().m_sort, TodoSortOrder::Manual);
  search->clear();
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  QVERIFY(controller->getTaskModel()->isReorderingEnabled());
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QVERIFY(typeText(search, QStringLiteral("Alpha")));
  QVERIFY(chooseSortMenu(window, "todoSortMyDayAction"));
  QCOMPARE(controller->getProjection().m_search, QStringLiteral("Alpha"));
  QCOMPARE(controller->getProjection().m_view, TodoViewKind::Tasks);
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Alpha")}));
  QVERIFY(typeText(search, QStringLiteral("Done")));
  auto *model = controller->getTaskModel();
  QCOMPARE(model->getActiveCount(), 0);
  QCOMPARE(model->getCompletedCount(), 1);
  QVERIFY(model->rowCount() > 0);
  const auto section = model->index(0);
  QVERIFY(section.data(TodoTaskModel::SectionRole).toBool());
  auto *tasks = control<QListView>(window, "todoTasks");
  tasks->setCurrentIndex(section);
  QVERIFY(activate(tasks));
  QTest::keyClick(tasks, Qt::Key_Return);
  QTRY_VERIFY(taskTitles(window).contains(QStringLiteral("Done")));
  QVERIFY(typeText(search, QStringLiteral("opaque-metadata-only")));
  QVERIFY(taskTitles(window).isEmpty());
  QCOMPARE(window->getLatestContent(), before);
  QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);
  QTimer *dayTimer = nullptr;
  for (auto *timer : window->findChildren<QTimer *>(QString(), Qt::FindDirectChildrenOnly)) {
    if (timer->interval() == 60000)
      dayTimer = timer;
  }
  QVERIFY(dayTimer && dayTimer->isActive());
  controller->setToday(QDate::currentDate().addDays(-1));
  QVERIFY(QMetaObject::invokeMethod(dayTimer, "timeout", Qt::DirectConnection));
  QCOMPARE(controller->getProjection().m_today, QDate::currentDate());
  window->hide();
  QVERIFY(!dayTimer->isActive());
  controller->setToday(QDate::currentDate().addDays(-1));
  QVERIFY(QMetaObject::invokeMethod(dayTimer, "timeout", Qt::DirectConnection));
  QCOMPARE(controller->getProjection().m_today, QDate::currentDate().addDays(-1));
  window->show();
  QCOMPARE(controller->getProjection().m_today, QDate::currentDate());
  QCOMPARE(window->getLatestContent(), before);
  QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);
}

void TestTodoViewWindow::completedToggleKeepsNativeSelection_data() {
  QTest::addColumn<bool>("readOnly");
  QTest::addColumn<int>("width");
  QTest::newRow("editable-wide") << false << 1000;
  QTest::newRow("editable-narrow") << false << 600;
  QTest::newRow("readonly-wide") << true << 1000;
  QTest::newRow("readonly-narrow") << true << 600;
}

void TestTodoViewWindow::completedToggleKeepsNativeSelection() {
  QFETCH(bool, readOnly);
  QFETCH(int, width);
  createArea();
  QVERIFY(openNote(QStringLiteral("completed-focus.todo")).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  m_area->resize(width, 760);
  auto *controller = window->getController();
  auto *model = controller->getTaskModel();
  auto *tasks = control<QListView>(window, "todoTasks");
  QVERIFY(tasks && activate(tasks));
  controller->setSelectedItemKey(QStringLiteral("id:alpha"));
  if (readOnly)
    window->setMode(ViewWindowMode::Read);
  const auto source = window->getLatestContent();
  const auto selectedTask = controller->getSelectedItemKey();
  const QPersistentModelIndex section(model->index(model->getActiveCount()));
  // Settle mode/model geometry before choosing the pointer's target row.
  QCoreApplication::processEvents();
  tasks->doItemsLayout();
  tasks->scrollTo(section);
  QCoreApplication::processEvents();
  // A stationary QPA pointer need not deliver a move. Enter from a different visible row.
  const auto firstTask = model->index(0);
  QTRY_COMPARE(tasks->indexAt(tasks->visualRect(firstTask).center()), firstTask);
  QTRY_COMPARE(tasks->indexAt(tasks->visualRect(section).center()), QModelIndex(section));
  movePointer(tasks->viewport(), tasks->visualRect(firstTask).center());
  movePointer(tasks->viewport(), tasks->visualRect(section).center());
  QTRY_COMPARE(tasks->viewport()->cursor().shape(), Qt::PointingHandCursor);
  QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier,
                    tasks->visualRect(section).center());
  QVERIFY(controller->getProjection().m_completedExpanded);
  QCOMPARE(tasks->currentIndex(), QModelIndex(section));
  QCOMPARE(tasks->selectionModel()->selectedIndexes(), QModelIndexList{section});
  QVERIFY(tasks->hasFocus());
  for (const auto key : {Qt::Key_Return, Qt::Key_Space, Qt::Key_Enter}) {
    const bool expanded = controller->getProjection().m_completedExpanded;
    QTest::keyClick(tasks, key);
    QCOMPARE(controller->getProjection().m_completedExpanded, !expanded);
    QCOMPARE(tasks->currentIndex(), QModelIndex(section));
    QCOMPARE(tasks->selectionModel()->selectedIndexes(), QModelIndexList{section});
    QCOMPARE(controller->getSelectedItemKey(), selectedTask);
    QVERIFY(tasks->hasFocus());
  }
  QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier,
                    tasks->visualRect(section).center());
  QCOMPARE(tasks->currentIndex(), QModelIndex(section));
  QVERIFY(tasks->hasFocus());
  const auto alpha = model->index(model->rowForKey(QStringLiteral("id:alpha")));
  movePointer(tasks->viewport(), tasks->visualRect(alpha).center());
  QTRY_COMPARE(tasks->viewport()->cursor().shape(), Qt::ArrowCursor);
  movePointer(tasks->viewport(),
              QPoint(tasks->viewport()->width() / 2, tasks->viewport()->height() - 8));
  QTRY_COMPARE(tasks->viewport()->cursor().shape(), Qt::ArrowCursor);
  movePointer(tasks->viewport(), tasks->visualRect(section).center());
  QTRY_COMPARE(tasks->viewport()->cursor().shape(), Qt::PointingHandCursor);
  controller->setSearch(QStringLiteral("Alpha"));
  QTRY_COMPARE(tasks->viewport()->cursor().shape(), Qt::ArrowCursor);
  controller->setSearch({});

  // Back and explicit file navigation still restore their requested task, not the section.
  controller->setCompletedExpanded(true);
  QVERIFY(openTask(window, QStringLiteral("id:done")));
  controller->setCompletedExpanded(false);
  window->getTodoEditor()->closeDetails();
  QCOMPARE(tasks->currentIndex().data(TodoTaskModel::IdRole).toString(), QStringLiteral("id:done"));
  QVERIFY(tasks->hasFocus());
  const auto currentSection = model->index(model->getActiveCount());
  QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier,
                    tasks->visualRect(currentSection).center());
  QVERIFY(!controller->getProjection().m_completedExpanded);
  QCOMPARE(tasks->currentIndex(), currentSection);
  FileOpenSettings navigation;
  navigation.m_cursorOffset = source.indexOf(QStringLiteral("- [x] Done"));
  window->applyFileOpenSettings(navigation);
  QCOMPARE(tasks->currentIndex().data(TodoTaskModel::IdRole).toString(), QStringLiteral("id:done"));
  QVERIFY(tasks->hasFocus());
  QCOMPARE(window->getLatestContent(), source);
  QVERIFY(!window->isModified());
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
}

void TestTodoViewWindow::nativeMoveReorderAndDeletion() {
  createArea();
  QVERIFY(openNote(QStringLiteral("order.todo")).isValid());
  auto *window = current();
  QVERIFY(window && openTask(window, QStringLiteral("id:alpha")));
  auto *controller = window->getController();
  const auto original = *controller->getDocument().findItem(QStringLiteral("id:alpha"));
  QPointer<QMenu> menu = openTaskMenu(window, QStringLiteral("id:alpha"));
  const auto closePopup = qScopeGuard([&] {
    if (menu)
      menu->close();
  });
  QVERIFY(menu);
  // A delayed source layout update must not cancel an unchanged owner.
  QTextCursor sourceCursor(window->getSourceDocument());
  QTextBlockFormat format;
  format.setLeftMargin(12);
  sourceCursor.mergeBlockFormat(format);
  QVERIFY(chooseOpenTaskDestination(QStringLiteral("id:personal")));
  {
    const auto *moved = controller->getDocument().findItem(QStringLiteral("id:alpha"));
    QVERIFY(moved);
    QCOMPARE(moved->m_listKey, QStringLiteral("id:personal"));
    QCOMPARE(moved->m_id, original.m_id);
    QCOMPARE(moved->m_createdAt, original.m_createdAt);
    QCOMPARE(moved->m_properties, original.m_properties);
    QCOMPARE(moved->m_fields.m_title, original.m_fields.m_title);
    QCOMPARE(moved->m_fields.m_checked, original.m_fields.m_checked);
    QCOMPARE(moved->m_fields.m_important, original.m_fields.m_important);
    QCOMPARE(moved->m_fields.m_myDay, original.m_fields.m_myDay);
    QCOMPARE(moved->m_fields.m_due, original.m_fields.m_due);
    QCOMPARE(moved->m_fields.m_tags, original.m_fields.m_tags);
    QCOMPARE(moved->m_fields.m_note, original.m_fields.m_note);
    QCOMPARE(moved->m_steps.size(), original.m_steps.size());
    for (int i = 0; i < original.m_steps.size(); ++i) {
      QCOMPARE(moved->m_steps[i].m_title, original.m_steps[i].m_title);
      QCOMPARE(moved->m_steps[i].m_checked, original.m_steps[i].m_checked);
    }
  }
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:personal")));
  auto *tasks = control<QListView>(window, "todoTasks");
  auto *model = controller->getTaskModel();
  QVERIFY(tasks && model->isReorderingEnabled());
  tasks->setCurrentIndex(model->index(model->rowForKey(QStringLiteral("id:alpha"))));
  QVERIFY(activate(tasks));
  QTest::keyClick(tasks, Qt::Key_Up, Qt::AltModifier);
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:personal"))->m_items.first().m_key,
           QStringLiteral("id:alpha"));
  std::unique_ptr<QMimeData> drag(
      model->mimeData({model->index(model->rowForKey(QStringLiteral("id:gamma")))}));
  QVERIFY(drag);
  QVERIFY(model->canDropMimeData(drag.get(), Qt::MoveAction, 0, 0, QModelIndex()));
  QVERIFY(model->dropMimeData(drag.get(), Qt::MoveAction, 0, 0, QModelIndex()));
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:personal"))->m_items.first().m_key,
           QStringLiteral("id:gamma"));
  window->undo();
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:personal"))->m_items.first().m_key,
           QStringLiteral("id:alpha"));
  QVERIFY(openTask(window, QStringLiteral("id:alpha")));
  bool named = false;
  {
    DialogAnswers answer({QMessageBox::Yes}, [&](QMessageBox *box) {
      named = box->text().contains(QStringLiteral("Alpha"));
    });
    QVERIFY(chooseTaskMenu(window, QStringLiteral("id:alpha"), "todoDeleteTaskAction"));
    QVERIFY(answer.accepted());
  }
  QVERIFY(named);
  QVERIFY(!controller->getDocument().findItem(QStringLiteral("id:alpha")));
  window->undo();
  QVERIFY(controller->getDocument().findItem(QStringLiteral("id:alpha")));
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_note,
           original.m_fields.m_note);
}

void TestTodoViewWindow::taskMenuTogglesAndDueDates() {
  createArea();
  QVERIFY(openNote(QStringLiteral("task-menu-fields.todo")).isValid());
  auto *window = current();
  const auto key = QStringLiteral("id:alpha");
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *controller = window->getController();
  const QDate today(2040, 2, 28);
  const auto executionDay = QDate::currentDate();
  controller->setToday(today);
  controller->setCompletedExpanded(true);
  const auto original = window->getLatestContent();
  const auto fields = [&] { return controller->getDocument().findItem(key)->m_fields; };
  const char *toggles[] = {"todoToggleMyDayAction", "todoToggleImportantAction",
                           "todoToggleCompletedAction"};
  for (int i = 0; i < 3; ++i) {
    QVERIFY(chooseTaskMenu(window, key, toggles[i]));
    QCOMPARE(fields().m_myDay, i == 0 ? executionDay : QDate());
    QCOMPARE(fields().m_important, i == 1);
    QCOMPARE(fields().m_checked, i == 2);
    const auto enabled = window->getLatestContent();
    QVERIFY(chooseTaskMenu(window, key, toggles[i]));
    QVERIFY(!fields().m_myDay.isValid());
    QVERIFY(!fields().m_important);
    QVERIFY(!fields().m_checked);
    window->undo();
    QCOMPARE(window->getLatestContent(), enabled);
    window->undo();
    QCOMPARE(window->getLatestContent(), original);
  }

  auto pastDay = fields();
  pastDay.m_myDay = today.addDays(-1);
  QVERIFY(controller->updateTask(key, pastDay));
  const auto pastSource = window->getLatestContent();
  QVERIFY(chooseTaskMenu(window, key, "todoToggleMyDayAction"));
  QCOMPARE(fields().m_myDay, executionDay);
  window->undo();
  QCOMPARE(window->getLatestContent(), pastSource);
  window->undo();
  QCOMPARE(window->getLatestContent(), original);

  controller->setToday(today);
  const char *presets[] = {"todoDueTodayAction", "todoDueTomorrowAction", "todoDueNextWeekAction"};
  const int offsets[] = {0, 1, 7};
  for (int i = 0; i < 3; ++i) {
    QVERIFY(chooseTaskMenu(window, key, presets[i]));
    QCOMPARE(fields().m_due, today.addDays(offsets[i]));
    window->undo();
    QCOMPARE(window->getLatestContent(), original);
  }
  QPointer<QMenu> noDueMenu = openTaskMenu(window, key);
  const auto closeNoDueMenu = qScopeGuard([&] {
    if (noDueMenu)
      noDueMenu->close();
  });
  QVERIFY(noDueMenu);
  QVERIFY(!control<QAction>(noDueMenu, "todoClearDueAction"));
  noDueMenu->close();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

  QVERIFY(chooseTaskMenu(window, key, "todoDueTodayAction"));
  QCOMPARE(fields().m_due, today);
  const auto dueSource = window->getLatestContent();
  QVERIFY(chooseTaskMenu(window, key, "todoClearDueAction"));
  QVERIFY(!fields().m_due.isValid());
  window->undo();
  QCOMPARE(window->getLatestContent(), dueSource);
  window->undo();
  QCOMPARE(window->getLatestContent(), original);

  QPointer<QDialog> dialog;
  const auto closePicker = qScopeGuard([&] {
    if (dialog)
      dialog->reject();
  });
  const QDate picked(2041, 12, 31);
  for (const bool accept : {false, true}) {
    QVERIFY(openTaskMenu(window, key));
    controller->setToday(today);
    QVERIFY(chooseOpenMenu("todoPickDueDateAction"));
    QTRY_VERIFY(qobject_cast<QDialog *>(QApplication::activeModalWidget()));
    dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    auto *calendar = control<QCalendarWidget>(dialog, "todoDueCalendar");
    auto *button = control<QPushButton>(dialog, accept ? "todoDueDateAccept" : "todoDueDateCancel");
    QVERIFY(calendar && button);
    QCOMPARE(calendar->selectedDate(), today);
    calendar->setSelectedDate(picked);
    QCOMPARE(window->getLatestContent(), original);
    const auto undoSteps = window->getSourceDocument()->availableUndoSteps();
    QTest::mouseClick(button, Qt::LeftButton);
    QTRY_VERIFY(!dialog || !dialog->isVisible());
    if (accept) {
      QCOMPARE(fields().m_due, picked);
      window->undo();
    } else {
      QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);
    }
    QCOMPARE(window->getLatestContent(), original);
  }
  for (const bool included : {false, true}) {
    auto *tasks = control<QListView>(window, "todoTasks");
    QVERIFY(tasks && activate(tasks));
    QCoreApplication::processEvents();
    const auto menuToday = QDate::currentDate().addDays(-1);
    controller->setToday(menuToday);
    auto initial = fields();
    initial.m_myDay = included ? menuToday : menuToday.addDays(1);
    QVERIFY(controller->updateTask(key, initial));
    const auto offeredSource = window->getLatestContent();
    QPointer<QMenu> rolloverMenu = openTaskMenu(window, key);
    const auto closeMenu = qScopeGuard([&] {
      if (rolloverMenu)
        rolloverMenu->close();
    });
    QVERIFY(rolloverMenu);
    auto *action = control<QAction>(rolloverMenu, "todoToggleMyDayAction");
    QVERIFY(action);
    const auto undoSteps = window->getSourceDocument()->availableUndoSteps();
    // Deliver the offered action after the projection's clock rolls over, without a new focus
    // event.
    controller->setToday(menuToday.addDays(1));
    action->trigger();
    if (included) {
      QVERIFY(!fields().m_myDay.isValid());
      window->undo();
      QCOMPARE(window->getLatestContent(), offeredSource);
    } else {
      QCOMPARE(fields().m_myDay, menuToday.addDays(1));
      QCOMPARE(window->getLatestContent(), offeredSource);
      QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);
    }
    rolloverMenu->close();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    window->undo();
    QCOMPARE(window->getLatestContent(), original);
  }
}

void TestTodoViewWindow::taskMenuMoveOwnershipAndAdmission() {
  createArea();
  const auto source = c_source + "\n# Hidden & Empty\n<!-- todo-group: {\"id\":\"hidden\"} -->\n\n"
                                 "## Empty & Ready\n<!-- todo-list: {\"id\":\"empty\"} -->\n";
  QVERIFY(openNote(QStringLiteral("task-menu-move.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::Tasks));
  const auto destinationKeys = [](QMenu *p_menu) {
    QStringList keys;
    for (auto *action : p_menu->actions())
      keys.append(action->data().toString());
    return keys;
  };
  auto *controller = window->getController();
  controller->setGroupExpanded(QStringLiteral("id:hidden"), false);
  QPointer<QMenu> menu = openQuickAddListMenu(window);
  const auto closePopup = qScopeGuard([&] {
    if (menu)
      menu->close();
  });
  QVERIFY(menu);
  QCOMPARE(destinationKeys(menu),
           QStringList({QString(), QStringLiteral("id:empty"), QStringLiteral("id:work"),
                        QStringLiteral("id:personal")}));
  QVERIFY(menu->actions().first()->isChecked());
  QTest::keyClick(menu, Qt::Key_Escape);
  QVERIFY(typeText(control<QLineEdit>(window, "todoSearch"), QStringLiteral("a")));
  QVERIFY(openTask(window, QStringLiteral("id:gamma")));
  menu = openTaskMenu(window, QStringLiteral("id:alpha"));
  QVERIFY(menu);
  QCOMPARE(controller->getSelectedItemKey(), QStringLiteral("id:alpha"));
  auto *move = control<QAction>(menu, "todoMoveTaskAction");
  QVERIFY(move && move->isEnabled() && move->menu());
  QCOMPARE(destinationKeys(move->menu()),
           QStringList({QString(), QStringLiteral("id:empty"), QStringLiteral("id:personal")}));
  QCOMPARE(move->menu()->actions().first()->text(), QStringLiteral("Tasks"));
  QCOMPARE(move->menu()->actions().at(1)->text(),
           QStringLiteral("Hidden && Empty / Empty && Ready"));

  // An own edit/undo returns to the same gesture state; source revision alone is not ownership.
  auto changed = controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
  changed.m_title = QStringLiteral("Temporary own edit");
  QVERIFY(controller->updateTask(QStringLiteral("id:alpha"), changed));
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QCOMPARE(controller->getSelectedItemKey(), QStringLiteral("id:alpha"));
  QVERIFY(chooseOpenTaskDestination(QStringLiteral("id:empty")));
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_listKey,
           QStringLiteral("id:empty"));
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:beta"))->m_listKey,
           QStringLiteral("id:work"));
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:gamma"))->m_listKey,
           QStringLiteral("id:personal"));
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(window->save());
  QVERIFY(!window->isModified());

  auto withDue = controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
  withDue.m_due = QDate(2040, 3, 1);
  QVERIFY(controller->updateTask(QStringLiteral("id:alpha"), withDue));
  const auto readOnlySource = window->getLatestContent().toUtf8();
  window->setMode(ViewWindowMode::Read);
  menu = openTaskMenu(window, QStringLiteral("id:alpha"));
  QVERIFY(menu);
  for (const char *name :
       {"todoToggleMyDayAction", "todoToggleImportantAction", "todoToggleCompletedAction",
        "todoDueTodayAction", "todoDueTomorrowAction", "todoDueNextWeekAction",
        "todoPickDueDateAction", "todoClearDueAction", "todoMoveTaskAction",
        "todoDuplicateTaskAction", "todoDeleteTaskAction"}) {
    auto *action = control<QAction>(menu, name);
    QVERIFY(action && !action->isEnabled());
  }
  auto *copyTitle = control<QAction>(menu, "todoCopyTaskTitleAction");
  QVERIFY(copyTitle && copyTitle->isEnabled());
  QCOMPARE(window->getLatestContent().toUtf8(), readOnlySource);
  menu->close();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

  const QByteArray singleList = "<!-- todo: {\"version\":1} -->\n\n"
                                "## Only list\n<!-- todo-list: {\"id\":\"only\"} -->\n\n"
                                "- [ ] Alone\n  <!-- todo-item: {\"id\":\"alone\"} -->\n";
  QVERIFY(openNote(QStringLiteral("task-menu-default-destination.todo"), singleList).isValid());
  window = current();
  QVERIFY(window);
  menu = openTaskMenu(window, QStringLiteral("id:alone"));
  QVERIFY(menu);
  move = control<QAction>(menu, "todoMoveTaskAction");
  QVERIFY(move && move->isEnabled() && move->menu());
  QCOMPARE(destinationKeys(move->menu()), QStringList({QString()}));
  QCOMPARE(window->getLatestContent().toUtf8(), singleList);
  QVERIFY(!window->isModified());
  QVERIFY(chooseOpenTaskDestination({}));
  controller = window->getController();
  const auto *tasks = controller->getDocument().defaultTaskList();
  QVERIFY(tasks);
  QCOMPARE(tasks->m_items.size(), 1);
  QCOMPARE(tasks->m_items.first().m_key, QStringLiteral("id:alone"));
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  menu = openTaskMenu(window, QStringLiteral("id:alone"));
  QVERIFY(menu);
  move = control<QAction>(menu, "todoMoveTaskAction");
  QVERIFY(move && move->menu());
  QCOMPARE(destinationKeys(move->menu()), QStringList({QStringLiteral("id:only")}));
  menu->close();
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), singleList);

  auto onlyTasks = singleList;
  onlyTasks.replace("\"id\":\"only\"", "\"id\":\"only\",\"default\":true");
  QVERIFY(openNote(QStringLiteral("task-menu-no-destination.todo"), onlyTasks).isValid());
  window = current();
  QVERIFY(window && selectView(window, TodoViewKind::Tasks));
  menu = openTaskMenu(window, QStringLiteral("id:alone"));
  QVERIFY(menu);
  move = control<QAction>(menu, "todoMoveTaskAction");
  QVERIFY(move && !move->isEnabled());
}

void TestTodoViewWindow::taskMenuGoToList_data() {
  QTest::addColumn<bool>("readOnly");
  QTest::addColumn<bool>("narrow");
  QTest::addColumn<bool>("completed");
  QTest::addColumn<bool>("defaultList");
  QTest::addColumn<bool>("syntheticKey");
  QTest::addColumn<bool>("tagOnly");
  QTest::newRow("collapsed-group") << false << false << false << false << false << false;
  QTest::newRow("completed-read-only") << true << false << true << false << false << false;
  QTest::newRow("narrow-group") << false << true << false << false << false << false;
  QTest::newRow("default-list-narrow-read-only") << true << true << true << true << false << false;
  QTest::newRow("synthetic-key") << false << false << false << false << true << false;
  QTest::newRow("tag-only") << true << false << false << false << false << true;
}

void TestTodoViewWindow::taskMenuGoToList() {
  QFETCH(bool, readOnly);
  QFETCH(bool, narrow);
  QFETCH(bool, completed);
  QFETCH(bool, defaultList);
  QFETCH(bool, syntheticKey);
  QFETCH(bool, tagOnly);
  createArea();
  m_area->resize(narrow ? 600 : 1400, 760);
  const auto target = QByteArray("- [") + (completed ? "x" : " ") +
                      "] Target\n  <!-- todo-item: {" + (syntheticKey ? "" : "\"id\":\"target\",") +
                      "\"tags\":[\"needle\"],\"important\":" + (completed ? "true" : "false") +
                      "} -->\n\n";
  QByteArray source = "# Default\n<!-- todo-group: {\"id\":\"default\",\"default\":true} -->\n\n"
                      "## Inbox\n<!-- todo-list: {\"id\":\"inbox\",\"default\":true} -->\n\n"
                      "- [ ] Other task\n  <!-- todo-item: {\"id\":\"other\"} -->\n\n";
  if (defaultList)
    source += target;
  source += "# Projects\n<!-- todo-group: {\"id\":\"projects\"} -->\n\n"
            "## Destination\n<!-- todo-list: {\"id\":\"destination\"} -->\n\n"
            "- [ ] Other task\n  <!-- todo-item: {\"id\":\"duplicate\"} -->\n\n";
  if (!defaultList)
    source += target;
  FileOpenSettings settings;
  settings.m_forceMode = true;
  settings.m_mode = readOnly ? ViewWindowMode::Read : ViewWindowMode::Edit;
  QVERIFY(openNote(QStringLiteral("go-to-list.todo"), source, settings).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::Tasks));
  auto *controller = window->getController();
  const auto ownerKey = defaultList ? QStringLiteral("id:inbox") : QStringLiteral("id:destination");
  const auto key = controller->getDocument().findList(ownerKey)->m_items.last().m_key;
  controller->setSelectedItemKey(QStringLiteral("id:other"));
  auto *search = control<QLineEdit>(window, "todoSearch");
  QVERIFY(search);
  if (!tagOnly) {
    window->getTodoEditor()->focusSearch();
    QVERIFY(typeText(search, QStringLiteral("Target")));
  }
  controller->setTagFilter(QStringLiteral("needle"));
  controller->setGroupExpanded(QStringLiteral("id:projects"), false);
  controller->setCompletedExpanded(true);
  QPointer<QMenu> menu = openTaskMenu(window, key);
  const auto closePopup = qScopeGuard([&] {
    if (menu)
      menu->close();
  });
  QVERIFY(menu);
  auto *goToList = control<QAction>(menu, "todoGoToListAction");
  QVERIFY(goToList && goToList->isEnabled());
  QStringList labels;
  for (auto *action : menu->actions()) {
    if (!action->isSeparator())
      labels.append(action->text());
  }
  QCOMPARE(labels, QStringList({QStringLiteral("Add to My Day"),
                                completed ? QStringLiteral("Remove Importance")
                                          : QStringLiteral("Mark as Important"),
                                completed ? QStringLiteral("Mark as Not Completed")
                                          : QStringLiteral("Mark as Completed"),
                                QStringLiteral("Due Today"), QStringLiteral("Due Tomorrow"),
                                QStringLiteral("Due Next Week"), QStringLiteral("Pick a Date"),
                                QStringLiteral("Go to List"), QStringLiteral("Move Task to..."),
                                QStringLiteral("Duplicate"), QStringLiteral("Copy Title"),
                                QStringLiteral("Delete Task")}));
  const auto actions = menu->actions();
  QCOMPARE(actions.at(actions.indexOf(goToList) + 1), control<QAction>(menu, "todoMoveTaskAction"));
  if (completed)
    controller->setCompletedExpanded(false);
  QVERIFY(chooseOpenMenu("todoGoToListAction"));
  QTRY_VERIFY(!menu || !menu->isVisible());
  const auto &projection = controller->getProjection();
  QCOMPARE(projection.m_view, defaultList ? TodoViewKind::Tasks : TodoViewKind::List);
  QCOMPARE(projection.m_listKey, defaultList ? QString() : ownerKey);
  QVERIFY(projection.m_search.isEmpty());
  QVERIFY(projection.m_tag.isEmpty());
  QVERIFY(search->text().isEmpty());
  if (!defaultList)
    QVERIFY(!projection.m_collapsedGroups.contains(QStringLiteral("id:projects")));
  if (completed)
    QVERIFY(projection.m_completedExpanded);
  QCOMPARE(controller->getSelectedItemKey(), key);
  auto *tasks = control<QListView>(window, "todoTasks");
  auto *lists = control<QListView>(window, "todoLists");
  auto *details = control<QWidget>(window, "todoDetails");
  auto *title = control<QLineEdit>(window, "todoTitle");
  QVERIFY(tasks && lists && details && title);
  QCOMPARE(tasks->currentIndex().data(TodoTaskModel::IdRole).toString(), key);
  QCOMPARE(lists->currentIndex().row(), controller->getListModel()->rowForKey(ownerKey));
  QVERIFY(!lists->isRowHidden(lists->currentIndex().row()));
  QTRY_VERIFY(details->isVisible());
  QCOMPARE(title->text(), QStringLiteral("Target"));
  if (narrow)
    QVERIFY(title->hasFocus());
  window->getTodoEditor()->closeDetails();
  QTRY_VERIFY(tasks->isVisible() && tasks->hasFocus());
  QVERIFY(tasks->viewport()->rect().intersects(tasks->visualRect(tasks->currentIndex())));
  QCOMPARE(window->getMode(), settings.m_mode);
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(!window->isModified());
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
  menu = openTaskMenu(window, key);
  QVERIFY(menu);
  QVERIFY(!control<QAction>(menu, "todoGoToListAction"));
}

void TestTodoViewWindow::taskMenuNavigationRejectsStaleOwner_data() {
  QTest::addColumn<int>("transition");
  QTest::newRow("selection") << 0;
  QTest::newRow("source") << 1;
  QTest::newRow("binding") << 2;
  QTest::newRow("group") << 3;
}

void TestTodoViewWindow::taskMenuNavigationRejectsStaleOwner() {
  QFETCH(int, transition);
  createArea();
  const auto filename = QStringLiteral("stale-navigation.todo");
  QVERIFY(openNote(filename).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:personal")));
  auto *controller = window->getController();
  QVERIFY(typeText(control<QLineEdit>(window, "todoSearch"), QStringLiteral("a")));
  QPointer<QMenu> menu = openTaskMenu(window, QStringLiteral("id:alpha"));
  const auto closePopup = qScopeGuard([&] {
    if (menu)
      menu->close();
  });
  QVERIFY(menu);
  QPointer<QAction> action = control<QAction>(menu, "todoGoToListAction");
  QVERIFY(action && action->isEnabled());
  if (transition == 0) {
    controller->setSelectedItemKey(QStringLiteral("id:beta"));
  } else if (transition == 1) {
    auto fields = controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
    fields.m_title = QStringLiteral("Changed Alpha");
    QVERIFY(controller->updateTask(QStringLiteral("id:alpha"), fields));
  } else if (transition == 2) {
    QVERIFY(window->reload());
  } else {
    controller->setSelectedGroupKey(QString());
  }
  const auto projection = controller->getProjection();
  const auto selection = controller->getSelectedItemKey();
  const auto source = window->getLatestContent();
  const auto modified = window->isModified();
  const auto undoSteps = window->getSourceDocument()->availableUndoSteps();
  const auto sidebarRow = control<QListView>(window, "todoLists")->currentIndex().row();
  if (action)
    action->trigger();
  QCOMPARE(controller->getProjection().m_view, projection.m_view);
  QCOMPARE(controller->getProjection().m_listKey, projection.m_listKey);
  QCOMPARE(controller->getProjection().m_search, projection.m_search);
  QCOMPARE(controller->getProjection().m_tag, projection.m_tag);
  QCOMPARE(controller->getProjection().m_groupKey, projection.m_groupKey);
  QCOMPARE(controller->getSelectedItemKey(), selection);
  QCOMPARE(control<QListView>(window, "todoLists")->currentIndex().row(), sidebarRow);
  QCOMPARE(window->getLatestContent(), source);
  QCOMPARE(window->isModified(), modified);
  QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);
}

void TestTodoViewWindow::taskMenuGesturesRejectStaleOwner() {
  createArea();
  const auto filename = QStringLiteral("stale-task-menu.todo");
  const auto source = c_source + "\n# Other group\n<!-- todo-group: {\"id\":\"other\"} -->\n\n"
                                 "## Empty\n<!-- todo-list: {\"id\":\"empty\"} -->\n";
  QVERIFY(openNote(filename, source).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *controller = window->getController();
  const auto key = QStringLiteral("id:alpha");
  auto dueFields = controller->getDocument().findItem(key)->m_fields;
  dueFields.m_due = QDate(2040, 3, 1);
  QVERIFY(controller->updateTask(key, dueFields));
  QVERIFY(window->save());
  const auto dueSource = window->getLatestContent().toUtf8();
  for (const char *name :
       {"todoToggleMyDayAction", "todoToggleImportantAction", "todoToggleCompletedAction",
        "todoDueTodayAction", "todoDueTomorrowAction", "todoDueNextWeekAction",
        "todoPickDueDateAction", "todoClearDueAction", "todoMoveTaskAction",
        "todoDuplicateTaskAction", "todoDeleteTaskAction"}) {
    for (int change = 0; change < 5; ++change) {
      qInfo() << "Stale task menu gesture:" << name << "transition:" << change;
      QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
      controller->setSelectedGroupKey(QString());
      QPointer<QMenu> menu = openTaskMenu(window, key);
      QPointer<QDialog> dialog;
      const auto closePopup = qScopeGuard([&] {
        if (dialog)
          dialog->reject();
        if (menu)
          menu->close();
      });
      QVERIFY(menu);
      QPointer<QAction> action = control<QAction>(menu, name);
      QVERIFY(action && action->isEnabled());
      const bool picker = qstrcmp(name, "todoPickDueDateAction") == 0;
      if (picker) {
        QVERIFY(chooseOpenMenu(name));
        QTRY_VERIFY(qobject_cast<QDialog *>(QApplication::activeModalWidget()));
        dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        auto *calendar = control<QCalendarWidget>(dialog, "todoDueCalendar");
        QVERIFY(calendar);
        calendar->setSelectedDate(QDate(2040, 2, 29));
      } else if (qstrcmp(name, "todoMoveTaskAction") == 0) {
        QVERIFY(action->menu());
        auto *submenu = action->menu();
        action.clear();
        for (auto *destination : submenu->actions()) {
          if (destination->data().toString() == QLatin1String("id:personal"))
            action = destination;
        }
        QVERIFY(action && action->isEnabled());
      }

      auto expected = dueSource;
      if (change == 0) {
        expected.replace("Alpha", "Foreign replacement Alpha");
        QVERIFY(writeBytes(absolute(filename), expected));
        QVERIFY(window->reload());
      } else if (change == 1) {
        controller->setSelectedItemKey(QStringLiteral("id:beta"));
      } else if (change == 2) {
        controller->setSelectedGroupKey(QStringLiteral("id:other"));
        QCOMPARE(controller->getSelectedItemKey(), key);
      } else if (change == 3) {
        window->setMode(ViewWindowMode::Read);
      } else {
        auto fields = controller->getDocument().findItem(key)->m_fields;
        fields.m_title = QStringLiteral("Changed while task menu was open");
        QVERIFY(controller->updateTask(key, fields));
        expected = window->getLatestContent().toUtf8();
      }
      const auto undoSteps = window->getSourceDocument()->availableUndoSteps();
      bool prompted = false;
      {
        DialogAnswers unexpected({QMessageBox::No}, [&](QMessageBox *) { prompted = true; });
        if (picker && dialog)
          dialog->accept();
        else if (action)
          action->trigger();
      }
      QVERIFY(!prompted);
      QCOMPARE(window->getLatestContent().toUtf8(), expected);
      QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);
      if (dialog)
        dialog->reject();
      if (menu)
        menu->close();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

      if (change == 0) {
        QVERIFY(writeBytes(absolute(filename), dueSource));
        QVERIFY(window->reload());
      } else if (change == 3) {
        window->setMode(ViewWindowMode::Edit);
      } else if (change == 4) {
        window->undo();
        // Undo restores bytes, not necessarily the buffer's dirty flag.
        QVERIFY(window->save());
      }
      controller->setSelectedGroupKey(QString());
      QCOMPARE(window->getLatestContent().toUtf8(), dueSource);
      QCOMPARE(readBytes(absolute(filename)), dueSource);
      QVERIFY(!window->isModified());
    }
  }
}

void TestTodoViewWindow::taskMenuDuplicate() {
  createArea();
  const QByteArray source =
      "<!-- todo: {\"version\":1} -->\n\n"
      "## Work\n<!-- todo-list: {\"id\":\"work\"} -->\n\n"
      "- [ ] Alpha\n"
      "  <!-- todo-item: {\"id\":\"alpha\",\"important\":true,\"tags\":[\"tag1\"]} -->\n\n"
      "  > Alpha note\n\n"
      "  - [x] Step one\n"
      "  - [ ] Step two\n\n"
      "- [ ] Beta\n  <!-- todo-item: {\"id\":\"beta\"} -->\n";
  QVERIFY(openNote(QStringLiteral("task-menu-duplicate.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *controller = window->getController();
  auto *tasks = control<QListView>(window, "todoTasks");
  QVERIFY(tasks);

  QVERIFY(chooseTaskMenu(window, QStringLiteral("id:alpha"), "todoDuplicateTaskAction"));
  const auto *work = controller->getDocument().findList(QStringLiteral("id:work"));
  QVERIFY(work && work->m_items.size() == 3);
  const auto &copy = work->m_items.at(1);
  QCOMPARE(copy.m_fields.m_title, QStringLiteral("Alpha (copy)"));
  QVERIFY(copy.m_fields.m_important);
  QCOMPARE(copy.m_fields.m_tags, QStringList({QStringLiteral("tag1")}));
  QCOMPARE(copy.m_fields.m_note, QStringLiteral("Alpha note"));
  QCOMPARE(copy.m_steps.size(), 2);
  QCOMPARE(controller->getSelectedItemKey(), copy.m_key);
  QCOMPARE(tasks->currentIndex().data(TodoTaskModel::IdRole).toString(), copy.m_key);
  QVERIFY(tasks->hasFocus());
  QVERIFY(window->isModified());

  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), source);
}

void TestTodoViewWindow::taskMenuCopyTitle() {
  createArea();
  const QByteArray source = "<!-- todo: {\"version\":1} -->\n\n"
                            "## Work\n<!-- todo-list: {\"id\":\"work\"} -->\n\n"
                            "- [ ] Ship [v1] & celebrate\n"
                            "  <!-- todo-item: {\"id\":\"alpha\"} -->\n\n"
                            "- [ ]\n"
                            "  <!-- todo-item: {\"id\":\"empty\"} -->\n";
  QVERIFY(openNote(QStringLiteral("task-menu-copy-title.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *controller = window->getController();
  QSignalSpy messages(window->getTodoEditor(), &TodoEditor::messageRequested);

  QApplication::clipboard()->setText(QStringLiteral("sentinel"));
  QVERIFY(chooseTaskMenu(window, QStringLiteral("id:alpha"), "todoCopyTaskTitleAction"));
  QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("Ship [v1] & celebrate"));
  QCOMPARE(messages.count(), 1);
  QCOMPARE(messages.last().first().toString(), QStringLiteral("Copied task title"));
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(!window->isModified());
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());

  // Empty-title task disables Copy Task Title.
  QPointer<QMenu> menu = openTaskMenu(window, QStringLiteral("id:empty"));
  QVERIFY(menu);
  auto *copyAction = control<QAction>(menu, "todoCopyTaskTitleAction");
  QVERIFY(copyAction && !copyAction->isEnabled());
  menu->close();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

  // Read-only mode keeps Copy Task Title enabled and functional.
  window->setMode(ViewWindowMode::Read);
  QApplication::clipboard()->setText(QStringLiteral("read-sentinel"));
  QVERIFY(chooseTaskMenu(window, QStringLiteral("id:alpha"), "todoCopyTaskTitleAction"));
  QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("Ship [v1] & celebrate"));
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(!window->isModified());

  // Stale owner transition rejects Copy Task Title without touching clipboard.
  QApplication::clipboard()->setText(QStringLiteral("stale-sentinel"));
  menu = openTaskMenu(window, QStringLiteral("id:alpha"));
  QVERIFY(menu);
  QPointer<QAction> staleAction = control<QAction>(menu, "todoCopyTaskTitleAction");
  QVERIFY(staleAction && staleAction->isEnabled());
  controller->setSelectedItemKey(QStringLiteral("id:empty"));
  if (staleAction)
    staleAction->trigger();
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("stale-sentinel"));
  if (menu)
    menu->close();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void TestTodoViewWindow::taskMenuAndListShortcuts() {
  createArea();
  QVERIFY(openNote(QStringLiteral("task-menu-shortcuts.todo")).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *controller = window->getController();
  auto *tasks = control<QListView>(window, "todoTasks");
  QVERIFY(tasks);
  const auto key = QStringLiteral("id:alpha");
  controller->setCompletedExpanded(true);
  const auto original = window->getLatestContent();
  const QKeySequence myDayKey(Qt::CTRL | Qt::Key_T);
  QList<QPointer<QShortcut>> disabledShortcuts;
  for (auto *shortcut : window->findChildren<QShortcut *>()) {
    if (shortcut->isEnabled() && shortcut->keys().contains(myDayKey)) {
      disabledShortcuts.append(shortcut);
      shortcut->setEnabled(false);
    }
  }
  const auto restoreShortcuts = qScopeGuard([&] {
    for (const auto &shortcut : disabledShortcuts) {
      if (shortcut)
        shortcut->setEnabled(true);
    }
  });
  // Declare the parent conflict explicitly; isolated profiles need not bind EditRead to Ctrl+T.
  QShortcut parentShortcut(myDayKey, window);
  parentShortcut.setContext(Qt::WidgetWithChildrenShortcut);
  QSignalSpy parentActivated(&parentShortcut, &QShortcut::activated);
  QSignalSpy parentAmbiguous(&parentShortcut, &QShortcut::activatedAmbiguously);
  QPointer<QMenu> menu;
  const auto closePopup = qScopeGuard([&] {
    if (menu)
      menu->close();
  });
  const auto press = [&](Qt::Key p_key, Qt::KeyboardModifiers p_modifiers, bool p_popup) {
    if (p_popup) {
      menu = openTaskMenu(window, key);
      if (!menu)
        return false;
      QTest::keyClick(menu, p_key, p_modifiers);
      return QTest::qWaitFor([&] { return !menu || !menu->isVisible(); });
    }
    if (!openTask(window, key) || !activate(tasks))
      return false;
    QTest::keyClick(tasks, p_key, p_modifiers);
    return true;
  };

  for (const bool popup : {false, true}) {
    for (const auto shortcut : {Qt::Key_T, Qt::Key_D}) {
      QVERIFY(press(shortcut, Qt::ControlModifier, popup));
      const auto enabled = controller->getDocument().findItem(key)->m_fields;
      QCOMPARE(enabled.m_myDay,
               shortcut == Qt::Key_T ? controller->getProjection().m_today : QDate());
      QCOMPARE(enabled.m_checked, shortcut == Qt::Key_D);
      const auto enabledSource = window->getLatestContent();
      QVERIFY(press(shortcut, Qt::ControlModifier, popup));
      QVERIFY(!controller->getDocument().findItem(key)->m_fields.m_myDay.isValid());
      QVERIFY(!controller->getDocument().findItem(key)->m_fields.m_checked);
      window->undo();
      QCOMPARE(window->getLatestContent(), enabledSource);
      window->undo();
      QCOMPARE(window->getLatestContent(), original);
      QCOMPARE(window->getMode(), ViewWindowMode::Edit);
      QCOMPARE(parentActivated.count(), 0);
      QCOMPARE(parentAmbiguous.count(), 0);
    }
    for (const auto response : {QMessageBox::No, QMessageBox::Yes}) {
      DialogAnswers answer({response});
      QVERIFY(press(Qt::Key_Delete, Qt::NoModifier, popup));
      QVERIFY(answer.accepted());
      if (response == QMessageBox::Yes) {
        QVERIFY(!controller->getDocument().findItem(key));
        window->undo();
      } else {
        QVERIFY(controller->getDocument().findItem(key));
      }
      QCOMPARE(window->getLatestContent(), original);
    }
  }

  const auto pressAll = [&] {
    QTest::keyClick(tasks, Qt::Key_T, Qt::ControlModifier);
    QTest::keyClick(tasks, Qt::Key_D, Qt::ControlModifier);
    QTest::keyClick(tasks, Qt::Key_Delete);
  };
  QVERIFY(openTask(window, key) && activate(tasks));
  tasks->setCurrentIndex(
      controller->getTaskModel()->index(controller->getTaskModel()->getActiveCount()));
  QVERIFY(tasks->currentIndex().data(TodoTaskModel::SectionRole).toBool());
  {
    bool prompted = false;
    DialogAnswers unexpected({QMessageBox::No}, [&](QMessageBox *) { prompted = true; });
    pressAll();
    QVERIFY(!prompted);
  }
  QCOMPARE(window->getLatestContent(), original);
  tasks->setCurrentIndex(QModelIndex());
  {
    bool prompted = false;
    DialogAnswers unexpected({QMessageBox::No}, [&](QMessageBox *) { prompted = true; });
    pressAll();
    QVERIFY(!prompted);
  }
  QCOMPARE(window->getLatestContent(), original);
  QVERIFY(window->save());
  window->setMode(ViewWindowMode::Read);
  QVERIFY(openTask(window, key) && activate(tasks));
  {
    bool prompted = false;
    DialogAnswers unexpected({QMessageBox::No}, [&](QMessageBox *) { prompted = true; });
    pressAll();
    QVERIFY(!prompted);
  }
  QCOMPARE(window->getLatestContent(), original);
  QCOMPARE(window->getMode(), ViewWindowMode::Read);
  QCOMPARE(parentActivated.count(), 0);
  QCOMPARE(parentAmbiguous.count(), 0);
  QVERIFY(!window->isModified());
}

void TestTodoViewWindow::taskShortcutsStayScoped() {
  createArea();
  QVERIFY(openNote(QStringLiteral("task-shortcut-scope.todo")).isValid());
  auto *window = current();
  const auto key = QStringLiteral("id:alpha");
  QVERIFY(window && openTask(window, key));
  auto *controller = window->getController();
  auto *tasks = control<QListView>(window, "todoTasks");
  QVERIFY(tasks);
  const auto original = window->getLatestContent();
  const QKeySequence myDayKey(Qt::CTRL | Qt::Key_T);
  QList<QPointer<QShortcut>> disabledShortcuts;
  for (auto *shortcut : window->findChildren<QShortcut *>()) {
    if (shortcut->isEnabled() && shortcut->keys().contains(myDayKey)) {
      disabledShortcuts.append(shortcut);
      shortcut->setEnabled(false);
    }
  }
  const auto restoreShortcuts = qScopeGuard([&] {
    for (const auto &shortcut : disabledShortcuts) {
      if (shortcut)
        shortcut->setEnabled(true);
    }
  });
  // Declare the parent conflict explicitly; isolated profiles need not bind EditRead to Ctrl+T.
  QShortcut parentShortcut(myDayKey, window);
  parentShortcut.setContext(Qt::WidgetWithChildrenShortcut);
  QSignalSpy parentActivated(&parentShortcut, &QShortcut::activated);
  QSignalSpy parentAmbiguous(&parentShortcut, &QShortcut::activatedAmbiguously);
  QVERIFY(activate(tasks));
  QTest::keyClick(tasks, Qt::Key_T, Qt::ControlModifier);
  QCOMPARE(controller->getDocument().findItem(key)->m_fields.m_myDay,
           controller->getProjection().m_today);
  QCOMPARE(parentActivated.count(), 0);
  window->undo();
  QCOMPARE(window->getLatestContent(), original);
  QPointer<QMenu> menu = openTaskMenu(window, key);
  QPointer<QDialog> dialog;
  const auto closePopup = qScopeGuard([&] {
    if (dialog)
      dialog->reject();
    if (menu)
      menu->close();
  });
  QVERIFY(menu);
  QTest::keyClick(menu, Qt::Key_T, Qt::ControlModifier);
  QTRY_VERIFY(!menu || !menu->isVisible());
  QCOMPARE(controller->getDocument().findItem(key)->m_fields.m_myDay,
           controller->getProjection().m_today);
  QCOMPARE(parentActivated.count(), 0);
  window->undo();
  QCOMPARE(window->getLatestContent(), original);

  menu = openTaskMenu(window, key);
  QVERIFY(menu);
  auto *move = control<QAction>(menu, "todoMoveTaskAction");
  QVERIFY(move && move->isEnabled() && move->menu());
  QPointer<QMenu> submenu = move->menu();
  menu->setActiveAction(move);
  QTest::keyClick(menu, Qt::Key_Right);
  QTRY_VERIFY(submenu && submenu->isVisible());
  QTest::keyClick(submenu, Qt::Key_T, Qt::ControlModifier);
  QTRY_VERIFY(!submenu || !submenu->isVisible());
  QTRY_VERIFY(!menu || !menu->isVisible());
  QCOMPARE(controller->getDocument().findItem(key)->m_fields.m_myDay,
           controller->getProjection().m_today);
  QCOMPARE(parentActivated.count(), 0);
  window->undo();
  QCOMPARE(window->getLatestContent(), original);

  for (const char *name : {"todoTitle", "todoStepTitle_1", "todoSearch", "todoAddTask"}) {
    QVERIFY(openTask(window, key));
    auto *field = control<QLineEdit>(window, name);
    QVERIFY(field && activate(field));
    field->deselect();
    field->setCursorPosition(field->text().size());
    const int activations = parentActivated.count();
    QTest::keyClick(field, Qt::Key_T, Qt::ControlModifier);
    QCOMPARE(parentActivated.count(), activations + 1);
    QTest::keyClick(field, Qt::Key_D, Qt::ControlModifier);
    bool prompted = false;
    {
      DialogAnswers unexpected({QMessageBox::No}, [&](QMessageBox *) { prompted = true; });
      QTest::keyClick(field, Qt::Key_Delete);
    }
    QVERIFY(!prompted);
    QVERIFY(controller->getDocument().findItem(key));
    QVERIFY(!controller->getDocument().findItem(key)->m_fields.m_myDay.isValid());
    QVERIFY(!controller->getDocument().findItem(key)->m_fields.m_checked);
    QCOMPARE(window->getLatestContent(), original);
  }

  QVERIFY(openTask(window, key));
  auto *note = control<SimpleMarkdownEditor>(window, "todoNote");
  QVERIFY(note && activate(note->getTextEdit()));
  auto cursor = note->getTextEdit()->textCursor();
  cursor.movePosition(QTextCursor::End);
  note->getTextEdit()->setTextCursor(cursor);
  const auto beforeNoteShortcut = parentActivated.count();
  QTest::keyClick(note->getTextEdit(), Qt::Key_T, Qt::ControlModifier);
  QCOMPARE(parentActivated.count(), beforeNoteShortcut + 1);
  QTest::keyClick(note->getTextEdit(), Qt::Key_D, Qt::ControlModifier);
  {
    bool prompted = false;
    DialogAnswers unexpected({QMessageBox::No}, [&](QMessageBox *) { prompted = true; });
    QTest::keyClick(note->getTextEdit(), Qt::Key_Delete);
    QVERIFY(!prompted);
  }
  QVERIFY(controller->getDocument().findItem(key));
  QVERIFY(!controller->getDocument().findItem(key)->m_fields.m_myDay.isValid());
  QVERIFY(!controller->getDocument().findItem(key)->m_fields.m_checked);

  QVERIFY(selectView(window, TodoViewKind::Tasks));
  auto *lists = control<QListView>(window, "todoLists");
  QVERIFY(lists && activate(lists));
  const auto beforeSidebarShortcut = parentActivated.count();
  const auto beforeSidebar = window->getLatestContent();
  QTest::keyClick(lists, Qt::Key_T, Qt::ControlModifier);
  QCOMPARE(parentActivated.count(), beforeSidebarShortcut + 1);
  QTest::keyClick(lists, Qt::Key_D, Qt::ControlModifier);
  {
    bool prompted = false;
    DialogAnswers unexpected({QMessageBox::No}, [&](QMessageBox *) { prompted = true; });
    QTest::keyClick(lists, Qt::Key_Delete);
    QVERIFY(!prompted);
  }
  QCOMPARE(window->getLatestContent(), beforeSidebar);

  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  QVERIFY(chooseTaskMenu(window, key, "todoPickDueDateAction"));
  QTRY_VERIFY(qobject_cast<QDialog *>(QApplication::activeModalWidget()));
  dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
  auto *calendar = control<QCalendarWidget>(dialog, "todoDueCalendar");
  QVERIFY(calendar && activate(calendar));
  const auto beforeModal = window->getLatestContent();
  const auto beforeModalShortcut = parentActivated.count();
  QTest::keyClick(calendar, Qt::Key_T, Qt::ControlModifier);
  QTest::keyClick(calendar, Qt::Key_D, Qt::ControlModifier);
  {
    bool prompted = false;
    DialogAnswers unexpected({QMessageBox::No}, [&](QMessageBox *) { prompted = true; });
    QTest::keyClick(calendar, Qt::Key_Delete);
    QVERIFY(!prompted);
  }
  QCOMPARE(window->getLatestContent(), beforeModal);
  QCOMPARE(parentActivated.count(), beforeModalShortcut);
  QCOMPARE(parentAmbiguous.count(), 0);
  QVERIFY(dialog && dialog->isVisible());
  auto *cancel = control<QPushButton>(dialog, "todoDueDateCancel");
  QVERIFY(cancel);
  QTest::mouseClick(cancel, Qt::LeftButton);
  QTRY_VERIFY(!dialog || !dialog->isVisible());
}

void TestTodoViewWindow::listIconsPersistAndUndo() {
  createArea();
  const auto buffer = openNote(QStringLiteral("icons.todo"));
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *button = control<QPushButton>(window, "todoListIcon");
  QVERIFY(button && button->isVisible() && button->isEnabled());
  const auto original = window->getLatestContent();
  QVERIFY(answerDialog(
      "todoListIconDialog",
      [](QDialog *p_dialog) {
        auto *input = control<QLineEdit>(p_dialog, "todoListIconSearch");
        if (!input || !typeText(input, QStringLiteral("rocket")))
          return false;
        QTest::keyClick(input, Qt::Key_Escape);
        return p_dialog->result() == QDialog::Rejected;
      },
      [&] { button->click(); }));
  QCOMPARE(window->getLatestContent(), original);
  QVERIFY(!window->isModified());
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
  QVERIFY(answerDialog(
      "todoListIconDialog",
      [](QDialog *p_dialog) { return pickListIcon(p_dialog, QStringLiteral("rocket")); },
      [&] { button->click(); }));
  const auto rocket = QString::fromUtf8("🚀");
  QCOMPARE(button->text(), rocket);
  const auto assigned = window->getLatestContent();
  window->undo();
  QCOMPARE(window->getLatestContent(), original);
  QVERIFY(button->text().isEmpty());
  window->redo();
  QCOMPARE(window->getLatestContent(), assigned);
  QCOMPARE(button->text(), rocket);
  QVERIFY(window->save());
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QCOMPARE(readBytes(absolute(QStringLiteral("icons.todo"))), assigned.toUtf8());
  const auto node = buffer.nodeId();
  QVERIFY(m_area->getController()->closeViewWindow(window->getViewWindowId(), false));
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QVERIFY(m_buffers->openBuffer(node).isValid());
  window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  button = control<QPushButton>(window, "todoListIcon");
  QVERIFY(button);
  QCOMPARE(button->text(), rocket);
  QCOMPARE(window->getLatestContent(), assigned);
  QVERIFY(!window->isModified());
  QVERIFY(answerDialog(
      "todoListIconDialog",
      [](QDialog *p_dialog) { return pickListIcon(p_dialog, QStringLiteral("briefcase"), true); },
      [&] { button->click(); }));
  QCOMPARE(button->text(), QString::fromUtf8("💼"));
  window->undo();
  QCOMPARE(button->text(), rocket);
  window->setMode(ViewWindowMode::Read);
  QVERIFY(button->isVisible() && !button->isEnabled());
  QCOMPARE(button->text(), rocket);
  window->setMode(ViewWindowMode::Edit);
  QVERIFY(answerDialog(
      "todoListIconDialog",
      [](QDialog *p_dialog) {
        auto *remove = control<QPushButton>(p_dialog, "todoRemoveListIcon");
        if (!remove || !remove->isEnabled())
          return false;
        remove->click();
        return p_dialog->result() == QDialog::Accepted;
      },
      [&] { button->click(); }));
  QCOMPARE(window->getLatestContent(), original);
  QVERIFY(button->text().isEmpty());
  window->undo();
  QCOMPARE(window->getLatestContent(), assigned);
  QCOMPARE(button->text(), rocket);
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QVERIFY(button->isHidden());
}

void TestTodoViewWindow::listIconPickerRejectsStaleOwner_data() {
  QTest::addColumn<int>("change");
  QTest::newRow("reload") << 0;
  QTest::newRow("list-selection") << 1;
  QTest::newRow("read-only") << 2;
}

void TestTodoViewWindow::listIconPickerRejectsStaleOwner() {
  QFETCH(int, change);
  createArea();
  QVERIFY(openNote(QStringLiteral("stale-icon.todo")).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *button = control<QPushButton>(window, "todoListIcon");
  QVERIFY(button);
  auto expected = c_source;
  QVERIFY(answerDialog(
      "todoListIconDialog",
      [&](QDialog *p_dialog) {
        if (change == 0) {
          expected.replace("## Work", "## Reloaded");
          if (!writeBytes(absolute(QStringLiteral("stale-icon.todo")), expected) ||
              !window->reload())
            return false;
        } else if (change == 1) {
          window->getController()->setView(TodoViewKind::List, QStringLiteral("id:personal"));
        } else {
          window->setMode(ViewWindowMode::Read);
        }
        return pickListIcon(p_dialog, QStringLiteral("rocket"));
      },
      [&] { button->click(); }));
  QCOMPARE(window->getLatestContent().toUtf8(), expected);
  QVERIFY(!window->isModified());
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
}

void TestTodoViewWindow::listNameCommitBoundaries() {
  createArea();
  QVERIFY(openNote(QStringLiteral("list-name.todo")).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *controller = window->getController();
  auto *title = control<QLineEdit>(window, "todoListTitle");
  QVERIFY(title && activate(title));
  title->deselect();
  title->end(false);
  for (int i = 0; i < 4; ++i) {
    QTest::keyClick(title, Qt::Key_Backspace);
  }
  QCOMPARE(title->text(), QString());
  QCOMPARE(window->getLatestContent().toUtf8(), c_source);
  QVERIFY(!window->isModified());
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());

  QTest::keyClicks(title, "Renamed");
  QCOMPARE(window->getLatestContent().toUtf8(), c_source);
  QTest::keyClick(title, Qt::Key_Return);
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:work"))->m_title,
           QStringLiteral("Renamed"));
  const auto renamed = window->getLatestContent();
  QTest::keyClick(title, Qt::Key_Return);
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), c_source);
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
  window->redo();
  QCOMPARE(window->getLatestContent(), renamed);

  QVERIFY(typeText(title, QStringLiteral("Final name")));
  QCOMPARE(window->getLatestContent(), renamed);
  auto *lists = control<QListView>(window, "todoLists");
  QVERIFY(lists);
  const auto personal = controller->getListModel()->index(
      controller->getListModel()->rowForKey(QStringLiteral("id:personal")));
  lists->scrollTo(personal);
  QTest::mouseClick(lists->viewport(), Qt::LeftButton, Qt::NoModifier,
                    lists->visualRect(personal).center());
  QCOMPARE(controller->getProjection().m_listKey, QStringLiteral("id:personal"));
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:work"))->m_title,
           QStringLiteral("Final name"));
  QCOMPARE(title->text(), QStringLiteral("Personal"));
  window->undo();
  QCOMPARE(window->getLatestContent(), renamed);
  window->redo();
  QVERIFY(window->save());
  const auto saved = window->getLatestContent().toUtf8();
  QCOMPARE(readBytes(absolute(QStringLiteral("list-name.todo"))), saved);
  QVERIFY(window->reload());
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:work"))->m_title,
           QStringLiteral("Final name"));
}

void TestTodoViewWindow::listNameDraftHistory_data() {
  QTest::addColumn<bool>("contextMenu");
  QTest::newRow("keyboard") << false;
  QTest::newRow("context-menu") << true;
}

void TestTodoViewWindow::listNameDraftHistory() {
  QFETCH(bool, contextMenu);
  createArea();
  QVERIFY(openNote(QStringLiteral("list-name-history.todo")).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *title = control<QLineEdit>(window, "todoListTitle");
  QVERIFY(typeText(title, QStringLiteral("Renamed")));
  QTest::keyClick(title, Qt::Key_Return);
  const auto committed = window->getLatestContent();
  title->end(false);
  QTest::keyClicks(title, " draft");
  const auto history = [&](bool p_undo) {
    if (contextMenu) {
      return chooseMenu(title, title->rect().center(),
                        p_undo ? QStringLiteral("Undo") : QStringLiteral("Redo"));
    }
    QTest::keySequence(title, QKeySequence(p_undo ? QKeySequence::Undo : QKeySequence::Redo));
    return true;
  };
  QVERIFY(history(true));
  QCOMPARE(title->text(), QStringLiteral("Renamed"));
  QCOMPARE(window->getLatestContent(), committed);
  QVERIFY(history(false));
  QCOMPARE(title->text(), QStringLiteral("Renamed draft"));
  QCOMPARE(window->getLatestContent(), committed);
  QTest::keyClick(title, Qt::Key_Return);
  const auto secondCommit = window->getLatestContent();
  QVERIFY(history(true));
  QCOMPARE(window->getLatestContent(), committed);
  QVERIFY(history(false));
  QCOMPARE(window->getLatestContent(), secondCommit);

  // Finishing an edit restored by local Undo must retire its local Redo too.
  title->end(false);
  QTest::keyClicks(title, " temporary");
  QVERIFY(history(true));
  QCOMPARE(title->text(), QStringLiteral("Renamed draft"));
  QTest::keyClick(title, Qt::Key_Return);
  QVERIFY(history(true));
  QCOMPARE(window->getLatestContent(), committed);
}

void TestTodoViewWindow::emptyListNameCancels_data() {
  QTest::addColumn<QString>("draft");
  QTest::addColumn<bool>("pressReturn");
  QTest::newRow("empty-return") << QString() << true;
  QTest::newRow("empty-focus-loss") << QString() << false;
  QTest::newRow("whitespace-return") << QStringLiteral("   ") << true;
  QTest::newRow("whitespace-focus-loss") << QStringLiteral("   ") << false;
}

void TestTodoViewWindow::emptyListNameCancels() {
  QFETCH(QString, draft);
  QFETCH(bool, pressReturn);
  createArea();
  QVERIFY(openNote(QStringLiteral("cancel-list-name.todo")).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *title = control<QLineEdit>(window, "todoListTitle");
  QVERIFY(typeText(title, QStringLiteral("Last committed name")));
  QTest::keyClick(title, Qt::Key_Return);
  const auto committed = window->getLatestContent();
  title->selectAll();
  QTest::keyClick(title, Qt::Key_Backspace);
  QTest::keyClicks(title, draft);
  QCOMPARE(title->text(), draft);
  QCOMPARE(window->getLatestContent(), committed);
  if (pressReturn) {
    QTest::keyClick(title, Qt::Key_Return);
  } else {
    focusTasks(window);
    QVERIFY(!title->hasFocus());
  }
  QCOMPARE(title->text(), QStringLiteral("Last committed name"));
  QCOMPARE(window->getLatestContent(), committed);
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), c_source);
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
}

void TestTodoViewWindow::nativeListActions() {
  createArea();
  QVERIFY(openNote(QStringLiteral("lists.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *controller = window->getController();
  auto *lists = control<QListView>(window, "todoLists");
  QVERIFY(lists);
  const auto listMenu = [&](const QString &key, const QString &label) {
    const auto index =
        controller->getListModel()->index(controller->getListModel()->rowForKey(key));
    if (!index.isValid() || !activate(lists))
      return false;
    lists->scrollTo(index);
    return chooseMenu(lists->viewport(), lists->visualRect(index).center(), label);
  };
  QVERIFY(listMenu(QStringLiteral("id:work"), QStringLiteral("Rename")));
  auto *title = control<QLineEdit>(window, "todoListTitle");
  QVERIFY(title && title->hasFocus());
  QVERIFY(typeText(title, QStringLiteral("Work renamed")));
  QTest::keyClick(title, Qt::Key_Return);
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:work"))->m_title,
           QStringLiteral("Work renamed"));
  window->undo();
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:work"))->m_title,
           QStringLiteral("Work"));
  window->redo();
  auto *description = control<QLabel>(window, "todoListDescription");
  QVERIFY(description && description->isVisible());
  QCOMPARE(description->text(), QStringLiteral("Team commitments"));
  const auto beforeDescription = window->getLatestContent();
  const QString draft = QStringLiteral("<b>Plain text</b> **Markdown**\n\n> Nested quote");
  auto *more = control<QPushButton>(window, "todoListMore");
  bool chosen = false;
  const auto editDescription = [&](const QString &p_initial, const QString &p_text,
                                   QDialogButtonBox::StandardButton p_answer,
                                   const std::function<void()> &p_open) {
    return answerDialog(
        "todoListDescriptionDialog",
        [&](QDialog *p_dialog) {
          auto *input = control<PlainTextEdit>(p_dialog, "todoDescriptionTextEdit");
          auto *buttons = p_dialog->findChild<QDialogButtonBox *>();
          if (!input || !buttons || input->toPlainText() != p_initial)
            return false;
          if (!activate(input))
            input->setFocus(Qt::OtherFocusReason);
          input->selectAll();
          input->insertPlainText(p_text);
          QTest::keyClick(input, Qt::Key_Z, Qt::ControlModifier);
          if (input->toPlainText() != p_initial)
            return false;
          input->redo();
          if (input->toPlainText() != p_text)
            return false;
          auto *btn = buttons->button(p_answer);
          if (!btn)
            return false;
          btn->click();
          return true;
        },
        p_open);
  };
  const auto openMore = [&] { chosen = chooseButtonMenu(more, "todoEditListDescriptionAction"); };
  QVERIFY(editDescription(description->text(), draft, QDialogButtonBox::Cancel, openMore));
  QVERIFY(chosen);
  QCOMPARE(window->getLatestContent(), beforeDescription);
  QCOMPARE(description->text(), QStringLiteral("Team commitments"));
  QVERIFY(editDescription(description->text(), draft, QDialogButtonBox::Ok, [&] {
    chosen = listMenu(QStringLiteral("id:work"), QStringLiteral("Edit Description"));
  }));
  QVERIFY(chosen);
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:work"))->m_description, draft);
  QCOMPARE(description->text(), draft);
  window->undo();
  QCOMPARE(window->getLatestContent(), beforeDescription);
  QCOMPARE(description->text(), QStringLiteral("Team commitments"));
  window->redo();
  QCOMPARE(description->text(), draft);
  QVERIFY(editDescription(draft, {}, QDialogButtonBox::Ok, openMore));
  QVERIFY(chosen);
  QVERIFY(description->isHidden());
  QVERIFY(controller->getDocument().findList(QStringLiteral("id:work"))->m_description.isEmpty());
  window->undo();
  QVERIFY(description->isVisible());
  QCOMPARE(description->text(), draft);

  // A context-menu target need not be the list currently displayed.
  QVERIFY(editDescription({}, QStringLiteral("Personal description"), QDialogButtonBox::Ok, [&] {
    chosen = listMenu(QStringLiteral("id:personal"), QStringLiteral("Edit Description"));
  }));
  QVERIFY(chosen);
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:personal"))->m_description,
           QStringLiteral("Personal description"));
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:work"))->m_description, draft);
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:personal")));
  QCOMPARE(description->text(), QStringLiteral("Personal description"));
  QVERIFY(description->isVisible());
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QVERIFY(description->isHidden());
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  QVERIFY(activate(lists));
  lists->setCurrentIndex(controller->getListModel()->index(
      controller->getListModel()->rowForKey(QStringLiteral("id:work"))));
  QTest::keyClick(lists, Qt::Key_Down, Qt::AltModifier);
  QCOMPARE(controller->getDocument().m_lists.last().m_key, QStringLiteral("id:work"));
  QTest::keyClick(lists, Qt::Key_Up, Qt::AltModifier);
  QCOMPARE(controller->getDocument().m_lists.first().m_key, QStringLiteral("id:work"));
  bool named = false;
  {
    DialogAnswers dialog({QMessageBox::No}, [&](QMessageBox *box) {
      named = box->text().contains(QStringLiteral("Work renamed"));
    });
    QVERIFY(listMenu(QStringLiteral("id:work"), QStringLiteral("Delete")));
    QVERIFY(dialog.accepted());
  }
  QVERIFY(named);
  QVERIFY(controller->getDocument().findList(QStringLiteral("id:work")));
  const auto beforeDelete = window->getLatestContent();
  {
    DialogAnswers dialog({QMessageBox::Yes});
    QVERIFY(listMenu(QStringLiteral("id:work"), QStringLiteral("Delete")));
    QVERIFY(dialog.accepted());
  }
  QVERIFY(!controller->getDocument().findList(QStringLiteral("id:work")));
  QVERIFY(!controller->getDocument().findItem(QStringLiteral("id:alpha")));
  QVERIFY(!window->getLatestContent().contains(QLatin1String("Work-scoped separator")));
  QVERIFY(window->getLatestContent().contains(QLatin1String("File-scoped author comment")));
  window->undo();
  QCOMPARE(window->getLatestContent(), beforeDelete);
  auto *newList = control<QPushButton>(window, "todoNewList");
  QVERIFY(newList);
  QVERIFY(answerNewList(QStringLiteral("Empty"), [&] { newList->click(); }));
  const auto emptyKey = controller->getProjection().m_listKey;
  QVERIFY(controller->getDocument().findList(emptyKey)->m_items.isEmpty());
  // An empty-list removal needs no modal confirmation but remains one undo step.
  QVERIFY(listMenu(emptyKey, QStringLiteral("Delete")));
  QVERIFY(!QApplication::activeModalWidget());
  QVERIFY(!controller->getDocument().findList(emptyKey));
  window->undo();
  QVERIFY(controller->getDocument().findList(emptyKey));
  const auto saved = window->getLatestContent();
  QVERIFY(window->save());
  const auto buffer = window->getBuffer();
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QCOMPARE(readBytes(absolute(QStringLiteral("lists.todo"))), saved.toUtf8());
  const auto node = buffer.nodeId();
  QVERIFY(m_area->getController()->closeViewWindow(window->getViewWindowId(), false));
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QVERIFY(m_buffers->openBuffer(node).isValid());
  window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  description = control<QLabel>(window, "todoListDescription");
  QVERIFY(description && description->isVisible());
  QCOMPARE(description->text(), draft);
  QCOMPARE(window->getLatestContent(), saved);
}

void TestTodoViewWindow::descriptionDialogRejectsStaleOwner_data() {
  QTest::addColumn<int>("change");
  QTest::newRow("foreign-reload") << 0;
  QTest::newRow("task-selection") << 1;
  QTest::newRow("read-only") << 2;
}

void TestTodoViewWindow::descriptionDialogRejectsStaleOwner() {
  QFETCH(int, change);
  createArea();
  QVERIFY(openNote(QStringLiteral("stale-description.todo")).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto expected = c_source;
  bool chosen = false;
  QVERIFY(answerDialog(
      "todoListDescriptionDialog",
      [&](QDialog *p_dialog) {
        auto *input = control<PlainTextEdit>(p_dialog, "todoDescriptionTextEdit");
        if (!input)
          return false;
        input->setPlainText(QStringLiteral("Stale draft"));
        if (change == 0) {
          expected.replace("Team commitments", "Foreign description");
          if (!writeBytes(absolute(QStringLiteral("stale-description.todo")), expected) ||
              !window->reload())
            return false;
        } else if (change == 1) {
          window->getController()->setSelectedItemKey(QStringLiteral("id:beta"));
        } else {
          window->setMode(ViewWindowMode::Read);
        }
        p_dialog->accept();
        return true;
      },
      [&] {
        chosen = chooseButtonMenu(control<QPushButton>(window, "todoListMore"),
                                  "todoEditListDescriptionAction");
      }));
  QVERIFY(chosen);
  QCOMPARE(window->getLatestContent().toUtf8(), expected);
  QVERIFY(!window->isModified());
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
}

void TestTodoViewWindow::sidebarDropEvents_data() {
  QTest::addColumn<int>("width");
  QTest::addColumn<bool>("hasDefault");
  QTest::newRow("wide-existing-default") << 1000 << true;
  QTest::newRow("narrow-existing-default") << 600 << true;
  QTest::newRow("wide-create-default") << 1000 << false;
  QTest::newRow("narrow-create-default") << 600 << false;
}

void TestTodoViewWindow::sidebarDropEvents() {
  QFETCH(int, width);
  QFETCH(bool, hasDefault);
#ifdef Q_OS_MACOS
  if (width == 600 && hasDefault) {
    QSKIP("Cocoa intermittently maps the empty sidebar drop point to a list");
  }
#endif
  const QByteArray source = (hasDefault ? c_source : QByteArray()) +
                            "\n# Projects\n<!-- todo-group: {\"id\":\"projects\"} -->\n\n"
                            "## Last\n<!-- todo-list: {\"id\":\"last\"} -->\n\n"
                            "- [ ] Keep\n  <!-- todo-item: {\"id\":\"keep\"} -->\n";
  createArea();
  QVERIFY(openNote(QStringLiteral("sidebar-drops.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window);
  m_area->resize(width, 760);
  QVERIFY(showLists(window));
  auto *lists = control<QListView>(window, "todoLists");
  QVERIFY(activate(lists));
  auto *controller = window->getController();
  auto *model = controller->getListModel();
  const auto last = model->index(model->rowForKey(QStringLiteral("id:last")));
  lists->setCurrentIndex(last);
  lists->scrollTo(last);
  if (!hasDefault)
    QCOMPARE(last.row(), model->rowCount() - 1);
  const QPoint empty(lists->viewport()->width() / 2, lists->viewport()->height() - 5);
  QVERIFY(!lists->indexAt(empty).isValid());
  QVERIFY(dropOnSidebar(lists, last, empty));
  const auto *moved = controller->getDocument().findList(QStringLiteral("id:last"));
  QVERIFY(moved && controller->getDocument().groupForList(*moved)->m_isDefault);
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:keep"))->m_fields.m_title,
           QStringLiteral("Keep"));
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), source);

  const auto firstGroup = model->index(model->rowForGroup(QStringLiteral("id:projects")));
  lists->scrollTo(firstGroup);
  const auto groupRect = lists->visualRect(firstGroup);
  QVERIFY(dropOnSidebar(lists, model->index(model->rowForKey(QStringLiteral("id:last"))),
                        QPoint(groupRect.center().x(), groupRect.top() + 1)));
  const auto *defaultGroup = controller->getDocument().defaultGroup();
  QVERIFY(defaultGroup);
  QCOMPARE(controller->getDocument()
               .groupForList(*controller->getDocument().findList(QStringLiteral("id:last")))
               ->m_key,
           defaultGroup->m_key);
  QCOMPARE(model->rowForGroup(defaultGroup->m_key), -1);
  QCOMPARE(model->rowForKey(QStringLiteral("id:last")), model->rowCount() - 1);
  QVERIFY(model->index(model->rowForKey(QStringLiteral("id:last")))
              .data(TodoListModel::GroupIdRole)
              .toString()
              .isEmpty());
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), source);

  if (hasDefault) {
    auto work = model->index(model->rowForKey(QStringLiteral("id:work")));
    lists->scrollTo(work);
    QVERIFY(dropOnSidebar(lists, model->index(model->rowForKey(QStringLiteral("id:last"))),
                          lists->visualRect(work).center()));
    QCOMPARE(model->rowForKey(QStringLiteral("id:last")) + 1,
             model->rowForKey(QStringLiteral("id:work")));
    QVERIFY(controller->getDocument()
                .groupForList(*controller->getDocument().findList(QStringLiteral("id:last")))
                ->m_isDefault);
    window->undo();
    QCOMPARE(window->getLatestContent().toUtf8(), source);

    work = model->index(model->rowForKey(QStringLiteral("id:work")));
    lists->scrollTo(work);
    QVERIFY(dropOnSidebar(lists, model->index(model->rowForKey(QStringLiteral("id:personal"))),
                          lists->visualRect(work).center()));
    QCOMPARE(model->rowForKey(QStringLiteral("id:personal")) + 1,
             model->rowForKey(QStringLiteral("id:work")));
    window->undo();
    QCOMPARE(window->getLatestContent().toUtf8(), source);
    controller->setGroupExpanded(QStringLiteral("id:projects"), false);
    const auto group = model->index(model->rowForGroup(QStringLiteral("id:projects")));
    lists->scrollTo(group);
    QVERIFY(dropOnSidebar(lists, model->index(model->rowForKey(QStringLiteral("id:work"))),
                          lists->visualRect(group).center()));
    QCOMPARE(controller->getDocument()
                 .groupForList(*controller->getDocument().findList(QStringLiteral("id:work")))
                 ->m_key,
             QStringLiteral("id:projects"));
    QVERIFY(!controller->getProjection().m_collapsedGroups.contains(QStringLiteral("id:projects")));
    window->undo();
    QCOMPARE(window->getLatestContent().toUtf8(), source);
  }
}

void TestTodoViewWindow::sidebarGroupDropEvents_data() {
  QTest::addColumn<int>("width");
  QTest::addColumn<bool>("collapsed");
  QTest::newRow("wide-expanded") << 1000 << false;
  QTest::newRow("wide-collapsed") << 1000 << true;
  QTest::newRow("narrow-expanded") << 600 << false;
  QTest::newRow("narrow-collapsed") << 600 << true;
}

void TestTodoViewWindow::sidebarGroupDropEvents() {
  QFETCH(int, width);
  QFETCH(bool, collapsed);
  const QByteArray projects =
      "# Projects\n<!-- todo-group: {\"id\":\"projects\",\"extra\":true} -->\n\n"
      "<!-- Group comment -->\n\n"
      "## Project list\n<!-- todo-list: {\"id\":\"project-list\"} -->\n\n"
      "- [ ] Project task\n  <!-- todo-item: {\"id\":\"project-task\"} -->\n\n";
  const QByteArray leisure =
      "# Leisure\n<!-- todo-group: {\"id\":\"leisure\"} -->\n\n"
      "## Leisure list\n<!-- todo-list: {\"id\":\"leisure-list\"} -->\n\n"
      "- [ ] Leisure task\n  <!-- todo-item: {\"id\":\"leisure-task\"} -->\n\n";
  const auto source = c_source + "\n" + projects + leisure;
  const auto reordered = c_source + "\n" + leisure + projects;
  createArea();
  const auto buffer = openNote(QStringLiteral("group-drops.todo"), source);
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  m_area->resize(width, 760);
  QVERIFY(showLists(window));
  auto *lists = control<QListView>(window, "todoLists");
  QVERIFY(activate(lists));
  auto *controller = window->getController();
  auto *model = controller->getListModel();
  controller->setGroupExpanded(QStringLiteral("id:projects"), !collapsed);
  controller->setGroupExpanded(QStringLiteral("id:leisure"), !collapsed);
  const auto groupIndex = [model](const char *p_key) {
    return model->index(model->rowForGroup(QString::fromLatin1(p_key)));
  };
  const auto target = [lists, &groupIndex](const char *p_key, bool p_after) {
    const auto index = groupIndex(p_key);
    lists->scrollTo(index);
    const auto rect = lists->visualRect(index);
    return QPoint(rect.center().x(), rect.top() + rect.height() * (p_after ? 3 : 1) / 4);
  };
  // Header interiors, not the thin Qt insertion margins; downward skips all children.
  {
    class DropIndicatorStyle : public QProxyStyle {
    public:
      mutable int y = -1;
      void drawPrimitive(PrimitiveElement p_element, const QStyleOption *p_option,
                         QPainter *p_painter, const QWidget *p_widget = nullptr) const override {
        if (p_element == PE_IndicatorItemViewItemDrop)
          y = p_option->rect.top();
        QProxyStyle::drawPrimitive(p_element, p_option, p_painter, p_widget);
      }
    } style;
    lists->setStyle(&style);
    const auto restoreStyle = qScopeGuard([&] { lists->setStyle(nullptr); });
    const auto position = target("id:leisure", true);
    std::unique_ptr<QMimeData> mime(model->mimeData({groupIndex("id:projects")}));
    QVERIFY(mime);
    QDragEnterEvent enter(position, Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(lists->viewport(), &enter);
    QVERIFY(enter.isAccepted());
    QDragMoveEvent move(position, Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(lists->viewport(), &move);
    QVERIFY(move.isAccepted());
    lists->viewport()->repaint();
    const auto firstRoot = model->index(model->rowForKey(QStringLiteral("id:work")));
    QCOMPARE(style.y, lists->visualRect(firstRoot).top());
    QDropEvent drop(QPointF(position), Qt::MoveAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(lists->viewport(), &drop);
    QVERIFY(drop.isAccepted());
  }
  QCOMPARE(window->getLatestContent().toUtf8(), reordered);
  QCOMPARE(model->rowForGroup(QStringLiteral("id:leisure")), 6);
  QCOMPARE(model->rowForGroup(QStringLiteral("id:projects")), 8);
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
  window->redo();
  QCOMPARE(window->getLatestContent().toUtf8(), reordered);
  window->undo();

  // Adjacent unchanged gaps are accepted without adding an undo command.
  QVERIFY(dropOnSidebar(lists, groupIndex("id:projects"), target("id:leisure", false)));
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());

  std::unique_ptr<QMimeData> stale(model->mimeData({groupIndex("id:leisure")}));
  QVERIFY(stale);
  QVERIFY(dropOnSidebar(lists, groupIndex("id:leisure"), target("id:projects", false)));
  QCOMPARE(window->getLatestContent().toUtf8(), reordered);
  QVERIFY(!dropOnSidebar(lists, stale.get(), target("id:projects", true)));
  TodoListModel foreign(*m_services);
  foreign.setSnapshot(controller->getDocument(), controller->getProjection(), true,
                      model->getRevision());
  std::unique_ptr<QMimeData> foreignMime(
      foreign.mimeData({foreign.index(foreign.rowForGroup(QStringLiteral("id:leisure")))}));
  QVERIFY(foreignMime);
  QVERIFY(!dropOnSidebar(lists, foreignMime.get(), target("id:projects", true)));
  const auto root = model->index(model->rowForKey(QStringLiteral("id:work")));
  lists->scrollTo(root);
  QVERIFY(!dropOnSidebar(lists, groupIndex("id:projects"), lists->visualRect(root).center()));
  QCOMPARE(window->getLatestContent().toUtf8(), reordered);

  QVERIFY(window->save());
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QCOMPARE(readBytes(absolute(QStringLiteral("group-drops.todo"))), reordered);
  std::unique_ptr<QMimeData> writable(model->mimeData({groupIndex("id:leisure")}));
  QVERIFY(writable);
  window->setMode(ViewWindowMode::Read);
  QVERIFY(!dropOnSidebar(lists, writable.get(), target("id:projects", true)));
  QCOMPARE(window->getLatestContent().toUtf8(), reordered);
  const auto node = buffer.nodeId();
  QVERIFY(m_area->getController()->closeViewWindow(window->getViewWindowId(), false));
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QVERIFY(m_buffers->openBuffer(node).isValid());
  window = current();
  QVERIFY(window);
  QCOMPARE(window->getLatestContent().toUtf8(), reordered);
  QCOMPARE(window->getController()->getListModel()->rowForGroup(QStringLiteral("id:leisure")), 6);
}

void TestTodoViewWindow::sidebarMenusAndDuplication_data() {
  QTest::addColumn<int>("width");
  QTest::newRow("wide") << 1000;
  QTest::newRow("narrow") << 600;
}

void TestTodoViewWindow::sidebarMenusAndDuplication() {
  QFETCH(int, width);
  createArea();
  QVERIFY(openNote(QStringLiteral("menus.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  m_area->resize(width, 760);
  auto *editor = window->getTodoEditor();
  auto *controller = window->getController();
  auto *model = controller->getListModel();
  auto *lists = control<QListView>(window, "todoLists");
  const auto openListMenu = [&](const QString &p_key) -> QMenu * {
    if (!showLists(window) || !activate(lists))
      return nullptr;
    const auto index = model->index(model->rowForKey(p_key));
    if (!index.isValid())
      return nullptr;
    lists->scrollTo(index);
    const auto point = lists->visualRect(index).center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, lists->viewport()->mapToGlobal(point));
    QCoreApplication::sendEvent(lists->viewport(), &event);
    if (!QTest::qWaitFor([] { return QApplication::activePopupWidget(); }))
      return nullptr;
    return qobject_cast<QMenu *>(QApplication::activePopupWidget());
  };
  auto *menu = openListMenu(QStringLiteral("id:work"));
  QVERIFY(menu);
  QVERIFY(!control<QAction>(menu, "todoMoveListGroupAction")->isEnabled());
  menu->close();

  // Context menu must not open on empty space or smart-view rows (mouse or keyboard).
  {
    QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
    QVERIFY(showLists(window) && activate(lists));
    const QPoint empty(lists->viewport()->width() / 2, lists->viewport()->height() - 5);
    QVERIFY(!lists->indexAt(empty).isValid());
    QContextMenuEvent emptyEvent(QContextMenuEvent::Mouse, empty,
                                 lists->viewport()->mapToGlobal(empty));
    QCoreApplication::sendEvent(lists->viewport(), &emptyEvent);
    QCoreApplication::processEvents();
    QVERIFY(!QApplication::activePopupWidget());

    for (const auto smartView : {TodoViewKind::All, TodoViewKind::Tasks}) {
      const auto smartIndex = model->index(model->rowForView(smartView));
      QVERIFY(smartIndex.isValid());
      lists->scrollTo(smartIndex);
      const auto point = lists->visualRect(smartIndex).center();
      QContextMenuEvent smartEvent(QContextMenuEvent::Mouse, point,
                                   lists->viewport()->mapToGlobal(point));
      QCoreApplication::sendEvent(lists->viewport(), &smartEvent);
      QCoreApplication::processEvents();
      QVERIFY(!QApplication::activePopupWidget());

      QVERIFY(selectView(window, smartView));
      QVERIFY(showLists(window) && activate(lists));
      QContextMenuEvent smartKeyEvent(QContextMenuEvent::Keyboard, point,
                                      lists->viewport()->mapToGlobal(point));
      QCoreApplication::sendEvent(lists, &smartKeyEvent);
      QCoreApplication::processEvents();
      QVERIFY(!QApplication::activePopupWidget());
    }

    // Keyboard context menu on a real list still works.
    QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
    QVERIFY(showLists(window) && activate(lists));
    const auto workIndex = model->index(model->rowForKey(QStringLiteral("id:work")));
    const auto workPoint = lists->visualRect(workIndex).center();
    QContextMenuEvent workKeyEvent(QContextMenuEvent::Keyboard, workPoint,
                                   lists->viewport()->mapToGlobal(workPoint));
    QCoreApplication::sendEvent(lists, &workKeyEvent);
    QVERIFY(QTest::qWaitFor([] { return QApplication::activePopupWidget(); }));
    if (auto *popup = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
      popup->close();
    }

    // Keyboard context menu with cleared selection must not open even when currentIndex stays on
    // a real list.
    lists->clearSelection();
    QVERIFY(lists->currentIndex().isValid());
    QVERIFY(!lists->selectionModel()->isSelected(lists->currentIndex()));
    QContextMenuEvent unselectedKeyEvent(QContextMenuEvent::Keyboard, workPoint,
                                         lists->viewport()->mapToGlobal(workPoint));
    QCoreApplication::sendEvent(lists, &unselectedKeyEvent);
    QCoreApplication::processEvents();
    QVERIFY(!QApplication::activePopupWidget());

    // Keyboard context menu with cleared selection and currentIndex must not open even if a real
    // row is at the widget center.
    lists->setCurrentIndex({});
    const auto centerPoint = lists->viewport()->rect().center();
    QContextMenuEvent clearedKeyEvent(QContextMenuEvent::Keyboard, centerPoint,
                                      lists->viewport()->mapToGlobal(centerPoint));
    QCoreApplication::sendEvent(lists, &clearedKeyEvent);
    QCoreApplication::processEvents();
    QVERIFY(!QApplication::activePopupWidget());
  }

  QString projectKey, secondKey;
  QVERIFY(controller->addGroup(QStringLiteral("Projects"), &projectKey));
  QVERIFY(controller->addGroup(QStringLiteral("Research & Notes"), &secondKey));
  menu = openListMenu(QStringLiteral("id:work"));
  QVERIFY(menu);
  auto *move = control<QAction>(menu, "todoMoveListGroupAction");
  QVERIFY(move && move->menu() && move->isEnabled());
  QStringList destinations;
  for (auto *action : move->menu()->actions())
    destinations.append(action->data().toString());
  QCOMPARE(destinations, QStringList({projectKey, secondKey}));
  QVERIFY(chooseOpenGroupDestination(projectKey));
  QCOMPARE(controller->getDocument()
               .groupForList(*controller->getDocument().findList(QStringLiteral("id:work")))
               ->m_key,
           projectKey);
  menu = openListMenu(QStringLiteral("id:work"));
  QVERIFY(menu);
  QVERIFY(chooseOpenMenu("todoRemoveListFromGroupAction"));
  QVERIFY(controller->getDocument()
              .groupForList(*controller->getDocument().findList(QStringLiteral("id:work")))
              ->m_isDefault);
  window->undo();
  QCOMPARE(controller->getDocument()
               .groupForList(*controller->getDocument().findList(QStringLiteral("id:work")))
               ->m_key,
           projectKey);

  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  controller->setGroupExpanded(projectKey, false);
  const auto beforeCopy = window->getLatestContent();
  auto *more = control<QPushButton>(window, "todoListMore");
  QVERIFY(chooseButtonMenu(more, "todoDuplicateListAction"));
  const auto copyKey = controller->getProjection().m_listKey;
  QVERIFY(copyKey != QStringLiteral("id:work"));
  const auto *copy = controller->getDocument().findList(copyKey);
  QVERIFY(copy);
  QCOMPARE(controller->getDocument().groupForList(*copy)->m_key, projectKey);
  QVERIFY(!controller->getProjection().m_collapsedGroups.contains(projectKey));
  QCOMPARE(copy->m_description, QStringLiteral("Team commitments"));
  QCOMPARE(copy->m_items.size(), 3);
  const auto copiedTask = copy->m_items.first().m_key;
  QVERIFY(copiedTask != QStringLiteral("id:alpha"));
  QVERIFY(openTask(window, copiedTask));
  QVERIFY(typeText(control<QLineEdit>(window, "todoTitle"), QStringLiteral("Independent copy")));
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_title,
           QStringLiteral("Alpha"));
  // Autosave may separate typing groups; undo must still reach the pre-copy document.
  while (window->getLatestContent() != beforeCopy &&
         window->getSourceDocument()->isUndoAvailable()) {
    const auto beforeUndo = window->getLatestContent();
    window->undo();
    QVERIFY(window->getLatestContent() != beforeUndo);
  }
  QCOMPARE(window->getLatestContent(), beforeCopy);

  window->setMode(ViewWindowMode::Read);
  editor->focusGroup(projectKey);
  QVERIFY(openGroupMenu(window));
  menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  for (auto *action : menu->actions())
    QVERIFY(!action->isEnabled());
  menu->close();
  controller->setGroupExpanded(projectKey, true);
  menu = openListMenu(QStringLiteral("id:work"));
  QVERIFY(menu);
  auto *sort = control<QAction>(menu, "todoSortByAction");
  auto *copyText = control<QAction>(menu, "todoCopyAction");
  auto *copyMd = control<QAction>(menu, "todoCopyAsMarkdownAction");
  auto *copyHtml = control<QAction>(menu, "todoCopyAsHtmlAction");
  auto *exportMd = control<QAction>(menu, "todoExportToMarkdownAction");
  auto *exportHtml = control<QAction>(menu, "todoExportToHtmlAction");
  QVERIFY(sort && sort->isEnabled());
  QVERIFY(copyText && copyText->isEnabled());
  QCOMPARE(copyText->text(), QStringLiteral("Copy"));
  QVERIFY(copyMd && copyMd->isEnabled());
  QCOMPARE(menu->actions().indexOf(copyText) + 1, menu->actions().indexOf(copyMd));
  QVERIFY(copyHtml && copyHtml->isEnabled());
  QVERIFY(exportMd && exportMd->isEnabled());
  QVERIFY(exportHtml && exportHtml->isEnabled());
  for (auto *action : menu->actions()) {
    if (action->isSeparator() || action == sort || action == copyText || action == copyMd ||
        action == copyHtml || action == exportMd || action == exportHtml)
      continue;
    QVERIFY(!action->isEnabled());
  }
  QVERIFY(chooseOpenSort("todoSortImportanceAction"));
  QCOMPARE(controller->getProjection().m_sort, TodoSortOrder::Importance);
  QCOMPARE(taskTitles(window).first(), QStringLiteral("Beta"));
  QVERIFY(!controller->getTaskModel()->isReorderingEnabled());
  QCOMPARE(window->getLatestContent(), beforeCopy);
}

void TestTodoViewWindow::rootListsWideAndNarrow_data() {
  QTest::addColumn<int>("width");
  QTest::addColumn<bool>("hasRoots");
  QTest::newRow("wide-roots") << 1000 << true;
  QTest::newRow("narrow-roots") << 600 << true;
  QTest::newRow("wide-empty-default") << 1000 << false;
  QTest::newRow("narrow-empty-default") << 600 << false;
}

void TestTodoViewWindow::rootListsWideAndNarrow() {
  QFETCH(int, width);
  QFETCH(bool, hasRoots);
#ifdef Q_OS_MACOS
  if (width == 1000) {
    QSKIP("The wide quick-add destination menu intermittently fails to open on Cocoa");
  }
#endif
  QByteArray source =
      "# Projects\n<!-- todo-group: {\"id\":\"projects\"} -->\n\n"
      "## Grouped\n<!-- todo-list: {\"id\":\"grouped\"} -->\n\n"
      "- [ ] Custom task\n  <!-- todo-item: {\"id\":\"custom\"} -->\n\n"
      "# Default\n<!-- todo-group: {\"id\":\"named-default\"} -->\n\n"
      "## Named\n<!-- todo-list: {\"id\":\"named\"} -->\n\n"
      "- [ ] Literal task\n  <!-- todo-item: {\"id\":\"literal\"} -->\n\n"
      "# Private owner\n<!-- todo-group: {\"id\":\"default\",\"default\":true} -->\n\n";
  if (hasRoots) {
    source += "## Work\n<!-- todo-list: {\"id\":\"work\"} -->\n\n"
              "- [ ] Root task\n  <!-- todo-item: {\"id\":\"root\",\"important\":true} -->\n\n"
              "  > Root note\n\n"
              "## Personal\n<!-- todo-list: {\"id\":\"personal\"} -->\n\n"
              "- [ ] Home task\n  <!-- todo-item: {\"id\":\"home\"} -->\n";
  }
  createArea();
  QVERIFY(openNote(QStringLiteral("root-lists.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window);
  m_area->resize(width, 760);
  auto *editor = window->getTodoEditor();
  QTRY_COMPARE(editor->width() < 840, width < 840);
  QVERIFY(showLists(window));
  auto *controller = window->getController();
  auto *model = controller->getListModel();
  auto *taskModel = controller->getTaskModel();
  auto *lists = control<QListView>(window, "todoLists");
  const auto defaultKey = QStringLiteral("id:default");
  const int rootCount = hasRoots ? 2 : 0;
  QCOMPARE(controller->getDocument().m_groups.last().m_key, defaultKey);
  QCOMPARE(model->rowForGroup(defaultKey), -1);
  QCOMPARE(model->rowCount(), 10 + rootCount);
  QCOMPARE(model->rowForGroup(QStringLiteral("id:projects")), 6);
  const auto namedDefault = model->index(model->rowForGroup(QStringLiteral("id:named-default")));
  QCOMPARE(namedDefault.row(), 8);
  QVERIFY(namedDefault.data(TodoListModel::GroupRole).toBool());
  QCOMPARE(namedDefault.data(TodoListModel::TitleRole).toString(), QStringLiteral("Default"));
  controller->setGroupExpanded(defaultKey, false);
  QVERIFY(controller->getProjection().m_collapsedGroups.contains(defaultKey));
  for (int row = 10; row < 10 + rootCount; ++row) {
    const auto index = model->index(row);
    QVERIFY(!index.data(TodoListModel::GroupRole).toBool());
    QVERIFY(index.data(TodoListModel::GroupIdRole).toString().isEmpty());
    QVERIFY(index.data(TodoListModel::GroupTitleRole).toString().isEmpty());
    QVERIFY(index.data(TodoListModel::ExpandedRole).toBool());
    QVERIFY(!lists->isRowHidden(row));
    QCOMPARE(model->groupAt(row)->m_key, defaultKey);
  }
  if (hasRoots) {
    QCOMPARE(model->rowForKey(QStringLiteral("id:work")), 10);
    QCOMPARE(model->rowForKey(QStringLiteral("id:personal")), 11);
  }

  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QPointer<QMenu> destination = openQuickAddListMenu(window);
  const auto closeDestination = qScopeGuard([&] {
    if (destination)
      destination->close();
  });
  QVERIFY(destination);
  auto *grouped = quickAddListAction(destination, QStringLiteral("id:grouped"));
  auto *named = quickAddListAction(destination, QStringLiteral("id:named"));
  QVERIFY(grouped && named);
  QCOMPARE(grouped->text(), QStringLiteral("Projects / Grouped"));
  QCOMPARE(named->text(), QStringLiteral("Default / Named"));
  if (hasRoots) {
    auto *work = quickAddListAction(destination, QStringLiteral("id:work"));
    auto *personal = quickAddListAction(destination, QStringLiteral("id:personal"));
    QVERIFY(work && personal);
    QCOMPARE(work->text(), QStringLiteral("Work"));
    QCOMPARE(personal->text(), QStringLiteral("Personal"));
  }
  QTest::keyClick(destination, Qt::Key_Escape);
  QVERIFY(showLists(window));
  QVERIFY(typeText(control<QLineEdit>(window, "todoSearch"), QStringLiteral("task")));
  int rootTasks = 0;
  for (int row = 0; row < taskModel->rowCount(); ++row) {
    const auto index = taskModel->index(row);
    if (!index.data(TodoTaskModel::SectionRole).toBool() &&
        index.data(TodoTaskModel::SourceGroupIdRole).toString() == defaultKey) {
      ++rootTasks;
      QVERIFY(index.data(TodoTaskModel::SourceGroupNameRole).toString().isEmpty());
    }
  }
  QCOMPARE(rootTasks, rootCount);
  controller->setSearch(QStringLiteral("Private owner"));
  QVERIFY(taskTitles(window).isEmpty());
  QCOMPARE(taskModel->getActiveCount(), 0);
  QCOMPARE(taskModel->getCompletedCount(), 0);
  for (int row = 0; row < model->rowCount(); ++row)
    QCOMPARE(model->index(row).data(TodoListModel::IncompleteCountRole).toInt(), 0);
  controller->setSearch(QStringLiteral("Default"));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Literal task")}));
  if (hasRoots) {
    controller->setSearch(QStringLiteral("Work"));
    QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Root task")}));
    controller->setSearch(QStringLiteral("Root note"));
    QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Root task")}));
    controller->setSearch(QStringLiteral("Home task"));
    QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Home task")}));
  }
  controller->setSearch({});

  QVERIFY(showLists(window));
  auto *newList = control<QPushButton>(window, "todoNewList");
  QVERIFY(newList);
  QVERIFY(answerDialog(
      "todoNewListDialog",
      [&](QDialog *p_dialog) {
        auto *groups = control<QComboBox>(p_dialog, "todoNewListGroup");
        if (!groups || groups->count() != 3 || groups->itemText(0) != QLatin1String("No group") ||
            !groups->itemData(0).toString().isEmpty() ||
            !groups->currentData().toString().isEmpty() ||
            groups->itemData(1).toString() != QLatin1String("id:projects") ||
            groups->itemText(1) != QLatin1String("Projects") ||
            groups->itemData(2).toString() != QLatin1String("id:named-default") ||
            groups->itemText(2) != QLatin1String("Default"))
          return false;
        p_dialog->reject();
        return true;
      },
      [&] { newList->click(); }));

  controller->setView(TodoViewKind::Important);
  const auto before = controller->getProjection();
  const auto items = taskTitles(window);
  QSignalSpy taskReset(taskModel, &QAbstractItemModel::modelReset);
  editor->focusGroup(defaultKey);
  QCOMPARE(editor->selectedGroupKey(), defaultKey);
  QCOMPARE(lists->currentIndex().row(), hasRoots ? model->rowForKey(QStringLiteral("id:work"))
                                                 : model->rowForView(TodoViewKind::Important));
  controller->setGroupExpanded(QStringLiteral("id:projects"), false);
  QCOMPARE(lists->currentIndex().row(), hasRoots ? model->rowForKey(QStringLiteral("id:work"))
                                                 : model->rowForView(TodoViewKind::Important));
  QCOMPARE(editor->selectedGroupKey(), defaultKey);
  QCOMPARE(controller->getProjection().m_view, before.m_view);
  QCOMPARE(controller->getProjection().m_listKey, before.m_listKey);
  QCOMPARE(controller->getProjection().m_search, before.m_search);
  QCOMPARE(controller->getProjection().m_tag, before.m_tag);
  QCOMPARE(taskTitles(window), items);
  QCOMPARE(taskReset.size(), 0);
  window->setMode(ViewWindowMode::Read);
  QCOMPARE(lists->currentIndex().row(), hasRoots ? model->rowForKey(QStringLiteral("id:work"))
                                                 : model->rowForView(TodoViewKind::Important));
  for (int row = 9; row < 9 + rootCount; ++row)
    QVERIFY(!lists->isRowHidden(row));
  if (!hasRoots) {
    controller->setView(TodoViewKind::List, QStringLiteral("id:grouped"));
    editor->focusGroup(defaultKey);
    QCOMPARE(lists->currentIndex().data(TodoListModel::IdRole).toString(),
             QStringLiteral("id:grouped"));
    controller->setGroupExpanded(QStringLiteral("id:named-default"), false);
    QCOMPARE(lists->currentIndex().data(TodoListModel::IdRole).toString(),
             QStringLiteral("id:grouped"));
    QCOMPARE(editor->selectedGroupKey(), defaultKey);
    QCOMPARE(controller->getProjection().m_view, TodoViewKind::List);
    QCOMPARE(controller->getProjection().m_listKey, QStringLiteral("id:grouped"));
    QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Custom task")}));
  }
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(!window->isModified());
}

void TestTodoViewWindow::keyboardGroupsSkipDefault_data() {
  QTest::addColumn<int>("width");
  QTest::addColumn<int>("defaultPosition");
  QTest::newRow("wide-before") << 1000 << 0;
  QTest::newRow("wide-between") << 1000 << 1;
  QTest::newRow("wide-after") << 1000 << 3;
  QTest::newRow("narrow-before") << 600 << 0;
  QTest::newRow("narrow-between") << 600 << 1;
  QTest::newRow("narrow-after") << 600 << 3;
}

void TestTodoViewWindow::keyboardGroupsSkipDefault() {
  QFETCH(int, width);
  QFETCH(int, defaultPosition);
  QList<QByteArray> blocks = {"# A\n<!-- todo-group: {\"id\":\"a\"} -->\n\n",
                              "# B\n<!-- todo-group: {\"id\":\"b\"} -->\n\n",
                              "# C\n<!-- todo-group: {\"id\":\"c\"} -->\n\n"};
  blocks.insert(defaultPosition, "# Internal owner\n<!-- todo-group: {\"default\":true} -->\n\n"
                                 "## Root\n\n- [ ] Keep\n\n");
  QByteArray source;
  for (const auto &block : blocks)
    source += block;
  createArea();
  QVERIFY(openNote(QStringLiteral("keyboard-groups.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window);
  m_area->resize(width, 760);
  auto *editor = window->getTodoEditor();
  QTRY_COMPARE(editor->width() < 840, width < 840);
  auto *controller = window->getController();
  auto *model = controller->getListModel();
  auto *lists = control<QListView>(window, "todoLists");
  const auto groupOrder = [&] {
    QStringList keys;
    for (int row = 0; row < model->rowCount(); ++row) {
      const auto index = model->index(row);
      if (index.data(TodoListModel::GroupRole).toBool())
        keys.append(index.data(TodoListModel::GroupIdRole).toString());
    }
    return keys;
  };
  const QStringList originalOrder = {QStringLiteral("id:a"), QStringLiteral("id:b"),
                                     QStringLiteral("id:c")};
  QCOMPARE(groupOrder(), originalOrder);
  const auto undoSteps = window->getSourceDocument()->availableUndoSteps();
  editor->focusGroup(QStringLiteral("id:a"));
  QVERIFY(activate(lists));
  QTest::keyClick(lists, Qt::Key_Up, Qt::AltModifier);
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);
  QVERIFY(!window->isModified());
  editor->focusGroup(QStringLiteral("id:c"));
  QVERIFY(activate(lists));
  QTest::keyClick(lists, Qt::Key_Down, Qt::AltModifier);
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);
  QVERIFY(!window->isModified());

  struct Move {
    const char *key;
    Qt::Key direction;
    QStringList order;
  };
  const Move moves[] = {
      {"id:a", Qt::Key_Down, {"id:b", "id:a", "id:c"}},
      {"id:b", Qt::Key_Up, {"id:b", "id:a", "id:c"}},
      {"id:b", Qt::Key_Down, {"id:a", "id:c", "id:b"}},
      {"id:c", Qt::Key_Up, {"id:a", "id:c", "id:b"}},
  };
  for (const auto &move : moves) {
    editor->focusGroup(QString::fromLatin1(move.key));
    QVERIFY(activate(lists));
    QTest::keyClick(lists, move.direction, Qt::AltModifier);
    QCOMPARE(groupOrder(), move.order);
    QCOMPARE(editor->selectedGroupKey(), QString::fromLatin1(move.key));
    QCOMPARE(model->rowForGroup(controller->getDocument().defaultGroup()->m_key), -1);
    QCOMPARE(model->index(model->rowCount() - 1).data(TodoListModel::TitleRole).toString(),
             QStringLiteral("Root"));
    const auto moved = window->getLatestContent();
    QVERIFY(moved.toUtf8() != source);
    window->undo();
    QCOMPARE(window->getLatestContent().toUtf8(), source);
    QCOMPARE(groupOrder(), originalOrder);
    window->redo();
    QCOMPARE(window->getLatestContent(), moved);
    QCOMPARE(groupOrder(), move.order);
    window->undo();
    QCOMPARE(window->getLatestContent().toUtf8(), source);
  }
}

void TestTodoViewWindow::keyboardListsSkipDefault_data() {
  QTest::addColumn<int>("width");
  QTest::newRow("wide") << 1000;
  QTest::newRow("narrow") << 600;
}

void TestTodoViewWindow::keyboardListsSkipDefault() {
  QFETCH(int, width);
  createArea();
  const QByteArray source =
      "# Default\n<!-- todo-group: {\"id\":\"default\",\"default\":true} -->\n\n"
      "## A\n<!-- todo-list: {\"id\":\"a\"} -->\n\n- [ ] A task\n\n"
      "## Tasks\n<!-- todo-list: {\"id\":\"inbox\",\"default\":true} -->\n\n"
      "- [ ] Default task\n\n"
      "## B\n<!-- todo-list: {\"id\":\"b\"} -->\n\n- [ ] B task\n";
  QVERIFY(openNote(QStringLiteral("keyboard-lists.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window);
  m_area->resize(width, 760);
  QTRY_COMPARE(window->getTodoEditor()->width() < 840, width < 840);
  auto *controller = window->getController();
  auto *model = controller->getListModel();
  auto *lists = control<QListView>(window, "todoLists");
  const auto listOrder = [&] {
    QStringList keys;
    for (int row = 0; row < model->rowCount(); ++row) {
      if (const auto *list = model->listAt(row))
        keys.append(list->m_key);
    }
    return keys;
  };
  const QStringList originalOrder = {QStringLiteral("id:a"), QStringLiteral("id:b")};
  QCOMPARE(listOrder(), originalOrder);
  QCOMPARE(model->rowForKey(QStringLiteral("id:inbox")), model->rowForView(TodoViewKind::Tasks));
  const auto undoSteps = window->getSourceDocument()->availableUndoSteps();
  for (const auto direction : {Qt::Key_Up, Qt::Key_Down}) {
    const auto key = direction == Qt::Key_Up ? QStringLiteral("id:a") : QStringLiteral("id:b");
    QVERIFY(selectView(window, TodoViewKind::List, key));
    QVERIFY(showLists(window));
    QVERIFY(activate(lists));
    QTest::keyClick(lists, direction, Qt::AltModifier);
    QCOMPARE(window->getLatestContent().toUtf8(), source);
    QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);
  }
  for (const auto direction : {Qt::Key_Down, Qt::Key_Up}) {
    const auto key = direction == Qt::Key_Down ? QStringLiteral("id:a") : QStringLiteral("id:b");
    QVERIFY(selectView(window, TodoViewKind::List, key));
    QVERIFY(showLists(window));
    QVERIFY(activate(lists));
    QTest::keyClick(lists, direction, Qt::AltModifier);
    QCOMPARE(listOrder(), QStringList({QStringLiteral("id:b"), QStringLiteral("id:a")}));
    QCOMPARE(controller->getProjection().m_listKey, key);
    QCOMPARE(lists->currentIndex().data(TodoListModel::IdRole).toString(), key);
    QVERIFY(controller->getDocument().defaultTaskList());
    QCOMPARE(controller->getDocument().defaultTaskList()->m_key, QStringLiteral("id:inbox"));
    QCOMPARE(model->rowForKey(QStringLiteral("id:inbox")), model->rowForView(TodoViewKind::Tasks));
    const auto moved = window->getLatestContent();
    QVERIFY(moved.toUtf8() != source);
    window->undo();
    QCOMPARE(window->getLatestContent().toUtf8(), source);
    QCOMPARE(listOrder(), originalOrder);
    window->redo();
    QCOMPARE(window->getLatestContent(), moved);
    QCOMPARE(listOrder(), QStringList({QStringLiteral("id:b"), QStringLiteral("id:a")}));
    window->undo();
    QCOMPARE(window->getLatestContent().toUtf8(), source);
  }
}

void TestTodoViewWindow::nativeGroupsWideAndNarrow_data() {
  QTest::addColumn<int>("width");
  QTest::newRow("wide") << 1000;
  QTest::newRow("narrow") << 600;
}

void TestTodoViewWindow::nativeGroupsWideAndNarrow() {
  QFETCH(int, width);
#ifdef Q_OS_MACOS
  QSKIP("Native group menu actions are unreliable on Cocoa");
#endif
  createArea();
  auto source = c_source;
  source.replace("# Default\n<!-- todo-group: {\"id\":\"default\",\"default\":true} -->\n\n",
                 "# Internal\n<!-- todo-group: {\"id\":\"default\",\"default\":true} -->\n\n"
                 "# Team\n<!-- todo-group: {\"id\":\"team\"} -->\n\n");
  const auto buffer = openNote(QStringLiteral("groups.todo"), source);
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  m_area->resize(width, 760);
  auto *editor = window->getTodoEditor();
  auto *controller = window->getController();
  auto *model = controller->getListModel();
  auto *taskModel = controller->getTaskModel();
  auto *lists = control<QListView>(window, "todoLists");
  auto *newGroup = control<QPushButton>(window, "todoNewGroup");
  auto *newList = control<QPushButton>(window, "todoNewList");
  QVERIFY(lists && newGroup && newList);
  QTRY_COMPARE(editor->width() < 840, width < 840);
  QVERIFY(showLists(window));
  QTRY_VERIFY(newGroup->isVisible() && newList->isVisible());
  const auto defaultKey = QStringLiteral("id:default");
  const auto teamKey = QStringLiteral("id:team");
  const int teamRow = model->rowForGroup(teamKey);
  const int workRow = model->rowForKey(QStringLiteral("id:work"));
  QVERIFY(teamRow >= 0 && workRow >= 0);
  QVERIFY(model->groupAt(teamRow));
  QCOMPARE(model->groupAt(workRow)->m_key, teamKey);
  QCOMPARE(model->rowForGroup(defaultKey), -1);
  QVERIFY(!model->groupAt(0));
  QVERIFY(model->index(teamRow).data(TodoListModel::GroupRole).toBool());
  QVERIFY(!model->index(teamRow).data(TodoListModel::ViewKindRole).isValid());
  QCOMPARE(model->index(teamRow).data(TodoListModel::ListCountRole).toInt(), 2);
  QCOMPARE(model->index(teamRow).data(TodoListModel::IncompleteCountRole).toInt(), 3);
  const auto original = window->getLatestContent();
  const auto originalView = controller->getProjection().m_view;
  const auto originalList = controller->getProjection().m_listKey;
  const auto originalItems = taskTitles(window);
  const auto originalSelection = controller->getSelectedItemKey();
  editor->focusGroup(teamKey);
  QSignalSpy taskReset(taskModel, &QAbstractItemModel::modelReset);
  {
    QVERIFY(activate(lists));
    const auto index = model->index(teamRow);
    lists->scrollTo(index);
    QSignalSpy changes(model, &QAbstractItemModel::dataChanged);
    const auto expansionChanges = [&]() {
      int count = 0;
      for (const auto &change : changes) {
        if (change.at(2).value<QList<int>>().contains(TodoListModel::ExpandedRole))
          ++count;
      }
      return count;
    };
    const auto center = lists->visualRect(index).center();
    movePointer(lists->viewport(), center);
    QTRY_COMPARE(lists->viewport()->cursor().shape(), Qt::PointingHandCursor);
    QTest::mouseClick(lists->viewport(), Qt::LeftButton, Qt::NoModifier, center);
    QCOMPARE(editor->selectedGroupKey(), teamKey);
    QVERIFY(controller->getProjection().m_collapsedGroups.contains(teamKey));
    QVERIFY(lists->isRowHidden(workRow));
    const auto chevron = QPoint(lists->visualRect(index).right() - 22, center.y());
    QTest::mouseClick(lists->viewport(), Qt::LeftButton, Qt::NoModifier, chevron);
    QVERIFY(!lists->isRowHidden(workRow));
    movePointer(lists->viewport(), lists->visualRect(model->index(workRow)).center());
    QTRY_COMPARE(lists->viewport()->cursor().shape(), Qt::ArrowCursor);
    movePointer(lists->viewport(), lists->visualRect(model->index(0)).center());
    QTRY_COMPARE(lists->viewport()->cursor().shape(), Qt::ArrowCursor);
    movePointer(lists->viewport(),
                QPoint(lists->viewport()->width() / 2, lists->viewport()->height() - 8));
    QTRY_COMPARE(lists->viewport()->cursor().shape(), Qt::ArrowCursor);
    movePointer(lists->viewport(), center);
    QTRY_COMPARE(lists->viewport()->cursor().shape(), Qt::PointingHandCursor);
    movePointer(newGroup, newGroup->rect().center());
    QTRY_VERIFY(!lists->viewport()->testAttribute(Qt::WA_SetCursor));
    changes.clear();
    // Include the first click and the final release, not just MouseButtonDblClick.
    const auto doubleClick = [&]() {
      QTest::mouseClick(lists->viewport(), Qt::LeftButton, Qt::NoModifier, center);
      QTest::mouseDClick(lists->viewport(), Qt::LeftButton, Qt::NoModifier, center);
      QTest::mouseRelease(lists->viewport(), Qt::LeftButton, Qt::NoModifier, center);
    };
    doubleClick();
    QCOMPARE(expansionChanges(), 1);
    QVERIFY(lists->isRowHidden(workRow));
    doubleClick();
    QCOMPARE(expansionChanges(), 2);
    QVERIFY(!lists->isRowHidden(workRow));
    doubleClick();
    QCOMPARE(expansionChanges(), 3);
  }
  QVERIFY(controller->getProjection().m_collapsedGroups.contains(teamKey));
  QVERIFY(lists->isRowHidden(workRow));
  QCOMPARE(model->rowForKey(QStringLiteral("id:work")), workRow);
  QCOMPARE(taskReset.size(), 0);
  QCOMPARE(taskTitles(window), originalItems);
  QCOMPARE(controller->getSelectedItemKey(), originalSelection);
  QCOMPARE(controller->getProjection().m_view, originalView);
  QCOMPARE(controller->getProjection().m_listKey, originalList);
  QCOMPARE(window->getLatestContent(), original);
  QVERIFY(!window->isModified());
  auto *search = control<QLineEdit>(window, "todoSearch");
  QVERIFY(typeText(search, QStringLiteral("Team")));
  QCOMPARE(taskModel->getActiveCount(), 3);
  QCOMPARE(taskModel->getCompletedCount(), 1);
  for (int row = 0; row < taskModel->rowCount(); ++row) {
    const auto index = taskModel->index(row);
    if (!index.data(TodoTaskModel::SectionRole).toBool()) {
      QCOMPARE(index.data(TodoTaskModel::SourceGroupIdRole).toString(), teamKey);
      QCOMPARE(index.data(TodoTaskModel::SourceGroupNameRole).toString(), QStringLiteral("Team"));
    }
  }
  search->clear();
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  QVERIFY(!controller->getProjection().m_collapsedGroups.contains(teamKey));
  QVERIFY(!lists->isRowHidden(workRow));
  QCOMPARE(window->getLatestContent(), original);
  if (width >= 840) {
    QVERIFY(activate(lists));
    const auto index = model->index(workRow);
    lists->scrollTo(index);
    const auto point = lists->visualRect(index).center();
    QSignalSpy changes(model, &QAbstractItemModel::dataChanged);
    QTest::mouseClick(lists->viewport(), Qt::LeftButton, Qt::NoModifier, point);
    QTest::mouseDClick(lists->viewport(), Qt::LeftButton, Qt::NoModifier, point);
    QTest::mouseRelease(lists->viewport(), Qt::LeftButton, Qt::NoModifier, point);
    for (const auto &change : changes)
      QVERIFY(!change.at(2).value<QList<int>>().contains(TodoListModel::ExpandedRole));
    QVERIFY(!controller->getProjection().m_collapsedGroups.contains(teamKey));
    QVERIFY(!lists->isRowHidden(workRow));
    QCOMPARE(controller->getProjection().m_listKey, QStringLiteral("id:work"));
    QCOMPARE(window->getLatestContent(), original);
  }

  const auto createGroup = [&](const QString &p_title) {
    if (!showLists(window))
      return false;
    return answerDialog(
        "todoNewGroupDialog",
        [&](QDialog *p_dialog) {
          auto *name = control<QLineEdit>(p_dialog, "todoNewGroupName");
          if (!name)
            return false;
          name->setText(p_title);
          p_dialog->accept();
          return true;
        },
        [&] { newGroup->click(); });
  };
  QVERIFY(createGroup(QStringLiteral("Projects")));
  const auto projectKey = editor->selectedGroupKey();
  QVERIFY(!projectKey.isEmpty() && projectKey != defaultKey);
  QCOMPARE(controller->getDocument().findGroup(projectKey)->m_title, QStringLiteral("Projects"));
  QCOMPARE(controller->getDocument().findGroup(projectKey)->m_listCount, 0);
  QCOMPARE(controller->getProjection().m_listKey, QStringLiteral("id:work"));
  QCOMPARE(taskTitles(window), originalItems);
  QVERIFY(toggleGroupInSidebar(window));
  QVERIFY(controller->getProjection().m_collapsedGroups.contains(projectKey));
  QVERIFY(toggleGroupInSidebar(window));
  QVERIFY(!controller->getProjection().m_collapsedGroups.contains(projectKey));
  QVERIFY(createGroup(QStringLiteral("Scratch")));
  const auto scratchKey = editor->selectedGroupKey();
  const auto withScratch = window->getLatestContent();
  QVERIFY(chooseGroupMenu(window, "todoUngroupListsAction"));
  QVERIFY(!QApplication::activeModalWidget());
  QVERIFY(!controller->getDocument().findGroup(scratchKey));
  window->undo();
  QCOMPARE(window->getLatestContent(), withScratch);
  window->redo();
  QVERIFY(!controller->getDocument().findGroup(scratchKey));
  QVERIFY(createGroup(QStringLiteral("Archive")));
  const auto archiveKey = editor->selectedGroupKey();
  QVERIFY(archiveKey != projectKey);
  editor->focusGroup(archiveKey);
  QWidget *groupFocus = lists;
  QVERIFY(activate(groupFocus));
  QTest::keyClick(groupFocus, Qt::Key_Up, Qt::AltModifier);
  QCOMPARE(controller->getDocument().m_groups.at(2).m_key, archiveKey);
  QTest::keyClick(groupFocus, Qt::Key_Down, Qt::AltModifier);
  QCOMPARE(controller->getDocument().m_groups.last().m_key, archiveKey);
  bool renamedAction = false;
  QVERIFY(answerDialog(
      "todoRenameGroupDialog",
      [&](QDialog *p_dialog) {
        auto *name = control<QLineEdit>(p_dialog, "todoRenameGroupName");
        if (!name || name->text() != QLatin1String("Archive"))
          return false;
        name->setText(QStringLiteral("Reference"));
        p_dialog->accept();
        return true;
      },
      [&] { renamedAction = chooseGroupMenu(window, "todoRenameGroupAction"); }));
  QVERIFY(renamedAction);
  QCOMPARE(controller->getDocument().findGroup(archiveKey)->m_title, QStringLiteral("Reference"));
  bool listAction = false;
  QVERIFY(answerDialog(
      "todoNewListDialog",
      [&](QDialog *p_dialog) {
        auto *name = control<QLineEdit>(p_dialog, "todoNewListName");
        auto *group = control<QComboBox>(p_dialog, "todoNewListGroup");
        auto *accept = control<QPushButton>(p_dialog, "todoNewListAccept");
        if (!name || !group || !accept || group->currentData().toString() != archiveKey)
          return false;
        name->setText(QStringLiteral("Work"));
        accept->click();
        return true;
      },
      [&] { listAction = chooseGroupMenu(window, "todoGroupNewListAction"); }));
  QVERIFY(listAction);
  const auto referenceList = controller->getProjection().m_listKey;
  QVERIFY(referenceList != QLatin1String("id:work"));
  QCOMPARE(controller->getDocument()
               .groupForList(*controller->getDocument().findList(referenceList))
               ->m_key,
           archiveKey);
  QVERIFY(quickAdd(window, QStringLiteral("Reference task")));
  const auto referenceTask = controller->getSelectedItemKey();
  QVERIFY(showLists(window));
  QVERIFY(answerNewList(QStringLiteral("Inbox"), [&] { newList->click(); }));
  const auto inbox = controller->getProjection().m_listKey;
  QCOMPARE(
      controller->getDocument().groupForList(*controller->getDocument().findList(inbox))->m_key,
      defaultKey);
  QVERIFY(controller->getDocument().m_lists.last().m_key != inbox);
  QCOMPARE(editor->selectedGroupKey(), defaultKey);

  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  const auto alphaBefore = *controller->getDocument().findItem(QStringLiteral("id:alpha"));
  auto *listMore = control<QPushButton>(window, "todoListMore");
  QVERIFY(listMore && listMore->isVisible());
  QVERIFY(chooseButtonMenu(listMore, "todoRemoveListFromGroupAction"));
  QCOMPARE(controller->getDocument()
               .groupForList(*controller->getDocument().findList(QStringLiteral("id:work")))
               ->m_key,
           defaultKey);
  const auto moveTo = [&](const QString &p_groupKey) {
    if (!activate(listMore))
      return false;
    QTest::mouseClick(listMore, Qt::LeftButton);
    return chooseOpenGroupDestination(p_groupKey);
  };
  QVERIFY(moveTo(projectKey));
  QCOMPARE(controller->getDocument()
               .groupForList(*controller->getDocument().findList(QStringLiteral("id:work")))
               ->m_key,
           projectKey);
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_note,
           alphaBefore.m_fields.m_note);
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_steps.size(),
           alphaBefore.m_steps.size());
  const auto moved = window->getLatestContent();
  QVERIFY(showLists(window));
  QVERIFY(activate(lists));
  QTest::keyClick(lists, Qt::Key_Up, Qt::AltModifier);
  QCOMPARE(window->getLatestContent(), moved);
  QTest::keyClick(lists, Qt::Key_Down, Qt::AltModifier);
  QCOMPARE(window->getLatestContent(), moved); // The only list cannot cross its group boundary.
  window->undo();
  QCOMPARE(controller->getDocument()
               .groupForList(*controller->getDocument().findList(QStringLiteral("id:work")))
               ->m_key,
           defaultKey);
  window->redo();
  QCOMPARE(window->getLatestContent(), moved);
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  QPointer<QMenu> destination = openQuickAddListMenu(window);
  const auto closeDestination = qScopeGuard([&] {
    if (destination)
      destination->close();
  });
  QVERIFY(destination);
  auto *workDestination = quickAddListAction(destination, QStringLiteral("id:work"));
  auto *referenceDestination = quickAddListAction(destination, referenceList);
  QVERIFY(workDestination && referenceDestination);
  QCOMPARE(workDestination->text(), QStringLiteral("Projects / Work"));
  QCOMPARE(referenceDestination->text(), QStringLiteral("Reference / Work"));
  QTest::keyClick(destination, Qt::Key_Escape);

  editor->focusGroup(projectKey);
  QVERIFY(chooseGroupMenu(window, "todoUngroupListsAction"));
  QVERIFY(!QApplication::activeModalWidget());
  QVERIFY(!controller->getDocument().findGroup(projectKey));
  const auto *ungrouped = controller->getDocument().findList(QStringLiteral("id:work"));
  QVERIFY(ungrouped);
  QCOMPARE(controller->getDocument().groupForList(*ungrouped)->m_key, defaultKey);
  QVERIFY(controller->getDocument().findItem(QStringLiteral("id:alpha")));
  QVERIFY(controller->getDocument().findItem(referenceTask));
  QVERIFY(window->getLatestContent().contains(QStringLiteral("File-scoped author comment")));
  window->undo();
  QCOMPARE(window->getLatestContent(), moved);
  window->redo();
  const auto saved = window->getLatestContent();
  QVERIFY(saved.contains(QStringLiteral("\"version\":1")));
  QVERIFY(saved.contains(QStringLiteral("# Reference\n")));
  QVERIFY(saved.contains(QStringLiteral("## Work\n")));
  QVERIFY(window->save());
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QCOMPARE(readBytes(absolute(QStringLiteral("groups.todo"))), saved.toUtf8());

  window->setMode(ViewWindowMode::Read);
  QVERIFY(!newGroup->isEnabled() && !newList->isEnabled());
  QVERIFY(showLists(window));
  const auto archiveIndex = model->index(model->rowForGroup(archiveKey));
  QVERIFY(activate(lists));
  lists->scrollTo(archiveIndex);
  movePointer(lists->viewport(), lists->visualRect(archiveIndex).center());
  QTRY_COMPARE(lists->viewport()->cursor().shape(), Qt::PointingHandCursor);
  QTest::mouseClick(lists->viewport(), Qt::LeftButton, Qt::NoModifier,
                    lists->visualRect(archiveIndex).center());
  QCOMPARE(editor->selectedGroupKey(), archiveKey);
  QVERIFY(controller->getProjection().m_collapsedGroups.contains(archiveKey));
  QVERIFY(lists->isRowHidden(model->rowForKey(referenceList)));
  QTest::mouseClick(lists->viewport(), Qt::LeftButton, Qt::NoModifier,
                    lists->visualRect(archiveIndex).center());
  QVERIFY(!lists->isRowHidden(model->rowForKey(referenceList)));
  QVERIFY(openGroupMenu(window));
  auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  for (auto *action : menu->actions()) {
    if (action->isSeparator())
      continue;
    QVERIFY(!action->isEnabled());
  }
  menu->close();
  QVERIFY(toggleGroupInSidebar(window));
  QVERIFY(controller->getProjection().m_collapsedGroups.contains(archiveKey));
  editor->focusGroup(archiveKey);
  QVERIFY(activate(groupFocus));
  QTest::keyClick(groupFocus, Qt::Key_Up, Qt::AltModifier);
  QCOMPARE(window->getLatestContent(), saved);
  QVERIFY(!window->isModified());
  QVERIFY(!controller->ungroupLists(archiveKey));
  const auto node = buffer.nodeId();
  QVERIFY(m_area->getController()->closeViewWindow(window->getViewWindowId(), false));
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QVERIFY(m_buffers->openBuffer(node).isValid());
  window = current();
  QVERIFY(window);
  QCOMPARE(window->getLatestContent(), saved);
  QCOMPARE(window->getController()->getDocument().findGroup(archiveKey)->m_title,
           QStringLiteral("Reference"));
  QVERIFY(window->getController()->getDocument().findItem(referenceTask));
  QVERIFY(window->getController()->getProjection().m_collapsedGroups.isEmpty());
  QVERIFY(!window->isModified());
}

void TestTodoViewWindow::implicitDefaultAndGroupRecreation() {
  createArea();
  const QByteArray source =
      "<!-- file-owned -->\n\n## Inbox\n\n- [ ] Existing\n\n# Other\n\n## Elsewhere\n";
  QVERIFY(openNote(QStringLiteral("implicit.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *controller = window->getController();
  auto *editor = window->getTodoEditor();
  auto *newList = control<QPushButton>(window, "todoNewList");
  QVERIFY(newList);
  QVERIFY(controller->getDocument().defaultGroup());
  QCOMPARE(controller->getDocument().defaultGroup()->m_key, QStringLiteral("default:"));
  editor->focusGroup(QStringLiteral("default:"));
  auto *model = controller->getListModel();
  auto *lists = control<QListView>(window, "todoLists");
  QCOMPARE(model->rowForGroup(QStringLiteral("default:")), -1);
  QCOMPARE(lists->currentIndex().data(TodoListModel::TitleRole).toString(),
           QStringLiteral("Inbox"));
  QVERIFY(!lists->isRowHidden(lists->currentIndex().row()));
  QVERIFY(lists->currentIndex().data(TodoListModel::GroupIdRole).toString().isEmpty());
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(!window->isModified());
  QVERIFY(window->save());
  QCOMPARE(readBytes(absolute(QStringLiteral("implicit.todo"))), source);
  QVERIFY(answerNewList(QStringLiteral("New default list"), [&] { newList->click(); }));
  const auto createdKey = controller->getProjection().m_listKey;
  const auto defaultKey = controller->getDocument().defaultGroup()->m_key;
  QVERIFY(defaultKey.startsWith(QLatin1String("id:")));
  QVERIFY(!controller->getDocument().defaultGroup()->m_implicit);
  QCOMPARE(controller->getDocument().defaultGroup()->m_listCount, 2);
  QCOMPARE(controller->getDocument()
               .groupForList(*controller->getDocument().findList(createdKey))
               ->m_key,
           defaultKey);
  QVERIFY(controller->getDocument().m_lists.last().m_key != createdKey);
  const auto materialized = window->getLatestContent();
  QVERIFY(materialized.indexOf(QStringLiteral("# Default")) >
          materialized.indexOf(QStringLiteral("file-owned")));
  QVERIFY(materialized.indexOf(QStringLiteral("# Default")) <
          materialized.indexOf(QStringLiteral("## Inbox")));
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  window->redo();
  QCOMPARE(window->getLatestContent(), materialized);
  QCOMPARE(model->rowForGroup(defaultKey), -1);
  QCOMPARE(model->rowForKey(createdKey), model->rowCount() - 1);
  QVERIFY(selectView(window, TodoViewKind::List, createdKey));
  QVERIFY(
      chooseButtonMenu(control<QPushButton>(window, "todoListMore"), "todoDuplicateListAction"));
  const auto copyKey = controller->getProjection().m_listKey;
  QVERIFY(copyKey != createdKey);
  QVERIFY(controller->getDocument()
              .groupForList(*controller->getDocument().findList(copyKey))
              ->m_isDefault);
  QCOMPARE(model->rowForGroup(defaultKey), -1);
  const auto copyIndex = model->index(model->rowForKey(copyKey));
  QVERIFY(copyIndex.data(TodoListModel::GroupIdRole).toString().isEmpty());
  QVERIFY(!copyIndex.data(TodoListModel::GroupRole).toBool());
  window->undo();
  QCOMPARE(window->getLatestContent(), materialized);
  const auto otherKey = controller->getDocument().m_groups.last().m_key;
  editor->focusGroup(otherKey);
  QVERIFY(chooseGroupMenu(window, "todoUngroupListsAction"));
  QVERIFY(!controller->getDocument().findGroup(otherKey));
  QCOMPARE(controller->getDocument().defaultGroup()->m_key, defaultKey);
  QCOMPARE(controller->getDocument().defaultGroup()->m_listCount, 3);
  QVERIFY(window->getLatestContent().contains(QStringLiteral("file-owned")));
  QVERIFY(window->getLatestContent().contains(QStringLiteral("## Elsewhere")));
  QCOMPARE(model->rowForGroup(defaultKey), -1);
  QCOMPARE(model->rowCount(), 9);
  for (int row = 6; row < model->rowCount(); ++row) {
    QVERIFY(!model->index(row).data(TodoListModel::GroupRole).toBool());
    QVERIFY(model->index(row).data(TodoListModel::GroupIdRole).toString().isEmpty());
    QVERIFY(!lists->isRowHidden(row));
  }
  // Ungrouping an empty group removes only its container and is undoable.
  QVERIFY(controller->addGroup(QStringLiteral("Empty")));
  const auto emptyKey = controller->getDocument().m_groups.last().m_key;
  editor->focusGroup(emptyKey);
  QVERIFY(chooseGroupMenu(window, "todoUngroupListsAction"));
  QVERIFY(!QApplication::activeModalWidget());
  QVERIFY(!controller->getDocument().findGroup(emptyKey));
  window->undo();
  QVERIFY(controller->getDocument().findGroup(emptyKey));
}

void TestTodoViewWindow::groupDialogsRejectForeignReload() {
  createArea();
  const auto source = c_source + "\n# Projects\n<!-- todo-group: {\"id\":\"projects\"} -->\n";
  QVERIFY(openNote(QStringLiteral("group-modal.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *controller = window->getController();
  auto replacement = source;
  replacement.replace("# Projects", "# Reloaded");
  bool chosen = false;
  QVERIFY(answerDialog(
      "todoNewListDialog",
      [&](QDialog *p_dialog) {
        auto *name = control<QLineEdit>(p_dialog, "todoNewListName");
        auto *accept = control<QPushButton>(p_dialog, "todoNewListAccept");
        if (!name || !accept ||
            !writeBytes(absolute(QStringLiteral("group-modal.todo")), replacement) ||
            !window->reload())
          return false;
        name->setText(QStringLiteral("Stale list"));
        accept->click();
        return true;
      },
      [&] {
        window->getTodoEditor()->focusGroup(QStringLiteral("id:projects"));
        chosen = chooseGroupMenu(window, "todoGroupNewListAction");
      }));
  QVERIFY(chosen);
  QCOMPARE(window->getLatestContent().toUtf8(), replacement);
  QCOMPARE(controller->getDocument().m_lists.size(), 2);
  QVERIFY(!window->isModified());
  QVERIFY(openGroupMenu(window));
  auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  QPointer<QAction> staleRename = control<QAction>(menu, "todoRenameGroupAction");
  QVERIFY(staleRename);
  QVERIFY(writeBytes(absolute(QStringLiteral("group-modal.todo")), source));
  QVERIFY(window->reload());
  if (staleRename)
    staleRename->trigger();
  QVERIFY(!QApplication::activeModalWidget());
  if (auto *popup = QApplication::activePopupWidget())
    popup->close();
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(controller->getDocument().findGroup(QStringLiteral("id:projects")));
  QVERIFY(controller->getDocument().findItem(QStringLiteral("id:alpha")));
  QVERIFY(!window->isModified());
}

void TestTodoViewWindow::deletionConfirmationRejectsForeignReload() {
  createArea();
  auto store = std::make_shared<Store>();
  QVERIFY(m_buffers->openMemoryBuffer(storedSource(store)).isValid());
  auto *window = current();
  QVERIFY(window && openTask(window, QStringLiteral("id:alpha")));
  auto authoritative = c_source;
  authoritative.replace("Alpha", "Changed while confirmation was open");
  bool reloaded = false;
  DialogAnswers dialog({QMessageBox::Yes}, [&](QMessageBox *) {
    {
      QMutexLocker lock(&store->mutex);
      store->bytes = authoritative;
    }
    reloaded = window->reload();
  });
  QVERIFY(chooseTaskMenu(window, QStringLiteral("id:alpha"), "todoDeleteTaskAction"));
  QVERIFY(dialog.accepted());
  QVERIFY(reloaded);
  QCOMPARE(window->getLatestContent().toUtf8(), authoritative);
  const auto *item = window->getController()->getDocument().findItem(QStringLiteral("id:alpha"));
  QVERIFY(item);
  QCOMPARE(item->m_fields.m_title, QStringLiteral("Changed while confirmation was open"));
  QVERIFY(!window->isModified());
}

void TestTodoViewWindow::invalidSourceRecovery_data() {
  QTest::addColumn<QByteArray>("broken");
  auto malformed = c_source;
  malformed.replace("\"id\":\"alpha\"", "\"id\":");
  QTest::newRow("malformed-owned-json") << malformed;
  QTest::newRow("unquoted-root-prose") << c_source + "\nUnsupported loose prose\n";
  QTest::newRow("unaccounted-reference-definition")
      << c_source + "\n[hidden]: https://example.com\n";
}

void TestTodoViewWindow::invalidSourceRecovery() {
  QFETCH(QByteArray, broken);
  createArea();
  QVERIFY(openNote(QStringLiteral("broken.todo"), broken).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *banner = control<InlineBanner>(window, "todoDiagnosticBanner");
  auto *controller = window->getController();
  QVERIFY(banner);
  QTRY_VERIFY(window->getTodoEditor()->isVisible());
  QTRY_VERIFY(banner->isVisible());
  QVERIFY(!banner->getText().isEmpty());
  QVERIFY(!controller->getDocument().isValid());
  const int line = controller->getDocument().m_diagnostics.first().m_line;
  QVERIFY(banner->getText().contains(QString::number(line)));
  QCOMPARE(window->getLatestContent().toUtf8(), broken);
  QVERIFY(!controller->addList(QStringLiteral("Must not erase malformed source")));
  QCOMPARE(window->getLatestContent().toUtf8(), broken);
  QVERIFY(window->save());
  QCOMPARE(readBytes(absolute(QStringLiteral("broken.todo"))), broken);
  QVERIFY(writeBytes(absolute(QStringLiteral("broken.todo")), c_source));
  QVERIFY(window->reload());
  QVERIFY(controller->getDocument().isValid());
  QVERIFY(!banner->isVisible());
  QCOMPARE(window->getLatestContent().toUtf8(), c_source);
  QVERIFY(quickAdd(window, QStringLiteral("Recovered task")));
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), c_source);
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
  QVERIFY(window->save());
}

void TestTodoViewWindow::repeatedSaveAutosaveAndReopen_data() {
  QTest::addColumn<bool>("crlf");
  QTest::addColumn<bool>("eofNewline");
  QTest::newRow("lf-eof-newline") << false << true;
  QTest::newRow("lf-no-final-newline") << false << false;
  QTest::newRow("crlf-eof-newline") << true << true;
  QTest::newRow("crlf-no-final-newline") << true << false;
}

void TestTodoViewWindow::repeatedSaveAutosaveAndReopen() {
  QFETCH(bool, crlf);
  QFETCH(bool, eofNewline);
  createArea();
  QString initial =
      QString::fromUtf8("<!-- untouched α 😀 -->\n# Default\n"
                        "<!-- todo-group: {\"id\":\"default\",\"default\":true} -->\n\n"
                        "## 工作\n"
                        "<!-- todo-list: {\"id\":\"work\"} -->\n\n"
                        "- [ ] Café 😀\n  <!-- todo-item: {\"id\":\"alpha\"} -->");
  if (eofNewline)
    initial += QLatin1Char('\n');
  if (crlf)
    initial.replace(QStringLiteral("\n"), QStringLiteral("\r\n"));
  const auto buffer = openNote(QStringLiteral("unicode.todo"), initial.toUtf8());
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  QCOMPARE(window->getLatestContent(), initial);
  QVERIFY(!window->getSourceDocument()->toPlainText().contains(QLatin1Char('\r')));
  auto *controller = window->getController();
  auto fields = controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
  fields.m_checked = true;
  QVERIFY(controller->updateTask(QStringLiteral("id:alpha"), fields));
  const auto *completedAlpha = controller->getDocument().findItem(QStringLiteral("id:alpha"));
  QVERIFY(completedAlpha && completedAlpha->m_completedAt.isValid());
  const auto completedAtText =
      completedAlpha->m_properties.value(QStringLiteral("completedAt")).toString();
  QVERIFY(!completedAtText.isEmpty());
  const auto ending = crlf ? QStringLiteral("\r\n") : QStringLiteral("\n");
  const auto completedMeta = TodoDocument::encodeMetadata(
      QStringLiteral("todo-item"), QJsonObject{{QStringLiteral("id"), QStringLiteral("alpha")},
                                               {QStringLiteral("completedAt"), completedAtText}});
  QString expected = QStringLiteral("<!-- todo: {\"version\":1} -->") + ending + ending + initial;
  expected.replace(QStringLiteral("- [ ]"), QStringLiteral("- [x]"));
  expected.replace(QStringLiteral("<!-- todo-item: {\"id\":\"alpha\"} -->"), completedMeta);
  QCOMPARE(window->getLatestContent(), expected);
  QVERIFY(window->save());
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QCOMPARE(readBytes(absolute(QStringLiteral("unicode.todo"))), expected.toUtf8());
  QVERIFY(!window->isModified());
  QCOMPARE(window->getLatestContent(), expected);
  QVERIFY(window->save());
  QCOMPARE(readBytes(absolute(QStringLiteral("unicode.todo"))), expected.toUtf8());
  fields.m_title = QString::fromUtf8("Révisé 🗓");
  QVERIFY(controller->updateTask(QStringLiteral("id:alpha"), fields));
  expected.replace(QString::fromUtf8("Café 😀"), fields.m_title);
  QCOMPARE(window->getLatestContent(), expected);
  auto *timer = m_buffers->asQObject()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
  QVERIFY(timer);
  timer->setInterval(60 * 60 * 1000);
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()) && !window->isModified());
  QCOMPARE(readBytes(absolute(QStringLiteral("unicode.todo"))), expected.toUtf8());
  QCOMPARE(window->getLatestContent(), expected);
  fields.m_checked = false;
  QVERIFY(controller->updateTask(QStringLiteral("id:alpha"), fields));
  expected.replace(QStringLiteral("- [x]"), QStringLiteral("- [ ]"));
  expected.replace(completedMeta, QStringLiteral("<!-- todo-item: {\"id\":\"alpha\"} -->"));
  QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()) && !window->isModified());
  QCOMPARE(window->getLatestContent(), expected);
  QCOMPARE(readBytes(absolute(QStringLiteral("unicode.todo"))), expected.toUtf8());
  QCOMPARE(expected.endsWith(QLatin1Char('\n')), eofNewline);
  m_buffers->setAutoSavePolicy(AutoSavePolicy::None);
  const auto node = buffer.nodeId();
  const auto id = window->getViewWindowId();
  QPointer<TodoViewWindow> retired(window);
  QVERIFY(m_area->getController()->closeViewWindow(id, false));
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QVERIFY(retired.isNull());
  QVERIFY(m_buffers->openBuffer(node).isValid());
  window = current();
  QVERIFY(window);
  QCOMPARE(window->getLatestContent(), expected);
  QVERIFY(!window->isModified());
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
  QCOMPARE(
      window->getController()->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_title,
      fields.m_title);
}

void TestTodoViewWindow::autosaveIgnoresGlobalPolicy_data() {
  QTest::addColumn<bool>("memory");
  QTest::newRow("file") << false;
  QTest::newRow("memory-save-callback") << true;
}

void TestTodoViewWindow::autosaveIgnoresGlobalPolicy() {
  QFETCH(bool, memory);
  // No view owns the ordinary buffer: exercise the same service without opting in.
  const auto ordinary = openNote(QStringLiteral("ordinary.txt"), QByteArray("Original"));
  QVERIFY(ordinary.isValid());
  QString ordinaryDraft;
  m_buffers->registerActiveWriter(ordinary.id(), reinterpret_cast<quintptr>(this),
                                  [&]() { return ordinaryDraft; });
  const auto unregister = qScopeGuard([&]() {
    m_buffers->unregisterActiveWriter(ordinary.id(), reinterpret_cast<quintptr>(this));
  });
  createArea();
  auto store = std::make_shared<Store>();
  const auto buffer = memory ? m_buffers->openMemoryBuffer(storedSource(store))
                             : openNote(QStringLiteral("autosave.todo"));
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  auto *timer = m_buffers->asQObject()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
  QVERIFY(timer);
  timer->setInterval(3000);
  focusTasks(window);
  // Changes after opening the TODO must not remove its policy override or affect others.
  for (int policy : {0, 2, 0}) {
    m_buffers->syncAutoSavePolicy(policy);
    ordinaryDraft += QStringLiteral("Ordinary edit");
    m_buffers->markDirty(ordinary.id());
    QVERIFY(quickAdd(window, QStringLiteral("Automatically saved task %1").arg(policy)));
    const auto expected = window->getLatestContent().toUtf8();
    QVERIFY(expected.contains("Automatically saved task"));
    QTRY_COMPARE_WITH_TIMEOUT(memory ? store->snapshot()
                                     : readBytes(absolute(QStringLiteral("autosave.todo"))),
                              expected, 10000);
    QTRY_VERIFY(!window->isModified());
    QVERIFY(m_buffers->syncNow(ordinary.id()));
    QCOMPARE(readBytes(absolute(QStringLiteral("ordinary.txt"))), QByteArray("Original"));
    if (!memory)
      QVERIFY(!QFileInfo::exists(BufferCoreService(m_context).getBackupPath(buffer.id())));
  }
  QPointer<TodoViewWindow> retired(window);
  QVERIFY(m_area->getController()->closeViewWindow(window->getViewWindowId(), false));
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QVERIFY(retired.isNull());
}

void TestTodoViewWindow::saveAndReloadFailuresRetainDraft() {
  createArea();
  auto store = std::make_shared<Store>();
  const auto buffer = m_buffers->openMemoryBuffer(storedSource(store));
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  QVERIFY(buffer.canSave() && buffer.canReload());
  QVERIFY(buffer.resolvedPath().isEmpty());
  focusTasks(window);
  QVERIFY(quickAdd(window, QStringLiteral("Keep this draft")));
  const auto draft = window->getLatestContent();
  {
    QMutexLocker lock(&store->mutex);
    store->saveError = VXCORE_ERR_IO;
    store->loadError = VXCORE_ERR_IO;
  }
  QVERIFY(!window->save());
  QVERIFY(window->isModified());
  QCOMPARE(window->getLatestContent(), draft);
  QCOMPARE(store->snapshot(), c_source);
  {
    DialogAnswers dialog({QMessageBox::Save, QMessageBox::Cancel});
    QVERIFY(!window->aboutToClose(false));
    QVERIFY(dialog.accepted());
  }
  QCOMPARE(window->getLatestContent(), draft);
  QVERIFY(window->isModified());
  {
    DialogAnswers dialog({QMessageBox::Discard});
    QVERIFY(!window->reload());
    QVERIFY(dialog.accepted());
  }
  QCOMPARE(window->getLatestContent(), draft);
  QVERIFY(window->isModified());
  {
    QMutexLocker lock(&store->mutex);
    store->saveError = VXCORE_OK;
    store->loadError = VXCORE_OK;
  }
  QVERIFY(window->save());
  QCOMPARE(store->snapshot(), draft.toUtf8());
  QVERIFY(!window->isModified());
  QVERIFY(window->save());
  QCOMPARE(store->snapshot(), draft.toUtf8());
}

void TestTodoViewWindow::dirtyReplacement_data() {
  QTest::addColumn<int>("answer");
  QTest::newRow("cancel-keeps-binding-and-undo") << int(QMessageBox::Cancel);
  QTest::newRow("save-then-rebind") << int(QMessageBox::Save);
  QTest::newRow("discard-then-rebind") << int(QMessageBox::Discard);
}

void TestTodoViewWindow::dirtyReplacement() {
  QFETCH(int, answer);
  createArea();
  m_config->getCoreConfig().setAlwaysOpenNotesInNewTabs(false);
  const auto first = openNote(QStringLiteral("replace-first.todo"));
  QVERIFY(first.isValid());
  auto *window = current();
  QVERIFY(window && openTask(window, QStringLiteral("id:alpha")));
  QVERIFY(typeText(control<QLineEdit>(window, "todoTitle"), QStringLiteral("Outgoing draft")));
  const auto draft = window->getLatestContent();
  const auto undoSteps = window->getSourceDocument()->availableUndoSteps();
  const QByteArray incoming = "# Default\n\n## Incoming\n\n- [ ] Replacement task\n";
  DialogAnswers dialog({static_cast<QMessageBox::StandardButton>(answer)});
  const auto second = openNote(QStringLiteral("replace-second.todo"), incoming);
  QVERIFY(dialog.accepted());
  QCOMPARE(current(), window);
  QCOMPARE(m_area->getCurrentViewSplit()->getViewWindowCount(), 1);
  if (answer == int(QMessageBox::Cancel)) {
    QCOMPARE(window->getBuffer().id(), first.id());
    QCOMPARE(window->getLatestContent(), draft);
    QCOMPARE(window->getSourceDocument()->availableUndoSteps(), undoSteps);
    QVERIFY(window->isModified());
    // Cancellation must restore controller binding/editability, not only pixels.
    focusTasks(window);
    QVERIFY(quickAdd(window, QStringLiteral("Still the outgoing document")));
  } else {
    QVERIFY(second.isValid());
    QCOMPARE(window->getBuffer().id(), second.id());
    QCOMPARE(window->getLatestContent().toUtf8(), incoming);
    QVERIFY(!window->getSourceDocument()->isUndoAvailable());
    QVERIFY(!window->getController()->getDocument().findItem(QStringLiteral("id:alpha")));
    QVERIFY(quickAdd(window, QStringLiteral("Only the replacement")));
    QVERIFY(window->save());
    QVERIFY(readBytes(absolute(QStringLiteral("replace-second.todo")))
                .contains("Only the replacement"));
  }
  QCOMPARE(readBytes(absolute(QStringLiteral("replace-first.todo"))),
           answer == int(QMessageBox::Save) ? draft.toUtf8() : c_source);
}

void TestTodoViewWindow::navigationModeListsAndTasks_data() {
  QTest::addColumn<int>("width");
  QTest::addColumn<bool>("readOnly");
  QTest::newRow("wide-edit") << 1400 << false;
  QTest::newRow("wide-read") << 1400 << true;
  QTest::newRow("narrow-edit") << 600 << false;
  QTest::newRow("narrow-read") << 600 << true;
}

void TestTodoViewWindow::navigationModeListsAndTasks() {
  QFETCH(int, width);
  QFETCH(bool, readOnly);
  createArea();
  const auto source = c_source + "\n# Projects\n<!-- todo-group: {\"id\":\"projects\"} -->\n\n"
                                 "## Grouped\n<!-- todo-list: {\"id\":\"grouped\"} -->\n";
  QVERIFY(openNote(QStringLiteral("navigation.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window);
  if (readOnly) {
    window->setMode(ViewWindowMode::Read);
  }
  m_area->resize(width, 760);
  auto *editor = window->getTodoEditor();
  auto *controller = window->getController();
  auto *lists = control<QListView>(window, "todoLists");
  auto *tasks = control<QListView>(window, "todoTasks");
  auto *listsButton = control<QPushButton>(window, "todoListsButton");
  auto *back = control<QToolButton>(window, "todoBack");
  auto *details = control<QScrollArea>(window, "todoDetailsScroll");
  QTRY_COMPARE(editor->width() < 840, width < 840);
  NavigationModeService navigation(m_config->getCoreConfig(), m_area.get());
  navigation.registerNavigationTarget(m_area.get());
  const auto unregister = qScopeGuard([&] { navigation.unregisterNavigationTarget(m_area.get()); });
  QVERIFY(activate(tasks));
  const auto revealLists = [&]() {
    if (width < 840) {
      QVERIFY(activateTodoHint(listsButton, listsButton->rect()));
      QTRY_VERIFY(lists->isVisible());
      for (const auto &target : navigationTargets(window)) {
        QVERIFY(target.m_widget != tasks->viewport());
      }
    }
  };
  const auto chooseList = [&](TodoViewKind p_kind, const QString &p_key = QString()) {
    revealLists();
    const auto index =
        controller->getListModel()->index(controller->getListModel()->rowForView(p_kind, p_key));
    QVERIFY(index.isValid());
    lists->scrollTo(index);
    QVERIFY(activateTodoHint(lists->viewport(), lists->visualRect(index)));
    QTRY_COMPARE(controller->getProjection().m_view, p_kind);
    if (p_kind == TodoViewKind::List) {
      QTRY_COMPARE(controller->getProjection().m_listKey, p_key);
    }
    QTRY_VERIFY(tasks->hasFocus());
  };
  chooseList(TodoViewKind::List, QStringLiteral("id:personal"));
  const auto gamma = controller->getTaskModel()->index(
      controller->getTaskModel()->rowForKey(QStringLiteral("id:gamma")));
  QVERIFY(activateTodoHint(tasks->viewport(), tasks->visualRect(gamma)));
  QTRY_COMPARE(controller->getSelectedItemKey(), QStringLiteral("id:gamma"));
  QTRY_VERIFY(details->isVisible());
  if (width < 840) {
    QVERIFY(!tasks->isVisible());
    QVERIFY(activateTodoHint(back, back->rect()));
    QTRY_VERIFY(tasks->isVisible() && tasks->hasFocus());
  }
  chooseList(TodoViewKind::Important);
  QCOMPARE(taskTitles(window), QStringList{QStringLiteral("Beta")});
  chooseList(TodoViewKind::List, QStringLiteral("id:work"));
  auto *model = controller->getTaskModel();
  const auto section = model->index(model->getActiveCount());
  QVERIFY(section.data(TodoTaskModel::SectionRole).toBool());
  QVERIFY(activateTodoHint(tasks->viewport(), tasks->visualRect(section)));
  QTRY_VERIFY(controller->getProjection().m_completedExpanded);
  const auto done = model->index(model->rowForKey(QStringLiteral("id:done")));
  QVERIFY(activateTodoHint(tasks->viewport(), tasks->visualRect(done)));
  QTRY_COMPARE(controller->getSelectedItemKey(), QStringLiteral("id:done"));
  QTRY_VERIFY(details->isVisible());
  if (width < 840) {
    QVERIFY(activateTodoHint(back, back->rect()));
    QTRY_VERIFY(tasks->hasFocus());
  }
  revealLists();
  const auto groupKey = QStringLiteral("id:projects");
  const auto group =
      controller->getListModel()->index(controller->getListModel()->rowForGroup(groupKey));
  lists->scrollTo(group);
  QVERIFY(activateTodoHint(lists->viewport(), lists->visualRect(group)));
  QTRY_VERIFY(controller->getProjection().m_collapsedGroups.contains(groupKey));
  QTRY_VERIFY(lists->hasFocus());
  QVERIFY(activateTodoHint(lists->viewport(), lists->visualRect(group)));
  QTRY_VERIFY(!controller->getProjection().m_collapsedGroups.contains(groupKey));
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
  QVERIFY(controller->getDocument().findItem(QStringLiteral("id:done"))->m_fields.m_checked);
  QVERIFY(!controller->getDocument().findItem(QStringLiteral("id:gamma"))->m_fields.m_checked);
}

void TestTodoViewWindow::navigationModeRejectsStaleTargets_data() {
  QTest::addColumn<QString>("change");
  for (const auto *change : {"filter", "sort", "source", "collection", "hide", "disable", "mode",
                             "replacement", "destroy"}) {
    QTest::newRow(change) << QString::fromLatin1(change);
  }
}

void TestTodoViewWindow::navigationModeRejectsStaleTargets() {
  QFETCH(QString, change);
  createArea();
  QVERIFY(openNote(QStringLiteral("stale-navigation.todo")).isValid());
  QPointer<TodoViewWindow> window(current());
  QVERIFY(window);
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *controller = window->getController();
  auto *tasks = control<QListView>(window, "todoTasks");
  QVERIFY(activate(tasks));
  const auto target =
      rowTarget(window, tasks, controller->getTaskModel()->rowForKey(QStringLiteral("id:beta")));
  QVERIFY(target.m_activate);
  if (change == QLatin1String("filter")) {
    controller->setSearch(QStringLiteral("Alpha"));
  } else if (change == QLatin1String("sort")) {
    controller->setSortOrder(TodoSortOrder::Importance);
  } else if (change == QLatin1String("source")) {
    QVERIFY(controller->renameList(QStringLiteral("id:work"), QStringLiteral("Renamed")));
  } else if (change == QLatin1String("collection")) {
    QVERIFY(!navigationTargets(window).isEmpty());
  } else if (change == QLatin1String("hide")) {
    window->hide();
    window->show();
  } else if (change == QLatin1String("disable")) {
    window->setEnabled(false);
  } else if (change == QLatin1String("mode")) {
    window->setMode(ViewWindowMode::Read);
  } else if (change == QLatin1String("replacement")) {
    m_config->getCoreConfig().setAlwaysOpenNotesInNewTabs(false);
    QVERIFY(openNote(QStringLiteral("replacement.todo")).isValid());
    QCOMPARE(current(), window.data());
  } else if (change == QLatin1String("destroy")) {
    const auto id = window->getViewWindowId();
    QVERIFY(m_area->getController()->closeViewWindow(id, true));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(window.isNull());
    target.m_activate();
    QVERIFY(!current());
    return;
  }
  const auto selection = controller->getSelectedItemKey();
  const auto source = window->getLatestContent();
  target.m_activate();
  QCOMPARE(controller->getSelectedItemKey(), selection);
  QVERIFY(!control<QScrollArea>(window, "todoDetailsScroll")->isVisible());
  QCOMPARE(window->getLatestContent(), source);
}

void TestTodoViewWindow::navigationModeVisibleRows() {
  createArea();
  auto source = c_source;
  source += "\n# Projects\n<!-- todo-group: {\"id\":\"projects\"} -->\n\n"
            "## Grouped\n<!-- todo-list: {\"id\":\"grouped\"} -->\n";
  for (int i = 0; i < 50; ++i) {
    source += "\n- [ ] Task " + QByteArray::number(i) + "\n  <!-- todo-item: {\"id\":\"task" +
              QByteArray::number(i) + "\"} -->\n";
  }
  QVERIFY(openNote(QStringLiteral("visible-navigation.todo"), source).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *controller = window->getController();
  auto *lists = control<QListView>(window, "todoLists");
  const auto group = QStringLiteral("id:projects");
  const int row = controller->getListModel()->rowForKey(QStringLiteral("id:grouped"));
  QVERIFY(activate(lists));
  lists->scrollTo(controller->getListModel()->index(row));
  const auto child = rowTarget(window, lists, row);
  QVERIFY(child.m_activate);
  controller->setGroupExpanded(group, false);
  QVERIFY(lists->isRowHidden(row));
  const auto previousView = controller->getProjection().m_listKey;
  child.m_activate();
  QCOMPARE(controller->getProjection().m_listKey, previousView);
  QVERIFY(controller->getProjection().m_collapsedGroups.contains(group));
  QVERIFY(!rowTarget(window, lists, row).m_activate);
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:grouped")));
  auto *tasks = control<QListView>(window, "todoTasks");
  auto *model = controller->getTaskModel();
  QVERIFY(activate(tasks));
  const int first = model->rowForKey(QStringLiteral("id:task0"));
  const int last = model->rowForKey(QStringLiteral("id:task49"));
  tasks->scrollToTop();
  QVERIFY(!rowTarget(window, tasks, last).m_activate);
  const auto old = rowTarget(window, tasks, first);
  QVERIFY(old.m_activate);
  tasks->scrollToBottom();
  const auto selected = controller->getSelectedItemKey();
  old.m_activate();
  QCOMPARE(controller->getSelectedItemKey(), selected);
  QVERIFY(!control<QScrollArea>(window, "todoDetailsScroll")->isVisible());
  QVERIFY(!rowTarget(window, tasks, first).m_activate);
  const auto bottom = rowTarget(window, tasks, last);
  QVERIFY(bottom.m_activate);
  bottom.m_activate();
  QCOMPARE(controller->getSelectedItemKey(), QStringLiteral("id:task49"));
  QVERIFY(control<QScrollArea>(window, "todoDetailsScroll")->isVisible());
  QCOMPARE(window->getLatestContent().toUtf8(), source);
}

void TestTodoViewWindow::navigationModeTitleCommitRetiresTarget() {
  createArea();
  QVERIFY(openNote(QStringLiteral("title-navigation.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *controller = window->getController();
  auto *title = control<QLineEdit>(window, "todoListTitle");
  auto *tasks = control<QListView>(window, "todoTasks");
  QVERIFY(typeText(title, QStringLiteral("Renamed")));
  const auto target =
      rowTarget(window, tasks, controller->getTaskModel()->rowForKey(QStringLiteral("id:beta")));
  QVERIFY(target.m_activate);
  const auto selected = controller->getSelectedItemKey();
  target.m_activate();
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:work"))->m_title,
           QStringLiteral("Renamed"));
  QCOMPARE(controller->getSelectedItemKey(), selected);
  QVERIFY(!control<QScrollArea>(window, "todoDetailsScroll")->isVisible());
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), c_source);
}

void TestTodoViewWindow::readOnlyNavigation_data() {
  QTest::addColumn<bool>("bufferReadOnly");
  QTest::newRow("explicit-read-mode") << false;
  QTest::newRow("read-only-buffer-in-edit-mode") << true;
}

void TestTodoViewWindow::readOnlyNavigation() {
  QFETCH(bool, bufferReadOnly);
  createArea();
  auto source =
      memorySource(QStringLiteral("Read-only planner"),
                   c_source + "\n# Projects\n<!-- todo-group: {\"id\":\"projects\"} -->\n\n"
                              "## Grouped\n<!-- todo-list: {\"id\":\"grouped\"} -->\n");
  source.readOnly = bufferReadOnly;
  FileOpenSettings settings;
  settings.m_mode = bufferReadOnly ? ViewWindowMode::Edit : ViewWindowMode::Read;
  settings.m_forceMode = true;
  QVERIFY(m_buffers->openMemoryBuffer(source, settings).isValid());
  auto *window = current();
  QVERIFY(window);
  window->applyFileOpenSettings(FileOpenSettings());
  QCOMPARE(window->getMode(), settings.m_mode);
  const auto before = window->getLatestContent();
  QVERIFY(openTask(window, QStringLiteral("id:alpha")));
  auto *title = control<QLineEdit>(window, "todoTitle");
  auto *add = control<QLineEdit>(window, "todoAddTask");
  auto *important = control<QToolButton>(window, "todoImportant");
  auto *note = control<SimpleMarkdownEditor>(window, "todoNote");
  QVERIFY(title && add && important && note);
  QVERIFY(title->isReadOnly() || !title->isEnabled());
  QVERIFY(add->isReadOnly() || !add->isEnabled());
  auto *destination = control<QToolButton>(window, "todoSelectList");
  auto *due = control<QToolButton>(window, "todoAddDueDate");
  QVERIFY(destination && due);
  QVERIFY(!control<QPushButton>(window, "todoAddButton"));
  QVERIFY(!destination->isEnabled());
  QVERIFY(!due->isEnabled());
  QVERIFY(!important->isEnabled());
  QVERIFY(note->isReadOnly());
  auto *newGroup = control<QPushButton>(window, "todoNewGroup");
  QVERIFY(newGroup && !newGroup->isEnabled());
  window->getTodoEditor()->focusGroup(QStringLiteral("id:projects"));
  QVERIFY(toggleGroupInSidebar(window));
  QVERIFY(window->getController()->getProjection().m_collapsedGroups.contains(
      QStringLiteral("id:projects")));
  auto *lists = control<QListView>(window, "todoLists");
  auto *model = window->getController()->getListModel();
  QVERIFY(lists->isRowHidden(model->rowForKey(QStringLiteral("id:grouped"))));
  QVERIFY(!lists->isRowHidden(model->rowForKey(QStringLiteral("id:work"))));
  QCOMPARE(model->rowForGroup(QStringLiteral("id:default")), -1);
  QVERIFY(!window->getController()->renameGroup(QStringLiteral("id:projects"),
                                                QStringLiteral("Blocked")));
  QVERIFY(!window->getController()->ungroupLists(QStringLiteral("id:projects")));
  QCOMPARE(window->getLatestContent(), before);
  QVERIFY(!window->getController()->removeTask(QStringLiteral("id:alpha")));
  QVERIFY(selectView(window, TodoViewKind::Tasks));
  auto *search = control<QLineEdit>(window, "todoSearch");
  QVERIFY(typeText(search, QStringLiteral("Gamma")));
  QCOMPARE(taskTitles(window), QStringList({QStringLiteral("Gamma")}));
  QVERIFY(window->getTodoEditor()->isVisible());
  QCOMPARE(window->getLatestContent(), before);
  QVERIFY(!window->isModified());
  if (!bufferReadOnly) {
    search->clear();
    window->setMode(ViewWindowMode::Edit);
    QVERIFY(quickAdd(window, QStringLiteral("Now editable")));
    const auto edited = window->getLatestContent();
    window->setNoteConversionFrozen(true);
    QVERIFY(!window->getController()->removeTask(QStringLiteral("id:alpha")));
    window->undo();
    QCOMPARE(window->getLatestContent(), edited);
    window->setNoteConversionFrozen(false);
    window->setEnabled(false);
    QVERIFY(!window->getController()->addList(QStringLiteral("Disabled")));
    window->setEnabled(true);
    QCOMPARE(window->getLatestContent(), edited);
  }
}

void TestTodoViewWindow::sharedBufferRejectsStaleGestures() {
  createArea();
  const auto buffer = openNote(QStringLiteral("shared.todo"));
  QVERIFY(buffer.isValid());
  auto *first = current();
  QVERIFY(first);
  const auto firstWorkspace = m_area->getController()->getCurrentWorkspaceId();
  focusTasks(first);
  m_area->getController()->splitViewSplit(firstWorkspace, Direction::Right, true);
  auto *second = current();
  QVERIFY(second && second != first);
  QCOMPARE(second->getBuffer().id(), buffer.id());
  const auto secondWorkspace = m_area->getController()->getCurrentWorkspaceId();
  const auto secondModel = second->getController()->getTaskModel();
  m_area->getController()->focusWindow(firstWorkspace, buffer.id());
  focusTasks(first);
  QVERIFY(quickAdd(first, QStringLiteral("Written in first split")));
  const auto autoSaved = first->getLatestContent();
  auto *timer = m_buffers->asQObject()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
  QVERIFY(timer);
  timer->setInterval(60 * 60 * 1000);
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()) && !first->isModified());
  QCOMPARE(readBytes(absolute(QStringLiteral("shared.todo"))), autoSaved.toUtf8());
  // Focus alone must refresh the inactive source after another window's autosave:
  // do not let an earlier rejected gesture accidentally perform this refresh.
  m_area->getController()->focusWindow(secondWorkspace, buffer.id());
  focusTasks(second);
  QTRY_COMPARE(second->getSourceDocument()->toPlainText(), autoSaved);
  QVERIFY(taskTitles(second).contains(QStringLiteral("Written in first split")));
  QVERIFY(!second->getSourceDocument()->isUndoAvailable());
  const auto staleIndex = secondModel->index(secondModel->rowForKey(QStringLiteral("id:alpha")));
  const int staleRevision = secondModel->getRevision();
  std::unique_ptr<QMimeData> staleDrag(secondModel->mimeData({staleIndex}));
  m_area->getController()->focusWindow(firstWorkspace, buffer.id());
  focusTasks(first);
  QVERIFY(quickAdd(first, QStringLiteral("Another foreign edit")));
  const auto authoritative = first->getLatestContent();
  QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()) && !first->isModified());
  QCOMPARE(readBytes(absolute(QStringLiteral("shared.todo"))), authoritative.toUtf8());
  m_buffers->setAutoSavePolicy(AutoSavePolicy::None);
  QSignalSpy rejected(second->getController(), &TodoViewWindowController::operationRejected);
  secondModel->checkedChangeRequested(QStringLiteral("id:alpha"), true, staleRevision);
  QVERIFY(!rejected.isEmpty());
  QCOMPARE(buffer.getContentRaw(), authoritative.toUtf8());
  QVERIFY(!secondModel->dropMimeData(staleDrag.get(), Qt::MoveAction, 0, 0, QModelIndex()));
  m_area->getController()->focusWindow(secondWorkspace, buffer.id());
  focusTasks(second);
  QTRY_COMPARE(second->getLatestContent(), authoritative);
  QVERIFY(!second->getController()
               ->getDocument()
               .findItem(QStringLiteral("id:alpha"))
               ->m_fields.m_checked);
  QVERIFY(!second->getSourceDocument()->isUndoAvailable());
  secondModel->setData(secondModel->index(secondModel->rowForKey(QStringLiteral("id:alpha"))),
                       Qt::Checked, Qt::CheckStateRole);
  QVERIFY(second->getController()
              ->getDocument()
              .findItem(QStringLiteral("id:alpha"))
              ->m_fields.m_checked);
  QVERIFY(m_buffers->syncNow(buffer.id()));
  const auto latest = second->getLatestContent();
  m_area->getController()->focusWindow(firstWorkspace, buffer.id());
  focusTasks(first);
  QTRY_COMPARE(first->getLatestContent(), latest);
  QVERIFY(first->save());
  QCOMPARE(readBytes(absolute(QStringLiteral("shared.todo"))), latest.toUtf8());
}

void TestTodoViewWindow::foreignReloadAndSameTypeReplacement() {
  createArea();
  const auto buffer = openNote(QStringLiteral("reload.todo"));
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window && openTask(window, QStringLiteral("id:alpha")));
  auto *title = control<QLineEdit>(window, "todoTitle");
  QVERIFY(typeText(title, QStringLiteral("Native draft")));
  QVERIFY(window->save());
  const auto model = window->getController()->getTaskModel();
  const auto index = model->index(model->rowForKey(QStringLiteral("id:alpha")));
  const auto oldRevision = model->getRevision();
  std::unique_ptr<QMimeData> payload(model->mimeData({index}));
  auto replacement = c_source;
  replacement.replace("Alpha", "Authoritative reload");
  QVERIFY(writeBytes(absolute(QStringLiteral("reload.todo")), replacement));
  QVERIFY(window->reload());
  QCOMPARE(window->getLatestContent().toUtf8(), replacement);
  QCOMPARE(title->text(), QStringLiteral("Authoritative reload"));
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
  QSignalSpy rejected(window->getController(), &TodoViewWindowController::operationRejected);
  model->checkedChangeRequested(QStringLiteral("id:alpha"), true, oldRevision);
  QVERIFY(!rejected.isEmpty());
  QCOMPARE(window->getLatestContent().toUtf8(), replacement);
  QVERIFY(!model->dropMimeData(payload.get(), Qt::MoveAction, 0, 0, QModelIndex()));
  QCOMPARE(window->getLatestContent().toUtf8(), replacement);
  // Reuse through the real ViewArea path, not a copied replacement hook.
  m_config->getCoreConfig().setAlwaysOpenNotesInNewTabs(false);
  FileOpenSettings settings;
  settings.m_mode = ViewWindowMode::Edit;
  const QByteArray nextSource = "# Default\n\n## Next\n\n- [ ] New binding\n";
  const auto next = openNote(QStringLiteral("next.todo"), nextSource, settings);
  QVERIFY(next.isValid());
  QCOMPARE(current(), window);
  QCOMPARE(window->getBuffer().id(), next.id());
  QVERIFY(window->supportsBufferReplacement());
  QCOMPARE(window->getLatestContent().toUtf8(), nextSource);
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
  QVERIFY(!window->getController()->getDocument().findItem(QStringLiteral("id:alpha")));
  QVERIFY(!window->getController()->removeTask(QStringLiteral("id:alpha")));
  model->checkedChangeRequested(QStringLiteral("id:alpha"), true, oldRevision);
  QCOMPARE(window->getLatestContent().toUtf8(), nextSource);
  QVERIFY(quickAdd(window, QStringLiteral("Only new buffer")));
  QVERIFY(window->save());
  QCOMPARE(readBytes(absolute(QStringLiteral("reload.todo"))), replacement);
  QVERIFY(readBytes(absolute(QStringLiteral("next.todo"))).contains("Only new buffer"));
}

void TestTodoViewWindow::paneWidthsSurviveLayoutChanges() {
  createArea();
  m_area->resize(1400, 760);
  QVERIFY(openNote(QStringLiteral("pane-widths.todo"),
                   c_source + "\n## Empty\n<!-- todo-list: {\"id\":\"empty\"} -->\n")
              .isValid());
  auto *window = current();
  QVERIFY(window);
  auto *splitter = control<QSplitter>(window, "todoSplitter");
  auto *details = control<QScrollArea>(window, "todoDetailsScroll");
  QVERIFY(splitter && details);
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  QVERIFY(openTask(window, QStringLiteral("id:alpha")));
  QTRY_VERIFY(details->width() > 0);
  const auto drag = [splitter](int p_index, int p_delta) {
    auto *handle = splitter->handle(p_index);
    QTRY_VERIFY(handle->isVisible());
    const auto start = handle->rect().center();
    const auto end = start + QPoint(p_delta, 0);
    QMouseEvent press(QEvent::MouseButtonPress, start, handle->mapToGlobal(start), Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(handle, &press);
    QMouseEvent move(QEvent::MouseMove, end, handle->mapToGlobal(end), Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QCoreApplication::sendEvent(handle, &move);
    const auto releasePosition = handle->rect().center();
    QMouseEvent release(QEvent::MouseButtonRelease, releasePosition,
                        handle->mapToGlobal(releasePosition), Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QCoreApplication::sendEvent(handle, &release);
  };
  const int originalLists = splitter->sizes()[0];
  drag(1, 60);
  QTRY_COMPARE(splitter->sizes()[0], originalLists + 60);
  const int originalDetails = details->width();
  drag(2, -100);
  QTRY_COMPARE(details->width(), originalDetails + 100);
  const int listsWidth = splitter->sizes()[0];
  const int detailsWidth = details->width();

  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:empty")));
  QTRY_VERIFY(details->isHidden());
  QTRY_COMPARE(splitter->sizes()[2], 0);
  QTRY_COMPARE(splitter->sizes()[0], listsWidth);
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:personal")));
  QVERIFY(openTask(window, QStringLiteral("id:gamma")));
  QTRY_COMPARE(details->width(), detailsWidth);
  window->getTodoEditor()->closeDetails();
  QTRY_VERIFY(details->isHidden());
  QTRY_COMPARE(splitter->sizes()[2], 0);
  drag(1, 40);
  QCOMPARE(m_config->getSessionConfig().getTodoEditorLayout().m_detailsWidth, detailsWidth);
  QTRY_COMPARE(splitter->sizes()[0], listsWidth + 40);
  QVERIFY(openTask(window, QStringLiteral("id:gamma")));
  QTRY_COMPARE(details->width(), detailsWidth);

  m_area->resize(600, 760);
  QTRY_COMPARE(splitter->count(), 1);
  m_area->resize(1400, 760);
  QTRY_COMPARE(splitter->count(), 3);
  QTRY_COMPARE(splitter->sizes()[0], listsWidth + 40);
  QTRY_COMPARE(details->width(), detailsWidth);
  window->getTodoEditor()->closeDetails();
  m_area->resize(600, 760);
  QTRY_COMPARE(splitter->count(), 1);
  m_area->resize(1400, 760);
  QTRY_COMPARE(splitter->count(), 3);
  QVERIFY(openTask(window, QStringLiteral("id:gamma")));
  QTRY_COMPARE(splitter->sizes()[0], listsWidth + 40);
  QTRY_COMPARE(details->width(), detailsWidth);

  // A tighter wide window can clamp geometry, but must not replace the preferred widths.
  m_area->resize(860, 760);
  QTRY_VERIFY(window->getTodoEditor()->width() < 900);
  m_area->resize(1400, 760);
  QTRY_COMPARE(splitter->sizes()[0], listsWidth + 40);
  QTRY_COMPARE(details->width(), detailsWidth);
  window->getTodoEditor()->closeDetails();
  QTRY_COMPARE(splitter->sizes()[2], 0);
  m_area->resize(600, 760);
  QTRY_COMPARE(splitter->count(), 1);

  QVERIFY(QMetaObject::invokeMethod(m_config.get(), "doWriteSessionConfig", Qt::DirectConnection));
  const auto resourcePaths = QDir::searchPaths(QStringLiteral("app"));
  ConfigMgr2 restarted(m_configCore.get());
  restarted.init();
  QDir::setSearchPaths(QStringLiteral("app"), resourcePaths);
  QCOMPARE(restarted.getSessionConfig().getTodoEditorLayout().m_listsWidth, listsWidth + 40);
  QCOMPARE(restarted.getSessionConfig().getTodoEditorLayout().m_detailsWidth, detailsWidth);
  ServiceLocator restoredServices;
  restoredServices.registerService(&restarted);
  restoredServices.registerService(m_theme.get());
  TodoEditor restored(restoredServices);
  restored.bindController(window->getController());
  restored.resize(600, 760);
  restored.show();
  QVERIFY(QTest::qWaitForWindowExposed(&restored));
  restored.resize(1400, 760);
  auto *restoredSplitter = control<QSplitter>(&restored, "todoSplitter");
  auto *restoredTasks = control<QListView>(&restored, "todoTasks");
  auto *restoredDetails = control<QScrollArea>(&restored, "todoDetailsScroll");
  QVERIFY(restoredSplitter && restoredTasks && restoredDetails);
  QTRY_COMPARE(restoredSplitter->sizes()[0], listsWidth + 40);
  QVERIFY(activate(restoredTasks));
  restoredTasks->setCurrentIndex(window->getController()->getTaskModel()->index(0));
  QTest::keyClick(restoredTasks, Qt::Key_Return);
  QTRY_VERIFY(restoredDetails->isVisible());
  QTRY_COMPARE(restoredDetails->width(), detailsWidth);
}

void TestTodoViewWindow::taskClickTogglesDetails_data() {
  QTest::addColumn<bool>("readOnly");
  QTest::addColumn<bool>("filtered");
  QTest::newRow("editable-list") << false << false;
  QTest::newRow("read-only-list") << true << false;
  QTest::newRow("editable-search") << false << true;
  QTest::newRow("read-only-search") << true << true;
}

void TestTodoViewWindow::taskClickTogglesDetails() {
  QFETCH(bool, readOnly);
  QFETCH(bool, filtered);
  createArea();
  m_area->resize(1400, 760);
  QVERIFY(openNote(QStringLiteral("click-details.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  if (readOnly)
    window->setMode(ViewWindowMode::Read);
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *search = control<QLineEdit>(window, "todoSearch");
  QVERIFY(search);
  if (filtered)
    QVERIFY(typeText(search, QStringLiteral("a")));
  auto *tasks = control<QListView>(window, "todoTasks");
  auto *details = control<QScrollArea>(window, "todoDetailsScroll");
  auto *title = control<QLineEdit>(window, "todoTitle");
  auto *back = control<QToolButton>(window, "todoBack");
  QVERIFY(tasks && details && title && back);
  auto *controller = window->getController();
  auto *model = controller->getTaskModel();
  const auto source = window->getLatestContent();
  if (filtered) {
    QCOMPARE(controller->getSelectedItemKey(), QStringLiteral("id:alpha"));
    QCOMPARE(tasks->currentIndex().row(), model->rowForKey(QStringLiteral("id:alpha")));
    QVERIFY(model->rowForKey(QStringLiteral("id:beta")) >= 0);
  }
  QVERIFY(activate(tasks));
  const auto click = [&](const QString &p_key, bool p_double = false) {
    const auto index = model->index(model->rowForKey(p_key));
    QVERIFY(index.isValid());
    // Keep the real focus transition into details between repeated presses.
    tasks->scrollTo(index);
    const auto point = tasks->visualRect(index).center();
    auto *host = tasks->window();
    const auto windowPoint = host->mapFromGlobal(tasks->viewport()->mapToGlobal(point));
    QTest::mousePress(host->windowHandle(), Qt::LeftButton, Qt::NoModifier, windowPoint);
    QTest::mouseRelease(host->windowHandle(), Qt::LeftButton, Qt::NoModifier, windowPoint);
    if (p_double) {
      QTest::mouseDClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
      QTest::mouseRelease(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
    }
  };
  click(QStringLiteral("id:alpha"));
  QTRY_VERIFY(details->isVisible());
  QCOMPARE(title->text(), QStringLiteral("Alpha"));
  const int detailsWidth = details->width();
  click(QStringLiteral("id:alpha"));
  QTRY_VERIFY(!details->isVisible());
  QCOMPARE(controller->getSelectedItemKey(), QStringLiteral("id:alpha"));
  QCOMPARE(tasks->currentIndex().row(), model->rowForKey(QStringLiteral("id:alpha")));
  QCOMPARE(search->text(), filtered ? QStringLiteral("a") : QString());
  QCOMPARE(controller->getProjection().m_search, search->text());
  QVERIFY(tasks->hasFocus());
  click(QStringLiteral("id:alpha"));
  QTRY_VERIFY(details->isVisible());
  QCOMPARE(details->width(), detailsWidth);
  click(QStringLiteral("id:alpha"));
  QTRY_VERIFY(!details->isVisible());
  QCOMPARE(controller->getSelectedItemKey(), QStringLiteral("id:alpha"));

  // Selection changes on press, before the body-click signal is delivered.
  click(QStringLiteral("id:beta"));
  QTRY_VERIFY(details->isVisible());
  QCOMPARE(title->text(), QStringLiteral("Beta"));
  QCOMPARE(controller->getSelectedItemKey(), QStringLiteral("id:beta"));
  QCOMPARE(search->text(), filtered ? QStringLiteral("a") : QString());
  QVERIFY(openTask(window, QStringLiteral("id:beta")));
  QTRY_VERIFY(title->hasFocus());
  click(QStringLiteral("id:beta"), true);
  QTRY_VERIFY(!details->isVisible());
  click(QStringLiteral("id:beta"));
  QTRY_VERIFY(details->isVisible());
  click(QStringLiteral("id:alpha"), true);
  QTRY_VERIFY(details->isVisible());
  QCOMPARE(title->text(), QStringLiteral("Alpha"));
  QCOMPARE(window->getLatestContent(), source);
  QVERIFY(!window->isModified());

  const auto alpha = model->index(model->rowForKey(QStringLiteral("id:alpha")));
  QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier,
                    taskControlPoint(tasks, alpha, TaskControl::Star));
  QTRY_VERIFY(details->isVisible());
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_important,
           !readOnly);
  click(QStringLiteral("id:alpha"));
  QTRY_VERIFY(!details->isVisible());

  m_area->resize(600, 760);
  QTRY_VERIFY(window->getTodoEditor()->width() < 840);
  click(QStringLiteral("id:alpha"));
  QTRY_VERIFY(details->isVisible());
  QVERIFY(!tasks->isVisible());
  QTest::mouseClick(back, Qt::LeftButton);
  QTRY_VERIFY(tasks->isVisible());
  click(QStringLiteral("id:alpha"));
  QTRY_VERIFY(details->isVisible());
}

void TestTodoViewWindow::noteFontTracksDetailsLabel() {
  qApp->setStyleSheet(m_theme->fetchQtStyleSheet());
  connect(m_theme.get(), &ThemeService::themeChanged, this,
          [this]() { qApp->setStyleSheet(m_theme->fetchQtStyleSheet()); });
  createArea();
  QVERIFY(openNote(QStringLiteral("note-font.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  QVERIFY(openTask(window, QStringLiteral("id:alpha")));
  auto *note = control<SimpleMarkdownEditor>(window, "todoNote");
  auto *label = control<QLabel>(window, "todoCreatedDate");
  QVERIFY(note && label);
  QTRY_VERIFY(note->isVisible() && label->isVisible());
  QTRY_COMPARE(note->getTextEdit()->font().pointSize(), QFontInfo(label->font()).pointSize());
  const auto source = window->getLatestContent();
  const auto noteText = note->toPlainText();
  auto labelFont = label->font();
  labelFont.setPointSize(15);
  label->setFont(labelFont);
  QTRY_COMPARE(note->getTextEdit()->font().pointSize(), 15);
  label->setStyleSheet(QStringLiteral("font-size: 20px;"));
  QTRY_COMPARE(note->getTextEdit()->font().pointSize(), QFontInfo(label->font()).pointSize());
  m_theme->switchTheme(QStringLiteral("aurora-light"));
  m_theme->refreshCurrentTheme();
  QTRY_COMPARE(note->getTextEdit()->font().pointSize(), QFontInfo(label->font()).pointSize());
  label->setStyleSheet(QString());
  label->setFont(QFont());
  m_theme->switchTheme(QStringLiteral("pure"));
  QTRY_COMPARE(note->getTextEdit()->font().pointSize(), QFontInfo(label->font()).pointSize());
  QCOMPARE(note->toPlainText(), noteText);
  QCOMPARE(window->getLatestContent(), source);
  QVERIFY(!window->isModified());
}

void TestTodoViewWindow::nativeLayoutsKeyboardAndTheme() {
  m_config->getWidgetConfig().setViewWindowLayoutMode(ViewWindowLayoutMode::ReadableWidth);
  m_config->getWidgetConfig().setReadableWidthMaxPx(600);
  qApp->setStyleSheet(m_theme->fetchQtStyleSheet());
  connect(m_theme.get(), &ThemeService::themeChanged, this,
          [this]() { qApp->setStyleSheet(m_theme->fetchQtStyleSheet()); });
  createArea();
  QVERIFY(openNote(QStringLiteral("layout.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *sidebar = control<QWidget>(window, "todoSidebar");
  auto *listsButton = control<QPushButton>(window, "todoListsButton");
  auto *tasks = control<QListView>(window, "todoTasks");
  auto *splitter = control<QSplitter>(window, "todoSplitter");
  auto *back = control<QToolButton>(window, "todoBack");
  QVERIFY(sidebar && listsButton && tasks && splitter && back);
  QTRY_VERIFY(sidebar->isVisible());
  QVERIFY(window->getTodoEditor()->width() >= 840);
  QTRY_COMPARE(window->getTodoEditor()->width(), window->contentsRect().width());
  QVERIFY(!listsButton->isVisible());
  auto *taskPane = control<QWidget>(window, "todoTaskPane");
  QVERIFY(taskPane);
  auto *model = window->getController()->getTaskModel();
  SelectedTitleSample selectedTitle;
  const auto titleReadable = [&]() {
    selectedTitle =
        selectedTitleSample(tasks, model->index(model->rowForKey(QStringLiteral("id:alpha"))));
    return selectedTitle.contrast >= 4.5;
  };
  QVERIFY(openTask(window, QStringLiteral("id:alpha")));
  QTRY_VERIFY2(titleReadable(), qPrintable(selectedTitle.description()));
  QTRY_VERIFY(control<QWidget>(window, "todoDetails")->isVisible());
  QVERIFY(tasks->isVisible());
  auto *detailsScroll = control<QScrollArea>(window, "todoDetailsScroll");
  QVERIFY(detailsScroll);
  QTRY_COMPARE(detailsScroll->horizontalScrollBar()->maximum(), 0);
  for (const char *name : {"todoStepChecked_0", "todoStepTitle_0", "todoStepMore_0", "todoDue"}) {
    auto *action = control<QWidget>(window, name);
    QVERIFY(action);
    const auto left = action->mapTo(detailsScroll->viewport(), QPoint()).x();
    QVERIFY2(left >= 0 && left + action->width() <= detailsScroll->viewport()->width(), name);
  }
  const auto source = window->getLatestContent();
  const auto selection = window->getController()->getSelectedItemKey();
  m_config->getWidgetConfig().setViewWindowLayoutMode(ViewWindowLayoutMode::FullWidth);
  m_config->getWidgetConfig().setReadableWidthMaxPx(480);
  m_config->getWidgetConfig().setViewWindowLayoutMode(ViewWindowLayoutMode::ReadableWidth);
  m_area->resize(600, 760);
  QTRY_VERIFY(!sidebar->isVisible());
  QVERIFY(window->getTodoEditor()->width() < 840);
  QTRY_COMPARE(window->getTodoEditor()->width(), window->contentsRect().width());
  QTRY_VERIFY(listsButton->isVisible());
  QVERIFY(back->isVisible());
  QVERIFY(!tasks->isVisible());
  QVERIFY(activate(back));
  QTest::keyClick(back, Qt::Key_Space);
  QTRY_VERIFY(tasks->isVisible());
  QVERIFY(tasks->hasFocus());
  QCOMPARE(window->getController()->getSelectedItemKey(), selection);
  QTest::keyClick(tasks, Qt::Key_F, Qt::ControlModifier);
  auto *search = control<QLineEdit>(window, "todoSearch");
  QVERIFY(search);
  QTRY_VERIFY(search->hasFocus() && sidebar->isVisible());
  QInputMethodEvent preedit(QStringLiteral("compose"), {});
  QCoreApplication::sendEvent(search, &preedit);
  QTest::keyClick(search, Qt::Key_Escape);
  QVERIFY(sidebar->isVisible());
  QInputMethodEvent clearPreedit;
  QCoreApplication::sendEvent(search, &clearPreedit);
  QTest::keyClick(search, Qt::Key_Escape);
  QTRY_VERIFY(!sidebar->isVisible() && listsButton->hasFocus());
  const auto paneGeometry = taskPane->geometry();
  const auto panePosition = taskPane->mapTo(window->getTodoEditor(), QPoint());
  QTest::mouseClick(listsButton, Qt::LeftButton);
  QTRY_VERIFY(sidebar->isVisible());
  QCOMPARE(taskPane->geometry(), paneGeometry);
  QCOMPARE(taskPane->mapTo(window->getTodoEditor(), QPoint()), panePosition);
  QTest::mouseClick(listsButton, Qt::LeftButton);
  QTRY_VERIFY(!sidebar->isVisible());
  QVERIFY(!listsButton->isChecked());
  QTest::mouseClick(listsButton, Qt::LeftButton);
  QTRY_VERIFY(sidebar->isVisible());
  const QPoint outside(tasks->viewport()->width() - 5, tasks->viewport()->height() - 5);
  QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, outside);
  QTRY_VERIFY(!sidebar->isVisible());
  QVERIFY(!listsButton->isChecked());
  window->getTodoEditor()->focusSearch();
  QTRY_VERIFY(search->hasFocus());
  QTest::keyClick(search, Qt::Key_Tab);
  QVERIFY(QApplication::focusWidget());
  QVERIFY(QApplication::focusWidget() != search);
  QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backtab);
  QTRY_VERIFY(search->hasFocus());
  window->getTodoEditor()->focusTasks();
  QTRY_VERIFY(tasks->hasFocus());
  QTest::keyClick(tasks, Qt::Key_Return);
  QTRY_VERIFY(back->isVisible());
  auto *title = control<QLineEdit>(window, "todoTitle");
  QVERIFY(title && activate(title));
  QTest::keyClick(title, Qt::Key_F, Qt::ControlModifier);
  QTRY_VERIFY(tasks->isVisible() && !detailsScroll->isVisible());
  QTRY_VERIFY(sidebar->isVisible() && search->hasFocus());
  QTest::keyClick(search, Qt::Key_Return);
  QTRY_VERIFY(!sidebar->isVisible() && tasks->hasFocus());
  QVERIFY(openTask(window, selection));
  QTest::keyClick(title, Qt::Key_Escape);
  QTRY_VERIFY(tasks->isVisible() && tasks->hasFocus());
  window->getTodoEditor()->focusSearch();
  QTRY_VERIFY(sidebar->isVisible());
  auto *note = control<SimpleMarkdownEditor>(window, "todoNote");
  QVERIFY(note);
  const auto light = note->getTextEdit()->palette().color(QPalette::Text);
  m_theme->switchTheme(QStringLiteral("everforest-dark"));
  QTRY_VERIFY(note->getTextEdit()->palette().color(QPalette::Text) != light);
  m_theme->refreshCurrentTheme();
  m_area->resize(1000, 760);
  QTRY_VERIFY(sidebar->isVisible() && !listsButton->isVisible());
  QTRY_COMPARE(window->getTodoEditor()->width(), window->contentsRect().width());
  QVERIFY(!listsButton->isChecked());
  QCOMPARE(splitter->widget(0), sidebar);
  window->getTodoEditor()->focusTasks();
  QVERIFY(sidebar->isVisible());
  QTRY_VERIFY2(titleReadable(), qPrintable(selectedTitle.description()));
  // Native's inactive alternate-base can be transparent black; selection must stay readable.
  m_theme->switchTheme(QStringLiteral("native"));
  QVERIFY(activate(tasks));
  QTRY_VERIFY2(titleReadable(), qPrintable(selectedTitle.description()));
  {
    QLineEdit otherWindow;
    otherWindow.resize(200, 40);
    otherWindow.show();
    QVERIFY(activate(&otherWindow));
    QTRY_VERIFY(!m_area->isActiveWindow());
    QTRY_VERIFY2(titleReadable(), qPrintable(selectedTitle.description()));
  }
  QVERIFY(activate(tasks));
  m_theme->switchTheme(QStringLiteral("pure"));
  QTRY_COMPARE(note->getTextEdit()->palette().color(QPalette::Text), light);
  QCOMPARE(window->getLatestContent(), source);
  QCOMPARE(window->getController()->getSelectedItemKey(), selection);
  QVERIFY(!window->isModified());
  QVERIFY(activate(tasks));
  QTest::keyClick(tasks, Qt::Key_Space);
  QVERIFY(window->getController()
              ->getDocument()
              .findItem(QStringLiteral("id:alpha"))
              ->m_fields.m_checked);
  window->undo();
  QCOMPARE(window->getLatestContent(), source);
  m_area->resize(600, 760);
  QTRY_VERIFY(listsButton->isVisible());
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:personal")));
  QVERIFY(quickAdd(window, QStringLiteral("Added in a narrow split")));
  const auto narrowKey = window->getController()->getSelectedItemKey();
  QVERIFY(openTask(window, narrowKey));
  QVERIFY(typeText(title, QStringLiteral("Edited in narrow details")));
  QCOMPARE(window->getController()->getDocument().findItem(narrowKey)->m_fields.m_title,
           QStringLiteral("Edited in narrow details"));
  window->undo();
  QCOMPARE(window->getController()->getDocument().findItem(narrowKey)->m_fields.m_title,
           QStringLiteral("Added in a narrow split"));
  QTRY_VERIFY(back->isVisible());
  QVERIFY(activate(back));
  QTest::keyClick(back, Qt::Key_Space);
  QVERIFY(tasks->isVisible() && tasks->hasFocus());
  for (const char *name :
       {"todoSearch", "todoAddTask", "todoTitle", "todoChecked", "todoImportant"}) {
    auto *widget = control<QWidget>(window, name);
    QVERIFY(widget);
    QVERIFY2(!widget->accessibleName().isEmpty(), name);
  }
}

void TestTodoViewWindow::bottomControlBarsStayAligned() {
  qApp->setStyleSheet(m_theme->fetchQtStyleSheet());
  connect(m_theme.get(), &ThemeService::themeChanged, this,
          [this]() { qApp->setStyleSheet(m_theme->fetchQtStyleSheet()); });
  createArea();
  m_area->resize(1280, 800);
  QVERIFY(openNote(QStringLiteral("bottom-bars.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *editor = window->getTodoEditor();
  QVERIFY(editor);
  QVERIFY(quickAdd(window, QStringLiteral("Dated alignment task")));
  const auto key = window->getController()->getSelectedItemKey();
  QVERIFY(openTask(window, key));

  auto *splitter = control<QSplitter>(window, "todoSplitter");
  auto *lists = control<QListView>(window, "todoLists");
  auto *tasks = control<QListView>(window, "todoTasks");
  auto *note = control<QWidget>(window, "todoNote");
  auto *creationArea = control<QWidget>(window, "todoCreationArea");
  auto *quickAddArea = control<QWidget>(window, "todoQuickAddArea");
  auto *detailsFooter = control<QWidget>(window, "todoDetailsFooter");
  auto *createdDate = control<QLabel>(window, "todoCreatedDate");
  QVERIFY(splitter && lists && tasks && note && creationArea && quickAddArea && detailsFooter &&
          createdDate);
  QTRY_VERIFY(detailsFooter->isVisible() && note->isVisible());

  const auto bottomY = [editor](const QWidget *p_widget) {
    return p_widget->mapTo(editor, QPoint(0, p_widget->height() - 1)).y();
  };
  const auto aligned = [&]() {
    const int h = creationArea->height();
    const int y = bottomY(lists);
    return h > 0 && quickAddArea->height() == h && detailsFooter->height() == h &&
           bottomY(tasks) == y && bottomY(note) == y;
  };

  QTRY_VERIFY2(aligned(), qPrintable(QStringLiteral("heights=%1,%2,%3 bottoms=%4,%5,%6")
                                         .arg(creationArea->height())
                                         .arg(quickAddArea->height())
                                         .arg(detailsFooter->height())
                                         .arg(bottomY(lists))
                                         .arg(bottomY(tasks))
                                         .arg(bottomY(note))));
  const int baseHeight = creationArea->height();

  // Theme switch must keep bottom bars equal and content bottoms aligned.
  m_theme->switchTheme(QStringLiteral("vscode-dark"));
  QApplication::processEvents();
  QTRY_VERIFY(aligned());
  m_theme->switchTheme(QStringLiteral("pure"));
  QApplication::processEvents();
  QTRY_VERIFY(aligned());

  // Direct font changes on the creation date label must grow and shrink all 3 bars together,
  // and narrowing/widening the details pane must grow/shrink wrapped footer height in sync.
  const QString originalCreatedText = createdDate->text();
  const QFont originalFont = createdDate->font();
  createdDate->setText(QStringLiteral("Created on Wednesday, September 30, 2026 at 12:34 PM"));
  QFont largeFont = originalFont;
  largeFont.setPointSize(qMax(15, QFontInfo(originalFont).pointSize() + 6));
  createdDate->setFont(largeFont);
  QTRY_VERIFY(creationArea->height() > baseHeight);
  QTRY_VERIFY(aligned());

  const auto initialSizes = splitter->sizes();
  QCOMPARE(initialSizes.size(), 3);
  const int totalWidth = initialSizes[0] + initialSizes[1] + initialSizes[2];
  const int wideDetails = 480;
  splitter->setSizes({initialSizes[0], totalWidth - initialSizes[0] - wideDetails, wideDetails});
  QApplication::processEvents();
  QTRY_VERIFY(creationArea->height() == creationArea->minimumHeight() && aligned());
  const int wideLargeHeight = creationArea->height();

  // Pick the widest narrower details pane that wraps the creation date label taller than
  // wideLargeHeight, avoiding excessive multi-line wrapping that overflows todoDetailsScroll on
  // shorter screens (e.g. macOS CI runners).
  const int actualWideDetails = splitter->sizes().value(2, wideDetails);
  const int labelWidthOverhead = qMax(0, actualWideDetails - createdDate->width());
  const auto footerMargins =
      detailsFooter->layout() ? detailsFooter->layout()->contentsMargins() : QMargins();
  const int footerVerticalMargins = footerMargins.top() + footerMargins.bottom();
  int narrowDetails = 220;
  if (createdDate->hasHeightForWidth()) {
    for (int width = actualWideDetails - 20; width >= 220; width -= 10) {
      const int labelWidth = width - labelWidthOverhead;
      if (labelWidth <= 0) {
        break;
      }
      const int wrappedH = createdDate->heightForWidth(labelWidth) + footerVerticalMargins;
      if (wrappedH > wideLargeHeight) {
        narrowDetails = width;
        if (width - 10 >= 220 && width - 10 - labelWidthOverhead > 0 &&
            createdDate->heightForWidth(width - 10 - labelWidthOverhead) + footerVerticalMargins ==
                wrappedH) {
          narrowDetails = width - 10;
        }
        break;
      }
    }
  }
  splitter->setSizes(
      {initialSizes[0], totalWidth - initialSizes[0] - narrowDetails, narrowDetails});
  QTRY_VERIFY2(detailsFooter->height() > wideLargeHeight,
               qPrintable(QStringLiteral("footerWidth=%1 footerHeight=%2 wideLargeHeight=%3")
                              .arg(detailsFooter->width())
                              .arg(detailsFooter->height())
                              .arg(wideLargeHeight)));
  QTRY_VERIFY2(aligned(),
               qPrintable(QStringLiteral("heights=%1,%2,%3 bottoms=%4,%5,%6 labelW=%7 footerW=%8 "
                                         "vscroll=%9")
                              .arg(creationArea->height())
                              .arg(quickAddArea->height())
                              .arg(detailsFooter->height())
                              .arg(bottomY(lists))
                              .arg(bottomY(tasks))
                              .arg(bottomY(note))
                              .arg(createdDate->width())
                              .arg(detailsFooter->width())
                              .arg(control<QScrollArea>(window, "todoDetailsScroll")
                                       ->verticalScrollBar()
                                       ->maximum())));
  const int wrappedHeight = creationArea->height();
  QVERIFY(wrappedHeight > wideLargeHeight);

  splitter->setSizes({initialSizes[0], totalWidth - initialSizes[0] - wideDetails, wideDetails});
  QTRY_VERIFY(creationArea->height() < wrappedHeight);
  QTRY_VERIFY(aligned());

  createdDate->setText(originalCreatedText);
  createdDate->setFont(originalFont);
  QTRY_COMPARE(creationArea->height(), baseHeight);
  QTRY_VERIFY(aligned());
}

void TestTodoViewWindow::zoomGesturesAreIgnored() {
  createArea();
  QVERIFY(openNote(QStringLiteral("fixed-scale.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  m_area->resize(1200, 800);
  QVERIFY(openTask(window, QStringLiteral("id:alpha")));
  auto *editor = window->getTodoEditor();
  auto *tasks = control<QListView>(window, "todoTasks");
  auto *heading = control<QLineEdit>(window, "todoListTitle");
  auto *note = control<SimpleMarkdownEditor>(window, "todoNote");
  QVERIFY(tasks && heading && note);
  const auto source = window->getLatestContent();
  const QVector<QWidget *> watched{editor, heading, tasks, note->getTextEdit()};
  for (auto mode : {ViewWindowMode::Edit, ViewWindowMode::Read}) {
    window->setMode(mode);
    for (QWidget *focus :
         {static_cast<QWidget *>(tasks), static_cast<QWidget *>(note->getTextEdit())}) {
      QVERIFY(activate(focus));
      QVector<QFont> fonts;
      for (auto *widget : watched)
        fonts.append(widget->font());
      const auto taskIndex = window->getController()->getTaskModel()->index(0);
      const auto rowHeight = tasks->visualRect(taskIndex).height();
      QVERIFY(rowHeight > 0);
      const auto notePointSize = note->editorFontPointSize();
      const auto verifyScale = [&] {
        for (int i = 0; i < watched.size(); ++i)
          QCOMPARE(watched.at(i)->font(), fonts.at(i));
        QCOMPARE(tasks->visualRect(taskIndex).height(), rowHeight);
        QCOMPARE(note->editorFontPointSize(), notePointSize);
        QCOMPARE(window->getLatestContent(), source);
        QVERIFY(!window->isModified());
      };
      for (auto key : {Qt::Key_Equal, Qt::Key_Plus, Qt::Key_Minus, Qt::Key_0}) {
        QTest::keyClick(focus, key, Qt::ControlModifier);
        verifyScale();
      }
      for (int delta : {120, -120}) {
        const QPoint position = window->rect().center();
        QWheelEvent wheel(position, window->mapToGlobal(position), {}, QPoint(0, delta),
                          Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &wheel);
        QVERIFY(wheel.isAccepted());
        verifyScale();
      }
    }
  }
}

void TestTodoViewWindow::groupSourceNavigation_data() {
  QTest::addColumn<QString>("needle");
  QTest::addColumn<int>("width");
  QTest::addColumn<QString>("groupKey");
  QTest::newRow("wide-heading") << QStringLiteral("# Empty") << 1000 << QStringLiteral("id:empty");
  QTest::newRow("wide-comment") << QStringLiteral("Empty group comment") << 1000
                                << QStringLiteral("id:empty");
  QTest::newRow("narrow-heading") << QStringLiteral("# Empty") << 600 << QStringLiteral("id:empty");
  QTest::newRow("narrow-comment") << QStringLiteral("Empty group comment") << 600
                                  << QStringLiteral("id:empty");
  QTest::newRow("wide-default-heading")
      << QStringLiteral("# Default") << 1000 << QStringLiteral("id:default");
  QTest::newRow("wide-default-comment")
      << QStringLiteral("Default group comment") << 1000 << QStringLiteral("id:default");
  QTest::newRow("narrow-default-heading")
      << QStringLiteral("# Default") << 600 << QStringLiteral("id:default");
  QTest::newRow("narrow-default-comment")
      << QStringLiteral("Default group comment") << 600 << QStringLiteral("id:default");
}

void TestTodoViewWindow::groupSourceNavigation() {
  QFETCH(QString, needle);
  QFETCH(int, width);
  QFETCH(QString, groupKey);
  createArea();
  auto source =
      c_source +
      QByteArray(
          "\n# Empty\n<!-- todo-group: {\"id\":\"empty\"} -->\n\n<!-- Empty group comment -->\n");
  source.replace("## Work", "## Tasks\n<!-- todo-list: {\"id\":\"inbox\",\"default\":true} -->\n\n"
                            "- [ ] Default task\n\n## Work");
  FileOpenSettings readMode;
  readMode.m_mode = ViewWindowMode::Read;
  readMode.m_forceMode = true;
  QVERIFY(openNote(QStringLiteral("group-navigation.todo"), source, readMode).isValid());
  auto *window = current();
  QVERIFY(window);
  m_area->resize(width, 760);
  QTRY_COMPARE(window->getTodoEditor()->width() < 840, width < 840);
  auto *controller = window->getController();
  controller->setView(TodoViewKind::Important);
  controller->setSearch(QStringLiteral("Beta"));
  controller->setSelectedItemKey(QStringLiteral("id:beta"));
  controller->setGroupExpanded(QStringLiteral("id:default"), false);
  const auto before = controller->getProjection();
  const auto items = taskTitles(window);
  const auto text = QString::fromUtf8(source);
  FileOpenSettings settings;
  settings.m_lineNumber = text.left(text.indexOf(needle)).count(QLatin1Char('\n'));
  window->applyFileOpenSettings(settings);
  QCOMPARE(window->getTodoEditor()->selectedGroupKey(), groupKey);
  QCOMPARE(controller->getProjection().m_view, before.m_view);
  QCOMPARE(controller->getProjection().m_listKey, before.m_listKey);
  QCOMPARE(controller->getProjection().m_search, before.m_search);
  QCOMPARE(controller->getProjection().m_tag, before.m_tag);
  QCOMPARE(controller->getProjection().m_collapsedGroups, before.m_collapsedGroups);
  QCOMPARE(taskTitles(window), items);
  QVERIFY(controller->getSelectedItemKey().isEmpty());
  auto *lists = control<QListView>(window, "todoLists");
  QTRY_VERIFY(lists && lists->isVisible() && lists->hasFocus());
  const bool defaultOwner = groupKey == QLatin1String("id:default");
  QCOMPARE(lists->currentIndex().data(TodoListModel::GroupRole).toBool(), !defaultOwner);
  QCOMPARE(lists->currentIndex().data(TodoListModel::IdRole).toString(),
           defaultOwner ? QStringLiteral("id:work") : groupKey);
  if (defaultOwner) {
    QVERIFY(lists->currentIndex().data(TodoListModel::GroupIdRole).toString().isEmpty());
    QVERIFY(!lists->isRowHidden(lists->currentIndex().row()));
  }
  QSignalSpy taskReset(controller->getTaskModel(), &QAbstractItemModel::modelReset);
  controller->setGroupExpanded(QStringLiteral("id:empty"), false);
  QCOMPARE(window->getTodoEditor()->selectedGroupKey(), groupKey);
  QCOMPARE(lists->currentIndex().data(TodoListModel::IdRole).toString(),
           defaultOwner ? QStringLiteral("id:work") : groupKey);
  QCOMPARE(controller->getProjection().m_view, before.m_view);
  QCOMPARE(controller->getProjection().m_listKey, before.m_listKey);
  QCOMPARE(controller->getProjection().m_search, before.m_search);
  QCOMPARE(controller->getProjection().m_tag, before.m_tag);
  QCOMPARE(taskTitles(window), items);
  QCOMPARE(taskReset.size(), 0);
  settings.m_lineNumber =
      text.left(text.indexOf(QStringLiteral("- [ ] Gamma"))).count(QLatin1Char('\n'));
  window->applyFileOpenSettings(settings);
  QCOMPARE(controller->getProjection().m_listKey, QStringLiteral("id:personal"));
  QCOMPARE(controller->getSelectedItemKey(), QStringLiteral("id:gamma"));
  QCOMPARE(controller->getProjection().m_groupKey, QStringLiteral("id:default"));
  QVERIFY(!controller->getProjection().m_collapsedGroups.contains(QStringLiteral("id:default")));
  QVERIFY(controller->getProjection().m_search.isEmpty());
  QCOMPARE(window->getMode(), ViewWindowMode::Read);
  QCOMPARE(window->getLatestContent().toUtf8(), source);
  QVERIFY(!window->isModified());
}

void TestTodoViewWindow::sourcePositionNavigation_data() {
  QTest::addColumn<QString>("needle");
  QTest::addColumn<QString>("itemKey");
  QTest::addColumn<QString>("listKey");
  QTest::newRow("task-boundary") << QStringLiteral("- [ ] Gamma") << QStringLiteral("id:gamma")
                                 << QStringLiteral("id:personal");
  QTest::newRow("completed") << QStringLiteral("- [x] Done") << QStringLiteral("id:done")
                             << QStringLiteral("id:work");
  QTest::newRow("list-boundary") << QStringLiteral("## Personal") << QString()
                                 << QStringLiteral("id:personal");
  QTest::newRow("default-task") << QStringLiteral("- [ ] Default task")
                                << QStringLiteral("id:default-task") << QStringLiteral("id:inbox");
  QTest::newRow("default-list") << QStringLiteral("## Tasks") << QString()
                                << QStringLiteral("id:inbox");
  QTest::newRow("group") << QStringLiteral("# Empty") << QString() << QString();
}

void TestTodoViewWindow::sourcePositionNavigation() {
  QFETCH(QString, needle);
  QFETCH(QString, itemKey);
  QFETCH(QString, listKey);
  createArea();
  QString canonical = QString::fromUtf8(c_source);
  canonical.replace(QStringLiteral("## Work"), QString::fromUtf8("## 工作 😀 Work"));
  canonical.replace(
      QStringLiteral("## 工作"),
      QStringLiteral("## Tasks\n<!-- todo-list: {\"id\":\"inbox\",\"default\":true} -->\n\n"
                     "- [ ] Default task\n  <!-- todo-item: {\"id\":\"default-task\"} -->\n\n"
                     "## 工作"));
  canonical += QStringLiteral("\n# Empty\n<!-- todo-group: {\"id\":\"empty\"} -->\n");
  auto raw = canonical;
  raw.replace(QStringLiteral("\n"), QStringLiteral("\r\n"));
  raw.prepend(QChar(0xfeff));
  auto source = memorySource(QStringLiteral("Exact source planner"), raw.toUtf8());
  source.readOnly = true;
  FileOpenSettings settings;
  settings.m_forceMode = true;
  settings.m_mode = ViewWindowMode::Read;
  QVERIFY(m_buffers->openMemoryBuffer(source, settings).isValid());
  auto *window = current();
  QVERIFY(window);
  QCOMPARE(window->getSourceDocument()->toPlainText(), canonical);
  auto *controller = window->getController();
  QVERIFY(controller->getDocument().isValid());
  controller->setView(TodoViewKind::MyDay);
  controller->setSearch(QStringLiteral("missing"));
  controller->setTagFilter(QStringLiteral("missing"));
  controller->setCompletedExpanded(false);
  focusTasks(window);
  auto *focus = QApplication::focusWidget();
  const auto before = window->getSourceDocument()->toPlainText();
  const int start = canonical.indexOf(needle);
  QVERIFY(start >= 0);
  settings.m_forceMode = false;
  settings.m_sourcePosition = {start, int(start + needle.size())};
  settings.m_cursorOffset = 0;
  settings.m_lineNumber = 0;
  settings.m_searchHighlight.m_isValid = true;
  settings.m_searchHighlight.m_currentMatchLine = 0;
  settings.m_searchHighlight.m_patterns = {QStringLiteral("not a task filter")};
  window->applyFileOpenSettings(settings);
  QCOMPARE(window->getMode(), ViewWindowMode::Read);
  QCOMPARE(QApplication::focusWidget(), focus);
  if (listKey.isEmpty()) {
    QCOMPARE(window->getTodoEditor()->selectedGroupKey(), QStringLiteral("id:empty"));
  } else {
    const bool defaultList = listKey == QLatin1String("id:inbox");
    QCOMPARE(controller->getProjection().m_view,
             defaultList ? TodoViewKind::Tasks : TodoViewKind::List);
    QCOMPARE(controller->getProjection().m_listKey, defaultList ? QString() : listKey);
    QVERIFY(controller->getProjection().m_search.isEmpty());
    QVERIFY(controller->getProjection().m_tag.isEmpty());
    QCOMPARE(controller->getSelectedItemKey(), itemKey);
    if (itemKey == QLatin1String("id:done"))
      QVERIFY(controller->getProjection().m_completedExpanded);
    if (!itemKey.isEmpty())
      QCOMPARE(control<QListView>(window, "todoTasks")->currentIndex().row(),
               controller->getTaskModel()->rowForKey(itemKey));
  }
  const auto selected = controller->getSelectedItemKey();
  const auto group = window->getTodoEditor()->selectedGroupKey();
  const int split = canonical.indexOf(QString::fromUtf8("😀")) + 1;
  QVERIFY(!window->navigateToSourcePosition({split, split + 1}));
  QVERIFY(!window->navigateToSourcePosition({0, split}));
  QVERIFY(!window->navigateToSourcePosition({0, int(canonical.size() + 1)}));
  QCOMPARE(controller->getSelectedItemKey(), selected);
  QCOMPARE(window->getTodoEditor()->selectedGroupKey(), group);
  QCOMPARE(window->getSourceDocument()->toPlainText(), before);
}

void TestTodoViewWindow::tasksOnlyNavigation_data() {
  QTest::addColumn<QString>("needle");
  QTest::addColumn<int>("bias");
  QTest::addColumn<int>("route"); // 0: line, 1: search line, 2: cursor offset, 3: invalid line.
  QTest::addColumn<QString>("listKey");
  QTest::addColumn<QString>("itemKey");
  QTest::newRow("another-list") << QStringLiteral("- [ ] Gamma") << 0 << 0
                                << QStringLiteral("id:personal") << QStringLiteral("id:gamma");
  QTest::newRow("completed-task") << QStringLiteral("- [x] Done") << 0 << 0
                                  << QStringLiteral("id:work") << QStringLiteral("id:done");
  QTest::newRow("step") << QStringLiteral("Second step") << 0 << 0 << QStringLiteral("id:work")
                        << QStringLiteral("id:alpha");
  QTest::newRow("note") << QStringLiteral("Existing **note**") << 0 << 0
                        << QStringLiteral("id:work") << QStringLiteral("id:alpha");
  QTest::newRow("task-metadata") << QStringLiteral("opaque-metadata-only") << 0 << 0
                                 << QStringLiteral("id:work") << QStringLiteral("id:alpha");
  QTest::newRow("list-heading") << QStringLiteral("## Personal") << 0 << 0
                                << QStringLiteral("id:personal") << QString();
  QTest::newRow("list-description")
      << QStringLiteral("> Team commitments") << 0 << 0 << QStringLiteral("id:work") << QString();
  QTest::newRow("list-blank-line")
      << QStringLiteral("\n\n- [ ] Alpha") << 1 << 0 << QStringLiteral("id:work") << QString();
  QTest::newRow("list-comment") << QStringLiteral("Work-scoped separator") << 0 << 0
                                << QStringLiteral("id:work") << QString();
  QTest::newRow("search-line-precedence") << QStringLiteral("+ [ ] Beta") << 0 << 1
                                          << QStringLiteral("id:work") << QStringLiteral("id:beta");
  QTest::newRow("utf16-offset-precedence")
      << QStringLiteral("Gamma") << 2 << 2 << QStringLiteral("id:personal")
      << QStringLiteral("id:gamma");
  QTest::newRow("file-comment-no-owner")
      << QStringLiteral("File-scoped author comment") << 0 << 0 << QString() << QString();
  QTest::newRow("out-of-range-line") << QStringLiteral("Gamma") << 0 << 3 << QString() << QString();
}

void TestTodoViewWindow::tasksOnlyNavigation() {
  QFETCH(QString, needle);
  QFETCH(int, bias);
  QFETCH(int, route);
  QFETCH(QString, listKey);
  QFETCH(QString, itemKey);
  createArea();
  auto text = QString::fromUtf8(c_source);
  text.replace(QStringLiteral("## Work"), QString::fromUtf8("## 工作 😀 Work"));
  FileOpenSettings readMode;
  readMode.m_forceMode = true;
  readMode.m_mode = ViewWindowMode::Read;
  QVERIFY(openNote(QStringLiteral("navigate.todo"), text.toUtf8(), readMode).isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  auto *controller = window->getController();
  controller->setView(TodoViewKind::MyDay);
  controller->setSearch(QStringLiteral("no matching task"));
  controller->setTagFilter(QStringLiteral("missing tag"));
  controller->setCompletedExpanded(false);
  const auto before = controller->getProjection();
  const auto selected = controller->getSelectedItemKey();
  const int offset = text.indexOf(needle) + bias;
  QVERIFY(offset >= 0);
  const int line = text.left(offset).count(QLatin1Char('\n'));
  FileOpenSettings settings;
  settings.m_mode = ViewWindowMode::Edit; // Unforced navigation must preserve Read.
  settings.m_lineNumber = line;
  if (route == 1 || route == 2) {
    settings.m_lineNumber = 0;
    settings.m_searchHighlight.m_isValid = true;
    settings.m_searchHighlight.m_patterns =
        QStringList{QStringLiteral("metadata-not-a-task-filter")};
    settings.m_searchHighlight.m_currentMatchLine = route == 2 ? 0 : line;
  }
  if (route == 2)
    settings.m_cursorOffset = offset;
  if (route == 3)
    settings.m_lineNumber = 99999;
  window->applyFileOpenSettings(settings);
  QCOMPARE(window->getMode(), ViewWindowMode::Read);
  QCOMPARE(window->getLatestContent(), text);
  QVERIFY(!window->isModified());
  QVERIFY(window->getTodoEditor()->isVisible());
  if (listKey.isEmpty()) {
    QCOMPARE(controller->getProjection().m_view, before.m_view);
    QCOMPARE(controller->getProjection().m_search, before.m_search);
    QCOMPARE(controller->getProjection().m_tag, before.m_tag);
    QCOMPARE(controller->getSelectedItemKey(), selected);
    return;
  }
  QCOMPARE(controller->getProjection().m_view, TodoViewKind::List);
  QCOMPARE(controller->getProjection().m_listKey, listKey);
  QVERIFY(controller->getProjection().m_search.isEmpty());
  QVERIFY(controller->getProjection().m_tag.isEmpty());
  QCOMPARE(controller->getSelectedItemKey(), itemKey);
  if (!itemKey.isEmpty()) {
    const int row = controller->getTaskModel()->rowForKey(itemKey);
    QVERIFY(row >= 0);
    QCOMPARE(control<QListView>(window, "todoTasks")->currentIndex().row(), row);
  }
}

void TestTodoViewWindow::tasksOnlyFindAndReplace() {
  createArea();
  QVERIFY(openNote(QStringLiteral("tasks-search.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  auto *search = control<QLineEdit>(window, "todoSearch");
  auto *tasks = control<QListView>(window, "todoTasks");
  QVERIFY(search && tasks);
  QTest::keyClick(tasks, Qt::Key_F, Qt::ControlModifier);
  QTRY_VERIFY(search->hasFocus());
  window->findNext(QStringLiteral("Gamma"), FindNone);
  QCOMPARE(search->text(), QStringLiteral("Gamma"));
  QCOMPARE(taskTitles(window), QStringList{QStringLiteral("Gamma")});
  window->replace(QStringLiteral("Gamma"), FindNone, QStringLiteral("Not a raw edit"));
  window->replaceAll(QStringLiteral("Gamma"), FindNone, QStringLiteral("Not a raw edit"));
  QTest::keyClick(search, Qt::Key_H, Qt::ControlModifier);
  QCOMPARE(window->getLatestContent().toUtf8(), c_source);
  QVERIFY(window->getTodoEditor()->isVisible());
  QVERIFY(!window->isModified());
  QVERIFY(openTask(window, QStringLiteral("id:gamma")));
  auto *title = control<QLineEdit>(window, "todoTitle");
  QVERIFY(title && activate(title));
  title->setSelection(0, 3);
  QCOMPARE(window->getSelectedText(), QStringLiteral("Gam"));
  QVERIFY(!window->isPrintSupported());
}

void TestTodoViewWindow::unavailableSourceIsNotEmpty() {
  const auto buffer = m_buffers->openMemoryBuffer(memorySource(QStringLiteral("Retired source")));
  QVERIFY(buffer.isValid());
  QVERIFY(m_buffers->closeBuffer(buffer.id()));
  TodoViewWindow window(*m_services, buffer);
  QString content = QStringLiteral("sentinel");
  QString error;
  QVERIFY(!window.tryGetLatestContent(&content, &error));
  QVERIFY(!error.isEmpty());
  QVERIFY(!window.getController()->addList(QStringLiteral("No invented source")));
  QVERIFY(!window.save());
}

void TestTodoViewWindow::draftDueSurvivesProjections() {
  createArea();
  QVERIFY(openNote(QStringLiteral("due-scope.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  auto *controller = window->getController();
  auto *date = control<QToolButton>(window, "todoAddDueDate");
  auto *input = control<QLineEdit>(window, "todoAddTask");
  QVERIFY(date && input);
  const auto noDateTooltip = date->toolTip();
  struct Destination {
    TodoViewKind view;
    QString search;
    QString tag;
  };
  const QList<Destination> destinations{
      {TodoViewKind::List, {}, {}},
      {TodoViewKind::Tasks, {}, {}},
      {TodoViewKind::MyDay, {}, {}},
      {TodoViewKind::Important, {}, {}},
      {TodoViewKind::Planned, {}, {}},
      {TodoViewKind::Planned, QStringLiteral("not-matching"), {}},
      {TodoViewKind::Planned, {}, QStringLiteral("work")},
      {TodoViewKind::Planned, QStringLiteral("not-matching"), QStringLiteral("work")}};
  int number = 0;
  for (const auto &destination : destinations) {
    controller->setSearch({});
    controller->setTagFilter({});
    QVERIFY(selectView(window, TodoViewKind::Planned));
    QVERIFY(date->isVisible());
    const auto due = QDate::currentDate().addDays(7);
    QVERIFY(chooseButtonMenu(date, "todoAddDueNextWeekAction"));
    const auto title = QStringLiteral("Dated draft %1").arg(++number);
    QVERIFY(typeText(input, title));
    const auto before = window->getLatestContent();
    QVERIFY(selectView(window, destination.view,
                       destination.view == TodoViewKind::List ? QStringLiteral("id:personal")
                                                              : QString()));
    controller->setSearch(destination.search);
    controller->setTagFilter(destination.tag);
    const bool filtered = !destination.search.isEmpty() || !destination.tag.isEmpty();
    QCOMPARE(date->isVisible(), !filtered);
    QCOMPARE(input->isVisible(), !filtered);
    QVERIFY(date->toolTip().contains(QLocale().toString(due, QLocale::ShortFormat)));
    QCOMPARE(input->text(), title);
    QCOMPARE(window->getLatestContent(), before);
    controller->setSearch({});
    QCOMPARE(date->isVisible(), destination.tag.isEmpty());
    controller->setTagFilter({});
    QVERIFY(date->isVisible() && input->isVisible());
    QVERIFY(date->toolTip().contains(QLocale().toString(due, QLocale::ShortFormat)));
    QCOMPARE(input->text(), title);
    QVERIFY(activate(input));
    QTest::keyClick(input, Qt::Key_Return);
    QVERIFY(input->text().isEmpty());
    const auto *created = controller->getDocument().findItem(controller->getSelectedItemKey());
    QVERIFY(created);
    QCOMPARE(created->m_fields.m_title, title);
    QCOMPARE(created->m_fields.m_due, due);
    QVERIFY(created->m_fields.m_tags.isEmpty());
    if (destination.view == TodoViewKind::Planned) {
      QVERIFY(
          date->toolTip().contains(QLocale().toString(QDate::currentDate(), QLocale::ShortFormat)));
    } else {
      QCOMPARE(date->toolTip(), noDateTooltip);
    }
    if (destination.view != TodoViewKind::Planned) {
      QVERIFY(quickAdd(window, QStringLiteral("Undated next draft %1").arg(number)));
      created = controller->getDocument().findItem(controller->getSelectedItemKey());
      QVERIFY(created && !created->m_fields.m_due.isValid());
    }
  }
}

void TestTodoViewWindow::storedMyDayRemainsVisible() {
  createArea();
  QVERIFY(openNote(QStringLiteral("stored-day.todo")).isValid());
  auto *window = current();
  QVERIFY(window && openTask(window, QStringLiteral("id:alpha")));
  auto *controller = window->getController();
  const auto today = QDate::currentDate();
  controller->setToday(today);
  auto fields = controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
  fields.m_myDay = today.addDays(-1);
  QVERIFY(controller->updateTask(QStringLiteral("id:alpha"), fields));
  auto *day = control<QToolButton>(window, "todoMyDay");
  QVERIFY(day);
  QVERIFY(!day->isChecked());
  const auto oldDay = QLocale().toString(fields.m_myDay, QLocale::ShortFormat);
  QVERIFY(day->toolTip().contains(oldDay));
  QVERIFY(day->accessibleDescription().contains(oldDay));
  const auto before = window->getSourceDocument()->toPlainText();
  controller->setToday(today.addDays(1));
  QVERIFY(day->toolTip().contains(oldDay));
  QVERIFY(day->accessibleDescription().contains(oldDay));
  QCOMPARE(window->getSourceDocument()->toPlainText(), before);
  controller->setToday(today);
  day->click();
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_myDay, today);
  const auto storedToday = QLocale().toString(today, QLocale::ShortFormat);
  QVERIFY(day->toolTip().contains(storedToday));
  QVERIFY(day->accessibleDescription().contains(storedToday));
  day->click();
  QVERIFY(
      !controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_myDay.isValid());
  QVERIFY(!day->toolTip().contains(storedToday));
  QVERIFY(!day->accessibleDescription().contains(storedToday));
  window->undo();
  window->undo();
  QCOMPARE(window->getSourceDocument()->toPlainText(), before);
  QVERIFY(day->toolTip().contains(oldDay));
  QVERIFY(day->accessibleDescription().contains(oldDay));

  auto *tasks = control<TodoTaskView>(window, "todoTasks");
  QVERIFY(tasks && activate(tasks));
  auto *model = controller->getTaskModel();
  const auto key = QStringLiteral("id:alpha");
  const auto clickMark = [&]() {
    const auto index = model->index(model->rowForKey(key));
    if (!index.isValid() || !activate(tasks))
      return false;
    tasks->scrollTo(index);
    QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier,
                      taskControlPoint(tasks, index, TaskControl::MyDay));
    return true;
  };
  QSignalSpy opened(tasks, &TodoTaskView::taskClicked);
  QVERIFY(clickMark());
  QCOMPARE(controller->getDocument().findItem(key)->m_fields.m_myDay, today);
  QVERIFY(day->isChecked());
  QCOMPARE(opened.size(), 0);
  const auto markedSource = window->getLatestContent();
  controller->setToday(today.addDays(1));
  QVERIFY(!day->isChecked());
  QVERIFY(!model->index(model->rowForKey(key)).data(TodoTaskModel::InMyDayRole).toBool());
  QCOMPARE(window->getLatestContent(), markedSource);
  window->setMode(ViewWindowMode::Read);
  QVERIFY(!day->isEnabled());
  QVERIFY(clickMark());
  QCOMPARE(window->getLatestContent(), markedSource);
  window->setMode(ViewWindowMode::Edit);
  controller->setToday(today);
  controller->setView(TodoViewKind::MyDay);
  QVERIFY(clickMark());
  QCOMPARE(controller->getProjection().m_view, TodoViewKind::MyDay);
  QCOMPARE(model->rowForKey(key), -1);
  QVERIFY(!controller->getDocument().findItem(key)->m_fields.m_myDay.isValid());
  QCOMPARE(opened.size(), 0);
  window->undo();
  QCOMPARE(window->getLatestContent(), markedSource);
  QVERIFY(model->rowForKey(key) >= 0);
}

void TestTodoViewWindow::ownPendingSaveKeepsNewerEdits() {
  createArea();
  const auto buffer = openNote(QStringLiteral("pending-own.todo"));
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  auto *timer = m_buffers->asQObject()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
  QVERIFY(timer);
  timer->setInterval(60 * 60 * 1000);
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  SaveGateBarrier barrier(*m_gate, m_notebook);
  QVERIFY(quickAdd(window, QStringLiteral("First queued task")));
  QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  QVERIFY(m_buffers->isSaveQueueBusy(buffer.id()));
  QVERIFY(!m_buffers->isDirty(buffer.id()));
  window->undo();
  QCOMPARE(window->getSourceDocument()->toPlainText().toUtf8(), c_source);
  QVERIFY(quickAdd(window, QStringLiteral("Newer local task")));
  const auto newest = window->getSourceDocument()->toPlainText();
  QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  barrier.release();
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QTRY_COMPARE(readBytes(absolute(QStringLiteral("pending-own.todo"))), newest.toUtf8());
  QCOMPARE(window->getSourceDocument()->toPlainText(), newest);
  QVERIFY(window->getSourceDocument()->isUndoAvailable());
  window->undo();
  QCOMPARE(window->getSourceDocument()->toPlainText().toUtf8(), c_source);
  QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QTRY_COMPARE(readBytes(absolute(QStringLiteral("pending-own.todo"))), c_source);
}

void TestTodoViewWindow::manualSaveJoinsPriorAutosave_data() {
  QTest::addColumn<bool>("viewSave");
  QTest::newRow("view-save-joins-prior-autosave") << true;
  QTest::newRow("service-save-joins-prior-autosave") << false;
}

void TestTodoViewWindow::manualSaveJoinsPriorAutosave() {
  QFETCH(bool, viewSave);
  createArea();
  const auto buffer = openNote(QStringLiteral("join-autosave.todo"));
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  auto *timer = m_buffers->asQObject()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
  QVERIFY(timer);
  timer->setInterval(60 * 60 * 1000);
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  SaveGateBarrier barrier(*m_gate, m_notebook);
  QVERIFY(quickAdd(window, QStringLiteral("Must be durable before Save returns")));
  const auto expected = window->getSourceDocument()->toPlainText().toUtf8();
  QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  QVERIFY(m_buffers->isSaveQueueBusy(buffer.id()));
  QVERIFY(!m_buffers->isDirty(buffer.id()));
  bool duplicateRan = false;
  bool duplicateSaved = false;
  bool releaseRan = false;
  QTimer duplicate;
  duplicate.setSingleShot(true);
  connect(&duplicate, &QTimer::timeout, this, [&] {
    duplicateRan = true;
    duplicateSaved = m_buffers->saveBuffer(buffer.id());
  });
  QTimer release;
  release.setSingleShot(true);
  connect(&release, &QTimer::timeout, this, [&] {
    releaseRan = true;
    barrier.release();
  });
  duplicate.start(10);
  release.start(60);
  const bool saved = viewSave ? window->save() : m_buffers->saveBuffer(buffer.id());
  QVERIFY(releaseRan); // A responsive event loop released the worker, not a GUI core write.
  QVERIFY(duplicateRan && duplicateSaved);
  QVERIFY(saved);
  QCOMPARE(readBytes(absolute(QStringLiteral("join-autosave.todo"))), expected);
  QCOMPARE(window->getSourceDocument()->toPlainText().toUtf8(), expected);
}

void TestTodoViewWindow::activeStaleSnapshotCannotAuthorizeHistory() {
  createArea();
  auto buffer = openNote(QStringLiteral("historical-snapshot.todo"));
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  auto *timer = m_buffers->asQObject()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
  QVERIFY(timer);
  timer->setInterval(60 * 60 * 1000);
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  SaveGateBarrier barrier(*m_gate, m_notebook);
  QVERIFY(quickAdd(window, QStringLiteral("Actually queued")));
  QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  QVERIFY(m_buffers->isSaveQueueBusy(buffer.id()));
  QVERIFY(quickAdd(window, QStringLiteral("Observed, never submitted")));
  const auto observed = window->getLatestContent();
  window->undo();
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), c_source);
  barrier.release();
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QCOMPARE(window->getSourceDocument()->toPlainText().toUtf8(), c_source);
  // A real foreign core publication deliberately equals an earlier observation.
  // Do not call getLatestContent before Save: that used to prune the faulty history.
  QVERIFY(buffer.setContentRaw(observed.toUtf8()));
  QVERIFY(!window->save());
  QTRY_COMPARE(window->getSourceDocument()->toPlainText(), observed);
  QCOMPARE(buffer.getContentRaw(), observed.toUtf8());
  QVERIFY(!window->getSourceDocument()->isUndoAvailable());
  QVERIFY(window->save());
  QCOMPARE(readBytes(absolute(QStringLiteral("historical-snapshot.todo"))), observed.toUtf8());
}

void TestTodoViewWindow::foreignPendingSplitWaitsForPublication() {
  createArea();
  const auto buffer = openNote(QStringLiteral("pending-handoff.todo"));
  QVERIFY(buffer.isValid());
  auto *first = current();
  QVERIFY(first);
  focusTasks(first);
  const auto workspace = m_area->getController()->getCurrentWorkspaceId();
  auto *timer = m_buffers->asQObject()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
  QVERIFY(timer);
  timer->setInterval(60 * 60 * 1000);
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  SaveGateBarrier barrier(*m_gate, m_notebook);
  QVERIFY(quickAdd(first, QStringLiteral("Pending handoff body")));
  const auto expected = first->getSourceDocument()->toPlainText();
  QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  QVERIFY(m_buffers->isSaveQueueBusy(buffer.id()));
  m_area->getController()->splitViewSplit(workspace, Direction::Right, true);
  auto *second = current();
  QVERIFY(second && second != first);
  QVERIFY(!second->getController()->addList(QStringLiteral("No stale mutation")));
  QString unavailable;
  QVERIFY(!second->tryGetLatestContent(&unavailable));
  barrier.release();
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QTRY_COMPARE(second->getSourceDocument()->toPlainText(), expected);
  QVERIFY(second->getController()->getDocument().isValid());
  focusTasks(second);
  QVERIFY(quickAdd(second, QStringLiteral("After handoff")));
  QVERIFY(second->save());
  QVERIFY(
      readBytes(absolute(QStringLiteral("pending-handoff.todo"))).contains("Pending handoff body"));
  QVERIFY(readBytes(absolute(QStringLiteral("pending-handoff.todo"))).contains("After handoff"));
}

void TestTodoViewWindow::foreignMemoryPublicationRetiresHistory_data() {
  QTest::addColumn<bool>("registeredWriter");
  QTest::newRow("other-todo-window") << true;
  QTest::newRow("unregistered-writer") << false;
}

void TestTodoViewWindow::foreignMemoryPublicationRetiresHistory() {
  QFETCH(bool, registeredWriter);
  createArea();
  auto store = std::make_shared<Store>();
  const auto buffer = m_buffers->openMemoryBuffer(storedSource(store));
  QVERIFY(buffer.isValid());
  auto *first = current();
  QVERIFY(first);
  focusTasks(first);
  QVERIFY(quickAdd(first, QStringLiteral("Persisted memory task")));
  const auto expected = first->getLatestContent();
  QVERIFY(first->save());
  const auto own = m_buffers->snapshotPublication(buffer.id());
  QVERIFY(own.writerToken != 0);
  QVERIFY(first->getSourceDocument()->isUndoAvailable());
  QVERIFY(first->save());
  QCOMPARE(buffer.getRevision(), own.coreRevision);
  QVERIFY(first->getSourceDocument()->isUndoAvailable());

  QObject foreignOwner;
  const auto foreignKey = reinterpret_cast<quintptr>(&foreignOwner);
  const auto unregister =
      qScopeGuard([&]() { m_buffers->unregisterActiveWriter(buffer.id(), foreignKey); });
  if (registeredWriter) {
    const auto workspace = m_area->getController()->getCurrentWorkspaceId();
    m_area->getController()->splitViewSplit(workspace, Direction::Right, true);
    auto *second = current();
    QVERIFY(second && second != first);
    QCOMPARE(second->getBuffer().id(), buffer.id());
    focusTasks(second);
    QVERIFY(second->save());
  } else {
    m_buffers->registerActiveWriter(buffer.id(), foreignKey, [expected]() { return expected; });
    m_buffers->markDirty(buffer.id());
    QVERIFY(m_buffers->syncNow(buffer.id()));
  }
  QCOMPARE(buffer.getRevision(), own.coreRevision);
  QCOMPARE(buffer.getContentRaw(), expected.toUtf8());
  QVERIFY(m_buffers->snapshotPublication(buffer.id()).writerToken != own.writerToken);
  QString rejected;
  QVERIFY(!first->tryGetLatestContent(&rejected));
  QTRY_VERIFY(!first->getSourceDocument()->isUndoAvailable());
  QCOMPARE(first->getLatestContent(), expected);
  first->undo();
  first->redo();
  QCOMPARE(first->getSourceDocument()->toPlainText(), expected);
  QCOMPARE(store->snapshot(), expected.toUtf8());
}

void TestTodoViewWindow::ownMemoryCompletionKeepsNewerEdits() {
  createArea();
  auto store = std::make_shared<Store>();
  struct CallbackBarrier {
    QSemaphore once{1};
    QSemaphore entered;
    QSemaphore proceed;
  };
  auto barrier = std::make_shared<CallbackBarrier>();
  auto source = storedSource(store);
  source.save = [save = source.save, barrier](QByteArrayView p_bytes) {
    if (barrier->once.tryAcquire()) {
      barrier->entered.release();
      barrier->proceed.acquire();
    }
    return save(p_bytes);
  };
  const auto cleanup = qScopeGuard([&]() {
    barrier->proceed.release();
    m_buffers->shutdown();
  });
  const auto buffer = m_buffers->openMemoryBuffer(source);
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  auto *timer = m_buffers->asQObject()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
  QVERIFY(timer);
  timer->setInterval(60 * 60 * 1000);
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  QVERIFY(quickAdd(window, QStringLiteral("Published memory task")));
  const auto published = window->getLatestContent();
  QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  QVERIFY(barrier->entered.tryAcquire(1, 5000));
  const int base = buffer.getRevision();
  QVERIFY(quickAdd(window, QStringLiteral("Newer local memory draft")));
  const auto draft = window->getLatestContent();
  barrier->proceed.release();
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QCOMPARE(store->snapshot(), published.toUtf8());
  QCOMPARE(buffer.getRevision(), base);
  QCOMPARE(window->getLatestContent(), draft);
  QVERIFY(window->isModified());
  QVERIFY(window->getSourceDocument()->isUndoAvailable());
  window->undo();
  QCOMPARE(window->getLatestContent(), published);
  window->undo();
  QCOMPARE(window->getLatestContent().toUtf8(), c_source);
}

void TestTodoViewWindow::archiveCompletedTasks_data() {
  QTest::addColumn<int>("kind");
  QTest::addColumn<bool>("crlf");
  QTest::addColumn<bool>("latin1Override");
  QTest::newRow("bundled") << 0 << false << false;
  QTest::newRow("crlf-no-final-newline") << 0 << true << false;
  QTest::newRow("latin1-crlf-despite-notebook-lf") << 0 << true << true;
  QTest::newRow("raw-notebook") << 1 << false << false;
  QTest::newRow("standalone-file") << 2 << false << false;
}

void TestTodoViewWindow::archiveCompletedTasks() {
  QFETCH(int, kind);
  QFETCH(bool, crlf);
  QFETCH(bool, latin1Override);
  if (kind == 1) {
    QVERIFY(m_notebooks->closeNotebook(m_notebook));
    m_notebook =
        m_notebooks->createNotebook(m_directory->filePath(QStringLiteral("raw")),
                                    QStringLiteral("{\"name\":\"Raw\"}"), NotebookType::Raw);
    QVERIFY(!m_notebook.isEmpty());
  }
  QString text =
      QString::fromUtf8(c_source) +
      QString::fromUtf8(
          "\n# Archived group\n<!-- todo-group: {\"id\":\"archive-group\",\"opaque\":7} -->\n\n"
          "## Finished list\n<!-- todo-list: {\"id\":\"finished-list\",\"icon\":\"x\"} -->\n\n"
          "> Description retained\n\n- [x] Done café\n"
          "  <!-- todo-item: {\"id\":\"second-done\",\"important\":true} -->\n\n"
          "  > Note with [link](other.md)\n\n  - [ ] Unfinished child");
  if (crlf)
    text.replace(QLatin1String("\n"), QLatin1String("\r\n"));
  createArea();
  Buffer2 buffer;
  QString sourcePath;
  if (kind == 2) {
    sourcePath = m_directory->filePath(QStringLiteral("planner.todo"));
    QVERIFY(writeBytes(sourcePath, text.toUtf8()));
    buffer = m_buffers->openBuffer({{}, sourcePath});
  } else {
    buffer = openNote(QStringLiteral("planner.todo"), text.toUtf8());
    sourcePath = absolute(QStringLiteral("planner.todo"));
  }
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  if (latin1Override) {
    QVERIFY(buffer.setEncoding(QStringLiteral("ISO-8859-1")));
    auto config = m_notebooks->getNotebookConfig(m_notebook);
    auto metadata = config.value(QStringLiteral("metadata")).toObject();
    metadata[QStringLiteral("lineEnding")] = QStringLiteral("lf");
    config[QStringLiteral("metadata")] = metadata;
    QVERIFY(m_notebooks->updateNotebookConfig(m_notebook,
                                              QString::fromUtf8(QJsonDocument(config).toJson())));
  }
  const auto collision =
      QFileInfo(sourcePath).dir().filePath(QStringLiteral("planner.archived.todo"));
  const QByteArray sentinel("Existing archive must not be overwritten");
  QVERIFY(writeBytes(collision, sentinel));
  auto *controller = window->getController();
  const auto original = controller->getDocument();
  QCOMPARE(original.getCompletedTaskCount(), 2);
  controller->setSearch(QStringLiteral("Alpha"));
  QVERIFY(!taskTitles(window).contains(QStringLiteral("Done")));
  QVERIFY(showLists(window));
  auto *button = control<QPushButton>(window, "todoArchiveCompleted");
  QVERIFY(button && button->isEnabled());
  QSignalSpy archived(controller, &TodoViewWindowController::tasksArchived);
  {
    DialogAnswers dialog({QMessageBox::Yes}, [](QMessageBox *p_box) {
      QCOMPARE(p_box->defaultButton(), p_box->button(QMessageBox::No));
    });
    QTest::mouseClick(button, Qt::LeftButton);
    QVERIFY(dialog.accepted());
  }
  QCOMPARE(archived.count(), 1);
  const auto archiveName = archived.first().first().toString();
  const auto archivePath = kind == 2 ? archiveName : absolute(archiveName);
  QVERIFY(archivePath != collision);
  QCOMPARE(QFileInfo(archivePath).absolutePath(), QFileInfo(sourcePath).absolutePath());
  QVERIFY(QFileInfo(archivePath).fileName().startsWith(QLatin1String("planner.archived")));
  QVERIFY(archivePath.endsWith(QLatin1String(".todo")));
  QCOMPARE(readBytes(collision), sentinel);
  const auto archiveBytes = readBytes(archivePath);
  const auto archive = TodoDocument::parse(buffer.decode(archiveBytes));
  QVERIFY(archive.isValid());
  QCOMPARE(archive.getCompletedTaskCount(), 2);
  QCOMPARE(archive.m_groups.size(), 2);
  QCOMPARE(archive.m_lists.size(), 2);
  QVERIFY(archive.findItem(QStringLiteral("id:done")));
  const auto *done = archive.findItem(QStringLiteral("id:second-done"));
  QVERIFY(done);
  QCOMPARE(done->m_fields.m_title, QString::fromUtf8("Done café"));
  QCOMPARE(done->m_steps.size(), 1);
  QVERIFY(!done->m_steps.first().m_checked);
  QVERIFY(!archive.findItem(QStringLiteral("id:alpha")));
  QVERIFY(!archiveBytes.endsWith('\n'));
  if (crlf) {
    QVERIFY(archiveBytes.contains("\r\n"));
    QVERIFY(!QByteArray(archiveBytes).replace("\r\n", "").contains('\n'));
  }
  if (latin1Override) {
    QVERIFY(archiveBytes.contains(QByteArray("caf\xe9")));
    QVERIFY(!readBytes(sourcePath).contains('\r'));
  }
  const auto remaining = TodoDocument::parse(buffer.decode(readBytes(sourcePath)));
  QVERIFY(remaining.isValid());
  QCOMPARE(remaining.getCompletedTaskCount(), 0);
  QCOMPARE(remaining.m_groups.size(), original.m_groups.size());
  QCOMPARE(remaining.m_lists.size(), original.m_lists.size());
  QCOMPARE(remaining.findList(QStringLiteral("id:finished-list"))->m_description,
           QStringLiteral("Description retained"));
  QVERIFY(remaining.findList(QStringLiteral("id:finished-list"))->m_items.isEmpty());
  QVERIFY(remaining.findItem(QStringLiteral("id:alpha"))->m_steps.first().m_checked);
  QVERIFY(!window->isModified());
  QVERIFY(!button->isEnabled());
  window->undo();
  QCOMPARE(controller->getDocument().getCompletedTaskCount(), 2);
  QCOMPARE(readBytes(archivePath), archiveBytes);
}

void TestTodoViewWindow::archiveAssets_data() {
  QTest::addColumn<QString>("scenario");
  for (const auto *scenario : {"bundled", "standalone", "raw", "undo", "missing", "changed-source",
                               "changed-copy", "deleted-archive", "legacy", "cancel-delete"})
    QTest::newRow(scenario) << QString::fromLatin1(scenario);
}

void TestTodoViewWindow::archiveAssets() {
  QFETCH(QString, scenario);
  const bool external = scenario == QLatin1String("standalone");
  const bool raw = scenario == QLatin1String("raw");
  if (raw) {
    QVERIFY(m_notebooks->closeNotebook(m_notebook));
    m_notebook =
        m_notebooks->createNotebook(m_directory->filePath(QStringLiteral("raw")),
                                    QStringLiteral("{\"name\":\"Raw\"}"), NotebookType::Raw);
    QVERIFY(!m_notebook.isEmpty());
  }
  createArea();
  const auto name = QStringLiteral("My tasks.work.todo");
  Buffer2 buffer;
  if (external) {
    const auto file = m_directory->filePath(name);
    QVERIFY(writeBytes(file, c_source));
    buffer = m_buffers->openBuffer({{}, file});
  } else {
    buffer = openNote(name);
  }
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  const auto original = buffer.getAssetsFolder();
  const QDir base(buffer.getResourceBasePath());
  const auto prefix =
      QStringLiteral("./") +
      QString::fromLatin1(QUrl::toPercentEncoding(base.relativeFilePath(original), "/")) + '/';
  const auto doc = QStringLiteral("details file.txt");
  const auto image = QStringLiteral("photo.png");
  const auto shared = QStringLiteral("shared.png");
  const auto spare = QStringLiteral("spare.txt");
  const bool indexed = buffer.isAttachmentSupported();
  for (const auto &file : {doc, image, shared, spare}) {
    QVERIFY(!buffer.insertAssetRaw(file, file.toUtf8()).isEmpty());
    if (indexed && file.endsWith(QLatin1String(".txt")))
      QVERIFY(buffer.registerAttachment(file));
  }
  const QDir src(original);
  auto *controller = window->getController();
  auto alpha = controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
  alpha.m_note = QStringLiteral("![keep](%1shared.png)").arg(prefix);
  QVERIFY(controller->updateTask(QStringLiteral("id:alpha"), alpha));
  auto done = controller->getDocument().findItem(QStringLiteral("id:done"))->m_fields;
  done.m_note = QStringLiteral("[report](%1details%20file.txt#part \"title\")\n\n"
                               "![photo](%1photo.png) ![shared](%1shared.png)\n\n"
                               "<img src=\"%1photo.png\" width=\"45\">\n\n"
                               "[again][r] ![cover][pic] ![again][pic]\n\n"
                               "[r]: <%1details%20file.txt?view=full#section 1 (draft)>\n\n"
                               "[pic]: %1photo.png \"small\"\n\n"
                               "[other](other.md) [web](https://example.com/file)\n\n"
                               "`[not copied](%1spare.txt)`")
                    .arg(prefix);
  QVERIFY(controller->updateTask(QStringLiteral("id:done"), done));
  const auto previous = base.filePath(QStringLiteral("My tasks.work.archived.todo"));
  const auto legacy = scenario == QLatin1String("legacy");
  const auto old = legacy ? done.m_note.toUtf8() : QByteArray("older archive");
  QVERIFY(writeBytes(previous, old));
  const auto missing = scenario == QLatin1String("missing");
  if (missing)
    QVERIFY(QFile::remove(src.filePath(image)));
  QSignalSpy archived(controller, &TodoViewWindowController::tasksArchived);
  QSignalSpy rejected(controller, &TodoViewWindowController::operationRejected);
  const bool success = controller->archiveCompletedTasks();
  if (missing) {
    QVERIFY(!success && !rejected.isEmpty() && archived.isEmpty());
    QVERIFY(controller->getDocument().findItem(QStringLiteral("id:done")));
    QVERIFY(QFileInfo::exists(src.filePath(doc)));
    QVERIFY(!QFileInfo::exists(base.filePath(QStringLiteral("My tasks.work.archived_1.todo"))));
    return;
  }
  QVERIFY2(success,
           rejected.isEmpty() ? "archive failed" : qPrintable(rejected.first().first().toString()));
  QCOMPARE(archived.size(), 1);
  const auto relative = archived.first().first().toString();
  const auto path = external ? relative : absolute(relative);
  QCOMPARE(readBytes(previous), old);
  QCOMPARE(QFileInfo(path).fileName(), QStringLiteral("My tasks.work.archived_1.todo"));
  const QDir dest(external ? base.filePath(QStringLiteral("My tasks.work.archived_1_assets"))
                           : m_notebooks->getAttachmentsFolder(m_notebook, relative));
  QVERIFY(dest.absolutePath() != src.absolutePath());
  for (const auto &file : {doc, image, shared}) {
    QCOMPARE(readBytes(dest.filePath(file)), file.toUtf8());
    QCOMPARE(readBytes(src.filePath(file)), file.toUtf8());
  }
  QVERIFY(!QFileInfo::exists(dest.filePath(spare)));
  if (indexed)
    QCOMPARE(m_notebooks->listAttachments(m_notebook, relative), QJsonArray{doc});
  const auto archive = TodoDocument::parse(buffer.decode(readBytes(path)));
  const auto *item = archive.findItem(QStringLiteral("id:done"));
  QVERIFY(item);
  const auto text = item->m_fields.m_note;
  const auto archivedPrefix = QStringLiteral("./") +
                              QString::fromLatin1(QUrl::toPercentEncoding(
                                  base.relativeFilePath(dest.absolutePath()), "/")) +
                              '/';
  QVERIFY2(text.contains(
               QStringLiteral("[report](%1details%20file.txt#part \"title\")").arg(archivedPrefix)),
           qPrintable(text));
  QCOMPARE(text.count(archivedPrefix + QStringLiteral("details%20file.txt")), 2);
  QVERIFY(text.contains(QStringLiteral("[r]: <%1details%20file.txt?view=full#section 1 (draft)>")
                            .arg(archivedPrefix)));
  QVERIFY(text.contains(QStringLiteral("![photo](%1photo.png)").arg(archivedPrefix)));
  QVERIFY(
      text.contains(QStringLiteral("<img src=\"%1photo.png\" width=\"45\">").arg(archivedPrefix)));
  QVERIFY(text.contains(QStringLiteral("![cover][pic] ![again][pic]")));
  QVERIFY(text.contains(QStringLiteral("[pic]: %1photo.png \"small\"").arg(archivedPrefix)));
  QVERIFY(text.contains(QStringLiteral("![shared](%1shared.png)").arg(archivedPrefix)));
  QVERIFY(text.contains(QStringLiteral("[other](other.md) [web](https://example.com/file)")));
  QVERIFY(text.contains(QStringLiteral("`[not copied](%1spare.txt)`").arg(prefix)));
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_note,
           alpha.m_note);
  const bool undo = scenario == QLatin1String("undo");
  if (undo) {
    window->undo();
    const auto *restored = controller->getDocument().findItem(QStringLiteral("id:done"));
    QVERIFY(restored);
    QCOMPARE(restored->m_fields.m_note, done.m_note);
    QVERIFY(window->save());
  }
  const bool edited = scenario == QLatin1String("changed-source");
  const bool damaged = scenario == QLatin1String("changed-copy");
  const bool deleted = scenario == QLatin1String("deleted-archive");
  const bool veto = scenario == QLatin1String("cancel-delete");
  if (edited)
    QVERIFY(writeBytes(src.filePath(doc), "new attachment content"));
  if (damaged)
    QVERIFY(writeBytes(dest.filePath(image), "different"));
  if (deleted)
    QVERIFY(QFile::remove(path));
  if (veto)
    m_hooks->addAction(HookNames::AttachmentBeforeDelete,
                       [](HookContext &p_context, const QVariantMap &) { p_context.cancel(); });
  DialogAnswers noPrompt({});
  QVERIFY(m_area->getController()->closeViewWindow(window->getViewWindowId(), false));
  QVERIFY(noPrompt.accepted());
  QVERIFY(QFileInfo::exists(src.filePath(shared)));
  QVERIFY(QFileInfo::exists(src.filePath(spare)));
  QCOMPARE(QFileInfo::exists(src.filePath(doc)), undo || legacy || deleted || edited || veto);
  QCOMPARE(QFileInfo::exists(src.filePath(image)), undo || legacy || deleted || damaged);
  if (indexed) {
    const auto remaining = m_notebooks->listAttachments(m_notebook, name);
    QVERIFY(remaining.contains(spare));
    QCOMPARE(remaining.contains(doc), undo || legacy || deleted || edited || veto);
  }
}

void TestTodoViewWindow::archiveCancellationAndStaleConfirmation_data() {
  QTest::addColumn<bool>("stale");
  QTest::newRow("no-keeps-tasks") << false;
  QTest::newRow("stale-yes-keeps-new-source") << true;
}

void TestTodoViewWindow::archiveCancellationAndStaleConfirmation() {
  QFETCH(bool, stale);
  createArea();
  QVERIFY(openNote(QStringLiteral("cancel.todo")).isValid());
  auto *window = current();
  auto *controller = window->getController();
  QVERIFY(showLists(window));
  auto *button = control<QPushButton>(window, "todoArchiveCompleted");
  QVERIFY(button && button->isEnabled());
  DialogAnswers dialog({stale ? QMessageBox::Yes : QMessageBox::No}, [&](QMessageBox *) {
    if (stale) {
      auto fields = controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
      fields.m_title = QStringLiteral("Changed while confirming");
      QVERIFY(controller->updateTask(QStringLiteral("id:alpha"), fields));
    }
  });
  QTest::mouseClick(button, Qt::LeftButton);
  QVERIFY(dialog.accepted());
  QCOMPARE(controller->getDocument().getCompletedTaskCount(), 1);
  if (stale)
    QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_title,
             QStringLiteral("Changed while confirming"));
  QVERIFY(QDir(QFileInfo(absolute(QStringLiteral("cancel.todo"))).absolutePath())
              .entryList({QStringLiteral("*.archived*.todo")}, QDir::Files)
              .isEmpty());
}

void TestTodoViewWindow::archiveAdmissionAndFailures_data() {
  QTest::addColumn<QString>("failure");
  for (const auto *name : {"read-only", "memory-only", "wrong-writer", "before-create",
                           "after-create", "first-save", "source-save", "busy-gate"})
    QTest::newRow(name) << QString::fromLatin1(name);
}

void TestTodoViewWindow::archiveAdmissionAndFailures() {
  QFETCH(QString, failure);
  createArea();
  const auto buffer = failure == QLatin1String("memory-only")
                          ? m_buffers->openMemoryBuffer(memorySource(QStringLiteral("Memory")))
                          : openNote(QStringLiteral("failure.todo"));
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  auto *controller = window->getController();
  if (failure == QLatin1String("read-only"))
    window->setMode(ViewWindowMode::Read);
  if (failure == QLatin1String("wrong-writer"))
    m_buffers->registerActiveWriter(buffer.id(), 1, [] { return QString::fromUtf8(c_source); });
  int hook = 0;
  std::unique_ptr<SaveGateBarrier> barrier;
  if (failure == QLatin1String("before-create"))
    hook = m_hooks->addAction(HookNames::NodeBeforeCreate,
                              [](HookContext &p_ctx, const QVariantMap &) { p_ctx.cancel(); });
  if (failure == QLatin1String("after-create"))
    hook = m_hooks->addAction(HookNames::NodeAfterCreate, [](HookContext &, const QVariantMap &) {
      throw std::runtime_error("archive hook");
    });
  if (failure == QLatin1String("first-save") || failure == QLatin1String("source-save"))
    hook =
        m_hooks->addAction(HookNames::FileBeforeSave, [&](HookContext &p_ctx, const QVariantMap &) {
          if (failure == QLatin1String("first-save") ||
              !controller->getDocument().getCompletedTaskCount())
            p_ctx.cancel();
        });
  if (failure == QLatin1String("busy-gate"))
    hook = m_hooks->addAction(HookNames::NodeBeforeCreate, [&](HookContext &, const QVariantMap &) {
      barrier = std::make_unique<SaveGateBarrier>(*m_gate, m_notebook);
    });
  const auto cleanup = qScopeGuard([&]() {
    barrier.reset();
    if (hook)
      m_hooks->removeAction(hook);
    m_buffers->registerActiveWriter(buffer.id(), reinterpret_cast<quintptr>(window),
                                    [window] { return window->getLatestContent(); });
  });
  QVERIFY(!controller->archiveCompletedTasks());
  barrier.reset();
  const auto archivedPath = absolute(QStringLiteral("failure.archived.todo"));
  const bool created =
      failure == QLatin1String("after-create") || failure == QLatin1String("source-save");
  QCOMPARE(QFileInfo::exists(archivedPath), created);
  if (created) {
    const auto archived = TodoDocument::parse(QString::fromUtf8(readBytes(archivedPath)));
    QVERIFY(archived.isValid());
    QVERIFY(archived.findItem(QStringLiteral("id:done")));
  }
  QCOMPARE(controller->getDocument().getCompletedTaskCount(),
           failure == QLatin1String("source-save") ? 0 : 1);
  if (failure == QLatin1String("source-save"))
    QVERIFY(window->isModified());
  if (failure != QLatin1String("memory-only"))
    QCOMPARE(readBytes(absolute(QStringLiteral("failure.todo"))), c_source);
}

void TestTodoViewWindow::archiveOwnerRetirement_data() {
  QTest::addColumn<bool>("afterCreation");
  QTest::newRow("before-save") << false;
  QTest::newRow("after-archive-write") << true;
}

void TestTodoViewWindow::archiveOwnerRetirement() {
  QFETCH(bool, afterCreation);
  createArea();
  QVERIFY(openNote(QStringLiteral("retired.todo")).isValid());
  QPointer<TodoViewWindow> window(current());
  QVERIFY(window);
  focusTasks(window);
  auto *controller = window->getController();
  const auto id = window->getViewWindowId();
  const auto retire = [&]() {
    QVERIFY(m_area->getController()->closeViewWindow(id, true));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  };
  if (afterCreation) {
    m_hooks->addAction(HookNames::NodeAfterCreate,
                       [&](HookContext &, const QVariantMap &) { retire(); });
  } else {
    connect(controller, &TodoViewWindowController::archiveStateChanged, this, retire);
  }
  QVERIFY(!controller->archiveCompletedTasks());
  QVERIFY(window.isNull());
  QCOMPARE(readBytes(absolute(QStringLiteral("retired.todo"))), c_source);
  const auto destination = absolute(QStringLiteral("retired.archived.todo"));
  QCOMPARE(QFileInfo::exists(destination), afterCreation);
  if (afterCreation) {
    const auto archive = TodoDocument::parse(QString::fromUtf8(readBytes(destination)));
    QVERIFY(archive.findItem(QStringLiteral("id:done")));
  }
}

void TestTodoViewWindow::archiveSkipsDanglingDestination_data() {
  QTest::addColumn<bool>("external");
  QTest::newRow("notebook") << false;
  QTest::newRow("standalone") << true;
}

void TestTodoViewWindow::archiveSkipsDanglingDestination() {
  QFETCH(bool, external);
  createArea();
  QString path;
  if (external) {
    path = m_directory->filePath(QStringLiteral("linked.todo"));
    QVERIFY(writeBytes(path, c_source));
    QVERIFY(m_buffers->openBuffer({{}, path}).isValid());
  } else {
    QVERIFY(openNote(QStringLiteral("linked.todo")).isValid());
    path = absolute(QStringLiteral("linked.todo"));
  }
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  const auto destination = QFileInfo(path).dir().filePath(QStringLiteral("linked.archived.todo"));
  const auto target = m_directory->filePath(QStringLiteral("vanishing"));
  QVERIFY(QDir().mkpath(target));
#ifdef Q_OS_WIN
  QCOMPARE(QProcess::execute(QStringLiteral("cmd.exe"),
                             {QStringLiteral("/d"), QStringLiteral("/c"), QStringLiteral("mklink"),
                              QStringLiteral("/J"), QDir::toNativeSeparators(destination),
                              QDir::toNativeSeparators(target)}),
           0);
#else
  QVERIFY(QFile::link(target, destination));
#endif
  const auto cleanup = qScopeGuard([&]() {
#ifdef Q_OS_WIN
    QDir().rmdir(destination);
#else
    QFile::remove(destination);
#endif
  });
  QVERIFY(QDir().rmdir(target));
  QVERIFY(QFileInfo(destination).isSymbolicLink() || QFileInfo(destination).isJunction());
  QSignalSpy archived(window->getController(), &TodoViewWindowController::tasksArchived);
  QVERIFY(window->getController()->archiveCompletedTasks());
  QCOMPARE(archived.count(), 1);
  const auto result = archived.first().first().toString();
  const auto archivePath = external ? result : absolute(result);
  QCOMPARE(QFileInfo(archivePath).fileName(), QStringLiteral("linked.archived_1.todo"));
  QVERIFY(QFileInfo(destination).isSymbolicLink() || QFileInfo(destination).isJunction());
  const auto archive = TodoDocument::parse(QString::fromUtf8(readBytes(archivePath)));
  QVERIFY(archive.findItem(QStringLiteral("id:done")));
  QCOMPARE(window->getController()->getDocument().getCompletedTaskCount(), 0);
}

void TestTodoViewWindow::archiveNameExhaustion() {
  const auto folder = m_directory->filePath(QStringLiteral("occupied"));
  QVERIFY(QDir().mkpath(folder));
  const QDir directory(folder);
  for (int suffix = 0; suffix <= 10000; ++suffix) {
    const auto name = suffix == 0 ? QStringLiteral("tasks.archived.todo")
                                  : QStringLiteral("tasks.archived_%1.todo").arg(suffix);
    QFile file(directory.filePath(name));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::NewOnly));
  }
  const auto result = m_notebooks->createFileWithContent(
      {}, folder, QStringLiteral("tasks.archived.todo"), QByteArray("Must not overwrite"));
  QVERIFY(!result.committed && !result.saved);
  QCOMPARE(result.errorCode, QStringLiteral("invalid_name"));
  QCOMPARE(QFileInfo(directory.filePath(QStringLiteral("tasks.archived.todo"))).size(), 0);
  QCOMPARE(QFileInfo(directory.filePath(QStringLiteral("tasks.archived_10000.todo"))).size(), 0);
  QVERIFY(!QFileInfo::exists(directory.filePath(QStringLiteral("tasks.archived_10001.todo"))));
}

void TestTodoViewWindow::stickerNotebookResolution_data() {
  QTest::addColumn<QString>("scenario");
  QTest::newRow("current-notebook") << QStringLiteral("current");
  QTest::newRow("opened-default-precedes-current") << QStringLiteral("opened");
  QTest::newRow("reopen-default-with-no-notebooks") << QStringLiteral("closed");
  QTest::newRow("unavailable-default-with-no-notebooks") << QStringLiteral("missing");
}

void TestTodoViewWindow::stickerNotebookResolution() {
  QFETCH(QString, scenario);
  const auto defaultRoot = m_directory->filePath(QStringLiteral("default-notebook"));
  QString defaultId;
  if (scenario == QLatin1String("opened") || scenario == QLatin1String("closed")) {
    defaultId = m_notebooks->createNotebook(defaultRoot, QStringLiteral("{\"name\":\"Default\"}"),
                                            NotebookType::Bundled);
    QVERIFY(!defaultId.isEmpty());
  }
  const auto closeDefault = qScopeGuard([&]() {
    if (!defaultId.isEmpty())
      m_notebooks->closeNotebook(defaultId);
  });
  m_config->getSessionConfig().setCurrentNotebook(m_notebook);
  m_config->getSessionConfig().setTodoStickerFilePath({});
  if (scenario == QLatin1String("closed"))
    QVERIFY(m_notebooks->closeNotebook(defaultId));
  if (scenario == QLatin1String("closed") || scenario == QLatin1String("missing")) {
    QVERIFY(m_notebooks->closeNotebook(m_notebook));
    m_notebook.clear();
  }
  const QString expected = scenario == QLatin1String("current")
                               ? absolute(QStringLiteral("My TODOs.todo"))
                               : QDir(defaultRoot).filePath(QStringLiteral("My TODOs.todo"));
  if (scenario == QLatin1String("opened")) {
    QVERIFY(!m_notebooks->createFile(defaultId, {}, QStringLiteral("My TODOs.todo")).isEmpty());
    QVERIFY(writeBytes(expected, c_source));
  }
  TodoStickerController controller(*m_services);
  controller.setDefaultNotebookPathForTest(defaultRoot);
  controller.initialize();
  if (scenario == QLatin1String("missing")) {
    QVERIFY(!controller.isReady());
    QVERIFY(!controller.getError().isEmpty());
    QVERIFY(m_config->getSessionConfig().getTodoStickerFilePath().isEmpty());
    QVERIFY(!QFileInfo::exists(expected));
    return;
  }
  QTRY_VERIFY2(controller.isReady(), qPrintable(controller.getError()));
  QCOMPARE(QFileInfo(controller.getFilePath()).canonicalFilePath(),
           QFileInfo(expected).canonicalFilePath());
  const auto bytes = readBytes(expected);
  if (scenario == QLatin1String("opened"))
    QCOMPARE(bytes, c_source);
  else {
    const auto document = TodoDocument::parse(QString::fromUtf8(bytes));
    QVERIFY(document.isValid());
    QCOMPARE(document.m_lists.size(), 1);
    QCOMPARE(document.defaultTaskList(), &document.m_lists.first());
    QCOMPARE(document.m_lists.first().m_title, QStringLiteral("Tasks"));
  }
  controller.refresh();
  QCOMPARE(readBytes(expected), bytes);
  QVERIFY(!QFileInfo::exists(
      QDir(QFileInfo(expected).absolutePath()).filePath(QStringLiteral("My TODOs_1.todo"))));
  QVERIFY(m_buffers->listBuffers().isEmpty());
}

void TestTodoViewWindow::stickerBackingFilePersistsAndShares() {
  m_config->getSessionConfig().setCurrentNotebook(m_notebook);
  m_config->getSessionConfig().setTodoStickerFilePath({});
  TodoStickerController first(*m_services);
  first.setDefaultNotebookPathForTest(m_directory->filePath(QStringLiteral("not-default")));
  first.initialize();
  QTRY_VERIFY(first.isReady());
  TodoStickerController second(*m_services);
  second.initialize();
  QTRY_VERIFY(second.isReady());
  const auto name = QStringLiteral("chosen.todo");
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, name).isEmpty());
  QVERIFY(writeBytes(absolute(name), c_source));
  QVERIFY(first.setFilePath(absolute(name)));
  QTRY_COMPARE(second.getFilePath(), first.getFilePath());
  QTRY_VERIFY(second.isReady());
  QTRY_COMPARE(second.getDocument().m_lists.size(), 2);
  QVERIFY(!first.setFilePath(absolute(QStringLiteral("missing-parent/missing.todo"))));
  QCOMPARE(m_config->getSessionConfig().getTodoStickerFilePath(), absolute(name));
  QVERIFY(QMetaObject::invokeMethod(m_config.get(), "doWriteSessionConfig", Qt::DirectConnection));
  const auto resourcePaths = QDir::searchPaths(QStringLiteral("app"));
  ConfigMgr2 restarted(m_configCore.get());
  restarted.init();
  QCOMPARE(restarted.getSessionConfig().getTodoStickerFilePath(), absolute(name));
  // init() restores production app paths; this fixture keeps its separate built RCC.
  QDir::setSearchPaths(QStringLiteral("app"), resourcePaths);
  QVERIFY(QFile::remove(absolute(name)));
  first.refresh();
  QTRY_VERIFY2(first.isReady(), qPrintable(first.getError()));
  QCOMPARE(m_config->getSessionConfig().getTodoStickerFilePath(), absolute(name));
  QVERIFY(QFileInfo::exists(absolute(name)));
  QCOMPARE(first.getDocument().m_lists.size(), 1);
  QCOMPARE(first.getDocument().m_lists.first().m_title, QStringLiteral("Tasks"));
}

void TestTodoViewWindow::stickerDefaultLocationNotification() {
  NotificationService notifications;
  m_services->registerService(&notifications);

  // Failed default resolution when no notebook is open must not notify.
  m_config->getSessionConfig().setTodoStickerFilePath({});
  QVERIFY(m_notebooks->closeNotebook(m_notebook));
  m_notebook.clear();
  const QString missingDefault = m_directory->filePath(QStringLiteral("missing-default"));
  {
    TodoStickerController failed(*m_services);
    failed.setDefaultNotebookPathForTest(missingDefault);
    failed.initialize();
    QVERIFY(!failed.isReady());
    QCOMPARE(notifications.messages().size(), 0);
  }

  // First-time default resolution notifies once with the resolved path.
  m_notebook =
      m_notebooks->createNotebook(m_directory->filePath(QStringLiteral("reopened")),
                                  QStringLiteral("{\"name\":\"Reopened\"}"), NotebookType::Bundled);
  QVERIFY(!m_notebook.isEmpty());
  m_config->getSessionConfig().setCurrentNotebook(m_notebook);

  TodoStickerController first(*m_services);
  first.setDefaultNotebookPathForTest(missingDefault);
  first.initialize();
  QTRY_VERIFY2(first.isReady(), qPrintable(first.getError()));
  QCOMPARE(notifications.messages().size(), 1);
  const auto msg = notifications.messages().first();
  QCOMPARE(msg.m_severity, NotificationMessage::Severity::Info);
  QCOMPARE(msg.m_attention, NotificationMessage::Attention::Interrupt);
  QCOMPARE(msg.m_category, QStringLiteral("todo"));
  QCOMPARE(msg.m_dedupKey, QStringLiteral("todo.sticker.defaultFile"));
  QVERIFY2(msg.m_text.contains(QDir::toNativeSeparators(first.getFilePath())),
           qPrintable(msg.m_text));

  // Refresh, a second controller, and explicit setFilePath must not re-notify.
  first.refresh();
  QCOMPARE(notifications.messages().size(), 1);

  TodoStickerController second(*m_services);
  second.initialize();
  QTRY_VERIFY2(second.isReady(), qPrintable(second.getError()));
  QCOMPARE(notifications.messages().size(), 1);

  const auto chosen = QStringLiteral("chosen.todo");
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, chosen).isEmpty());
  QVERIFY(writeBytes(absolute(chosen), c_source));
  QVERIFY(first.setFilePath(absolute(chosen)));
  QCOMPARE(notifications.messages().size(), 1);
}

void TestTodoViewWindow::stickerInteractionAndSharedDraft() {
  createArea();
  const auto name = QStringLiteral("sticker.todo");
  const auto buffer = openNote(name);
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  auto fields =
      window->getController()->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
  fields.m_note = QStringLiteral("An unsaved editor draft must survive sticker completion");
  QVERIFY(window->getController()->updateTask(QStringLiteral("id:alpha"), fields));
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  TodoSticker sticker(*m_services);
  sticker.resize(420, 460);
  sticker.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));
  auto *controller = sticker.findChild<TodoStickerController *>();
  QVERIFY(controller);
  QTRY_VERIFY2(controller->isReady(), qPrintable(controller->getError()));
  auto *lists = control<QComboBox>(&sticker, "todoStickerLists");
  auto *tasks = control<QListView>(&sticker, "todoStickerTasks");
  QVERIFY(lists && tasks);
  QVERIFY(chooseCombo(lists, lists->findData(QStringLiteral("id:work"))));
  auto *model = controller->getTaskModel();
  auto clickCheck = [&](const QString &p_key) {
    const auto index = model->index(model->rowForKey(p_key));
    if (!index.isValid() || !activate(tasks))
      return false;
    tasks->scrollTo(index);
    const auto point = taskControlPoint(tasks, index);
    QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
    return true;
  };
  QVERIFY(clickCheck(QStringLiteral("id:alpha")));
  QTRY_VERIFY(!controller->isBusy());
  QTRY_VERIFY2(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_checked,
               qPrintable(controller->getError()));
  QVERIFY(sticker.isActiveWindow());
  auto saved = TodoDocument::parse(QString::fromUtf8(readBytes(absolute(name))));
  QVERIFY(saved.findItem(QStringLiteral("id:alpha"))->m_fields.m_checked);
  QCOMPARE(saved.findItem(QStringLiteral("id:alpha"))->m_fields.m_note, fields.m_note);
  QCOMPARE(
      window->getController()->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_note,
      fields.m_note);
  QVERIFY(clickCheck(QStringLiteral("id:alpha")));
  QTRY_VERIFY(!controller->isBusy());
  QTRY_VERIFY(!controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_checked);
  QVERIFY(chooseCombo(lists, lists->findData(QStringLiteral("id:personal"))));
  const auto gamma = model->index(model->rowForKey(QStringLiteral("id:gamma")));
  QVERIFY(gamma.isValid());
  QVERIFY(activate(tasks));
  const auto priorSelection = window->getController()->getSelectedItemKey();
  const auto point = tasks->visualRect(gamma).center();
  QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QCOMPARE(window->getController()->getSelectedItemKey(), priorSelection);
  QCOMPARE(tasks->currentIndex().data(TodoTaskModel::IdRole).toString(),
           QStringLiteral("id:gamma"));
  QTest::mouseDClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QTRY_COMPARE(current(), window);
  QTRY_COMPARE(window->getController()->getProjection().m_listKey, QStringLiteral("id:personal"));
  QCOMPARE(window->getController()->getSelectedItemKey(), QStringLiteral("id:gamma"));

  const auto other = openNote(QStringLiteral("other.todo"));
  QVERIFY(other.isValid());
  QPointer<TodoViewWindow> otherWindow(current());
  QVERIFY(otherWindow && otherWindow != window);
  auto *edit = control<QToolButton>(&sticker, "todoStickerEdit");
  QVERIFY(edit && activate(edit));
  QTest::mouseClick(edit, Qt::LeftButton);
  QTRY_COMPARE(current(), window);
  QVERIFY(otherWindow);
  QCOMPARE(window->getMode(), ViewWindowMode::Edit);
}

void TestTodoViewWindow::stickerExistingFilesRemainUntouched_data() {
  QTest::addColumn<QString>("scenario");
  QTest::newRow("indexed-empty") << QStringLiteral("empty");
  QTest::newRow("unindexed-malformed") << QStringLiteral("malformed");
  QTest::newRow("read-only-existing") << QStringLiteral("readonly");
#ifdef Q_OS_WIN
  QTest::newRow("case-insensitive-existing") << QStringLiteral("case-alias");
#endif
}

void TestTodoViewWindow::stickerExistingFilesRemainUntouched() {
  QFETCH(QString, scenario);
  const auto name = scenario == QLatin1String("case-alias") ? QStringLiteral("my todos.todo")
                                                            : QStringLiteral("My TODOs.todo");
  const auto path = absolute(name);
  const QByteArray source = scenario == QLatin1String("empty")       ? QByteArray()
                            : scenario == QLatin1String("malformed") ? QByteArray("Unowned prose\n")
                                                                     : c_source;
  if (scenario != QLatin1String("malformed"))
    QVERIFY(!m_notebooks->createFile(m_notebook, {}, name).isEmpty());
  QVERIFY(writeBytes(path, source));
  if (scenario == QLatin1String("readonly")) {
    const auto root = m_notebooks->buildAbsolutePath(m_notebook, {});
    QVERIFY(m_notebooks->closeNotebook(m_notebook));
    m_notebook = m_notebooks->openNotebookEx(root, QStringLiteral("{\"readOnly\":true}"));
    QVERIFY(!m_notebook.isEmpty());
  }
  m_config->getSessionConfig().setCurrentNotebook(m_notebook);
  m_config->getSessionConfig().setTodoStickerFilePath({});
  TodoStickerController controller(*m_services);
  controller.setDefaultNotebookPathForTest(m_directory->filePath(QStringLiteral("not-default")));
  controller.initialize();
  QTRY_VERIFY2(controller.isReady(), qPrintable(controller.getError()));
  QCOMPARE(readBytes(path), source);
  QCOMPARE(controller.getDocument().m_source.toUtf8(), source);
  QVERIFY(!QFileInfo::exists(absolute(QStringLiteral("My TODOs_1.todo"))));
  if (scenario == QLatin1String("readonly")) {
    const auto model = controller.getTaskModel();
    const auto alpha = model->index(model->rowForKey(QStringLiteral("id:alpha")));
    QVERIFY(alpha.isValid());
    QVERIFY(!(alpha.flags() & Qt::ItemIsUserCheckable));
    QVERIFY(!model->setData(alpha, Qt::Checked, Qt::CheckStateRole));
    QCOMPARE(readBytes(path), source);
  }
}

void TestTodoViewWindow::stickerCreatesMissingBackingFile_data() {
  QTest::addColumn<QString>("scenario");
  QTest::newRow("indexed-default") << QStringLiteral("default");
  QTest::newRow("configured-new") << QStringLiteral("new");
  QTest::newRow("configured-indexed") << QStringLiteral("indexed");
  QTest::newRow("external-new") << QStringLiteral("external");
  QTest::newRow("read-only-missing") << QStringLiteral("readonly");
  QTest::newRow("raw-indexed") << QStringLiteral("raw");
}

void TestTodoViewWindow::stickerCreatesMissingBackingFile() {
  QFETCH(QString, scenario);
  QString owner = m_notebook;
  if (scenario == QLatin1String("raw")) {
    owner =
        m_notebooks->createNotebook(m_directory->filePath(QStringLiteral("raw-notebook")),
                                    QStringLiteral("{\"name\":\"Raw TODOs\"}"), NotebookType::Raw);
    QVERIFY(!owner.isEmpty());
  }
  const auto closeRaw = qScopeGuard([&]() {
    if (owner != m_notebook && !owner.isEmpty())
      m_notebooks->closeNotebook(owner);
  });
  const auto name = scenario == QLatin1String("default") ? QStringLiteral("My TODOs.todo")
                                                         : QStringLiteral("chosen.todo");
  const auto path = scenario == QLatin1String("external")
                        ? m_directory->filePath(name)
                        : m_notebooks->buildAbsolutePath(owner, name);
  QString originalId;
  if (scenario == QLatin1String("default") || scenario == QLatin1String("indexed") ||
      scenario == QLatin1String("readonly") || scenario == QLatin1String("raw")) {
    originalId = m_notebooks->createFile(owner, {}, name);
    QVERIFY(!originalId.isEmpty());
    QVERIFY(writeBytes(path, c_source));
    QVERIFY(m_notebooks->updateFileMetadata(owner, name, QStringLiteral("{\"retained\":\"yes\"}")));
    QVERIFY(QFile::remove(path));
  }
  if (scenario == QLatin1String("readonly")) {
    const auto root = m_notebooks->buildAbsolutePath(owner, {});
    QVERIFY(m_notebooks->closeNotebook(owner));
    owner = m_notebooks->openNotebookEx(root, QStringLiteral("{\"readOnly\":true}"));
    QVERIFY(!owner.isEmpty());
    m_notebook = owner;
  }
  m_config->getSessionConfig().setCurrentNotebook(owner);
  m_config->getSessionConfig().setTodoStickerFilePath(
      scenario == QLatin1String("default") ? QString() : path);
  TodoStickerController controller(*m_services);
  controller.setDefaultNotebookPathForTest(m_directory->filePath(QStringLiteral("not-default")));
  controller.initialize();
  if (scenario == QLatin1String("readonly")) {
    QVERIFY(!controller.isReady());
    QVERIFY(!controller.getError().isEmpty());
    QVERIFY(!QFileInfo::exists(path));
    return;
  }
  QTRY_VERIFY2(controller.isReady(), qPrintable(controller.getError()));
  QVERIFY(QFileInfo::exists(path));
  QCOMPARE(QFileInfo(controller.getFilePath()).canonicalFilePath(),
           QFileInfo(path).canonicalFilePath());
  const auto created = TodoDocument::parse(QString::fromUtf8(readBytes(path)));
  QVERIFY(created.isValid());
  QCOMPARE(created.m_lists.size(), 1);
  QCOMPARE(created.m_lists.first().m_title, QStringLiteral("Tasks"));
  if (!originalId.isEmpty()) {
    const auto info = m_notebooks->getFileInfo(owner, name);
    QCOMPARE(info.value(QLatin1String(vxcore::kJsonKeyId)).toString(), originalId);
    QCOMPARE(m_notebooks->getFileMetadata(owner, name).value(QStringLiteral("retained")).toString(),
             QStringLiteral("yes"));
  }
  const auto content = readBytes(path);
  const auto collision = m_notebooks->createFileWithContent(
      scenario == QLatin1String("external") ? QString() : owner,
      scenario == QLatin1String("external") ? QFileInfo(path).absolutePath() : QString(), name,
      QByteArray("Must never replace the existing file"), true);
  QVERIFY(!collision.committed && !collision.saved);
  QCOMPARE(readBytes(path), content);
  QVERIFY(!QFileInfo::exists(
      QDir(QFileInfo(path).absolutePath())
          .filePath(QFileInfo(name).completeBaseName() + QStringLiteral("_1.todo"))));
}

void TestTodoViewWindow::stickerRecreatesMissingBodyFromLiveDraft() {
  createArea();
  const auto name = QStringLiteral("live-missing.todo");
  const auto buffer = openNote(name);
  QVERIFY(buffer.isValid());
  auto *window = current();
  focusTasks(window);
  auto fields =
      window->getController()->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields;
  fields.m_note = QStringLiteral("Recover this unsaved draft, not an empty template");
  QVERIFY(window->getController()->updateTask(QStringLiteral("id:alpha"), fields));
  QVERIFY(QFile::remove(absolute(name)));
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  TodoStickerController controller(*m_services);
  controller.initialize();
  QTRY_VERIFY2(controller.isReady(), qPrintable(controller.getError()));
  const auto saved = TodoDocument::parse(QString::fromUtf8(readBytes(absolute(name))));
  QVERIFY(saved.findItem(QStringLiteral("id:alpha")));
  QCOMPARE(saved.findItem(QStringLiteral("id:alpha"))->m_fields.m_note, fields.m_note);
  QVERIFY(saved.findItem(QStringLiteral("id:beta")));
  QCOMPARE(controller.getDocument().m_source.toUtf8(), readBytes(absolute(name)));
}

void TestTodoViewWindow::stickerCompletionKeepsLegacyListSelection_data() {
  QTest::addColumn<QByteArray>("source");
  QTest::newRow("legacy") << QByteArray("## Inbox\n\n- [ ] First\n\n## Later\n\n- [ ] Second\n");
  QTest::newRow("marked-default") << QByteArray(
      "# Default\n<!-- todo-group: {\"id\":\"default\",\"default\":true} -->\n\n"
      "## Inbox\n<!-- todo-list: {\"id\":\"inbox\"} -->\n\n"
      "- [ ] First\n  <!-- todo-item: {\"id\":\"first\"} -->\n\n"
      "## Later\n<!-- todo-list: {\"id\":\"later\",\"default\":true} -->\n\n"
      "- [ ] Second\n  <!-- todo-item: {\"id\":\"second\"} -->\n");
  QTest::newRow("marked-default-idless-owner-and-task")
      << QByteArray("# Default\n<!-- todo-group: {\"default\":true} -->\n\n"
                    "## Inbox\n\n- [ ] First\n\n"
                    "## Later\n<!-- todo-list: {\"default\":true} -->\n\n- [ ] Second\n");
}

void TestTodoViewWindow::stickerCompletionKeepsLegacyListSelection() {
  QFETCH(QByteArray, source);
  const auto name = QStringLiteral("legacy-sticker.todo");
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, name).isEmpty());
  QVERIFY(writeBytes(absolute(name), source));
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  TodoStickerController controller(*m_services);
  controller.initialize();
  QVERIFY(controller.isReady());
  const bool markedDefault = controller.getDocument().defaultTaskList();
  const auto laterKey = controller.getDocument().m_lists.at(1).m_key;
  controller.setView(TodoViewKind::List, laterKey);
  auto *model = controller.getTaskModel();
  QCOMPARE(model->index(0).data().toString(), QStringLiteral("Second"));
  QVERIFY(model->setData(model->index(0), Qt::Checked, Qt::CheckStateRole));
  QTRY_VERIFY(!controller.isBusy());
  const auto *selected = controller.getDocument().findList(controller.getSelectedListKey());
  QVERIFY2(selected, qPrintable(controller.getError()));
  QCOMPARE(controller.getViewKind(), TodoViewKind::List);
  QVERIFY(!controller.getDocument().m_lists.first().m_items.first().m_fields.m_checked);
  if (markedDefault)
    QCOMPARE(controller.getDocument().defaultTaskList()->m_key, controller.getSelectedListKey());
  QCOMPARE(selected->m_title, QStringLiteral("Later"));
  QVERIFY(selected->m_items.first().m_fields.m_checked);
  QVERIFY(model->setData(model->index(model->rowForKey(selected->m_items.first().m_key)),
                         Qt::Unchecked, Qt::CheckStateRole));
  QTRY_VERIFY(!controller.isBusy());
  selected = controller.getDocument().findList(controller.getSelectedListKey());
  QVERIFY(selected);
  QCOMPARE(controller.getViewKind(), TodoViewKind::List);
  if (markedDefault)
    QCOMPARE(controller.getDocument().defaultTaskList()->m_key, controller.getSelectedListKey());
  QCOMPARE(selected->m_title, QStringLiteral("Later"));
  QVERIFY(!selected->m_items.first().m_fields.m_checked);
}

void TestTodoViewWindow::stickerSmartViews_data() {
  QTest::addColumn<TodoViewKind>("view");
  QTest::addColumn<QStringList>("expected");
  QTest::addColumn<QString>("taskKey");
  QTest::newRow("my-day") << TodoViewKind::MyDay
                          << QStringList{QStringLiteral("id:alpha"), QStringLiteral("id:done"),
                                         QStringLiteral("id:gamma")}
                          << QStringLiteral("id:gamma");
  QTest::newRow("important") << TodoViewKind::Important
                             << QStringList{QStringLiteral("id:beta"), QStringLiteral("id:delta"),
                                            QStringLiteral("id:done")}
                             << QStringLiteral("id:delta");
  QTest::newRow("planned-includes-overdue")
      << TodoViewKind::Planned
      << QStringList{QStringLiteral("id:beta"), QStringLiteral("id:done"),
                     QStringLiteral("id:gamma")}
      << QStringLiteral("id:gamma");
}

void TestTodoViewWindow::stickerSmartViews() {
  QFETCH(TodoViewKind, view);
  QFETCH(QStringList, expected);
  QFETCH(QString, taskKey);
  const QDate today(2024, 6, 12);
  const auto source =
      QStringLiteral("## Work\n<!-- todo-list: {\"id\":\"work\"} -->\n\n"
                     "- [ ] Alpha\n  <!-- todo-item: {\"id\":\"alpha\",\"myDay\":\"%1\"} -->\n\n"
                     "- [ ] Beta\n  <!-- todo-item: "
                     "{\"id\":\"beta\",\"myDay\":\"%2\",\"important\":true,\"due\":\"%2\"} -->\n\n"
                     "- [x] Done\n  <!-- todo-item: "
                     "{\"id\":\"done\",\"myDay\":\"%1\",\"important\":true,\"due\":\"%3\"} -->\n\n"
                     "## My Day\n<!-- todo-list: {\"id\":\"personal\"} -->\n\n"
                     "- [ ] Gamma\n  <!-- todo-item: "
                     "{\"id\":\"gamma\",\"myDay\":\"%1\",\"due\":\"%1\"} -->\n\n"
                     "- [ ] Delta\n  <!-- todo-item: "
                     "{\"id\":\"delta\",\"myDay\":\"%3\",\"important\":true} -->\n")
          .arg(today.toString(Qt::ISODate), today.addDays(-1).toString(Qt::ISODate),
               today.addDays(1).toString(Qt::ISODate))
          .toUtf8();
  createArea();
  const auto name = QStringLiteral("smart-sticker.todo");
  const auto buffer = openNote(name, source);
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  TodoSticker sticker(*m_services);
  sticker.resize(420, 460);
  sticker.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));
  auto *controller = sticker.findChild<TodoStickerController *>();
  QVERIFY(controller && controller->isReady());
  controller->setToday(today);
  auto *lists = control<QComboBox>(&sticker, "todoStickerLists");
  auto *tasks = control<QListView>(&sticker, "todoStickerTasks");
  QVERIFY(lists && tasks);
  auto *model = controller->getTaskModel();
  const auto keys = [&]() {
    QStringList result;
    for (int row = 0; row < model->rowCount(); ++row) {
      const auto key = model->index(row).data(TodoTaskModel::IdRole).toString();
      if (!key.isEmpty())
        result.append(key);
    }
    result.sort();
    return result;
  };
  const auto chooseSmart = [&]() {
    return chooseCombo(lists,
                       lists->findData(QVariant::fromValue(view), TodoListModel::ViewKindRole));
  };
  QVERIFY(chooseSmart());
  QCOMPARE(keys(), expected);
  QCOMPARE(controller->getViewKind(), view);
  controller->refresh();
  QCOMPARE(keys(), expected);
  QCOMPARE(lists->currentData(TodoListModel::ViewKindRole).value<TodoViewKind>(), view);
  for (bool checked : {true, false}) {
    tasks->setCurrentIndex(model->index(model->rowForKey(taskKey)));
    QVERIFY(activate(tasks));
    QTest::keyClick(tasks, Qt::Key_Space);
    QTRY_VERIFY(!controller->isBusy());
    QTRY_COMPARE(controller->getDocument().findItem(taskKey)->m_fields.m_checked, checked);
    QCOMPARE(controller->getViewKind(), view);
    QCOMPARE(keys(), expected);
    QCOMPARE(lists->currentData(TodoListModel::ViewKindRole).value<TodoViewKind>(), view);
    const auto saved = TodoDocument::parse(QString::fromUtf8(readBytes(absolute(name))));
    QCOMPARE(saved.findItem(taskKey)->m_fields.m_checked, checked);
    QCOMPARE(saved.findItem(QStringLiteral("id:beta"))->m_fields.m_due, today.addDays(-1));
  }
  const auto target = model->index(model->rowForKey(taskKey));
  QVERIFY(activate(tasks));
  const auto priorSelection = window->getController()->getSelectedItemKey();
  const auto point = tasks->visualRect(target).center();
  QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QCOMPARE(window->getController()->getSelectedItemKey(), priorSelection);
  QCOMPARE(tasks->currentIndex().data(TodoTaskModel::IdRole).toString(), taskKey);
  QTest::mouseDClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QTRY_COMPARE(current(), window);
  QTRY_COMPARE(window->getController()->getProjection().m_listKey, QStringLiteral("id:personal"));
  QCOMPARE(window->getController()->getSelectedItemKey(), taskKey);

  // Return to the same real-list identity after a smart selection, not just a different key.
  const QStringList workKeys{QStringLiteral("id:alpha"), QStringLiteral("id:beta"),
                             QStringLiteral("id:done")};
  QVERIFY(chooseCombo(lists, lists->findData(QStringLiteral("id:work"))));
  QCOMPARE(keys(), workKeys);
  QVERIFY(chooseSmart());
  QVERIFY(chooseCombo(lists, lists->findData(QStringLiteral("id:work"))));
  QCOMPARE(controller->getViewKind(), TodoViewKind::List);
  QCOMPARE(keys(), workKeys);
  // A real list named My Day must remain distinct from the smart view.
  QVERIFY(lists->itemText(lists->findData(QStringLiteral("id:personal"))) !=
          lists->itemText(lists->findData(QVariant::fromValue(TodoViewKind::MyDay),
                                          TodoListModel::ViewKindRole)));
  QVERIFY(chooseCombo(lists, lists->findData(QStringLiteral("id:personal"))));
  QCOMPARE(controller->getViewKind(), TodoViewKind::List);
  QCOMPARE(keys(), QStringList({QStringLiteral("id:delta"), QStringLiteral("id:gamma")}));
  QVERIFY(chooseSmart());
  if (view == TodoViewKind::MyDay) {
    controller->setToday(today.addDays(1));
    QCOMPARE(keys(), QStringList({QStringLiteral("id:delta")}));
    controller->refresh();
    QCOMPARE(keys(), QStringList({QStringLiteral("id:delta")}));
    QVERIFY(model->setData(model->index(model->rowForKey(QStringLiteral("id:delta"))), Qt::Checked,
                           Qt::CheckStateRole));
    QTRY_VERIFY(!controller->isBusy());
    QCOMPARE(controller->getViewKind(), TodoViewKind::MyDay);
    QCOMPARE(keys(), QStringList({QStringLiteral("id:delta")}));
    QVERIFY(controller->getDocument().findItem(QStringLiteral("id:delta"))->m_fields.m_checked);
  }
}

void TestTodoViewWindow::stickerQuickAdd_data() {
  QTest::addColumn<TodoViewKind>("view");
  QTest::addColumn<QString>("sourceKind");
  QTest::newRow("selected-list") << TodoViewKind::List << QStringLiteral("normal");
  QTest::newRow("my-day-destination") << TodoViewKind::MyDay << QStringLiteral("normal");
  QTest::newRow("important-no-due-leak") << TodoViewKind::Important << QStringLiteral("normal");
  QTest::newRow("planned-destination-and-date")
      << TodoViewKind::Planned << QStringLiteral("normal");
  QTest::newRow("calendar-due-date") << TodoViewKind::All << QStringLiteral("normal");
  QTest::newRow("empty-document") << TodoViewKind::List << QStringLiteral("empty");
  QTest::newRow("planned-single-list") << TodoViewKind::Planned << QStringLiteral("single");
  QTest::newRow("planned-empty-document") << TodoViewKind::Planned << QStringLiteral("empty");
}

void TestTodoViewWindow::stickerQuickAdd() {
  QFETCH(TodoViewKind, view);
  QFETCH(QString, sourceKind);
  const QDate today(2025, 4, 15);
  const auto source = sourceKind == QLatin1String("normal") ? c_source
                      : sourceKind == QLatin1String("single")
                          ? QByteArray("## Only\n<!-- todo-list: {\"id\":\"only\"} -->\n")
                          : QByteArray();
  createArea();
  const auto name = QStringLiteral("quick-sticker.todo");
  QVERIFY(openNote(name, source).isValid());
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  TodoSticker sticker(*m_services);
  sticker.resize(480, 400);
  sticker.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));
  auto *controller = sticker.findChild<TodoStickerController *>();
  QVERIFY(controller && controller->isReady());
  controller->setToday(today);
  // Stored calendar state must not leak into ordinary/My Day/Important additions.
  if (!(view == TodoViewKind::List && sourceKind == QLatin1String("empty")))
    sticker.setDueDate(today.addDays(4));
  const auto destination = sourceKind == QLatin1String("normal")   ? QStringLiteral("id:personal")
                           : sourceKind == QLatin1String("single") ? QStringLiteral("id:only")
                                                                   : QString();
  if (view != TodoViewKind::All) {
    controller->setView(view, view == TodoViewKind::List ? destination : QString());
  }
  const auto expectedView = controller->getViewKind();
  auto *input = control<QLineEdit>(&sticker, "todoStickerAddTask");
  QVERIFY(input && input->isEnabled());
  const QString typed = QStringLiteral("  Plan *literal* [task]  ");
  QVERIFY(typeText(input, typed));
  QSignalSpy finished(controller, &TodoStickerController::taskAdditionFinished);
  const auto submit = [&]() { QTest::keyClick(input, Qt::Key_Return); };
  const bool chooseDestination =
      expectedView != TodoViewKind::List && sourceKind == QLatin1String("normal");
  const bool chooseDate = expectedView == TodoViewKind::Planned;
  const QDate pickedDue = today.addDays(2);
  if (chooseDestination || chooseDate) {
    QVERIFY(answerDialog(
        "todoStickerAddTaskDialog",
        [&](QDialog *p_dialog) {
          auto *choices = control<QComboBox>(p_dialog, "todoStickerTaskDestination");
          auto *date = control<QDateEdit>(p_dialog, "todoStickerDueDate");
          if (bool(choices) != chooseDestination || bool(date) != chooseDate)
            return false;
          if (choices) {
            const int row = choices->findData(destination);
            if (row < 0)
              return false;
            choices->setCurrentIndex(row);
          }
          if (date)
            date->setDate(pickedDue);
          auto *buttons = p_dialog->findChild<QDialogButtonBox *>();
          if (!buttons)
            return false;
          buttons->button(QDialogButtonBox::Ok)->click();
          return true;
        },
        submit));
  } else {
    submit();
  }
  // Busy or already-cleared Enter must not create a duplicate.
  QTest::keyClick(input, Qt::Key_Return);
  QTRY_COMPARE(finished.size(), 1);
  QVERIFY(finished.first().at(1).toBool());
  QTRY_VERIFY(input->text().isEmpty());
  QCOMPARE(controller->getViewKind(), expectedView);
  const auto saved = TodoDocument::parse(QString::fromUtf8(readBytes(absolute(name))));
  QVERIFY(saved.isValid());
  const TodoItem *added = nullptr;
  int matches = 0;
  for (const auto &list : saved.m_lists) {
    for (const auto &item : list.m_items) {
      if (item.m_fields.m_title == typed.trimmed()) {
        added = &item;
        ++matches;
      }
    }
  }
  QCOMPARE(matches, 1);
  QVERIFY(added);
  if (!destination.isEmpty())
    QCOMPARE(added->m_listKey, destination);
  QVERIFY(saved.findList(added->m_listKey));
  QCOMPARE(added->m_fields.m_myDay, expectedView == TodoViewKind::MyDay ? today : QDate());
  QCOMPARE(added->m_fields.m_important, expectedView == TodoViewKind::Important);
  const auto expectedDue = expectedView == TodoViewKind::Planned ? pickedDue
                           : expectedView == TodoViewKind::All   ? today.addDays(4)
                                                                 : QDate();
  QCOMPARE(added->m_fields.m_due, expectedDue);
  QVERIFY(controller->getTaskModel()->rowForKey(added->m_key) >= 0);
  if (sourceKind == QLatin1String("normal"))
    QCOMPARE(saved.findItem(QStringLiteral("id:alpha"))->m_fields.m_title, QStringLiteral("Alpha"));
}

void TestTodoViewWindow::stickerQuickAddRetainsRejectedDrafts() {
  createArea();
  const auto name = QStringLiteral("reject-add.todo");
  const auto buffer = openNote(name);
  QVERIFY(buffer.isValid());
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  TodoSticker sticker(*m_services);
  sticker.resize(480, 400);
  sticker.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));
  auto *controller = sticker.findChild<TodoStickerController *>();
  auto *input = control<QLineEdit>(&sticker, "todoStickerAddTask");
  QVERIFY(controller && input);
  QSignalSpy finished(controller, &TodoStickerController::taskAdditionFinished);
  QVERIFY(typeText(input, QStringLiteral("   ")));
  QTest::keyClick(input, Qt::Key_Return);
  QCOMPARE(readBytes(absolute(name)), c_source);
  QCOMPARE(finished.size(), 0);
  QVERIFY(typeText(input, QStringLiteral("Keep this draft")));
  controller->setView(TodoViewKind::Important);
  QVERIFY(answerDialog(
      "todoStickerAddTaskDialog",
      [](QDialog *p_dialog) {
        p_dialog->reject();
        return true;
      },
      [&]() { QTest::keyClick(input, Qt::Key_Return); }));
  QCOMPARE(input->text(), QStringLiteral("Keep this draft"));
  QCOMPARE(readBytes(absolute(name)), c_source);
  QVERIFY(answerDialog(
      "todoStickerAddTaskDialog",
      [&](QDialog *p_dialog) {
        sticker.setDueDate(QDate(2025, 4, 20));
        p_dialog->accept();
        return true;
      },
      [&]() { QTest::keyClick(input, Qt::Key_Return); }));
  QCOMPARE(finished.size(), 0);
  QCOMPARE(input->text(), QStringLiteral("Keep this draft"));
  QCOMPARE(readBytes(absolute(name)), c_source);
  controller->setView(TodoViewKind::List, QStringLiteral("id:work"));
  int cancelHook = m_hooks->addAction<BufferEvent>(
      HookNames::FileBeforeSave,
      [id = buffer.id()](HookContext &p_context, const BufferEvent &p_event) {
        if (p_event.bufferId == id)
          p_context.cancel();
      });
  const auto removeHook = qScopeGuard([&]() {
    if (cancelHook >= 0)
      m_hooks->removeAction(cancelHook);
  });
  QVERIFY(activate(input));
  QTest::keyClick(input, Qt::Key_Return);
  QTRY_COMPARE(finished.size(), 1);
  QVERIFY(!finished.first().at(1).toBool());
  QCOMPARE(input->text(), QStringLiteral("Keep this draft"));
  QCOMPARE(readBytes(absolute(name)), c_source);
  m_hooks->removeAction(cancelHook);
  cancelHook = -1;
  QTest::keyClick(input, Qt::Key_Return);
  QTRY_COMPARE(finished.size(), 2);
  QVERIFY(finished.last().at(1).toBool());
  QVERIFY(input->text().isEmpty());
  const auto saved = TodoDocument::parse(QString::fromUtf8(readBytes(absolute(name))));
  int count = 0;
  for (const auto &list : saved.m_lists)
    for (const auto &item : list.m_items)
      count += item.m_fields.m_title == QLatin1String("Keep this draft");
  QCOMPARE(count, 1);
}

void TestTodoViewWindow::stickerQuickAddPendingState_data() {
  QTest::addColumn<bool>("changeDate");
  QTest::newRow("preserve-newer-input") << false;
  QTest::newRow("capture-calendar-date") << true;
}

void TestTodoViewWindow::stickerQuickAddPendingState() {
  QFETCH(bool, changeDate);
  const auto name = QStringLiteral("pending-add.todo");
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, name).isEmpty());
  QVERIFY(
      writeBytes(absolute(name), QByteArray("## Only\n<!-- todo-list: {\"id\":\"only\"} -->\n")));
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  TodoSticker sticker(*m_services);
  sticker.resize(480, 400);
  sticker.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));
  auto *controller = sticker.findChild<TodoStickerController *>();
  auto *input = control<QLineEdit>(&sticker, "todoStickerAddTask");
  QVERIFY(controller && input);
  const QDate day(2025, 4, 20);
  if (changeDate)
    sticker.setDueDate(day);
  QVERIFY(typeText(input, QStringLiteral("Submitted task")));
  QSignalSpy finished(controller, &TodoStickerController::taskAdditionFinished);
  SaveGateBarrier barrier(*m_gate, m_notebook);
  QTest::keyClick(input, Qt::Key_Return);
  QVERIFY(controller->isBusy());
  QVERIFY(input->isEnabled() && input->isReadOnly());
  if (changeDate)
    sticker.setDueDate(day.addDays(1));
  else
    input->setText(QStringLiteral("Next draft"));
  QTest::keyClick(input, Qt::Key_Return);
  barrier.release();
  QTRY_COMPARE(finished.size(), 1);
  QVERIFY(finished.first().at(1).toBool());
  QCOMPARE(input->text(), changeDate ? QString() : QStringLiteral("Next draft"));
  const auto saved = TodoDocument::parse(QString::fromUtf8(readBytes(absolute(name))));
  const auto *list = saved.findList(QStringLiteral("id:only"));
  QVERIFY(list);
  QCOMPARE(list->m_items.size(), 1);
  QCOMPARE(list->m_items.first().m_fields.m_title, QStringLiteral("Submitted task"));
  QCOMPARE(list->m_items.first().m_fields.m_due, changeDate ? day : QDate());
  if (changeDate) {
    QCOMPARE(controller->getDueDate(), day.addDays(1));
    QCOMPARE(controller->getViewKind(), TodoViewKind::All);
    QCOMPARE(controller->getTaskModel()->rowForKey(list->m_items.first().m_key), -1);
  }
}

void TestTodoViewWindow::stickerQuickAddReadOnlyAndInvalid_data() {
  QTest::addColumn<bool>("invalid");
  QTest::newRow("read-only") << false;
  QTest::newRow("invalid-document") << true;
}

void TestTodoViewWindow::stickerQuickAddReadOnlyAndInvalid() {
  QFETCH(bool, invalid);
  createArea();
  const auto source = invalid ? QByteArray("Unowned prose\n") : c_source;
  const auto name = QStringLiteral("unwritable-add.todo");
  FileOpenSettings settings;
  settings.m_readOnly = !invalid;
  QVERIFY(openNote(name, source, settings).isValid());
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  TodoSticker sticker(*m_services);
  sticker.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));
  auto *controller = sticker.findChild<TodoStickerController *>();
  auto *input = control<QLineEdit>(&sticker, "todoStickerAddTask");
  QVERIFY(controller && input && !input->isEnabled());
  QCOMPARE(controller->addTask(QStringLiteral("Must not be added"), QStringLiteral("id:work")), 0);
  QCOMPARE(readBytes(absolute(name)), source);
}

void TestTodoViewWindow::calendarSelectsStickerDueDate() {
  const QDate day(2025, 4, 15);
  const auto source =
      QStringLiteral(
          "## Work\n<!-- todo-list: {\"id\":\"work\"} -->\n\n"
          "- [ ] First\n  <!-- todo-item: {\"id\":\"first\",\"due\":\"%1\"} -->\n\n"
          "- [x] Done\n  <!-- todo-item: {\"id\":\"done\",\"due\":\"%1\"} -->\n\n"
          "- [ ] Other\n  <!-- todo-item: {\"id\":\"other\",\"due\":\"%2\"} -->\n\n"
          "## Personal\n<!-- todo-list: {\"id\":\"personal-list\"} -->\n\n"
          "- [ ] Personal\n  <!-- todo-item: {\"id\":\"personal\",\"due\":\"%1\"} -->\n\n"
          "- [ ] No date\n  <!-- todo-item: {\"id\":\"no-date\"} -->\n")
          .arg(day.toString(Qt::ISODate), day.addDays(1).toString(Qt::ISODate))
          .toUtf8();
  const auto name = QStringLiteral("calendar.todo");
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, name).isEmpty());
  QVERIFY(writeBytes(absolute(name), source));
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  int changed = 0, clicked = 0;
  const int changedHook =
      m_hooks->addAction(HookNames::DashboardCalendarDateChanged,
                         [&](HookContext &, const QVariantMap &) { ++changed; });
  const int clickedHook =
      m_hooks->addAction(HookNames::DashboardCalendarDateClicked,
                         [&](HookContext &, const QVariantMap &) { ++clicked; });
  const auto removeHooks = qScopeGuard([&]() {
    m_hooks->removeAction(changedHook);
    m_hooks->removeAction(clickedHook);
  });
  CalendarSticker calendar(*m_services);
  TodoSticker sticker(*m_services);
  QSignalSpy settings(&calendar, &Sticker::settingsChanged);
  auto *dates = calendar.findChild<QCalendarWidget *>();
  auto *controller = sticker.findChild<TodoStickerController *>();
  QVERIFY(dates && controller);
  calendar.loadSettings(
      QJsonObject{{QStringLiteral("selectedDate"), day.addDays(-1).toString(Qt::ISODate)}});
  QCOMPARE(changed, 0);
  QCOMPARE(clicked, 0);
  QCOMPARE(settings.size(), 0);
  QVERIFY(!controller->getDueDate().isValid());
  dates->setSelectedDate(day);
  QCOMPARE(changed, 1);
  QCOMPARE(settings.size(), 1);
  QCOMPARE(clicked, 0);
  QCOMPARE(controller->getDueDate(), day);
  sticker.resize(480, 400);
  sticker.show();
  calendar.resize(420, 320);
  calendar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));
  QVERIFY(QTest::qWaitForWindowExposed(&calendar));
  QTRY_VERIFY(controller->isReady());
  QCOMPARE(controller->getViewKind(), TodoViewKind::All);
  auto *model = controller->getTaskModel();
  const auto keys = [&]() {
    QStringList result;
    for (int row = 0; row < model->rowCount(); ++row) {
      const auto key = model->index(row).data(TodoTaskModel::IdRole).toString();
      if (!key.isEmpty())
        result.append(key);
    }
    result.sort();
    return result;
  };
  const QStringList sameDay{QStringLiteral("id:done"), QStringLiteral("id:first"),
                            QStringLiteral("id:personal")};
  QCOMPARE(keys(), sameDay);
  QVERIFY(model->setData(model->index(model->rowForKey(QStringLiteral("id:done"))), Qt::Unchecked,
                         Qt::CheckStateRole));
  QTRY_VERIFY(!controller->isBusy());
  QCOMPARE(keys(), sameDay);
  QCOMPARE(controller->getViewKind(), TodoViewKind::All);
  controller->setView(TodoViewKind::Important);
  auto *grid = dates->findChild<QAbstractItemView *>();
  QVERIFY(grid && activate(grid));
  const auto selected = grid->currentIndex();
  QVERIFY(selected.isValid());
  QTest::mouseClick(grid->viewport(), Qt::LeftButton, Qt::NoModifier,
                    grid->visualRect(selected).center());
  QCOMPARE(dates->selectedDate(), day);
  QCOMPARE(changed, 1);
  QCOMPARE(clicked, 1);
  QCOMPARE(settings.size(), 1);
  QCOMPARE(controller->getViewKind(), TodoViewKind::All);
  QCOMPARE(keys(), sameDay);
  QTest::keyClick(grid, Qt::Key_Right);
  QCOMPARE(dates->selectedDate(), day.addDays(1));
  QCOMPARE(changed, 2);
  QCOMPARE(clicked, 1);
  QCOMPARE(settings.size(), 2);
  QCOMPARE(controller->getDueDate(), day.addDays(1));
  QCOMPARE(keys(), QStringList({QStringLiteral("id:other")}));
  sticker.setDueDate(QDate());
  QCOMPARE(controller->getDueDate(), day.addDays(1));
  QCOMPARE(keys(), QStringList({QStringLiteral("id:other")}));
  auto *lists = control<QComboBox>(&sticker, "todoStickerLists");
  QVERIFY(lists);
  int dateEntries = 0;
  for (int row = 0; row < lists->count(); ++row)
    dateEntries += lists->itemData(row, TodoListModel::ViewKindRole).value<TodoViewKind>() ==
                   TodoViewKind::All;
  QCOMPARE(dateEntries, 1);
  controller->setView(TodoViewKind::List, QStringLiteral("id:personal-list"));
  QCOMPARE(keys(), QStringList({QStringLiteral("id:no-date"), QStringLiteral("id:personal")}));
  QVERIFY(chooseCombo(
      lists, lists->findData(QVariant::fromValue(TodoViewKind::All), TodoListModel::ViewKindRole)));
  QCOMPARE(keys(), QStringList({QStringLiteral("id:other")}));
}

void TestTodoViewWindow::stickerTaskActivation_data() {
  QTest::addColumn<QString>("action");
  QTest::addColumn<bool>("singleClickStyle");
  QTest::addColumn<bool>("configuredRead");
  for (const bool configuredRead : {false, true}) {
    const QByteArray prefix = configuredRead ? "read-" : "edit-";
    QTest::newRow((prefix + "double-click").constData())
        << QStringLiteral("double") << false << configuredRead;
    QTest::newRow((prefix + "return").constData())
        << QStringLiteral("return") << false << configuredRead;
    QTest::newRow((prefix + "enter").constData())
        << QStringLiteral("enter") << false << configuredRead;
    QTest::newRow((prefix + "single-click-style").constData())
        << QStringLiteral("double") << true << configuredRead;
  }
}

void TestTodoViewWindow::stickerTaskActivation() {
  QFETCH(QString, action);
  QFETCH(bool, singleClickStyle);
  QFETCH(bool, configuredRead);
  createArea();
  const auto configuredMode = configuredRead ? ViewWindowMode::Read : ViewWindowMode::Edit;
  m_config->getCoreConfig().setDefaultOpenMode(configuredMode);
  const auto name = QStringLiteral("activation.todo");
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, name).isEmpty());
  QVERIFY(writeBytes(absolute(name), c_source));
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  std::unique_ptr<SingleClickTaskStyle> style;
  if (singleClickStyle)
    style = std::make_unique<SingleClickTaskStyle>();
  TodoSticker sticker(*m_services);
  auto *tasks = control<TodoTaskView>(&sticker, "todoStickerTasks");
  QVERIFY(tasks);
  if (style)
    tasks->setStyle(style.get());
  sticker.resize(440, 420);
  sticker.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));
  auto *controller = sticker.findChild<TodoStickerController *>();
  QTRY_VERIFY(controller && controller->isReady());
  controller->setView(TodoViewKind::List, QStringLiteral("id:personal"));
  auto *model = controller->getTaskModel();
  const auto target = model->index(model->rowForKey(QStringLiteral("id:gamma")));
  QVERIFY(target.isValid());
  QSignalSpy activated(tasks, &TodoTaskView::taskActivated);
  QVERIFY(activate(tasks));
  const auto point = tasks->visualRect(target).center();
  QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QCOMPARE(tasks->currentIndex().data(TodoTaskModel::IdRole).toString(),
           QStringLiteral("id:gamma"));
  QVERIFY(tasks->selectionModel()->isSelected(tasks->currentIndex()));
  QVERIFY(!current());
  QCOMPARE(activated.size(), 0);
  QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QString(), true);
  QCoreApplication::sendEvent(tasks, &repeat);
  QVERIFY(!current());
  QCOMPARE(activated.size(), 0);
  if (action == QLatin1String("double"))
    QTest::mouseDClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  else
    QTest::keyClick(tasks, action == QLatin1String("return") ? Qt::Key_Return : Qt::Key_Enter);
  QTRY_VERIFY(current());
  QCOMPARE(activated.size(), 1);
  QCOMPARE(current()->getBuffer().resolvedPath(), absolute(name));
  QCOMPARE(current()->getController()->getProjection().m_listKey, QStringLiteral("id:personal"));
  QCOMPARE(current()->getController()->getSelectedItemKey(), QStringLiteral("id:gamma"));
  auto *window = current();
  QCOMPARE(window->getMode(), configuredMode);
  QCOMPARE(window->getLatestContent().toUtf8(), c_source);
  QTRY_VERIFY(window->getTodoEditor()->isVisible());

  // The sticker's explicit Edit action must also override an existing Read tab.
  m_config->getCoreConfig().setDefaultOpenMode(ViewWindowMode::Read);
  window->setMode(ViewWindowMode::Read);
  auto *edit = control<QToolButton>(&sticker, "todoStickerEdit");
  QVERIFY(edit && activate(edit));
  QTest::mouseClick(edit, Qt::LeftButton);
  QTRY_COMPARE(current(), window);
  QCOMPARE(window->getMode(), ViewWindowMode::Edit);
  QCOMPARE(window->getLatestContent().toUtf8(), c_source);
  QTRY_VERIFY(window->getTodoEditor()->isVisible());
  QVERIFY(!window->isModified());
  QCOMPARE(readBytes(absolute(name)), c_source);
}

void TestTodoViewWindow::stickerSharedTaskControls_data() {
  QTest::addColumn<bool>("readOnly");
  QTest::newRow("editable") << false;
  QTest::newRow("read-only") << true;
}

void TestTodoViewWindow::stickerSharedTaskControls() {
  QFETCH(bool, readOnly);
  const auto name = QStringLiteral("shared-controls.todo");
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, name).isEmpty());
  QVERIFY(writeBytes(absolute(name), c_source));
  if (readOnly) {
    FileOpenSettings settings;
    settings.m_readOnly = true;
    QVERIFY(m_buffers->openBuffer({m_notebook, name}, settings).isValid());
  }
  createArea();
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  TodoSticker sticker(*m_services);
  sticker.resize(440, 460);
  sticker.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));
  auto *controller = sticker.findChild<TodoStickerController *>();
  auto *tasks = control<TodoTaskView>(&sticker, "todoStickerTasks");
  QVERIFY(controller && tasks && controller->isReady());
  auto *model = controller->getTaskModel();
  QSignalSpy activated(tasks, &TodoTaskView::taskActivated);
  const auto click = [&](const QString &p_key, TaskControl p_control) {
    const auto index = model->index(model->rowForKey(p_key));
    if (!index.isValid() || !activate(tasks))
      return false;
    tasks->scrollTo(index);
    QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier,
                      taskControlPoint(tasks, index, p_control));
    return true;
  };
  const auto today = QDate::currentDate();
  controller->setToday(today);
  QVERIFY(click(QStringLiteral("id:alpha"), TaskControl::MyDay));
  QTRY_VERIFY(!controller->isBusy());
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_myDay,
           readOnly ? QDate() : today);
  auto daySaved = TodoDocument::parse(QString::fromUtf8(readBytes(absolute(name))));
  QCOMPARE(daySaved.findItem(QStringLiteral("id:alpha"))->m_fields.m_myDay,
           readOnly ? QDate() : today);
  QVERIFY(!current());
  QCOMPARE(activated.size(), 0);
  const auto dayIndex = model->index(model->rowForKey(QStringLiteral("id:alpha")));
  const auto dayPoint = taskControlPoint(tasks, dayIndex, TaskControl::MyDay);
  QTest::mouseDClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, dayPoint);
  QTest::mouseRelease(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, dayPoint);
  QTRY_VERIFY(!controller->isBusy());
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_myDay,
           readOnly ? QDate() : today);
  QCOMPARE(activated.size(), 0);
  QVERIFY(click(QStringLiteral("id:alpha"), TaskControl::Star));
  QTRY_VERIFY(!controller->isBusy());
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_important,
           !readOnly);
  auto saved = TodoDocument::parse(QString::fromUtf8(readBytes(absolute(name))));
  QCOMPARE(saved.findItem(QStringLiteral("id:alpha"))->m_fields.m_important, !readOnly);
  QVERIFY(!current());
  QCOMPARE(activated.size(), 0);
  // A control's double-click/trailing release must not become body activation or another toggle.
  auto index = model->index(model->rowForKey(QStringLiteral("id:alpha")));
  auto point = taskControlPoint(tasks, index, TaskControl::Star);
  QTest::mouseDClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QTest::mouseRelease(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QTRY_VERIFY(!controller->isBusy());
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_important,
           !readOnly);
  QVERIFY(!current());
  QCOMPARE(activated.size(), 0);
  QVERIFY(click(QStringLiteral("id:alpha"), TaskControl::Check));
  QTRY_VERIFY(!controller->isBusy());
  QCOMPARE(controller->getDocument().findItem(QStringLiteral("id:alpha"))->m_fields.m_checked,
           !readOnly);
  QVERIFY(!current());
  QCOMPARE(activated.size(), 0);

  int header = model->getActiveCount();
  QVERIFY(model->index(header).data(TodoTaskModel::SectionRole).toBool());
  QVERIFY(activate(tasks));
  point = tasks->visualRect(model->index(header)).center();
  QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QVERIFY(tasks->currentIndex().data(TodoTaskModel::SectionRole).toBool());
  QVERIFY(tasks->selectionModel()->isSelected(tasks->currentIndex()));
  QVERIFY(!model->index(header).data(TodoTaskModel::ExpandedRole).toBool());
  QCOMPARE(model->rowForKey(QStringLiteral("id:done")), -1);
  controller->refresh();
  header = model->getActiveCount();
  QVERIFY(!model->index(header).data(TodoTaskModel::ExpandedRole).toBool());
  tasks->setCurrentIndex(model->index(header));
  QTest::keyClick(tasks, Qt::Key_Return);
  QVERIFY(model->rowForKey(QStringLiteral("id:done")) >= 0);
  tasks->setCurrentIndex(model->index(header));
  QTest::keyClick(tasks, Qt::Key_Space);
  QCOMPARE(model->rowForKey(QStringLiteral("id:done")), -1);
  QTest::keyClick(tasks, Qt::Key_Enter);
  QVERIFY(model->rowForKey(QStringLiteral("id:done")) >= 0);
  QCOMPARE(activated.size(), 0);
  QVERIFY(!current());
  if (readOnly) {
    QCOMPARE(readBytes(absolute(name)), c_source);
  } else {
    controller->setView(TodoViewKind::MyDay);
    QVERIFY(click(QStringLiteral("id:alpha"), TaskControl::MyDay));
    QTRY_VERIFY(!controller->isBusy());
    QCOMPARE(controller->getViewKind(), TodoViewKind::MyDay);
    QCOMPARE(model->rowForKey(QStringLiteral("id:alpha")), -1);
    saved = TodoDocument::parse(QString::fromUtf8(readBytes(absolute(name))));
    QVERIFY(!saved.findItem(QStringLiteral("id:alpha"))->m_fields.m_myDay.isValid());
    controller->setView(TodoViewKind::Important);
    QVERIFY(click(QStringLiteral("id:alpha"), TaskControl::Star));
    QTRY_VERIFY(!controller->isBusy());
    QCOMPARE(controller->getViewKind(), TodoViewKind::Important);
    QCOMPARE(model->rowForKey(QStringLiteral("id:alpha")), -1);
    saved = TodoDocument::parse(QString::fromUtf8(readBytes(absolute(name))));
    QVERIFY(!saved.findItem(QStringLiteral("id:alpha"))->m_fields.m_important);
  }
}

void TestTodoViewWindow::stickerMyDayCapturesDisplayedDate() {
  const auto name = QStringLiteral("captured-my-day.todo");
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, name).isEmpty());
  QVERIFY(writeBytes(absolute(name), c_source));
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  TodoSticker sticker(*m_services);
  sticker.resize(480, 460);
  sticker.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));
  auto *controller = sticker.findChild<TodoStickerController *>();
  auto *tasks = control<TodoTaskView>(&sticker, "todoStickerTasks");
  QVERIFY(controller && tasks && controller->isReady());
  const QDate day(2025, 4, 20);
  const auto key = QStringLiteral("id:alpha");
  controller->setToday(day);
  controller->setView(TodoViewKind::List, QStringLiteral("id:work"));
  auto *model = controller->getTaskModel();
  const auto clickMark = [&]() {
    const auto index = model->index(model->rowForKey(key));
    if (!index.isValid() || !activate(tasks))
      return false;
    tasks->scrollTo(index);
    QTest::mouseClick(tasks->viewport(), Qt::LeftButton, Qt::NoModifier,
                      taskControlPoint(tasks, index, TaskControl::MyDay));
    return true;
  };
  {
    SaveGateBarrier barrier(*m_gate, m_notebook);
    QVERIFY(clickMark());
    QVERIFY(controller->isBusy());
    controller->setToday(day.addDays(1));
    barrier.release();
    QTRY_VERIFY(!controller->isBusy());
  }
  const auto saved = TodoDocument::parse(QString::fromUtf8(readBytes(absolute(name))));
  QCOMPARE(saved.findItem(key)->m_fields.m_myDay, day);
  QCOMPARE(controller->getViewKind(), TodoViewKind::List);
  QVERIFY(!model->index(model->rowForKey(key)).data(TodoTaskModel::InMyDayRole).toBool());
  controller->setView(TodoViewKind::MyDay);
  QCOMPARE(model->rowForKey(key), -1);
  controller->setToday(day);
  QVERIFY(model->rowForKey(key) >= 0);
  {
    SaveGateBarrier barrier(*m_gate, m_notebook);
    QVERIFY(clickMark());
    QVERIFY(controller->isBusy());
    controller->setToday(day.addDays(1));
    barrier.release();
    QTRY_VERIFY(!controller->isBusy());
  }
  const auto removed = TodoDocument::parse(QString::fromUtf8(readBytes(absolute(name))));
  QVERIFY(!removed.findItem(key)->m_fields.m_myDay.isValid());
  QCOMPARE(controller->getViewKind(), TodoViewKind::MyDay);
  QCOMPARE(model->rowForKey(key), -1);
}

void TestTodoViewWindow::stickerSharedControlRejectsReset_data() {
  QTest::addColumn<int>("controlPart");
  QTest::newRow("completion") << int(TaskControl::Check);
  QTest::newRow("importance") << int(TaskControl::Star);
  QTest::newRow("my-day") << int(TaskControl::MyDay);
}

void TestTodoViewWindow::stickerSharedControlRejectsReset() {
  QFETCH(int, controlPart);
  const auto name = QStringLiteral("stale-controls.todo");
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, name).isEmpty());
  QVERIFY(writeBytes(absolute(name), c_source));
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(name));
  TodoSticker sticker(*m_services);
  sticker.resize(440, 420);
  sticker.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));
  auto *controller = sticker.findChild<TodoStickerController *>();
  auto *tasks = control<TodoTaskView>(&sticker, "todoStickerTasks");
  QVERIFY(controller && tasks && controller->isReady());
  auto *model = controller->getTaskModel();
  const auto index = model->index(model->rowForKey(QStringLiteral("id:alpha")));
  QVERIFY(activate(tasks));
  const auto point = taskControlPoint(tasks, index, static_cast<TaskControl>(controlPart));
  QTest::mousePress(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  controller->setView(TodoViewKind::List, QStringLiteral("id:personal"));
  QTest::mouseRelease(tasks->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QVERIFY(!controller->isBusy());
  QCOMPARE(readBytes(absolute(name)), c_source);
  QVERIFY(!controller->getDocument().findItem(QStringLiteral("id:gamma"))->m_fields.m_checked);
  QVERIFY(!controller->getDocument().findItem(QStringLiteral("id:gamma"))->m_fields.m_important);
  QVERIFY(
      !controller->getDocument().findItem(QStringLiteral("id:gamma"))->m_fields.m_myDay.isValid());
}

void TestTodoViewWindow::pasteReplacesNewlinesWithSpaces_data() {
  QTest::addColumn<bool>("contextMenu");
  QTest::newRow("keyboard") << false;
  QTest::newRow("context-menu") << true;
}

void TestTodoViewWindow::pasteReplacesNewlinesWithSpaces() {
  QFETCH(bool, contextMenu);
  createArea();
  QVERIFY(openNote(QStringLiteral("paste-newlines.todo")).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *controller = window->getController();
  QSignalSpy rejected(controller, &TodoViewWindowController::operationRejected);
  const auto setClipboardText = [](const QString &p_text,
                                   QClipboard::Mode p_mode = QClipboard::Clipboard) {
    for (int i = 0; i < 10; ++i) {
      QApplication::clipboard()->setText(p_text, p_mode);
      if (QApplication::clipboard()->text(p_mode) == p_text) {
        return true;
      }
      QTest::qWait(20);
    }
    return QApplication::clipboard()->text(p_mode) == p_text;
  };

  const auto doPaste = [&](QLineEdit *p_edit, const QString &p_clipboard,
                           bool p_selectAll = false) {
    if (!setClipboardText(p_clipboard))
      return false;
    if (!activate(p_edit))
      return false;
    if (p_selectAll) {
      p_edit->selectAll();
    }
    if (contextMenu) {
      return chooseMenu(p_edit, p_edit->rect().center(), QStringLiteral("Paste"));
    }
    QTest::keySequence(p_edit, QKeySequence(QKeySequence::Paste));
    return true;
  };

  // List title: CRLF, LF, CR, U+2028, U+2029 all become single spaces.
  auto *listTitle = control<QLineEdit>(window, "todoListTitle");
  QVERIFY(listTitle);
  const QString mixedBreaks = QStringLiteral("Work\r\nTeam\nQ1\r2026") +
                              QChar(QChar::LineSeparator) + QStringLiteral("A") +
                              QChar(QChar::ParagraphSeparator) + QStringLiteral("B");
  QVERIFY(doPaste(listTitle, mixedBreaks, true));
  QCOMPARE(listTitle->text(), QStringLiteral("Work Team Q1 2026 A B"));
  QTest::keyClick(listTitle, Qt::Key_Return);
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:work"))->m_title,
           QStringLiteral("Work Team Q1 2026 A B"));

  // Add task input: double newline becomes two spaces.
  auto *addTask = control<QLineEdit>(window, "todoAddTask");
  QVERIFY(addTask);
  {
    DialogAnswers oneTask({QMessageBox::No});
    QVERIFY(doPaste(addTask, QStringLiteral("Line one\n\nLine two")));
    QVERIFY(oneTask.accepted());
  }
  QCOMPARE(addTask->text(), QStringLiteral("Line one  Line two"));
  QTest::keyClick(addTask, Qt::Key_Return);
  const auto *added = controller->getDocument().findItem(controller->getSelectedItemKey());
  QVERIFY(added);
  QCOMPARE(added->m_fields.m_title, QStringLiteral("Line one  Line two"));
  const QString addedKey = added->m_key;

  // Task title in details pane.
  QVERIFY(openTask(window, addedKey));
  auto *taskTitle = control<QLineEdit>(window, "todoTitle");
  QVERIFY(taskTitle);
  QVERIFY(doPaste(taskTitle, QStringLiteral("Task\r\nRenamed\nHere"), true));
  QCOMPARE(taskTitle->text(), QStringLiteral("Task Renamed Here"));
  QCOMPARE(controller->getDocument().findItem(addedKey)->m_fields.m_title,
           QStringLiteral("Task Renamed Here"));

  // Add step and step title in details pane.
  auto *addStep = control<QLineEdit>(window, "todoAddStep");
  QVERIFY(addStep);
  QVERIFY(doPaste(addStep, QStringLiteral("Step\none\r\ntwo")));
  QCOMPARE(addStep->text(), QStringLiteral("Step one two"));
  QTest::keyClick(addStep, Qt::Key_Return);
  QCOMPARE(controller->getDocument().findItem(addedKey)->m_steps.size(), 1);
  QCOMPARE(controller->getDocument().findItem(addedKey)->m_steps.first().m_title,
           QStringLiteral("Step one two"));

  auto *stepTitle = control<QLineEdit>(window, "todoStepTitle_0");
  QVERIFY(stepTitle);
  QVERIFY(doPaste(stepTitle, QStringLiteral("Updated\nStep"), true));
  QCOMPARE(stepTitle->text(), QStringLiteral("Updated Step"));
  QCOMPARE(controller->getDocument().findItem(addedKey)->m_steps.first().m_title,
           QStringLiteral("Updated Step"));

  // Multi-line task note must still preserve newlines on paste.
  auto *note = control<SimpleMarkdownEditor>(window, "todoNote");
  QVERIFY(note);
  QVERIFY(activate(note->getTextEdit()));
  QVERIFY(setClipboardText(QStringLiteral("Note line 1\nNote line 2")));
  if (contextMenu) {
    QVERIFY(chooseMenu(note->getTextEdit()->viewport(),
                       note->getTextEdit()->viewport()->rect().center(), QStringLiteral("Paste")));
  } else {
    QTest::keySequence(note->getTextEdit(), QKeySequence(QKeySequence::Paste));
  }
  QTRY_COMPARE(controller->getDocument().findItem(addedKey)->m_fields.m_note,
               QStringLiteral("Note line 1\nNote line 2"));

  QCOMPARE(rejected.size(), 0);
}

void TestTodoViewWindow::pasteMultipleLinesAddsMultipleTasks_data() {
  QTest::addColumn<bool>("contextMenu");
  QTest::newRow("keyboard") << false;
  QTest::newRow("context-menu") << true;
}

void TestTodoViewWindow::pasteMultipleLinesAddsMultipleTasks() {
  QFETCH(bool, contextMenu);
  createArea();
  QVERIFY(openNote(QStringLiteral("paste-multi-tasks.todo")).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *controller = window->getController();
  auto *addTask = control<QLineEdit>(window, "todoAddTask");
  auto *destination = control<QToolButton>(window, "todoSelectList");
  auto *due = control<QToolButton>(window, "todoAddDueDate");
  QVERIFY(addTask && destination && due);
  QSignalSpy rejected(controller, &TodoViewWindowController::operationRejected);

  const auto setClipboardText = [](const QString &p_text,
                                   QClipboard::Mode p_mode = QClipboard::Clipboard) {
    for (int i = 0; i < 10; ++i) {
      QApplication::clipboard()->setText(p_text, p_mode);
      if (QApplication::clipboard()->text(p_mode) == p_text) {
        return true;
      }
      QTest::qWait(20);
    }
    return QApplication::clipboard()->text(p_mode) == p_text;
  };
  const auto doPaste = [&](const QString &p_clipboard) {
    if (!setClipboardText(p_clipboard))
      return false;
    if (!addTask->hasFocus() && !activate(addTask))
      return false;
    if (contextMenu) {
      return chooseMenu(addTask, addTask->rect().center(), QStringLiteral("Paste"));
    }
    QTest::keySequence(addTask, QKeySequence(QKeySequence::Paste));
    return true;
  };

  const QDate today = QDate::currentDate();
  const QDate tomorrow = today.addDays(1);
  const QString tomorrowShort = QLocale().toString(tomorrow, QLocale::ShortFormat);
  const int initialPersonalCount =
      controller->getDocument().findList(QStringLiteral("id:personal"))->m_items.size();

  // Select destination Personal + due date Tomorrow + partial draft selection, then Cancel.
  QVERIFY(chooseQuickAddList(window, QStringLiteral("id:personal")));
  QVERIFY(chooseButtonMenu(due, "todoAddDueTomorrowAction"));
  QVERIFY(destination->toolTip().contains(QStringLiteral("Personal")));
  QVERIFY(due->toolTip().contains(tomorrowShort));
  QVERIFY(activate(addTask));
  addTask->setText(QStringLiteral("Draft text"));
  addTask->setSelection(6, 4);
  QCOMPARE(addTask->selectedText(), QStringLiteral("text"));
  {
    DialogAnswers cancel({QMessageBox::Cancel}, [](QMessageBox *p_box) {
      QCOMPARE(p_box->defaultButton(), p_box->button(QMessageBox::Yes));
      QVERIFY(p_box->button(QMessageBox::Yes)->text().contains(QStringLiteral("2")));
      QCOMPARE(p_box->button(QMessageBox::No)->text(), QStringLiteral("One Task"));
    });
    QVERIFY(doPaste(QStringLiteral("Alpha\nBeta")));
    QVERIFY(cancel.accepted());
  }
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:personal"))->m_items.size(),
           initialPersonalCount);
  QCOMPARE(addTask->text(), QStringLiteral("Draft text"));
  QCOMPARE(addTask->selectedText(), QStringLiteral("text"));
  QCOMPARE(addTask->cursorPosition(), 10);
  QVERIFY(destination->toolTip().contains(QStringLiteral("Personal")));
  QVERIFY(due->toolTip().contains(tomorrowShort));

  // Confirm multiple tasks: creates 3 trimmed non-empty tasks in Personal with Tomorrow due date,
  // preserves pre-existing draft, resets destination/due date, and undoes in one step.
  {
    DialogAnswers addMany({QMessageBox::Yes}, [](QMessageBox *p_box) {
      QVERIFY(p_box->button(QMessageBox::Yes)->text().contains(QStringLiteral("3")));
    });
    QVERIFY(doPaste(QStringLiteral("  First task  \r\n\r\nSecond task\n   \nThird task\n")));
    QVERIFY(addMany.accepted());
  }
  const auto *personal = controller->getDocument().findList(QStringLiteral("id:personal"));
  QVERIFY(personal);
  QCOMPARE(personal->m_items.size(), initialPersonalCount + 3);
  QCOMPARE(personal->m_items.at(initialPersonalCount).m_fields.m_title,
           QStringLiteral("First task"));
  QCOMPARE(personal->m_items.at(initialPersonalCount).m_fields.m_due, tomorrow);
  QCOMPARE(personal->m_items.at(initialPersonalCount + 1).m_fields.m_title,
           QStringLiteral("Second task"));
  QCOMPARE(personal->m_items.at(initialPersonalCount + 1).m_fields.m_due, tomorrow);
  QCOMPARE(personal->m_items.at(initialPersonalCount + 2).m_fields.m_title,
           QStringLiteral("Third task"));
  QCOMPARE(personal->m_items.at(initialPersonalCount + 2).m_fields.m_due, tomorrow);
  QCOMPARE(addTask->text(), QStringLiteral("Draft text"));
  QVERIFY(destination->toolTip().contains(QStringLiteral("Work")));
  QVERIFY(!due->toolTip().contains(tomorrowShort));

  // Single Undo removes all 3 tasks atomically.
  QTest::keySequence(addTask, QKeySequence(QKeySequence::Undo));
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:personal"))->m_items.size(),
           initialPersonalCount);

  // Choosing One Task replaces newlines with spaces and replaces any active selection without
  // creating tasks (also exercising backward selection restoration across the modal prompt).
  QVERIFY(activate(addTask));
  addTask->setText(QStringLiteral("Prefix old suffix"));
  addTask->setSelection(10, -3);
  QCOMPARE(addTask->selectedText(), QStringLiteral("old"));
  QCOMPARE(addTask->cursorPosition(), 7);
  {
    DialogAnswers oneTask({QMessageBox::No});
    QVERIFY(doPaste(QStringLiteral("Part A\r\nPart B")));
    QVERIFY(oneTask.accepted());
  }
  QCOMPARE(addTask->text(), QStringLiteral("Prefix Part A Part B suffix"));
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:personal"))->m_items.size(),
           initialPersonalCount);

  // Single non-empty line with trailing newline does not prompt.
  addTask->clear();
  {
    bool prompted = false;
    DialogAnswers unexpected({QMessageBox::Cancel}, [&](QMessageBox *) { prompted = true; });
    QVERIFY(doPaste(QStringLiteral("Solo line\n")));
    QVERIFY(!prompted);
  }
  QCOMPARE(addTask->text(), QStringLiteral("Solo line "));

  // View transition while the modal prompt is open aborts safely without adding tasks.
  const int workCountBeforeStale =
      controller->getDocument().findList(QStringLiteral("id:work"))->m_items.size();
  {
    DialogAnswers stale({QMessageBox::Yes}, [&](QMessageBox *) {
      controller->setView(TodoViewKind::List, QStringLiteral("id:personal"));
    });
    QVERIFY(doPaste(QStringLiteral("Stale 1\nStale 2")));
    QVERIFY(stale.accepted());
  }
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:work"))->m_items.size(),
           workCountBeforeStale);
  QCOMPARE(controller->getDocument().findList(QStringLiteral("id:personal"))->m_items.size(),
           initialPersonalCount);

  // Smart view defaults: MyDay, Important, Planned.
  auto findItemByTitle = [&](const QString &p_title) -> const TodoItem * {
    for (const auto &l : controller->getDocument().m_lists) {
      for (const auto &it : l.m_items) {
        if (it.m_fields.m_title == p_title) {
          return &it;
        }
      }
    }
    return nullptr;
  };

  QVERIFY(selectView(window, TodoViewKind::MyDay));
  {
    DialogAnswers addMany({QMessageBox::Yes});
    QVERIFY(doPaste(QStringLiteral("Day 1\nDay 2")));
    QVERIFY(addMany.accepted());
  }
  QVERIFY(findItemByTitle(QStringLiteral("Day 1")));
  QCOMPARE(findItemByTitle(QStringLiteral("Day 1"))->m_fields.m_myDay, today);
  QVERIFY(findItemByTitle(QStringLiteral("Day 2")));
  QCOMPARE(findItemByTitle(QStringLiteral("Day 2"))->m_fields.m_myDay, today);

  QVERIFY(selectView(window, TodoViewKind::Important));
  {
    DialogAnswers addMany({QMessageBox::Yes});
    QVERIFY(doPaste(QStringLiteral("Imp 1\nImp 2")));
    QVERIFY(addMany.accepted());
  }
  QVERIFY(findItemByTitle(QStringLiteral("Imp 1")));
  QVERIFY(findItemByTitle(QStringLiteral("Imp 1"))->m_fields.m_important);
  QVERIFY(findItemByTitle(QStringLiteral("Imp 2")));
  QVERIFY(findItemByTitle(QStringLiteral("Imp 2"))->m_fields.m_important);

  QVERIFY(selectView(window, TodoViewKind::Planned));
  {
    DialogAnswers addMany({QMessageBox::Yes});
    QVERIFY(doPaste(QStringLiteral("Plan 1\nPlan 2")));
    QVERIFY(addMany.accepted());
  }
  QVERIFY(findItemByTitle(QStringLiteral("Plan 1")));
  QCOMPARE(findItemByTitle(QStringLiteral("Plan 1"))->m_fields.m_due, today);
  QVERIFY(findItemByTitle(QStringLiteral("Plan 2")));
  QCOMPARE(findItemByTitle(QStringLiteral("Plan 2"))->m_fields.m_due, today);

  // Selection clipboard middle-click Cancel preserves draft cursor and selection.
  if (!contextMenu && QApplication::clipboard()->supportsSelection()) {
    QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
    addTask->setText(QStringLiteral("Keep me"));
    addTask->setSelection(5, 2);
    QVERIFY(setClipboardText(QStringLiteral("Sel 1\nSel 2"), QClipboard::Selection));
    QVERIFY(activate(addTask));
    DialogAnswers cancel({QMessageBox::Cancel});
    QTest::mouseClick(addTask, Qt::MiddleButton, Qt::NoModifier, QPoint(4, addTask->height() / 2));
    QVERIFY(cancel.accepted());
    QCOMPARE(addTask->text(), QStringLiteral("Keep me"));
    QCOMPARE(addTask->selectedText(), QStringLiteral("me"));
    QCOMPARE(addTask->cursorPosition(), 7);
  }

  QCOMPARE(rejected.size(), 0);
}

void TestTodoViewWindow::taskAddWidgetStandaloneReuse() {
  TodoTaskAddWidget widget(*m_services);
  widget.resize(480, 48);
  widget.show();
  QVERIFY(QTest::qWaitForWindowExposed(&widget));

  QString currentList = QStringLiteral("inbox");
  widget.setSelectedListName(QStringLiteral("Inbox"));
  widget.setListOptionsProvider([&]() -> QVector<TodoTaskAddWidget::ListOption> {
    return {
        {QStringLiteral("Inbox"), QStringLiteral("inbox"), currentList == QStringLiteral("inbox")},
        {QStringLiteral("Work"), QStringLiteral("work"), currentList == QStringLiteral("work")},
    };
  });

  QSignalSpy singleSpy(&widget, &TodoTaskAddWidget::taskSubmitted);
  QSignalSpy multiSpy(&widget, &TodoTaskAddWidget::multipleTasksSubmitted);
  QSignalSpy listSpy(&widget, &TodoTaskAddWidget::listSelected);
  QSignalSpy dueSpy(&widget, &TodoTaskAddWidget::dueDateChanged);

  // List selection menu works standalone.
  QVERIFY(activate(widget.selectListButton()));
  QTest::mouseClick(widget.selectListButton(), Qt::LeftButton);
  QTRY_VERIFY(qobject_cast<QMenu *>(QApplication::activePopupWidget()));
  auto *listMenu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
  QCOMPARE(listMenu->objectName(), QStringLiteral("todoSelectListMenu"));
  QAction *workAction = nullptr;
  for (auto *act : listMenu->actions()) {
    if (act->data().toString() == QStringLiteral("work")) {
      workAction = act;
      break;
    }
  }
  QVERIFY(workAction);
  QTest::mouseClick(listMenu, Qt::LeftButton, Qt::NoModifier,
                    listMenu->actionGeometry(workAction).center());
  QCOMPARE(listSpy.size(), 1);
  QCOMPARE(listSpy.first().first().toString(), QStringLiteral("work"));
  currentList = QStringLiteral("work");
  widget.setSelectedListName(QStringLiteral("Work"));
  QVERIFY(widget.selectListButton()->toolTip().contains(QStringLiteral("Work")));

  // Due date menu works standalone.
  const QDate today(2026, 6, 10);
  widget.setToday(today);
  QVERIFY(chooseButtonMenu(widget.dueDateButton(), "todoAddDueTomorrowAction"));
  QCOMPARE(dueSpy.size(), 1);
  QCOMPARE(dueSpy.first().first().toDate(), today.addDays(1));
  QCOMPARE(widget.dueDate(), today.addDays(1));

  // Single-task submit via Enter.
  QVERIFY(activate(widget.input()));
  widget.input()->setText(QStringLiteral("  Buy milk  "));
  QTest::keyClick(widget.input(), Qt::Key_Return);
  QCOMPARE(singleSpy.size(), 1);
  QCOMPARE(singleSpy.first().first().toString(), QStringLiteral("Buy milk"));

  const auto setClipboardText = [](const QString &p_text) {
    for (int i = 0; i < 10; ++i) {
      QApplication::clipboard()->setText(p_text, QClipboard::Clipboard);
      if (QApplication::clipboard()->text(QClipboard::Clipboard) == p_text) {
        return true;
      }
      QTest::qWait(20);
    }
    return QApplication::clipboard()->text(QClipboard::Clipboard) == p_text;
  };

  // Standalone keyboard multi-line paste: Yes emits multipleTasksSubmitted.
  widget.clearInput();
  QVERIFY(setClipboardText(QStringLiteral("Task 1\n\nTask 2")));
  {
    DialogAnswers addMany({QMessageBox::Yes});
    QTest::keySequence(widget.input(), QKeySequence(QKeySequence::Paste));
    QVERIFY(addMany.accepted());
  }
  QCOMPARE(multiSpy.size(), 1);
  QCOMPARE(multiSpy.first().first().toStringList(),
           (QStringList{QStringLiteral("Task 1"), QStringLiteral("Task 2")}));
  QVERIFY(widget.text().isEmpty());

  // Standalone context-menu multi-line paste: No replaces newlines with spaces in input.
  QVERIFY(setClipboardText(QStringLiteral("Part 1\r\nPart 2")));
  {
    DialogAnswers oneTask({QMessageBox::No});
    QVERIFY(chooseMenu(widget.input(), widget.input()->rect().center(), QStringLiteral("Paste")));
    QVERIFY(oneTask.accepted());
  }
  QCOMPARE(multiSpy.size(), 1);
  QCOMPARE(widget.text(), QStringLiteral("Part 1 Part 2"));
}

void TestTodoViewWindow::addTodoTasksControllerBackendAndSubmit() {
  const QString defaultNb = m_notebooks->buildAbsolutePath(m_notebook, {});
  QVERIFY(m_config->getSessionConfig().getTodoStickerFilePath().isEmpty());

  // Default backend resolution creates and persists My TODOs.todo.
  AddTodoTasksController controller(*m_services);
  controller.setDefaultNotebookPathForTest(defaultNb);
  QString error;
  QVERIFY2(controller.loadBackend(&error), qPrintable(error));
  QVERIFY(!controller.getFilePath().isEmpty());
  QCOMPARE(m_config->getSessionConfig().getTodoStickerFilePath(), controller.getFilePath());
  QVERIFY(!controller.getListDestinations().isEmpty());
  QCOMPARE(controller.getListDestinations().first().m_key, QString());

  // Switch to a configured .todo file with custom groups and root lists.
  const QString customPath = absolute(QStringLiteral("add-todo-target.todo"));
  {
    QFile file(customPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(c_source);
  }
  m_config->getSessionConfig().setTodoStickerFilePath(customPath);

  QVERIFY2(controller.loadBackend(&error), qPrintable(error));
  QCOMPARE(QFileInfo(controller.getFilePath()).canonicalFilePath(),
           QFileInfo(customPath).canonicalFilePath());
  const auto dests = controller.getListDestinations();
  QVERIFY(dests.size() >= 3);
  QCOMPARE(dests.first().m_key, QString());

  controller.setSelectedListKey(QStringLiteral("id:personal"));
  const QDate due(2026, 7, 4);
  controller.setDueDate(due);

  QSignalSpy finished(&controller, &AddTodoTasksController::submitFinished);
  QVERIFY2(controller.submitTasks({QStringLiteral("Batch A"), QStringLiteral("Batch B")}, &error),
           qPrintable(error));
  QTRY_COMPARE(finished.size(), 1);
  QVERIFY(finished.first().at(0).toBool());
  QVERIFY(finished.first().at(1).toBool());

  // Verify tasks persisted to the configured .todo file.
  QFile readBack(customPath);
  QVERIFY(readBack.open(QIODevice::ReadOnly));
  const auto updated = TodoDocument::parse(QString::fromUtf8(readBack.readAll()));
  QVERIFY(updated.isValid());
  const auto *personal = updated.findList(QStringLiteral("id:personal"));
  QVERIFY(personal);
  QVERIFY(personal->m_items.size() >= 2);
  QCOMPARE(personal->m_items.at(personal->m_items.size() - 2).m_fields.m_title,
           QStringLiteral("Batch A"));
  QCOMPARE(personal->m_items.at(personal->m_items.size() - 2).m_fields.m_due, due);
  QCOMPARE(personal->m_items.at(personal->m_items.size() - 1).m_fields.m_title,
           QStringLiteral("Batch B"));
  QCOMPARE(personal->m_items.at(personal->m_items.size() - 1).m_fields.m_due, due);

  // Source note link formatting: relative (with/without leading dot), entity/special chars,
  // and cross-notebook file:// URL.
  {
    auto &mdCfg = m_config->getEditorConfig().getMarkdownEditorConfig();
    const QJsonObject origJson = mdCfg.toJson();
    auto setPrependDot = [&](bool p_val) {
      QJsonObject obj = mdCfg.toJson();
      obj[QStringLiteral("prependDotInRelativeLink")] = p_val;
      mdCfg.fromJson(obj);
    };
    const QString specialPath = absolute(QStringLiteral("A&amp;(1) [x].md"));
    controller.setSourceFile(specialPath, m_notebook);

    setPrependDot(false);
    QCOMPARE(controller.buildSourceNote(),
             QStringLiteral("Source: [A\\&amp;(1) \\[x\\].md](A%26amp%3B%281%29%20%5Bx%5D.md)"));

    setPrependDot(true);
    QCOMPARE(controller.buildSourceNote(),
             QStringLiteral("Source: [A\\&amp;(1) \\[x\\].md](./A%26amp%3B%281%29%20%5Bx%5D.md)"));

    mdCfg.fromJson(origJson);
    controller.setSourceFile(specialPath, QStringLiteral("other-notebook-id"));
    const QString crossNote = controller.buildSourceNote();
    const QString crossPrefix = QStringLiteral("Source: [A\\&amp;(1) \\[x\\].md](");
    QVERIFY(crossNote.startsWith(crossPrefix + QStringLiteral("file://")));
    QVERIFY(crossNote.endsWith(QStringLiteral("/A%26amp;%281%29%20%5Bx%5D.md)")));
    QVERIFY(!crossNote.contains(QStringLiteral("A&amp;")));
    const QString crossUrlStr =
        crossNote.mid(crossPrefix.size(), crossNote.size() - crossPrefix.size() - 1);
    QCOMPARE(QDir::cleanPath(QUrl(crossUrlStr, QUrl::StrictMode).toLocalFile()),
             QDir::cleanPath(specialPath));
  }
  // Stale snapshot: submitting again against the old loaded snapshot fails without installing.
  finished.clear();
  QVERIFY(controller.submitTasks({QStringLiteral("Stale task")}, &error));
  QTRY_COMPARE(finished.size(), 1);
  QVERIFY(!finished.first().at(0).toBool());
  QVERIFY(!finished.first().at(1).toBool());
  QVERIFY(!finished.first().at(2).toString().isEmpty());

  // Resolving another notebook file must not evict the configured file's ownership.
  const QString otherPath = absolute(QStringLiteral("other-candidate.todo"));
  {
    QFile file(otherPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(c_source);
  }
  NodeIdentifier otherNode;
  QString otherCanonical;
  QVERIFY(
      TodoBackingFile::resolveFile(*m_services, otherPath, &otherNode, &otherCanonical, &error));

  // Closed notebook reload is rejected repeatedly and across fresh controllers.
  QVERIFY(m_notebooks->closeNotebook(m_notebook));
  error.clear();
  QVERIFY(!controller.loadBackend(&error));
  QVERIFY(error.contains(QStringLiteral("closed"), Qt::CaseInsensitive));
  error.clear();
  QVERIFY(!controller.loadBackend(&error));
  QVERIFY(error.contains(QStringLiteral("closed"), Qt::CaseInsensitive));
  AddTodoTasksController freshController(*m_services);
  error.clear();
  QVERIFY(!freshController.loadBackend(&error));
  QVERIFY(error.contains(QStringLiteral("closed"), Qt::CaseInsensitive));
}

void TestTodoViewWindow::addTodoTasksDialogFromSelection() {
  const QString targetPath = absolute(QStringLiteral("dialog-target.todo"));
  {
    QFile file(targetPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(c_source);
  }
  m_config->getSessionConfig().setTodoStickerFilePath(targetPath);

  auto readRaw = [&]() {
    QFile file(targetPath);
    const bool opened = file.open(QIODevice::ReadOnly);
    return opened ? file.readAll() : QByteArray{};
  };
  auto readDoc = [&]() { return TodoDocument::parse(QString::fromUtf8(readRaw())); };
  const QByteArray initialRaw = readRaw();
  const int initialPersonal = readDoc().findList(QStringLiteral("id:personal"))->m_items.size();

  // Multi-line Cancel aborts before opening the dialog.
  {
    DialogAnswers cancel({QMessageBox::Cancel});
    QVERIFY(!AddTodoTasksDialog::runFromSelection(*m_services, QStringLiteral("Line 1\nLine 2"),
                                                  nullptr));
    QVERIFY(cancel.accepted());
  }
  QCOMPARE(readRaw(), initialRaw);
  // Multi-line Yes -> choose Personal + Tomorrow, then Cancel dialog: 0 tasks created.
  {
    DialogAnswers yes({QMessageBox::Yes});
    QTimer driver;
    driver.setInterval(15);
    bool handled = false;
    connect(&driver, &QTimer::timeout, &driver, [&]() {
      if (handled)
        return;
      for (auto *w : QApplication::topLevelWidgets()) {
        auto *dlg = qobject_cast<AddTodoTasksDialog *>(w);
        if (dlg && dlg->isVisible()) {
          handled = true;
          driver.stop();
          auto *list = dlg->findChild<QListWidget *>(QStringLiteral("addTodoTasksList"));
          QVERIFY(list && list->count() == 2);
          dlg->reject();
          return;
        }
      }
    });
    driver.start();
    QVERIFY(
        !AddTodoTasksDialog::runFromSelection(*m_services, QStringLiteral("One\n\nTwo"), nullptr));
    QVERIFY(yes.accepted());
    QVERIFY(handled);
  }
  QCOMPARE(readRaw(), initialRaw);
  // Multi-line Yes -> pick Personal + Tomorrow and click OK: creates 2 tasks.
  {
    DialogAnswers yes({QMessageBox::Yes});
    QTimer driver;
    driver.setInterval(15);
    bool handled = false;
    connect(&driver, &QTimer::timeout, &driver, [&]() {
      if (handled)
        return;
      for (auto *w : QApplication::topLevelWidgets()) {
        auto *dlg = qobject_cast<AddTodoTasksDialog *>(w);
        if (dlg && dlg->isVisible()) {
          handled = true;
          driver.stop();
          auto *listBtn = dlg->findChild<QToolButton *>(QStringLiteral("addTodoSelectList"));
          auto *dueBtn = dlg->findChild<QToolButton *>(QStringLiteral("addTodoDueDate"));
          auto *okBtn = dlg->findChild<QPushButton *>(QStringLiteral("addTodoAccept"));
          QVERIFY(listBtn && dueBtn && okBtn);
          listBtn->click();
          QTRY_VERIFY(qobject_cast<QMenu *>(QApplication::activePopupWidget()));
          auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
          for (auto *act : menu->actions()) {
            if (act->data().toString() == QStringLiteral("id:personal")) {
              act->trigger();
              break;
            }
          }
          menu->close();
          QVERIFY(chooseButtonMenu(dueBtn, "todoAddDueTomorrowAction"));
          okBtn->click();
          return;
        }
      }
    });
    driver.start();
    QVERIFY(AddTodoTasksDialog::runFromSelection(*m_services, QStringLiteral("Alpha\r\n\r\nBeta"),
                                                 nullptr));
    QVERIFY(yes.accepted());
    QVERIFY(handled);
  }
  {
    const auto doc = readDoc();
    const auto *personal = doc.findList(QStringLiteral("id:personal"));
    QVERIFY(personal);
    QCOMPARE(personal->m_items.size(), initialPersonal + 2);
    QCOMPARE(personal->m_items.at(initialPersonal).m_fields.m_title, QStringLiteral("Alpha"));
    QCOMPARE(personal->m_items.at(initialPersonal).m_fields.m_due, QDate::currentDate().addDays(1));
    QCOMPARE(personal->m_items.at(initialPersonal + 1).m_fields.m_title, QStringLiteral("Beta"));
  }

  // Multi-line No ("One Task") -> 1 space-joined task in dialog; OK creates 1 task.
  {
    DialogAnswers one({QMessageBox::No});
    QTimer driver;
    driver.setInterval(15);
    bool handled = false;
    connect(&driver, &QTimer::timeout, &driver, [&]() {
      if (handled)
        return;
      for (auto *w : QApplication::topLevelWidgets()) {
        auto *dlg = qobject_cast<AddTodoTasksDialog *>(w);
        if (dlg && dlg->isVisible()) {
          handled = true;
          driver.stop();
          auto *list = dlg->findChild<QListWidget *>(QStringLiteral("addTodoTasksList"));
          auto *okBtn = dlg->findChild<QPushButton *>(QStringLiteral("addTodoAccept"));
          QVERIFY(list && okBtn);
          QCOMPARE(list->count(), 1);
          QCOMPARE(list->item(0)->text(), QStringLiteral("Part A Part B"));
          okBtn->click();
          return;
        }
      }
    });
    driver.start();
    QVERIFY(AddTodoTasksDialog::runFromSelection(*m_services, QStringLiteral("Part A\nPart B"),
                                                 nullptr));
    QVERIFY(one.accepted());
    QVERIFY(handled);
  }
  QVERIFY(QString::fromUtf8(readRaw()).contains(QStringLiteral("Part A Part B")));

  // Cancelled before-save hook keeps dialog open (not installed) and allows retry.
  {
    bool blockSave = true;
    const int hookId = m_hooks->addAction<BufferEvent>(
        HookNames::FileBeforeSave, [&](HookContext &p_ctx, const BufferEvent &) {
          if (blockSave) {
            p_ctx.cancel();
          }
        });
    const auto removeHook = qScopeGuard([&]() { m_hooks->removeAction(hookId); });
    AddTodoTasksController controller(*m_services);
    QString err;
    QVERIFY2(controller.loadBackend(&err), qPrintable(err));
    AddTodoTasksDialog dlg(*m_services, &controller, {QStringLiteral("Retryable task")});
    auto *okBtn = dlg.findChild<QPushButton *>(QStringLiteral("addTodoAccept"));
    auto *errLbl = dlg.findChild<QLabel *>(QStringLiteral("addTodoErrorLabel"));
    QVERIFY(okBtn && errLbl);
    int step = 0;
    QTimer driver;
    driver.setInterval(20);
    connect(&driver, &QTimer::timeout, &driver, [&]() {
      if (!dlg.isVisible())
        return;
      if (step == 0) {
        step = 1;
        okBtn->click();
      } else if (step == 1 && errLbl->isVisible() && okBtn->isEnabled()) {
        step = 2;
        blockSave = false;
        okBtn->click();
        driver.stop();
      }
    });
    driver.start();
    QCOMPARE(dlg.exec(), QDialog::Accepted);
    QCOMPARE(step, 2);
    QVERIFY(QString::fromUtf8(readRaw()).contains(QStringLiteral("Retryable task")));
  }

  // Protected-note selection displays plaintext warning and rejects on protectedLockingChanged.
  {
    AddTodoTasksController controller(*m_services);
    QString err;
    QVERIFY2(controller.loadBackend(&err), qPrintable(err));
    AddTodoTasksDialog dlg(*m_services, &controller, {QStringLiteral("Secret task")}, true);
    auto *warn = dlg.findChild<QLabel *>(QStringLiteral("addTodoProtectedWarning"));
    QVERIFY(warn);
    QVERIFY(warn->text().contains(QStringLiteral("plain text"), Qt::CaseInsensitive));
    QTimer::singleShot(30, this, [&]() {
      QMetaObject::invokeMethod(m_buffers->asQObject(), "protectedLockingChanged",
                                Q_ARG(bool, true));
    });
    QCOMPARE(dlg.exec(), QDialog::Rejected);
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("addTodoTasksList"));
    QCOMPARE(list->count(), 0);
  }
}

void TestTodoViewWindow::addAsTodoContextMenuAction() {
  const QString targetPath = absolute(QStringLiteral("ctx-target.todo"));
  {
    QFile file(targetPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(c_source);
  }
  m_config->getSessionConfig().setTodoStickerFilePath(targetPath);

  createArea();
  const Buffer2 textBuf =
      openNote(QStringLiteral("notes.txt"), QByteArray("First line\nSecond line\n"));
  QVERIFY(textBuf.isValid());
  auto *textWin = qobject_cast<TextViewWindow2 *>(m_area->getCurrentViewWindow());
  QVERIFY(textWin);
  auto *textEdit = textWin->findChild<vte::VTextEdit *>();
  QVERIFY(textEdit);

  // Without selection, Add as TODO is absent.
  {
    bool hasAddTodo = false;
    QTimer driver;
    driver.setInterval(15);
    connect(&driver, &QTimer::timeout, &driver, [&]() {
      auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
      if (!menu)
        return;
      driver.stop();
      for (auto *act : menu->actions()) {
        if (act->objectName() == QLatin1String("addAsTodo")) {
          hasAddTodo = true;
        }
      }
      menu->close();
    });
    driver.start();
    const QPoint pt = textEdit->viewport()->rect().center();
    QContextMenuEvent ev(QContextMenuEvent::Mouse, pt, textEdit->viewport()->mapToGlobal(pt));
    QApplication::sendEvent(textEdit->viewport(), &ev);
    QVERIFY(!hasAddTodo);
  }

  // Select "First line": Add as TODO appears directly after Promote as Attachment.
  QTextCursor cursor = textEdit->textCursor();
  cursor.setPosition(0);
  cursor.setPosition(10, QTextCursor::KeepAnchor);
  textEdit->setTextCursor(cursor);
  QCOMPARE(textEdit->selectedText(), QStringLiteral("First line"));

  bool directlyAfterPromote = false;
  bool dialogConfirmed = false;
  QTimer menuDriver;
  menuDriver.setInterval(15);
  connect(&menuDriver, &QTimer::timeout, &menuDriver, [&]() {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu)
      return;
    menuDriver.stop();
    const auto actions = menu->actions();
    int promoteIdx = -1;
    int addTodoIdx = -1;
    QAction *addTodoAct = nullptr;
    for (int i = 0; i < actions.size(); ++i) {
      if (actions.at(i)->objectName() == QLatin1String("promoteAsAttachment")) {
        promoteIdx = i;
      } else if (actions.at(i)->objectName() == QLatin1String("addAsTodo")) {
        addTodoIdx = i;
        addTodoAct = actions.at(i);
      }
    }
    directlyAfterPromote = promoteIdx >= 0 && addTodoIdx == promoteIdx + 1;
    if (addTodoAct) {
      addTodoAct->trigger();
    }
    menu->close();
  });
  menuDriver.start();

  QTimer dlgDriver;
  dlgDriver.setInterval(15);
  connect(&dlgDriver, &QTimer::timeout, &dlgDriver, [&]() {
    for (auto *w : QApplication::topLevelWidgets()) {
      auto *dlg = qobject_cast<AddTodoTasksDialog *>(w);
      if (dlg && dlg->isVisible()) {
        dlgDriver.stop();
        dialogConfirmed = true;
        auto *okBtn = dlg->findChild<QPushButton *>(QStringLiteral("addTodoAccept"));
        QVERIFY(okBtn);
        okBtn->click();
        return;
      }
    }
  });
  dlgDriver.start();

  const QPoint pt = textEdit->viewport()->rect().center();
  QContextMenuEvent ev(QContextMenuEvent::Mouse, pt, textEdit->viewport()->mapToGlobal(pt));
  QApplication::sendEvent(textEdit->viewport(), &ev);
  QTRY_VERIFY(dialogConfirmed);
  QVERIFY(directlyAfterPromote);

  // Verify task was created AND editor selection was NOT deleted or modified.
  QTRY_VERIFY([&]() {
    QFile file(targetPath);
    if (!file.open(QIODevice::ReadOnly))
      return false;
    return QString::fromUtf8(file.readAll()).contains(QStringLiteral("First line"));
  }());
  QCOMPARE(textEdit->selectedText(), QStringLiteral("First line"));
  QCOMPARE(textEdit->toPlainText(), QStringLiteral("First line\nSecond line\n"));
  {
    QFile file(targetPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto parsed = TodoDocument::parse(QString::fromUtf8(file.readAll()));
    QVERIFY(parsed.isValid());
    const TodoItem *created = nullptr;
    for (const auto &l : parsed.m_lists) {
      for (const auto &it : l.m_items) {
        if (it.m_fields.m_title == QStringLiteral("First line")) {
          created = &it;
        }
      }
    }
    QVERIFY(created);
    QVERIFY(created->m_fields.m_note == QStringLiteral("Source: [notes.txt](notes.txt)") ||
            created->m_fields.m_note == QStringLiteral("Source: [notes.txt](./notes.txt)"));
  }

  // Read-only TextViewWindow2 still exposes Add as TODO when selection is non-empty,
  // while Promote as Attachment is absent.
  auto *vteEditor = textWin->findChild<vte::VTextEditor *>();
  QVERIFY(vteEditor);
  vteEditor->setReadOnly(true);
  {
    bool hasPromote = false;
    bool hasAddTodo = false;
    QTimer driver;
    driver.setInterval(15);
    connect(&driver, &QTimer::timeout, &driver, [&]() {
      auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
      if (!menu)
        return;
      driver.stop();
      for (auto *act : menu->actions()) {
        if (act->objectName() == QLatin1String("promoteAsAttachment")) {
          hasPromote = true;
        } else if (act->objectName() == QLatin1String("addAsTodo")) {
          hasAddTodo = true;
        }
      }
      menu->close();
    });
    driver.start();
    const QPoint pt2 = textEdit->viewport()->rect().center();
    QContextMenuEvent ev2(QContextMenuEvent::Mouse, pt2, textEdit->viewport()->mapToGlobal(pt2));
    QApplication::sendEvent(textEdit->viewport(), &ev2);
    QVERIFY(!hasPromote);
    QVERIFY(hasAddTodo);
  }
}

void TestTodoViewWindow::pasteNewlineUndoAndSelectionBoundaries() {
  createArea();
  QVERIFY(openNote(QStringLiteral("paste-undo.todo")).isValid());
  auto *window = current();
  QVERIFY(window && selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  auto *listTitle = control<QLineEdit>(window, "todoListTitle");
  QVERIFY(listTitle);
  QVERIFY(activate(listTitle));
  const auto committed = window->getLatestContent();

  // Type -> paste multiline in middle -> type -> local Undo/Redo boundaries.
  listTitle->end(false);
  QTest::keyClicks(listTitle, " alpha");
  QCOMPARE(listTitle->text(), QStringLiteral("Work alpha"));
  listTitle->setCursorPosition(4); // right after "Work"
  QApplication::clipboard()->setText(QStringLiteral("\r\nmid\n"));
  QTest::keySequence(listTitle, QKeySequence(QKeySequence::Paste));
  QCOMPARE(listTitle->text(), QStringLiteral("Work mid  alpha"));
  QCOMPARE(listTitle->cursorPosition(), 9);
  QTest::keyClicks(listTitle, "tail");
  QCOMPARE(listTitle->text(), QStringLiteral("Work mid tail alpha"));

  // Undo "tail", then undo paste, then undo " alpha" — all stay in local draft history.
  QTest::keySequence(listTitle, QKeySequence(QKeySequence::Undo));
  QCOMPARE(listTitle->text(), QStringLiteral("Work mid  alpha"));
  QCOMPARE(window->getLatestContent(), committed);
  QTest::keySequence(listTitle, QKeySequence(QKeySequence::Undo));
  QCOMPARE(listTitle->text(), QStringLiteral("Work alpha"));
  QCOMPARE(window->getLatestContent(), committed);
  QTest::keySequence(listTitle, QKeySequence(QKeySequence::Undo));
  QCOMPARE(listTitle->text(), QStringLiteral("Work"));
  QCOMPARE(window->getLatestContent(), committed);
  QTest::keySequence(listTitle, QKeySequence(QKeySequence::Redo));
  QCOMPARE(listTitle->text(), QStringLiteral("Work alpha"));
  QTest::keySequence(listTitle, QKeySequence(QKeySequence::Redo));
  QCOMPARE(listTitle->text(), QStringLiteral("Work mid  alpha"));

  // Selection replacement (including reversed selection) with multiline paste.
  listTitle->setSelection(9, -5); // selects " mid " backwards
  QApplication::clipboard()->setText(QStringLiteral("X\r\nY"));
  QTest::keySequence(listTitle, QKeySequence(QKeySequence::Paste));
  QCOMPARE(listTitle->text(), QStringLiteral("WorkX Y alpha"));
  QTest::keySequence(listTitle, QKeySequence(QKeySequence::Undo));
  QCOMPARE(listTitle->text(), QStringLiteral("Work mid  alpha"));

  // Selection-clipboard middle-click and Ctrl+Shift+Insert paste on platforms that support it.
  if (QApplication::clipboard()->supportsSelection()) {
    QApplication::clipboard()->setText(QStringLiteral("CLIP_TEXT"), QClipboard::Clipboard);
    QApplication::clipboard()->setText(QStringLiteral("sel\nline"), QClipboard::Selection);
    const QPoint clickPos = listTitle->rect().center();
    QTest::mouseClick(listTitle, Qt::MiddleButton, Qt::NoModifier, clickPos);
    QVERIFY(!listTitle->text().contains(QLatin1Char('\n')));
    QVERIFY(listTitle->text().contains(QStringLiteral("sel line")));
    QVERIFY(!listTitle->text().contains(QStringLiteral("CLIP_TEXT")));

    listTitle->selectAll();
    QApplication::clipboard()->setText(QStringLiteral("plain-selection"), QClipboard::Selection);
    QTest::keyClick(listTitle, Qt::Key_Insert, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(listTitle->text(), QStringLiteral("plain-selection"));

    listTitle->selectAll();
    QApplication::clipboard()->setText(QStringLiteral("multi\nsel"), QClipboard::Selection);
    QTest::keyClick(listTitle, Qt::Key_Insert, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(listTitle->text(), QStringLiteral("multi sel"));
  }
}

void TestTodoViewWindow::pasteNewlinesInDialogsAndSticker() {
  createArea();
  QVERIFY(openNote(QStringLiteral("paste-dialogs.todo")).isValid());
  auto *window = current();
  QVERIFY(window);
  auto *controller = window->getController();
  QSignalSpy rejected(controller, &TodoViewWindowController::operationRejected);

  // New List dialog: keyboard paste + local undo + context-menu paste.
  auto *newListButton = control<QPushButton>(window, "todoNewList");
  QVERIFY(newListButton);
  QVERIFY(answerDialog(
      "todoNewListDialog",
      [&](QDialog *p_dialog) {
        auto *name = control<QLineEdit>(p_dialog, "todoNewListName");
        auto *accept = control<QPushButton>(p_dialog, "todoNewListAccept");
        if (!name || !accept)
          return false;
        name->setFocus();
        QApplication::clipboard()->setText(QStringLiteral("New\r\nList"));
        QTest::keySequence(name, QKeySequence(QKeySequence::Paste));
        if (name->text() != QStringLiteral("New List"))
          return false;
        if (!name->isUndoAvailable())
          return false;
        name->undo();
        if (!name->text().isEmpty())
          return false;
        QApplication::clipboard()->setText(QStringLiteral("Menu\nList"));
        if (!chooseMenu(name, name->rect().center(), QStringLiteral("Paste")))
          return false;
        if (name->text() != QStringLiteral("Menu List"))
          return false;
        accept->click();
        return true;
      },
      [&] { newListButton->click(); }));
  bool foundList = false;
  for (const auto &list : controller->getDocument().m_lists) {
    if (list.m_title == QStringLiteral("Menu List")) {
      foundList = true;
      break;
    }
  }
  QVERIFY(foundList);

  // New Group dialog: keyboard paste.
  auto *newGroupButton = control<QPushButton>(window, "todoNewGroup");
  QVERIFY(newGroupButton);
  QVERIFY(answerDialog(
      "todoNewGroupDialog",
      [&](QDialog *p_dialog) {
        auto *name = control<QLineEdit>(p_dialog, "todoNewGroupName");
        if (!name || !activate(name))
          return false;
        QApplication::clipboard()->setText(QStringLiteral("Group\r\nOne"));
        QTest::keySequence(name, QKeySequence(QKeySequence::Paste));
        if (name->text() != QStringLiteral("Group One"))
          return false;
        p_dialog->accept();
        return true;
      },
      [&] { newGroupButton->click(); }));
  QString createdGroupKey;
  for (const auto &group : controller->getDocument().m_groups) {
    if (group.m_title == QStringLiteral("Group One")) {
      createdGroupKey = group.m_key;
      break;
    }
  }
  QVERIFY(!createdGroupKey.isEmpty());

  // TodoSticker add-task input: keyboard paste + undo + context-menu paste + submit.
  const auto stickerFile = QStringLiteral("sticker-paste.todo");
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, stickerFile).isEmpty());
  QVERIFY(writeBytes(absolute(stickerFile), c_source));
  m_config->getSessionConfig().setTodoStickerFilePath(absolute(stickerFile));
  TodoSticker sticker(*m_services);
  sticker.resize(440, 420);
  sticker.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));
  auto *stickerController = sticker.findChild<TodoStickerController *>();
  auto *stickerAdd = control<QLineEdit>(&sticker, "todoStickerAddTask");
  QVERIFY(stickerController && stickerAdd && stickerController->isReady());
  stickerController->setView(TodoViewKind::List, QStringLiteral("id:work"));
  QVERIFY(activate(stickerAdd));
  QApplication::clipboard()->setText(QStringLiteral("Sticker\r\nTask"));
  QTest::keySequence(stickerAdd, QKeySequence(QKeySequence::Paste));
  QCOMPARE(stickerAdd->text(), QStringLiteral("Sticker Task"));
  QTest::keySequence(stickerAdd, QKeySequence(QKeySequence::Undo));
  QCOMPARE(stickerAdd->text(), QString());
  for (int i = 0; i < 10; ++i) {
    QApplication::clipboard()->setText(QStringLiteral("Sticker\nFrom\rMenu"));
    if (QApplication::clipboard()->text() == QStringLiteral("Sticker\nFrom\rMenu")) {
      break;
    }
    QTest::qWait(20);
  }
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("Sticker\nFrom\rMenu"));
  QVERIFY(chooseMenu(stickerAdd, stickerAdd->rect().center(), QStringLiteral("Paste")));
  QCOMPARE(stickerAdd->text(), QStringLiteral("Sticker From Menu"));
  QTest::keyClick(stickerAdd, Qt::Key_Return);
  QTRY_VERIFY(stickerAdd->text().isEmpty());
  QVERIFY(QString::fromUtf8(readBytes(absolute(stickerFile)))
              .contains(QStringLiteral("- [ ] Sticker From Menu")));

  QCOMPARE(rejected.size(), 0);
}

void TestTodoViewWindow::reportViewAndMoreMenuCopyExport() {
  createArea();
  const auto today = QDate::currentDate();
  const auto isoAt = [](const QDate &p_date, int p_hour) {
    return QDateTime(p_date, QTime(p_hour, 0, 0), QTimeZone::LocalTime)
        .toUTC()
        .toString(Qt::ISODateWithMs);
  };
  const QByteArray source =
      QStringLiteral("<!-- todo: {\"version\":1} -->\n\n"
                     "# Default\n<!-- todo-group: {\"id\":\"default\",\"default\":true} -->\n\n"
                     "## Work & \\<Plan\\>\n<!-- todo-list: {\"id\":\"work\"} -->\n\n"
                     "- [ ] Open item\n  <!-- todo-item: {\"id\":\"open\"} -->\n\n"
                     "- [x] Done today 日本語\n"
                     "  <!-- todo-item: {\"id\":\"today\",\"completedAt\":\"%1\"} -->\n\n"
                     "- [x] Done yesterday\n"
                     "  <!-- todo-item: {\"id\":\"yesterday\",\"completedAt\":\"%2\"} -->\n\n"
                     "- [x] Done four days ago\n"
                     "  <!-- todo-item: {\"id\":\"week\",\"completedAt\":\"%3\"} -->\n\n"
                     "## Side List\n<!-- todo-list: {\"id\":\"side\"} -->\n\n"
                     "- [ ] Side task\n  <!-- todo-item: {\"id\":\"side1\"} -->\n")
          .arg(isoAt(today, 10), isoAt(today.addDays(-1), 11), isoAt(today.addDays(-4), 12))
          .toUtf8();
  openNote(QStringLiteral("report-more.todo"), source);
  auto *window = current();
  QVERIFY(window);
  auto *editor = window->getTodoEditor();
  auto *controller = window->getController();
  auto *lists = controller->getListModel();
  QVERIFY(editor && controller && lists);

  // Verify "More" button naming/tooltip (renamed from "List Options").
  QVERIFY(QTest::qWaitForWindowExposed(m_area.get()));
  auto *moreButton = control<QPushButton>(window, "todoListMore");
  QVERIFY(moreButton && QTest::qWaitFor([&] { return moreButton->isVisible(); }));
  QCOMPARE(moreButton->toolTip(), QStringLiteral("More"));
  QCOMPARE(moreButton->accessibleName(), QStringLiteral("More"));

  // Select list view (with Completed collapsed) and verify Copy/Export actions include all tasks.
  QVERIFY(selectView(window, TodoViewKind::List, QStringLiteral("id:work")));
  controller->setCompletedExpanded(false);

  auto triggerMoreAction = [&](const char *p_actionName) {
    if (!activate(moreButton))
      return false;
    QTest::mouseClick(moreButton, Qt::LeftButton);
    QPointer<QMenu> menu;
    if (!QTest::qWaitFor([&] {
          menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
          return menu && menu->objectName() == QLatin1String("todoListMenu");
        })) {
      return false;
    }
    auto *action = control<QAction>(menu, p_actionName);
    if (!action || !action->isEnabled()) {
      menu->close();
      return false;
    }
    QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
    return true;
  };

  QVERIFY(triggerMoreAction("todoCopyAsMarkdownAction"));
  QTRY_VERIFY(QApplication::clipboard()->text().contains(QStringLiteral("Open item")));
  QVERIFY(QApplication::clipboard()->text().contains(QStringLiteral("Done today 日本語")));

  QVERIFY(triggerMoreAction("todoCopyAsHtmlAction"));
  QTRY_VERIFY(QApplication::clipboard()->mimeData() &&
              QApplication::clipboard()->mimeData()->hasHtml());
  QVERIFY(QApplication::clipboard()->mimeData()->html().contains(QStringLiteral("Open item")));
  QVERIFY(
      QApplication::clipboard()->mimeData()->html().contains(QStringLiteral("Done today 日本語")));

  QVERIFY(triggerMoreAction("todoCopyAction"));
  QTRY_COMPARE(QApplication::clipboard()->text(),
               QStringLiteral("Work & <Plan>\n\n○ Open item\n\nCompleted\n\n✓ Done today 日本語\n"
                              "✓ Done yesterday\n✓ Done four days ago\n"));
  QVERIFY(!QApplication::clipboard()->mimeData()->hasHtml());

  // Export to Markdown & HTML via file-path hook (including UTF-8 and HTML title escaping).
  const QString mdOut = m_directory->filePath(QStringLiteral("export-list.md"));
  const QString htmlOut = m_directory->filePath(QStringLiteral("export-list.html"));
  editor->setExportFilePathProvider(
      [&](const QString &, const QString &, const QString &) { return mdOut; });
  QVERIFY(triggerMoreAction("todoExportToMarkdownAction"));
  QFile mdFile(mdOut);
  QVERIFY(mdFile.open(QIODevice::ReadOnly));
  const QString mdContent = QString::fromUtf8(mdFile.readAll());
  QVERIFY(mdContent.startsWith(QStringLiteral("# Work & \\<Plan>\n")));
  QVERIFY(mdContent.contains(QStringLiteral("Done today 日本語")));

  editor->setExportFilePathProvider(
      [&](const QString &, const QString &, const QString &) { return htmlOut; });
  QVERIFY(triggerMoreAction("todoExportToHtmlAction"));
  QFile htmlFile(htmlOut);
  QVERIFY(htmlFile.open(QIODevice::ReadOnly));
  const QString htmlContent = QString::fromUtf8(htmlFile.readAll());
  QVERIFY(htmlContent.contains(QStringLiteral("<!DOCTYPE html>")));
  QVERIFY(htmlContent.contains(QStringLiteral("<title>Work &amp; &lt;Plan&gt;</title>")));
  QVERIFY(htmlContent.contains(QStringLiteral("Work &amp; &lt;Plan&gt;")));
  QVERIFY(htmlContent.contains(QStringLiteral("Done today 日本語")));

  // Export write failure emits failure message (never success).
  QSignalSpy messageSpy(editor, &TodoEditor::messageRequested);
  const QString invalidOut =
      m_directory->filePath(QStringLiteral("nonexistent_dir/subdir/export.md"));
  editor->setExportFilePathProvider(
      [&](const QString &, const QString &, const QString &) { return invalidOut; });
  QVERIFY(triggerMoreAction("todoExportToMarkdownAction"));
  QCOMPARE(messageSpy.count(), 1);
  QVERIFY(messageSpy.first().first().toString().startsWith(QStringLiteral("Failed to export")));
  QVERIFY(!QFileInfo::exists(invalidOut));
  // Cancel export writes nothing.
  const QString cancelledOut = m_directory->filePath(QStringLiteral("cancelled.md"));
  editor->setExportFilePathProvider(
      [&](const QString &, const QString &, const QString &) { return QString(); });
  QVERIFY(triggerMoreAction("todoExportToMarkdownAction"));
  QVERIFY(!QFileInfo::exists(cancelledOut));

  // Switch to Report smart view (under Tasks).
  QCOMPARE(lists->rowForView(TodoViewKind::Tasks), 4);
  QCOMPARE(lists->rowForView(TodoViewKind::Report), 5);
  QVERIFY(selectView(window, TodoViewKind::Report));
  QCOMPARE(control<QLabel>(window, "todoViewTitle")->text(), QStringLiteral("Report"));
  QVERIFY(!control<QLineEdit>(window, "todoAddTask")->isVisible());
  QVERIFY(moreButton->isVisible() && moreButton->isEnabled());

  // Report More menu omits Sort by and exposes Copy/Export actions.
  QVERIFY(activate(moreButton));
  QTest::mouseClick(moreButton, Qt::LeftButton);
  QPointer<QMenu> reportMenu;
  QVERIFY(QTest::qWaitFor([&] {
    reportMenu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    return reportMenu && reportMenu->objectName() == QLatin1String("todoListMenu");
  }));
  QVERIFY(!control<QAction>(reportMenu, "todoSortByAction"));
  QVERIFY(control<QAction>(reportMenu, "todoCopyAction"));
  QVERIFY(control<QAction>(reportMenu, "todoCopyAsMarkdownAction"));
  QVERIFY(control<QAction>(reportMenu, "todoCopyAsHtmlAction"));
  QVERIFY(control<QAction>(reportMenu, "todoExportToMarkdownAction"));
  QVERIFY(control<QAction>(reportMenu, "todoExportToHtmlAction"));
  reportMenu->close();

  // Export Report to Markdown in Read mode without mutating source.
  window->setMode(ViewWindowMode::Read);
  QVERIFY(moreButton->isEnabled());
  const QString reportOut = m_directory->filePath(QStringLiteral("report.md"));
  editor->setExportFilePathProvider(
      [&](const QString &, const QString &, const QString &) { return reportOut; });
  QVERIFY(triggerMoreAction("todoExportToMarkdownAction"));
  QFile reportFile(reportOut);
  QVERIFY(reportFile.open(QIODevice::ReadOnly));
  const QString reportContent = QString::fromUtf8(reportFile.readAll());
  const auto fmt = [](const QDate &p_date) { return p_date.toString(QStringLiteral("yyyy/M/d")); };
  const QString expectedReportHeading =
      QStringLiteral("# Report (%1 - %2)\n").arg(fmt(today.addDays(-6)), fmt(today));
  const QString expectedTodayHeading = QStringLiteral("## Today (%1)\n").arg(fmt(today));
  const QString expectedYesterdayHeading =
      QStringLiteral("## Yesterday (%1)\n").arg(fmt(today.addDays(-1)));
  const QString expectedLast7DaysHeading = QStringLiteral("## Last 7 Days (%1 - %2)\n")
                                               .arg(fmt(today.addDays(-6)), fmt(today.addDays(-2)));
  QVERIFY(reportContent.contains(expectedReportHeading));
  QVERIFY(reportContent.contains(expectedTodayHeading));
  QVERIFY(reportContent.contains(QStringLiteral("Done today 日本語")));
  QVERIFY(reportContent.contains(expectedYesterdayHeading));
  QVERIFY(reportContent.contains(QStringLiteral("Done yesterday")));
  QVERIFY(reportContent.contains(expectedLast7DaysHeading));
  QVERIFY(reportContent.contains(QStringLiteral("Done four days ago")));
  QVERIFY(!reportContent.contains(QStringLiteral("Open item")));
  QCOMPARE(window->getLatestContent().toUtf8(), source);

  // Exporting a sidebar list via context menu targets that list without changing current view.
  QVERIFY(showLists(window));
  auto *listView = control<QListView>(window, "todoLists");
  const int sideRow = lists->rowForKey(QStringLiteral("id:side"));
  QVERIFY(sideRow >= 0);
  const QString sideOut = m_directory->filePath(QStringLiteral("side.md"));
  editor->setExportFilePathProvider(
      [&](const QString &, const QString &, const QString &) { return sideOut; });
  const auto sidePos = listView->visualRect(lists->index(sideRow)).center();
  QContextMenuEvent contextEvent(QContextMenuEvent::Mouse, sidePos,
                                 listView->viewport()->mapToGlobal(sidePos));
  QCoreApplication::sendEvent(listView->viewport(), &contextEvent);
  QPointer<QMenu> sideMenu;
  QVERIFY(QTest::qWaitFor([&] {
    sideMenu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    return sideMenu && sideMenu->objectName() == QLatin1String("todoListMenu");
  }));
  auto *exportSide = control<QAction>(sideMenu, "todoExportToMarkdownAction");
  QVERIFY(exportSide && exportSide->isEnabled());
  QTest::mouseClick(sideMenu, Qt::LeftButton, Qt::NoModifier,
                    sideMenu->actionGeometry(exportSide).center());
  QFile sideFile(sideOut);
  QVERIFY(sideFile.open(QIODevice::ReadOnly));
  const QString sideContent = QString::fromUtf8(sideFile.readAll());
  QVERIFY(sideContent.contains(QStringLiteral("# Side List")));
  QVERIFY(sideContent.contains(QStringLiteral("Side task")));
  QCOMPARE(controller->getProjection().m_view, TodoViewKind::Report);
}

void TestTodoViewWindow::noteImagesUseTodoAssetsAndSourceHistory() {
  createArea();
  const auto buffer = openNote(QStringLiteral("images.todo"));
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window && openTask(window, QStringLiteral("id:alpha")));
  auto *note = control<SimpleMarkdownEditor>(window, "todoNote");
  QVERIFY(note);
  QTRY_VERIFY(note->isVisible());
  auto *toolbar = control<QToolBar>(note, "simpleMarkdownToolBar");
  QVERIFY(toolbar);
  QAction *image = nullptr;
  for (auto *action : toolbar->actions()) {
    if (action->property("iconName").toString() == QLatin1String("type_image_editor.svg")) {
      image = action;
      break;
    }
  }
  QVERIFY(image && image->isVisible() && image->isEnabled());
  QImage pixels(24, 12, QImage::Format_RGB32);
  pixels.fill(Qt::green);
  const auto source = m_directory->filePath(QStringLiteral("test photo.png"));
  QVERIFY(pixels.save(source));
  const auto original = note->toPlainText();
  note->getTextEdit()->selectAll();
  bool previewed = false;
  const auto connection =
      connect(note->getPreviewMgr(), &vte::PreviewMgr::previewDataUpdated, note,
              [&](vte::PreviewData::Source p_source, const QVector<QTextBlock> &p_blocks) {
                if (p_source == vte::PreviewData::ImageLink) {
                  previewed = !p_blocks.isEmpty();
                }
              });
  const auto disconnectPreview = qScopeGuard([&]() { disconnect(connection); });
  QApplication::clipboard()->clear();
  QTimer::singleShot(0, note, [&]() {
    auto *dialog = qobject_cast<ImageInsertDialog *>(QApplication::activeModalWidget());
    QVERIFY(dialog);
    auto reject = qScopeGuard([&]() { dialog->reject(); });
    dialog->setImagePath(source);
    auto *ok = dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
    QTRY_VERIFY(ok->isEnabled());
    QCOMPARE(dialog->getImage().size(), pixels.size());
    reject.dismiss();
    ok->click();
  });
  image->trigger();
  const auto markdown = note->toPlainText();
  QVERIFY2(markdown.startsWith(QLatin1String("![test photo](")), qPrintable(markdown));
  QVERIFY(markdown.endsWith(QLatin1Char(')')));
  const int start = markdown.indexOf(QLatin1Char('(')) + 1;
  const QUrl link(markdown.mid(start, markdown.size() - start - 1));
  QVERIFY(link.isRelative() && !link.path().startsWith(QLatin1Char('/')));
  const auto asset = QDir(buffer.getResourceBasePath()).filePath(link.path());
  const QDir folder(buffer.getAssetsFolder());
  QCOMPARE(QFileInfo(asset).canonicalPath(), folder.canonicalPath());
  QCOMPARE(readBytes(asset), readBytes(source));
  QVERIFY(buffer.listAttachments().isEmpty());
  QVERIFY(QFile::remove(source));
  QTRY_VERIFY(previewed);
  window->undo();
  QTRY_COMPARE(note->toPlainText(), original);
  window->redo();
  QTRY_COMPARE(note->toPlainText(), markdown);
  QVERIFY(QFileInfo::exists(asset));
  QVERIFY(window->save());
  QTRY_VERIFY(!window->isModified());
  QVERIFY(readBytes(buffer.resolvedPath()).contains(markdown.toUtf8()));

  const auto before = folder.entryList(QDir::Files);
  auto *edit = note->getTextEdit();
  // A copied file may offer text alongside its local URL. Prefer importing the image.
  auto *fileMime = new QMimeData();
  fileMime->setUrls({QUrl::fromLocalFile(asset)});
  fileMime->setText(asset);
  QApplication::clipboard()->setMimeData(fileMime);
  bool previewedFile = false;
  QTimer::singleShot(0, note, [&]() {
    auto *dialog = qobject_cast<ImageInsertDialog *>(QApplication::activeModalWidget());
    QVERIFY(dialog);
    previewedFile = QTest::qWaitFor([&]() { return dialog->getImage().size() == pixels.size(); });
    dialog->reject();
  });
  edit->paste();
  QVERIFY(previewedFile);
  QCOMPARE(note->toPlainText(), markdown);
  folder.refresh();
  QCOMPARE(folder.entryList(QDir::Files), before);

  QApplication::clipboard()->setImage(pixels);
  QVERIFY(edit->canPaste());
  for (const bool changeTask : {false, true}) {
    bool opened = false;
    QTimer::singleShot(0, note, [&]() {
      auto *dialog = qobject_cast<ImageInsertDialog *>(QApplication::activeModalWidget());
      QVERIFY(dialog);
      opened = dialog->getImage().size() == pixels.size();
      if (changeTask) {
        window->getController()->setSelectedItemKey(QStringLiteral("id:beta"));
        dialog->accept();
      } else {
        dialog->reject();
      }
    });
    edit->paste();
    QVERIFY(opened);
    folder.refresh();
    QCOMPARE(folder.entryList(QDir::Files), before);
    if (changeTask) {
      QVERIFY(note->toPlainText().isEmpty());
      QVERIFY(openTask(window, QStringLiteral("id:alpha")));
    }
    QCOMPARE(note->toPlainText(), markdown);
  }

  edit->moveCursor(QTextCursor::End);
  QTimer::singleShot(0, note, [&]() {
    auto *dialog = qobject_cast<ImageInsertDialog *>(QApplication::activeModalWidget());
    QVERIFY(dialog);
    dialog->accept();
  });
  edit->paste();
  QVERIFY(note->toPlainText().startsWith(markdown + QStringLiteral("![](")));
  folder.refresh();
  QCOMPARE(folder.entryList(QDir::Files).size(), before.size() + 1);
  window->setMode(ViewWindowMode::Read);
  QVERIFY(!image->isEnabled());
}

void TestTodoViewWindow::attachmentScanResolvesEachTaskNote() {
  createArea();
  const auto name = QStringLiteral("scan.todo");
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, name).isEmpty());
  const auto folder = m_notebooks->getAttachmentsFolder(m_notebook, name);
  QVERIFY(!folder.isEmpty() && QDir().mkpath(folder));
  for (const auto *file : {"one.png", "two.png", "loose.png"}) {
    QVERIFY(writeBytes(QDir(folder).filePath(QString::fromLatin1(file)), "image"));
  }
  const auto relative = QFileInfo(absolute(name)).dir().relativeFilePath(folder).toUtf8();
  const auto source = QByteArray("## Work\n\n- [ ] One\n  > ![a][image]\n  >\n  > [image]: ") +
                      relative +
                      "/one.png\n\n- [ ] Two\n  > ![b][image]\n  >\n  > [image]: " + relative +
                      "/two.png#preview\n";
  QVERIFY(writeBytes(absolute(name), source));
  const auto note = m_buffers->openBuffer({m_notebook, name});
  QVERIFY(note.isValid());
  auto *window = current();
  QVERIFY(window && window->getController()->getDocument().isValid());
  auto *scan = window->findChild<QAction *>(QStringLiteral("scanAttachments"));
  QVERIFY(scan);
  scan->trigger();
  QCOMPARE(note.listAttachments(), QJsonArray{QStringLiteral("loose.png")});
}

void TestTodoViewWindow::noteImageCleanup_data() {
  QTest::addColumn<QString>("decision");
  for (const auto *decision : {"yes", "no", "force", "discard", "cancel", "replace", "auto", "move",
                               "indexed-during-confirmation"}) {
    QTest::newRow(decision) << QString::fromLatin1(decision);
  }
}

void TestTodoViewWindow::noteImageCleanup() {
  QFETCH(QString, decision);
  const bool confirm = decision != QLatin1String("auto") && decision != QLatin1String("replace");
  m_config->getEditorConfig().getMarkdownEditorConfig().setConfirmBeforeClearObsoleteImages(
      confirm);
  m_config->getCoreConfig().setAlwaysOpenNotesInNewTabs(false);
  createArea();
  const auto path = m_directory->filePath(QStringLiteral("my.work.todo"));
  const QDir folder(m_directory->filePath(QStringLiteral("my.work_assets")));
  const auto asset = folder.filePath(QStringLiteral("example image.png"));
  QVERIFY(QDir().mkpath(folder.path()));
  QVERIFY(writeBytes(asset, "original"));
  const auto note = QByteArray("![photo](./my.work_assets/example%20image.png)");
  const bool move = decision == QLatin1String("move");
  const bool indexDuringPrompt = decision == QLatin1String("indexed-during-confirmation");
  Buffer2 buffer;
  QString imagePath = asset;
  if (move || indexDuringPrompt) {
    const auto name = QStringLiteral("initial.todo");
    QVERIFY(!m_notebooks->createFile(m_notebook, {}, name).isEmpty());
    const auto dir = m_notebooks->getAttachmentsFolder(m_notebook, name);
    QVERIFY(QDir().mkpath(dir));
    imagePath = QDir(dir).filePath(QStringLiteral("initial.png"));
    QVERIFY(writeBytes(imagePath, "original"));
    const auto relative = QFileInfo(absolute(name)).dir().relativeFilePath(imagePath);
    QVERIFY(writeBytes(absolute(name), QByteArray(c_source).replace(
                                           "Existing **note**", "![](" + relative.toUtf8() + ")")));
    buffer = m_buffers->openBuffer({m_notebook, name});
  } else {
    QVERIFY(writeBytes(path, QByteArray(c_source).replace("Existing **note**", note)));
    buffer = m_buffers->openBuffer({{}, path});
  }
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  if (move) {
    QVERIFY(!m_notebooks->createFolder(m_notebook, {}, QStringLiteral("moved")).isEmpty());
    QVERIFY(
        m_notebooks->moveFile(m_notebook, QStringLiteral("initial.todo"), QStringLiteral("moved")));
    const auto moved = QStringLiteral("moved/initial.todo");
    window->onNodeRenamed({m_notebook, moved});
    const QDir movedAssets(m_notebooks->getAttachmentsFolder(m_notebook, moved));
    imagePath = movedAssets.filePath(QStringLiteral("initial.png"));
    QVERIFY(QFileInfo::exists(imagePath));
    QVERIFY(writeBytes(movedAssets.filePath(QStringLiteral("other.txt")), "other"));
    auto *popup = window->findChild<AttachmentPopup2 *>();
    QVERIFY(popup);
    for (auto *action : popup->findChildren<QAction *>()) {
      if (action->text() == AttachmentPopup2::tr("Scan")) {
        action->trigger();
        break;
      }
    }
    QCOMPARE(buffer.listAttachments(), QJsonArray{QStringLiteral("other.txt")});
  }
  QVERIFY(window->getController()->removeTask(QStringLiteral("id:alpha")));
  const bool discard = decision == QLatin1String("discard");
  const bool cancel = decision == QLatin1String("cancel");
  const bool force = decision == QLatin1String("force");
  if (!discard && !cancel) {
    QVERIFY(window->save());
    QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()) && !window->isModified());
  }
  QVERIFY(QFileInfo::exists(imagePath));
  QList<QMessageBox::StandardButton> answers;
  if (discard || cancel) {
    answers.append(discard ? QMessageBox::Discard : QMessageBox::Cancel);
  } else if (confirm && !force) {
    answers.append(decision == QLatin1String("no") ? QMessageBox::No : QMessageBox::Yes);
  }
  DialogAnswers dialogs(answers, [&](QMessageBox *box) {
    if (box->button(QMessageBox::Yes)) {
      QCOMPARE(box->defaultButton(), box->button(QMessageBox::No));
      QVERIFY(box->detailedText().contains(QFileInfo(imagePath).fileName()));
      if (indexDuringPrompt) {
        QVERIFY(buffer.registerAttachment(QStringLiteral("initial.png")));
      }
    }
  });
  if (decision == QLatin1String("replace")) {
    const auto incoming = openNote(QStringLiteral("second.todo"));
    QVERIFY(incoming.isValid());
    QCOMPARE(current(), window);
    QCOMPARE(window->getBuffer().id(), incoming.id());
  } else {
    QCOMPARE(m_area->getController()->closeViewWindow(window->getViewWindowId(), force), !cancel);
  }
  QVERIFY(dialogs.accepted());
  const bool removed = !confirm || move || decision == QLatin1String("yes");
  QCOMPARE(QFileInfo::exists(imagePath), !removed);
  if (discard) {
    QVERIFY(readBytes(path).contains(note));
  }
}

void TestTodoViewWindow::noteImagesSharedAcrossSplits() {
  m_config->getEditorConfig().getMarkdownEditorConfig().setConfirmBeforeClearObsoleteImages(false);
  createArea();
  auto buffer = openNote(QStringLiteral("shared-images.todo"));
  QVERIFY(buffer.isValid());
  auto *views = m_area->getController();
  auto *first = current();
  QVERIFY(first);
  focusTasks(first);
  views->splitViewSplit(views->getCurrentWorkspaceId(), Direction::Right, true);
  auto *second = current();
  QVERIFY(second && second != first && openTask(second, QStringLiteral("id:alpha")));
  auto *note = control<SimpleMarkdownEditor>(second, "todoNote");
  QVERIFY(note);
  const QDir base(buffer.getResourceBasePath());
  auto paste = [&]() -> QString {
    QImage pixels(12, 14, QImage::Format_RGB32);
    pixels.fill(Qt::green);
    QApplication::clipboard()->setImage(pixels);
    note->getTextEdit()->selectAll();
    QTimer::singleShot(0, note, []() {
      auto *dialog = qobject_cast<ImageInsertDialog *>(QApplication::activeModalWidget());
      QVERIFY(dialog);
      dialog->accept();
    });
    note->getTextEdit()->paste();
    const auto source = note->toPlainText();
    if (!source.startsWith(QLatin1String("![](")))
      return {};
    return QUrl(source.mid(4, source.size() - 5)).path();
  };
  const auto shared = paste();
  QVERIFY(!shared.isEmpty());
  const auto removed = paste();
  QVERIFY(!removed.isEmpty() && shared != removed);
  second->undo();
  QVERIFY(note->toPlainText().contains(shared));
  second->redo();
  QVERIFY(note->toPlainText().contains(removed));
  auto *controller = second->getController();
  auto beta = controller->getDocument().findItem(QStringLiteral("id:beta"))->m_fields;
  beta.m_note = QStringLiteral("<img src=\"%1\" width=\"12\">").arg(shared);
  QVERIFY(controller->updateTask(QStringLiteral("id:beta"), beta));
  const auto archived = paste();
  QVERIFY(!archived.isEmpty() && archived != removed);
  auto done = controller->getDocument().findItem(QStringLiteral("id:done"))->m_fields;
  done.m_note = note->toPlainText();
  QVERIFY(controller->updateTask(QStringLiteral("id:done"), done));
  QVERIFY(writeBytes(absolute(QStringLiteral("shared-images.archived.todo")), c_source));
  QSignalSpy archiveResult(controller, &TodoViewWindowController::tasksArchived);
  QVERIFY(controller->archiveCompletedTasks());
  QCOMPARE(archiveResult.count(), 1);
  const auto archiveFile = archiveResult.first().first().toString();
  const auto movedImage = QDir(m_notebooks->getAttachmentsFolder(m_notebook, archiveFile))
                              .filePath(QFileInfo(archived).fileName());
  QVERIFY(QFileInfo::exists(movedImage));
  QCOMPARE(readBytes(movedImage), readBytes(base.filePath(archived)));
  QVERIFY(controller->removeTask(QStringLiteral("id:alpha")));
  auto *timer = m_buffers->asQObject()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
  QVERIFY(timer && QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()) && !second->isModified());
  QVERIFY(!readBytes(buffer.resolvedPath()).contains(removed.toUtf8()));
  QVERIFY(QFileInfo::exists(base.filePath(removed)));
  QVERIFY(views->closeViewWindow(second->getViewWindowId(), false));
  QVERIFY(QFileInfo::exists(base.filePath(removed)));
  QVERIFY(views->closeViewWindow(first->getViewWindowId(), false));
  QVERIFY(!QFileInfo::exists(base.filePath(removed)));
  QVERIFY(QFileInfo::exists(base.filePath(shared)));
  QVERIFY(!QFileInfo::exists(base.filePath(archived)));
  QVERIFY(QFileInfo::exists(movedImage));
}

void TestTodoViewWindow::noteImageCleanupSkipsPendingSave() {
  m_config->getEditorConfig().getMarkdownEditorConfig().setConfirmBeforeClearObsoleteImages(false);
  createArea();
  const auto path = m_directory->filePath(QStringLiteral("pending.todo"));
  const auto asset = m_directory->filePath(QStringLiteral("pending_assets/photo.png"));
  QVERIFY(QDir().mkpath(QFileInfo(asset).path()));
  QVERIFY(writeBytes(asset, "original"));
  QVERIFY(writeBytes(
      path, QByteArray(c_source).replace("Existing **note**", "![](pending_assets/photo.png)")));
  const auto buffer = m_buffers->openBuffer({{}, path});
  QVERIFY(buffer.isValid());
  auto *window = current();
  QVERIFY(window);
  focusTasks(window);
  QVERIFY(window->getController()->removeTask(QStringLiteral("id:alpha")));
  QVERIFY(window->save());
  QVERIFY(quickAdd(window, QStringLiteral("Queued edit")));
  auto *timer = m_buffers->asQObject()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
  SaveGateBarrier barrier(*m_gate, buffer.nodeId().notebookId);
  QVERIFY(timer && QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
  QVERIFY(m_buffers->isSaveQueueBusy(buffer.id()));
  QVERIFY(window->aboutToClose(true));
  barrier.release();
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QVERIFY(QFileInfo::exists(asset));
}

void TestTodoViewWindow::noteLinkInsertContextAttachmentsAndGuards() {
  SearchCoreService searchCore(m_context);
  SearchService searchService(&searchCore);
  m_services->registerService(&searchCore);
  m_services->registerService(&searchService);

  createArea();
  QVERIFY(
      !m_notebooks->createFile(m_notebook, QString(), QStringLiteral("alpha-target.md")).isEmpty());
  auto bundledBuf = openNote(QStringLiteral("links.todo"));
  QVERIFY(bundledBuf.isValid());
  QVERIFY(bundledBuf.isAttachmentSupported());
  auto *window = current();
  QVERIFY(window);
  QVERIFY(openTask(window, QStringLiteral("id:alpha")));
  auto *note = control<SimpleMarkdownEditor>(window, "todoNote");
  QVERIFY(note);
  QTRY_VERIFY(note->isVisible());

  const auto findLinkAction = [](SimpleMarkdownEditor *p_note) -> QAction * {
    auto *toolBar = p_note->findChild<QToolBar *>(QStringLiteral("simpleMarkdownToolBar"));
    if (!toolBar) {
      return nullptr;
    }
    for (auto *action : toolBar->actions()) {
      if (action->property("iconName").toString() == QLatin1String("type_link_editor.svg")) {
        return action;
      }
    }
    return nullptr;
  };
  auto *linkAction = findLinkAction(note);
  QVERIFY(linkAction);
  const auto triggerLink = [&]() {
    DialogAnswers noPrompt({});
    linkAction->trigger();
    QVERIFY(noPrompt.accepted());
  };

  const auto findVisibleLinkDialog = []() -> LinkInsertDialog * {
    for (auto *w : QApplication::topLevelWidgets()) {
      if (auto *d = qobject_cast<LinkInsertDialog *>(w); d && d->isVisible()) {
        return d;
      }
    }
    return nullptr;
  };

  const auto findPopupList = [](LocationInputWithBrowseButton *p_input) -> QListWidget * {
    for (auto *list : p_input->findChildren<QListWidget *>()) {
      if (list->isVisible()) {
        return list;
      }
    }
    return nullptr;
  };

  const auto popupTexts = [](QListWidget *p_list) -> QStringList {
    QStringList texts;
    if (!p_list) {
      return texts;
    }
    for (int i = 0; i < p_list->count(); ++i) {
      texts.append(p_list->item(i)->text());
    }
    return texts;
  };

  m_config->getCoreConfig().setDefaultOpenMode(ViewWindowMode::Read);
  m_config->getEditorConfig().setLinkPreviewEnabled(false);
  const auto editPreview = [&](const QString &p_path) {
    LinkPreviewOverlay *overlay = nullptr;
    QTRY_VERIFY((overlay = window->findChild<LinkPreviewOverlay *>()) && overlay->isVisible());
    auto *preview = m_area->getCurrentViewWindow();
    QVERIFY(preview && preview != window);
    QCOMPARE(overlay->getViewSplit()->currentWidget(), preview);
    QCOMPARE(QFileInfo(preview->getBuffer().resolvedPath()), QFileInfo(p_path));
    QCOMPARE(preview->getMode(), ViewWindowMode::Edit);
    QTRY_VERIFY(preview->isAncestorOf(QApplication::focusWidget()));
    QTest::keyClicks(QApplication::focusWidget(), QStringLiteral("draft"));
    QVERIFY(preview->getLatestContent().contains(QStringLiteral("draft")));
    QVERIFY(preview->save());
    QTRY_VERIFY(!preview->isModified());
    emit overlay->closeRequested();
    QTRY_VERIFY(!window->findChild<LinkPreviewOverlay *>());
    QCOMPARE(current(), window);
    // Focus loss can queue a TODO save. The next creation needs the same notebook IO gate.
    QVERIFY(window->save());
    QTRY_VERIFY(!m_buffers->isSaveQueueBusy(window->getBuffer().id()) && !window->isModified());
  };

  // 1. Bundled notebook: real current-notebook search returns alpha-target.md (not "No current
  //    notebook"), and creating an attachment via ! inserts a relative link and persists it.
  {
    QStringList searchItems;
    bool droveDialog = false;
    QTimer::singleShot(0, window, [&]() {
      QPointer<LinkInsertDialog> dialog;
      const auto ensureClosed = qScopeGuard([&]() {
        if (!droveDialog && dialog) {
          dialog->reject();
        }
      });
      QVERIFY(QTest::qWaitFor([&]() {
        dialog = findVisibleLinkDialog();
        return dialog != nullptr;
      }));
      auto *urlInput = dialog->findChild<LocationInputWithBrowseButton *>();
      QVERIFY(urlInput);
      auto *urlEdit = urlInput->findChild<QLineEdit *>();
      QVERIFY(urlEdit);
      urlEdit->setFocus();
      urlEdit->setText(QStringLiteral("alpha-target"));
      QListWidget *popup = nullptr;
      QVERIFY(QTest::qWaitFor([&]() {
        popup = findPopupList(urlInput);
        if (!popup) {
          return false;
        }
        searchItems = popupTexts(popup);
        for (const auto &t : searchItems) {
          if (t.contains(QLatin1String("alpha-target.md"))) {
            return true;
          }
        }
        return false;
      }));
      for (const auto &t : searchItems) {
        QVERIFY(!t.contains(QLatin1String("No current notebook")));
      }

      // Switch to attachment creation via !attached.txt.
      urlEdit->setText(QStringLiteral("!attached.txt"));
      QVERIFY(QTest::qWaitFor([&]() {
        popup = findPopupList(urlInput);
        if (!popup) {
          return false;
        }
        for (const auto &t : popupTexts(popup)) {
          if (t.contains(QLatin1String("attached.txt"))) {
            return true;
          }
        }
        return false;
      }));
      QTest::keyClick(urlEdit, Qt::Key_Return);
      auto *box = dialog->findChild<QDialogButtonBox *>();
      QVERIFY(box);
      auto *okBtn = box->button(QDialogButtonBox::Ok);
      QVERIFY(okBtn && okBtn->isEnabled());
      droveDialog = true;
      okBtn->click();
    });
    triggerLink();
    QVERIFY(droveDialog);
    const QString expectedLinkSuffix = QStringLiteral("/attached.txt)");
    QVERIFY(note->toPlainText().contains(QLatin1String("[attached.txt](")));
    QVERIFY(note->toPlainText().contains(expectedLinkSuffix));
    QVERIFY(!note->toPlainText().contains(QLatin1String("file://")));
    const auto *alphaItem =
        window->getController()->getDocument().findItem(QStringLiteral("id:alpha"));
    QVERIFY(alphaItem && alphaItem->m_fields.m_note.contains(QLatin1String("[attached.txt](")) &&
            alphaItem->m_fields.m_note.contains(expectedLinkSuffix));
    QVERIFY(bundledBuf.listAttachments().contains(QJsonValue(QStringLiteral("attached.txt"))));
    editPreview(QDir(bundledBuf.getAttachmentsFolder()).filePath(QStringLiteral("attached.txt")));
  }

  // A newly created notebook file opens in Edit even when ordinary links don't preview.
  {
    const auto path = QStringLiteral("drafts/new.md");
    QTimer::singleShot(0, window, [&]() {
      QPointer<LinkInsertDialog> dialog;
      QTRY_VERIFY((dialog = findVisibleLinkDialog()));
      const auto cleanup = qScopeGuard([&]() {
        if (dialog && dialog->isVisible()) {
          dialog->reject();
        }
      });
      auto *input = dialog->findChild<LocationInputWithBrowseButton *>();
      auto *edit = input->findChild<QLineEdit *>();
      edit->setFocus();
      edit->setText(path);
      QTRY_VERIFY(findPopupList(input));
      QTest::keyClick(edit, Qt::Key_Return);
      QVERIFY(input->hasPendingNoteCreation());
      dialog->accept();
    });
    triggerLink();
    QVERIFY(note->toPlainText().contains(path));
    editPreview(absolute(path));
  }

  // 2. Task selection change during modal LinkInsertDialog aborts insertion and rolls back the
  //    newly created attachment.
  {
    const QString alphaNoteBefore = note->toPlainText();
    int hookId = 0;
    hookId =
        m_hooks->addAction(HookNames::AttachmentAfterAdd, [&](HookContext &, const QVariantMap &) {
          m_hooks->removeAction(hookId);
          hookId = 0;
          window->getController()->setSelectedItemKey(QStringLiteral("id:beta"));
        });
    QTimer::singleShot(0, window, [&]() {
      LinkInsertDialog *dialog = nullptr;
      QVERIFY(QTest::qWaitFor([&]() {
        dialog = findVisibleLinkDialog();
        return dialog != nullptr;
      }));
      auto *urlInput = dialog->findChild<LocationInputWithBrowseButton *>();
      auto *urlEdit = urlInput->findChild<QLineEdit *>();
      urlEdit->setFocus();
      urlEdit->setText(QStringLiteral("!wrong_task.txt"));
      QVERIFY(QTest::qWaitFor([&]() { return findPopupList(urlInput) != nullptr; }));
      QTest::keyClick(urlEdit, Qt::Key_Return);
      auto *box = dialog->findChild<QDialogButtonBox *>();
      box->button(QDialogButtonBox::Ok)->click();
    });
    triggerLink();
    if (hookId != 0) {
      m_hooks->removeAction(hookId);
    }
    QCOMPARE(hookId, 0);
    QVERIFY(!note->toPlainText().contains(QLatin1String("wrong_task.txt")));
    QVERIFY(!bundledBuf.listAttachments().contains(QJsonValue(QStringLiteral("wrong_task.txt"))));
    QCoreApplication::processEvents();
    QVERIFY(!window->findChild<LinkPreviewOverlay *>());
    QVERIFY(openTask(window, QStringLiteral("id:alpha")));
    QCOMPARE(note->toPlainText(), alphaNoteBefore);
  }

  // 3. Document mutation/reload during modal LinkInsertDialog aborts insertion and rolls back
  //    the newly created attachment.
  {
    const QString alphaNoteBefore = note->toPlainText();
    int hookId = 0;
    hookId =
        m_hooks->addAction(HookNames::AttachmentAfterAdd, [&](HookContext &, const QVariantMap &) {
          m_hooks->removeAction(hookId);
          hookId = 0;
          // Mutate another task without changing the active selection (id:alpha).
          const auto *beta =
              window->getController()->getDocument().findItem(QStringLiteral("id:beta"));
          if (beta) {
            auto fields = beta->m_fields;
            fields.m_title = QStringLiteral("Beta mutated concurrently");
            window->getController()->updateTask(QStringLiteral("id:beta"), fields);
          }
        });
    bool droveDialog = false;
    QTimer::singleShot(0, window, [&]() {
      QPointer<LinkInsertDialog> dialog;
      const auto ensureClosed = qScopeGuard([&]() {
        if (!droveDialog && dialog) {
          dialog->reject();
        }
      });
      QVERIFY(QTest::qWaitFor([&]() {
        dialog = findVisibleLinkDialog();
        return dialog != nullptr;
      }));
      auto *urlInput = dialog->findChild<LocationInputWithBrowseButton *>();
      auto *urlEdit = urlInput->findChild<QLineEdit *>();
      urlEdit->setFocus();
      urlEdit->setText(QStringLiteral("!concurrent.txt"));
      QVERIFY(QTest::qWaitFor([&]() { return findPopupList(urlInput) != nullptr; }));
      QTest::keyClick(urlEdit, Qt::Key_Return);
      auto *box = dialog->findChild<QDialogButtonBox *>();
      droveDialog = true;
      box->button(QDialogButtonBox::Ok)->click();
    });
    triggerLink();
    if (hookId != 0) {
      m_hooks->removeAction(hookId);
    }
    QCOMPARE(hookId, 0);
    QVERIFY(droveDialog);
    QCOMPARE(window->getController()->getSelectedItemKey(), QStringLiteral("id:alpha"));
    QCOMPARE(note->toPlainText(), alphaNoteBefore);
    QVERIFY(!bundledBuf.listAttachments().contains(QJsonValue(QStringLiteral("concurrent.txt"))));
    QVERIFY(window->save());
    QTRY_VERIFY(!m_buffers->isSaveQueueBusy(bundledBuf.id()) && !window->isModified());
  }
  // 4. Moving the TODO note to another folder during modal LinkInsertDialog aborts insertion and
  //    rolls back the newly created attachment.
  {
    QVERIFY(!m_notebooks->createFolder(m_notebook, QString(), QStringLiteral("moved")).isEmpty());
    const QString alphaNoteBefore = note->toPlainText();
    int hookId = 0;
    hookId =
        m_hooks->addAction(HookNames::AttachmentAfterAdd, [&](HookContext &, const QVariantMap &) {
          m_hooks->removeAction(hookId);
          hookId = 0;
          if (m_notebooks->moveFile(m_notebook, QStringLiteral("links.todo"),
                                    QStringLiteral("moved"))) {
            window->onNodeRenamed(NodeIdentifier{m_notebook, QStringLiteral("moved/links.todo")});
          }
        });
    QTimer::singleShot(0, window, [&]() {
      LinkInsertDialog *dialog = nullptr;
      QVERIFY(QTest::qWaitFor([&]() {
        dialog = findVisibleLinkDialog();
        return dialog != nullptr;
      }));
      auto *urlInput = dialog->findChild<LocationInputWithBrowseButton *>();
      auto *urlEdit = urlInput->findChild<QLineEdit *>();
      urlEdit->setFocus();
      urlEdit->setText(QStringLiteral("!moved.txt"));
      QVERIFY(QTest::qWaitFor([&]() { return findPopupList(urlInput) != nullptr; }));
      QTest::keyClick(urlEdit, Qt::Key_Return);
      auto *box = dialog->findChild<QDialogButtonBox *>();
      box->button(QDialogButtonBox::Ok)->click();
    });
    triggerLink();
    if (hookId != 0) {
      m_hooks->removeAction(hookId);
    }
    QCOMPARE(hookId, 0);
    QCOMPARE(note->toPlainText(), alphaNoteBefore);
    QVERIFY(!bundledBuf.listAttachments().contains(QJsonValue(QStringLiteral("moved.txt"))));
  }

  // 5. Buffer replacement updates the note editor's document context to the new buffer.
  {
    m_config->getCoreConfig().setAlwaysOpenNotesInNewTabs(false);
    m_config->getCoreConfig().setDefaultOpenMode(ViewWindowMode::Edit);
    const FileOpenSettings ordinary;
    auto secondBuf = openNote(QStringLiteral("second.todo"), c_source, ordinary);
    QVERIFY(secondBuf.isValid());
    QCOMPARE(current(), window);
    QCOMPARE(window->getBuffer().id(), secondBuf.id());
    QVERIFY(openTask(window, QStringLiteral("id:alpha")));
    QTimer::singleShot(0, window, [&]() {
      LinkInsertDialog *dialog = nullptr;
      QVERIFY(QTest::qWaitFor([&]() {
        dialog = findVisibleLinkDialog();
        return dialog != nullptr;
      }));
      auto *urlInput = dialog->findChild<LocationInputWithBrowseButton *>();
      auto *urlEdit = urlInput->findChild<QLineEdit *>();
      urlEdit->setFocus();
      urlEdit->setText(QStringLiteral("!second_att.txt"));
      QVERIFY(QTest::qWaitFor([&]() { return findPopupList(urlInput) != nullptr; }));
      QTest::keyClick(urlEdit, Qt::Key_Return);
      auto *box = dialog->findChild<QDialogButtonBox *>();
      box->button(QDialogButtonBox::Ok)->click();
    });
    triggerLink();
    QVERIFY(secondBuf.listAttachments().contains(QJsonValue(QStringLiteral("second_att.txt"))));
    QVERIFY(note->toPlainText().contains(QLatin1String("second_att.txt")));
    editPreview(QDir(secondBuf.getAttachmentsFolder()).filePath(QStringLiteral("second_att.txt")));
  }

  // 6. Raw notebook: current-notebook search and relative links work, while ! attachments are
  //    reported as unsupported.
  {
    const QString rawNb = m_notebooks->createNotebook(
        m_directory->filePath(QStringLiteral("raw_notebook")),
        QStringLiteral("{\"name\":\"Raw TODO tests\"}"), NotebookType::Raw);
    QVERIFY(!rawNb.isEmpty());
    const auto closeRaw = qScopeGuard([&]() {
      if (m_notebooks && !rawNb.isEmpty()) {
        m_notebooks->closeNotebook(rawNb);
      }
    });
    QVERIFY(!m_notebooks->createFile(rawNb, QString(), QStringLiteral("raw-target.md")).isEmpty());
    QVERIFY(!m_notebooks->createFile(rawNb, QString(), QStringLiteral("raw.todo")).isEmpty());
    QFile rawFile(QDir(m_directory->filePath(QStringLiteral("raw_notebook")))
                      .filePath(QStringLiteral("raw.todo")));
    QVERIFY(rawFile.open(QIODevice::WriteOnly));
    QCOMPARE(rawFile.write(c_source), c_source.size());
    rawFile.close();
    const FileOpenSettings ordinary;
    auto rawBuf =
        m_buffers->openBuffer(NodeIdentifier{rawNb, QStringLiteral("raw.todo")}, ordinary);
    QVERIFY(rawBuf.isValid());
    QVERIFY(!rawBuf.isAttachmentSupported());
    QCOMPARE(current(), window);
    QCOMPARE(window->getBuffer().id(), rawBuf.id());
    QVERIFY(openTask(window, QStringLiteral("id:alpha")));

    QStringList attMessages;
    bool droveDialog = false;
    QTimer::singleShot(0, window, [&]() {
      QPointer<LinkInsertDialog> dialog;
      const auto ensureClosed = qScopeGuard([&]() {
        if (!droveDialog && dialog) {
          dialog->reject();
        }
      });
      QVERIFY(QTest::qWaitFor([&]() {
        dialog = findVisibleLinkDialog();
        return dialog != nullptr;
      }));
      auto *urlInput = dialog->findChild<LocationInputWithBrowseButton *>();
      auto *urlEdit = urlInput->findChild<QLineEdit *>();
      urlEdit->setFocus();
      urlEdit->setText(QStringLiteral("!"));
      QVERIFY(QTest::qWaitFor([&]() {
        auto *popup = findPopupList(urlInput);
        if (!popup) {
          return false;
        }
        attMessages = popupTexts(popup);
        return !attMessages.isEmpty();
      }));
      // Explicit @ raw-notebook selection also populates file candidates.
      urlEdit->setText(QStringLiteral("@Raw TODO tests"));
      QVERIFY(QTest::qWaitFor([&]() {
        auto *popup = findPopupList(urlInput);
        return popup && popup->count() >= 1 &&
               popupTexts(popup).contains(QStringLiteral("Raw TODO tests"));
      }));
      QTest::keyClick(urlEdit, Qt::Key_Return);
      QVERIFY(QTest::qWaitFor([&]() {
        auto *popup = findPopupList(urlInput);
        if (!popup) {
          return false;
        }
        for (const auto &t : popupTexts(popup)) {
          if (t.contains(QLatin1String("raw-target.md"))) {
            return true;
          }
        }
        return false;
      }));
      // Direct filename typing without @ searches the current raw notebook.
      urlEdit->setText(QStringLiteral("raw-target"));
      QVERIFY(QTest::qWaitFor([&]() {
        auto *popup = findPopupList(urlInput);
        if (!popup) {
          return false;
        }
        for (const auto &t : popupTexts(popup)) {
          if (t.contains(QLatin1String("raw-target.md"))) {
            return true;
          }
        }
        return false;
      }));
      QTest::keyClick(urlEdit, Qt::Key_Return);
      auto *box = dialog->findChild<QDialogButtonBox *>();
      droveDialog = true;
      box->button(QDialogButtonBox::Ok)->click();
    });
    triggerLink();
    QVERIFY(droveDialog);
    bool sawUnsupported = false;
    for (const auto &msg : attMessages) {
      if (msg.contains(QLatin1String("Attachments are not supported"))) {
        sawUnsupported = true;
        break;
      }
    }
    QVERIFY(sawUnsupported);
    QVERIFY(note->toPlainText().contains(QLatin1String("[raw-target.md](raw-target.md)")) ||
            note->toPlainText().contains(QLatin1String("[raw-target.md](./raw-target.md)")));
    QCoreApplication::processEvents();
    QVERIFY(!window->findChild<LinkPreviewOverlay *>());
  }
}

void TestTodoViewWindow::noteLinkActivationUsesPreviewForCtrlClickAndTabForContextMenu() {
  createArea();
  QVERIFY(!m_notebooks->createFile(m_notebook, QString(), QStringLiteral("target.md")).isEmpty());
  QVERIFY(writeBytes(absolute(QStringLiteral("target.md")),
                     QByteArrayLiteral("# Target\n\nBody text\n")));

  const auto todoBuf = openNote(QStringLiteral("links.todo"));
  QVERIFY(todoBuf.isValid());
  auto *window = current();
  QVERIFY(window);
  QVERIFY(openTask(window, QStringLiteral("id:alpha")));

  auto *note = control<SimpleMarkdownEditor>(window, "todoNote");
  QVERIFY(note);
  QTRY_VERIFY(note->isVisible());
  note->setPlainText(QStringLiteral("See [Target](target.md)\n\n"
                                    "And [Missing](missing.md)\n\n"
                                    "And [Anchor](#heading)"));
  auto *textEdit = note->getTextEdit();
  auto *viewport = textEdit->viewport();
  auto *highlighter = note->getHighlighter();
  highlighter->updateHighlight();
  QTRY_COMPARE(highlighter->getLinks().size(), 3);

  const auto pointInNote = [&](const QString &p_needle) {
    const QString text = note->toPlainText();
    const int pos = text.indexOf(p_needle) + 1;
    auto cursor = textEdit->textCursor();
    cursor.setPosition(pos);
    return textEdit->cursorRect(cursor).center();
  };

  // 1. Ctrl+Click on notebook link opens LinkPreviewOverlay hosting target.md.
  QTest::mouseClick(viewport, Qt::LeftButton, Qt::ControlModifier,
                    pointInNote(QStringLiteral("Target")));
  LinkPreviewOverlay *overlay = nullptr;
  QTRY_VERIFY((overlay = window->findChild<LinkPreviewOverlay *>()) != nullptr &&
              overlay->isVisible());
  auto *previewSplit = overlay->getViewSplit();
  QVERIFY(previewSplit);
  QTRY_COMPARE(previewSplit->count(), 1);
  auto *previewWindow = qobject_cast<ViewWindow2 *>(previewSplit->widget(0));
  QVERIFY(previewWindow);
  QCOMPARE(previewWindow->getBuffer().nodeId().relativePath, QStringLiteral("target.md"));
  // Main split still has only the TODO window, while previewWindow is active inside overlay.
  auto *mainSplit = m_area->findChild<ViewSplit2 *>();
  QVERIFY(mainSplit && mainSplit != previewSplit);
  QCOMPARE(mainSplit->count(), 1);
  QCOMPARE(mainSplit->currentWidget(), window);
  QCOMPARE(m_area->getCurrentViewWindow(), previewWindow);

  // 2. Ctrl+Z on LinkPreviewOverlay chrome is not intercepted by TodoViewWindow::eventFilter.
  const QString noteBeforeOverlayKey = note->toPlainText();
  auto *promoteBtn =
      overlay->findChild<QToolButton *>(QStringLiteral("openLinkPreviewInNewTabsButton"));
  QVERIFY(promoteBtn);
  promoteBtn->setFocus();
  QTest::keyClick(promoteBtn, Qt::Key_Z, Qt::ControlModifier);
  QCoreApplication::processEvents();
  QCOMPARE(note->toPlainText(), noteBeforeOverlayKey);

  // Close the preview overlay before testing context-menu Open Link.
  emit overlay->closeRequested();
  QTRY_VERIFY(!window->findChild<LinkPreviewOverlay *>());

  // 3. Context menu on link preserves TODO's Undo/Redo and prepends Open Link / Copy Link.
  const auto runNoteContextMenu = [&](const QPoint &p_pos, const QString &p_actionText,
                                      bool &p_hasOpen, bool &p_hasCopy, bool &p_hasTodoUndo) {
    bool inspected = false;
    p_hasOpen = false;
    p_hasCopy = false;
    p_hasTodoUndo = false;
    QTimer driver;
    connect(&driver, &QTimer::timeout, window, [&]() {
      auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
      if (!menu) {
        return;
      }
      driver.stop();
      inspected = true;
      QAction *selected = nullptr;
      for (auto *action : menu->actions()) {
        p_hasOpen |= action->text() == QStringLiteral("Open Link") && action->isEnabled();
        p_hasCopy |= action->text() == QStringLiteral("Copy Link") && action->isEnabled();
        p_hasTodoUndo |= action->objectName() == QLatin1String("todoNativeUndoAction");
        if (!p_actionText.isEmpty() && action->text() == p_actionText) {
          selected = action;
        }
      }
      if (selected) {
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier,
                          menu->actionGeometry(selected).center());
      } else {
        menu->close();
      }
    });
    driver.start(10);
    QContextMenuEvent event(QContextMenuEvent::Mouse, p_pos, viewport->mapToGlobal(p_pos));
    QCoreApplication::sendEvent(viewport, &event);
    QTRY_VERIFY(inspected);
  };

  bool hasOpen = false;
  bool hasCopy = false;
  bool hasTodoUndo = false;
  runNoteContextMenu(pointInNote(QStringLiteral("Target")), QStringLiteral("Open Link"), hasOpen,
                     hasCopy, hasTodoUndo);
  QVERIFY(hasOpen);
  QVERIFY(hasCopy);
  QVERIFY(hasTodoUndo);
  // Regular tab opens target.md (no LinkPreviewOverlay).
  QTRY_VERIFY(m_area->getCurrentViewWindow() && m_area->getCurrentViewWindow() != window &&
              m_area->getCurrentViewWindow()->getBuffer().nodeId().relativePath ==
                  QStringLiteral("target.md"));
  QVERIFY(!window->findChild<LinkPreviewOverlay *>());

  // Switch back to TODO window and test missing file, self-anchor, and Read mode.
  mainSplit->setCurrentWidget(window);
  QTRY_COMPARE(m_area->getCurrentViewWindow(), window);
  const int tabCountBefore = mainSplit->count();

  QTest::mouseClick(viewport, Qt::LeftButton, Qt::ControlModifier,
                    pointInNote(QStringLiteral("Missing")));
  QCoreApplication::processEvents();
  QVERIFY(!window->findChild<LinkPreviewOverlay *>());
  QCOMPARE(mainSplit->count(), tabCountBefore);

  QTest::mouseClick(viewport, Qt::LeftButton, Qt::ControlModifier,
                    pointInNote(QStringLiteral("Anchor")));
  QCoreApplication::processEvents();
  QVERIFY(!window->findChild<LinkPreviewOverlay *>());
  QCOMPARE(mainSplit->count(), tabCountBefore);

  // Read mode still supports Ctrl+Click preview.
  window->setMode(ViewWindowMode::Read);
  QTest::mouseClick(viewport, Qt::LeftButton, Qt::ControlModifier,
                    pointInNote(QStringLiteral("Target")));
  QTRY_VERIFY((overlay = window->findChild<LinkPreviewOverlay *>()) != nullptr &&
              overlay->isVisible());
  emit overlay->closeRequested();
  QTRY_VERIFY(!window->findChild<LinkPreviewOverlay *>());

  // Memory buffer with empty resource base rejects relative links without opening anything.
  MemoryBufferSource memSource;
  memSource.address = QStringLiteral("vx://test/mem-links.todo");
  memSource.displayName = QStringLiteral("mem.todo");
  memSource.editorType = QStringLiteral("todo");
  memSource.content = window->getLatestContent().toUtf8();
  const auto memBuf = m_buffers->openMemoryBuffer(memSource);
  QVERIFY(memBuf.isValid());
  QTRY_VERIFY(current() && current()->getBuffer().id() == memBuf.id());
  auto *memWindow = current();
  QVERIFY(openTask(memWindow, QStringLiteral("id:alpha")));
  auto *memNote = control<SimpleMarkdownEditor>(memWindow, "todoNote");
  QVERIFY(memNote);
  memNote->getHighlighter()->updateHighlight();
  QTRY_COMPARE(memNote->getHighlighter()->getLinks().size(), 3);
  const int memTabsBefore = mainSplit->count();
  auto memCursor = memNote->getTextEdit()->textCursor();
  memCursor.setPosition(memNote->toPlainText().indexOf(QStringLiteral("Target")) + 1);
  const QPoint memTargetPt = memNote->getTextEdit()->cursorRect(memCursor).center();
  QTest::mouseClick(memNote->getTextEdit()->viewport(), Qt::LeftButton, Qt::ControlModifier,
                    memTargetPt);
  QCoreApplication::processEvents();
  QVERIFY(!memWindow->findChild<LinkPreviewOverlay *>());
  QCOMPARE(mainSplit->count(), memTabsBefore);

  // External-link confirmation dialog does not expose TODO undo shortcuts.
  mainSplit->setCurrentWidget(window);
  QTRY_COMPARE(m_area->getCurrentViewWindow(), window);
  window->setMode(ViewWindowMode::Edit);
  const QString noteWithExt = QStringLiteral("See [Target](target.md)\n\n"
                                             "And [Web](https://example.com)\n\n"
                                             "And [Anchor](#heading)");
  note->setPlainText(noteWithExt);
  highlighter->updateHighlight();
  QTRY_COMPARE(highlighter->getLinks().size(), 3);
  bool sawExtDialog = false;
  QTimer extDriver;
  connect(&extDriver, &QTimer::timeout, window, [&]() {
    for (auto *w : QApplication::topLevelWidgets()) {
      auto *box = qobject_cast<QMessageBox *>(w);
      if (box && box->isVisible()) {
        extDriver.stop();
        sawExtDialog = true;
        QWidget *focusTarget = box->focusWidget() ? box->focusWidget() : box;
        QTest::keyClick(focusTarget, Qt::Key_Z, Qt::ControlModifier);
        QCoreApplication::processEvents();
        box->reject();
        return;
      }
    }
  });
  extDriver.start(10);
  QTest::mouseClick(viewport, Qt::LeftButton, Qt::ControlModifier,
                    pointInNote(QStringLiteral("Web")));
  QVERIFY(sawExtDialog);
  QCOMPARE(note->toPlainText(), noteWithExt);

  // Stale link-menu actions are suppressed after document context changes.
  const int tabsBeforeStale = mainSplit->count();
  const QString clipSentinel = QStringLiteral("stale-sentinel");
  QApplication::clipboard()->setText(clipSentinel);
  bool testedStale = false;
  QTimer staleDriver;
  connect(&staleDriver, &QTimer::timeout, window, [&]() {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu) {
      return;
    }
    staleDriver.stop();
    QAction *openAct = nullptr;
    QAction *copyAct = nullptr;
    for (auto *action : menu->actions()) {
      if (action->text() == QStringLiteral("Open Link")) {
        openAct = action;
      } else if (action->text() == QStringLiteral("Copy Link")) {
        copyAct = action;
      }
    }
    QVERIFY(openAct && copyAct);
    // Invalidate document context before triggering the already-open menu actions.
    window->getTodoEditor()->setDocumentContext(QString());
    openAct->trigger();
    copyAct->trigger();
    menu->close();
    testedStale = true;
  });
  staleDriver.start(10);
  const QPoint targetPt = pointInNote(QStringLiteral("Target"));
  QContextMenuEvent staleEvent(QContextMenuEvent::Mouse, targetPt, viewport->mapToGlobal(targetPt));
  QCoreApplication::sendEvent(viewport, &staleEvent);
  QTRY_VERIFY(testedStale);
  QVERIFY(!window->findChild<LinkPreviewOverlay *>());
  QCOMPARE(mainSplit->count(), tabsBeforeStale);
  QCOMPARE(QApplication::clipboard()->text(), clipSentinel);
}

void TestTodoViewWindow::toolbarExposesOnlyAttachmentsAndGraph() {
  createArea();
  m_config->getCoreConfig().setAlwaysOpenNotesInNewTabs(false);
  const QString rawRoot = m_directory->filePath(QStringLiteral("raw_toolbar_nb"));
  QVERIFY(QDir().mkpath(rawRoot));
  const QString rawNb = m_notebooks->createNotebook(
      rawRoot, QStringLiteral("{\"name\":\"RawToolbar\"}"), NotebookType::Raw);
  QVERIFY(!rawNb.isEmpty());
  const auto closeRaw = qScopeGuard([&]() { m_notebooks->closeNotebook(rawNb); });
  const QString rawPath = QDir(rawRoot).filePath(QStringLiteral("raw.todo"));
  QVERIFY(writeBytes(rawPath, QByteArrayLiteral("<!-- vnote:todo v1 -->\n## Tasks\n- [ ] Raw\n")));

  QVERIFY(
      !m_notebooks->createFile(m_notebook, QString(), QStringLiteral("bundled.todo")).isEmpty());
  QVERIFY(writeBytes(absolute(QStringLiteral("bundled.todo")),
                     QByteArrayLiteral("<!-- vnote:todo v1 -->\n## Tasks\n- [ ] Bundled\n")));

  const auto inspectToolBar = [](TodoViewWindow *p_window, QAction **p_attachment,
                                 QAction **p_graph) {
    *p_attachment = nullptr;
    *p_graph = nullptr;
    auto *tb = p_window->findChild<QToolBar *>(QStringLiteral("todoViewToolBar"));
    if (!tb) {
      return;
    }
    for (auto *action : tb->actions()) {
      if (auto *btn = qobject_cast<QToolButton *>(tb->widgetForAction(action))) {
        if (qobject_cast<AttachmentPopup2 *>(btn->menu())) {
          *p_attachment = action;
        } else {
          *p_graph = action;
        }
      }
    }
  };

  // 1. Open raw TODO first: toolbar visible, no Attachment button, Graph disabled.
  const FileOpenSettings ordinary;
  const auto rawBuf = m_buffers->openBuffer({rawNb, QStringLiteral("raw.todo")}, ordinary);
  QVERIFY(rawBuf.isValid());
  QVERIFY(!rawBuf.isAttachmentSupported());
  auto *window = current();
  QVERIFY(window);
  auto *toolBar = window->findChild<QToolBar *>(QStringLiteral("todoViewToolBar"));
  QVERIFY(toolBar);
  QTRY_VERIFY(toolBar->isVisible());
  QAction *attachmentAct = nullptr;
  QAction *graphAct = nullptr;
  inspectToolBar(window, &attachmentAct, &graphAct);
  QVERIFY(!attachmentAct);
  QVERIFY(graphAct && graphAct->isVisible() && !graphAct->isEnabled());

  // 2. Same-tab reuse raw -> bundled: Attachments lazily created before spacer, Graph enabled.
  const auto bundledBuf =
      m_buffers->openBuffer({m_notebook, QStringLiteral("bundled.todo")}, ordinary);
  QVERIFY(bundledBuf.isValid());
  QVERIFY(bundledBuf.isAttachmentSupported());
  QCOMPARE(current(), window);
  QCOMPARE(window->getBuffer().id(), bundledBuf.id());
  inspectToolBar(window, &attachmentAct, &graphAct);
  QVERIFY(attachmentAct && attachmentAct->isVisible() && attachmentAct->isEnabled());
  QVERIFY(graphAct && graphAct->isVisible() && graphAct->isEnabled());
  QVERIFY(toolBar->actions().indexOf(attachmentAct) < toolBar->actions().indexOf(graphAct));

  // Triggering Graph opens GraphViewWindow inside LinkPreviewOverlay.
  graphAct->trigger();
  LinkPreviewOverlay *overlay = nullptr;
  QTRY_VERIFY((overlay = window->findChild<LinkPreviewOverlay *>()) != nullptr &&
              overlay->isVisible());
  QTRY_VERIFY(overlay->findChild<GraphViewWindow *>() != nullptr);
  emit overlay->closeRequested();
  QTRY_VERIFY(!window->findChild<LinkPreviewOverlay *>());

  // 3. Same-tab reuse bundled -> raw: Attachments hidden, Graph disabled.
  const auto rawBuf2 = m_buffers->openBuffer({rawNb, QStringLiteral("raw.todo")}, ordinary);
  QVERIFY(rawBuf2.isValid());
  QCOMPARE(current(), window);
  inspectToolBar(window, &attachmentAct, &graphAct);
  QVERIFY(attachmentAct && !attachmentAct->isVisible());
  QVERIFY(graphAct && graphAct->isVisible() && !graphAct->isEnabled());

  // 4. Same-tab reuse raw -> bundled again: Attachments restored and enabled.
  const auto bundledBuf2 =
      m_buffers->openBuffer({m_notebook, QStringLiteral("bundled.todo")}, ordinary);
  QVERIFY(bundledBuf2.isValid());
  QCOMPARE(current(), window);
  inspectToolBar(window, &attachmentAct, &graphAct);
  QVERIFY(attachmentAct && attachmentAct->isVisible() && attachmentAct->isEnabled());
  QVERIFY(graphAct && graphAct->isVisible() && graphAct->isEnabled());

  // 5. Memory buffer hides both actions and the toolbar itself.
  MemoryBufferSource memSource;
  memSource.address = QStringLiteral("vx://test/mem-toolbar.todo");
  memSource.displayName = QStringLiteral("mem-toolbar.todo");
  memSource.editorType = QStringLiteral("todo");
  memSource.content = window->getLatestContent().toUtf8();
  const auto memBuf = m_buffers->openMemoryBuffer(memSource);
  QVERIFY(memBuf.isValid());
  QTRY_VERIFY(current() && current()->getBuffer().id() == memBuf.id());
  auto *memWindow = current();
  auto *memToolBar = memWindow->findChild<QToolBar *>(QStringLiteral("todoViewToolBar"));
  QVERIFY(memToolBar);
  QVERIFY(!memToolBar->isVisible());
}

void TestTodoViewWindow::deferredAnchorRevealsAfterPublicationAndCancelsOnReplacement() {
  createArea();
  QByteArray initial = "<!-- todo: {\"version\":1} -->\n\n"
                       "## Work\n"
                       "<!-- todo-list: {\"id\":\"w1\"} -->\n\n";
  for (int i = 1; i <= 40; ++i) {
    initial += QByteArray("- [ ] Filler task ") + QByteArray::number(i) +
               "\n  <!-- todo-item: {\"id\":\"f" + QByteArray::number(i) + "\"} -->\n";
  }
  initial += "- [ ] Target task\n"
             "  <!-- todo-item: {\"id\":\"t2\"} -->\n"
             "  > Note\n";

  const auto buffer = openNote(QStringLiteral("deferred-anchor.todo"), initial);
  QVERIFY(buffer.isValid());
  auto *first = current();
  QVERIFY(first);
  first->resize(800, 400);
  const auto workspace = m_area->getController()->getCurrentWorkspaceId();
  m_area->getController()->splitViewSplit(workspace, Direction::Right, true);
  auto *second = current();
  QVERIFY(second && second != first);
  second->resize(800, 400);
  const auto secondWorkspace = m_area->getController()->getCurrentWorkspaceId();

  // Ensure second is already loaded and scrolled to the very top.
  auto *secondTasks = second->getTodoEditor()->findChild<QListView *>(QStringLiteral("todoTasks"));
  QVERIFY(secondTasks);
  QTRY_VERIFY(secondTasks->verticalScrollBar()->maximum() > 0);
  secondTasks->verticalScrollBar()->setValue(0);
  QCOMPARE(secondTasks->verticalScrollBar()->value(), 0);

  auto *timer = m_buffers->asQObject()->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
  QVERIFY(timer);
  timer->setInterval(60 * 60 * 1000);
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);

  // 1. Already-loaded split window receives anchor while foreign publication is in flight:
  //    must defer until authoritative refresh, reveal the task, and keep it visible in viewport
  //    (not restore the old scroll=0 position over it).
  {
    SaveGateBarrier barrier(*m_gate, m_notebook);
    focusTasks(first);
    QVERIFY(quickAdd(first, QStringLiteral("Added while blocked")));
    QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
    QVERIFY(m_buffers->isSaveQueueBusy(buffer.id()));

    FileOpenSettings settings;
    settings.m_anchor = QStringLiteral("id:t2");
    second->applyFileOpenSettings(settings);
    // Must not have consumed the anchor against the stale snapshot yet.
    QVERIFY(second->getController()->getSelectedItemKey() != QStringLiteral("id:t2"));

    barrier.release();
    QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
    QTRY_COMPARE(second->getController()->getSelectedItemKey(), QStringLiteral("id:t2"));
    const QModelIndex idx = secondTasks->currentIndex();
    QVERIFY(idx.isValid());
    const QRect itemRect = secondTasks->visualRect(idx);
    QVERIFY(secondTasks->viewport()->rect().intersects(itemRect));
    QVERIFY(secondTasks->verticalScrollBar()->value() > 0);
  }

  // 2. Closed-file-to-view navigation with an ID-less task containing NBSP (\u00A0) and CRLF.
  {
    const QByteArray nbspRaw = "<!-- todo: {\"version\":1} -->\r\n\r\n"
                               "## Work\r\n"
                               "<!-- todo-list: {\"id\":\"w-nbsp\"} -->\r\n\r\n"
                               "- [ ] Legacy\xC2\xA0task\r\n"
                               "  > Note with NBSP\xC2\xA0text\r\n";
    QString normalized = QString::fromUtf8(nbspRaw);
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    const auto rawDoc = TodoDocument::parse(normalized);
    QVERIFY(rawDoc.isValid());
    QCOMPARE(rawDoc.m_lists.size(), 1);
    QCOMPARE(rawDoc.m_lists.first().m_items.size(), 1);
    const QString nbspAnchor =
        TodoDocument::taskLinkAnchor(rawDoc, rawDoc.m_lists.first().m_items.first());
    QVERIFY(nbspAnchor.startsWith(QStringLiteral("source:")));

    const auto nbspId = m_notebooks->createFile(m_notebook, QString(), QStringLiteral("nbsp.todo"));
    QVERIFY(!nbspId.isEmpty());
    writeBytes(absolute(QStringLiteral("nbsp.todo")), nbspRaw);

    FileOpenSettings openNbsp;
    openNbsp.m_alwaysNewWindow = true;
    openNbsp.m_anchor = nbspAnchor;
    const auto nbspBuf = m_buffers->openBuffer({m_notebook, QStringLiteral("nbsp.todo")}, openNbsp);
    QVERIFY(nbspBuf.isValid());
    auto *nbspWin = current();
    QVERIFY(nbspWin && nbspWin->getBuffer().id() == nbspBuf.id());
    QCOMPARE(nbspWin->getController()->getSelectedItemKey(),
             rawDoc.m_lists.first().m_items.first().m_key);
  }

  // 3. Genuine same-window buffer replacement cancels a pending anchor before publication finishes.
  {
    m_config->getCoreConfig().setAlwaysOpenNotesInNewTabs(false);
    const auto replId =
        m_notebooks->createFile(m_notebook, QString(), QStringLiteral("replacement-anchor.todo"));
    QVERIFY(!replId.isEmpty());
    writeBytes(absolute(QStringLiteral("replacement-anchor.todo")), initial);

    m_area->setCurrentBuffer(secondWorkspace, buffer.id(), true);
    QCOMPARE(current(), second);
    second->getController()->setSelectedItemKey(QStringLiteral("id:f1"));
    QCOMPARE(second->getController()->getSelectedItemKey(), QStringLiteral("id:f1"));
    const QString bufferIdBefore = second->getBuffer().id();

    SaveGateBarrier barrier(*m_gate, m_notebook);
    focusTasks(first);
    QVERIFY(quickAdd(first, QStringLiteral("Second pending")));
    QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
    QVERIFY(m_buffers->isSaveQueueBusy(buffer.id()));

    FileOpenSettings anchorSettings;
    anchorSettings.m_anchor = QStringLiteral("id:t2");
    second->applyFileOpenSettings(anchorSettings);
    QCOMPARE(second->getController()->getSelectedItemKey(), QStringLiteral("id:f1"));

    // Replace second's buffer in-place with the unopened replacement-anchor.todo.
    FileOpenSettings replaceSettings;
    replaceSettings.m_targetWorkspaceId = secondWorkspace;
    replaceSettings.m_alwaysNewWindow = false;
    const auto replBuf = m_buffers->openBuffer(
        {m_notebook, QStringLiteral("replacement-anchor.todo")}, replaceSettings);
    QVERIFY(replBuf.isValid());
    QCOMPARE(current(), second);
    QCOMPARE(second->getBuffer().nodeId().relativePath, QStringLiteral("replacement-anchor.todo"));
    QCOMPARE(second->getBuffer().id(), replBuf.id());
    QVERIFY(second->getBuffer().id() != bufferIdBefore);

    barrier.release();
    QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
    QCOMPARE(second->getBuffer().nodeId().relativePath, QStringLiteral("replacement-anchor.todo"));
    QVERIFY(second->getController()->getSelectedItemKey() != QStringLiteral("id:t2"));
  }
}

void TestTodoViewWindow::
    lazyNoteEditorDefersConstructionPreservesTabOrderAndContextOnReplacement() {
  createArea();
  m_config->getCoreConfig().setAlwaysOpenNotesInNewTabs(false);
  const QByteArray firstSource = "<!-- todo: {\"version\":1} -->\n\n"
                                 "## Work\n"
                                 "<!-- todo-list: {\"id\":\"w1\"} -->\n\n"
                                 "- [ ] First task\n"
                                 "  <!-- todo-item: {\"id\":\"t1\"} -->\n"
                                 "  > First note body\n";
  const QByteArray secondSource = "<!-- todo: {\"version\":1} -->\n\n"
                                  "## Work\n"
                                  "<!-- todo-list: {\"id\":\"w2\"} -->\n\n"
                                  "- [ ] Second task\n"
                                  "  <!-- todo-item: {\"id\":\"t2\"} -->\n"
                                  "  > Second [Target](target.md) note\n";

  QVERIFY(!m_notebooks->createFolder(m_notebook, QString(), QStringLiteral("sub")).isEmpty());
  QVERIFY(!m_notebooks->createFile(m_notebook, QStringLiteral("sub"), QStringLiteral("target.md"))
               .isEmpty());
  QVERIFY(!m_notebooks->createFile(m_notebook, QStringLiteral("sub"), QStringLiteral("second.todo"))
               .isEmpty());
  QVERIFY(writeBytes(absolute(QStringLiteral("sub/second.todo")), secondSource));

  // 1. Opening a TODO file constructs zero SimpleMarkdownEditor widgets.
  const auto firstBuf = openNote(QStringLiteral("first.todo"), firstSource);
  QVERIFY(firstBuf.isValid());
  auto *window = current();
  QVERIFY(window);
  QVERIFY(window->getSourceDocument());
  QCOMPARE(window->findChild<SimpleMarkdownEditor *>(), nullptr);

  // 2. Replace buffer BEFORE details are ever opened (different directory);
  //    cached document context must bind lazily on first details open.
  const FileOpenSettings ordinary;
  const auto secondBuf =
      m_buffers->openBuffer({m_notebook, QStringLiteral("sub/second.todo")}, ordinary);
  QVERIFY(secondBuf.isValid());
  QCOMPARE(current(), window);
  QCOMPARE(window->findChild<SimpleMarkdownEditor *>(), nullptr);

  // Pre-select t2 so openTask() hits the already-selected path.
  window->getController()->setSelectedItemKey(QStringLiteral("id:t2"));
  QCOMPARE(window->findChild<SimpleMarkdownEditor *>(), nullptr);

  // 3. Opening task details lazily creates todoNote with content, replacement context, and tab
  // order.
  QVERIFY(openTask(window, QStringLiteral("id:t2")));
  auto *note = control<SimpleMarkdownEditor>(window, "todoNote");
  QVERIFY(note);
  QTRY_VERIFY(note->isVisible());
  QCOMPARE(note->toPlainText(), QStringLiteral("Second [Target](target.md) note"));
  QVERIFY(!note->isReadOnly());
  note->getHighlighter()->updateHighlight();
  QTRY_COMPARE(note->getHighlighter()->getLinks().size(), 1);
  auto cursor = note->getTextEdit()->textCursor();
  cursor.setPosition(note->toPlainText().indexOf(QStringLiteral("Target")) + 1);
  const QPoint targetPt = note->getTextEdit()->cursorRect(cursor).center();
  QMenu linkMenu;
  QVERIFY(note->prependLinkMenuAt(&linkMenu, nullptr, targetPt));
  QAction *copyAct = nullptr;
  for (auto *act : linkMenu.actions()) {
    if (act->text().contains(QStringLiteral("Copy Link"))) {
      copyAct = act;
      break;
    }
  }
  QVERIFY(copyAct);
  copyAct->trigger();
  QCOMPARE(QDir::cleanPath(QUrl(QApplication::clipboard()->text()).toLocalFile()),
           QDir::cleanPath(absolute(QStringLiteral("sub/target.md"))));
  // Verify due -> note text edit -> delete TabFocus order in both directions.
  auto *due = control<QPushButton>(window, "todoDue");
  auto *deleteBtn = control<QToolButton>(window, "todoDeleteTask");
  QVERIFY(due && deleteBtn);
  const auto nextTabTarget = [window](QWidget *p_from, bool p_forward) -> QWidget * {
    QWidget *w = p_from;
    for (int i = 0; i < 64; ++i) {
      w = p_forward ? w->nextInFocusChain() : w->previousInFocusChain();
      if (!w || w == p_from) {
        return nullptr;
      }
      if ((w->focusPolicy() & Qt::TabFocus) && w->isEnabled() && w->isVisibleTo(window)) {
        return w;
      }
    }
    return nullptr;
  };
  QCOMPARE(nextTabTarget(due, true), note->getTextEdit());
  QCOMPARE(nextTabTarget(note->getTextEdit(), true), deleteBtn);
  QCOMPARE(nextTabTarget(deleteBtn, false), note->getTextEdit());
  QCOMPARE(nextTabTarget(note->getTextEdit(), false), due);
}

void TestTodoViewWindow::taskTitleWordWrapsAndRelayoutsOnResize() {
  const QByteArray source =
      "<!-- todo: {\"version\":1} -->\n\n"
      "# Default\n<!-- todo-group: {\"id\":\"default\",\"default\":true} -->\n\n"
      "## Work\n<!-- todo-list: {\"id\":\"work\"} -->\n\n"
      "- [ ] Short\n  <!-- todo-item: {\"id\":\"short\"} -->\n\n"
      "- [ ] A very long task title with multiple words that should wrap onto multiple lines "
      "instead of being elided in the task list\n"
      "  <!-- todo-item: {\"id\":\"wrapped\"} -->\n\n"
      "- [ ] SupercalifragilisticexpialidociousUnbrokenTokenWithoutAnySpacesAtAllForWrapping\n"
      "  <!-- todo-item: {\"id\":\"unbroken\"} -->\n";

  TodoTaskModel model(*m_services);
  TodoProjection projection;
  projection.m_view = TodoViewKind::All;
  projection.m_today = QDate::currentDate();
  model.setSnapshot(TodoDocument::parse(QString::fromUtf8(source)), projection, true, 1);

  QWidget host;
  host.resize(960, 460);
  TodoTaskView tasks(*m_services, &host);
  tasks.setModel(&model);
  tasks.setShowLocation(false);
  auto font = tasks.font();
  font.setPixelSize(16);
  tasks.setFont(font);
  tasks.setGeometry(0, 0, 320, 420);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));

  const auto shortIdx = model.index(model.rowForKey(QStringLiteral("id:short")));
  const auto wrappedIdx = model.index(model.rowForKey(QStringLiteral("id:wrapped")));
  const auto unbrokenIdx = model.index(model.rowForKey(QStringLiteral("id:unbroken")));
  QVERIFY(shortIdx.isValid() && wrappedIdx.isValid() && unbrokenIdx.isValid());

  // 1. Short title keeps baseline single-line height; long multi-word and unbroken titles wrap.
  QTRY_VERIFY(tasks.visualRect(wrappedIdx).height() > tasks.visualRect(shortIdx).height());
  QTRY_VERIFY(tasks.visualRect(unbrokenIdx).height() > tasks.visualRect(shortIdx).height());
  const int narrowWrappedHeight = tasks.visualRect(wrappedIdx).height();
  const int shortHeight = tasks.visualRect(shortIdx).height();
  const int expectedBaseline = qMax(56, tasks.fontMetrics().height() * 2 + 24);
  QCOMPARE(shortHeight, expectedBaseline);

  // 2. Verify wrapped title actually renders ink in the lower half of the text region (summary-free
  // task with location hidden, so lower text ink can only come from wrapped title lines).
  const auto hasLowerLineInk = [&]() {
    const auto image = tasks.viewport()->grab().toImage();
    const auto row = tasks.visualRect(wrappedIdx);
    if (image.isNull() || !row.isValid()) {
      return false;
    }
    const qreal scale = image.devicePixelRatio();
    const int side = qMax(20, tasks.fontMetrics().height());
    const int left = row.left() + 16 + side + 14;
    const int right = row.right() - 16 - side * 2 - 12 - 14;
    const int top = row.top() + row.height() / 2;
    const int bottom = row.bottom() - 8;
    if (right <= left || bottom <= top) {
      return false;
    }
    const auto bg =
        image.pixelColor(qRound((row.right() - 2) * scale), qRound((row.top() + 4) * scale));
    const QRect lower(qRound(left * scale), qRound(top * scale), qRound((right - left) * scale),
                      qRound((bottom - top) * scale));
    const auto pixels = lower.intersected(image.rect());
    for (int y = pixels.top(); y <= pixels.bottom(); ++y) {
      for (int x = pixels.left(); x <= pixels.right(); ++x) {
        if (image.pixelColor(x, y) != bg) {
          return true;
        }
      }
    }
    return false;
  };
  QTRY_VERIFY(hasLowerLineInk());

  // 3. Toggling location summary adds height to the wrapped summary-free task.
  tasks.setShowLocation(true);
  QTRY_VERIFY(tasks.visualRect(wrappedIdx).height() > narrowWrappedHeight);
  tasks.setShowLocation(false);
  QTRY_COMPARE(tasks.visualRect(wrappedIdx).height(), narrowWrappedHeight);

  // 4. Widening the view reduces wrapped height; narrowing grows it back.
  tasks.setGeometry(0, 0, 900, 420);
  QTRY_VERIFY(tasks.visualRect(wrappedIdx).height() < narrowWrappedHeight);
  tasks.setGeometry(0, 0, 320, 420);
  QTRY_COMPARE(tasks.visualRect(wrappedIdx).height(), narrowWrappedHeight);

  // 5. Boundary width just above zero text width (where wrapping triggers the vertical scrollbar
  // and reduces textWidth to 0) stays monotonic and settles without scrollbar oscillation.
  const int side = qMax(20, tasks.fontMetrics().height());
  const int boundaryWidth = 72 + 3 * side + 6;
  tasks.setGeometry(0, 0, boundaryWidth, 200);
  QTRY_VERIFY(tasks.verticalScrollBar()->isVisible());
  QTRY_VERIFY(tasks.visualRect(wrappedIdx).height() >= narrowWrappedHeight);
  const int settledBoundaryHeight = tasks.visualRect(wrappedIdx).height();
  QTest::qWait(50);
  QVERIFY(tasks.verticalScrollBar()->isVisible());
  QCOMPARE(tasks.visualRect(wrappedIdx).height(), settledBoundaryHeight);
  // 6. Control hit-testing remains aligned on a tall wrapped row.
  tasks.setGeometry(0, 0, 320, 420);
  QTRY_COMPARE(tasks.visualRect(wrappedIdx).height(), narrowWrappedHeight);
  bool checkToggled = false;
  bool myDayToggled = false;
  bool starToggled = false;
  QObject::connect(&model, &TodoTaskModel::checkedChangeRequested, &tasks,
                   [&](const QString &p_key, bool, int) {
                     if (p_key == QStringLiteral("id:wrapped")) {
                       checkToggled = true;
                     }
                   });
  QObject::connect(&model, &TodoTaskModel::myDayChangeRequested, &tasks,
                   [&](const QString &p_key, bool, int) {
                     if (p_key == QStringLiteral("id:wrapped")) {
                       myDayToggled = true;
                     }
                   });
  QObject::connect(&model, &TodoTaskModel::importanceChangeRequested, &tasks,
                   [&](const QString &p_key, bool, int) {
                     if (p_key == QStringLiteral("id:wrapped")) {
                       starToggled = true;
                     }
                   });
  QTest::mouseClick(tasks.viewport(), Qt::LeftButton, Qt::NoModifier,
                    taskControlPoint(&tasks, wrappedIdx, TaskControl::Check));
  QTest::mouseClick(tasks.viewport(), Qt::LeftButton, Qt::NoModifier,
                    taskControlPoint(&tasks, wrappedIdx, TaskControl::MyDay));
  QTest::mouseClick(tasks.viewport(), Qt::LeftButton, Qt::NoModifier,
                    taskControlPoint(&tasks, wrappedIdx, TaskControl::Star));
  QVERIFY(checkToggled);
  QVERIFY(myDayToggled);
  QVERIFY(starToggled);
}

} // namespace tests

int main(int argc, char **argv) {
  QStandardPaths::setTestModeEnabled(true);
  vxcore_set_test_mode(1);
  QApplication app(argc, argv);
  tests::TestTodoViewWindow test;
  return QTest::qExec(&test, argc, argv);
}

#include "test_todoviewwindow.moc"
