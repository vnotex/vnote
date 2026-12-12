#include "openvnote3notebookdialog2.h"

#include <QApplication>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProgressDialog>

#include <controllers/openvnote3notebookcontroller.h>
#include <core/servicelocator.h>
#include <utils/pathutils.h>

#include "../locationinputwithbrowsebutton.h"

using namespace vnotex;

OpenVNote3NotebookDialog2::OpenVNote3NotebookDialog2(ServiceLocator &p_services, QWidget *p_parent)
    : ScrollDialog(p_parent), m_services(p_services) {
  m_controller = new OpenVNote3NotebookController(m_services, this);

  setupUI();
}

OpenVNote3NotebookDialog2::~OpenVNote3NotebookDialog2() = default;

void OpenVNote3NotebookDialog2::setupUI() {
  auto *mainWidget = new QWidget(this);
  auto *layout = new QFormLayout(mainWidget);

  m_sourceInput = new LocationInputWithBrowseButton(mainWidget);
  m_sourceInput->setBrowseType(LocationInputWithBrowseButton::Folder, tr("Select Source Folder"));
  m_sourceInput->setPlaceholderText(tr("Select the VNote3 notebook root folder"));
  layout->addRow(tr("Source folder"), m_sourceInput);

  m_destinationInput = new LocationInputWithBrowseButton(mainWidget);
  m_destinationInput->setBrowseType(LocationInputWithBrowseButton::Folder,
                                    tr("Select Destination Folder"));
  m_destinationInput->setPlaceholderText(tr("Select the destination root folder"));
  layout->addRow(tr("Destination folder"), m_destinationInput);

  m_nameTitleLabel = new QLabel(tr("Notebook name"), mainWidget);
  m_nameLabel = new QLabel(mainWidget);
  m_nameTitleLabel->hide();
  m_nameLabel->hide();
  layout->addRow(m_nameTitleLabel, m_nameLabel);

  m_descriptionTitleLabel = new QLabel(tr("Description"), mainWidget);
  m_descriptionLabel = new QLabel(mainWidget);
  m_descriptionLabel->setWordWrap(true);
  m_descriptionTitleLabel->hide();
  m_descriptionLabel->hide();
  layout->addRow(m_descriptionTitleLabel, m_descriptionLabel);

  m_confirmCheckBox =
      new QCheckBox(tr("I understand this will copy the notebook to the destination folder.\n"
                       "The legacy notebook would be kept for data backup."),
                    mainWidget);
  layout->addRow(QString(), m_confirmCheckBox);

  setCentralWidget(mainWidget);

  setDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  setButtonEnabled(QDialogButtonBox::Ok, false);

  setWindowTitle(tr("Open V3 Notebook"));

  // Track manual edits to destination.
  connect(m_destinationInput, &LocationInputWithBrowseButton::textChanged, this, [this]() {
    if (!m_suppressDestinationTracking) {
      m_destinationManuallyEdited = true;
    }
  });

  // Reactive validation on all inputs.
  connect(m_sourceInput, &LocationInputWithBrowseButton::textChanged, this,
          &OpenVNote3NotebookDialog2::validateInputs);
  connect(m_destinationInput, &LocationInputWithBrowseButton::textChanged, this,
          &OpenVNote3NotebookDialog2::validateInputs);
  connect(m_confirmCheckBox, &QCheckBox::toggled, this, &OpenVNote3NotebookDialog2::validateInputs);
}

