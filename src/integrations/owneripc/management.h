#ifndef VNOTEX_OWNERIPC_MANAGEMENT_H
#define VNOTEX_OWNERIPC_MANAGEMENT_H

#include <api/apitypes.h>

namespace vnotex {
class ServiceLocator;
class VNoteApiBackend;

namespace owneripc {
// Private to an authenticated OS owner. Never dispatched by the HTTP router.
enum class ManagementAction {
  CreateNotebook,
  OpenNotebook,
  CloseNotebook,
  CreateFolder,
  RenameFolder,
  MoveFolder,
  MoveNote,
  ListTags,
  CreateTag,
  AddTag,
  RemoveTag,
  DeleteTag
};

struct ManagementRequest {
  ManagementAction action = ManagementAction::ListTags;
  QString notebookId, nodeId, parentId, destinationNotebookId;
  QString name, root, type, expectedVersion;
  bool mutates() const { return action != ManagementAction::ListTags; }
};

QByteArray encodeManagement(const ManagementRequest &p_request);
bool decodeManagement(const QByteArray &p_bytes, ManagementRequest &p_request);

struct ManagementContext {
  ServiceLocator &services;
  VNoteApiBackend &backend;
  const ApiRequestContext &request;
  bool offline;

  bool active() const;
  // Resolve again after callbacks. An empty folder ID denotes the notebook root.
  ApiResult resolve(const QString &p_book, const QString &p_id, bool p_folder,
                    const QString &p_version = {}) const;
};

ApiResult managementError(int p_status, const char *p_code);
ApiResult storageError(int p_error);
bool safeBook(const ManagementContext &p_context, const QString &p_root, const QString &p_id);
ApiResult managementSuccess(const QString &p_notebookId, const QString &p_id);
ApiResult manageNodes(const ManagementContext &p_context, const ManagementRequest &p_command);
ApiResult manageTags(const ManagementContext &p_context, const ManagementRequest &p_command);
ApiResult manage(const ManagementContext &p_context, const ManagementRequest &p_command);
} // namespace owneripc
} // namespace vnotex

#endif // VNOTEX_OWNERIPC_MANAGEMENT_H
