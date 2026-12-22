#include "output.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTextStream>
#include <cstdio>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

#include "commandline.h"
#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

namespace {
QJsonObject envelope(const CommandLine &p_options, const CliResult &p_result) {
  QJsonObject object{{"version", 1}, {"ok", !p_result.exitCode}};
  if (p_options.rpc())
    object.insert("id", p_options.requestId);
  if (p_options.backend != CommandLine::Backend::None) {
    const auto backend = p_options.backend;
    object.insert("backend", backend == CommandLine::Backend::Local  ? "local"
                             : backend == CommandLine::Backend::Ipc  ? "ipc"
                             : backend == CommandLine::Backend::Auto ? "auto"
                                                                     : "http");
  }
  if (p_result.exitCode) {
    QJsonObject error{{"code", p_result.code}, {"message", p_result.message}};
    if (!p_result.data.isEmpty()) {
      error.insert("operation", p_result.data);
    }
    object.insert("error", error);
  } else {
    object.insert("data", p_result.data);
  }
  return object;
}

QString display(const QJsonValue &p_value) {
  static const QRegularExpression controls(R"([\x00-\x1f\x7f-\x9f])");
  return p_value.toString().replace(controls, " ");
}

void printOperation(QTextStream &p_out, const QJsonObject &p_operation) {
  if (p_operation.contains("creation")) {
    p_out << "Creation: ";
    printOperation(p_out, p_operation.value("creation").toObject());
  }
  if (!p_operation.contains("state")) {
    return;
  }
  p_out << p_operation.value("state").toString();
  if (p_operation.contains("id")) {
    p_out << "  operation=" << p_operation.value("id").toString();
  }
  if (p_operation.contains("error")) {
    p_out << "  error=" << p_operation.value("error").toObject().value("code").toString();
  }
  for (const auto *key : {"committed", "saved"}) {
    const auto value = p_operation.value(key);
    p_out << "  " << key << '=' << (value.isNull() ? "unknown" : value.toBool() ? "true" : "false");
  }
  p_out << '\n';
  const auto resource = p_operation.value("resource").toObject();
  for (auto it = resource.constBegin(); it != resource.constEnd(); ++it) {
    p_out << "  " << it.key() << ": " << it.value().toVariant().toString() << '\n';
  }
}

void printData(QTextStream &p_out, CommandLine::Action p_action, const QJsonObject &p_data) {
  switch (p_action) {
  case CommandLine::Action::Management:
    if (p_data.contains("items")) {
      p_out << "TAG\tPARENT\n";
      for (const auto &entry : p_data.value("items").toArray()) {
        const auto tag = entry.toObject();
        p_out << display(tag.value("name")) << '\t' << display(tag.value("parent")) << '\n';
      }
      break;
    }
    [[fallthrough]];
  case CommandLine::Action::TrashNote:
  case CommandLine::Action::CreateNote:
  case CommandLine::Action::AppendNote:
  case CommandLine::Action::EditNote:
  case CommandLine::Action::ReplaceNote:
  case CommandLine::Action::RenameNote:
  case CommandLine::Action::GetOperation:
    printOperation(p_out, p_data);
    break;
  case CommandLine::Action::Help:
    p_out << p_data.value("help").toString();
    break;
  case CommandLine::Action::Version:
    p_out << "vnote-cli " << p_data.value("version").toString() << '\n';
    break;
  case CommandLine::Action::Info: {
    p_out << "VNote API v" << p_data.value("apiVersion").toString() << '\n'
          << "Instance: " << p_data.value("instanceId").toString() << '\n'
          << "Capabilities:";
    for (const auto &capability : p_data.value("capabilities").toArray()) {
      p_out << ' ' << capability.toString();
    }
    p_out << "\nLimits:\n";
    const auto limits = p_data.value("limits").toObject();
    for (auto it = limits.begin(); it != limits.end(); ++it) {
      p_out << "  " << it.key() << ": " << it.value().toInteger() << '\n';
    }
    break;
  }
  case CommandLine::Action::Doctor:
    p_out << "VNote API v" << p_data.value("apiVersion").toString()
          << ": authenticated; visible granted notebooks: "
          << p_data.value("visibleNotebookCount").toInt() << '\n';
    break;
  case CommandLine::Action::NotebookInfo:
  case CommandLine::Action::NoteInfo: {
    p_out << "Name: " << display(p_data.value("name")) << "\nID: " << p_data.value("id").toString()
          << "\nRead-only: "
          << (p_data.value(QLatin1String(vxcore::kJsonKeyReadOnly)).toBool() ? "yes" : "no")
          << '\n';
    if (p_action == CommandLine::Action::NoteInfo) {
      p_out << "Notebook: " << p_data.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString()
            << "\nPath: " << display(p_data.value("path"))
            << "\nType: " << display(p_data.value("type"))
            << "\nMetadata version: " << display(p_data.value("metadataVersion")) << '\n';
    }
    break;
  }
  case CommandLine::Action::ListFolder:
  case CommandLine::Action::ListNotes:
    p_out << "ID\tTYPE\tNAME\n";
    for (const auto &item : p_data.value("items").toArray()) {
      const auto node = item.toObject();
      p_out << node.value("id").toString("-") << '\t' << display(node.value("type")) << '\t'
            << display(node.value("name")) << '\n';
    }
    break;
  case CommandLine::Action::Search:
    p_out << "NOTEBOOK\tID\tPATH\tSNIPPET\n";
    for (const auto &item : p_data.value("items").toArray()) {
      const auto hit = item.toObject();
      p_out << hit.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString() << '\t'
            << hit.value("id").toString() << '\t' << display(hit.value("path")) << '\t'
            << display(hit.value("snippet")) << '\n';
    }
    if (p_data.value("truncated").toBool()) {
      p_out << "Results truncated; narrow the search.\n";
    }
    break;
  case CommandLine::Action::ReadNote:
    p_out << p_data.value("text").toString();
    break;
  case CommandLine::Action::ListNotebooks: {
    // These are notebook properties, not the permissions of this client token.
    p_out << "ID\tREAD-ONLY\tNAME\n";
    for (const auto &item : p_data.value("items").toArray()) {
      const auto book = item.toObject();
      p_out << book.value("id").toString() << '\t'
            << (book.value(QLatin1String(vxcore::kJsonKeyReadOnly)).toBool() ? "yes" : "no") << '\t'
            << display(book.value("name")) << '\n';
    }
    break;
  }
  }
}
} // namespace

