#ifndef VNOTEX_CLI_OPERATIONS_H
#define VNOTEX_CLI_OPERATIONS_H

#include <QByteArray>
#include <QString>

class QJsonArray;
class QJsonObject;

namespace vnotex {
class NotebookClient;
struct CommandLine;
struct CliResult;

struct Mutation {
  QString notebookId;
  QString nodeId;
  QByteArray method;
  QString suffix;
  QByteArray body;
  QString version;
  bool management = false;
};

bool validOperationId(const QString &p_id);
bool validPrecondition(const QString &p_version);
CliResult unknownOutcome(const QString &p_id = {});
CliResult getOperation(NotebookClient &p_client, const QString &p_id);
CliResult executeMutation(NotebookClient &p_client, const Mutation &p_mutation);
// Empty filename selects binary stdin. Read through EOF before choosing a backend.
CliResult readCliInput(const QString &p_filename, QByteArray &p_input);
CliResult loadWriteInput(const CommandLine &p_options);
CliResult runWriteCommand(NotebookClient &p_client, const CommandLine &p_options,
                          const QJsonArray &p_notebooks, const QJsonObject &p_input);
} // namespace vnotex

#endif // VNOTEX_CLI_OPERATIONS_H
