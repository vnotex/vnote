#include "toolbarhelper2.h"

#include <QApplication>
#include <QDebug>
#include <QDialog>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QMenu>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QWhatsThis>

#include "dialogs/settings/newquickaccessitemdialog.h"
#include "fullscreentoggleaction.h"
#include "mainwindow2.h"
#include "messageboxhelper.h"
#include "notificationbutton2.h"
#include "settingswidget.h"
#include "viewarea2.h"
#include "widgetsfactory.h"
#include <controllers/viewareacontroller.h>
#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/exception.h>
#include <core/fileopensettings.h>
#include <core/nodeidentifier.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/snippetcoreservice.h>
#include <core/sessionconfig.h>
#include <gui/services/themeservice.h>
#include <gui/utils/iconutils.h>
#include <unitedentry/unitedentry.h>
#include <unitedentry/unitedentrymgr.h>
#include <utils/docsutils.h>
#include <utils/pathutils.h>
#include <utils/widgetutils.h>

using namespace vnotex;

static const QString c_fgPalette = QStringLiteral("widgets#toolbar#icon#fg");
static const QString c_disabledPalette = QStringLiteral("widgets#toolbar#icon#disabled#fg");
static const QString c_dangerousPalette = QStringLiteral("widgets#toolbar#icon#danger#fg");

namespace {

ViewWindowMode resolveOpenMode(QuickAccessOpenMode p_qaMode) {
  switch (p_qaMode) {
  case QuickAccessOpenMode::Read:
    return ViewWindowMode::Read;
  case QuickAccessOpenMode::Edit:
    return ViewWindowMode::Edit;
  case QuickAccessOpenMode::Default:
  default:
    return ViewWindowMode::Invalid;
  }
}

QString quickAccessModeSuffix(QuickAccessOpenMode p_mode) {
  switch (p_mode) {
  case QuickAccessOpenMode::Read:
    return QObject::tr(" (Read)");
  case QuickAccessOpenMode::Edit:
    return QObject::tr(" (Edit)");
  case QuickAccessOpenMode::Default:
  default:
    return QString();
  }
}

QString resolveQuickAccessPath(const SnippetCoreService *p_snippetService, const QString &p_path) {
  if (p_path.isEmpty() || !p_snippetService) {
    return p_path;
  }

  return p_snippetService->applySnippetBySymbol(p_path);
}

} // namespace

ToolBarHelper2::ToolBarHelper2(ServiceLocator &p_services, MainWindow2 *p_mainWindow)
    : QObject(p_mainWindow), m_services(p_services), m_mainWindow(p_mainWindow) {}

QToolBar *ToolBarHelper2::createToolBar(const QString &p_title, const QString &p_name) {
  auto tb = m_mainWindow->addToolBar(p_title);
  tb->setObjectName(p_name);
  tb->setMovable(false);
  return tb;
}

