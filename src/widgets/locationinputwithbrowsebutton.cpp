#include "locationinputwithbrowsebutton.h"

#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

#include <gui/utils/widgetutils.h>
#include <widgets/widgetsfactory.h>

using namespace vnotex;

namespace {

constexpr int kCandidateIndexRole = Qt::UserRole;
constexpr int kPopupMinWidth = 360;
constexpr int kPopupMaxHeight = 240;

} // namespace

QString LocationInputWithBrowseButton::s_lastBrowsePath;

LocationInputWithBrowseButton::LocationInputWithBrowseButton(QWidget *p_parent,
                                                             const QString &p_defaultPath)
    : QWidget(p_parent), m_defaultPath(p_defaultPath) {
  auto layout = new QHBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);

  m_searchController = new LocationInputSearchController(this);
  connect(m_searchController, &LocationInputSearchController::candidatesReady, this,
          [this](const QVector<LocationSearchCandidate> &p_candidates) {
            if (m_lineEdit->isReadOnly() || !m_lineEdit->hasFocus() || !isVisible()) {
              return;
            }
            applyCandidates(p_candidates);
          });
  connect(m_searchController, &LocationInputSearchController::dismissRequested, this,
          &LocationInputWithBrowseButton::dismissPopup);

  m_lineEdit = WidgetsFactory::createLineEdit(this);
  setFocusProxy(m_lineEdit);
  setFocusPolicy(m_lineEdit->focusPolicy());
  layout->addWidget(m_lineEdit, 1);
  m_lineEdit->installEventFilter(this);
  connect(m_lineEdit, &QLineEdit::textEdited, this, [this]() { m_isLiteralPath = false; });
  connect(m_lineEdit, &QLineEdit::textChanged, this, [this](const QString &p_text) {
    if (!m_suppressSearch) {
      m_searchController->onInputTextEdited(p_text);
      if (m_searchController->hasContext() && !m_lineEdit->isReadOnly() && m_lineEdit->hasFocus() &&
          isVisible()) {
        m_searchController->requestCandidates(p_text, false);
      }
    }
    emit textChanged(p_text);
  });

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

LocationInputWithBrowseButton::~LocationInputWithBrowseButton() {
  dismissAndInvalidateSearch();
  if (qApp) {
    qApp->removeEventFilter(this);
  }
}

QString LocationInputWithBrowseButton::text() const { return m_lineEdit->text(); }