int vnotex::writeResult(const CommandLine &p_options, const CliResult &p_result) {
#ifdef Q_OS_WIN
  // Preserve LF and CRLF exactly when piping note text through the Windows CRT.
  if (p_options.rpc() && _setmode(_fileno(stdout), _O_BINARY) == -1)
    return 1;
  if (p_options.action == CommandLine::Action::ReadNote && !p_options.json) {
    _setmode(_fileno(stdout), _O_BINARY);
  }
#endif
  if (p_options.rpc()) {
    auto bytes = QJsonDocument(envelope(p_options, p_result)).toJson(QJsonDocument::Compact);
    int code = p_result.exitCode;
    // Reads and listings return one page; include the envelope and LF in the
    // wire budget. Operation facts are already limited to IDs and validators.
    if (bytes.size() >= 1024 * 1024) {
      code = 8;
      const CliResult large{{}, code, "too_large", "RPC response exceeds 1 MiB."};
      bytes = QJsonDocument(envelope(p_options, large)).toJson(QJsonDocument::Compact);
    }
    bytes.append('\n');
    const auto size = static_cast<size_t>(bytes.size());
    return std::fwrite(bytes.constData(), 1, size, stdout) == size && std::fflush(stdout) == 0
               ? code
               : 1;
  }
  QTextStream out(stdout);
  out.setEncoding(QStringConverter::Utf8);
  if (p_options.json) {
    out << QJsonDocument(envelope(p_options, p_result)).toJson(QJsonDocument::Compact) << '\n';
  } else if (p_result.exitCode) {
    QTextStream err(stderr);
    err << "vnote-cli: " << p_result.message << '\n';
    if (!p_result.data.isEmpty()) {
      printOperation(err, p_result.data);
    }
  } else if (!p_options.quiet) {
    if (p_options.live) {
      QTextStream(stderr) << "view=" << p_result.data.value("view").toString()
                          << " dirty=" << (p_result.data.value("dirty").toBool() ? "true" : "false")
                          << '\n';
    }
    printData(out, p_options.action, p_result.data);
  }
  out.flush();
  return out.status() == QTextStream::Ok ? p_result.exitCode : 1;
}
