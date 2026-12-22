#ifndef VNOTEX_CLI_NOTEBOOKCLIENT_H
#define VNOTEX_CLI_NOTEBOOKCLIENT_H

#include <QDeadlineTimer>
#include <QJsonObject>

namespace vnotex {
struct CommandLine;
struct CliResult;
struct Mutation;

// One backend and one deadline from discovery through the last operation poll.
class NotebookClient {
public:
  virtual ~NotebookClient() = default;
  CliResult execute(const CommandLine &p_options);
  CliResult request(const QString &p_path, const QByteArray &p_searchBody = {});
  CliResult submit(const Mutation &p_mutation);
  qint64 remainingMs() const { return m_deadline.remainingTime(); }
  qsizetype bodyLimit() const { return m_bodyLimit; }
  const QString &instanceId() const { return m_instanceId; }
  bool synchronousWrites() const { return m_synchronousWrites; }

protected:
  virtual CliResult send(const QString &p_path, const QByteArray &p_body,
                         const Mutation *p_mutation) = 0;
  CliResult decode(int p_status, const QByteArray &p_body, bool p_mutation,
                   const QByteArray &p_token = {});
  QDeadlineTimer m_deadline;
  static constexpr qsizetype c_maxResponseBytes = 1024 * 1024;

private:
  QString m_instanceId;
  bool m_synchronousWrites = false;
  qsizetype m_bodyLimit = 0;
  qsizetype m_remainingBytes = 128 * 1024 * 1024;
};

CliResult invalidResponse();
CliResult apiFailure(int p_status, const QString &p_code);
CliResult resolveTarget(NotebookClient &p_client, const CommandLine &p_options,
                        const QJsonArray &p_notebooks, QString &p_book, QString &p_id);
CliResult runReadCommand(NotebookClient &p_client, const CommandLine &p_options,
                         const QJsonArray &p_notebooks);
CliResult runManagementCommand(NotebookClient &p_client, const CommandLine &p_options,
                               const QJsonArray &p_notebooks);
CliResult runIpcCommand(const CommandLine &p_options);
CliResult runProfileCommand(CommandLine &p_options);
} // namespace vnotex

#endif // VNOTEX_CLI_NOTEBOOKCLIENT_H
