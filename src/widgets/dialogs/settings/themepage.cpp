#include "themepage.h"

#include <QHBoxLayout>
#include <QListWidgetItem>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>

#include <controllers/themecontroller.h>
#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <utils/docsutils.h>
#include <utils/localeutils.h>
#include <utils/widgetutils.h>
#include <widgets/listwidget.h>
#include <widgets/messageboxhelper.h>
#include <widgets/propertydefs.h>
#include <widgets/settingswidget.h>

#include "addthemedialog.h"
#include "settingspagehelper.h"

using namespace vnotex;

ThemePage::ThemePage(ServiceLocator &p_services, QWidget *p_parent)
    : SettingsPage(p_services, p_parent) {
  m_controller = m_services.get<ThemeController>();
  setupUI();

  if (m_controller) {
    connect(m_controller, &ThemeController::busyChanged, this, &ThemePage::updateButtonsState);
    connect(m_controller, &ThemeController::operationProgress, this,
            [this](const QString &p_message, int p_done, int p_total) {
              if (!m_progressDialog) {
                return;
              }
              m_progressDialog->setLabelText(p_message);
              if (p_total > 0) {
                m_progressDialog->setRange(0, p_total);
                m_progressDialog->setValue(qBound(0, p_done, p_total));
              } else {
                m_progressDialog->setRange(0, 0);
              }
            });
    connect(m_controller, &ThemeController::themesListChanged, this, [this]() {
      loadThemes(currentTheme());
      if (m_previewActive) {
        const QString selected = currentTheme();
        if (selected.isEmpty() || selected == m_controller->currentThemeName()) {
          revertThemePreview();
        } else {
          applyThemePreview(selected);
        }
      }
    });
    connect(m_controller, &ThemeController::overwriteConfirmationRequested, this,
            [this](quint64 p_token, const QString &p_repo, const QStringList &p_collidingThemes) {
              closeProgressDialog();
              const int ret = MessageBoxHelper::questionYesNo(
                  MessageBoxHelper::Warning,
                  tr("Overwrite existing theme(s) from \"%1\"?").arg(p_repo),
                  tr("The following custom theme(s) already exist and will be replaced:\n%1")
                      .arg(p_collidingThemes.join(QStringLiteral(", "))),
                  QString(), this);
              m_controller->confirmRemoteOverwrite(p_token, ret == QMessageBox::Yes);
              // If a batch Update is still running after this confirmation (and
              // not immediately waiting on another confirmation), restore the
              // progress dialog so remaining repos show progress & Cancel.
              if (m_controller && m_controller->isBusy() &&
                  !m_controller->hasPendingRemoteConfirmation() && !m_progressDialog) {
                showProgressDialog(tr("Update Themes"), tr("Updating remote themes..."));
              }
            });
    connect(m_controller, &ThemeController::addRemoteThemeFinished, this,
            [this](const QStringList &p_installedThemes) {
              closeProgressDialog();
              const QString selectName =
                  p_installedThemes.isEmpty() ? currentTheme() : p_installedThemes.first();
              loadThemes(selectName);
              if (!p_installedThemes.isEmpty()) {
                applyThemePreview(selectName);
                pageIsChanged();
              }
              MessageBoxHelper::notify(
                  MessageBoxHelper::Information, tr("Theme installed successfully."),
                  tr("Installed theme(s): %1").arg(p_installedThemes.join(QStringLiteral(", "))),
                  QString(), this);
            });
    connect(m_controller, &ThemeController::addRemoteThemeFailed, this,
            [this](const QString &p_error) {
              closeProgressDialog();
              MessageBoxHelper::notify(MessageBoxHelper::Warning, tr("Failed to add theme."),
                                       p_error, QString(), this);
            });
    connect(m_controller, &ThemeController::updateRemoteThemesFinished, this,
            [this](const ThemeController::UpdateSummary &p_summary) {
              closeProgressDialog();
              if (p_summary.m_totalRepos == 0) {
                MessageBoxHelper::notify(MessageBoxHelper::Information,
                                         tr("No remote themes are configured."), this);
                return;
              }
              if (!p_summary.m_cancelled && p_summary.m_upToDateRepos == p_summary.m_totalRepos) {
                MessageBoxHelper::notify(MessageBoxHelper::Information,
                                         tr("Remote themes are already up to date."), this);
                return;
              }
              loadThemes(currentTheme());
              if (p_summary.m_cancelled) {
                return;
              }
              const QString title = tr("Updated %1 of %2 remote theme repository(ies).")
                                        .arg(p_summary.m_updatedRepos)
                                        .arg(p_summary.m_totalRepos);
              QString info;
              if (!p_summary.m_installedThemes.isEmpty()) {
                info = tr("Installed/updated themes: %1")
                           .arg(p_summary.m_installedThemes.join(QStringLiteral(", ")));
              }
              const QString details = p_summary.m_errors.join(QLatin1Char('\n'));
              MessageBoxHelper::notify(p_summary.m_errors.isEmpty() ? MessageBoxHelper::Information
                                                                    : MessageBoxHelper::Warning,
                                       title, info, details, this);
            });

    // If Settings was closed while a remote confirmation was pending and is now
    // reopened, replay the confirmation prompt so the operation never wedges.
    if (m_controller->hasPendingRemoteConfirmation()) {
      const auto pending = m_controller->pendingRemoteConfirmation();
      QMetaObject::invokeMethod(
          this,
          [this, pending]() {
            if (!m_controller || !m_controller->hasPendingRemoteConfirmation()) {
              return;
            }
            const int ret = MessageBoxHelper::questionYesNo(
                MessageBoxHelper::Warning,
                tr("Overwrite existing theme(s) from \"%1\"?").arg(pending.m_repo),
                tr("The following custom theme(s) already exist and will be replaced:\n%1")
                    .arg(pending.m_collidingThemes.join(QStringLiteral(", "))),
                QString(), this);
            m_controller->confirmRemoteOverwrite(pending.m_token, ret == QMessageBox::Yes);
          },
          Qt::QueuedConnection);
    }
  }
}

