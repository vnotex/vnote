#include "calendarsticker.h"

#include <QCalendarWidget>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QToolButton>
#include <QVBoxLayout>

#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/hookmanager.h>
#include <core/theme.h>
#include <gui/services/themeservice.h>
#include <gui/utils/iconutils.h>

using namespace vnotex;

CalendarSticker::CalendarSticker(ServiceLocator &p_services, QWidget *p_parent)
    : Sticker(p_services, p_parent) {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);

  m_calendar = new QCalendarWidget(this);
  m_calendar->setGridVisible(true);
  layout->addWidget(m_calendar);

  if (auto *navBar =
          m_calendar->findChild<QWidget *>(QStringLiteral("qt_calendar_navigationbar"))) {
    if (auto *navLayout = qobject_cast<QHBoxLayout *>(navBar->layout())) {
      m_todayButton = new QToolButton(navBar);
      m_todayButton->setObjectName(QStringLiteral("calendarTodayButton"));
      m_todayButton->setAccessibleName(tr("Today"));
      m_todayButton->setToolTip(tr("Today"));
      m_todayButton->setAutoRaise(true);
      m_todayButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Minimum);

      auto *yearEdit = navBar->findChild<QWidget *>(QStringLiteral("qt_calendar_yearedit"));
      auto *yearBtn = navBar->findChild<QWidget *>(QStringLiteral("qt_calendar_yearbutton"));
      auto *nextBtn = navBar->findChild<QWidget *>(QStringLiteral("qt_calendar_nextmonth"));
      const int yearIdx = qMax(yearEdit ? navLayout->indexOf(yearEdit) : -1,
                               yearBtn ? navLayout->indexOf(yearBtn) : -1);
      if (yearIdx >= 0) {
        navLayout->insertWidget(yearIdx + 1, m_todayButton);
      } else if (nextBtn && navLayout->indexOf(nextBtn) >= 0) {
        navLayout->insertWidget(navLayout->indexOf(nextBtn), m_todayButton);
      } else {
        navLayout->addWidget(m_todayButton);
      }

      refreshTodayIcon();
      if (auto *theme = m_services.get<ThemeService>()) {
        connect(theme, &ThemeService::themeChanged, this, &CalendarSticker::refreshTodayIcon);
      }
      connect(m_todayButton, &QToolButton::clicked, this, &CalendarSticker::onTodayClicked);
    }
  }

  // selectionChanged is the single source of truth for date changes: it covers
  // mouse clicks AND keyboard navigation, and fires exactly once per change
  // (unlike clicked/activated which can double-fire or miss keyboard moves).
  connect(m_calendar, &QCalendarWidget::selectionChanged, this,
          &CalendarSticker::onSelectionChanged);
  connect(m_calendar, &QCalendarWidget::clicked, this, [this](const QDate &p_date) {
    broadcastDate(p_date, HookNames::DashboardCalendarDateClicked);
  });
}

QString CalendarSticker::typeId() const { return QStringLiteral("calendar"); }

QString CalendarSticker::titleText() const { return tr("Calendar"); }

QJsonObject CalendarSticker::saveSettings() const {
  QJsonObject obj;
  if (m_calendar) {
    obj[QStringLiteral("selectedDate")] = m_calendar->selectedDate().toString(Qt::ISODate);
  }
  return obj;
}

void CalendarSticker::loadSettings(const QJsonObject &p_settings) {
  if (!m_calendar) {
    return;
  }
  const QString dateStr = p_settings.value(QStringLiteral("selectedDate")).toString();
  const QDate date = QDate::fromString(dateStr, Qt::ISODate);
  if (date.isValid()) {
    // Block selectionChanged: restoring persisted state is not a user action, so
    // it must not broadcast the date-changed hook or trigger a re-persist.
    QSignalBlocker blocker(m_calendar);
    m_calendar->setSelectedDate(date);
  }
}

void CalendarSticker::onSelectionChanged() {
  if (!m_calendar) {
    return;
  }
  const QDate date = m_calendar->selectedDate();
  if (!date.isValid()) {
    return;
  }
  broadcastDate(date, HookNames::DashboardCalendarDateChanged);
  emit settingsChanged();
}

void CalendarSticker::onTodayClicked() {
  if (!m_calendar) {
    return;
  }
  const QDate today = QDate::currentDate();
  if (m_calendar->selectedDate() != today) {
    m_calendar->setSelectedDate(today);
  }
  m_calendar->showToday();
  broadcastDate(today, HookNames::DashboardCalendarDateClicked);
}

void CalendarSticker::refreshTodayIcon() {
  if (!m_todayButton) {
    return;
  }
  QIcon icon;
  if (auto *theme = m_services.get<ThemeService>()) {
    const bool isNative = theme->getCurrentTheme().name() == QLatin1String("native");
    const QString normalFg = isNative
                                 ? m_todayButton->palette().color(QPalette::HighlightedText).name()
                                 : theme->paletteColor(QStringLiteral("widgets#toolbar#icon#fg"));
    const QString disabledFg =
        isNative
            ? m_todayButton->palette().color(QPalette::Disabled, QPalette::HighlightedText).name()
            : theme->paletteColor(QStringLiteral("widgets#toolbar#icon#disabled#fg"));
    const QVector<IconUtils::OverriddenColor> colors{{normalFg, QIcon::Normal},
                                                     {disabledFg, QIcon::Disabled}};
    icon = IconUtils::fetchIcon(theme->getIconFile(QStringLiteral("calendar_1.svg")), colors);
  } else {
    icon = QIcon(QStringLiteral(":/vnotex/data/core/icons/calendar_1.svg"));
  }
  m_todayButton->setIcon(icon);
  m_todayButton->setText(icon.isNull() ? tr("Today") : QString());
}

void CalendarSticker::broadcastDate(const QDate &p_date, QLatin1String p_hookName) {
  auto *hookMgr = m_services.get<HookManager>();
  if (!hookMgr || !p_date.isValid()) {
    return;
  }
  QVariantMap args;
  args[QStringLiteral("date")] = p_date.toString(QStringLiteral("yyyy-MM-dd"));
  hookMgr->doAction(p_hookName, args);
}
