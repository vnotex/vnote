#include "graphviewwindowcontroller.h"

#include "notelinkcontroller.h"
#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <algorithm>
#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>

using namespace vnotex;

namespace {
QString occurrenceId(const NoteLinkRow &p_row) {
  QJsonArray identity{p_row.sourceId, p_row.targetId, p_row.url, p_row.sourceStart,
                      p_row.sourceEnd};
  if (!p_row.nodeId.isEmpty()) {
    identity.append(p_row.nodeId);
  }
  return QStringLiteral("link-") +
         QString::fromLatin1(
             QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                                      QCryptographicHash::Sha256)
                 .toHex());
}

QString linkId(const QPair<QString, QString> &p_endpoints) {
  const QJsonArray identity{p_endpoints.first, p_endpoints.second};
  return QStringLiteral("edge-") +
         QString::fromLatin1(
             QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                                      QCryptographicHash::Sha256)
                 .toHex());
}

QJsonObject occurrenceData(const NoteLinkRow &p_row) {
  QJsonObject data{{QStringLiteral("sourceId"), p_row.sourceId},
                   {QStringLiteral("targetId"), p_row.targetId},
                   {QStringLiteral("url"), p_row.url},
                   {QStringLiteral("context"), p_row.context},
                   {QStringLiteral("lineNumber"), p_row.lineNumber},
                   {QStringLiteral("columnStart"), p_row.columnStart},
                   {QStringLiteral("columnEnd"), p_row.columnEnd},
                   {QStringLiteral("sourceStart"), p_row.sourceStart},
                   {QStringLiteral("sourceEnd"), p_row.sourceEnd},
                   {QStringLiteral("status"), static_cast<int>(p_row.target.status)},
                   {QStringLiteral("error"), p_row.target.error},
                   {QStringLiteral("pendingTransferId"), p_row.target.pendingTransferId},
                   {QStringLiteral("needsRefresh"), p_row.needsRefresh}};
  if (!p_row.nodeId.isEmpty()) {
    data.insert(QStringLiteral("nodeId"), p_row.nodeId);
  }
  return data;
}

QJsonObject edgeData(const NoteLinkRow &p_row, bool p_incoming) {
  return {{QStringLiteral("sourceId"), p_row.sourceId},
          {QStringLiteral("targetId"), p_row.targetId},
          {QStringLiteral("url"), p_row.url},
          {QStringLiteral("incoming"), p_incoming},
          {QStringLiteral("status"), static_cast<int>(p_row.target.status)},
          {QStringLiteral("error"), p_row.target.error},
          {QStringLiteral("pendingTransferId"), p_row.target.pendingTransferId},
          {QStringLiteral("lazy"), true}};
}

QString edgeKey(const NoteLinkRow &p_row) {
  const QJsonArray identity{p_row.sourceId, p_row.targetId, p_row.url};
  return QString::fromLatin1(
      QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                               QCryptographicHash::Sha256)
          .toHex());
}

void sortOccurrences(QStringList &p_ids,
                     const QHash<QString, GraphViewWindowController::Occurrence> &p_occurrences) {
  std::sort(p_ids.begin(), p_ids.end(),
            [&p_occurrences](const QString &first, const QString &second) {
              const auto &a = p_occurrences.constFind(first)->row;
              const auto &b = p_occurrences.constFind(second)->row;
              const bool aHasLoc = a.sourceStart >= 0 || !a.nodeId.isEmpty();
              const bool bHasLoc = b.sourceStart >= 0 || !b.nodeId.isEmpty();
              if (aHasLoc != bHasLoc)
                return aHasLoc;
              if (a.sourceStart >= 0 && b.sourceStart >= 0 && a.sourceStart != b.sourceStart)
                return a.sourceStart < b.sourceStart;
              if (a.nodeId != b.nodeId)
                return a.nodeId < b.nodeId;
              if (a.url != b.url)
                return a.url < b.url;
              return first < second;
            });
}
} // namespace

