#include "commandline.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QRegularExpression>

#include "operations.h"
#include "output.h"

using namespace vnotex;

bool vnotex::isCliId(const QString &p_id) {
  static const QRegularExpression pattern(R"(\A[A-Za-z0-9_-]{1,128}\z)");
  return pattern.match(p_id).hasMatch();
}

bool vnotex::validNoteName(const QString &p_name) {
  return p_name.size() <= 255 && !p_name.contains('/') && !p_name.contains('\\') &&
         !p_name.contains(':') && p_name.lastIndexOf('.') > 0 && !p_name.endsWith('.') &&
         !p_name.endsWith(' ');
}

QString vnotex::defaultNoteFormat(const QString &p_name) {
  return p_name.endsWith(".txt", Qt::CaseInsensitive) ? QStringLiteral("text")
                                                      : QStringLiteral("markdown");
}

bool vnotex::validClientToken(const QByteArray &p_token) {
  static const QRegularExpression bearer(R"(\A[0-9a-f]{32}\.[A-Za-z0-9_-]{43}\z)");
  return p_token.size() == 76 && bearer.match(QString::fromLatin1(p_token)).hasMatch();
}

namespace {
using Action = CommandLine::Action;
using Op = owneripc::ManagementAction;

CliResult invalid(const QString &p_message) { return {{}, 2, "invalid_arguments", p_message}; }

CliResult invalidCommand() {
  return {{}, 2, "invalid_command", "Unknown command. See vnote-cli --help."};
}

bool relativePath(const QString &p_text, QStringList &p_path) {
  p_path = p_text.split('/');
  for (const auto &part : std::as_const(p_path)) {
    if (part.isEmpty() || part == "." || part == ".." || part.contains('\\') ||
        part.contains(':')) {
      return false;
    }
  }
  return true;
}

bool managementCommand(const QStringList &p_args, Op &p_action) {
  static constexpr struct {
    const char *noun;
    const char *verb;
    Op action;
  } commands[] = {{"notebook", "create", Op::CreateNotebook},
                  {"notebook", "open", Op::OpenNotebook},
                  {"notebook", "close", Op::CloseNotebook},
                  {"folder", "create", Op::CreateFolder},
                  {"folder", "rename", Op::RenameFolder},
                  {"folder", "move", Op::MoveFolder},
                  {"note", "move", Op::MoveNote},
                  {"tag", "list", Op::ListTags},
                  {"tag", "create", Op::CreateTag},
                  {"tag", "add", Op::AddTag},
                  {"tag", "remove", Op::RemoveTag},
                  {"tag", "delete", Op::DeleteTag}};
  for (const auto &command : commands) {
    if (p_args.first() == command.noun && p_args.at(1) == command.verb) {
      p_action = command.action;
      return true;
    }
  }
  return false;
}

CliResult parseManagementOptions(const QCommandLineParser &p_parser, CommandLine &p_options) {
  auto &request = p_options.owner;
  const auto action = request.action;
  const bool directory = action == Op::CreateNotebook || action == Op::OpenNotebook;
  const bool move = action == Op::MoveFolder || action == Op::MoveNote;
  const bool conditional = move || action == Op::RenameFolder;
  const bool tag = action == Op::CreateTag || action == Op::DeleteTag || action == Op::AddTag ||
                   action == Op::RemoveTag;
  if (p_parser.isSet("input") || p_parser.isSet("stdin") || p_parser.isSet("format")) {
    return invalid("Management commands do not take note content or --format.");
  }
  if (p_parser.isSet("confirm") != (action == Op::CloseNotebook || action == Op::DeleteTag) ||
      p_parser.optionNames().count("confirm") > 1) {
    return invalid("Specify --confirm once for notebook close or recursive tag delete only.");
  }
  if (directory) {
    request.type = p_parser.isSet("type") ? p_parser.value("type") : QStringLiteral("bundled");
    if (request.type != "bundled" && request.type != "raw") {
      return invalid("Use --type bundled or --type raw.");
    }
  } else if (p_parser.isSet("type")) {
    return invalid("Only notebook create and open take --type.");
  }
  if (p_parser.isSet("tag") != tag ||
      p_parser.isSet("name") != (action == Op::CreateNotebook || action == Op::RenameFolder)) {
    return invalid("Use --tag for tag changes and --name for notebook create or folder rename.");
  }
  request.name = p_parser.value(tag ? "tag" : "name");
  if (action == Op::CreateFolder) {
    if (p_options.path.isEmpty()) {
      return invalid("Supply the new folder's relative path.");
    }
    request.name = p_options.path.takeLast();
    p_options.nodeId = p_parser.value("parent-id");
    if (p_parser.isSet("parent-id") && (!isCliId(p_options.nodeId) || !p_options.path.isEmpty())) {
      return invalid("Use --parent-id with a single folder name, not a path.");
    }
  } else if (p_parser.isSet("parent-id")) {
    return invalid("Use --parent-id only for folder or note creation.");
  }
  if (request.name.size() > 255 || request.name.trimmed() != request.name ||
      !request.name.isValidUtf16()) {
    return invalid("Use a name of at most 255 characters without surrounding whitespace.");
  }
  if (action == Op::CreateFolder || action == Op::RenameFolder) {
    const auto &name = request.name;
    if (name.startsWith('.') || name.endsWith('.') || name.contains('/') || name.contains('\\') ||
        name.contains(':')) {
      return invalid("Supply one folder name, not a path.");
    }
  }
  request.expectedVersion = p_parser.value("if-match");
  if (conditional != p_parser.isSet("if-match") ||
      (conditional && !validPrecondition(request.expectedVersion))) {
    return invalid("Specify --if-match with the observed metadataVersion for rename or move.");
  }
  if (move) {
    request.parentId = p_parser.value("to-id");
    request.destinationNotebookId = p_parser.value("to-notebook-id");
    if (p_parser.isSet("to") == p_parser.isSet("to-id") ||
        (p_parser.isSet("to-id") && !isCliId(request.parentId)) ||
        (p_parser.isSet("to-notebook-id") && !isCliId(request.destinationNotebookId))) {
      return invalid("Select --to <folder> or --to-id <id> and optionally --to-notebook-id <id>.");
    }
    const auto to = p_parser.value("to");
    if (p_parser.isSet("to") && to != "." && !relativePath(to, p_options.destinationPath)) {
      return invalid("Use a notebook-relative destination folder or --to . for the root.");
    }
  } else if (p_parser.isSet("to") || p_parser.isSet("to-id") || p_parser.isSet("to-notebook-id")) {
    return invalid("Only a move takes a destination.");
  }
  return {};
}

CliResult parseWriteOptions(const QCommandLineParser &p_parser, CommandLine &p_options) {
  const bool create = p_options.action == Action::CreateNote;
  const bool rename = p_options.action == Action::RenameNote;
  const bool input = p_options.action == Action::AppendNote ||
                     p_options.action == Action::EditNote ||
                     p_options.action == Action::ReplaceNote;
  const bool conditional = input || rename || p_options.action == Action::TrashNote;
  if (p_parser.isSet("type") || p_parser.isSet("tag") || p_parser.isSet("confirm") ||
      p_parser.isSet("to") || p_parser.isSet("to-id") || p_parser.isSet("to-notebook-id")) {
    return invalid("This command does not take management options.");
  }
  p_options.inputFile = p_parser.value("input");
  p_options.fromStdin = p_parser.isSet("stdin");
  if (p_options.fromStdin && !p_options.inputFile.isEmpty()) {
    return invalid("Choose either --stdin or --input, not both.");
  }
  if (!create && p_options.hasInput() != input) {
    return invalid("Only create, append, edit and replace take input. Supply --stdin or --input.");
  }
  p_options.expectedVersion = p_parser.value("if-match");
  if (conditional != p_parser.isSet("if-match") ||
      (conditional && !validPrecondition(p_options.expectedVersion))) {
    return invalid(
        "Use --if-match with one observed version for append, edit, replace, rename or trash.");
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
    p_options.format =
        p_parser.isSet("format") ? p_parser.value("format") : defaultNoteFormat(p_options.name);
    if (p_options.format != "markdown" && p_options.format != "text") {
      return invalid("Use --format markdown or --format text.");
    }
  } else if (p_parser.isSet("format") || p_parser.isSet("parent-id")) {
    return invalid("Only note create accepts --format or --parent-id.");
  } else if (rename) {
    p_options.name = p_parser.value("name");
  }
  if ((create || rename) && !validNoteName(p_options.name)) {
    return invalid("Supply a single filename with an explicit extension.");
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
    } else if (args.first() == "note" && args.at(1) == "trash") {
      action = Action::TrashNote;
    } else if (managementCommand(args, p_options.owner.action)) {
      action = Action::Management;
    } else {
      return invalidCommand();
    }
    if (action == Action::Management && (p_options.owner.action == Op::CreateNotebook ||
                                         p_options.owner.action == Op::OpenNotebook)) {
      if (args.size() != 3 || args.last().trimmed().isEmpty() || args.last().startsWith(':') ||
          !args.last().isValidUtf16()) {
        return invalid("Supply an explicit notebook directory.");
      }
      auto &root = p_options.owner.root;
      root = QDir::cleanPath(
          QDir::current().absoluteFilePath(QDir::fromNativeSeparators(args.last())));
      if (!QDir::isAbsolutePath(root) || QDir(root).isRoot()) {
        return invalid("Select a notebook directory other than the filesystem root.");
      }
    } else if (args.size() == 3 && !relativePath(args.last(), p_options.path)) {
      return invalid("Use a notebook-relative path with / between names.");
    }
  } else {
    return invalidCommand();
  }