ThemePage::~ThemePage() {
  closeProgressDialog();
  revertThemePreview();
}

void ThemePage::setupUI() {
  auto *mainLayout = new QVBoxLayout(this);

  auto *cardLayout = SettingsPageHelper::addSection(mainLayout, tr("Theme"), QString(), this);

  // Buttons row: Add + Update + Delete + Refresh + Open Location + Browse Online Themes.
  {
    auto *buttonWidget = new QWidget(this);
    buttonWidget->setProperty(PropertyDefs::c_settingsContainer, true);
    auto *buttonLayout = new QHBoxLayout(buttonWidget);
    buttonLayout->setContentsMargins(16, 6, 16, 6);
    buttonLayout->addStretch();

    m_addBtn = new QPushButton(tr("Add"), this);
    buttonLayout->addWidget(m_addBtn);
    connect(m_addBtn, &QPushButton::clicked, this, &ThemePage::onAddThemeClicked);

    m_updateBtn = new QPushButton(tr("Update"), this);
    m_updateBtn->setToolTip(tr("Update configured remote themes and download missing ones"));
    buttonLayout->addWidget(m_updateBtn);
    connect(m_updateBtn, &QPushButton::clicked, this, &ThemePage::onUpdateThemesClicked);
    m_deleteBtn = new QPushButton(tr("Delete"), this);
    buttonLayout->addWidget(m_deleteBtn);
    connect(m_deleteBtn, &QPushButton::clicked, this, &ThemePage::onDeleteThemeClicked);

    m_refreshBtn = new QPushButton(tr("Refresh"), this);
    buttonLayout->addWidget(m_refreshBtn);
    connect(m_refreshBtn, &QPushButton::clicked, this, [this]() {
      if (m_controller) {
        m_controller->refreshThemes();
      }
    });

    auto *openLocationBtn = new QPushButton(tr("Open Location"), this);
    buttonLayout->addWidget(openLocationBtn);
    connect(openLocationBtn, &QPushButton::clicked, this, [this]() {
      if (m_controller) {
        const QString folderPath = m_controller->themeFolderPath(currentTheme());
        if (!folderPath.isEmpty()) {
          WidgetUtils::openUrlByDesktop(QUrl::fromLocalFile(folderPath),
                                        m_services.get<ConfigMgr2>(), this);
        }
      }
    });

    auto *browseOnlineBtn = new QPushButton(tr("Browse Online Themes"), this);
    buttonLayout->addWidget(browseOnlineBtn);
    connect(browseOnlineBtn, &QPushButton::clicked, this, [this]() {
      const QString localized =
          findLocalizedValue(DocsUtils::getUiLanguages(), [](const QString &p_locale) {
            return p_locale == QStringLiteral("zh")
                       ? QStringLiteral("https://docs.vnote.fun/zh/customization/awesome-themes/")
                       : QString();
          });
      const QString url =
          localized.isEmpty()
              ? QStringLiteral("https://docs.vnote.fun/customization/awesome-themes/")
              : localized;
      WidgetUtils::openUrlByDesktop(QUrl(url), m_services.get<ConfigMgr2>(), this);
    });

    cardLayout->addWidget(buttonWidget);
  }

  cardLayout->addWidget(SettingsPageHelper::createSeparator(this));

  // Theme list.
  {
    m_themeListWidget = new ListWidget(this);
    cardLayout->addWidget(m_themeListWidget);

    connect(m_themeListWidget, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem *p_current, QListWidgetItem *p_previous) {
              Q_UNUSED(p_previous);
              if (isLoading()) {
                return;
              }
              auto name = p_current ? p_current->data(Qt::UserRole).toString() : QString();
              if (!name.isEmpty()) {
                applyThemePreview(name);
              }
              updateButtonsState();
              pageIsChanged();
            });

    const QString label(tr("Theme"));
    addSearchItem(label, m_themeListWidget);
  }

  mainLayout->addStretch();
  updateButtonsState();
}

