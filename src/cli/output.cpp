#include "output.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTextStream>
#include <cstdio>

#include "commandline.h"

using namespace vnotex;

namespace {
QJsonObject envelope(const CommandLine &p_options, const CliResult &p_result) {
  QJsonObject object{{"version", 1}, {"ok", !p_result.exitCode}};
  if (p_options.action == CommandLine::Action::Info ||
      p_options.action == CommandLine::Action::ListNotebooks) {
    object.insert("backend", "http");
  }
  if (p_result.exitCode) {
    object.insert("error", QJsonObject{{"code", p_result.code}, {"message", p_result.message}});
  } else {
    object.insert("data", p_result.data);
  }
  return object;
}

void printData(QTextStream &p_out, CommandLine::Action p_action, const QJsonObject &p_data) {
  switch (p_action) {
  case CommandLine::Action::Help:
    p_out << p_data.value("help").toString();
    break;
  case CommandLine::Action::Version:
    p_out << "vnote-cli " << p_data.value("version").toString() << '\n';
    break;
  case CommandLine::Action::Info: {
    p_out << "VNote HTTP API v" << p_data.value("apiVersion").toString() << '\n'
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
  case CommandLine::Action::ListNotebooks: {
    // These are notebook properties, not the permissions of this client token.
    p_out << "ID\tREAD-ONLY\tNAME\n";
    static const QRegularExpression controls(R"([\x00-\x1f\x7f-\x9f])");
    for (const auto &item : p_data.value("items").toArray()) {
      const auto book = item.toObject();
      p_out << book.value("id").toString() << '\t'
            << (book.value("readOnly").toBool() ? "yes" : "no") << '\t'
            << book.value("name").toString().replace(controls, " ") << '\n';
    }
    break;
  }
  }
}
} // namespace

int vnotex::writeResult(const CommandLine &p_options, const CliResult &p_result) {
  QTextStream out(stdout);
  out.setEncoding(QStringConverter::Utf8);
  if (p_options.json) {
    out << QJsonDocument(envelope(p_options, p_result)).toJson(QJsonDocument::Compact) << '\n';
  } else if (p_result.exitCode) {
    QTextStream(stderr) << "vnote-cli: " << p_result.message << '\n';
  } else if (!p_options.quiet) {
    printData(out, p_options.action, p_result.data);
  }
  out.flush();
  return out.status() == QTextStream::Ok ? p_result.exitCode : 1;
}
