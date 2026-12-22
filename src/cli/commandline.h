#ifndef VNOTEX_CLI_COMMANDLINE_H
#define VNOTEX_CLI_COMMANDLINE_H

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
    Search
  };
  Action action = Action::Help;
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

  bool usesHttp() const { return action != Action::Help && action != Action::Version; }
};

bool isCliId(const QString &p_id);
CliResult parseCommandLine(const QStringList &p_args, CommandLine &p_options);
} // namespace vnotex

#endif // VNOTEX_CLI_COMMANDLINE_H
