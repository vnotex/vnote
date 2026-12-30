#ifndef VNOTEX_ADDTODOTASKSCONTROLLER_H
#define VNOTEX_ADDTODOTASKSCONTROLLER_H

#include <QDate>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <core/nodeidentifier.h>
#include <core/tododocument.h>

#include "todobackingfile.h"

namespace vnotex {

class ServiceLocator;

class AddTodoTasksController : public QObject {
  Q_OBJECT
public:
  explicit AddTodoTasksController(ServiceLocator &p_services, QObject *p_parent = nullptr);
  ~AddTodoTasksController() override;

  // Must be set before loadBackend(); production uses ConfigMgr2's default root.
  void setDefaultNotebookPathForTest(const QString &p_path);
  void setSourceFile(const QString &p_filePath, const QString &p_notebookId = {});
  QString buildSourceNote() const;

  bool loadBackend(QString *p_error);

  const TodoDocument &getDocument() const { return m_document; }
  const QString &getFilePath() const { return m_filePath; }
  const QString &getSelectedListKey() const { return m_selectedListKey; }
  QString getSelectedListDisplayName() const;
  QVector<TodoListDestination> getListDestinations() const;

  const QDate &getDueDate() const { return m_dueDate; }
  bool isSubmitting() const { return m_submitting; }

  void setSelectedListKey(const QString &p_listKey);
  void setDueDate(const QDate &p_dueDate);

  // Returns false synchronously on immediate validation/dispatch failure (sets p_error).
  // Returns true once async submission is in flight; emits submitFinished() on completion.
  bool submitTasks(const QStringList &p_titles, QString *p_error);
  void cancelPendingEdit();

signals:
  void submitFinished(bool p_saved, bool p_installed, const QString &p_error);

private:
  ServiceLocator &m_services;
  TodoDocument m_document;
  NodeIdentifier m_node;
  QString m_filePath;
  QString m_notebookRoot;
  QString m_selectedListKey;
  QDate m_dueDate;
  QString m_defaultNotebookPathForTest;
  QString m_sourceFilePath;
  QString m_sourceNotebookId;
  quint64 m_generation = 0;
  int m_editToken = 0;
  bool m_loaded = false;
  QString m_pendingTaskKey;
  bool m_submitting = false;
};

} // namespace vnotex

#endif // VNOTEX_ADDTODOTASKSCONTROLLER_H
