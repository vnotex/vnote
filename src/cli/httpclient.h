#ifndef VNOTEX_CLI_HTTPCLIENT_H
#define VNOTEX_CLI_HTTPCLIENT_H

#include "notebookclient.h"
#include <QNetworkAccessManager>

namespace vnotex {
class HttpClient final : public NotebookClient {
public:
  HttpClient(const QString &p_base, const QByteArray &p_token);

private:
  CliResult send(const QString &p_path, const QByteArray &p_body,
                 const Mutation *p_mutation) override;
  QString m_base;
  QByteArray m_token;
  QNetworkAccessManager m_manager;
};

CliResult runHttpCommand(const CommandLine &p_options);
} // namespace vnotex

#endif // VNOTEX_CLI_HTTPCLIENT_H