GraphViewWindowController::GraphViewWindowController(ServiceLocator &p_services,
                                                     const QString &p_rootId, QObject *p_parent)
    : QObject(p_parent), m_services(p_services), m_rootId(p_rootId) {
  m_requestedNodes.append(m_rootId);
  m_pendingNodes.insert(m_rootId);
  m_links = new NoteLinkController(p_services, this);
  connect(m_links, &NoteLinkController::linksChanged, this, &GraphViewWindowController::invalidate);
  connect(m_links, &NoteLinkController::statusMessage, this, [this](const QString &text) {
    emit message(text, true, text == NoteLinkController::statusText(NoteLinkStatus::Unavailable));
  });
  connect(m_links, &NoteLinkController::refreshFinished, this,
          &GraphViewWindowController::actionStateChanged);
  connect(m_links, &NoteLinkController::moveResumeFinished, this,
          [this](bool ok, const QString &text) { emit message(text, !ok); });
  if (auto *hooks = m_services.get<HookManager>()) {
    const QPointer<GraphViewWindowController> guard(this);
    for (const auto &name : {HookNames::NotebookAfterOpen, HookNames::NotebookAfterClose,
                             HookNames::NotebookAfterClone}) {
      m_hooks.append(hooks->addAction(name, [guard](HookContext &, const QVariantMap &) {
        if (guard) {
          ++guard->m_refreshContextGeneration;
          guard->invalidate();
        }
      }));
    }
  }
}

GraphViewWindowController::~GraphViewWindowController() {
  if (auto *hooks = m_services.get<HookManager>()) {
    for (const auto id : m_hooks)
      hooks->removeAction(id);
  }
}

void GraphViewWindowController::setVisible(bool p_visible) {
  m_visible = p_visible;
  scheduleRebuild();
}

void GraphViewWindowController::invalidate() {
  ++m_invalidation;
  for (const auto &id : m_requestedNodes)
    m_pendingNodes.insert(id);
  m_dirty = true;
  scheduleRebuild();
  emit actionStateChanged();
}

bool GraphViewWindowController::isTraversedNode(const QString &p_id) const {
  return m_neighborhoods.contains(p_id);
}

bool GraphViewWindowController::validateRoot(NoteLinkService &p_service) {
  const auto root = p_service.resolve(m_rootId);
  if (root.status == NoteLinkStatus::Unique)
    return true;
  emit message(root.error.isEmpty() ? NoteLinkController::statusText(root.status) : root.error,
               true, root.status == NoteLinkStatus::Unavailable);
  return false;
}

void GraphViewWindowController::expandNode(const QString &p_id) {
  if (!m_visible || !m_nodeIndexes.contains(p_id) ||
      (!m_queryError.isEmpty() && p_id != m_rootId) || isTraversedNode(p_id) ||
      m_pendingNodes.contains(p_id))
    return;
  auto *service = m_services.get<NoteLinkService>();
  if (!service || !validateRoot(*service))
    return;
  if (p_id == m_rootId) {
    // Explicit retry after a root failure restores the retained exploration as well.
    invalidate();
    return;
  }
  const auto target = service->resolve(p_id);
  if (target.status != NoteLinkStatus::Unique) {
    emit message(target.error.isEmpty() ? NoteLinkController::statusText(target.status)
                                        : target.error,
                 true, target.status == NoteLinkStatus::Unavailable);
    return;
  }
  if (!m_requestedNodes.contains(p_id))
    m_requestedNodes.append(p_id);
  m_pendingNodes.insert(p_id);
  m_dirty = true;
  scheduleRebuild();
}

void GraphViewWindowController::scheduleRebuild() {
  if (!m_visible || !m_dirty || m_queued || m_building)
    return;
  m_queued = true;
  QTimer::singleShot(0, this, [this]() {
    m_queued = false;
    if (m_visible && m_dirty && !m_building)
      rebuild();
  });
}

QString GraphViewWindowController::notebookLabel(const QString &p_id) const {
  if (p_id.isEmpty())
    return {};
  const auto *notebooks = m_services.get<NotebookCoreService>();
  const auto name =
      notebooks ? notebooks->getNotebookConfig(p_id).value(QStringLiteral("name")).toString()
                : QString();
  return name.isEmpty() ? p_id : name;
}

