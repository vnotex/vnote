#include <QCoreApplication>

#include "commandline.h"
#include "httpclient.h"
#include "notebookclient.h"
#include "operations.h"
#include "output.h"

using namespace vnotex;

int main(int argc, char *argv[]) {
  QCoreApplication app(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("vnote-cli"));
  QCoreApplication::setApplicationVersion(QStringLiteral(VNOTE_CLI_VERSION));

  CommandLine options;
  auto result = parseCommandLine(app.arguments(), options);
  // Stdin can sit idle indefinitely. Never reserve a profile or choose a desktop
  // until the entire bounded input is available.
  if (!result.exitCode && options.needsInput()) {
    result = loadWriteInput(options);
    if (!result.exitCode)
      options.input = std::move(result.data);
  }
  if (!result.exitCode) {
    options.deadline = QDeadlineTimer(options.timeoutSeconds * 1000, Qt::PreciseTimer);
    switch (options.backend) {
    case CommandLine::Backend::None:
      break;
    case CommandLine::Backend::Http:
      result = runHttpCommand(options);
      break;
    case CommandLine::Backend::Ipc:
      result = runIpcCommand(options);
      break;
    case CommandLine::Backend::Auto:
    case CommandLine::Backend::Local:
      result = runProfileCommand(options);
      break;
    }
  }
  return writeResult(options, result);
}
