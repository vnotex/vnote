#ifndef ADDTHEMEDIALOG_H
#define ADDTHEMEDIALOG_H

#include "../scrolldialog.h"

#include <core/services/themepackageservice.h>

class QComboBox;
class QLineEdit;
class QRadioButton;
class QStackedWidget;

namespace vnotex {

class LocationInputWithBrowseButton;
class ThemeController;

class AddThemeDialog : public ScrollDialog {
  Q_OBJECT

public:
  explicit AddThemeDialog(ThemeController *p_controller, QWidget *p_parent = nullptr);

  bool isRemote() const;

  ThemePackageService::RemoteSource remoteSource() const;

  QString locationOrRepo() const;

protected:
  void acceptedButtonClicked() Q_DECL_OVERRIDE;

private:
  void setupUI();

  void updateInputMode();

  bool validateInputs();

  ThemeController *m_controller = nullptr;

  QRadioButton *m_localRadio = nullptr;
  QRadioButton *m_remoteRadio = nullptr;
  QComboBox *m_sourceComboBox = nullptr;
  QStackedWidget *m_urlStack = nullptr;
  LocationInputWithBrowseButton *m_localLocationInput = nullptr;
  QLineEdit *m_remoteRepoLineEdit = nullptr;
};

} // namespace vnotex

#endif // ADDTHEMEDIALOG_H