void GraphViewWindowController::rebuild() {
  m_building = true;
  m_dirty = false;
  const auto invalidation = m_invalidation;
  const QPointer<GraphViewWindowController> guard(this);
  const auto rootId = m_rootId;
  const auto requested = m_requestedNodes;
  const auto pending = m_pendingNodes;
  auto neighborhoods = m_neighborhoods;
  auto occurrences = m_occurrences;
  auto linkOccurrences = m_linkOccurrences;
  auto loadedLinks = m_loadedLinks;
  auto knownNodes = m_nodes;
  auto nodeIndexes = m_nodeIndexes;
  auto *service = m_services.get<NoteLinkService>();
  QString error;
  NoteLinkLocation root;
  if (!service || rootId.isEmpty()) {
    error = tr("The graph note identity or note link service is unavailable.");
  } else {
    root = service->resolve(rootId);
    if (root.status != NoteLinkStatus::Unique)
      error = root.error.isEmpty() ? NoteLinkController::statusText(root.status) : root.error;
  }
  const auto label = root.node.relativePath.isEmpty() ? rootId : root.node.relativePath;
  const auto rootLabel = label.isEmpty() ? tr("Unavailable note") : label;
  const auto rootTopic =
      root.node.relativePath.isEmpty() ? rootLabel : QFileInfo(root.node.relativePath).fileName();
  const auto graphRoot = rootId.isEmpty() ? QStringLiteral("unavailable-root") : rootId;
  if (knownNodes.isEmpty()) {
    nodeIndexes.insert(graphRoot, 0);
    knownNodes.append({graphRoot, rootTopic, -1});
  }
  if (error.isEmpty())
    knownNodes[0].topic = rootTopic;
  const auto rememberNode = [&](const QString &id, const NodeIdentifier &location,
                                const QString &queryId) {
    if (id == graphRoot)
      return;
    const auto topic =
        location.relativePath.isEmpty() ? QString() : QFileInfo(location.relativePath).fileName();
    const auto found = nodeIndexes.constFind(id);
    if (found != nodeIndexes.cend()) {
      if (!topic.isEmpty())
        knownNodes[found.value()].topic = topic;
      return;
    }
    const auto parent = nodeIndexes.value(queryId, 0);
    nodeIndexes.insert(id, knownNodes.size());
    knownNodes.append({id, topic.isEmpty() ? id : topic, parent});
  };
  const auto absorbEdges = [&](QVector<NoteLinkRow> &rows, bool incoming, const QString &queryId,
                               QVector<EdgeEntry> &members) {
    members.reserve(rows.size());
    for (auto &row : rows) {
      const auto key = edgeKey(row);
      const auto source =
          row.sourceId.isEmpty() ? QStringLiteral("unresolved-") + key : row.sourceId;
      const auto target =
          row.targetId.isEmpty() ? QStringLiteral("unresolved-") + key : row.targetId;
      rememberNode(source, row.source, queryId);
      rememberNode(target, row.target.node, queryId);
      members.append({std::move(row), incoming});
    }
  };
  const auto interrupted = [&]() { return invalidation != m_invalidation || !m_visible; };
  QSet<QString> processed;
  QStringList warnings;
  if (error.isEmpty()) {
    for (const auto &queryId : requested) {
      if (!pending.contains(queryId))
        continue;
      QString queryError;
      auto outgoing = service->linkEdges(queryId, false, &queryError);
      if (!guard)
        return;
      if (interrupted())
        break;
      QVector<NoteLinkRow> incoming;
      if (queryError.isEmpty())
        incoming = service->linkEdges(queryId, true, &queryError);
      if (!guard)
        return;
      if (interrupted())
        break;
      processed.insert(queryId);
      if (!queryError.isEmpty()) {
        neighborhoods.remove(queryId);
        if (queryId == rootId) {
          error = queryError;
          break;
        }
        warnings.append(tr("Could not reveal links for %1: %2")
                            .arg(knownNodes.at(nodeIndexes.value(queryId)).topic, queryError));
        continue;
      }
      Neighborhood neighborhood;
      absorbEdges(outgoing, false, queryId, neighborhood.outgoing);
      absorbEdges(incoming, true, queryId, neighborhood.incoming);
      if (outgoing.isEmpty() && incoming.isEmpty() && queryId != rootId)
        rememberNode(queryId, service->resolve(queryId).node, queryId);
      neighborhoods.insert(queryId, std::move(neighborhood)); // Empty success is traversed too.
    }
  }
  if (interrupted()) {
    m_dirty = true;
    m_building = false;
    scheduleRebuild();
    return;
  }

  QJsonArray nodes;
  QJsonArray edges;
  QHash<QString, QVector<EdgeEntry>> linkEdges;
  QHash<QString, QPair<QString, QString>> linkEndpoints;
  QVector<UnavailableTarget> unavailableTargets;
  if (error.isEmpty()) {
    struct LinkGroup {
      QString id;
      QPair<QString, QString> endpoints;
      QVector<EdgeEntry> entries;
    };
    QVector<LinkGroup> groups;
    QHash<QPair<QString, QString>, qsizetype> groupIndexes;
    QHash<QString, int> edgeDirections;
    const auto append = [&](const QVector<EdgeEntry> &members, bool incoming) {
      for (const auto &entry : members) {
        const auto key = edgeKey(entry.row);
        auto &mask = edgeDirections[key];
        const bool first = mask == 0;
        mask |= incoming ? 2 : 1;
        if (!first)
          continue;
        const QPair<QString, QString> endpoints{
            entry.row.sourceId.isEmpty() ? QStringLiteral("unresolved-") + key : entry.row.sourceId,
            entry.row.targetId.isEmpty() ? QStringLiteral("unresolved-") + key
                                         : entry.row.targetId};
        auto group = groupIndexes.constFind(endpoints);
        qsizetype index;
        if (group == groupIndexes.cend()) {
          index = groups.size();
          groupIndexes.insert(endpoints, index);
          groups.append({linkId(endpoints), endpoints, {}});
        } else {
          index = group.value();
        }
        groups[index].entries.append({entry.row, incoming});
      }
    };
    for (const auto &id : requested) {
      const auto neighborhood = neighborhoods.constFind(id);
      if (neighborhood == neighborhoods.cend())
        continue;
      append(neighborhood->outgoing, false);
      append(neighborhood->incoming, true);
    }
    for (auto &group : groups) {
      std::sort(group.entries.begin(), group.entries.end(),
                [](const EdgeEntry &a, const EdgeEntry &b) { return a.row.url < b.row.url; });
      linkEndpoints.insert(group.id, group.endpoints);
      linkEdges.insert(group.id, group.entries);
    }
    for (const auto &group : groups) {
      for (const auto &entry : group.entries) {
        if (entry.row.target.status != NoteLinkStatus::Unavailable)
          continue;
        const auto sourcePath = entry.row.source.relativePath.isEmpty()
                                    ? entry.row.sourceId
                                    : entry.row.source.relativePath;
        unavailableTargets.append({sourcePath, entry.row.url, entry.row.targetId});
      }
    }
    std::sort(unavailableTargets.begin(), unavailableTargets.end(),
              [](const UnavailableTarget &a, const UnavailableTarget &b) {
                if (a.url != b.url)
                  return a.url < b.url;
                if (a.sourcePath != b.sourcePath)
                  return a.sourcePath < b.sourcePath;
                return a.targetId < b.targetId;
              });
    unavailableTargets.erase(std::unique(unavailableTargets.begin(), unavailableTargets.end()),
                             unavailableTargets.end());
    // Invalidate lazy occurrence caches for links that disappeared or whose endpoints were
    // re-queried.
    for (auto it = loadedLinks.begin(); it != loadedLinks.end();) {
      const auto ep = linkEndpoints.constFind(*it);
      if (ep == linkEndpoints.cend() || processed.contains(ep->first) ||
          processed.contains(ep->second)) {
        for (const auto &occId : linkOccurrences.take(*it))
          occurrences.remove(occId);
        it = loadedLinks.erase(it);
      } else {
        ++it;
      }
    }
    // If a link popup is currently selected and its occurrences were invalidated, refresh only
    // that single link so the open popup reflects current source passages immediately.
    const QString selectedLinkCopy = m_selectedLink;
    if (!selectedLinkCopy.isEmpty() && linkEdges.contains(selectedLinkCopy) &&
        !loadedLinks.contains(selectedLinkCopy)) {
      const auto selectedEntries = linkEdges.value(selectedLinkCopy);
      QVector<NoteLinkRow> rawRows;
      QHash<QString, bool> dirByUrl;
      rawRows.reserve(selectedEntries.size());
      for (const auto &entry : selectedEntries) {
        rawRows.append(entry.row);
        dirByUrl.insert(entry.row.url, entry.incoming);
      }
      const auto cacheRevisionBefore = m_cacheRevision;
      auto expanded = service->expandOccurrences(rawRows);
      if (!guard)
        return;
      if (interrupted() || m_selectedLink != selectedLinkCopy ||
          m_cacheRevision != cacheRevisionBefore) {
        m_dirty = true;
        m_building = false;
        scheduleRebuild();
        return;
      }
      QStringList ids;
      ids.reserve(expanded.size());
      for (auto &row : expanded) {
        const auto occId = occurrenceId(row);
        const bool incoming = dirByUrl.value(row.url, false);
        occurrences.insert(occId, {std::move(row), incoming});
        ids.append(occId);
      }
      sortOccurrences(ids, occurrences);
      linkOccurrences.insert(selectedLinkCopy, std::move(ids));
      loadedLinks.insert(selectedLinkCopy);
    }
    // Prune any orphaned occurrence entries not referenced by loadedLinks.
    QSet<QString> liveOccIds;
    for (const auto &lid : loadedLinks) {
      for (const auto &occId : linkOccurrences.value(lid))
        liveOccIds.insert(occId);
    }
    for (auto it = occurrences.begin(); it != occurrences.end();) {
      if (!liveOccIds.contains(it.key()))
        it = occurrences.erase(it);
      else
        ++it;
    }
    for (auto &group : groups) {
      QJsonArray snapshots;
      if (loadedLinks.contains(group.id)) {
        const auto ids = linkOccurrences.value(group.id);
        for (const auto &id : ids) {
          const auto &entry = occurrences.constFind(id).value();
          auto data = occurrenceData(entry.row);
          data.insert(QStringLiteral("id"), id);
          data.insert(QStringLiteral("incoming"), entry.incoming);
          snapshots.append(data);
        }
      } else {
        for (const auto &entry : group.entries)
          snapshots.append(edgeData(entry.row, entry.incoming));
      }
      edges.append(QJsonObject{
          {QStringLiteral("id"), group.id},
          {QStringLiteral("source"), group.endpoints.first},
          {QStringLiteral("target"), group.endpoints.second},
          {QStringLiteral("directed"), true},
          {QStringLiteral("topic"), QString()},
          {QStringLiteral("style"), QJsonObject{{QStringLiteral("vnoteOccurrences"), snapshots}}}});
    }
    QVector<QJsonArray> children(knownNodes.size());
    for (qsizetype i = 1; i < knownNodes.size(); ++i)
      children[knownNodes.at(i).parent].append(knownNodes.at(i).id);
    for (qsizetype i = 0; i < knownNodes.size(); ++i) {
      const auto &node = knownNodes.at(i);
      QJsonObject object{{QStringLiteral("id"), node.id},
                         {QStringLiteral("topic"), node.topic},
                         {QStringLiteral("icons"),
                          QJsonArray{neighborhoods.contains(node.id) ? QStringLiteral("\u25cf")
                                                                     : QStringLiteral("\u25cb")}}};
      if (i == 0 || !children.at(i).isEmpty())
        object.insert(QStringLiteral("children"), children.at(i));
      nodes.append(object);
    }
  } else {
    // Error display is not the retained exploration. Keep other caches and layout parents.
    neighborhoods.remove(rootId);
    processed.insert(rootId);
    loadedLinks.clear();
    linkOccurrences.clear();
    occurrences.clear();
    nodes.append(QJsonObject{{QStringLiteral("id"), graphRoot},
                             {QStringLiteral("topic"), rootTopic},
                             {QStringLiteral("icons"), QJsonArray{QStringLiteral("\u25cb")}},
                             {QStringLiteral("children"), QJsonArray()}});
  }
  const auto projection = QJsonDocument(QJsonObject{{QStringLiteral("schemaVersion"), 1},
                                                    {QStringLiteral("rootId"), graphRoot},
                                                    {QStringLiteral("nodes"), nodes},
                                                    {QStringLiteral("crossLinks"), edges}})
                              .toJson(QJsonDocument::Compact);
  const bool changed = projection != m_projection || error != m_queryError ||
                       unavailableTargets != m_unavailableTargets;
  m_rootLabel = rootLabel;
  m_queryError = error;
  m_projection = projection;
  m_occurrences = std::move(occurrences);
  m_nodes = std::move(knownNodes);
  m_nodeIndexes = std::move(nodeIndexes);
  m_neighborhoods = std::move(neighborhoods);
  m_linkEdges = std::move(linkEdges);
  m_linkEndpoints = std::move(linkEndpoints);
  m_linkOccurrences = std::move(linkOccurrences);
  m_loadedLinks = std::move(loadedLinks);
  m_unavailableTargets = std::move(unavailableTargets);
  ++m_cacheRevision;
  for (const auto &id : processed)
    m_pendingNodes.remove(id);
  m_dirty = error.isEmpty() && !m_pendingNodes.isEmpty();
  if (!error.isEmpty() || !m_linkEdges.contains(m_selectedLink))
    m_selectedLink.clear();
  if (!error.isEmpty() || !m_occurrences.contains(m_selectedOccurrence))
    m_selectedOccurrence.clear();
  m_building = false;
  if (changed) {
    ++m_generation;
    emit graphChanged();
    if (!guard)
      return;
  }
  if (!warnings.isEmpty() && invalidation == m_invalidation) {
    emit message(warnings.join(QLatin1Char('\n')), true);
    if (!guard)
      return;
  }
  emit actionStateChanged();
  if (guard)
    scheduleRebuild();
}

