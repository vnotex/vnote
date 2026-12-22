#include "commandline.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QRegularExpression>

#include "output.h"

using namespace vnotex;

bool vnotex::isCliId(const QString &p_id) {
  static const QRegularExpression pattern(R"(\A[A-Za-z0-9_-]{1,128}\z)");
  return pattern.match(p_id).hasMatch();
}

namespace {
using Action = CommandLine::Action;

CliResult invalid(const QString &p_message) { return {{}, 2, "invalid_arguments", p_message}; }

CliResult invalidCommand() {
  return {{}, 2, "invalid_command", "Unknown command. See vnote-cli --help."};
}

CliResult parseReadOptions(const QCommandLineParser &p_parser, CommandLine &p_options) {
  const auto args = p_parser.positionalArguments();
  Action action;
  if (args == QStringList{"info"}) {
    action = Action::Info;
  } else if (args == QStringList{"doctor"}) {
    action = Action::Doctor;
  } else if (args == QStringList{"notebook", "list"}) {
    action = Action::ListNotebooks;
  } else if (args == QStringList{"notebook", "info"}) {
    action = Action::NotebookInfo;
  } else if (args.size() == 2 && args.first() == "search") {
    action = Action::Search;
    p_options.query = args.last();
    if (p_options.query.isEmpty() || p_options.query.size() > 1024) {
      return invalid("Supply a nonempty search query of at most 1024 UTF-16 units.");
    }
  } else if (args.size() == 2 || args.size() == 3) {
    if (args.first() == "folder" && args.at(1) == "list") {
      action = Action::ListFolder;
    } else if (args.first() == "note" && args.at(1) == "list") {
      action = Action::ListNotes;
    } else if (args.first() == "note" && args.at(1) == "info") {
      action = Action::NoteInfo;
    } else if (args.first() == "note" && args.at(1) == "read") {
      action = Action::ReadNote;
    } else {
      return invalidCommand();
    }
    if (args.size() == 3) {
      p_options.path = args.last().split('/');
      for (const auto &part : std::as_const(p_options.path)) {
        if (part.isEmpty() || part == "." || part == ".." || part.contains('\\') ||
            part.contains(':')) {
          return invalid("Use a notebook-relative path with / between names.");
        }
      }
    }
  } else {
    return invalidCommand();
  }

  for (const auto *option : {"notebook", "notebook-id", "id", "cursor", "limit", "offset"}) {
    if (p_parser.values(option).size() > 1 ||
        (p_parser.isSet(option) && p_parser.value(option).isEmpty())) {
      return invalid("Supply each selector or page option once with a nonempty value.");
    }
  }
  const bool listing = action == Action::ListFolder || action == Action::ListNotes;
  const bool read = action == Action::ReadNote;
  const bool note = read || action == Action::NoteInfo;
  const bool search = action == Action::Search;
  const bool needsBook = listing || note || action == Action::NotebookInfo;
  p_options.notebookName = p_parser.value("notebook");
  p_options.notebookId = p_parser.value("notebook-id");
  p_options.nodeId = p_parser.value("id");
  const int books = p_parser.isSet("notebook") + p_parser.isSet("notebook-id");
  if (books > 1 || (needsBook && !books) || (!needsBook && !search && books) ||
      (p_parser.isSet("notebook-id") && !isCliId(p_options.notebookId))) {
    return invalid("Select a single notebook by name or stable ID for notebook commands.");
  }
  if (p_parser.isSet("id")) {
    if ((!note && !listing) || !p_options.path.isEmpty() || !isCliId(p_options.nodeId)) {
      return invalid("Use --id instead of a note or folder path.");
    }
  } else if (note && p_options.path.isEmpty()) {
    return invalid("Supply a note path or --id.");
  }
  p_options.live = p_parser.isSet("live");
  p_options.names = p_parser.isSet("names");
  if ((p_options.live && !read) || (p_options.names && !search)) {
    return invalid("Use --live only with note read and --names only with search.");
  }
  const bool page = p_options.json && (listing || read) && p_parser.isSet("limit");
  if (p_parser.isSet("limit")) {
    p_options.limit = p_parser.value("limit").toInt();
    const int maximum = search ? 50 : read ? 131072 : 200;
    if ((!page && !search) || p_options.limit < 1 || p_options.limit > maximum) {
      return invalid(
          "Invalid --limit. Use 1-50 for search, 1-200 for JSON lists or 1-131072 for JSON reads.");
    }
  }
  p_options.cursor = p_parser.value("cursor");
  if (p_parser.isSet("cursor") || p_parser.isSet("offset")) {
    if (!page || p_options.cursor.isEmpty() || p_options.cursor.size() > 2048 ||
        read != p_parser.isSet("offset")) {
      return invalid(
          "Continue with --json --limit and --cursor; note read also requires --offset.");
    }
    if (read) {
      p_options.offset = p_parser.value("offset").toLongLong();
      if (p_options.offset <= 0 || p_options.offset > 16 * 1024 * 1024) {
        return invalid("Invalid UTF-8 byte offset.");
      }
    }
  }
  p_options.action = action;
  return {};
}
} // namespace

