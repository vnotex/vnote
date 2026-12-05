#include "locationinputwithbrowsebutton.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>

#include <widgets/widgetsfactory.h>

using namespace vnotex;

QString LocationInputWithBrowseButton::s_lastBrowsePath;

LocationInputWithBrowseButton::LocationInputWithBrowseButton(QWidget *p_parent,
                                                             const QString &p_defaultPath)
    : QWidget(p_parent), m_defaultPath(p_defaultPath) {
  auto layout = new QHBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);

  m_lineEdit = WidgetsFactory::createLineEdit(this);
  setFocusProxy(m_lineEdit);
  setFocusPolicy(m_lineEdit->focusPolicy());
  layout->addWidget(m_lineEdit, 1);
  connect(m_lineEdit, &QLineEdit::textChanged, this, &LocationInputWithBrowseButton::textChanged);

  m_browseButton = new QPushButton(tr("Browse"), this);
  layout->addWidget(m_browseButton);
  connect(m_browseButton, &QPushButton::clicked, this, [this]() {
    const bool allowFile = m_browseType.testFlag(File);
    const bool allowFolder = m_browseType.testFlag(Folder);
    if (allowFile && allowFolder) {
      return;
    }
    if (allowFolder) {
      browse(Folder);
    } else if (allowFile) {
      browse(File);
    } else {
      emit clicked();
    }
  });

  // Fix vertical alignment in QFormLayout - prevent vertical expansion.
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QString LocationInputWithBrowseButton::text() const { return m_lineEdit->text(); }

void LocationInputWithBrowseButton::setText(const QString &p_text) {
  m_lineEdit->setText(p_text);
  if (!p_text.isEmpty()) {
    QFileInfo fi(p_text);
    if (fi.exists()) {
      auto dir = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
      if (!dir.isEmpty()) {
        s_lastBrowsePath = dir;
      }
    }
  }
}

void LocationInputWithBrowseButton::selectAll() { m_lineEdit->selectAll(); }

void LocationInputWithBrowseButton::setReadOnly(bool p_readOnly) {
  m_lineEdit->setReadOnly(p_readOnly);
  m_browseButton->setVisible(!p_readOnly);
}

QString LocationInputWithBrowseButton::toolTip() const { return m_lineEdit->toolTip(); }

void LocationInputWithBrowseButton::setToolTip(const QString &p_tip) {
  m_lineEdit->setToolTip(p_tip);
}

void LocationInputWithBrowseButton::setPlaceholderText(const QString &p_text) {
  m_lineEdit->setPlaceholderText(p_text);
}

void LocationInputWithBrowseButton::setBrowseType(BrowseTypes p_type, const QString &p_title,
                                                  const QString &p_filter) {
  m_browseType = p_type;
  m_browseTitle = p_title;
  m_browseFilter = p_filter;
  updateBrowseMenu();
}

LocationInputWithBrowseButton::BrowseTypes LocationInputWithBrowseButton::browseType() const {
  return m_browseType;
}

void LocationInputWithBrowseButton::updateBrowseMenu() {
  const bool needsMenu = m_browseType.testFlag(File) && m_browseType.testFlag(Folder);
  if (needsMenu) {
    if (!m_browseMenu) {
      m_browseMenu = new QMenu(m_browseButton);
      m_browseMenu->addAction(tr("File"), this, [this]() { browse(File); });
      m_browseMenu->addAction(tr("Folder"), this, [this]() { browse(Folder); });
    }
    if (m_browseButton->menu() != m_browseMenu) {
      m_browseButton->setMenu(m_browseMenu);
    }
  } else if (m_browseButton->menu()) {
    m_browseButton->setMenu(nullptr);
  }
}

void LocationInputWithBrowseButton::browse(BrowseType p_type) {
  auto initPath = m_defaultPath.isEmpty() ? defaultBrowsePath() : m_defaultPath;

  QString result;
  if (p_type == Folder) {
    result = QFileDialog::getExistingDirectory(this, m_browseTitle, initPath);
  } else if (p_type == File) {
    result = QFileDialog::getOpenFileName(this, m_browseTitle, initPath, m_browseFilter);
  }

  if (!result.isEmpty()) {
    setText(result);
  }
}

QString LocationInputWithBrowseButton::defaultBrowsePath() {
  return s_lastBrowsePath.isEmpty() ? QDir::homePath() : s_lastBrowsePath;
}
