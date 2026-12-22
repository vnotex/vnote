#include "commandline.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QRegularExpression>

#include "operations.h"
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

CliResult parseWriteOptions(const QCommandLineParser &p_parser, CommandLine &p_options) {
  const bool create = p_options.action == Action::CreateNote;
  const bool rename = p_options.action == Action::RenameNote;
  const bool conditional = p_options.mutates() && !create;
  p_options.inputFile = p_parser.value("input");
  p_options.fromStdin = p_parser.isSet("stdin");
  if (p_options.fromStdin && !p_options.inputFile.isEmpty()) {
    return invalid("Choose either --stdin or --input, not both.");
  }
  if (!create && p_options.hasInput() != (conditional && !rename)) {
    return invalid("Only create, append, edit and replace take input. Supply --stdin or --input.");
  }
  p_options.expectedVersion = p_parser.value("if-match");
  if (conditional != p_parser.isSet("if-match") ||
      (conditional && !validPrecondition(p_options.expectedVersion))) {
    return invalid(
        "Use --if-match with one unquoted observed version for append, edit, replace or rename.");
  }
  if (rename != p_parser.isSet("name")) {
    return invalid("Specify --name only for note rename.");
  }
  if (create) {
    if (p_options.path.isEmpty()) {
      return invalid("Supply the new note's relative path including its extension.");
    }
    p_options.name = p_options.path.takeLast();
    p_options.nodeId = p_parser.value("parent-id");
    if (!p_options.nodeId.isEmpty() && (!isCliId(p_options.nodeId) || !p_options.path.isEmpty())) {
      return invalid("Use --parent-id with a filename, not a path.");
    }
    p_options.format = p_parser.isSet("format") ? p_parser.value("format")
                       : p_options.name.endsWith(".txt", Qt::CaseInsensitive) ? "text"
                                                                              : "markdown";
    if (p_options.format != "markdown" && p_options.format != "text") {
      return invalid("Use --format markdown or --format text.");
    }
  } else if (p_parser.isSet("format") || p_parser.isSet("parent-id")) {
    return invalid("Only note create accepts --format or --parent-id.");
  } else if (rename) {
    p_options.name = p_parser.value("name");
  }
  if (create || rename) {
    const auto &name = p_options.name;
    if (name.size() > 255 || name.contains('/') || name.contains('\\') || name.contains(':') ||
        name.lastIndexOf('.') <= 0 || name.endsWith('.') || name.endsWith(' ')) {
      return invalid("Supply a single filename with an explicit extension.");
    }
  }
  return {};
}

CliResult parseOptions(const QCommandLineParser &p_parser, CommandLine &p_options) {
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
  } else if (args.size() == 3 && args.first() == "operation" && args.at(1) == "get") {
    action = Action::GetOperation;
    p_options.operationId = args.last();
    if (!validOperationId(p_options.operationId)) {
      return invalid("Supply a valid VNote operation ID.");
    }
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
    } else if (args.first() == "note" && args.at(1) == "create") {
      action = Action::CreateNote;
    } else if (args.first() == "note" && args.at(1) == "append") {
      action = Action::AppendNote;
    } else if (args.first() == "note" && args.at(1) == "edit") {
      action = Action::EditNote;
    } else if (args.first() == "note" && args.at(1) == "replace") {
      action = Action::ReplaceNote;
    } else if (args.first() == "note" && args.at(1) == "rename") {
      action = Action::RenameNote;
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

  for (const auto *option : {"notebook", "notebook-id", "id", "cursor", "limit", "offset",
                             "parent-id", "format", "input", "if-match", "name"}) {
    if (p_parser.values(option).size() > 1 ||
        (p_parser.isSet(option) && p_parser.value(option).isEmpty())) {
      return invalid("Supply each option once with a nonempty value.");
    }
  }
  p_options.action = action;
  const bool listing = action == Action::ListFolder || action == Action::ListNotes;
  const bool read = action == Action::ReadNote;
  const bool note =
      read || action == Action::NoteInfo || (p_options.mutates() && action != Action::CreateNote);
  const bool search = action == Action::Search;
  const bool needsBook =
      listing || note || action == Action::NotebookInfo || action == Action::CreateNote;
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
  return parseWriteOptions(p_parser, p_options);
}
} // namespace