void LocationInputWithBrowseButton::setText(const QString &p_text, bool p_literal) {
  const bool provenanceChanged = (m_isLiteralPath != p_literal);
  const bool textUnchanged = (m_lineEdit->text() == p_text);
  m_isLiteralPath = p_literal;
  m_lineEdit->setText(p_text);
  if (provenanceChanged && textUnchanged) {
    emit textChanged(p_text);
  }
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

bool LocationInputWithBrowseButton::isLiteralPath() const { return m_isLiteralPath; }

void LocationInputWithBrowseButton::selectAll() { m_lineEdit->selectAll(); }

void LocationInputWithBrowseButton::setReadOnly(bool p_readOnly) {
  m_lineEdit->setReadOnly(p_readOnly);
  m_browseButton->setVisible(!p_readOnly);
  if (p_readOnly) {
    dismissAndInvalidateSearch();
  }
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
  syncBrowsePermissions();
}

LocationInputWithBrowseButton::BrowseTypes LocationInputWithBrowseButton::browseType() const {
  return m_browseType;
}

void LocationInputWithBrowseButton::setSearchContext(ServiceLocator *p_services,
                                                     const QString &p_currentNotebookId,
                                                     const QString &p_currentBufferId) {
  dismissAndInvalidateSearch();
  m_searchController->setContext(p_services, p_currentNotebookId, p_currentBufferId);
  syncBrowsePermissions();

  if (qApp) {
    qApp->removeEventFilter(this);
    if (p_services) {
      qApp->installEventFilter(this);
    }
  }
}

void LocationInputWithBrowseButton::setResourceCreatedCallback(
    std::function<void(const LocationCreatedResource &p_resource)> p_callback) {
  m_searchController->setResourceCreatedCallback(std::move(p_callback));
}

void LocationInputWithBrowseButton::setCurrentBufferOutlineOverride(
    const QVector<FileOutlineItem> &p_items) {
  m_searchController->setCurrentBufferOutlineOverride(p_items);
}

QString LocationInputWithBrowseButton::selectedCandidateNotebookId() const {
  return m_searchController->selectedCandidateNotebookId();
}

QString LocationInputWithBrowseButton::selectedFilePath() const {
  return m_searchController->selectedFilePath();
}

QString LocationInputWithBrowseButton::selectedHeadingAnchor() const {
  return m_searchController->selectedHeadingAnchor();
}

QString LocationInputWithBrowseButton::selectedHeadingTitle() const {
  return m_searchController->selectedHeadingTitle();
}

QString LocationInputWithBrowseButton::resolveCurrentBufferHeadingTitle(
    const QString &p_decodedAnchor) const {
  return m_searchController->resolveCurrentBufferHeadingTitle(p_decodedAnchor);
}

bool LocationInputWithBrowseButton::hasPendingCreation() const {
  return m_searchController->hasPendingCreation();
}

QString LocationInputWithBrowseButton::pendingCreationLeafName() const {
  return m_searchController->pendingCreationLeafName();
}

bool LocationInputWithBrowseButton::hasPendingAttachmentCreation() const {
  return m_searchController->hasPendingAttachmentCreation();
}

QString LocationInputWithBrowseButton::pendingAttachmentName() const {
  return m_searchController->pendingAttachmentName();
}

bool LocationInputWithBrowseButton::hasPendingNoteCreation() const {
  return m_searchController->hasPendingNoteCreation();
}

QString LocationInputWithBrowseButton::pendingNoteRelativePath() const {
  return m_searchController->pendingNoteRelativePath();
}

bool LocationInputWithBrowseButton::commitPendingCreation(QString *p_errorMsg) {
  const QPointer<LocationInputWithBrowseButton> guard(this);
  QString resolvedAbsPath;
  if (!m_searchController->commitPendingCreation(p_errorMsg, &resolvedAbsPath)) {
    return false;
  }
  if (!guard) {
    return false;
  }
  if (!resolvedAbsPath.isEmpty()) {
    m_suppressSearch = true;
    setText(resolvedAbsPath);
    m_suppressSearch = false;
  }
  return true;
}

bool LocationInputWithBrowseButton::eventFilter(QObject *p_watched, QEvent *p_event) {
  if (p_watched == qApp) {
    if (p_event->type() == QEvent::ApplicationDeactivate) {
      dismissAndInvalidateSearch();
    }
    return false;
  }
  if (p_watched == m_candidatePopup) {
    if (p_event->type() == QEvent::WindowActivate &&
        QApplication::activeWindow() == m_candidatePopup) {
      if (auto *host = window(); host && host != m_candidatePopup) {
        host->activateWindow();
      }
      if (!m_lineEdit->isReadOnly() && m_lineEdit->isVisible()) {
        m_lineEdit->setFocus(Qt::OtherFocusReason);
      }
    }
    return false;
  }

  if (p_watched == m_lineEdit) {
    switch (p_event->type()) {
    case QEvent::FocusIn:
      if (m_searchController->hasContext() && !m_lineEdit->isReadOnly() && isVisible() &&
          !(m_candidatePopup && m_candidatePopup->isVisible())) {
        m_searchController->requestCandidates(m_lineEdit->text(), true);
      }
      break;

    case QEvent::FocusOut:
      if (m_searchController->hasContext()) {
        QTimer::singleShot(0, this, [this]() {
          const bool popupStoleActivation =
              m_candidatePopup && QApplication::activeWindow() == m_candidatePopup;
          if (popupStoleActivation) {
            if (auto *host = window(); host && host != m_candidatePopup) {
              host->activateWindow();
            }
            if (!m_lineEdit->isReadOnly() && m_lineEdit->isVisible()) {
              m_lineEdit->setFocus(Qt::OtherFocusReason);
            }
            return;
          }
          QWidget *focus = QApplication::focusWidget();
          const bool focusInSelf =
              focus == m_lineEdit ||
              (m_candidatePopup && focus &&
               (focus == m_candidatePopup || m_candidatePopup->isAncestorOf(focus)));
          const bool browsing = m_browseMenu && QApplication::activePopupWidget() == m_browseMenu;
          if (!focusInSelf && !browsing) {
            dismissAndInvalidateSearch();
          }
        });
      }
      break;

    case QEvent::KeyPress: {
      auto *keyEvent = static_cast<QKeyEvent *>(p_event);
      const int key = keyEvent->key();
      const auto mods = keyEvent->modifiers();
      const bool popupVisible = m_candidatePopup && m_candidatePopup->isVisible();
      const bool searchPending = m_searchController->isSearchPending();

      if (key == Qt::Key_Escape && (popupVisible || searchPending)) {
        dismissAndInvalidateSearch();
        return true;
      }

      if (popupVisible) {
        if (key == Qt::Key_Down || (key == Qt::Key_J && WidgetUtils::isViControlModifier(mods))) {
          moveSelection(1);
          return true;
        }
        if (key == Qt::Key_Up || (key == Qt::Key_K && WidgetUtils::isViControlModifier(mods))) {
          moveSelection(-1);
          return true;
        }
        if (key == Qt::Key_Tab && mods == Qt::NoModifier) {
          if (auto *item = m_candidateList->currentItem(); isSelectableItem(item)) {
            completeCandidateItem(item);
            return true;
          }
          return false;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
          if (auto *item = m_candidateList->currentItem(); isSelectableItem(item)) {
            confirmCandidateItem(item);
            return true;
          }
          return false;
        }
      }
      break;
    }

    default:
      break;
    }
  }

  return QWidget::eventFilter(p_watched, p_event);
}

void LocationInputWithBrowseButton::hideEvent(QHideEvent *p_event) {
  dismissAndInvalidateSearch();
  QWidget::hideEvent(p_event);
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

void LocationInputWithBrowseButton::syncBrowsePermissions() {
  const bool allowFiles = m_browseType == BrowseType::None || m_browseType.testFlag(File);
  const bool allowFolders = m_browseType == BrowseType::None || m_browseType.testFlag(Folder);
  m_searchController->setBrowsePermissions(allowFiles, allowFolders);
}

void LocationInputWithBrowseButton::browse(BrowseType p_type) {
  dismissAndInvalidateSearch();
  auto initPath = m_defaultPath.isEmpty() ? defaultBrowsePath() : m_defaultPath;

  QString result;
  if (p_type == Folder) {
    result = QFileDialog::getExistingDirectory(this, m_browseTitle, initPath);
  } else if (p_type == File) {
    result = QFileDialog::getOpenFileName(this, m_browseTitle, initPath, m_browseFilter);
  }

  if (!result.isEmpty()) {
    m_searchController->clearSelectionProvenance();
    setText(result, true);
  }
}

QString LocationInputWithBrowseButton::defaultBrowsePath() {
  return s_lastBrowsePath.isEmpty() ? QDir::homePath() : s_lastBrowsePath;
}

void LocationInputWithBrowseButton::ensureCandidatePopup() {
  if (m_candidatePopup) {
    return;
  }

  m_candidatePopup =
      new QFrame(this, Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint |
                           Qt::WindowDoesNotAcceptFocus);
  m_candidatePopup->setAttribute(Qt::WA_ShowWithoutActivating);
  m_candidatePopup->setFrameShape(QFrame::StyledPanel);
  m_candidatePopup->setFrameShadow(QFrame::Plain);
  m_candidatePopup->setFocusPolicy(Qt::NoFocus);
  m_candidatePopup->installEventFilter(this);

  auto *layout = new QVBoxLayout(m_candidatePopup);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  m_candidateList = new QListWidget(m_candidatePopup);
  m_candidateList->setFocusPolicy(Qt::NoFocus);
  m_candidateList->viewport()->setFocusPolicy(Qt::NoFocus);
  m_candidateList->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_candidateList->setSelectionMode(QAbstractItemView::SingleSelection);
  m_candidateList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_candidateList->setTextElideMode(Qt::ElideMiddle);
  m_candidateList->setMouseTracking(true);
  layout->addWidget(m_candidateList);

  connect(m_candidateList, &QListWidget::itemClicked, this, [this](QListWidgetItem *p_item) {
    if (isSelectableItem(p_item)) {
      confirmCandidateItem(p_item);
    }
  });
}

void LocationInputWithBrowseButton::dismissPopup() {
  m_candidates.clear();
  if (m_candidateList) {
    m_candidateList->clear();
  }
  if (m_candidatePopup) {
    m_candidatePopup->hide();
  }
}

void LocationInputWithBrowseButton::dismissAndInvalidateSearch() {
  if (m_searchController) {
    m_searchController->cancelPendingSearch();
  }
  dismissPopup();
}

void LocationInputWithBrowseButton::applyCandidates(
    const QVector<LocationSearchCandidate> &p_candidates) {
  if (p_candidates.isEmpty()) {
    dismissPopup();
    return;
  }

  ensureCandidatePopup();
  m_candidates = p_candidates;
  m_candidateList->clear();

  for (int i = 0; i < m_candidates.size(); ++i) {
    const auto &c = m_candidates.at(i);
    const QIcon icon = iconForCandidateKind(c.kind);
    auto *item = icon.isNull() ? new QListWidgetItem(c.displayText, m_candidateList)
                               : new QListWidgetItem(icon, c.displayText, m_candidateList);
    if (!c.isSelectable()) {
      item->setFlags(Qt::NoItemFlags);
    }
    if (!c.toolTip.isEmpty()) {
      item->setToolTip(c.toolTip);
    }
    item->setData(kCandidateIndexRole, i);
    if (!c.notebookId.isEmpty()) {
      item->setData(Qt::UserRole + 1, c.notebookId);
    }
  }

  selectFirstSelectableItem();
  showAndPositionPopup();
}

QIcon LocationInputWithBrowseButton::iconForCandidateKind(
    LocationSearchCandidate::Kind p_kind) const {
  switch (p_kind) {
  case LocationSearchCandidate::Kind::Notebook:
    return style()->standardIcon(QStyle::SP_DriveHDIcon);
  case LocationSearchCandidate::Kind::Folder:
    return style()->standardIcon(QStyle::SP_DirIcon);
  case LocationSearchCandidate::Kind::File:
  case LocationSearchCandidate::Kind::Attachment:
  case LocationSearchCandidate::Kind::CreateAttachment:
  case LocationSearchCandidate::Kind::CreateNote:
    return style()->standardIcon(QStyle::SP_FileIcon);
  case LocationSearchCandidate::Kind::Heading:
  case LocationSearchCandidate::Kind::Usage:
  case LocationSearchCandidate::Kind::Message:
  default:
    return QIcon();
  }
}

void LocationInputWithBrowseButton::showAndPositionPopup() {
  if (!m_candidatePopup || !m_candidateList || m_candidateList->count() == 0) {
    return;
  }

  const int popupWidth = qMax(width(), kPopupMinWidth);
  const int rowCount = m_candidateList->count();
  int rowHeight = m_candidateList->sizeHintForRow(0);
  if (rowHeight <= 0) {
    rowHeight = fontMetrics().height() + 8;
  }
  const int frameHeight = m_candidateList->frameWidth() * 2 + m_candidatePopup->frameWidth() * 2;
  const int popupHeight = qMin(rowCount * rowHeight + frameHeight + 4, kPopupMaxHeight);

  QPoint below = m_lineEdit->mapToGlobal(QPoint(0, m_lineEdit->height()));
  QPoint above = m_lineEdit->mapToGlobal(QPoint(0, 0));

  QRect availRect;
  if (QScreen *screen = QGuiApplication::screenAt(below)) {
    availRect = screen->availableGeometry();
  } else if (QScreen *primary = QGuiApplication::primaryScreen()) {
    availRect = primary->availableGeometry();
  }

  int x = below.x();
  int y = below.y();
  if (!availRect.isNull()) {
    if (y + popupHeight > availRect.bottom() + 1 && above.y() - popupHeight >= availRect.top()) {
      y = above.y() - popupHeight;
    }
    if (x + popupWidth > availRect.right() + 1) {
      x = qMax(availRect.left(), availRect.right() + 1 - popupWidth);
    }
    if (x < availRect.left()) {
      x = availRect.left();
    }
    if (y < availRect.top()) {
      y = availRect.top();
    }
  }

  m_candidatePopup->setGeometry(x, y, popupWidth, popupHeight);
  if (!m_candidatePopup->isVisible()) {
    m_candidatePopup->show();
  }
  m_candidatePopup->raise();
  if (QApplication::activeWindow() == m_candidatePopup) {
    if (auto *host = window(); host && host != m_candidatePopup) {
      host->activateWindow();
    }
    if (!m_lineEdit->isReadOnly() && m_lineEdit->isVisible()) {
      m_lineEdit->setFocus(Qt::OtherFocusReason);
    }
  }
}

void LocationInputWithBrowseButton::moveSelection(int p_delta) {
  if (!m_candidateList || m_candidateList->count() == 0) {
    return;
  }

  const int count = m_candidateList->count();
  int current = m_candidateList->currentRow();
  if (current < 0) {
    current = p_delta > 0 ? -1 : count;
  }

  for (int i = 0; i < count; ++i) {
    current = (current + p_delta + count) % count;
    if (isSelectableItem(m_candidateList->item(current))) {
      m_candidateList->setCurrentRow(current);
      m_candidateList->scrollToItem(m_candidateList->item(current));
      return;
    }
  }
}

bool LocationInputWithBrowseButton::confirmCandidateItem(QListWidgetItem *p_item) {
  if (!isSelectableItem(p_item)) {
    return false;
  }

  const int idx = p_item->data(kCandidateIndexRole).toInt();
  if (idx < 0 || idx >= m_candidates.size()) {
    return false;
  }

  const LocationSearchCandidate candidate = m_candidates.at(idx);
  const LocationConfirmResult result = m_searchController->confirmCandidate(candidate);
  if (!result.accepted) {
    return false;
  }

  if (result.refreshImmediately) {
    m_suppressSearch = true;
    m_lineEdit->setText(result.updatedInputText);
    if (result.moveCursorToEnd) {
      m_lineEdit->setCursorPosition(m_lineEdit->text().size());
    }
    m_suppressSearch = false;

    m_lineEdit->setFocus();
    m_searchController->requestCandidates(m_lineEdit->text(), true);
    return true;
  }

  dismissPopup();
  const bool unchanged = (m_lineEdit->text() == result.updatedInputText);
  m_suppressSearch = true;
  setText(result.updatedInputText);
  m_suppressSearch = false;
  if (unchanged && candidate.kind == LocationSearchCandidate::Kind::Heading) {
    emit textChanged(result.updatedInputText);
  }
  return true;
}

bool LocationInputWithBrowseButton::completeCandidateItem(QListWidgetItem *p_item) {
  if (!isSelectableItem(p_item)) {
    return false;
  }

  const int idx = p_item->data(kCandidateIndexRole).toInt();
  if (idx < 0 || idx >= m_candidates.size()) {
    return false;
  }

  const LocationSearchCandidate candidate = m_candidates.at(idx);
  const LocationConfirmResult result = m_searchController->completeCandidate(candidate);
  if (!result.accepted) {
    return false;
  }

  if (result.refreshImmediately) {
    m_suppressSearch = true;
    m_lineEdit->setText(result.updatedInputText);
    if (result.moveCursorToEnd) {
      m_lineEdit->setCursorPosition(m_lineEdit->text().size());
    }
    m_suppressSearch = false;

    m_lineEdit->setFocus();
    m_searchController->requestCandidates(m_lineEdit->text(), true);
    return true;
  }

  dismissPopup();
  const bool unchanged = (m_lineEdit->text() == result.updatedInputText);
  m_suppressSearch = true;
  setText(result.updatedInputText);
  m_suppressSearch = false;
  if (unchanged && candidate.kind == LocationSearchCandidate::Kind::Heading) {
    emit textChanged(result.updatedInputText);
  }
  return true;
}

bool LocationInputWithBrowseButton::isSelectableItem(const QListWidgetItem *p_item) const {
  if (!p_item) {
    return false;
  }
  const int idx = p_item->data(kCandidateIndexRole).toInt();
  return idx >= 0 && idx < m_candidates.size() && m_candidates.at(idx).isSelectable();
}

void LocationInputWithBrowseButton::selectFirstSelectableItem() {
  if (!m_candidateList) {
    return;
  }
  for (int i = 0; i < m_candidateList->count(); ++i) {
    if (isSelectableItem(m_candidateList->item(i))) {
      m_candidateList->setCurrentRow(i);
      return;
    }
  }
  m_candidateList->setCurrentRow(-1);
}
