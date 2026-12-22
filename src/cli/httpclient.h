#ifndef VNOTEX_CLI_HTTPCLIENT_H
#define VNOTEX_CLI_HTTPCLIENT_H

#include <QDeadlineTimer>
#include <QNetworkAccessManager>

namespace vnotex {
struct CommandLine;
struct CliResult;
struct Mutation;

// One manager and one deadline for discovery, resolution and all pages of a command.
class HttpClient {
public:
  HttpClient(const QString &p_base, const QByteArray &p_token, int p_timeoutSeconds);
  CliResult request(const QString &p_path, const QByteArray &p_searchBody = {});
  CliResult submit(const Mutation &p_mutation);
  qint64 remainingMs() const { return m_deadline.remainingTime(); }
  qsizetype bodyLimit() const { return m_bodyLimit; }
  const QString &instanceId() const { return m_instanceId; }
  void setServerInfo(const QJsonObject &p_info);

private:
  CliResult send(const QString &p_path, const QByteArray &p_body, const Mutation *p_mutation);
  QString m_instanceId;
  qsizetype m_bodyLimit = 0;
  QString m_base;
  QByteArray m_token;
  QDeadlineTimer m_deadline;
  QNetworkAccessManager m_manager;
  // Includes JSON escaping of up to 16 MiB of UTF-8 plus lookup and page metadata.
  qsizetype m_remainingBytes = 128 * 1024 * 1024;
};

CliResult invalidResponse();
CliResult apiFailure(int p_status, const QString &p_code);
CliResult resolveTarget(HttpClient &p_client, const CommandLine &p_options,
                        const QJsonArray &p_notebooks, QString &p_book, QString &p_id);
CliResult runReadCommand(HttpClient &p_client, const CommandLine &p_options,
                         const QJsonArray &p_notebooks);
CliResult runHttpCommand(const CommandLine &p_options);
} // namespace vnotex

#endif // VNOTEX_CLI_HTTPCLIENT_H