  for (const auto *option :
       {"notebook", "notebook-id", "id", "cursor", "limit", "offset", "parent-id", "format",
        "input", "if-match", "name", "type", "tag", "to", "to-id", "to-notebook-id"}) {
    if (p_parser.values(option).size() > 1 ||
        (p_parser.isSet(option) && p_parser.value(option).isEmpty())) {
      return invalid("Supply each option once with a nonempty value.");
    }
  }
  p_options.action = action;
  const bool listing = action == Action::ListFolder || action == Action::ListNotes;
  const bool read = action == Action::ReadNote;
  const auto op = p_options.owner.action;
  const bool target = p_options.management()
                          ? (op == Op::RenameFolder || op == Op::MoveFolder || op == Op::MoveNote ||
                             op == Op::AddTag || op == Op::RemoveTag)
                          : read || action == Action::NoteInfo ||
                                (p_options.mutates() && action != Action::CreateNote);
  const bool search = action == Action::Search;
  const bool needsBook = listing || target || action == Action::NotebookInfo ||
                         action == Action::CreateNote ||
                         (p_options.management() && p_options.owner.root.isEmpty());
  p_options.notebookName = p_parser.value("notebook");
  p_options.notebookId = p_parser.value("notebook-id");
  p_options.nodeId = p_parser.value("id");
  const int books = p_parser.isSet("notebook") + p_parser.isSet("notebook-id");
  if (books > 1 || (needsBook && !books) || (!needsBook && !search && books) ||
      (p_parser.isSet("notebook-id") && !isCliId(p_options.notebookId))) {
    return invalid("Select a single notebook by name or stable ID for notebook commands.");
  }
  if (p_parser.isSet("id")) {
    if ((!target && !listing) || !p_options.path.isEmpty() || !isCliId(p_options.nodeId)) {
      return invalid("Use --id instead of a note or folder path.");
    }
  } else if (target && p_options.path.isEmpty()) {
    return invalid("Supply a note or folder path or --id.");
  } else if (p_options.management() && !target && op != Op::CreateFolder &&
             !p_options.path.isEmpty()) {
    return invalid("This command does not take a node path.");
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
  return p_options.management() ? parseManagementOptions(p_parser, p_options)
                                : parseWriteOptions(p_parser, p_options);
}
} // namespace

