#include "scrolldialog.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDebug>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>

#include <utils/widgetutils.h>

#include <widgets/propertydefs.h>

using namespace vnotex;

namespace {
constexpr int c_fitDelayMs = 200;
}

ScrollDialog::ScrollDialog(QWidget *p_parent, Qt::WindowFlags p_flags) : Dialog(p_parent, p_flags) {
  m_scrollArea = new QScrollArea(this);
  m_scrollArea->setWidgetResizable(true);
  m_layout->addWidget(m_scrollArea);
}

void ScrollDialog::setCentralWidget(QWidget *p_widget) {
  Q_ASSERT(!m_centralWidget && p_widget);
  m_centralWidget = p_widget;
  m_centralWidget->setProperty(PropertyDefs::c_dialogCentralWidget, true);
  m_scrollArea->setWidget(p_widget);
}

void ScrollDialog::addBottomWidget(QWidget *p_widget) {
  m_layout->insertWidget(m_layout->indexOf(m_scrollArea) + 1, p_widget);
}

void ScrollDialog::showEvent(QShowEvent *p_event) {
  Dialog::showEvent(p_event);

  // The scroll area can cache its size hint before the form is fully styled. Wait for
  // pending layout requests before fitting the height of automatically sized dialogs.
  QTimer::singleShot(c_fitDelayMs, this, [this, spontaneous = p_event->spontaneous()]() {
    const bool fitHeight = !spontaneous && !testAttribute(Qt::WA_Resized);
    WidgetUtils::resizeToHideScrollBar(m_scrollArea, fitHeight, true);
  });
}

void ScrollDialog::resizeToHideScrollBarLater(bool p_vertical, bool p_horizontal) {
  QTimer::singleShot(c_fitDelayMs, this, [this, p_vertical, p_horizontal]() {
    WidgetUtils::resizeToHideScrollBar(m_scrollArea, p_vertical, p_horizontal);
  });
}

void ScrollDialog::ensureWidgetVisible(QWidget *p_widget) {
  if (!p_widget) {
    return;
  }
  m_scrollArea->ensureWidgetVisible(p_widget);
}
