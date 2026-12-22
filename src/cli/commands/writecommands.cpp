#include "../commandline.h"
#include "../notebookclient.h"
#include "../operations.h"
#include "../output.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <cstdio>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

using namespace vnotex;

namespace {
using Action = CommandLine::Action;
constexpr qsizetype c_maxInputBytes = 1024 * 1024;

CliResult inputError() {
  return {{}, 2, "invalid_input", "Supply readable UTF-8 input without NUL characters."};
}

CliResult tooLarge() {
  return {{}, 8, "too_large", "Input or encoded note exceeds the write limit."};
}

bool validText(const QString &p_text) {
  return p_text.isValidUtf16() && !p_text.contains(QChar::Null);
}

// QJsonDocument accepts repeated keys and can discard the backslash of an
// unknown escape. Neither is safe for a literal text replacement.
bool validEditSyntax(const QByteArray &p_json) {
  int count = 0;
  bool quoted = false;
  for (qsizetype i = 0; i < p_json.size(); ++i) {
    const char ch = p_json.at(i);
    if (quoted && static_cast<unsigned char>(ch) < 0x20) {
      return false;
    }
    if (quoted && ch == '\\') {
      if (++i == p_json.size() || !QByteArrayView("\"\\/bfnrtu").contains(p_json.at(i))) {
        return false;
      }
      // QJsonDocument validates the four hexadecimal digits of a Unicode escape.
    } else if (ch == '"') {
      quoted = !quoted;
    } else if (!quoted && ch == ':') {
      ++count;
    }
  }
  return count == 2;
}

QByteArray encode(const QJsonObject &p_object) {
  return QJsonDocument(p_object).toJson(QJsonDocument::Compact);
}

CliResult savedContent(NotebookClient &p_client, const QString &p_book, const QString &p_id,
                       bool p_checkEmpty) {
  CommandLine read;
  read.action = Action::ReadNote;
  read.notebookId = p_book;
  read.nodeId = p_id;
  // Four bytes fit any first UTF-8 character. An edit needs the entire snapshot.
  read.limit = p_checkEmpty ? 4 : 0;
  return runReadCommand(p_client, read, {});
}

CliResult createNote(NotebookClient &p_client, const CommandLine &p_options, const QString &p_book,
                     const QString &p_parent, const QJsonObject &p_input) {
  // Check the escaped payload size before creating anything. An explicit empty
  // input already has its intended contents after a successful empty create.
  QByteArray initial;
  if (!p_input.value("text").toString().isEmpty()) {
    initial = encode(p_input);
    if (initial.size() > p_client.bodyLimit()) {
      return tooLarge();
    }
  }
  QJsonObject body{{"name", p_options.name}, {"format", p_options.format}};
  if (!p_parent.isEmpty()) {
    body.insert("parentId", p_parent);
  }
  auto created = executeMutation(p_client, {p_book, {}, "POST", {}, encode(body), {}});
  if (created.exitCode || initial.isEmpty()) {
    return created;
  }

  const auto resource = created.data.value("resource").toObject();
  const auto id = resource.value("id").toString();
  auto result = savedContent(p_client, p_book, id, true);
  if (!result.exitCode) {
    const auto version = result.data.value("contentVersion").toString();
    if (result.data.value("totalBytes").toInteger() != 0 || result.data.value("dirty").toBool() ||
        resource.value("refreshRequired").toBool() || !validPrecondition(version) ||
        (resource.contains("contentVersion") && resource.value("contentVersion") != version)) {
      result = {{}, 6, "precondition_failed", "The newly created note changed."};
    } else {
      result = executeMutation(p_client, {p_book, id, "PUT", "/content", initial, version});
    }
  }
  // Never erase the successful first operation or attempt a compensating delete.
  result.data.insert("creation", created.data);
  if (result.exitCode) {
    result.exitCode = 10;
    result.message.prepend("Note created; initialization did not complete successfully. ");
  }
  return result;
}

CliResult editNote(NotebookClient &p_client, const CommandLine &p_options, const QString &p_book,
                   const QString &p_id, const QJsonObject &p_input) {
  const auto snapshot = savedContent(p_client, p_book, p_id, false);
  if (snapshot.exitCode) {
    return snapshot;
  }
  if (snapshot.data.value("contentVersion") != p_options.expectedVersion) {
    return {{}, 6, "precondition_failed", "The saved note changed. Read it again before editing."};
  }
  if (snapshot.data.value("dirty").toBool()) {
    return {{}, 6, "unsaved_changes", "Resolve unsaved editor changes before editing."};
  }
  QString text = snapshot.data.value("text").toString();
  const auto oldText = p_input.value("oldText").toString();
  const auto index = text.indexOf(oldText);
  if (index < 0) {
    return {{}, 6, "match_missing", "The requested text was not found."};
  }
  if (text.indexOf(oldText, index + 1) >= 0) {
    return {{}, 6, "ambiguous_match", "The requested text matches more than once."};
  }
  const auto replacement = p_input.value("newText").toString();
  if (text.size() - oldText.size() + replacement.size() > p_client.bodyLimit()) {
    return tooLarge();
  }
  text.replace(index, oldText.size(), replacement);
  return executeMutation(p_client, {p_book, p_id, "PUT", "/content", encode({{"text", text}}),
                                    p_options.expectedVersion});
}
} // namespace

