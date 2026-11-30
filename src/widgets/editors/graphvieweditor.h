#ifndef GRAPHVIEWEDITOR_H
#define GRAPHVIEWEDITOR_H

#include <QPointer>
#include <QTimer>
#include <m3/qt/editor.h>

class QHideEvent;

namespace vnotex {
class ServiceLocator;
class GraphViewWindowController;

// Native canvas without a Buffer2 adapter, source-edit handler, resource loader or writer.
class GraphViewEditor : public m3::qt::MindMapEditor {
  Q_OBJECT
public:
  GraphViewEditor(ServiceLocator &p_services, GraphViewWindowController &p_controller,
                  QWidget *p_parent = nullptr);
  void applyConfig();
  bool loadProjection(const QByteArray &p_json);
  const QString &selectedOccurrenceId() const { return m_selectedOccurrence; }

signals:
  void nodeOpenRequested(const QString &p_nodeId);
  void nodeExpandRequested(const QString &p_nodeId);
  void occurrenceSelected(const QString &p_occurrenceId);
  void occurrenceActivated(const QString &p_occurrenceId);

protected:
  QWidget *createLinkWidget(const QString &p_linkId) override;
  void onNodeClicked(const QString &p_nodeId) override;
  void onNodeDoubleClicked(const QString &p_nodeId) override;
  void onNodeActivated(const QString &p_nodeId) override;
  void hideEvent(QHideEvent *p_event) override;
  void changeEvent(QEvent *p_event) override;
  bool eventFilter(QObject *p_watched, QEvent *p_event) override;

private:
  void syncLocationState();
  void scheduleExpansion();
  void cancelExpansion();

  ServiceLocator &m_services;
  QPointer<GraphViewWindowController> m_controller;
  QTimer m_expansionTimer;
  QString m_pendingExpansion;
  QString m_locationId;
  QString m_selectedOccurrence;
  QString m_scrollOccurrence;
  int m_scrollOffset = 0;
  quint64 m_nativeGeneration = 0;
  quint64 m_selectionGeneration = 0;
  bool m_loadingProjection = false;
  bool m_loaded = false;
};
} // namespace vnotex
#endif // GRAPHVIEWEDITOR_H
