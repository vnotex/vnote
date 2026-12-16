#include "updatedialog.h"

#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#include <utils/docsutils.h>
#include <widgets/editors/simplemarkdowneditor.h>

using namespace vnotex;

UpdateDialog::UpdateDialog(ServiceLocator &p_services, const UpdateInfo &p_info, QWidget *p_parent)
    : QDialog(p_parent), m_info(p_info) {
  setupUi(p_services);
}

void UpdateDialog::setupUi(ServiceLocator &p_services) {
  setWindowTitle(tr("Check for Updates"));
  setModal(true);

  auto *layout = new QVBoxLayout(this);

  m_headline = new QLabel(this);
  QFont headlineFont = m_headline->font();
  headlineFont.setBold(true);
  m_headline->setFont(headlineFont);
  layout->addWidget(m_headline);

  m_summary = new QLabel(this);
  m_summary->setWordWrap(true);
  m_summary->setTextInteractionFlags(Qt::TextBrowserInteraction);
  m_summary->setOpenExternalLinks(true);
  layout->addWidget(m_summary);

  const auto releaseNotes = m_info.updateAvailable
                                ? m_info.releaseNotes
                                : DocsUtils::getDocText(QStringLiteral("changes.md"));
  if (!releaseNotes.isEmpty()) {
    auto *notes = new SimpleMarkdownEditor(p_services, this);
    notes->setReadOnly(true);
    notes->setPlainText(releaseNotes);
    notes->setMinimumHeight(180);
    layout->addWidget(notes, 1);
  }

  m_status = new QLabel(this);
  m_status->setWordWrap(true);
  m_status->setVisible(false);
  layout->addWidget(m_status);

  auto *buttons = new QDialogButtonBox(this);
  m_releasePageButton = buttons->addButton(tr("Open Release Page"), QDialogButtonBox::AcceptRole);
  m_skipButton = buttons->addButton(tr("Skip This Version"), QDialogButtonBox::DestructiveRole);
  m_laterButton = buttons->addButton(tr("Later"), QDialogButtonBox::RejectRole);
  layout->addWidget(buttons);

  connect(m_laterButton, &QPushButton::clicked, this, &QDialog::reject);
  connect(m_skipButton, &QPushButton::clicked, this, [this]() {
    emit skipRequested(m_info.latestVersion);
    reject();
  });

  if (!m_info.updateAvailable) {
    m_headline->setText(tr("VNote is up to date."));
    m_summary->setText(tr("You are running version %1.").arg(m_info.currentVersion));
    m_releasePageButton->setVisible(false);
    m_skipButton->setVisible(false);
    m_laterButton->setText(tr("Close"));
    resize(releaseNotes.isEmpty() ? QSize(420, 160) : QSize(560, 460));
    return;
  }

  m_headline->setText(tr("VNote %1 is available.").arg(m_info.latestVersion));
  m_summary->setText(tr("You are running version %1. Open the release page to download the new "
                        "version and install it yourself.")
                         .arg(m_info.currentVersion));

#if defined(Q_OS_WIN) && defined(Q_PROCESSOR_X86_64) && QT_POINTER_SIZE == 8
  m_summary->setText(m_summary->text() + QStringLiteral("\n\n") +
                     tr("Update Now downloads the update, then closes and reopens VNote."));
  auto *updateButton = buttons->addButton(tr("Update Now"), QDialogButtonBox::ActionRole);
  updateButton->setAutoDefault(false);
  updateButton->setDefault(false);
  connect(updateButton, &QPushButton::clicked, this, &UpdateDialog::updateRequested);
#endif

  connect(m_releasePageButton, &QPushButton::clicked, this, [this]() {
    QDesktopServices::openUrl(QUrl(m_info.releaseUrl));
    accept();
  });

  resize(560, m_info.releaseNotes.isEmpty() ? 180 : 460);
}

void UpdateDialog::setFailed(const QString &p_message) {
  m_status->setVisible(true);
  m_status->setText(tr("Could not check for updates: %1").arg(p_message));
}

#ifdef Q_OS_WIN
void UpdateDialog::setUpdateInProgress() {
  m_status->setText(tr("An update is already in progress. Follow the updater window."));
  m_status->setVisible(true);
}
#endif
