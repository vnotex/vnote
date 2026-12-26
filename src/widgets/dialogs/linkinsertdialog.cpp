#include "linkinsertdialog.h"

#include <QFormLayout>
#include <QJsonObject>
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>
#include <core/servicelocator.h>
#include <core/services/notebookcoreservice.h>
#include <utils/pathutils.h>
#include <utils/widgetutils.h>
#include <vxcore/notebook_json_keys.h>
#include <widgets/lineedit.h>
#include <widgets/locationinputsearchhelper.h>
#include <widgets/locationinputwithbrowsebutton.h>
#include <widgets/messageboxhelper.h>
#include <widgets/widgetsfactory.h>
using namespace vnotex;

LinkInsertDialog::LinkInsertDialog(const QString &p_title, const QString &p_linkText,
                                   const QString &p_linkUrl, bool p_linkTextOptional,
                                   QWidget *p_parent)
    : ScrollDialog(p_parent), m_linkTextOptional(p_linkTextOptional) {
  setupUI(p_title, p_linkText, p_linkUrl);

  checkInput();
}

void LinkInsertDialog::setupUI(const QString &p_title, const QString &p_linkText,
                               const QString &p_linkUrl) {
  auto mainWidget = new QWidget(this);
  setCentralWidget(mainWidget);

  auto mainLayout = WidgetsFactory::createFormLayout(mainWidget);

  m_linkUrlEdit = new LocationInputWithBrowseButton(mainWidget);
  m_linkUrlEdit->setText(p_linkUrl);
  m_linkUrlEdit->setBrowseType(LocationInputWithBrowseButton::File |
                                   LocationInputWithBrowseButton::Folder,
                               tr("Select File or Folder"));
  mainLayout->addRow(tr("&Url"), m_linkUrlEdit);
  connect(m_linkUrlEdit, &LocationInputWithBrowseButton::textChanged, this,
          [this]() { checkInput(true); });

  m_linkTextEdit = WidgetsFactory::createLineEdit(p_linkText, mainWidget);
  m_userEditedLinkText = !p_linkText.isEmpty();
  mainLayout->addRow(tr("&Text"), m_linkTextEdit);
  connect(m_linkTextEdit, &QLineEdit::textChanged, this, [this](const QString &p_text) {
    if (!m_updatingLinkText) {
      m_userEditedLinkText = !p_text.isEmpty();
    }
    checkInput(false);
  });

  setDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);

  setWindowTitle(p_title);
}

void LinkInsertDialog::setUrlOnly(bool p_allowEmpty) {
  m_urlOnly = true;
  m_allowEmptyUrl = p_allowEmpty;
  auto *layout = qobject_cast<QFormLayout *>(m_linkTextEdit->parentWidget()->layout());
  layout->labelForField(m_linkTextEdit)->hide();
  m_linkTextEdit->hide();
  checkInput(false);
}

void LinkInsertDialog::setLocationSearchContext(ServiceLocator *p_services,
                                                const QString &p_currentNotebookId,
                                                const QString &p_relativeBaseDir,
                                                bool p_prependDotInRelativeLink,
                                                const QString &p_currentBufferId) {
  m_services = p_services;
  m_currentNotebookId = p_currentNotebookId;
  m_relativeBaseDir = p_relativeBaseDir;
  m_prependDotInRelativeLink = p_prependDotInRelativeLink;
  m_linkUrlEdit->setSearchContext(p_services, p_currentNotebookId, p_currentBufferId);
}

void LinkInsertDialog::setResourceCreatedCallback(
    std::function<void(const LocationCreatedResource &p_resource)> p_callback) {
  m_linkUrlEdit->setResourceCreatedCallback(std::move(p_callback));
}

void LinkInsertDialog::setCurrentBufferOutlineOverride(const QVector<FileOutlineItem> &p_items) {
  m_linkUrlEdit->setCurrentBufferOutlineOverride(p_items);
}

void LinkInsertDialog::setBrowseType(LocationInputWithBrowseButton::BrowseTypes p_type) {
  QString title;
  if (p_type.testFlag(LocationInputWithBrowseButton::File) &&
      p_type.testFlag(LocationInputWithBrowseButton::Folder)) {
    title = tr("Select File or Folder");
  } else if (p_type.testFlag(LocationInputWithBrowseButton::File)) {
    title = tr("Select File");
  } else if (p_type.testFlag(LocationInputWithBrowseButton::Folder)) {
    title = tr("Select Folder");
  }
  m_linkUrlEdit->setBrowseType(p_type, title);
}