void ThemePage::loadInternal() {
  revertThemePreview();
  loadThemes();
  updateButtonsState();
}

bool ThemePage::saveInternal() {
  revertThemePreview();

  const auto theme = currentTheme();
  if (!theme.isEmpty() && m_controller) {
    m_controller->applyTheme(theme);
  }

  return true;
}

QString ThemePage::title() const { return tr("Theme"); }

QString ThemePage::slug() const { return QStringLiteral("theme"); }

void ThemePage::loadThemes(const QString &p_selectTheme) {
  if (!m_controller) {
    return;
  }

  const QSignalBlocker blocker(m_themeListWidget);
  const auto themes = m_controller->getAllThemes();

  m_themeListWidget->clear();
  for (const auto &info : themes) {
    auto *item = new QListWidgetItem(info.m_displayName, m_themeListWidget);
    item->setData(Qt::UserRole, info.m_name);
    item->setToolTip(info.m_folderPath);
  }

  // Preserve requested selection if present; otherwise select the active theme.
  const QString targetName =
      p_selectTheme.isEmpty() ? m_controller->currentThemeName() : p_selectTheme;
  bool found = false;
  for (int i = 0; i < m_themeListWidget->count(); ++i) {
    if (m_themeListWidget->item(i)->data(Qt::UserRole).toString() == targetName) {
      m_themeListWidget->setCurrentRow(i);
      found = true;
      break;
    }
  }

  if (!found && !p_selectTheme.isEmpty()) {
    const QString activeName = m_controller->currentThemeName();
    for (int i = 0; i < m_themeListWidget->count(); ++i) {
      if (m_themeListWidget->item(i)->data(Qt::UserRole).toString() == activeName) {
        m_themeListWidget->setCurrentRow(i);
        found = true;
        break;
      }
    }
  }

  if (!found && m_themeListWidget->count() > 0) {
    m_themeListWidget->setCurrentRow(0);
  }
  updateButtonsState();
}

void ThemePage::updateButtonsState() {
  const bool hasController = m_controller != nullptr;
  const bool busy = hasController && m_controller->isBusy();
  if (m_addBtn) {
    m_addBtn->setEnabled(hasController && !busy);
  }
  if (m_updateBtn) {
    m_updateBtn->setEnabled(hasController && !busy && m_controller->canUpdateTheme(currentTheme()));
  }
  if (m_deleteBtn) {
    m_deleteBtn->setEnabled(hasController && !busy && m_controller->canDeleteTheme(currentTheme()));
  }
  if (m_refreshBtn) {
    m_refreshBtn->setEnabled(hasController && !busy);
  }
}

void ThemePage::showProgressDialog(const QString &p_title, const QString &p_label) {
  closeProgressDialog();
  m_progressDialog = new QProgressDialog(p_label, tr("Cancel"), 0, 0, this);
  m_progressDialog->setWindowTitle(p_title);
  m_progressDialog->setWindowModality(Qt::WindowModal);
  m_progressDialog->setAutoClose(false);
  m_progressDialog->setAutoReset(false);
  m_progressDialog->setMinimumDuration(0);
  connect(m_progressDialog, &QProgressDialog::canceled, this, [this]() {
    if (m_controller) {
      m_controller->cancelActiveOperation();
    }
    closeProgressDialog();
  });
  m_progressDialog->show();
}

void ThemePage::closeProgressDialog() {
  if (!m_progressDialog) {
    return;
  }
  m_progressDialog->disconnect(this);
  m_progressDialog->hide();
  m_progressDialog->deleteLater();
  m_progressDialog = nullptr;
}

