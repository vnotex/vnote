#ifndef GRAPHVIEWWINDOWCONTROLLER_H
#define GRAPHVIEWWINDOWCONTROLLER_H

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <core/services/notelinkservice.h>

namespace vnotex {

class NoteLinkController;
class ServiceLocator;

// A source-bound, observational projection. Only explicit refresh/recovery actions write metadata.
class GraphViewWindowController : public QObject {
  Q_OBJECT
public:
  struct Occurrence {
    NoteLinkRow row;
    bool incoming = false;
  };

  struct UnavailableTarget {
    QString sourcePath;
    QString url;
    QString targetId;

    bool operator==(const UnavailableTarget &p_other) const {
      return sourcePath == p_other.sourcePath && url == p_other.url && targetId == p_other.targetId;
    }
  };

  GraphViewWindowController(ServiceLocator &p_services, const QString &p_rootId,
                            QObject *p_parent = nullptr);
  ~GraphViewWindowController() override;

  const QString &rootId() const { return m_rootId; }
  const QString &rootLabel() const { return m_rootLabel; }
  const QString &queryError() const { return m_queryError; }
  const QByteArray &projection() const { return m_projection; }
  quint64 generation() const { return m_generation; }
  const QVector<UnavailableTarget> &unavailableTargets() const { return m_unavailableTargets; }
  int unavailableTargetCount() const;
  const Occurrence *occurrence(const QString &p_id) const;
  QStringList occurrencesForLink(const QString &p_linkId) const;
  QString occurrenceText(const QString &p_id) const;

  void setVisible(bool p_visible);
  void invalidate();
  void expandNode(const QString &p_id);
  bool isTraversedNode(const QString &p_id) const;
  void setSelectedLink(const QString &p_linkId);
  void selectOccurrence(const QString &p_id);
  void activateNode(const QString &p_id);
  void activateOccurrence(const QString &p_id);
  bool canResumeMove() const;
  void resumeMove();

  void setRefreshNotebookId(const QString &p_id);
  const QString &refreshNotebookId() const { return m_refreshNotebookId; }
  quint64 refreshContextGeneration() const { return m_refreshContextGeneration; }
  QString refreshNotebookLabel() const;
  bool canRefresh() const;
  void refreshNotebook(const QString &p_id, quint64 p_contextGeneration);

signals:
  void graphChanged();
  void actionStateChanged();
  void message(const QString &p_text, bool p_error, bool p_unavailableTarget = false);

private:
  struct EdgeEntry {
    NoteLinkRow row;
    bool incoming = false;
  };
  struct Neighborhood {
    QVector<EdgeEntry> outgoing;
    QVector<EdgeEntry> incoming;
  };
  struct KnownNode {
    QString id;
    QString topic;
    qsizetype parent = -1;
  };
  bool validateRoot(NoteLinkService &p_service);
  void scheduleRebuild();
  void rebuild();
  void ensureLinkLoaded(const QString &p_linkId) const;
  QString notebookLabel(const QString &p_id) const;

  ServiceLocator &m_services;
  NoteLinkController *m_links = nullptr;
  const QString m_rootId;
  QString m_rootLabel;
  QString m_queryError;
  QByteArray m_projection;
  mutable QHash<QString, Occurrence> m_occurrences;
  QVector<KnownNode> m_nodes;
  QHash<QString, qsizetype> m_nodeIndexes;
  QStringList m_requestedNodes;
  QSet<QString> m_pendingNodes;
  QHash<QString, Neighborhood> m_neighborhoods;
  QHash<QString, QVector<EdgeEntry>> m_linkEdges;
  QHash<QString, QPair<QString, QString>> m_linkEndpoints;
  mutable QHash<QString, QStringList> m_linkOccurrences;
  mutable QSet<QString> m_loadedLinks;
  QVector<UnavailableTarget> m_unavailableTargets;
  QString m_selectedLink;
  QString m_selectedOccurrence;
  QString m_refreshNotebookId;
  QVector<int> m_hooks;
  quint64 m_generation = 0;
  quint64 m_invalidation = 0;
  mutable quint64 m_cacheRevision = 0;
  quint64 m_refreshContextGeneration = 0;
  bool m_visible = false;
  bool m_dirty = true;
  bool m_queued = false;
  bool m_building = false;
};
} // namespace vnotex
#endif // GRAPHVIEWWINDOWCONTROLLER_H