QToolBar *ToolBarHelper2::setupFileToolBar(QToolBar *p_toolBar) {
  auto tb = p_toolBar;
  if (!tb) {
    tb = createToolBar(MainWindow2::tr("File"), "FileToolBar");
  }

  const auto &coreConfig = m_services.get<ConfigMgr2>()->getCoreConfig();

  // New Note.
  {
    auto newBtn = WidgetsFactory::createToolButton(tb);
    newBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    // New note.
    const auto text = MainWindow2::tr("New Note");
    auto newNoteAct = new QAction(text, newBtn);
    setActionIcon(newNoteAct, QStringLiteral("new_note.svg"));
    QAction::connect(newNoteAct, &QAction::triggered, m_mainWindow,
                     [this]() { emit m_mainWindow->newNoteRequested(); });
    WidgetUtils::addActionShortcut(newNoteAct,
                                   coreConfig.getShortcut(CoreConfig::Shortcut::NewNote));
    newBtn->addAction(newNoteAct);
    newBtn->setDefaultAction(newNoteAct);
    m_newNoteAct = newNoteAct;

    // Popup menu.
    auto newMenu = WidgetsFactory::createMenu(tb);
    newBtn->setMenu(newMenu);

    // Quick note.
    auto newQuickNoteAct = newMenu->addAction(MainWindow2::tr("Quick Note"), newMenu, [this]() {
      auto *viewArea = m_mainWindow->getViewArea();
      if (viewArea && viewArea->getController()) {
        viewArea->getController()->requestQuickNote();
      }
    });
    WidgetUtils::addActionShortcutText(newQuickNoteAct,
                                       coreConfig.getShortcut(CoreConfig::Shortcut::NewQuickNote));
    m_newQuickNoteAct = newQuickNoteAct;

    // New folder.
    auto newFolderAct = newMenu->addAction(MainWindow2::tr("New Folder"), newMenu,
                                           [this]() { emit m_mainWindow->newFolderRequested(); });
    WidgetUtils::addActionShortcut(newFolderAct,
                                   coreConfig.getShortcut(CoreConfig::Shortcut::NewFolder));
    m_newFolderAct = newFolderAct;

    newMenu->addSeparator();

    // Import file.
    m_importFileAct = newMenu->addAction(MainWindow2::tr("Import Files"), newMenu,
                                         [this]() { emit m_mainWindow->importFileRequested(); });

    // Import folder.
    m_importFolderAct = newMenu->addAction(MainWindow2::tr("Import Folder"), newMenu, [this]() {
      emit m_mainWindow->importFolderRequested();
    });

    newMenu->addSeparator();

    // Open file.
    newMenu->addAction(MainWindow2::tr("Open File"), newMenu, [this]() {
      static QString lastDirPath = QDir::homePath();
      auto files =
          QFileDialog::getOpenFileNames(m_mainWindow, MainWindow2::tr("Open File"), lastDirPath);
      if (files.isEmpty()) {
        return;
      }

      lastDirPath = QFileInfo(files[0]).path();

      auto *bufferSvc = m_services.get<BufferService>();
      if (bufferSvc) {
        FileOpenSettings settings;
        settings.m_alwaysNewWindow = files.size() > 1;
        for (const auto &file : files) {
          NodeIdentifier nodeId;
          nodeId.relativePath = file;
          bufferSvc->openBuffer(nodeId, settings);
        }
      }
    });

    tb->addWidget(newBtn);
  }

  // Quick Access.
  {
    auto toolBtn = WidgetsFactory::createToolButton(tb);
    toolBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    const auto text = MainWindow2::tr("Quick Access");
    auto quickAccessAct = new QAction(text, toolBtn);
    setActionIcon(quickAccessAct, QStringLiteral("quick_access_menu.svg"));
    MainWindow2::connect(quickAccessAct, &QAction::triggered, m_mainWindow, [this]() {
      auto &sessionConfig = m_services.get<ConfigMgr2>()->getSessionConfig();
      const auto &quickAccessItems = sessionConfig.getQuickAccessItems();
      if (quickAccessItems.isEmpty()) {
        NewQuickAccessItemDialog dialog(m_services, m_mainWindow);
        if (dialog.exec() == QDialog::Accepted) {
          auto items = sessionConfig.getQuickAccessItems();
          const auto newItem = dialog.getItem();
          items.append(newItem);
          sessionConfig.setQuickAccessItems(items);
          activateQuickAccess(newItem);
        }
        return;
      }

      activateQuickAccess(quickAccessItems.first());
    });
    WidgetUtils::addActionShortcut(quickAccessAct,
                                   coreConfig.getShortcut(CoreConfig::Shortcut::QuickAccess));
    toolBtn->addAction(quickAccessAct);
    toolBtn->setDefaultAction(quickAccessAct);

    auto btnMenu = WidgetsFactory::createMenu(tb);
    toolBtn->setMenu(btnMenu);

    MainWindow2::connect(btnMenu, &QMenu::aboutToShow, btnMenu,
                         [this, btnMenu]() { updateQuickAccessMenu(btnMenu); });
    MainWindow2::connect(btnMenu, &QMenu::triggered, btnMenu, [this](QAction *p_act) {
      if (!p_act || !p_act->data().isValid()) {
        return;
      }

      const auto index = p_act->data().toInt();
      const auto &items = m_services.get<ConfigMgr2>()->getSessionConfig().getQuickAccessItems();
      if (index < 0 || index >= items.size()) {
        return;
      }

      activateQuickAccess(items[index]);
    });
    tb->addWidget(toolBtn);
  }
  // Export.
  {
    auto toolBtn = WidgetsFactory::createToolButton(tb);
    // No drop-down menu on this button; createToolButton defaults to
    // MenuButtonPopup which would otherwise draw a spurious menu-arrow section.
    toolBtn->setPopupMode(QToolButton::DelayedPopup);
    toolBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    const auto text = MainWindow2::tr("Export");
    auto exportAct = new QAction(text, toolBtn);
    setActionIcon(exportAct, QStringLiteral("export.svg"));
    MainWindow2::connect(exportAct, &QAction::triggered, m_mainWindow,
                         [this]() { emit m_mainWindow->exportRequested(); });
    WidgetUtils::addActionShortcut(exportAct, coreConfig.getShortcut(CoreConfig::Shortcut::Export));
    toolBtn->addAction(exportAct);
    toolBtn->setDefaultAction(exportAct);
    tb->addWidget(toolBtn);
  }

  // Home dashboard.
  {
    auto toolBtn = WidgetsFactory::createToolButton(tb);
    // No drop-down menu on this button; createToolButton defaults to
    // MenuButtonPopup which would otherwise draw a spurious menu-arrow section.
    toolBtn->setPopupMode(QToolButton::DelayedPopup);
    toolBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    const auto text = MainWindow2::tr("Home");
    auto homeAct = new QAction(text, toolBtn);
    setActionIcon(homeAct, QStringLiteral("home_dashboard.svg"));
    MainWindow2::connect(homeAct, &QAction::triggered, m_mainWindow, [this]() {
      auto *controller = m_mainWindow->getViewArea()->getController();
      controller->openVxUrl(QUrl(QStringLiteral("vx://home")));
    });
    toolBtn->addAction(homeAct);
    toolBtn->setDefaultAction(homeAct);
    tb->addWidget(toolBtn);
  }

  return tb;
}