void LinkInsertDialog::checkInput(bool p_autoCompleteText) {
  if (m_urlOnly) {
    setButtonEnabled(QDialogButtonBox::Ok, m_allowEmptyUrl || !m_linkUrlEdit->text().isEmpty());
    return;
  }

  bool ok = true;

  const auto linkUrl = m_linkUrlEdit->text();
  if (linkUrl.isEmpty()) {
    if (p_autoCompleteText && !m_userEditedLinkText && !m_linkTextEdit->text().isEmpty()) {
      m_updatingLinkText = true;
      m_linkTextEdit->clear();
      m_updatingLinkText = false;
    }
    ok = false;
  } else {
    if (p_autoCompleteText && !m_userEditedLinkText) {
      QString guessed;
      const QString selectedHeadingTitle = m_linkUrlEdit->selectedHeadingTitle();
      if (!selectedHeadingTitle.isEmpty()) {
        guessed = selectedHeadingTitle;
      } else if (linkUrl.startsWith(QLatin1Char('#'))) {
        guessed = linkUrl.mid(1);
      } else {
        const int idx = linkUrl.lastIndexOf(QRegularExpression(QStringLiteral("[/\\\\]")));
        if (idx != -1 && idx != linkUrl.size() - 1) {
          guessed = linkUrl.mid(idx + 1);
        }
      }
      if (m_linkTextEdit->text() != guessed) {
        m_updatingLinkText = true;
        m_linkTextEdit->setText(guessed);
        m_updatingLinkText = false;
      }
    }
    if (m_linkTextEdit->text().isEmpty()) {
      ok = m_linkTextOptional;
    }
  }

  setButtonEnabled(QDialogButtonBox::Ok, ok);
}

QString LinkInsertDialog::getLinkText() const { return m_linkTextEdit->text(); }

QString LinkInsertDialog::getLinkUrl() const {
  // For local file, translate to relative URL within current notebook (when configured)
  // or file:// URL without spaces, preserving any '#fragment' anchor.
  auto text = m_linkUrlEdit->text();
  if (text.isEmpty()) {
    return text;
  }

  // Bare in-document anchor ("#heading"): encode decoded heading selections, but preserve
  // already-encoded fragment URLs entered or pre-populated by the user without double-encoding.
  if (text.startsWith(QLatin1Char('#'))) {
    const QString selectedAnchor = m_linkUrlEdit->selectedHeadingAnchor();
    if (!selectedAnchor.isEmpty() && text == QLatin1Char('#') + selectedAnchor) {
      QUrl anchorUrl;
      anchorUrl.setFragment(selectedAnchor, QUrl::DecodedMode);
      return anchorUrl.toString(QUrl::FullyEncoded);
    }
    return text;
  }

  QUrl url;
  QString localFilePath;
  QString fragment;
  if (LocationInputSearchHelper::splitLocalPathAndFragment(text, m_linkUrlEdit->selectedFilePath(),
                                                           m_linkUrlEdit->selectedHeadingAnchor(),
                                                           &localFilePath, &fragment)) {
    url = QUrl::fromLocalFile(localFilePath);
    if (!fragment.isEmpty()) {
      url.setFragment(fragment, QUrl::DecodedMode);
    }
  } else {
    url = QUrl::fromUserInput(text);
  }

  if (!url.isLocalFile()) {
    return text;
  }

  if (!m_currentNotebookId.isEmpty() && !m_relativeBaseDir.isEmpty()) {
    bool inCurrentNotebook = false;
    const QString selectedNbId = m_linkUrlEdit->selectedCandidateNotebookId();
    if (!selectedNbId.isEmpty()) {
      inCurrentNotebook = (selectedNbId == m_currentNotebookId);
    } else if (m_services) {
      if (auto *nbSvc = m_services->get<NotebookCoreService>()) {
        const QJsonObject cfg = nbSvc->getNotebookConfig(m_currentNotebookId);
        const QString rootFolder =
            cfg.value(QString::fromLatin1(vxcore::kJsonKeyRootFolder)).toString();
        if (!rootFolder.isEmpty()) {
          inCurrentNotebook = PathUtils::pathContains(PathUtils::normalizePath(rootFolder),
                                                      PathUtils::normalizePath(url.toLocalFile()));
        }
      }
    }

    if (inCurrentNotebook) {
      return LocationInputSearchHelper::toRelativeLinkUrl(url, m_relativeBaseDir,
                                                          m_prependDotInRelativeLink);
    }
  }

  return url.toString(QUrl::EncodeSpaces);
}

void LinkInsertDialog::accept() { commitAndAccept(); }

void LinkInsertDialog::acceptedButtonClicked() { commitAndAccept(); }

void LinkInsertDialog::commitAndAccept() {
  if (m_linkUrlEdit->hasPendingCreation()) {
    const QPointer<LinkInsertDialog> guard(this);
    const bool wasVisible = isVisible();
    const QString requestedName = m_linkUrlEdit->pendingCreationLeafName();
    QString errorMsg;
    if (!m_linkUrlEdit->commitPendingCreation(&errorMsg)) {
      if (guard && (!wasVisible || isVisible())) {
        MessageBoxHelper::notify(
            MessageBoxHelper::Warning,
            errorMsg.isEmpty() ? tr("Failed to create target file.") : errorMsg, this);
      }
      return;
    }
    if (!guard || (wasVisible && !isVisible())) {
      return;
    }
    const QString actualName = PathUtils::fileName(m_linkUrlEdit->text());
    if (!m_urlOnly && !actualName.isEmpty() && actualName != requestedName &&
        m_linkTextEdit->text() == requestedName) {
      m_linkTextEdit->setText(actualName);
    }
  }
  QDialog::accept();
}

void LinkInsertDialog::showEvent(QShowEvent *p_event) {
  ScrollDialog::showEvent(p_event);

  m_linkUrlEdit->setFocus();
  m_linkUrlEdit->selectAll();
}