CliResult vnotex::parseCommandLine(const QStringList &p_args, CommandLine &p_options) {
  QCommandLineParser parser;
  parser.setApplicationDescription(
      "Access open notebooks over owner IPC, or use --backend local for offline saved reads.\n"
      "VNOTE_API_TOKEN selects restricted access. VNOTE_API_URL requires HTTP.\n"
      "HTTP defaults to http://127.0.0.1:18765/api/v1 (127.0.0.1 or [::1] only).");
  parser.addOption({{"h", "help"}, "Show commands and options."});
  parser.addVersionOption();
  parser.addOptions(
      {{"auth", "Authentication mode: owner or restricted client.", "mode"},
       {"backend", "Connection mode: ipc, http or local (offline reads). No automatic fallback.",
        "mode"},
       {"timeout", "Overall deadline in seconds (1-300, default 30).", "seconds"},
       {{"n", "notebook"}, "Exact authorized notebook name.", "name"},
       {"notebook-id", "Stable notebook ID instead of a name.", "id"},
       {"id", "Stable folder or note ID instead of a path.", "id"},
       {"live", "Request unsaved editor content for note read."},
       {"names", "Search names instead of saved content."},
       {"limit", "Search hits (1-50) or one JSON page (1-200 nodes or 1-131072 UTF-8 bytes).", "n"},
       {"cursor", "Continue a JSON page using its nextCursor.", "cursor"},
       {"offset", "UTF-8 byte position for a note continuation.", "bytes"},
       {"stdin", "Read UTF-8 input from stdin."},
       {"input", "Read UTF-8 input from a local file instead of stdin.", "file"},
       {"if-match", "Observed saved contentVersion, or metadataVersion for rename.", "version"},
       {"parent-id", "Create inside this folder instead of using a relative path.", "id"},
       {"format", "Create markdown or text (default: text for .txt, otherwise markdown).", "type"},
       {"name", "New filename for rename, including extension.", "filename"},
       {"json", "Write a single JSON result to stdout."},
       {{"q", "quiet"}, "Suppress normal human-readable output."},
       {"verbose", "Report request stages on stderr."}});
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
      "note create <path>  Create an empty note or initialize from input.\n"
      "note append <path>  Append input exactly, without a separator.\n"
      "note edit <path>    Replace a unique match using JSON input: oldText and newText.\n"
      "note replace <path> Replace all content with input.\n"
      "note rename <path>  Rename using --name.\n"
      "operation get <id>  Check a write once without replaying it.\n"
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

  const auto command = parseOptions(parser, parsed);
  if (command.exitCode) {
    return command;
  }
  if (parser.values("auth").size() > 1 || parser.values("backend").size() > 1 ||
      parser.values("timeout").size() > 1) {
    return invalid("Specify each connection option at most once.");
  }
  const auto auth = parser.value("auth");
  const auto backend = parser.value("backend");
  if (backend == "auto") {
    return {
        {}, 8, "unsupported_mode", "Automatic handoff is not available. Use ipc, http or local."};
  }
  if ((parser.isSet("auth") && auth != "owner" && auth != "client") ||
      (parser.isSet("backend") && backend != "ipc" && backend != "http" && backend != "local")) {
    return invalid("Use --auth owner|client with --backend ipc|http|local.");
  }
  // Even an empty or invalid client setting must not silently grant owner access.
  const bool hasUrl = qEnvironmentVariableIsSet("VNOTE_API_URL");
  parsed.restricted = auth == "client" || backend == "http" || hasUrl ||
                      qEnvironmentVariableIsSet("VNOTE_API_TOKEN");
  if (parsed.restricted && (auth == "owner" || backend == "ipc")) {
    return invalid("Owner access cannot be combined with client credentials or HTTP settings.");
  }
  if (backend == "local") {
    if (hasUrl) {
      return invalid("Unset VNOTE_API_URL before selecting offline access.");
    }
    if (parsed.live || parsed.mutates() || parsed.action == CommandLine::Action::GetOperation) {
      return {{}, 8, "unsupported_mode", "Offline access supports only saved reads and search."};
    }
    parsed.backend = CommandLine::Backend::Local;
  } else {
    parsed.backend = parsed.restricted ? CommandLine::Backend::Http : CommandLine::Backend::Ipc;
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
