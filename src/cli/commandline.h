#ifndef VNOTEX_CLI_COMMANDLINE_H
#define VNOTEX_CLI_COMMANDLINE_H

#include <QStringList>

namespace vnotex {
struct CliResult;

struct CommandLine {
  enum class Action { Help, Version, Info, ListNotebooks };
  Action action = Action::Help;
  int timeoutSeconds = 30;
  bool json = false;
  bool quiet = false;
  bool verbose = false;
};

CliResult parseCommandLine(const QStringList &p_args, CommandLine &p_options);
} // namespace vnotex

#endif // VNOTEX_CLI_COMMANDLINE_H
