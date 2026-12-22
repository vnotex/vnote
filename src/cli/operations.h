#ifndef VNOTEX_CLI_OPERATIONS_H
#define VNOTEX_CLI_OPERATIONS_H

#include <QByteArray>
#include <QString>

class QJsonArray;
class QJsonObject;

namespace vnotex {
class HttpClient;
struct CommandLine;
struct CliResult;

struct Mutation {
  QString notebookId;
  QString nodeId;
  QByteArray method;
  QString suffix;
  QByteArray body;
  QString version;
};

bool validOperationId(const QString &p_id);
bool validPrecondition(const QString &p_version);
CliResult unknownOutcome(const QString &p_id = {});
CliResult getOperation(HttpClient &p_client, const QString &p_id);
CliResult executeMutation(HttpClient &p_client, const Mutation &p_mutation);
CliResult loadWriteInput(const CommandLine &p_options);
CliResult runWriteCommand(HttpClient &p_client, const CommandLine &p_options,
                          const QJsonArray &p_notebooks, const QJsonObject &p_input);
} // namespace vnotex

#endif // VNOTEX_CLI_OPERATIONS_H
