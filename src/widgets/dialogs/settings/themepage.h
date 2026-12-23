#ifndef THEMEPAGE_H
#define THEMEPAGE_H

#include "settingspage.h"

class QListWidget;
class QPushButton;
class QProgressDialog;

namespace vnotex {
class ThemeController;

class ThemePage : public SettingsPage {
  Q_OBJECT
public:
  explicit ThemePage(ServiceLocator &p_services, QWidget *p_parent = nullptr);

  ~ThemePage() override;

  QString title() const Q_DECL_OVERRIDE;

  QString slug() const Q_DECL_OVERRIDE;

protected:
  void loadInternal() Q_DECL_OVERRIDE;

  bool saveInternal() Q_DECL_OVERRIDE;

private:
  void setupUI();

  void loadThemes(const QString &p_selectTheme = QString());

  void updateButtonsState();

  void showProgressDialog(const QString &p_title, const QString &p_label);

  void closeProgressDialog();

  void onAddThemeClicked();

  void onUpdateThemesClicked();
  void onDeleteThemeClicked();

  QString currentTheme() const;

  void applyThemePreview(const QString &p_themeName);

  void revertThemePreview();

  QWidget *findSettingsWidget();

  ThemeController *m_controller = nullptr;

  QPushButton *m_addBtn = nullptr;
  QPushButton *m_updateBtn = nullptr;
  QPushButton *m_refreshBtn = nullptr;
  QPushButton *m_deleteBtn = nullptr;

  QProgressDialog *m_progressDialog = nullptr;

  QListWidget *m_themeListWidget = nullptr;

  QString m_originalStyleSheet;

  bool m_previewActive = false;

  QWidget *m_settingsWidget = nullptr;
};
} // namespace vnotex

#endif // THEMEPAGE_H
