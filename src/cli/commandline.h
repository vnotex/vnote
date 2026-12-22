#ifndef VNOTEX_CLI_COMMANDLINE_H
#define VNOTEX_CLI_COMMANDLINE_H

#include <QDeadlineTimer>
#include <QJsonObject>
#include <QStringList>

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
    GetOperation
  };
  Action action = Action::Help;
  enum class Backend { None, Auto, Http, Ipc, Local };
  Backend backend = Backend::None;
  bool restricted = false;
  int timeoutSeconds = 30;
  bool json = false;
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
  bool fromStdin = false;
  QJsonObject input;
  QDeadlineTimer deadline;

  bool hasInput() const { return fromStdin || !inputFile.isEmpty(); }
  bool mutates() const {
    return action == Action::CreateNote || action == Action::AppendNote ||
           action == Action::EditNote || action == Action::ReplaceNote ||
           action == Action::RenameNote;
  }
};

bool isCliId(const QString &p_id);
CliResult parseCommandLine(const QStringList &p_args, CommandLine &p_options);
} // namespace vnotex

#endif // VNOTEX_CLI_COMMANDLINE_H
