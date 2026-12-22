#include "commandline.h"

#include <QCommandLineParser>
#include <QCoreApplication>

#include "output.h"

using namespace vnotex;

CliResult vnotex::parseCommandLine(const QStringList &p_args, CommandLine &p_options) {
  QCommandLineParser parser;
  parser.setApplicationDescription(
      "Discover a running VNote HTTP API. Supply VNOTE_API_TOKEN in the process environment.\n"
      "VNOTE_API_URL defaults to http://127.0.0.1:18765/api/v1 (127.0.0.1 or [::1] only).");
  parser.addOption({{"h", "help"}, "Show commands and options."});
  parser.addVersionOption();
  parser.addOptions({{"auth", "Authentication mode (required: client).", "mode"},
                     {"backend", "Connection mode (required: http).", "mode"},
                     {"timeout", "Overall deadline in seconds (1-300, default 30).", "seconds"},
                     {"json", "Write a single JSON result to stdout."},
                     {{"q", "quiet"}, "Suppress normal human-readable output."},
                     {"verbose", "Report HTTP request stages on stderr."}});
  parser.addPositionalArgument("command",
                               "info             Show API version, capabilities and limits.\n"
                               "notebook list    List granted open notebooks.",
                               "<command>");

  // Do not echo parse errors: an unrecognized argument may contain a credential.
  p_options.json = p_args.contains("--json");
  if (!parser.parse(p_args)) {
    return {{}, 2, "invalid_arguments", "Invalid arguments. See vnote-cli --help."};
  }
  p_options.quiet = parser.isSet("quiet");
  p_options.verbose = parser.isSet("verbose");
  if (parser.isSet("help") || p_args.size() == 1) {
    return {QJsonObject{{"help", parser.helpText()}}};
  }
  if (parser.isSet("version")) {
    p_options.action = CommandLine::Action::Version;
    return {QJsonObject{{"version", QCoreApplication::applicationVersion()}}};
  }

  const auto args = parser.positionalArguments();
  const bool info = args == QStringList{"info"};
  if (!info && args != QStringList{"notebook", "list"}) {
    return {{}, 2, "invalid_command", "Expected info or notebook list. See vnote-cli --help."};
  }
  if (parser.values("auth").size() != 1 || parser.values("backend").size() != 1 ||
      parser.values("timeout").size() > 1) {
    return {{}, 2, "invalid_arguments", "Specify --auth client --backend http once."};
  }
  const auto auth = parser.value("auth");
  const auto backend = parser.value("backend");
  if (auth != "client" || backend != "http") {
    if ((auth == "owner" || auth == "client") &&
        QStringList{"http", "auto", "ipc", "local"}.contains(backend)) {
      return {{}, 8, "unsupported_mode", "Only --auth client --backend http is supported."};
    }
    return {{}, 2, "invalid_arguments", "Expected --auth client --backend http."};
  }
  if (parser.isSet("timeout")) {
    p_options.timeoutSeconds = parser.value("timeout").toInt();
    if (p_options.timeoutSeconds < 1 || p_options.timeoutSeconds > 300) {
      return {{}, 2, "invalid_timeout", "--timeout must be between 1 and 300 seconds."};
    }
  }
  p_options.action = info ? CommandLine::Action::Info : CommandLine::Action::ListNotebooks;
  return {};
}