int GraphViewWindowController::unavailableTargetCount() const {
  QSet<QString> distinct;
  for (const auto &entry : m_unavailableTargets)
    distinct.insert(entry.targetId.isEmpty() ? entry.url : entry.targetId);
  return static_cast<int>(distinct.size());
}

void GraphViewWindowController::ensureLinkLoaded(const QString &p_linkId) const {
  const QString linkIdCopy = p_linkId;
  if (!m_queryError.isEmpty() || linkIdCopy.isEmpty() || m_loadedLinks.contains(linkIdCopy))
    return;
  const auto edgeIt = m_linkEdges.constFind(linkIdCopy);
  if (edgeIt == m_linkEdges.cend())
    return;
  auto *service = m_services.get<NoteLinkService>();
  if (!service)
    return;
  const auto entriesCopy = edgeIt.value();
  const auto invalidation = m_invalidation;
  const auto cacheRevision = m_cacheRevision;
  const QPointer<const GraphViewWindowController> guard(this);
  QVector<NoteLinkRow> rawRows;
  QHash<QString, bool> dirByUrl;
  rawRows.reserve(entriesCopy.size());
  for (const auto &entry : entriesCopy) {
    rawRows.append(entry.row);
    dirByUrl.insert(entry.row.url, entry.incoming);
  }
  auto expanded = service->expandOccurrences(rawRows);
  if (!guard || invalidation != m_invalidation || cacheRevision != m_cacheRevision)
    return;
  for (const auto &oldId : m_linkOccurrences.take(linkIdCopy))
    m_occurrences.remove(oldId);
  QStringList ids;
  ids.reserve(expanded.size());
  for (auto &row : expanded) {
    const auto occId = occurrenceId(row);
    const bool incoming = dirByUrl.value(row.url, false);
    m_occurrences.insert(occId, {std::move(row), incoming});
    ids.append(occId);
  }
  sortOccurrences(ids, m_occurrences);
  m_linkOccurrences.insert(linkIdCopy, std::move(ids));
  m_loadedLinks.insert(linkIdCopy);
  ++m_cacheRevision;
}