CliResult vnotex::parseCommandLine(const QStringList &p_args, CommandLine &p_options) {
  QCommandLineParser parser;
  parser.setApplicationDescription(
      "Read open VNote notebooks. Supply VNOTE_API_TOKEN in the process environment.\n"
      "VNOTE_API_URL defaults to http://127.0.0.1:18765/api/v1 (127.0.0.1 or [::1] only).");
  parser.addOption({{"h", "help"}, "Show commands and options."});
  parser.addVersionOption();
  parser.addOptions(
      {{"auth", "Authentication mode (required: client).", "mode"},
       {"backend", "Connection mode (required: http).", "mode"},
       {"timeout", "Overall deadline in seconds (1-300, default 30).", "seconds"},
       {{"n", "notebook"}, "Exact authorized notebook name.", "name"},
       {"notebook-id", "Stable notebook ID instead of a name.", "id"},
       {"id", "Stable folder or note ID instead of a path.", "id"},
       {"live", "Request unsaved editor content for note read."},
       {"names", "Search names instead of saved content."},
       {"limit", "Search hits (1-50) or one JSON page (1-200 nodes or 1-131072 UTF-8 bytes).", "n"},
       {"cursor", "Continue a JSON page using its nextCursor.", "cursor"},
       {"offset", "UTF-8 byte position for a note continuation.", "bytes"},
       {"json", "Write a single JSON result to stdout."},
       {{"q", "quiet"}, "Suppress normal human-readable output."},
       {"verbose", "Report HTTP request stages on stderr."}});
  parser.addPositionalArgument(
      "command",
      "info             Show API version, capabilities and limits.\n"
      "doctor           Check authenticated access and visible notebooks.\n"
      "notebook list    List granted open notebooks.\n"
      "notebook info    Show the selected notebook.\n"
      "folder list [path]  List direct children (default: root).\n"
      "note list [path]    List non-folder children.\n"
      "note info <path>    Show note metadata.\n"
      "note read <path>    Read saved text or use --live.\n"
      "search <query>      Search selected or all visible notebooks.",
      "<command>");

  // A malformed option can consume --json as its missing value. Preserve M1's
  // diagnostic format, but only publish parsed options for a valid command.
  const auto separator = p_args.indexOf("--");
  const auto json = p_args.indexOf("--json");
  p_options.json = json >= 0 && (separator < 0 || json < separator);
  if (!parser.parse(p_args)) {
    // Do not echo an unrecognized argument: it may contain a credential.
    return {{}, 2, "invalid_arguments", "Invalid arguments. See vnote-cli --help."};
  }
  CommandLine parsed;
  parsed.json = parser.isSet("json");
  p_options.json = parsed.json || p_options.json;
  parsed.quiet = parser.isSet("quiet");
  parsed.verbose = parser.isSet("verbose");
  if (parser.isSet("help") || p_args.size() == 1) {
    p_options = parsed;
    return {QJsonObject{{"help", parser.helpText()}}};
  }
  if (parser.isSet("version")) {
    p_options = parsed;
    p_options.action = CommandLine::Action::Version;
    return {QJsonObject{{"version", QCoreApplication::applicationVersion()}}};
  }

  const auto command = parseReadOptions(parser, parsed);
  if (command.exitCode) {
    return command;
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
    parsed.timeoutSeconds = parser.value("timeout").toInt();
    if (parsed.timeoutSeconds < 1 || parsed.timeoutSeconds > 300) {
      return {{}, 2, "invalid_timeout", "--timeout must be between 1 and 300 seconds."};
    }
  }
  p_options = std::move(parsed);
  return {};
}
