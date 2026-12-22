#include "../commandline.h"
#include "../notebookclient.h"
#include "../operations.h"
#include "../output.h"

#include <QJsonArray>

using namespace vnotex;

namespace {
using Op = owneripc::ManagementAction;

CliResult listTags(NotebookClient &p_client, const QByteArray &p_body) {
  auto result = p_client.request("/owner", p_body);
  if (result.exitCode) {
    return result;
  }
  const auto items = result.data.value("items");
  if (result.data.size() != 1 || !items.isArray()) {
    return invalidResponse();
  }
  for (const auto &item : items.toArray()) {
    const auto tag = item.toObject();
    if (tag.size() != 2 || tag.value("name").toString().isEmpty() ||
        !tag.value("parent").isString()) {
      return invalidResponse();
    }
  }
  return result;
}
} // namespace

CliResult vnotex::runManagementCommand(NotebookClient &p_client, const CommandLine &p_options,
                                       const QJsonArray &p_notebooks) {
  auto request = p_options.owner;
  const auto action = request.action;
  auto &target = action == Op::CreateFolder ? request.parentId : request.nodeId;
  auto resolution = resolveTarget(p_client, p_options, p_notebooks, request.notebookId, target);
  if (resolution.exitCode) {
    return resolution;
  }
  if (action == Op::ListTags) {
    return listTags(p_client, owneripc::encodeManagement(request));
  }

  // Validate terminal operations against the resulting identity, not necessarily the source.
  QString book = request.notebookId;
  QString id = request.nodeId;
  if (action == Op::MoveNote || action == Op::MoveFolder) {
    if (request.destinationNotebookId.isEmpty()) {
      request.destinationNotebookId = book;
    } else if (request.destinationNotebookId != book) {
      book = request.destinationNotebookId;
      id.clear(); // A cross-notebook transfer may assign a new node ID.
    }
    if (!p_options.destinationPath.isEmpty()) {
      CommandLine destination;
      destination.action = CommandLine::Action::ListFolder;
      destination.notebookId = book;
      destination.path = p_options.destinationPath;
      resolution = resolveTarget(p_client, destination, p_notebooks, book, request.parentId);
      if (resolution.exitCode) {
        return resolution;
      }
    }
  } else if (action == Op::CloseNotebook || action == Op::CreateTag || action == Op::DeleteTag) {
    id = book;
  }
  return executeMutation(p_client,
                         {book, id, "POST", {}, owneripc::encodeManagement(request), {}, true});
}
