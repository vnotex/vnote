#ifndef VNOTEX_CLI_HTTPCLIENT_H
#define VNOTEX_CLI_HTTPCLIENT_H

#include <QDeadlineTimer>
#include <QNetworkAccessManager>

namespace vnotex {
struct CommandLine;
struct CliResult;

// One manager and one deadline for discovery, resolution and all pages of a command.
class HttpClient {
public:
  HttpClient(const QString &p_base, const QByteArray &p_token, int p_timeoutSeconds);
  CliResult request(const QString &p_path, const QByteArray &p_searchBody = {});

private:
  QString m_base;
  QByteArray m_token;
  QDeadlineTimer m_deadline;
  QNetworkAccessManager m_manager;
  // Includes JSON escaping of up to 16 MiB of UTF-8 plus lookup and page metadata.
  qsizetype m_remainingBytes = 128 * 1024 * 1024;
};

CliResult invalidResponse();
CliResult runReadCommand(HttpClient &p_client, const CommandLine &p_options,
                         const QJsonArray &p_notebooks);
CliResult runHttpCommand(const CommandLine &p_options);
} // namespace vnotex

#endif // VNOTEX_CLI_HTTPCLIENT_H
