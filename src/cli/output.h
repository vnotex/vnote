#ifndef VNOTEX_CLI_OUTPUT_H
#define VNOTEX_CLI_OUTPUT_H

#include <QJsonObject>

namespace vnotex {
struct CommandLine;

struct CliResult {
  QJsonObject data;
  int exitCode = 0;
  QString code;
  QString message;
};

int writeResult(const CommandLine &p_options, const CliResult &p_result);
} // namespace vnotex

#endif // VNOTEX_CLI_OUTPUT_H
