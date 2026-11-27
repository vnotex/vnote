#ifndef NOTELINKCONTROLLER_H
#define NOTELINKCONTROLLER_H

#include <QObject>
#include <core/fileopensettings.h>
#include <core/services/notelinkservice.h>
#include <functional>

namespace vnotex {

class Buffer2;
class ServiceLocator;

// UI policy only; dialogs and document edits belong to the owning view.
class NoteLinkController : public QObject {
  Q_OBJECT
public:
  explicit NoteLinkController(ServiceLocator &p_services, QObject *p_parent = nullptr);

  // True means registered, including unresolved identities: callers MUST NOT fall back to paths.
  bool openRegisteredLink(const Buffer2 &p_buffer, const QString &p_destination,
                          const FileOpenSettings &p_settings);
  NoteLinkRepairPlan beginOpenCheck(const Buffer2 &p_buffer,
                                    const std::function<QString()> &p_snapshot,
                                    quint64 p_viewGeneration);
  bool validateRepair(const Buffer2 &p_buffer, const QString &p_text, quint64 p_viewGeneration,
                      const NoteLinkRepairPlan &p_plan);
  bool acceptRepair(const Buffer2 &p_buffer, const QString &p_text, quint64 p_viewGeneration,
                    const NoteLinkRepairPlan &p_plan);

  QVector<NoteLinkRow> links(const Buffer2 &p_buffer, bool p_incoming);
  void activate(const Buffer2 &p_buffer, const NoteLinkRow &p_row, bool p_incoming,
                const FileOpenSettings &p_settings = FileOpenSettings());
  void refreshNotebook(const QString &p_notebookId);
  void resumeMove(const QString &p_transferId);
  static QString statusText(NoteLinkStatus p_status);

signals:
  void statusMessage(const QString &p_message);
  void linksChanged();
  void refreshFinished(const QString &p_notebookId, bool p_ok, const QString &p_message);
  void moveResumeFinished(bool p_ok, const QString &p_message);

private:
  ServiceLocator &m_services;
};

} // namespace vnotex
#endif // NOTELINKCONTROLLER_H
