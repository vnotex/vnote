#include <QCoreApplication>

#include "commandline.h"
#include "httpclient.h"
#include "notebookclient.h"
#include "output.h"

using namespace vnotex;

int main(int argc, char *argv[]) {
  QCoreApplication app(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("vnote-cli"));
  QCoreApplication::setApplicationVersion(QStringLiteral(VNOTE_CLI_VERSION));

  CommandLine options;
  auto result = parseCommandLine(app.arguments(), options);
  if (!result.exitCode) {
    switch (options.backend) {
    case CommandLine::Backend::None:
      break;
    case CommandLine::Backend::Http:
      result = runHttpCommand(options);
      break;
    case CommandLine::Backend::Ipc:
      result = runIpcCommand(options);
      break;
    case CommandLine::Backend::Local:
      result = runLocalCommand(options);
      break;
    }
  }
  return writeResult(options, result);
}