const GraphViewWindowController::Occurrence *
GraphViewWindowController::occurrence(const QString &p_id) const {
  if (!m_queryError.isEmpty())
    return nullptr;
  const auto it = m_occurrences.constFind(p_id);
  return it == m_occurrences.cend() ? nullptr : &it.value();
}

QStringList GraphViewWindowController::occurrencesForLink(const QString &p_linkId) const {
  const QString linkIdCopy = p_linkId;
  const QPointer<const GraphViewWindowController> guard(this);
  if (m_queryError.isEmpty() && m_linkEdges.contains(linkIdCopy) &&
      !m_loadedLinks.contains(linkIdCopy)) {
    ensureLinkLoaded(linkIdCopy);
    if (!guard)
      return {};
  }
  return m_linkOccurrences.value(linkIdCopy);
}

QString GraphViewWindowController::occurrenceText(const QString &p_id) const {
  const auto *entry = occurrence(p_id);
  if (!entry)
    return {};
  const auto &row = entry->row;
  QString text;
  if (!row.needsRefresh && !row.nodeId.isEmpty()) {
    text = row.context.isEmpty() ? tr("Node %1").arg(row.nodeId) : row.context;
  } else if (!row.needsRefresh && row.lineNumber > 0 && !row.context.isEmpty()) {
    text = tr("Line %1: %2").arg(row.lineNumber).arg(row.context);
  } else {
    text = tr("Source passage unavailable — metadata refresh needed");
  }
  if (row.target.status != NoteLinkStatus::Unique)
    text += QLatin1Char('\n') + NoteLinkController::statusText(row.target.status);
  if (!row.target.error.isEmpty())
    text += QLatin1Char('\n') + row.target.error;
  return text;
}