QToolBar *ToolBarHelper2::setupSettingsToolBar(QToolBar *p_toolBar) {
  auto tb = p_toolBar;
  if (!tb) {
    tb = createToolBar(MainWindow2::tr("Settings"), "SettingsToolBar");
  }

  setupViewButton(tb);

  setupSettingsButton(tb);

  setupNotificationButton(tb);

  return tb;
}

QIcon ToolBarHelper2::generateIcon(const QString &p_iconName) {
  auto *themeService = m_services.get<ThemeService>();
  const auto fg = themeService->paletteColor(c_fgPalette);
  const auto disabledFg = themeService->paletteColor(c_disabledPalette);

  QVector<IconUtils::OverriddenColor> colors;
  colors.push_back(IconUtils::OverriddenColor(fg, QIcon::Normal));
  colors.push_back(IconUtils::OverriddenColor(disabledFg, QIcon::Disabled));

  auto iconFile = themeService->getIconFile(p_iconName);
  return IconUtils::fetchIcon(iconFile, colors);
}

QIcon ToolBarHelper2::generateDangerousIcon(const QString &p_iconName) {
  auto *themeService = m_services.get<ThemeService>();
  const auto fg = themeService->paletteColor(c_fgPalette);
  const auto disabledFg = themeService->paletteColor(c_disabledPalette);
  const auto dangerousFg = themeService->paletteColor(c_dangerousPalette);

  QVector<IconUtils::OverriddenColor> colors;
  colors.push_back(IconUtils::OverriddenColor(fg, QIcon::Normal));
  colors.push_back(IconUtils::OverriddenColor(disabledFg, QIcon::Disabled));
  colors.push_back(IconUtils::OverriddenColor(dangerousFg, QIcon::Active));

  auto iconFile = themeService->getIconFile(p_iconName);
  return IconUtils::fetchIcon(iconFile, colors);
}

void ToolBarHelper2::setupToolBars() {
  setupFileToolBar(nullptr);
  setupUnitedEntry(nullptr);
  setupSettingsToolBar(nullptr);
}

void ToolBarHelper2::setupToolBars(QToolBar *p_toolBar) {
  p_toolBar->setObjectName(QStringLiteral("UnifiedToolBar"));
  p_toolBar->setMovable(false);

  setupFileToolBar(p_toolBar);
  setupUnitedEntry(p_toolBar);
  setupSettingsToolBar(p_toolBar);
}