CliResult vnotex::parseCommandLine(const QStringList &p_args, CommandLine &p_options) {
  QCommandLineParser parser;
  parser.setApplicationDescription(
      "Access the running desktop, or use exclusive local access when VNote is closed.\n"
      "VNOTE_API_TOKEN selects restricted access. VNOTE_API_URL pins HTTP.\n"
      "HTTP defaults to http://127.0.0.1:18765/api/v1 (127.0.0.1 or [::1] only).");
  parser.addOption({{"h", "help"}, "Show commands and options."});
  parser.addVersionOption();
  parser.addOptions(
      {{"auth", "Authentication mode: owner or restricted client.", "mode"},
       {"backend",
        "Connection mode: auto (default), ipc, http or local. Never retries on a different "
        "backend.",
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
       {"if-match",
        "Observed contentVersion for content edits, metadataVersion for rename/move, "
        "or noteStateVersion for trash.",
        "version"},
       {"parent-id", "Create inside this folder instead of using a relative path.", "id"},
       {"format", "Create markdown or text (default: text for .txt, otherwise markdown).", "type"},
       {"name", "Notebook name for create or new leaf name for rename (include note extension).",
        "name"},
       {"type", "Notebook type for create/open: bundled (default) or raw.", "type"},
       {"to", "Move into this relative folder; use . for the notebook root.", "folder"},
       {"to-id", "Move into this folder ID instead of --to.", "id"},
       {"to-notebook-id", "Move to another bundled notebook by ID.", "id"},
       {"tag", "Tag name for tag changes.", "name"},
       {"confirm", "Required for notebook close and recursive tag delete."},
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
      "note trash <path>   Recycle only; requires --if-match (clients: HTTP and notes:trash).\n"
      "operation get <id>  Check a write once without replaying it.\n"
      "search <query>      Search selected or all visible notebooks.\n"
      "rpc                 Read one client-only v1 JSON request from stdin; return JSON.\n"
      "\nOwner only (IPC or local):\n"
      "notebook create <directory>  Create and register with --name [--type bundled|raw].\n"
      "notebook open <directory>    Register an existing directory [--type bundled|raw].\n"
      "notebook close --confirm     Unregister without deleting files; raw profile IDs are lost.\n"
      "folder create <path>         Create a folder, optionally under --parent-id.\n"
      "folder rename <path>         Rename using --name and --if-match.\n"
      "folder move <path>           Move using --to or --to-id and --if-match.\n"
      "note move <path>             Same destination options and --if-match as folder move.\n"
      "tag list                     List tags in a bundled notebook.\n"
      "tag create --tag <name>      Create a tag.\n"
      "tag add <path> --tag <name>  Tag a note.\n"
      "tag remove <path> --tag <name>  Untag a note.\n"
      "tag delete --tag <name> --confirm  Delete a tag and descendants from the notebook.",
      "<command>");

  // A malformed option can consume --json as its missing value. Preserve M1's
  // diagnostic format, but only publish parsed options for a valid command.
  const auto separator = p_args.indexOf("--");
  const auto json = p_args.indexOf("--json");
  p_options.json = json >= 0 && (separator < 0 || json < separator);
  const bool valid = parser.parse(p_args);
  const auto args = parser.positionalArguments();
  const bool rpc = args.value(0) == "rpc" || p_args.value(1) == "rpc";
  if (rpc) {
    p_options.json = true;
    p_options.requestId = QJsonValue::Null;
  }
  if (!valid) {
    // Do not echo an unrecognized argument: it may contain a credential.
    return {{}, 2, "invalid_arguments", "Invalid arguments. See vnote-cli --help."};
  }
  CommandLine parsed;
  if (rpc) {
    if (args.size() != 1)
      return invalid("rpc takes one JSON request on stdin.");
    for (const auto &option : parser.optionNames()) {
      if (option != "auth" && option != "backend" && option != "timeout" && option != "json")
        return invalid("Unsupported rpc option.");
    }
    parsed.requestId = QJsonValue::Null;
  }
  parsed.json = rpc || parser.isSet("json");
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

  if (!rpc) {
    const auto command = parseOptions(parser, parsed);
    if (command.exitCode)
      return command;
  }
  if (parser.values("auth").size() > 1 || parser.values("backend").size() > 1 ||
      parser.values("timeout").size() > 1) {
    return invalid("Specify each connection option at most once.");
  }
  const auto auth = parser.value("auth");
  const auto backend = parser.value("backend");
  if ((parser.isSet("auth") && auth != "owner" && auth != "client") ||
      (parser.isSet("backend") && backend != "auto" && backend != "ipc" && backend != "http" &&
       backend != "local")) {
    return invalid("Use --auth owner|client with --backend auto|ipc|http|local.");
  }
  // Even an empty or invalid client setting must not silently grant owner access.
  const bool hasUrl = qEnvironmentVariableIsSet("VNOTE_API_URL");
  parsed.restricted = rpc || auth == "client" || backend == "http" || hasUrl ||
                      qEnvironmentVariableIsSet("VNOTE_API_TOKEN");
  if (parsed.restricted && parsed.management()) {
    return {
        {}, 4, "permission_denied", "This command requires owner access via IPC or local mode."};
  }
  if (parsed.restricted && backend == "local" && parsed.action == Action::TrashNote) {
    return {{}, 4, "permission_denied", "Clients can only trash notes over HTTP with notes:trash."};
  }
  if (parsed.restricted && (auth == "owner" || backend == "ipc")) {
    return invalid("Owner access cannot be combined with client credentials or HTTP settings.");
  }
  if (backend == "local") {
    if (hasUrl) {
      return invalid("Unset VNOTE_API_URL before selecting offline access.");
    }
    if (parsed.live || parsed.action == CommandLine::Action::GetOperation) {
      return {{}, 8, "unsupported_mode", "Live reads and operation lookup require the desktop."};
    }
    parsed.backend = CommandLine::Backend::Local;
  } else if (hasUrl || backend == "http") {
    parsed.backend = CommandLine::Backend::Http;
  } else {
    parsed.backend = backend == "ipc" ? CommandLine::Backend::Ipc : CommandLine::Backend::Auto;
  }
  if (parser.isSet("timeout")) {
    parsed.timeoutSeconds = parser.value("timeout").toInt();
    if (parsed.timeoutSeconds < 1 || parsed.timeoutSeconds > 300) {
      return {{}, 2, "invalid_timeout", "--timeout must be between 1 and 300 seconds."};
    }
  }
  p_options = std::move(parsed);
  if (rpc) {
    const auto request = readRpcRequest(p_options);
    if (request.exitCode)
      return request;
    if (!validClientToken(qgetenv("VNOTE_API_TOKEN")))
      return {{}, 3, "invalid_token", "Set VNOTE_API_TOKEN to a valid VNote client token."};
    if (p_options.backend == CommandLine::Backend::Local &&
        (p_options.live || p_options.action == Action::GetOperation))
      return {{}, 8, "unsupported_mode", "Live reads and operation lookup require the desktop."};
  }
  return {};
}
