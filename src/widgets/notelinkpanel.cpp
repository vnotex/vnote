#include "notelinkpanel.h"

#include "inlinebanner.h"
#include "locationlist2.h"
#include <QAction>
#include <QHash>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QTabWidget>
#include <QToolBar>
#include <QVBoxLayout>
#include <controllers/notelinkcontroller.h>
#include <core/servicelocator.h>
#include <core/services/notebookcoreservice.h>
#include <models/searchresultmodel.h>

using namespace vnotex;

NoteLinkPanel::NoteLinkPanel(ServiceLocator &p_services, QWidget *p_parent)
    : QWidget(p_parent), m_services(p_services) {
  setObjectName(QStringLiteral("noteLinkPanel"));
  m_controller = new NoteLinkController(p_services, this);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  auto *toolbar = new QToolBar(this);
  m_refreshAction = toolbar->addAction(tr("Refresh link metadata"));
  m_refreshAction->setObjectName(QStringLiteral("refreshLinkMetadata"));
  m_refreshAction->setEnabled(false);
  m_resumeAction = toolbar->addAction(tr("Resume move"));
  m_resumeAction->setObjectName(QStringLiteral("resumeNoteLinkMove"));
  m_resumeAction->setEnabled(false);
  layout->addWidget(toolbar);
  m_title = new QLabel(tr("Select a note to see its links"), this);
  m_title->setTextFormat(Qt::PlainText);
  m_title->setWordWrap(true);
  layout->addWidget(m_title);
  m_banner = new InlineBanner(this);
  m_banner->hide();
  layout->addWidget(m_banner);
  m_tabs = new QTabWidget(this);
  m_outgoing = new LocationList2(p_services, m_tabs);
  m_outgoing->setObjectName(QStringLiteral("outgoingNoteLinks"));
  m_incoming = new LocationList2(p_services, m_tabs);
  m_incoming->setObjectName(QStringLiteral("incomingNoteLinks"));
  m_tabs->addTab(m_outgoing, tr("Outgoing"));
  m_tabs->addTab(m_incoming, tr("Backlinks"));
  layout->addWidget(m_tabs);
  setFocusProxy(m_tabs);
  connect(m_refreshAction, &QAction::triggered, this, &NoteLinkPanel::confirmRefresh);
  connect(m_resumeAction, &QAction::triggered, this, [this]() {
    const bool incoming = m_tabs->currentIndex() == 1;
    const auto *row = rowForIndex(incoming ? m_selectedIncoming : m_selectedOutgoing, incoming);
    if (row && row->target.status == NoteLinkStatus::PendingMove &&
        !row->target.pendingTransferId.isEmpty()) {
      const auto transferId = row->target.pendingTransferId;
      m_controller->resumeMove(transferId);
    }
  });
  connect(m_tabs, &QTabWidget::currentChanged, this, &NoteLinkPanel::updateResumeAction);
  connect(m_outgoing, &LocationList2::resultActivated, this,
          [this](const QModelIndex &index) { activate(index, false); });
  connect(m_incoming, &LocationList2::resultActivated, this,
          [this](const QModelIndex &index) { activate(index, true); });
  connect(m_outgoing, &LocationList2::selectedResultsChanged, this,
          [this](const QModelIndexList &indexes) {
            m_selectedOutgoing = indexes.isEmpty() ? QModelIndex() : indexes.first();
            updateResumeAction();
          });
  connect(m_incoming, &LocationList2::selectedResultsChanged, this,
          [this](const QModelIndexList &indexes) {
            m_selectedIncoming = indexes.isEmpty() ? QModelIndex() : indexes.first();
            updateResumeAction();
          });
  connect(m_controller, &NoteLinkController::linksChanged, this, [this]() {
    // Source-snippet acquisition may open/close a private buffer synchronously.
    // Its publication notification must not re-enter the two model replacements.
    if (m_refreshing) {
      return;
    }
    m_dirty = true;
    if (m_visible) {
      refresh();
    }
  });
  connect(m_controller, &NoteLinkController::statusMessage, this, [this](const QString &message) {
    m_banner->setText(message);
    m_banner->setSeverity(InlineBanner::Severity::Warning);
    m_banner->show();
  });
  connect(m_controller, &NoteLinkController::refreshFinished, this,
          [this](const QString &, bool ok, const QString &message) {
            m_refreshAction->setEnabled(!m_notebookId.isEmpty());
            m_banner->setText(message);
            m_banner->setSeverity(ok ? InlineBanner::Severity::Info
                                     : InlineBanner::Severity::Error);
            m_banner->show();
          });
  connect(m_controller, &NoteLinkController::moveResumeFinished, this,
          [this](bool ok, const QString &message) {
            m_banner->setText(message);
            m_banner->setSeverity(ok ? InlineBanner::Severity::Info
                                     : InlineBanner::Severity::Error);
            m_banner->show();
          });
}

