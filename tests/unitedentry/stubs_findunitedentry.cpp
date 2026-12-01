#include <QLabel>
#include <QTreeWidget>

#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/mainconfig.h>
#include <core/services/notebookcoreservice.h>
#include <core/sessionconfig.h>
#include <gui/services/themeservice.h>
#include <gui/utils/iconutils.h>
#include <unitedentry/entrywidgetfactory.h>
#include <unitedentry/helpunitedentry.h>
#include <unitedentry/historyunitedentry.h>
#include <unitedentry/tasksunitedentry.h>
#include <unitedentry/unitedentryalias.h>
#include <unitedentry/unitedentryhelper.h>
#include <unitedentry/windowsunitedentry.h>
#include <utils/utils.h>
#include <widgets/treewidget.h>

using namespace vnotex;

QSharedPointer<QTreeWidget> EntryWidgetFactory::createTreeWidget(int p_columnCount) {
  auto tree = QSharedPointer<QTreeWidget>::create();
  tree->setColumnCount(p_columnCount);
  return tree;
}

QSharedPointer<QLabel> EntryWidgetFactory::createLabel(const QString &p_info) {
  return QSharedPointer<QLabel>::create(p_info);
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

QString ThemeService::getIconFile(const QString &p_icon) const { return p_icon; }

QString ThemeService::paletteColor(const QString &) const { return QString(); }

QIcon IconUtils::fetchIcon(const QString &p_iconFile, const QString &) { return QIcon(p_iconFile); }

ConfigMgr2::~ConfigMgr2() = default;

void ConfigMgr2::updateMainConfig(const QJsonObject &p_jobj) { Q_UNUSED(p_jobj); }

void ConfigMgr2::updateSessionConfig(const QJsonObject &p_jobj) { Q_UNUSED(p_jobj); }

void ConfigMgr2::doWriteMainConfig() {}

void ConfigMgr2::doWriteSessionConfig() {}

CoreConfig &ConfigMgr2::getCoreConfig() {
  static CoreConfig *s = nullptr;
  Q_ASSERT_X(false, "stub", "ConfigMgr2::getCoreConfig() called in unit test");
  return *s;
}

const QJsonArray &CoreConfig::getUnitedEntryAlias() const {
  static QJsonArray s;
  return s;
}

int CoreConfig::getSearchMaxResults() const { return 1000; }

void TreeWidget::selectParentItem(QTreeWidget *) {}

bool TreeWidget::isExpanded(const QTreeWidget *) { return false; }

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

WindowsUnitedEntry::WindowsUnitedEntry(ServiceLocator &p_services, UnitedEntryMgr *p_mgr,
                                       QObject *p_parent)
    : IUnitedEntry(QStringLiteral("windows"), QString(), p_mgr, p_parent) {
  Q_UNUSED(p_services);
}

QSharedPointer<QWidget> WindowsUnitedEntry::currentPopupWidget() const { return {}; }

void WindowsUnitedEntry::initOnFirstProcess() {}

void WindowsUnitedEntry::processInternal(
    const QString &, const std::function<void(const QSharedPointer<QWidget> &)> &) {
  emit finished();
}

// --- TasksUnitedEntry stub (referenced by UnitedEntryMgr::init) ---
TasksUnitedEntry::TasksUnitedEntry(ServiceLocator &p_services, UnitedEntryMgr *p_mgr,
                                   QObject *p_parent)
    : IUnitedEntry(QStringLiteral("task"), QString(), p_mgr, p_parent), m_services(p_services) {}

QSharedPointer<QWidget> TasksUnitedEntry::currentPopupWidget() const { return {}; }

void TasksUnitedEntry::initOnFirstProcess() {}

void TasksUnitedEntry::processInternal(
    const QString &, const std::function<void(const QSharedPointer<QWidget> &)> &) {
  emit finished();
}