void ToolBarHelper2::setupUnitedEntry(QToolBar *p_toolBar) {
  auto tb = p_toolBar;
  if (!tb) {
    tb = createToolBar(MainWindow2::tr("United Entry"), "UnitedEntryToolBar");
  }

  // Create the UnitedEntryMgr controller.
  m_unitedEntryMgr = new UnitedEntryMgr(m_services, this);
  m_unitedEntryMgr->init();

  // Create the UnitedEntry toolbar widget.
  m_unitedEntry = new UnitedEntry(m_services, m_unitedEntryMgr, tb->iconSize(), tb);

  // Add the UnitedEntry widget right after the file toolbar (Home button).
  tb->addWidget(m_unitedEntry);

  // Right spacer pushes the following toolbars to the far right.
  addSpacer(tb);

  // Create activation action (Ctrl+G,G shortcut).
  auto *activateAct = m_unitedEntry->getActivateAction();
  m_mainWindow->addAction(activateAct);
}

void ToolBarHelper2::addSpacer(QToolBar *p_toolBar) {
  auto spacer = new QWidget(p_toolBar);
  spacer->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);
  auto act = p_toolBar->addWidget(spacer);
  act->setEnabled(false);
}

void ToolBarHelper2::updateQuickAccessMenu(QMenu *p_menu) {
  p_menu->clear();
  auto &sessionConfig = m_services.get<ConfigMgr2>()->getSessionConfig();

  const auto &quickAccessItems = sessionConfig.getQuickAccessItems();
  if (quickAccessItems.isEmpty()) {
    auto act = p_menu->addAction(MainWindow2::tr("Quick Access Not Set"));
    act->setEnabled(false);
  } else {
    const auto *snippetSvc = m_services.get<SnippetCoreService>();
    for (int i = 0; i < quickAccessItems.size(); ++i) {
      const auto &item = quickAccessItems[i];
      const QString resolvedPath =
          item.m_uuid.isEmpty() ? resolveQuickAccessPath(snippetSvc, item.m_path) : item.m_path;
      const QString displayPath = resolvedPath.isEmpty() ? item.m_path : resolvedPath;
      QString displayName = PathUtils::fileName(displayPath);
      QString displayFullName = displayPath + quickAccessModeSuffix(item.m_openMode);

      auto act = p_menu->addAction(displayName);
      act->setToolTip(displayFullName);
      act->setData(i);
    }
  }

  p_menu->addSeparator();

  auto newAct = p_menu->addAction(MainWindow2::tr("New Quick Access"));
  QAction::connect(newAct, &QAction::triggered, p_menu, [this]() {
    auto &sessionConfig = m_services.get<ConfigMgr2>()->getSessionConfig();
    NewQuickAccessItemDialog dialog(m_services, m_mainWindow);
    if (dialog.exec() == QDialog::Accepted) {
      auto items = sessionConfig.getQuickAccessItems();
      items.append(dialog.getItem());
      sessionConfig.setQuickAccessItems(items);
    }
  });
}

void ToolBarHelper2::setupThemesMenu(QMenu *p_menu) {
  auto *menu = p_menu->addMenu(MainWindow2::tr("Themes"));
  setActionIcon(menu->menuAction(), QStringLiteral("theme_switcher.svg"));

  MainWindow2::connect(menu, &QMenu::aboutToShow, menu, [this, menu]() {
    menu->clear();

    auto *themeService = m_services.get<ThemeService>();
    if (!themeService) {
      return;
    }

    const auto &themes = themeService->getAllThemes();
    const auto currentName = themeService->getCurrentTheme().name();

    for (const auto &info : themes) {
      auto *themeAct = menu->addAction(info.m_displayName);
      themeAct->setCheckable(true);
      themeAct->setChecked(info.m_name == currentName);
      themeAct->setData(info.m_name);
    }
  });

  MainWindow2::connect(menu, &QMenu::triggered, menu, [this](QAction *p_act) {
    if (!p_act || !p_act->data().isValid()) {
      return;
    }

    const auto themeName = p_act->data().toString();

    auto *themeService = m_services.get<ThemeService>();
    if (!themeService) {
      return;
    }

    // Skip if already the current theme.
    if (themeName == themeService->getCurrentTheme().name()) {
      return;
    }

    // Persist the choice.
    m_services.get<ConfigMgr2>()->getCoreConfig().setTheme(themeName);

    // Apply the theme.
    themeService->switchTheme(themeName);
  });
}

