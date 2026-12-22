#include "commandline.h"

#include <QJsonDocument>

#include "operations.h"
#include "output.h"
#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

namespace {
using Action = CommandLine::Action;

CliResult invalidRequest() {
  return {{}, 2, "invalid_request", "Expected one version 1 RPC request with typed parameters."};
}

// Only two objects (request and flat params) and scalar fields are permitted.
// Count members before Qt coalesces duplicate keys, including escaped aliases.
// Qt also accepts unknown escapes and rounds JSON numbers to doubles; reject
// those spellings before they can change literal note text or a request ID.
int memberCount(QByteArrayView p_bytes) {
  bool quoted = false;
  int members = 0, objects = 0;
  for (qsizetype i = 0; i < p_bytes.size(); ++i) {
    const auto ch = p_bytes[i];
    if (ch == '"') {
      quoted = !quoted;
    } else if (quoted) {
      if (static_cast<unsigned char>(ch) < 0x20)
        return -1;
      if (ch == '\\' &&
          (++i == p_bytes.size() || !QByteArrayView("\"\\/bfnrtu").contains(p_bytes[i])))
        return -1;
    } else if (ch == ':') {
      if (++members > 10)
        return -1;
    } else if (ch == '{') {
      if (++objects > 2)
        return -1;
    } else if (ch >= '0' && ch <= '9') {
      const auto start = i;
      while (i + 1 < p_bytes.size() && p_bytes[i + 1] >= '0' && p_bytes[i + 1] <= '9')
        ++i;
      if ((i > start && ch == '0') || i - start >= 16)
        return -1;
    } else if (p_bytes.sliced(i).startsWith("true")) {
      i += 3;
    } else if (p_bytes.sliced(i).startsWith("false")) {
      i += 4;
    } else if (p_bytes.sliced(i).startsWith("null")) {
      i += 3;
    } else if (!QByteArrayView(" \t\r\n},").contains(ch)) {
      return -1;
    }
  }
  return members;
}

bool validString(const QJsonValue &p_value) {
  if (!p_value.isString())
    return false;
  const auto text = p_value.toString();
  return text.isValidUtf16() && !text.contains(QChar::Null);
}

bool validId(const QJsonValue &p_id) {
  if (p_id.isString())
    return isCliId(p_id.toString());
  const auto number = p_id.toInteger(-1);
  return number >= 0 && number <= 9007199254740991LL;
}

bool selectMethod(const QString &p_method, Action &p_action) {
  static constexpr struct {
    const char *method;
    Action action;
  } methods[] = {{"info", Action::Info},
                 {"doctor", Action::Doctor},
                 {"notebook.list", Action::ListNotebooks},
                 {"notebook.info", Action::NotebookInfo},
                 {"folder.list", Action::ListFolder},
                 {"note.list", Action::ListNotes},
                 {"note.info", Action::NoteInfo},
                 {"note.read", Action::ReadNote},
                 {"note.search", Action::Search},
                 {"note.create", Action::CreateNote},
                 {"note.append", Action::AppendNote},
                 {"note.replace", Action::ReplaceNote},
                 {"note.edit", Action::EditNote},
                 {"note.rename", Action::RenameNote},
                 {"operation.get", Action::GetOperation}};
  for (const auto &entry : methods) {
    if (p_method == QLatin1String(entry.method)) {
      p_action = entry.action;
      return true;
    }
  }
  return false;
}

// Consume exactly the fields for the selected method. No value is ever parsed
// as argv, a URL, a filesystem path, a credential or a transport selection.
bool decodeParams(QJsonObject p_params, CommandLine &p_options) {
  const auto action = p_options.action;
  if (action == Action::Info || action == Action::Doctor || action == Action::ListNotebooks)
    return p_params.isEmpty();
  if (action == Action::GetOperation) {
    p_options.operationId = p_params.take("operationId").toString();
    return p_params.isEmpty() && validOperationId(p_options.operationId);
  }
  const bool search = action == Action::Search;
  const auto bookKey = QLatin1String(vxcore::kJsonKeyNotebookId);
  if (!search || p_params.contains(bookKey)) {
    p_options.notebookId = p_params.take(bookKey).toString();
    if (!isCliId(p_options.notebookId))
      return false;
  }
  if (action == Action::NotebookInfo)
    return p_params.isEmpty();
  const bool listing = action == Action::ListFolder || action == Action::ListNotes;
  const bool read = action == Action::ReadNote;
  const bool create = action == Action::CreateNote;
  if (listing || create) {
    if (p_params.contains("parentId")) {
      p_options.nodeId = p_params.take("parentId").toString();
      if (!isCliId(p_options.nodeId))
        return false;
    }
  } else if (!search) {
    p_options.nodeId = p_params.take("noteId").toString();
    if (!isCliId(p_options.nodeId))
      return false;
  }
  if (listing || read || search) {
    p_options.limit = p_params.contains("limit") ? p_params.take("limit").toInt()
                                                 : (read     ? 65536
                                                    : search ? 50
                                                             : 200);
    if (p_options.limit < 1 || p_options.limit > (read ? 131072 : search ? 50 : 200))
      return false;
  }
  if (search) {
    const auto query = p_params.take("query");
    p_options.query = query.toString();
    if (p_params.contains("names")) {
      const auto names = p_params.take("names");
      if (!names.isBool())
        return false;
      p_options.names = names.toBool();
    }
    return p_params.isEmpty() && validString(query) && !p_options.query.isEmpty() &&
           p_options.query.size() <= 1024;
  }
  if (read && p_params.contains("view")) {
    const auto view = p_params.take("view").toString();
    if (view != "saved" && view != "live")
      return false;
    p_options.live = view == "live";
  }
  if ((listing || read) && p_params.contains("cursor")) {
    const auto cursor = p_params.take("cursor");
    p_options.cursor = cursor.toString();
    if (!validString(cursor) || p_options.cursor.isEmpty() || p_options.cursor.size() > 2048)
      return false;
    if (read) {
      p_options.offset = p_params.take("offset").toInteger();
      if (p_options.offset <= 0 || p_options.offset > 16 * 1024 * 1024)
        return false;
    }
  }
  if (!p_options.mutates())
    return p_params.isEmpty();

  const bool rename = action == Action::RenameNote;
  if (!create) {
    p_options.expectedVersion =
        p_params.take(rename ? "metadataVersion" : "contentVersion").toString();
    if (!validPrecondition(p_options.expectedVersion))
      return false;
  }
  if (create || rename) {
    const auto name = p_params.take("name");
    p_options.name = name.toString();
    if (!validString(name) || !validNoteName(p_options.name))
      return false;
    if (create) {
      p_options.format = p_params.contains("format") ? p_params.take("format").toString()
                                                     : defaultNoteFormat(p_options.name);
      if (p_options.format != "markdown" && p_options.format != "text")
        return false;
    }
  }
  if (action == Action::EditNote) {
    const auto oldText = p_params.take("oldText");
    const auto newText = p_params.take("newText");
    if (!validString(oldText) || oldText.toString().isEmpty() || !validString(newText))
      return false;
    p_options.input = {{"oldText", oldText}, {"newText", newText}};
  } else if (!rename && (!create || p_params.contains("text"))) {
    const auto text = p_params.take("text");
    if (!validString(text))
      return false;
    p_options.input = {{"text", text}};
  }
  return p_params.isEmpty();
}
} // namespace

CliResult vnotex::readRpcRequest(CommandLine &p_options) {
  QByteArray bytes;
  const auto result = readCliInput({}, bytes);
  if (result.exitCode)
    return result.exitCode == 8 ? result : invalidRequest();
  const auto members = memberCount(bytes);
  if (members < 0)
    return invalidRequest();
  const auto request = QJsonDocument::fromJson(bytes).object();
  const auto params = request.value("params");
  if (members != request.size() + params.toObject().size() || !validId(request.value("id")))
    return invalidRequest();
  p_options.requestId = request.value("id");
  if (request.size() != 4 || request.value("version").toInt() != 1 || !params.isObject() ||
      !selectMethod(request.value("method").toString(), p_options.action) ||
      !decodeParams(params.toObject(), p_options))
    return invalidRequest();
  return {};
}