void GraphViewWindowController::setSelectedLink(const QString &p_linkId) {
  const QString linkIdCopy = p_linkId;
  m_selectedLink =
      m_queryError.isEmpty() && m_linkEdges.contains(linkIdCopy) ? linkIdCopy : QString();
  if (!m_selectedLink.isEmpty())
    ensureLinkLoaded(m_selectedLink);
}

void GraphViewWindowController::selectOccurrence(const QString &p_id) {
  m_selectedOccurrence = m_queryError.isEmpty() && m_occurrences.contains(p_id) ? p_id : QString();
  emit actionStateChanged();
}

void GraphViewWindowController::activateNode(const QString &p_id) {
  if (!m_queryError.isEmpty())
    return;
  auto *links = m_services.get<NoteLinkService>();
  auto *buffers = m_services.get<BufferService>();
  if (!links || !buffers)
    return;
  if (p_id == m_rootId || !m_nodeIndexes.contains(p_id)) {
    emit message(tr("The selected relationship no longer belongs to this graph."), true);
    return;
  }
  if (!validateRoot(*links))
    return;
  const auto target = links->resolve(p_id);
  if (target.status != NoteLinkStatus::Unique) {
    emit message(target.error.isEmpty() ? NoteLinkController::statusText(target.status)
                                        : target.error,
                 true, target.status == NoteLinkStatus::Unavailable);
    return;
  }
  // A node opens the note itself; exact passages and URL anchors belong to LinkWidget rows.
  buffers->openBufferByNodeId(target.targetId, FileOpenSettings());
}