void NoteLinkPanel::setBuffer(const Buffer2 &p_buffer) {
  if (m_buffer.id() == p_buffer.id() && m_buffer.nodeId() == p_buffer.nodeId()) {
    return;
  }
  m_buffer = p_buffer;
  m_dirty = true;
  if (m_visible) {
    refresh();
  }
}

void NoteLinkPanel::setNotebookId(const QString &p_notebookId) {
  m_notebookId = p_notebookId;
  const auto *links = m_services.get<NoteLinkService>();
  m_refreshAction->setEnabled(!m_notebookId.isEmpty() && links && !links->isRefreshRunning());
}

void NoteLinkPanel::setPanelVisible(bool p_visible) {
  m_visible = p_visible;
  if (m_visible && m_dirty) {
    refresh();
  }
}

QString NoteLinkPanel::notebookLabel(const QString &p_notebookId) const {
  const auto *notebooks = m_services.get<NotebookCoreService>();
  const auto name =
      notebooks
          ? notebooks->getNotebookConfig(p_notebookId).value(QStringLiteral("name")).toString()
          : QString();
  return name.isEmpty() ? p_notebookId : name;
}

void NoteLinkPanel::refresh() {
  if (m_refreshing) {
    return;
  }
  const QScopedValueRollback<bool> refreshing(m_refreshing, true);
  m_dirty = false;
  m_selectedOutgoing = {};
  m_selectedIncoming = {};
  m_banner->hide();
  m_title->setText(m_buffer.isValid() ? tr("%1\nNotebook: %2")
                                            .arg(m_buffer.nodeId().relativePath,
                                                 notebookLabel(m_buffer.nodeId().notebookId))
                                      : tr("Select a note to see its links"));
  fillList(m_outgoing, false);
  fillList(m_incoming, true);
  updateResumeAction();
}