void OpenVNote3NotebookDialog2::validateInputs() {
  auto sourcePath = m_sourceInput->text().trimmed();

  // Empty source: reset everything.
  if (sourcePath.isEmpty()) {
    m_nameTitleLabel->hide();
    m_nameLabel->hide();
    m_descriptionTitleLabel->hide();
    m_descriptionLabel->hide();
    setInformationText(QString(), InformationLevel::Info);
    setButtonEnabled(QDialogButtonBox::Ok, false);
    return;
  }

  // Inspect source.
  const bool expandSource = !m_sourceInput->isLiteralPath();
  auto inspection = m_controller->inspectSourceRootFolder(sourcePath, expandSource);
  if (!inspection.valid) {
    m_nameTitleLabel->hide();
    m_nameLabel->hide();
    m_descriptionTitleLabel->hide();
    m_descriptionLabel->hide();
    setInformationText(inspection.errorMessage, InformationLevel::Error);
    setButtonEnabled(QDialogButtonBox::Ok, false);
    return;
  }

  // Show metadata.
  m_nameTitleLabel->show();
  m_nameLabel->setText(inspection.notebookName);
  m_nameLabel->show();

  if (inspection.notebookDescription.isEmpty()) {
    m_descriptionTitleLabel->hide();
    m_descriptionLabel->hide();
  } else {
    m_descriptionTitleLabel->show();
    m_descriptionLabel->setText(inspection.notebookDescription);
    m_descriptionLabel->show();
  }

  // Content height changed — resize dialog to fit new fields.
  resizeToHideScrollBarLater(true, false);

  // Auto-fill destination if user hasn't manually edited it (tracks source changes).
  if (!m_destinationManuallyEdited) {
    QString resolvedSource = sourcePath;
    if (expandSource) {
      QString unresolvedVar;
      const QString expanded = PathUtils::expandPath(sourcePath, &unresolvedVar);
      if (unresolvedVar.isEmpty() && !expanded.isEmpty()) {
        resolvedSource = expanded;
      }
    }
    resolvedSource = QDir::cleanPath(resolvedSource);
    while (resolvedSource.size() > 1 && resolvedSource.endsWith(QLatin1Char('/'))) {
      resolvedSource.chop(1);
    }
    m_suppressDestinationTracking = true;
    m_destinationInput->setText(resolvedSource + QStringLiteral("-v4"), true);
    m_suppressDestinationTracking = false;
  }

  // Validate destination.
  auto destinationPath = m_destinationInput->text().trimmed();
  if (destinationPath.isEmpty()) {
    setInformationText(tr("Enter a destination folder."), InformationLevel::Info);
    setButtonEnabled(QDialogButtonBox::Ok, false);
    return;
  }

  const bool expandDest = !m_destinationInput->isLiteralPath();
  auto destResult = m_controller->validateDestinationRootFolder(sourcePath, destinationPath,
                                                                expandSource, expandDest);
  if (!destResult.valid) {
    setInformationText(destResult.message, InformationLevel::Error);
    setButtonEnabled(QDialogButtonBox::Ok, false);
    return;
  }

  // Checkbox gate.
  if (!m_confirmCheckBox->isChecked()) {
    setInformationText(QString(), InformationLevel::Info);
    setButtonEnabled(QDialogButtonBox::Ok, false);
    return;
  }

  // All valid.
  setInformationText(QString(), InformationLevel::Info);
  setButtonEnabled(QDialogButtonBox::Ok, true);
}

void OpenVNote3NotebookDialog2::acceptedButtonClicked() {
  OpenVNote3NotebookInput input;
  input.sourceRootFolderPath = m_sourceInput->text().trimmed();
  input.destinationRootFolderPath = m_destinationInput->text().trimmed();
  input.expandSourcePath = !m_sourceInput->isLiteralPath();
  input.expandDestinationPath = !m_destinationInput->isLiteralPath();
  input.confirmedConversion = m_confirmCheckBox->isChecked();

  QProgressDialog progress(tr("Converting notebook..."), QString(), 0, 0, this);
  progress.setWindowModality(Qt::WindowModal);
  progress.setMinimumDuration(0);
  progress.show();
  QCoreApplication::processEvents();

  connect(m_controller, &OpenVNote3NotebookController::progressUpdated, this,
          [&progress](int p_val, int p_maximum, const QString &p_message) {
            progress.setMaximum(p_maximum);
            progress.setValue(p_val);
            progress.setLabelText(p_message);
            QCoreApplication::processEvents();
          });

  auto result = m_controller->convertAndOpen(input);
  progress.close();

  // The conversion writes the destination notebook before the open is attempted, so its
  // warnings are relevant on both outcomes.
  if (!result.warnings.isEmpty()) {
    QMessageBox box(QMessageBox::Information, tr("Conversion Completed"),
                    tr("The notebook was converted with %n note(s) about degraded items.", nullptr,
                       result.warnings.size()),
                    QMessageBox::Ok, this);
    box.setInformativeText(
        tr("Some items were degraded or skipped. Review the details before removing the "
           "original VNote3 notebook."));
    box.setDetailedText(result.warnings.join(QLatin1Char('\n')));
    box.exec();
  }

  if (result.success) {
    m_openedNotebookId = result.notebookId;
    accept();
  } else {
    setInformationText(result.errorMessage, InformationLevel::Error);
  }
}

QString OpenVNote3NotebookDialog2::getOpenedNotebookId() const { return m_openedNotebookId; }
