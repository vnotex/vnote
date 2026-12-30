#ifndef VNOTEX_TODOBACKINGFILE_H
#define VNOTEX_TODOBACKINGFILE_H

#include <QString>
#include <QVector>

#include <functional>

#include <core/nodeidentifier.h>
#include <core/tododocument.h>

namespace vnotex {

class ServiceLocator;

struct TodoListDestination {
  QString m_label;
  QString m_key;
  bool m_checked = false;
};

namespace TodoBackingFile {

struct EnsureCallbacks {
  std::function<void(const NodeIdentifier &, const QString &)> m_onOwnershipResolved;
  std::function<bool()> m_isStillValid;
};

bool samePath(const QString &p_left, const QString &p_right);
bool linkedPath(const QString &p_path);

bool resolveFile(ServiceLocator &p_services, const QString &p_path, NodeIdentifier *p_node,
                 QString *p_canonical, QString *p_error, bool p_allowMissing = false,
                 const QString &p_knownNotebookRoot = {}, const QString &p_knownFilePath = {});

bool ensureBackingFile(ServiceLocator &p_services, const QString &p_path, NodeIdentifier *p_node,
                       QString *p_canonical, QString *p_error,
                       const EnsureCallbacks &p_callbacks = {},
                       const QString &p_knownNotebookRoot = {},
                       const QString &p_knownFilePath = {});

QString resolveDefault(ServiceLocator &p_services, const QString &p_defaultNotebookPathForTest,
                       QString *p_error, const std::function<bool()> &p_isStillValid = {});

bool isTasksDestination(const TodoDocument &p_document, const QString &p_key);
QString destinationDisplayName(const TodoDocument &p_document, const QString &p_key);
QVector<TodoListDestination> buildListDestinations(const TodoDocument &p_document,
                                                   const QString &p_currentKey);

} // namespace TodoBackingFile

} // namespace vnotex

#endif // VNOTEX_TODOBACKINGFILE_H
