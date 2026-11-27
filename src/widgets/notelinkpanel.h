#ifndef NOTELINKPANEL_H
#define NOTELINKPANEL_H

#include <QModelIndex>
#include <QWidget>
#include <core/services/buffer2.h>
#include <core/services/notelinkservice.h>

class QAction;
class QLabel;
class QTabWidget;

namespace vnotex {
class InlineBanner;
class LocationList2;
class NoteLinkController;
class ServiceLocator;

class NoteLinkPanel : public QWidget {
  Q_OBJECT
public:
  explicit NoteLinkPanel(ServiceLocator &p_services, QWidget *p_parent = nullptr);
  void setBuffer(const Buffer2 &p_buffer);
  void setNotebookId(const QString &p_notebookId);
  void setPanelVisible(bool p_visible);
  LocationList2 *outgoingList() const { return m_outgoing; }
  LocationList2 *incomingList() const { return m_incoming; }

private:
  void refresh();
  void fillList(LocationList2 *p_list, bool p_incoming);
  const NoteLinkRow *rowForIndex(const QModelIndex &p_index, bool p_incoming) const;
  void activate(const QModelIndex &p_index, bool p_incoming);
  void updateResumeAction();
  void confirmRefresh();
  QString notebookLabel(const QString &p_notebookId) const;

  ServiceLocator &m_services;
  NoteLinkController *m_controller = nullptr;
  Buffer2 m_buffer;
  QString m_notebookId;
  QLabel *m_title = nullptr;
  InlineBanner *m_banner = nullptr;
  QTabWidget *m_tabs = nullptr;
  LocationList2 *m_outgoing = nullptr;
  LocationList2 *m_incoming = nullptr;
  QAction *m_refreshAction = nullptr;
  QAction *m_resumeAction = nullptr;
  QVector<QVector<NoteLinkRow>> m_outgoingRows;
  QVector<QVector<NoteLinkRow>> m_incomingRows;
  QModelIndex m_selectedOutgoing;
  QModelIndex m_selectedIncoming;
  bool m_visible = false;
  bool m_dirty = true;
  bool m_refreshing = false;
};
} // namespace vnotex
#endif // NOTELINKPANEL_H
