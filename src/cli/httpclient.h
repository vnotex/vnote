#ifndef VNOTEX_CLI_HTTPCLIENT_H
#define VNOTEX_CLI_HTTPCLIENT_H

namespace vnotex {
struct CommandLine;
struct CliResult;

CliResult runHttpCommand(const CommandLine &p_options);
} // namespace vnotex

#endif // VNOTEX_CLI_HTTPCLIENT_H