void ThemePage::onAddThemeClicked() {
  if (!m_controller || m_controller->isBusy()) {
    return;
  }

  AddThemeDialog dialog(m_controller, this);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }

  if (dialog.isRemote()) {
    const QString repo = dialog.locationOrRepo();
    if (m_controller->startAddRemoteTheme(dialog.remoteSource(), repo)) {
      showProgressDialog(tr("Add Theme"), tr("Downloading theme \"%1\"...").arg(repo));
    }
    return;
  }

  auto result = m_controller->addLocalTheme(dialog.locationOrRepo());
  if (result.m_status == ThemeController::LocalAddResult::Status::NeedsOverwriteConfirmation) {
    const int ret = MessageBoxHelper::questionYesNo(
        MessageBoxHelper::Warning, tr("Overwrite existing theme(s)?"),
        tr("The following custom theme(s) already exist and will be replaced:\n%1")
            .arg(result.m_collidingThemes.join(QStringLiteral(", "))),
        QString(), this);
    result =
        m_controller->confirmLocalOverwrite(result.m_confirmationToken, ret == QMessageBox::Yes);
    if (ret != QMessageBox::Yes) {
      return;
    }
  }

  if (result.m_status == ThemeController::LocalAddResult::Status::Success) {
    const QString selectName =
        result.m_installedThemes.isEmpty() ? currentTheme() : result.m_installedThemes.first();
    loadThemes(selectName);
    if (!result.m_installedThemes.isEmpty()) {
      applyThemePreview(selectName);
      pageIsChanged();
    }
    MessageBoxHelper::notify(
        MessageBoxHelper::Information,
        tr("Installed theme(s): %1").arg(result.m_installedThemes.join(QStringLiteral(", "))),
        this);
  } else {
    MessageBoxHelper::notify(MessageBoxHelper::Warning, tr("Failed to add theme."), result.m_error,
                             QString(), this);
  }
}

void ThemePage::onUpdateThemesClicked() {
  if (!m_controller || m_controller->isBusy()) {
    return;
  }
  const QString selected = currentTheme();
  if (m_controller->startUpdateTheme(selected) && m_controller->isBusy()) {
    showProgressDialog(tr("Update Themes"), tr("Updating remote themes..."));
  }
}

void ThemePage::onDeleteThemeClicked() {
  if (!m_controller || m_controller->isBusy()) {
    return;
  }
  const QString selected = currentTheme();
  const auto plan = m_controller->planDeleteTheme(selected);
  if (!plan.m_ok) {
    MessageBoxHelper::notify(MessageBoxHelper::Warning, tr("Cannot delete theme."), plan.m_error,
                             QString(), this);
    return;
  }

  QString info;
  if (plan.m_hasRemoteRepo) {
    info = tr("This will remove the remote repository \"%1\" from your configuration and delete "
              "the following theme(s):\n%2")
               .arg(plan.m_remoteRepo, plan.m_themesToDelete.join(QStringLiteral(", ")));
  } else {
    info = tr("This will permanently delete the theme folder \"%1\".").arg(selected);
  }

  const int ret = MessageBoxHelper::questionYesNo(
      MessageBoxHelper::Warning, tr("Delete theme \"%1\"?").arg(selected), info, QString(), this);
  if (ret != QMessageBox::Yes) {
    return;
  }

  const auto result = m_controller->deleteTheme(plan);
  if (!result.m_ok) {
    MessageBoxHelper::notify(MessageBoxHelper::Warning, tr("Failed to delete theme."),
                             result.m_error, QString(), this);
    return;
  }

  revertThemePreview();
  loadThemes(m_controller->currentThemeName());
}

QString ThemePage::currentTheme() const {
  auto *item = m_themeListWidget->currentItem();
  if (item) {
    return item->data(Qt::UserRole).toString();
  }
  return QString();
}

void ThemePage::applyThemePreview(const QString &p_themeName) {
  if (!m_controller) {
    return;
  }

  // Same-theme optimization: revert if selecting current theme.
  if (p_themeName == m_controller->currentThemeName()) {
    revertThemePreview();
    return;
  }

  // Find ancestor SettingsWidget (lazy-cached).
  if (!m_settingsWidget) {
    m_settingsWidget = findSettingsWidget();
  }
  if (!m_settingsWidget) {
    return;
  }

  // Capture original stylesheet on first preview.
  if (!m_previewActive) {
    m_originalStyleSheet = m_settingsWidget->styleSheet();
    m_previewActive = true;
  }

  bool loaded = false;
  const QString qss = m_controller->buildPreviewStyleSheet(p_themeName, &loaded);
  if (loaded) {
    m_settingsWidget->setStyleSheet(qss);
  }
}

void ThemePage::revertThemePreview() {
  if (!m_previewActive) {
    return;
  }
  if (m_settingsWidget) {
    m_settingsWidget->setStyleSheet(m_originalStyleSheet);
  }
  m_previewActive = false;
}

QWidget *ThemePage::findSettingsWidget() {
  QWidget *w = parentWidget();
  while (w) {
    if (qobject_cast<SettingsWidget *>(w)) {
      return w;
    }
    w = w->parentWidget();
  }
  return nullptr;
}