void GraphViewWindowController::activateOccurrence(const QString &p_id) {
  const auto *entry = occurrence(p_id);
  if (!entry || !m_queryError.isEmpty())
    return;
  const auto captured = *entry;
  const auto rootId = captured.incoming ? captured.row.targetId : captured.row.sourceId;
  if (rootId != m_rootId) {
    auto *service = m_services.get<NoteLinkService>();
    if (!service || !validateRoot(*service))
      return;
  }
  // Ordinary untargeted navigation, never the generated preview's forced-read-only settings.
  m_links->activate(rootId, captured.row, captured.incoming, FileOpenSettings());
}

bool GraphViewWindowController::canResumeMove() const {
  const auto *entry = occurrence(m_selectedOccurrence);
  return entry && m_queryError.isEmpty() &&
         entry->row.target.status == NoteLinkStatus::PendingMove &&
         !entry->row.target.pendingTransferId.isEmpty();
}

void GraphViewWindowController::resumeMove() {
  if (!canResumeMove())
    return;
  const auto selected = m_selectedOccurrence;
  const auto captured = *occurrence(selected);
  const auto rootId = captured.incoming ? captured.row.targetId : captured.row.sourceId;
  const auto invalidation = m_invalidation;
  auto *service = m_services.get<NoteLinkService>();
  if (!service)
    return;
  if (rootId != m_rootId && !validateRoot(*service))
    return;
  const QPointer<GraphViewWindowController> guard(this);
  QString error;
  const auto edges = service->linkEdges(rootId, captured.incoming, &error);
  QVector<NoteLinkRow> matching;
  if (error.isEmpty()) {
    for (const auto &edge : edges) {
      if (edge.sourceId == captured.row.sourceId && edge.targetId == captured.row.targetId &&
          edge.url == captured.row.url) {
        matching.append(edge);
      }
    }
  }
  const auto current =
      error.isEmpty() ? service->expandOccurrences(matching) : QVector<NoteLinkRow>();
  if (!guard)
    return;
  bool unchanged = false;
  if (error.isEmpty() && selected == m_selectedOccurrence && invalidation == m_invalidation) {
    for (const auto &row : current) {
      if (occurrenceId(row) == selected && row.target.status == NoteLinkStatus::PendingMove &&
          row.target.pendingTransferId == captured.row.target.pendingTransferId) {
        unchanged = true;
        break;
      }
    }
  }
  if (!unchanged) {
    invalidate();
    if (guard)
      emit message(
          error.isEmpty()
              ? tr("The selected pending move changed. Select its current relationship again.")
              : error,
          true);
    return;
  }
  m_links->resumeMove(captured.row.target.pendingTransferId);
}