void ToolBarHelper2::setupNotificationButton(QToolBar *p_toolBar) {
  m_notificationButton = new NotificationButton2(m_services, p_toolBar->iconSize(), p_toolBar);
  p_toolBar->addWidget(m_notificationButton);
}

NotificationButton2 *ToolBarHelper2::notificationButton() const { return m_notificationButton; }

void ToolBarHelper2::setupViewButton(QToolBar *p_toolBar) {
  const auto &coreConfig = m_services.get<ConfigMgr2>()->getCoreConfig();

  auto *menu = WidgetsFactory::createMenu(p_toolBar);
  auto *viewAct = p_toolBar->addAction(MainWindow2::tr("View"));
  setActionIcon(viewAct, QStringLiteral("view.svg"));
  viewAct->setMenu(menu);
  auto *btn = qobject_cast<QToolButton *>(p_toolBar->widgetForAction(viewAct));
  btn->setPopupMode(QToolButton::InstantPopup);
  btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
  btn->setAutoRaise(true);
  btn->setProperty("NoMenuIndicator", true);

  auto *expandAct = menu->addAction(MainWindow2::tr("Expand Content Area"));
  setActionIcon(expandAct, QStringLiteral("expand.svg"));
  WidgetUtils::addActionShortcut(expandAct,
                                 coreConfig.getShortcut(CoreConfig::Shortcut::ExpandContentArea));
  expandAct->setCheckable(true);
  MainWindow2::connect(expandAct, &QAction::triggered, m_mainWindow,
                       &MainWindow2::setContentAreaExpanded);
  MainWindow2::connect(m_mainWindow, &MainWindow2::layoutChanged, expandAct, [expandAct, this]() {
    expandAct->setChecked(m_mainWindow->isContentAreaExpanded());
  });
  m_mainWindow->addAction(expandAct);

  {
    auto fullScreenAct = new FullScreenToggleAction(
        m_mainWindow, generateIcon(QStringLiteral("fullscreen.svg")), menu);
    m_trackedIcons.append({fullScreenAct, QStringLiteral("fullscreen.svg"), false});
    const auto shortcut = coreConfig.getShortcut(CoreConfig::Shortcut::FullScreen);
    WidgetUtils::addActionShortcut(fullScreenAct, shortcut);
    MainWindow2::connect(fullScreenAct, &FullScreenToggleAction::fullScreenToggled, m_mainWindow,
                         [shortcut, this](bool p_fullScreen) {
                           // TODO: showTips not yet available in MainWindow2
                           Q_UNUSED(p_fullScreen);
                           Q_UNUSED(shortcut);
                         });
    menu->addAction(fullScreenAct);
  }

  auto stayOnTopAct =
      menu->addAction(MainWindow2::tr("Stay on Top"), m_mainWindow, &MainWindow2::setStayOnTop);
  setActionIcon(stayOnTopAct, QStringLiteral("stay_on_top.svg"));
  stayOnTopAct->setCheckable(true);
  WidgetUtils::addActionShortcut(stayOnTopAct,
                                 coreConfig.getShortcut(CoreConfig::Shortcut::StayOnTop));

  menu->addSeparator();

  {
    // Windows list.
    auto subMenu = menu->addMenu(MainWindow2::tr("Windows List"));
    for (auto dock : m_mainWindow->getDocks()) {
      if (!dock) {
        continue;
      }
      // @act is owned by the QDockWidget.
      auto act = dock->toggleViewAction();
      auto actWrapper = subMenu->addAction(act->text());
      actWrapper->setCheckable(act->isCheckable());
      actWrapper->setChecked(act->isChecked());
      actWrapper->setEnabled(act->isEnabled());
      MainWindow2::connect(act, &QAction::changed, actWrapper, [act, actWrapper]() {
        actWrapper->setText(act->text());
        actWrapper->setEnabled(act->isEnabled());
      });
      MainWindow2::connect(act, &QAction::toggled, actWrapper, [actWrapper](bool checked) {
        if (actWrapper->isChecked() != checked) {
          actWrapper->setChecked(checked);
        }
      });
      MainWindow2::connect(actWrapper, &QAction::triggered, act, [act]() { act->trigger(); });
    }
  }
}

