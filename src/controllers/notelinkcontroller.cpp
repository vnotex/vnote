#include "notelinkcontroller.h"

#include <QPointer>
#include <QUrl>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>

using namespace vnotex;

NoteLinkController::NoteLinkController(ServiceLocator &p_services, QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {
  if (auto *links = m_services.get<NoteLinkService>()) {
    connect(links, &NoteLinkService::linksChanged, this, &NoteLinkController::linksChanged);
    connect(links, &NoteLinkService::refreshFinished, this, &NoteLinkController::refreshFinished);
    connect(links, &NoteLinkService::moveResumeFinished, this,
            &NoteLinkController::moveResumeFinished);
  }
}

QString NoteLinkController::statusText(NoteLinkStatus p_status) {
  switch (p_status) {
  case NoteLinkStatus::Unique:
    return tr("Available");
  case NoteLinkStatus::Unavailable:
    return tr("Target unavailable (missing or closed notebook)");
  case NoteLinkStatus::Ambiguous:
    return tr("Ambiguous note identity");
  case NoteLinkStatus::PendingMove:
    return tr("Move pending — use Resume move in Graph");
  case NoteLinkStatus::RecoveryError:
    return tr("Note identity requires recovery");
  case NoteLinkStatus::Unsupported:
    return tr("Link metadata is not supported for this note");
  }
  return {};
}

bool NoteLinkController::openRegisteredLink(const Buffer2 &p_buffer, const QString &p_destination,
                                            const FileOpenSettings &p_settings) {
  auto *links = m_services.get<NoteLinkService>();
  if (!links) {
    return false;
  }
  bool registered = false;
  const auto location = links->resolveLink(p_buffer, p_destination, &registered);
  if (!registered) {
    return false;
  }
  if (location.status != NoteLinkStatus::Unique) {
    emit statusMessage(location.error.isEmpty() ? statusText(location.status) : location.error);
    return true;
  }
  auto settings = p_settings;
  settings.m_anchor = QUrl(p_destination).fragment(QUrl::FullyDecoded);
  if (auto *buffers = m_services.get<BufferService>()) {
    // Re-resolve the identity at the actual open boundary, through normal protection/open hooks.
    buffers->openBufferByNodeId(location.targetId, settings);
  }
  return true;
}

NoteLinkRepairPlan NoteLinkController::beginOpenCheck(const Buffer2 &p_buffer,
                                                      const std::function<QString()> &p_snapshot,
                                                      quint64 p_viewGeneration) {
  auto *links = m_services.get<NoteLinkService>();
  if (!links || !links->supports(p_buffer) || !links->claimOpenCheck(p_buffer)) {
    return {};
  }
  QString text;
  QString error;
  if (!BufferService::fetchEditorContent(p_snapshot, &text, &error)) {
    emit statusMessage(error);
    return {};
  }
  auto plan = links->prepareRepair(p_buffer, text, p_viewGeneration);
  if (!plan.error.isEmpty()) {
    emit statusMessage(plan.error);
  }
  return plan;
}

bool NoteLinkController::validateRepair(const Buffer2 &p_buffer, const QString &p_text,
                                        quint64 p_viewGeneration,
                                        const NoteLinkRepairPlan &p_plan) {
  auto *links = m_services.get<NoteLinkService>();
  QString error;
  if (!links || p_buffer.isReadOnly() ||
      !links->validateRepair(p_buffer, p_text, p_viewGeneration, p_plan, &error)) {
    emit statusMessage(error.isEmpty() ? tr("Links changed; no repair was applied") : error);
    return false;
  }
  return true;
}

bool NoteLinkController::acceptRepair(const Buffer2 &p_buffer, const QString &p_text,
                                      quint64 p_viewGeneration, const NoteLinkRepairPlan &p_plan) {
  if (!validateRepair(p_buffer, p_text, p_viewGeneration, p_plan)) {
    return false;
  }
  QString error;
  if (!m_services.get<NoteLinkService>()->rememberRepair(p_buffer, p_plan, &error)) {
    emit statusMessage(error);
    return false;
  }
  return true;
}

QVector<NoteLinkRow> NoteLinkController::links(const QString &p_rootId, bool p_incoming) {
  auto *links = m_services.get<NoteLinkService>();
  if (!links) {
    emit statusMessage(tr("The note link service is unavailable."));
    return {};
  }
  QString error;
  const QPointer<NoteLinkController> guard(this);
  auto rows = links->links(p_rootId, p_incoming, &error);
  if (!guard)
    return {};
  if (!error.isEmpty()) {
    emit statusMessage(error);
  }
  return rows;
}

void NoteLinkController::activate(const QString &p_rootId, const NoteLinkRow &p_row,
                                  bool p_incoming, const FileOpenSettings &p_settings) {
  auto *links = m_services.get<NoteLinkService>();
  auto *buffers = m_services.get<BufferService>();
  if (!links || !buffers) {
    return;
  }
  if (p_rootId.isEmpty() || (p_incoming ? p_row.targetId : p_row.sourceId) != p_rootId) {
    emit statusMessage(tr("The selected relationship no longer belongs to this graph."));
    return;
  }
  const auto root = links->resolve(p_rootId);
  if (root.status != NoteLinkStatus::Unique) {
    emit statusMessage(root.error.isEmpty() ? statusText(root.status) : root.error);
    return;
  }
  const auto identity = p_incoming ? p_row.sourceId : p_row.targetId;
  const auto location = links->resolve(identity);
  if (location.status != NoteLinkStatus::Unique) {
    emit statusMessage(location.error.isEmpty() ? statusText(location.status) : location.error);
    return;
  }
  auto settings = p_settings;
  if (p_incoming) {
    settings.m_lineNumber = -1;
    settings.m_cursorOffset = -1;
    settings.m_anchor.clear();
    settings.m_searchHighlight = {};
    settings.m_sourcePosition = {};
    // Re-query only the selected relationship's current source passages before a normal open.
    // Never jump to a cached line that now belongs to a different occurrence.
    const QPointer<NoteLinkController> guard(this);
    const auto edges = links->linkEdges(p_rootId, true);
    QVector<NoteLinkRow> matching;
    for (const auto &edge : edges) {
      if (edge.sourceId == p_row.sourceId && edge.url == p_row.url &&
          edge.targetId == p_row.targetId) {
        matching.append(edge);
      }
    }
    const auto fresh = links->expandOccurrences(matching);
    if (!guard)
      return;
    bool matched = false;
    if (!p_row.nodeId.isEmpty()) {
      for (const auto &row : fresh) {
        if (row.sourceId == p_row.sourceId && row.url == p_row.url &&
            row.targetId == p_row.targetId && !row.needsRefresh && row.nodeId == p_row.nodeId) {
          settings.m_anchor = row.nodeId;
          matched = true;
          break;
        }
      }
      if (!matched) {
        emit statusMessage(tr("The source node changed; refresh link metadata to reconcile it"));
        if (!guard)
          return;
      }
    } else {
      for (const auto &row : fresh) {
        if (row.sourceId == p_row.sourceId && row.url == p_row.url &&
            row.targetId == p_row.targetId && !row.needsRefresh && row.lineNumber > 0 &&
            row.lineNumber == p_row.lineNumber && row.columnStart == p_row.columnStart &&
            row.columnEnd == p_row.columnEnd && row.context == p_row.context &&
            row.sourceStart >= 0 && row.sourceStart == p_row.sourceStart &&
            row.sourceEnd == p_row.sourceEnd) {
          settings.m_sourcePosition = {row.sourceStart, row.sourceEnd};
          matched = true;
          break;
        }
      }
      if (!matched) {
        emit statusMessage(tr("The source passage changed; refresh link metadata to reconcile it"));
        if (!guard)
          return;
      }
    }
  } else {
    settings.m_anchor = QUrl(p_row.url).fragment(QUrl::FullyDecoded);
  }
  buffers->openBufferByNodeId(identity, settings);
}

void NoteLinkController::refreshNotebook(const QString &p_notebookId) {
  if (auto *links = m_services.get<NoteLinkService>(); links && !p_notebookId.isEmpty()) {
    links->refreshNotebook(p_notebookId);
  }
}

void NoteLinkController::resumeMove(const QString &p_transferId) {
  if (auto *links = m_services.get<NoteLinkService>(); links && !p_transferId.isEmpty()) {
    links->resumeMove(p_transferId);
  }
}
