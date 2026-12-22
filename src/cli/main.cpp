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
  if (!result.exitCode && options.backend != CommandLine::Backend::None) {
    result = options.backend == CommandLine::Backend::Ipc ? runIpcCommand(options)
                                                          : runHttpCommand(options);
  }
  return writeResult(options, result);
}