CliResult vnotex::readCliInput(const QString &p_filename, QByteArray &p_input) {
  const bool fromStdin = p_filename.isEmpty();
  QFile file;
  if (fromStdin) {
#ifdef Q_OS_WIN
    if (_setmode(_fileno(stdin), _O_BINARY) == -1) {
      return inputError();
    }
#endif
  } else {
    file.setFileName(p_filename);
    if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly)) {
      return inputError();
    }
  }
  // Use the CRT's EOF/error distinction for redirected stdin. A final short
  // read from a Windows pipe can set QFile's read error despite returning data.
  char buffer[16384];
  while (p_input.size() <= c_maxInputBytes) {
    const auto limit = qMin<qsizetype>(sizeof(buffer), c_maxInputBytes + 1 - p_input.size());
    const auto count = fromStdin ? static_cast<qint64>(std::fread(buffer, 1, limit, stdin))
                                 : file.read(buffer, limit);
    if (count < 0 || (fromStdin && std::ferror(stdin))) {
      return inputError();
    }
    if (!count) {
      break;
    }
    p_input.append(buffer, count);
  }
  if (p_input.size() > c_maxInputBytes) {
    return tooLarge();
  }
  if (!p_input.isValidUtf8() || p_input.contains('\0')) {
    return inputError();
  }
  return {};
}

CliResult vnotex::loadWriteInput(const CommandLine &p_options) {
  QByteArray input;
  const auto result = readCliInput(p_options.inputFile, input);
  if (result.exitCode)
    return result;
  if (p_options.action != Action::EditNote) {
    return {QJsonObject{{"text", QString::fromUtf8(input)}}};
  }
  const auto edit = QJsonDocument::fromJson(input).object();
  const auto oldText = edit.value("oldText").toString();
  if (edit.size() != 2 || oldText.isEmpty() || !validText(oldText) ||
      !edit.value("newText").isString() || !validText(edit.value("newText").toString()) ||
      !validEditSyntax(input)) {
    return {
        {}, 2, "invalid_edit", "Expected a JSON object with nonempty oldText and string newText."};
  }
  return {edit};
}

CliResult vnotex::runWriteCommand(NotebookClient &p_client, const CommandLine &p_options,
                                  const QJsonArray &p_notebooks, const QJsonObject &p_input) {
  QString book, id;
  const auto resolution = resolveTarget(p_client, p_options, p_notebooks, book, id);
  if (resolution.exitCode) {
    return resolution;
  }
  // The API revalidates the stable IDs, permissions and preconditions at commitment.
  switch (p_options.action) {
  case Action::CreateNote:
    return createNote(p_client, p_options, book, id, p_input);
  case Action::EditNote:
    return editNote(p_client, p_options, book, id, p_input);
  case Action::AppendNote:
    return executeMutation(
        p_client, {book, id, "POST", "/append", encode(p_input), p_options.expectedVersion});
  case Action::ReplaceNote:
    return executeMutation(
        p_client, {book, id, "PUT", "/content", encode(p_input), p_options.expectedVersion});
  case Action::RenameNote:
    return executeMutation(
        p_client,
        {book, id, "PATCH", {}, encode({{"name", p_options.name}}), p_options.expectedVersion});
  case Action::TrashNote:
    return executeMutation(p_client, {book, id, "DELETE", {}, {}, p_options.expectedVersion});
  default:
    Q_UNREACHABLE();
  }
}