void GraphViewWindowController::setRefreshNotebookId(const QString &p_id) {
  if (p_id == m_refreshNotebookId)
    return;
  m_refreshNotebookId = p_id;
  ++m_refreshContextGeneration;
  emit actionStateChanged();
}

QString GraphViewWindowController::refreshNotebookLabel() const {
  return notebookLabel(m_refreshNotebookId);
}

bool GraphViewWindowController::canRefresh() const {
  auto *service = m_services.get<NoteLinkService>();
  auto *notebooks = m_services.get<NotebookCoreService>();
  if (m_rootId.isEmpty() || m_refreshNotebookId.isEmpty() || !service || !notebooks ||
      service->isRefreshRunning())
    return false;
  for (const auto &entry : notebooks->listNotebooks()) {
    if (entry.toObject().value(QStringLiteral("id")).toString() == m_refreshNotebookId)
      return true;
  }
  return false;
}

void GraphViewWindowController::refreshNotebook(const QString &p_id, quint64 p_contextGeneration) {
  if (p_id != m_refreshNotebookId || p_contextGeneration != m_refreshContextGeneration ||
      !canRefresh())
    return;
  const auto root = m_services.get<NoteLinkService>()->resolve(m_rootId);
  if (root.status != NoteLinkStatus::Unique) {
    emit message(root.error.isEmpty() ? NoteLinkController::statusText(root.status) : root.error,
                 true, root.status == NoteLinkStatus::Unavailable);
    return;
  }
  const QPointer<GraphViewWindowController> guard(this);
  m_links->refreshNotebook(p_id);
  if (guard)
    emit actionStateChanged();
}