void NoteLinkPanel::fillList(LocationList2 *p_list, bool p_incoming) {
  QVector<QVector<NoteLinkRow>> groups;
  SearchResult result;
  QHash<QString, int> identities;
  const auto rows =
      m_buffer.isValid() ? m_controller->links(m_buffer, p_incoming) : QVector<NoteLinkRow>();
  for (const auto &row : rows) {
    const auto identity = p_incoming ? row.sourceId : row.targetId;
    int index = identities.value(identity, -1);
    if (index < 0) {
      index = groups.size();
      identities.insert(identity, index);
      groups.append(QVector<NoteLinkRow>());
      const auto node = p_incoming ? row.source : row.target.node;
      SearchFileResult file;
      file.m_id = identity;
      file.m_notebookId = node.notebookId;
      file.m_path = node.relativePath.isEmpty() ? row.url : node.relativePath;
      result.m_fileResults.append(file);
    }
    groups[index].append(row);
    auto &file = result.m_fileResults[index];
    SearchLineMatch match;
    match.m_lineNumber = p_incoming && !row.needsRefresh ? row.lineNumber : -1;
    if (row.needsRefresh) {
      match.m_lineText = tr("%1 — source passage changed; metadata refresh needed").arg(row.url);
    } else if (p_incoming && !row.context.isEmpty()) {
      match.m_lineText = row.context;
      match.m_segments.append({row.columnStart, row.columnEnd});
      match.m_lineText +=
          tr(" [%1: %2]").arg(notebookLabel(row.source.notebookId), row.source.relativePath);
    } else {
      match.m_lineText =
          tr("%1 — %2").arg(row.url, NoteLinkController::statusText(row.target.status));
      if (!row.target.node.notebookId.isEmpty()) {
        match.m_lineText +=
            tr(" [%1: %2]")
                .arg(notebookLabel(row.target.node.notebookId), row.target.node.relativePath);
      }
    }
    file.m_lineMatches.append(match);
    ++file.m_matchCount;
    ++result.m_matchCount;
  }
  (p_incoming ? m_incomingRows : m_outgoingRows) = std::move(groups);
  p_list->getModel()->setSearchResult(result);
}

const NoteLinkRow *NoteLinkPanel::rowForIndex(const QModelIndex &p_index, bool p_incoming) const {
  if (!p_index.isValid()) {
    return nullptr;
  }
  const auto &groups = p_incoming ? m_incomingRows : m_outgoingRows;
  const auto parent = p_index.parent();
  const int group = parent.isValid() ? parent.row() : p_index.row();
  const int occurrence = parent.isValid() ? p_index.row() : 0;
  if (group < 0 || group >= groups.size() || occurrence < 0 || occurrence >= groups[group].size()) {
    return nullptr;
  }
  return &groups[group][occurrence];
}

void NoteLinkPanel::activate(const QModelIndex &p_index, bool p_incoming) {
  const auto *row = rowForIndex(p_index, p_incoming);
  if (row) {
    // Opening can synchronously invalidate the model and its row storage.
    const auto captured = *row;
    m_controller->activate(m_buffer, captured, p_incoming);
  }
}

void NoteLinkPanel::updateResumeAction() {
  const bool incoming = m_tabs->currentIndex() == 1;
  const auto *row = rowForIndex(incoming ? m_selectedIncoming : m_selectedOutgoing, incoming);
  m_resumeAction->setEnabled(row && row->target.status == NoteLinkStatus::PendingMove &&
                             !row->target.pendingTransferId.isEmpty());
}

void NoteLinkPanel::confirmRefresh() {
  const auto notebookId = m_notebookId;
  if (notebookId.isEmpty()) {
    return;
  }
  const QPointer<NoteLinkPanel> guard(this);
  const QPointer<QMessageBox> dialog(
      new QMessageBox(QMessageBox::Question, tr("Refresh link metadata"),
                      tr("Scan ordinary Markdown notes in the selected notebook and update their "
                         "link metadata? Note bodies will not be changed. Protected notes and "
                         "notes with unsaved edits or active saves are skipped. Targets must "
                         "already exist in open notebooks."),
                      QMessageBox::NoButton, window()));
  dialog->setObjectName(QStringLiteral("refreshLinkMetadataDialog"));
  auto *keep = dialog->addButton(tr("Keep unchanged"), QMessageBox::RejectRole);
  auto *refresh = dialog->addButton(tr("Refresh metadata"), QMessageBox::AcceptRole);
  refresh->setAutoDefault(false);
  dialog->setDefaultButton(keep);
  dialog->setEscapeButton(keep);
  dialog->exec();
  const bool accepted = dialog && dialog->clickedButton() == refresh;
  if (dialog) {
    dialog->deleteLater();
  }
  if (!guard || notebookId != m_notebookId || !accepted) {
    return;
  }
  m_refreshAction->setEnabled(false);
  m_controller->refreshNotebook(notebookId);
}