void ToolBarHelper2::setupSettingsButton(QToolBar *p_toolBar) {
  const auto &coreConfig = m_services.get<ConfigMgr2>()->getCoreConfig();

  auto *menu = WidgetsFactory::createMenu(p_toolBar);
  auto *menuAct = p_toolBar->addAction(MainWindow2::tr("Settings"));
  setActionIcon(menuAct, QStringLiteral("settings.svg"));
  menuAct->setMenu(menu);
  auto *btn = qobject_cast<QToolButton *>(p_toolBar->widgetForAction(menuAct));
  btn->setPopupMode(QToolButton::InstantPopup);
  btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
  btn->setAutoRaise(true);
  btn->setProperty("NoMenuIndicator", true);

  auto *settingsAct = menu->addAction(MainWindow2::tr("Settings"));
  settingsAct->setMenuRole(QAction::NoRole);
  setActionIcon(settingsAct, QStringLiteral("settings.svg"));
  QAction::connect(settingsAct, &QAction::triggered, [this]() {
    auto *content = new SettingsWidget(m_services, m_mainWindow);
    auto *controller = m_mainWindow->getViewArea()->getController();
    controller->openWidgetContent(content);
  });
  WidgetUtils::addActionShortcut(settingsAct,
                                 coreConfig.getShortcut(CoreConfig::Shortcut::Settings));
  m_mainWindow->addAction(settingsAct);

  setupThemesMenu(menu);
  menu->addSeparator();

  auto *lockAll = menu->addAction(MainWindow2::tr("Lock All"));
  lockAll->setObjectName(QStringLiteral("lockAllProtectedNotes"));
  connect(lockAll, &QAction::triggered, m_mainWindow, &MainWindow2::lockAllProtectedNotes);
  menu->addSeparator();

  menu->addAction(MainWindow2::tr("Open Configuration Folder"), menu, [this]() {
    auto folderPath =
        m_services.get<ConfigMgr2>()->getConfigDataFolder(ConfigMgr2::ConfigDataType::Main);
    WidgetUtils::openUrlByDesktop(QUrl::fromLocalFile(folderPath), m_services.get<ConfigMgr2>(),
                                  m_mainWindow);
  });

  menu->addAction(MainWindow2::tr("Reset Main Window Layout"), menu,
                  [this]() { m_mainWindow->resetStateAndGeometry(); });

  menu->addAction(MainWindow2::tr("View Logs"), menu, [this]() {
    const auto file = m_services.get<ConfigMgr2>()->getLogFile();
    if (QFileInfo::exists(file)) {
      auto *bufferSvc = m_services.get<BufferService>();
      if (bufferSvc) {
        NodeIdentifier nodeId;
        nodeId.relativePath = file;
        FileOpenSettings settings;
        settings.m_readOnly = true;
        settings.m_mode = ViewWindowMode::Read;
        bufferSvc->openBuffer(nodeId, settings);
      }
    } else {
      MessageBoxHelper::notify(MessageBoxHelper::Type::Information,
                               MainWindow2::tr("No log file found."), m_mainWindow);
    }
  });

  menu->addSeparator();

  const auto openDoc = [this](const QString &p_baseName) {
    const auto file = DocsUtils::getDocFile(p_baseName);
    if (file.isEmpty()) {
      MessageBoxHelper::notify(MessageBoxHelper::Type::Information,
                               MainWindow2::tr("Documentation file not found: %1").arg(p_baseName),
                               m_mainWindow);
      return;
    }

    NodeIdentifier nodeId;
    nodeId.relativePath = file;
    FileOpenSettings settings;
    settings.m_readOnly = true;
    settings.m_mode = ViewWindowMode::Read;
    settings.m_forceMode = true;
    m_services.get<BufferService>()->openBuffer(nodeId, settings);
  };
  menu->addAction(MainWindow2::tr("Shortcuts Help"), menu,
                  [openDoc]() { openDoc(QStringLiteral("shortcuts.md")); });
  menu->addAction(MainWindow2::tr("Markdown Guide"), menu,
                  [openDoc]() { openDoc(QStringLiteral("markdown_guide.md")); });
  menu->addAction(MainWindow2::tr("2026 Year in Review"), menu,
                  [this]() { m_mainWindow->openYearInReviewReport(2026, false, false); });

  menu->addSeparator();

  menu->addAction(MainWindow2::tr("About"), menu, [this]() {
    auto info = MainWindow2::tr("<h3>%1</h3><h4>%2</h4>")
                    .arg(qApp->applicationDisplayName().toHtmlEscaped(),
                         qApp->applicationVersion().toHtmlEscaped());
    const auto text = MainWindow2::tr(
        "A pleasant note-taking platform, focusing on native experience, open source since 2016.");
    QMessageBox::about(m_mainWindow, MainWindow2::tr("About"), info + text);
  });

  menu->addAction(MainWindow2::tr("Check for Updates"), menu,
                  [this]() { m_mainWindow->checkForUpdates(); });

  menu->addAction(MainWindow2::tr("Restart"), menu, [this]() { m_mainWindow->restart(); });

  auto quitAct =
      menu->addAction(MainWindow2::tr("Quit"), menu, [this]() { m_mainWindow->close(); });
  quitAct->setMenuRole(QAction::QuitRole);
  WidgetUtils::addActionShortcut(quitAct, coreConfig.getShortcut(CoreConfig::Shortcut::Quit));
}

