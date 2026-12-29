#include <QAction>
#include <QComboBox>
#include <QLabel>
#include <QTreeWidget>

#include <gui/services/themeservice.h>
#include <gui/utils/iconutils.h>
#include <gui/utils/widgetutils.h>
#include <unitedentry/entrywidgetfactory.h>
#include <unitedentry/findunitedentry.h>
#include <unitedentry/helpunitedentry.h>
#include <unitedentry/historyunitedentry.h>
#include <unitedentry/tasksunitedentry.h>
#include <unitedentry/unitedentryalias.h>
#include <unitedentry/windowsunitedentry.h>
#include <widgets/treewidget.h>
#include <widgets/widgetsfactory.h>

using namespace vnotex;

QSharedPointer<QTreeWidget> EntryWidgetFactory::createTreeWidget(int p_columnCount) {
  auto tree = QSharedPointer<QTreeWidget>::create();
  tree->setColumnCount(p_columnCount);
  tree->setHeaderHidden(true);
  return tree;
}

QSharedPointer<QLabel> EntryWidgetFactory::createLabel(const QString &p_info) {
  return QSharedPointer<QLabel>::create(p_info);
}

QComboBox *WidgetsFactory::createEditableComboBox(QWidget *p_parent) {
  auto *cb = new QComboBox(p_parent);
  cb->setEditable(true);
  return cb;
}

bool WidgetUtils::isViControlModifier(int p_modifiers) {
  return p_modifiers == Qt::ControlModifier;
}

void WidgetUtils::addActionShortcut(QAction *p_action, const QString &p_shortcut,
                                    Qt::ShortcutContext p_context) {
  if (!p_action || p_shortcut.isEmpty()) {
    return;
  }
  p_action->setShortcut(QKeySequence(p_shortcut));
  p_action->setShortcutContext(p_context);
}

bool WidgetUtils::isOrAncestorOf(const QWidget *p_widget, const QWidget *p_child) {
  if (!p_widget || !p_child) {
    return false;
  }
  return p_widget == p_child || p_widget->isAncestorOf(p_child);
}

ThemeService::ThemeService(const ThemeServiceConfig &, QObject *p_parent) : QObject(p_parent) {}

QString ThemeService::getIconFile(const QString &) const { return QString(); }

QString ThemeService::paletteColor(const QString &) const { return QString(); }

QIcon IconUtils::fetchIcon(const QString &p_iconFile, const QVector<OverriddenColor> &, qreal) {
  return QIcon(p_iconFile);
}

QIcon IconUtils::fetchIcon(const QString &p_iconFile, const QString &) { return QIcon(p_iconFile); }

void TreeWidget::selectParentItem(QTreeWidget *) {}

bool TreeWidget::isExpanded(const QTreeWidget *) { return false; }

FindUnitedEntry::FindUnitedEntry(ServiceLocator &p_services, UnitedEntryMgr *p_mgr,
                                 QObject *p_parent)
    : IUnitedEntry(QStringLiteral("find"), QString(), p_mgr, p_parent), m_services(p_services),
      m_helper(nullptr) {}

void FindUnitedEntry::stop() { IUnitedEntry::stop(); }

QSharedPointer<QWidget> FindUnitedEntry::currentPopupWidget() const { return {}; }

void FindUnitedEntry::initOnFirstProcess() {}

void FindUnitedEntry::processInternal(
    const QString &, const std::function<void(const QSharedPointer<QWidget> &)> &) {
  emit finished();
}

HelpUnitedEntry::HelpUnitedEntry(ServiceLocator &p_services, UnitedEntryMgr *p_mgr,
                                 QObject *p_parent)
    : IUnitedEntry(QStringLiteral("help"), QString(), p_mgr, p_parent), m_services(p_services) {}

QSharedPointer<QWidget> HelpUnitedEntry::currentPopupWidget() const { return {}; }

void HelpUnitedEntry::initOnFirstProcess() {}

void HelpUnitedEntry::processInternal(
    const QString &, const std::function<void(const QSharedPointer<QWidget> &)> &) {
  emit finished();
}

TasksUnitedEntry::TasksUnitedEntry(ServiceLocator &p_services, UnitedEntryMgr *p_mgr,
                                   QObject *p_parent)
    : IUnitedEntry(QStringLiteral("task"), QString(), p_mgr, p_parent), m_services(p_services) {}

QSharedPointer<QWidget> TasksUnitedEntry::currentPopupWidget() const { return {}; }

void TasksUnitedEntry::initOnFirstProcess() {}

void TasksUnitedEntry::processInternal(
    const QString &, const std::function<void(const QSharedPointer<QWidget> &)> &) {
  emit finished();
}

HistoryUnitedEntry::HistoryUnitedEntry(ServiceLocator &p_services, UnitedEntryMgr *p_mgr,
                                       QObject *p_parent)
    : IUnitedEntry(QStringLiteral("history"), QString(), p_mgr, p_parent), m_services(p_services),
      m_helper(nullptr) {}

QSharedPointer<QWidget> HistoryUnitedEntry::currentPopupWidget() const { return {}; }

void HistoryUnitedEntry::initOnFirstProcess() {}

void HistoryUnitedEntry::processInternal(
    const QString &, const std::function<void(const QSharedPointer<QWidget> &)> &) {
  emit finished();
}

WindowsUnitedEntry::WindowsUnitedEntry(ServiceLocator &, UnitedEntryMgr *p_mgr, QObject *p_parent)
    : IUnitedEntry(QStringLiteral("windows"), QString(), p_mgr, p_parent) {}
QSharedPointer<QWidget> WindowsUnitedEntry::currentPopupWidget() const { return {}; }

void WindowsUnitedEntry::initOnFirstProcess() {}

void WindowsUnitedEntry::processInternal(
    const QString &, const std::function<void(const QSharedPointer<QWidget> &)> &) {
  emit finished();
}

UnitedEntryAlias::UnitedEntryAlias(const QString &p_name, const QString &p_description,
                                   const QString &p_value, UnitedEntryMgr *p_mgr, QObject *p_parent,
                                   bool p_listAll)
    : IUnitedEntry(p_name, p_description, p_mgr, p_parent), m_value(p_value), m_listAll(p_listAll) {
  Q_UNUSED(m_value);
}

UnitedEntryAlias::UnitedEntryAlias(const QJsonObject &, UnitedEntryMgr *p_mgr, QObject *p_parent)
    : IUnitedEntry(QStringLiteral("alias"), QString(), p_mgr, p_parent) {}

QString UnitedEntryAlias::description() const { return IUnitedEntry::description(); }

QJsonObject UnitedEntryAlias::toJson() const { return QJsonObject(); }

bool UnitedEntryAlias::listAll() const { return m_listAll; }

void UnitedEntryAlias::initOnFirstProcess() {}

void UnitedEntryAlias::processInternal(
    const QString &, const std::function<void(const QSharedPointer<QWidget> &)> &) {
  emit finished();
}

bool UnitedEntryAlias::isOngoing() const { return false; }

void UnitedEntryAlias::stop() { IUnitedEntry::stop(); }

void UnitedEntryAlias::setOngoing(bool) {}

void UnitedEntryAlias::handleAction(Action) {}

QSharedPointer<QWidget> UnitedEntryAlias::currentPopupWidget() const { return {}; }

bool UnitedEntryAlias::isAliasOf(const IUnitedEntry *) const { return false; }
