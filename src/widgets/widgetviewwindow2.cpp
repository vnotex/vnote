#include "widgetviewwindow2.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QMessageBox>
#include <QScrollBar>
#include <QToolBar>

#include <core/iviewwindowcontent.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>

#include "messageboxhelper.h"

using namespace vnotex;

WidgetViewWindow2::WidgetViewWindow2(ServiceLocator &p_services, const Buffer2 &p_buffer,
                                     IViewWindowContent *p_content, QWidget *p_parent)
    : ViewWindow2(p_services, p_buffer, p_parent), m_content(p_content) {
  Q_ASSERT(m_content);
  Q_ASSERT(m_content->contentWidget());

  m_mode = ViewWindowMode::Read;

  setupUI();
  setupToolBar();

  m_editorDirty = m_content->isDirty();

  connect(m_content->contentWidget(), SIGNAL(contentChanged()), this, SLOT(onContentChanged()));
}

WidgetViewWindow2::~WidgetViewWindow2() = default;

QIcon WidgetViewWindow2::getIcon() const { return m_content ? m_content->icon() : QIcon(); }

QString WidgetViewWindow2::getName() const { return m_content ? m_content->title() : QString(); }

void WidgetViewWindow2::setMode(ViewWindowMode p_mode) { Q_UNUSED(p_mode); }

QString WidgetViewWindow2::getLatestContent() const { return QString(); }

bool WidgetViewWindow2::aboutToClose(bool p_force) {
  if (!m_content) {
    return true;
  }

  if (p_force) {
    m_content->reset();
    setModified(false);
  } else if (m_content->isDirty()) {
    int ret = MessageBoxHelper::questionSaveDiscardCancel(
        MessageBoxHelper::Question, tr("Do you want to save changes to \"%1\"?").arg(getName()),
        tr("Your changes will be lost if you don't save them."), QString(), this);

    if (ret == QMessageBox::Cancel) {
      return false;
    }

    if (ret == QMessageBox::Save) {
      static const int c_maxRetries = 3;
      bool done = false;
      for (int attempt = 0; attempt < c_maxRetries; ++attempt) {
        if (m_content->save()) {
          setModified(m_content->isDirty());
          done = true;
          break;
        }

        QMessageBox::StandardButtons buttons =
            (attempt < c_maxRetries - 1)
                ? (QMessageBox::Retry | QMessageBox::Discard | QMessageBox::Cancel)
                : (QMessageBox::Discard | QMessageBox::Cancel);
        QMessageBox msgBox(QMessageBox::Warning, tr("Save Changes"),
                           tr("Failed to save \"%1\".").arg(getName()), buttons, this);
        msgBox.setInformativeText((attempt < c_maxRetries - 1)
                                      ? tr("Would you like to retry, discard changes, or cancel?")
                                      : tr("Maximum retries reached. Discard changes or cancel?"));
        msgBox.setDefaultButton((attempt < c_maxRetries - 1) ? QMessageBox::Retry
                                                             : QMessageBox::Cancel);
        int failRet = msgBox.exec();

        if (failRet == QMessageBox::Cancel) {
          return false;
        }

        if (failRet == QMessageBox::Discard) {
          m_content->reset();
          setModified(false);
          done = true;
          break;
        }
      }

      if (!done) {
        return false;
      }
    } else {
      m_content->reset();
      setModified(false);
    }
  }

  if (!m_content->canClose(p_force)) {
    return false;
  }

  const auto &buffer = getBuffer();
  if (buffer.isValid()) {
    auto *bufferService = getServices().get<BufferService>();
    if (bufferService) {
      bufferService->unregisterActiveWriter(buffer.id(), reinterpret_cast<quintptr>(this));
    }
  }

  return true;
}

void WidgetViewWindow2::handleThemeChanged() {
  ViewWindow2::handleThemeChanged(); // base: refreshes standard toolbar icons
  if (m_content) {
    m_content->handleThemeChanged(); // content: refreshes its custom toolbar widgets
  }
}

void WidgetViewWindow2::syncEditorFromBuffer() {}

void WidgetViewWindow2::setModified(bool p_modified) {
  if (m_editorDirty == p_modified) {
    return;
  }

  m_editorDirty = p_modified;
  emit statusChanged();
}

void WidgetViewWindow2::scrollUp() { scroll(true); }

void WidgetViewWindow2::scrollDown() { scroll(false); }

