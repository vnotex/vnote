#include "locationinputwithbrowsebutton.h"

#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QStyle>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>

#include <core/error.h>
#include <core/searchresulttypes.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/searchservice.h>
#include <gui/utils/widgetutils.h>
#include <vxcore/notebook_json_keys.h>
#include <widgets/locationinputsearchhelper.h>
#include <widgets/widgetsfactory.h>
using namespace vnotex;

namespace {

enum class CandidateKind { Usage, Message, Notebook, File, Folder, Attachment, CreateAttachment };

constexpr int kCandidateKindRole = Qt::UserRole;
constexpr int kCandidateNotebookIdRole = Qt::UserRole + 1;
constexpr int kCandidateNotebookNameRole = Qt::UserRole + 2;
constexpr int kCandidateRelativePathRole = Qt::UserRole + 3;
constexpr int kCandidateAttachmentNameRole = Qt::UserRole + 4;
constexpr int kSearchDebounceMs = 150;
constexpr int kPopupMinWidth = 360;
constexpr int kPopupMaxHeight = 240;
constexpr int kMaxSearchResults = 50;

} // namespace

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
  m_lineEdit->installEventFilter(this);
  connect(m_lineEdit, &QLineEdit::textChanged, this, [this](const QString &p_text) {
    if (!m_suppressSearch) {
      m_selectedCandidateNotebookId.clear();
      m_pendingCreateAttachmentName.clear();
      if (m_services && !m_lineEdit->isReadOnly() && m_lineEdit->hasFocus() && isVisible()) {
        refreshCandidates(false);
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
  disconnect(m_searchFinishedConn);
  disconnect(m_searchFailedConn);
  disconnect(m_searchCancelledConn);
  if (qApp) {
    qApp->removeEventFilter(this);
  }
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
}

LocationInputWithBrowseButton::BrowseTypes LocationInputWithBrowseButton::browseType() const {
  return m_browseType;
}

void LocationInputWithBrowseButton::setSearchContext(ServiceLocator *p_services,
                                                     const QString &p_currentNotebookId,
                                                     const QString &p_currentBufferId) {
  dismissAndInvalidateSearch();
  disconnect(m_searchFinishedConn);
  disconnect(m_searchFailedConn);
  disconnect(m_searchCancelledConn);

  m_selectedCandidateNotebookId.clear();
  m_pendingCreateAttachmentName.clear();
  m_pinnedNotebookId.clear();
  m_pinnedNotebookName.clear();

  m_services = p_services;
  m_currentNotebookId = p_currentNotebookId;
  m_currentBufferId = p_currentBufferId;
  if (qApp) {
    qApp->removeEventFilter(this);
    if (m_services) {
      qApp->installEventFilter(this);
    }
  }

  if (m_services) {
    if (auto *searchSvc = m_services->get<SearchService>()) {
      m_searchFinishedConn = connect(searchSvc, &SearchService::searchFinished, this,
                                     &LocationInputWithBrowseButton::handleSearchFinished);
      m_searchFailedConn = connect(searchSvc, &SearchService::searchFailed, this,
                                   &LocationInputWithBrowseButton::handleSearchFailed);
      m_searchCancelledConn = connect(searchSvc, &SearchService::searchCancelled, this,
                                      &LocationInputWithBrowseButton::handleSearchCancelled);
    }
  }
}

QString LocationInputWithBrowseButton::selectedCandidateNotebookId() const {
  return m_selectedCandidateNotebookId;
}

void LocationInputWithBrowseButton::setAttachmentCreatedCallback(
    std::function<void(const QString &p_filename, const QString &p_absolutePath)> p_callback) {
  m_attachmentCreatedCallback = std::move(p_callback);
}

bool LocationInputWithBrowseButton::hasPendingAttachmentCreation() const {
  return !m_pendingCreateAttachmentName.isEmpty();
}

QString LocationInputWithBrowseButton::pendingAttachmentName() const {
  return m_pendingCreateAttachmentName;
}

bool LocationInputWithBrowseButton::commitPendingAttachment(QString *p_errorMsg) {
  if (m_pendingCreateAttachmentName.isEmpty()) {
    return true;
  }

  const QString requestedName = m_pendingCreateAttachmentName;
  if (!LocationInputSearchHelper::isValidAttachmentFileName(requestedName)) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Invalid attachment filename.");
    }
    return false;
  }

  auto *bufferSvc = m_services ? m_services->get<BufferService>() : nullptr;
  auto *nbSvc = m_services ? m_services->get<NotebookCoreService>() : nullptr;
  if (!bufferSvc || m_currentBufferId.isEmpty()) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Attachments are not available for the current note.");
    }
    return false;
  }

  Buffer2 buf = bufferSvc->getBufferHandle(m_currentBufferId);
  if (!buf.isValid() || !buf.isAttachmentSupported() || buf.isReadOnly()) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Attachments cannot be created for the current note.");
    }
    return false;
  }

  QTemporaryDir tempDir;
  if (!tempDir.isValid()) {
    if (p_errorMsg) {
      *p_errorMsg =
          tr("Failed to prepare temporary file for attachment \"%1\".").arg(requestedName);
    }
    return false;
  }

  const QString tempFilePath = tempDir.filePath(requestedName);
  {
    QFile tempFile(tempFilePath);
    if (!tempFile.open(QIODevice::WriteOnly)) {
      if (p_errorMsg) {
        *p_errorMsg =
            tr("Failed to prepare temporary file for attachment \"%1\".").arg(requestedName);
      }
      return false;
    }
    tempFile.close();
  }

  const auto nodeId = buf.nodeId();
  const auto onCreated = m_attachmentCreatedCallback;
  const QPointer<LocationInputWithBrowseButton> guard(this);

  const QString actualFilename = buf.insertAttachment(tempFilePath);
  if (actualFilename.isEmpty()) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Failed to create attachment \"%1\".").arg(requestedName);
    }
    return false;
  }

  QString folder =
      nbSvc ? nbSvc->getAttachmentsFolder(nodeId.notebookId, nodeId.relativePath) : QString();
  if (folder.isEmpty()) {
    folder = buf.getAttachmentsFolder();
  }
  const QString actualAbsPath =
      folder.isEmpty() ? QString() : QDir(folder).filePath(actualFilename);

  if (onCreated) {
    onCreated(actualFilename, actualAbsPath);
  }

  if (!guard) {
    return false;
  }

  m_pendingCreateAttachmentName.clear();
  if (actualAbsPath.isEmpty()) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Unable to resolve created attachment path.");
    }
    return false;
  }

  m_selectedCandidateNotebookId = nodeId.notebookId;
  m_suppressSearch = true;
  setText(actualAbsPath);
  m_suppressSearch = false;
  return true;
}

