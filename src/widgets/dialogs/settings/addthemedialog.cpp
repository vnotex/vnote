#include "addthemedialog.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QRadioButton>
#include <QStackedWidget>

#include <controllers/themecontroller.h>
#include <widgets/locationinputwithbrowsebutton.h>
#include <widgets/widgetsfactory.h>

using namespace vnotex;

AddThemeDialog::AddThemeDialog(ThemeController *p_controller, QWidget *p_parent)
    : ScrollDialog(p_parent), m_controller(p_controller) {
  setupUI();
}

void AddThemeDialog::setupUI() {
  auto *widget = new QWidget(this);
  setCentralWidget(widget);

  auto *mainLayout = WidgetsFactory::createFormLayout(widget);

  // Row 1: Local / Remote radio buttons.
  {
    auto *typeWidget = new QWidget(widget);
    auto *typeLayout = new QHBoxLayout(typeWidget);
    typeLayout->setContentsMargins(0, 0, 0, 0);

    m_localRadio = WidgetsFactory::createRadioButton(tr("Local"), typeWidget);
    m_remoteRadio = WidgetsFactory::createRadioButton(tr("Remote"), typeWidget);
    m_localRadio->setChecked(true);

    auto *group = new QButtonGroup(typeWidget);
    group->addButton(m_localRadio);
    group->addButton(m_remoteRadio);

    typeLayout->addWidget(m_localRadio);
    typeLayout->addWidget(m_remoteRadio);
    typeLayout->addStretch();

    mainLayout->addRow(tr("Type"), typeWidget);

    connect(m_localRadio, &QRadioButton::toggled, this, &AddThemeDialog::updateInputMode);
    connect(m_remoteRadio, &QRadioButton::toggled, this, &AddThemeDialog::updateInputMode);
  }

  // Row 2: Source (Gitee / GitHub), enabled when Remote is checked.
  {
    m_sourceComboBox = WidgetsFactory::createComboBox(widget);
    m_sourceComboBox->addItem(tr("Gitee"),
                              static_cast<int>(ThemePackageService::RemoteSource::Gitee));
    m_sourceComboBox->addItem(tr("GitHub"),
                              static_cast<int>(ThemePackageService::RemoteSource::GitHub));
    mainLayout->addRow(tr("Source"), m_sourceComboBox);
  }

  // Row 3: URL (LocationInputWithBrowseButton for Local, QLineEdit for Remote).
  {
    m_urlStack = new QStackedWidget(widget);

    m_localLocationInput = new LocationInputWithBrowseButton(m_urlStack);
    m_localLocationInput->setBrowseType(LocationInputWithBrowseButton::BrowseType::Folder,
                                        tr("Select Theme Folder"));
    m_urlStack->addWidget(m_localLocationInput);

    m_remoteRepoLineEdit = WidgetsFactory::createLineEdit(m_urlStack);
    m_remoteRepoLineEdit->setPlaceholderText(tr("user/repo"));
    m_urlStack->addWidget(m_remoteRepoLineEdit);

    mainLayout->addRow(tr("URL"), m_urlStack);
  }

  setDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  setWindowTitle(tr("Add Theme"));

  updateInputMode();
}

void AddThemeDialog::updateInputMode() {
  const bool remote = isRemote();
  m_sourceComboBox->setEnabled(remote);
  m_urlStack->setCurrentIndex(remote ? 1 : 0);
  setInformationText(QString());
}

bool AddThemeDialog::isRemote() const { return m_remoteRadio && m_remoteRadio->isChecked(); }

ThemePackageService::RemoteSource AddThemeDialog::remoteSource() const {
  return static_cast<ThemePackageService::RemoteSource>(m_sourceComboBox->currentData().toInt());
}

QString AddThemeDialog::locationOrRepo() const {
  return isRemote() ? m_remoteRepoLineEdit->text().trimmed()
                    : m_localLocationInput->text().trimmed();
}

void AddThemeDialog::acceptedButtonClicked() {
  if (validateInputs()) {
    accept();
  }
}

bool AddThemeDialog::validateInputs() {
  QString error;
  const QString input = locationOrRepo();
  bool ok = false;
  if (isRemote()) {
    ok = m_controller ? m_controller->validateRemoteRepo(input, &error)
                      : ThemePackageService::parseRepoSpec(input, nullptr, nullptr);
    if (!ok && error.isEmpty()) {
      error = tr("Please enter a valid repository in \"user/repo\" format.");
    }
  } else {
    ok = m_controller ? m_controller->validateLocalFolder(input, &error) : !input.isEmpty();
    if (!ok && error.isEmpty()) {
      error = tr("Please specify a local theme folder.");
    }
  }

  if (!ok) {
    setInformationText(error, ScrollDialog::InformationLevel::Error);
    return false;
  }
  return true;
}
