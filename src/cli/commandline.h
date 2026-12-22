#ifndef VNOTEX_CLI_COMMANDLINE_H
#define VNOTEX_CLI_COMMANDLINE_H

#include <QDeadlineTimer>
#include <QJsonObject>
#include <QStringList>
#include <integrations/owneripc/management.h>

namespace vnotex {
struct CliResult;

struct CommandLine {
  enum class Action {
    Help,
    Version,
    Info,
    Doctor,
    ListNotebooks,
    NotebookInfo,
    ListFolder,
    ListNotes,
    NoteInfo,
    ReadNote,
    Search,
    CreateNote,
    AppendNote,
    EditNote,
    ReplaceNote,
    RenameNote,
    TrashNote,
    Management,
    GetOperation
  };
  Action action = Action::Help;
  enum class Backend { None, Auto, Http, Ipc, Local };
  Backend backend = Backend::None;
  bool restricted = false;
  int timeoutSeconds = 30;
  bool json = false;
  QJsonValue requestId{QJsonValue::Undefined};
  bool quiet = false;
  bool verbose = false;
  QString notebookName, notebookId, nodeId;
  QStringList path;
  QString query, cursor;
  int limit = 0;
  qint64 offset = 0;
  bool live = false;
  bool names = false;
  QString name, format, expectedVersion, operationId, inputFile;
  owneripc::ManagementRequest owner;
  QStringList destinationPath;
  bool fromStdin = false;
  QJsonObject input;
  QDeadlineTimer deadline;

  bool rpc() const { return !requestId.isUndefined(); }
  bool needsInput() const { return fromStdin || !inputFile.isEmpty(); }
  bool hasInput() const { return needsInput() || !input.isEmpty(); }
  bool management() const { return action == Action::Management; }
  bool registration() const {
    using Op = owneripc::ManagementAction;
    return management() && (owner.action == Op::CreateNotebook ||
                            owner.action == Op::OpenNotebook || owner.action == Op::CloseNotebook);
  }
  bool mutates() const {
    return action == Action::CreateNote || action == Action::AppendNote ||
           action == Action::EditNote || action == Action::ReplaceNote ||
           action == Action::RenameNote || action == Action::TrashNote ||
           (management() && owner.mutates());
  }
};

bool isCliId(const QString &p_id);
bool validNoteName(const QString &p_name);
QString defaultNoteFormat(const QString &p_name);
bool validClientToken(const QByteArray &p_token);
CliResult readRpcRequest(CommandLine &p_options);
CliResult parseCommandLine(const QStringList &p_args, CommandLine &p_options);
} // namespace vnotex

#endif // VNOTEX_CLI_COMMANDLINE_H