bool LocationInputWithBrowseButton::eventFilter(QObject *p_watched, QEvent *p_event) {
  if (p_watched == qApp) {
    if (p_event->type() == QEvent::ApplicationDeactivate) {
      dismissAndInvalidateSearch();
    }
    return false;
  }

  if (p_watched == m_lineEdit) {
    switch (p_event->type()) {
    case QEvent::FocusIn:
      if (m_services && !m_lineEdit->isReadOnly() && isVisible()) {
        refreshCandidates(true);
      }
      break;

    case QEvent::FocusOut:
      if (m_services) {
        QTimer::singleShot(0, this, [this]() {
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
      const bool searchPending =
          (m_searchTimer && m_searchTimer->isActive()) || m_activeSearchToken != 0;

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
    m_selectedCandidateNotebookId.clear();
    m_pendingCreateAttachmentName.clear();
    setText(result);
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

  m_searchTimer = new QTimer(this);
  m_searchTimer->setSingleShot(true);
  m_searchTimer->setInterval(kSearchDebounceMs);
  connect(m_searchTimer, &QTimer::timeout, this, [this]() {
    if (!m_services || m_lineEdit->isReadOnly() || !m_lineEdit->hasFocus() || !isVisible()) {
      return;
    }
    executeNodeSearch(m_pendingSearchNotebookId, m_pendingSearchKeyword, m_searchRequestId);
  });
}

void LocationInputWithBrowseButton::dismissAndInvalidateSearch() {
  if (m_searchTimer) {
    m_searchTimer->stop();
  }
  ++m_searchRequestId;

  if (m_activeSearchToken != 0) {
    const int token = m_activeSearchToken;
    m_activeSearchToken = 0;
    if (m_services) {
      if (auto *searchSvc = m_services->get<SearchService>()) {
        searchSvc->cancel(token);
      }
    }
  }

  if (m_candidateList) {
    m_candidateList->clear();
  }
  if (m_candidatePopup) {
    m_candidatePopup->hide();
  }
}

void LocationInputWithBrowseButton::refreshCandidates(bool p_immediate) {
  if (!m_services || m_lineEdit->isReadOnly() || !isVisible()) {
    dismissAndInvalidateSearch();
    return;
  }

  QVector<LocationInputNotebook> notebooks;
  if (auto *nbSvc = m_services->get<NotebookCoreService>()) {
    const QJsonArray nbArray = nbSvc->listNotebooks();
    notebooks.reserve(nbArray.size());
    for (const QJsonValue &val : nbArray) {
      const QJsonObject obj = val.toObject();
      LocationInputNotebook nb;
      nb.id = obj.value(QString::fromLatin1(vxcore::kJsonKeyId)).toString();
      nb.name = obj.value(QString::fromLatin1(vxcore::kJsonKeyName)).toString();
      if (!nb.id.isEmpty()) {
        notebooks.append(nb);
      }
    }
  }

  const auto parsed = LocationInputSearchHelper::parse(m_lineEdit->text(), notebooks,
                                                       m_pinnedNotebookId, m_pinnedNotebookName);
  if (parsed.mode != LocationInputParsedQuery::Mode::NodeSearch ||
      parsed.notebookId != m_pinnedNotebookId) {
    m_pinnedNotebookId.clear();
    m_pinnedNotebookName.clear();
  }

  if (parsed.mode == LocationInputParsedQuery::Mode::PassThrough) {
    dismissAndInvalidateSearch();
    return;
  }

  ensureCandidatePopup();

  // Cancel any prior search before handling the new query.
  if (m_searchTimer) {
    m_searchTimer->stop();
  }
  ++m_searchRequestId;
  if (m_activeSearchToken != 0) {
    const int token = m_activeSearchToken;
    m_activeSearchToken = 0;
    if (auto *searchSvc = m_services->get<SearchService>()) {
      searchSvc->cancel(token);
    }
  }

  if (parsed.mode == LocationInputParsedQuery::Mode::Usage) {
    populateUsageCandidates();
    showAndPositionPopup();
    return;
  }

  if (parsed.mode == LocationInputParsedQuery::Mode::NotebookSelect) {
    populateNotebookCandidates(parsed.notebookFilter);
    showAndPositionPopup();
    return;
  }

  if (parsed.mode == LocationInputParsedQuery::Mode::AttachmentSearch) {
    populateAttachmentCandidates(parsed.keyword);
    showAndPositionPopup();
    return;
  }

  // Mode::NodeSearch.
  const QString targetNotebookId =
      parsed.notebookId.isEmpty() ? m_currentNotebookId : parsed.notebookId;
  if (targetNotebookId.isEmpty()) {
    populateMessageCandidate(tr("No current notebook. Type @ to select a notebook"));
    showAndPositionPopup();
    return;
  }

  // Immediately retire selectable rows from any previous query so Return or clicks during
  // debounce/in-flight search cannot confirm stale results.
  m_candidateList->clear();
  m_candidatePopup->hide();

  m_pendingSearchNotebookId = targetNotebookId;
  m_pendingSearchKeyword = parsed.keyword;
  if (p_immediate) {
    executeNodeSearch(m_pendingSearchNotebookId, m_pendingSearchKeyword, m_searchRequestId);
  } else {
    m_searchTimer->start();
  }
}

void LocationInputWithBrowseButton::executeNodeSearch(const QString &p_notebookId,
                                                      const QString &p_keyword,
                                                      quint64 p_requestId) {
  if (p_requestId != m_searchRequestId || !m_services || m_lineEdit->isReadOnly() ||
      !m_lineEdit->hasFocus() || !isVisible()) {
    return;
  }

  auto *searchSvc = m_services->get<SearchService>();
  if (!searchSvc) {
    populateMessageCandidate(tr("Search service is unavailable"));
    showAndPositionPopup();
    return;
  }

  const bool includeFiles = m_browseType == BrowseType::None || m_browseType.testFlag(File);
  const bool includeFolders = m_browseType == BrowseType::None || m_browseType.testFlag(Folder);
  const QString queryJson = LocationInputSearchHelper::buildFileSearchQueryJson(
      p_keyword, includeFiles, includeFolders, kMaxSearchResults);

  m_pendingSearchNotebookId = p_notebookId;
  m_activeSearchToken = searchSvc->searchFiles(p_notebookId, queryJson);
  if (m_activeSearchToken <= 0) {
    m_activeSearchToken = 0;
    populateMessageCandidate(tr("No matching items found"));
    showAndPositionPopup();
  }
}

void LocationInputWithBrowseButton::populateUsageCandidates() {
  m_candidateList->clear();
  QStringList hints;
  hints << tr("@: Select a notebook");
  bool canCreateAttachment = false;
  if (canSearchAttachments(&canCreateAttachment)) {
    hints << (canCreateAttachment ? tr("!: Search or create an attachment for current note")
                                  : tr("!: Search attachments in current note"));
  }
  hints << tr("<keyword>: Search files and folders in current notebook")
        << tr("Or enter a URL / path directly");
  for (const QString &hint : hints) {
    auto *item = new QListWidgetItem(hint, m_candidateList);
    item->setFlags(Qt::NoItemFlags);
    item->setData(kCandidateKindRole, static_cast<int>(CandidateKind::Usage));
  }
  m_candidateList->setCurrentRow(-1);
}

bool LocationInputWithBrowseButton::canSearchAttachments(bool *p_canCreate) const {
  if (p_canCreate) {
    *p_canCreate = false;
  }
  const bool allowFiles = m_browseType == BrowseType::None || m_browseType.testFlag(File);
  if (!allowFiles || !m_services || m_currentBufferId.isEmpty()) {
    return false;
  }
  auto *bufferSvc = m_services->get<BufferService>();
  if (!bufferSvc) {
    return false;
  }
  const Buffer2 buf = bufferSvc->getBufferHandle(m_currentBufferId);
  if (!buf.isValid() || !buf.isAttachmentSupported()) {
    return false;
  }
  if (p_canCreate) {
    *p_canCreate = !buf.isReadOnly();
  }
  return true;
}

void LocationInputWithBrowseButton::populateAttachmentCandidates(const QString &p_filter) {
  m_candidateList->clear();
  const bool allowFiles = m_browseType == BrowseType::None || m_browseType.testFlag(File);
  if (!allowFiles || !m_services || m_currentBufferId.isEmpty()) {
    populateMessageCandidate(tr("Attachments are not available for the current note"));
    return;
  }

  auto *bufferSvc = m_services->get<BufferService>();
  if (!bufferSvc) {
    populateMessageCandidate(tr("Attachments are not available for the current note"));
    return;
  }

  const Buffer2 buf = bufferSvc->getBufferHandle(m_currentBufferId);
  if (!buf.isValid()) {
    populateMessageCandidate(tr("Attachments are not available for the current note"));
    return;
  }
  if (!buf.isAttachmentSupported()) {
    populateMessageCandidate(tr("Attachments are not supported for the current note"));
    return;
  }

  const QJsonArray attArray = buf.listAttachments();
  QStringList attachments;
  attachments.reserve(attArray.size());
  for (const QJsonValue &val : attArray) {
    const QString name = val.toString();
    if (!name.isEmpty()) {
      attachments.append(name);
    }
  }

  const QStringList filtered = LocationInputSearchHelper::filterAttachments(attachments, p_filter);
  const QIcon fileIcon = style()->standardIcon(QStyle::SP_FileIcon);
  const QString nbId = buf.nodeId().notebookId;

  if (!filtered.isEmpty()) {
    for (const QString &name : filtered) {
      auto *item = new QListWidgetItem(fileIcon, name, m_candidateList);
      item->setData(kCandidateKindRole, static_cast<int>(CandidateKind::Attachment));
      item->setData(kCandidateNotebookIdRole, nbId);
      item->setData(kCandidateAttachmentNameRole, name);
      item->setToolTip(name);
    }
    selectFirstSelectableItem();
    return;
  }

  if (p_filter.isEmpty()) {
    populateMessageCandidate(buf.isReadOnly()
                                 ? tr("No attachments found")
                                 : tr("No attachments found. Type a filename to create one"));
    return;
  }

  if (buf.isReadOnly()) {
    populateMessageCandidate(tr("No matching attachments found"));
    return;
  }

  if (!LocationInputSearchHelper::isValidAttachmentFileName(p_filter)) {
    populateMessageCandidate(tr("Invalid attachment filename"));
    return;
  }

  auto *item =
      new QListWidgetItem(fileIcon, tr("Create attachment: %1").arg(p_filter), m_candidateList);
  item->setData(kCandidateKindRole, static_cast<int>(CandidateKind::CreateAttachment));
  item->setData(kCandidateNotebookIdRole, nbId);
  item->setData(kCandidateAttachmentNameRole, p_filter);
  item->setToolTip(p_filter);
  selectFirstSelectableItem();
}

void LocationInputWithBrowseButton::populateNotebookCandidates(const QString &p_filter) {
  m_candidateList->clear();
  QVector<LocationInputNotebook> notebooks;
  if (auto *nbSvc = m_services->get<NotebookCoreService>()) {
    const QJsonArray nbArray = nbSvc->listNotebooks();
    notebooks.reserve(nbArray.size());
    for (const QJsonValue &val : nbArray) {
      const QJsonObject obj = val.toObject();
      LocationInputNotebook nb;
      nb.id = obj.value(QString::fromLatin1(vxcore::kJsonKeyId)).toString();
      nb.name = obj.value(QString::fromLatin1(vxcore::kJsonKeyName)).toString();
      if (!nb.id.isEmpty()) {
        notebooks.append(nb);
      }
    }
  }

  const auto filtered = LocationInputSearchHelper::filterNotebooks(notebooks, p_filter);
  if (filtered.isEmpty()) {
    populateMessageCandidate(tr("No matching notebooks found"));
    return;
  }

  const QIcon nbIcon = style()->standardIcon(QStyle::SP_DriveHDIcon);
  for (const auto &nb : filtered) {
    auto *item = new QListWidgetItem(nbIcon, nb.name, m_candidateList);
    item->setData(kCandidateKindRole, static_cast<int>(CandidateKind::Notebook));
    item->setData(kCandidateNotebookIdRole, nb.id);
    item->setData(kCandidateNotebookNameRole, nb.name);
  }
  selectFirstSelectableItem();
}

void LocationInputWithBrowseButton::populateMessageCandidate(const QString &p_message) {
  m_candidateList->clear();
  auto *item = new QListWidgetItem(p_message, m_candidateList);
  item->setFlags(Qt::NoItemFlags);
  item->setData(kCandidateKindRole, static_cast<int>(CandidateKind::Message));
  m_candidateList->setCurrentRow(-1);
}

void LocationInputWithBrowseButton::populateFileCandidates(const QString &p_notebookId,
                                                           const SearchResult &p_result) {
  m_candidateList->clear();
  if (p_result.m_fileResults.isEmpty()) {
    populateMessageCandidate(tr("No matching items found"));
    return;
  }

  const QIcon fileIcon = style()->standardIcon(QStyle::SP_FileIcon);
  const QIcon folderIcon = style()->standardIcon(QStyle::SP_DirIcon);

  for (const auto &entry : p_result.m_fileResults) {
    const bool isFolder = entry.m_type == SearchResultType::Folder;
    const QString nbId = entry.m_notebookId.isEmpty() ? p_notebookId : entry.m_notebookId;
    auto *item =
        new QListWidgetItem(isFolder ? folderIcon : fileIcon, entry.m_path, m_candidateList);
    item->setData(kCandidateKindRole,
                  static_cast<int>(isFolder ? CandidateKind::Folder : CandidateKind::File));
    item->setData(kCandidateNotebookIdRole, nbId);
    item->setData(kCandidateRelativePathRole, entry.m_path);
    item->setToolTip(entry.m_path);
  }
  selectFirstSelectableItem();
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

  const auto kind = static_cast<CandidateKind>(p_item->data(kCandidateKindRole).toInt());
  const QString notebookId = p_item->data(kCandidateNotebookIdRole).toString();

  if (kind == CandidateKind::Notebook) {
    const QString notebookName = p_item->data(kCandidateNotebookNameRole).toString();
    m_pinnedNotebookId = notebookId;
    m_pinnedNotebookName = notebookName;
    m_selectedCandidateNotebookId.clear();
    m_pendingCreateAttachmentName.clear();

    m_suppressSearch = true;
    m_lineEdit->setText(QStringLiteral("@") + notebookName + QLatin1Char(' '));
    m_lineEdit->setCursorPosition(m_lineEdit->text().size());
    m_suppressSearch = false;

    m_lineEdit->setFocus();
    refreshCandidates(true);
    return true;
  }

  if (kind == CandidateKind::File || kind == CandidateKind::Folder) {
    const QString relativePath = p_item->data(kCandidateRelativePathRole).toString();
    QString absPath;
    if (m_services) {
      if (auto *nbSvc = m_services->get<NotebookCoreService>()) {
        absPath = nbSvc->buildAbsolutePath(notebookId, relativePath);
      }
    }
    if (absPath.isEmpty()) {
      populateMessageCandidate(tr("Unable to resolve selected item path"));
      showAndPositionPopup();
      return false;
    }

    dismissAndInvalidateSearch();
    m_pinnedNotebookId.clear();
    m_pinnedNotebookName.clear();
    m_pendingCreateAttachmentName.clear();
    m_selectedCandidateNotebookId = notebookId;

    m_suppressSearch = true;
    setText(absPath);
    m_suppressSearch = false;
    return true;
  }

  if (kind == CandidateKind::Attachment || kind == CandidateKind::CreateAttachment) {
    const QString filename = p_item->data(kCandidateAttachmentNameRole).toString();
    QString absPath;
    QString resolvedNbId = notebookId;
    if (m_services && !m_currentBufferId.isEmpty()) {
      auto *bufferSvc = m_services->get<BufferService>();
      auto *nbSvc = m_services->get<NotebookCoreService>();
      if (bufferSvc && nbSvc) {
        const Buffer2 buf = bufferSvc->getBufferHandle(m_currentBufferId);
        if (buf.isValid() && buf.isAttachmentSupported()) {
          const auto nodeId = buf.nodeId();
          const QString folder =
              nbSvc->getAttachmentsFolder(nodeId.notebookId, nodeId.relativePath);
          if (!folder.isEmpty()) {
            absPath = QDir(folder).filePath(filename);
            resolvedNbId = nodeId.notebookId;
          }
        }
      }
    }
    if (absPath.isEmpty()) {
      populateMessageCandidate(tr("Unable to resolve attachment path"));
      showAndPositionPopup();
      return false;
    }

    dismissAndInvalidateSearch();
    m_pinnedNotebookId.clear();
    m_pinnedNotebookName.clear();
    m_selectedCandidateNotebookId = resolvedNbId;
    m_pendingCreateAttachmentName =
        (kind == CandidateKind::CreateAttachment) ? filename : QString();

    m_suppressSearch = true;
    setText(absPath);
    m_suppressSearch = false;
    return true;
  }

  return false;
}

bool LocationInputWithBrowseButton::isSelectableItem(const QListWidgetItem *p_item) const {
  if (!p_item) {
    return false;
  }
  const auto kind = static_cast<CandidateKind>(p_item->data(kCandidateKindRole).toInt());
  return kind == CandidateKind::Notebook || kind == CandidateKind::File ||
         kind == CandidateKind::Folder || kind == CandidateKind::Attachment ||
         kind == CandidateKind::CreateAttachment;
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

void LocationInputWithBrowseButton::handleSearchFinished(int p_token,
                                                         const SearchResult &p_result) {
  if (p_token == 0 || p_token != m_activeSearchToken) {
    return;
  }
  m_activeSearchToken = 0;

  if (!m_lineEdit->hasFocus() || m_lineEdit->isReadOnly() || !isVisible()) {
    return;
  }

  ensureCandidatePopup();
  populateFileCandidates(m_pendingSearchNotebookId, p_result);
  showAndPositionPopup();
}

void LocationInputWithBrowseButton::handleSearchFailed(int p_token, const Error &p_error) {
  if (p_token == 0 || p_token != m_activeSearchToken) {
    return;
  }
  m_activeSearchToken = 0;

  if (!m_lineEdit->hasFocus() || m_lineEdit->isReadOnly() || !isVisible()) {
    return;
  }

  ensureCandidatePopup();
  const QString msg = p_error.message().isEmpty() ? tr("Search failed") : p_error.message();
  populateMessageCandidate(msg);
  showAndPositionPopup();
}

void LocationInputWithBrowseButton::handleSearchCancelled(int p_token) {
  if (p_token == 0 || p_token != m_activeSearchToken) {
    return;
  }
  m_activeSearchToken = 0;
}
