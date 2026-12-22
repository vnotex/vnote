#ifndef VNOTEX_CLI_HTTPCLIENT_H
#define VNOTEX_CLI_HTTPCLIENT_H

#include "notebookclient.h"
#include <QNetworkAccessManager>

namespace vnotex {
class StorageOwnership;
class HttpClient final : public NotebookClient {
public:
  HttpClient(const QString &p_base, const QByteArray &p_token, const StorageOwnership *p_profile,
             const QByteArray &p_endpoint);

private:
  CliResult send(const QString &p_path, const QByteArray &p_body,
                 const Mutation *p_mutation) override;
  CliResult sendBound(const QUrl &p_url, const QByteArray &p_body, const Mutation *p_mutation);
  QString m_base;
  QByteArray m_token;
  const StorageOwnership *m_profile;
  QByteArray m_endpoint;
  QNetworkAccessManager m_manager;
};

CliResult runHttpCommand(const CommandLine &p_options, const StorageOwnership *p_profile = nullptr);
} // namespace vnotex

#endif // VNOTEX_CLI_HTTPCLIENT_H