ViewPositionHistory::Entry WidgetViewWindow2::captureHistoryPosition() const {
  QWidget *root = m_content ? m_content->contentWidget() : nullptr;
  if (!root) {
    return {};
  }
  auto captureFrom = [this, root](QAbstractScrollArea *p_area) -> ViewPositionHistory::Entry {
    if (!p_area || !p_area->isVisible() || (p_area != root && !root->isAncestorOf(p_area))) {
      return {};
    }
    auto *vbar = p_area->verticalScrollBar();
    if (!vbar || vbar->minimum() == vbar->maximum()) {
      return {};
    }
    ViewPositionHistory::Entry entry;
    entry.m_mode = m_mode;
    entry.m_widget = p_area;
    entry.m_anchorKey =
        QStringLiteral("widget:%1:%2").arg(reinterpret_cast<quintptr>(p_area)).arg(vbar->value());
    entry.m_customState = QJsonObject{{QStringLiteral("scrollValue"), vbar->value()},
                                      {QStringLiteral("scrollMax"), vbar->maximum()}};
    return entry;
  };
  for (auto *widget = QApplication::focusWidget(); widget && widget != root->parentWidget();
       widget = widget->parentWidget()) {
    if (auto entry = captureFrom(qobject_cast<QAbstractScrollArea *>(widget)); entry.isValid()) {
      return entry;
    }
  }
  for (auto *area : root->findChildren<QAbstractScrollArea *>()) {
    if (auto entry = captureFrom(area); entry.isValid()) {
      return entry;
    }
  }
  return {};
}

bool WidgetViewWindow2::restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) {
  QWidget *root = m_content ? m_content->contentWidget() : nullptr;
  if (!root || !p_entry.hasCustomState()) {
    return false;
  }
  auto *targetArea = qobject_cast<QAbstractScrollArea *>(p_entry.m_widget.data());
  if (!targetArea || !targetArea->isVisible() ||
      (targetArea != root && !root->isAncestorOf(targetArea))) {
    return false;
  }
  const int scrollValue = p_entry.m_customState.value(QStringLiteral("scrollValue")).toInt(-1);
  const int scrollMax = p_entry.m_customState.value(QStringLiteral("scrollMax")).toInt(-1);
  if (scrollValue < 0) {
    return false;
  }
  auto *vbar = targetArea->verticalScrollBar();
  if (!vbar || vbar->minimum() == vbar->maximum()) {
    return false;
  }
  const int target =
      scrollMax > 0 ? qRound(qreal(scrollValue) * vbar->maximum() / scrollMax) : scrollValue;
  vbar->setValue(target);
  return true;
}

void WidgetViewWindow2::scroll(bool p_up) {
  QWidget *root = m_content ? m_content->contentWidget() : nullptr;
  if (!root) {
    return;
  }
  recordJumpOrigin();
  const auto action =
      p_up ? QAbstractSlider::SliderSingleStepSub : QAbstractSlider::SliderSingleStepAdd;
  auto tryScroll = [action, root](QAbstractScrollArea *p_area) {
    if (!p_area || !p_area->isVisible() || (p_area != root && !root->isAncestorOf(p_area))) {
      return false;
    }
    auto *vbar = p_area->verticalScrollBar();
    if (!vbar || vbar->minimum() == vbar->maximum()) {
      return false;
    }
    vbar->triggerAction(action);
    return true;
  };
  for (auto *widget = QApplication::focusWidget(); widget && widget != root->parentWidget();
       widget = widget->parentWidget()) {
    if (tryScroll(qobject_cast<QAbstractScrollArea *>(widget))) {
      recordPositionHistory();
      return;
    }
  }
  for (auto *area : root->findChildren<QAbstractScrollArea *>()) {
    if (tryScroll(area)) {
      recordPositionHistory();
      return;
    }
  }
}

void WidgetViewWindow2::zoom(bool p_zoomIn) { Q_UNUSED(p_zoomIn); }

void WidgetViewWindow2::onContentChanged() {
  m_editorDirty = m_content && m_content->isDirty();
  emit statusChanged();
  emit nameChanged();
}

void WidgetViewWindow2::setupUI() {
  setCentralWidget(m_content ? m_content->contentWidget() : nullptr);
}

void WidgetViewWindow2::setupToolBar() {
  auto *toolBar = createToolBar(this);
  if (m_content) {
    m_content->setupToolBar(toolBar);
  }
  addToolBar(toolBar);
}