UnitedEntryMgr *ToolBarHelper2::unitedEntryMgr() const { return m_unitedEntryMgr; }

void ToolBarHelper2::setActionIcon(QAction *p_action, const QString &p_iconName) {
  p_action->setIcon(generateIcon(p_iconName));
  m_trackedIcons.append({p_action, p_iconName, false});
}

void ToolBarHelper2::setDangerousActionIcon(QAction *p_action, const QString &p_iconName) {
  p_action->setIcon(generateDangerousIcon(p_iconName));
  m_trackedIcons.append({p_action, p_iconName, true});
}

void ToolBarHelper2::refreshIcons() {
  for (auto &tracked : m_trackedIcons) {
    // The action may have been destroyed with its owning widget tree.
    if (!tracked.m_action) {
      continue;
    }
    if (tracked.m_isDangerous) {
      tracked.m_action->setIcon(generateDangerousIcon(tracked.m_iconName));
    } else {
      tracked.m_action->setIcon(generateIcon(tracked.m_iconName));
    }
  }
}

void ToolBarHelper2::setMutationActionsEnabled(bool p_enabled) {
  if (m_newNoteAct) {
    m_newNoteAct->setEnabled(p_enabled);
  }
  if (m_newQuickNoteAct) {
    m_newQuickNoteAct->setEnabled(p_enabled);
  }
  if (m_newFolderAct) {
    m_newFolderAct->setEnabled(p_enabled);
  }
  if (m_importFileAct) {
    m_importFileAct->setEnabled(p_enabled);
  }
  if (m_importFolderAct) {
    m_importFolderAct->setEnabled(p_enabled);
  }
}

void ToolBarHelper2::activateQuickAccess(const SessionConfig::QuickAccessItem &p_item) {
  FileOpenSettings settings;
  settings.m_mode = resolveOpenMode(p_item.m_openMode);
  settings.m_forceMode = p_item.m_openMode != QuickAccessOpenMode::Default;

  // UUID-first: try to open by UUID if available.
  if (!p_item.m_uuid.isEmpty()) {
    auto *bufferSvc = m_services.get<BufferService>();
    Buffer2 buf = bufferSvc->openBufferByNodeId(p_item.m_uuid, settings);
    if (buf.isValid()) {
      return;
    }
    // UUID resolution failed — fall through to path-based logic.
    qDebug() << "UUID resolution failed for" << p_item.m_uuid << ", falling back to path";
  }

  activateQuickAccessFilePath(p_item.m_path, settings);
}

void ToolBarHelper2::activateQuickAccessFilePath(const QString &p_file,
                                                 const FileOpenSettings &p_settings) {
  auto *bufferSvc = m_services.get<BufferService>();
  if (!bufferSvc) {
    return;
  }

  const QString resolvedPath = resolveQuickAccessPath(m_services.get<SnippetCoreService>(), p_file);
  if (resolvedPath.isEmpty()) {
    return;
  }

  NodeIdentifier nodeId;
  nodeId.relativePath = resolvedPath;
  bufferSvc->openBuffer(nodeId, p_settings);
}
