#ifndef VNOTEX_APIPROTOCOL_H
#define VNOTEX_APIPROTOCOL_H

#include "apitypes.h"
#include <http/httptypes.h>

namespace vnotex::apiprotocol {
// Parsing and discovery only. Transports must establish their own authenticated
// principal and check authorization before dispatching a command.
struct Route {
  ApiCommand command;
  enum class Local { None, Info, Operation } local = Local::None;
  QString operationId;
  QByteArray allowed;
  QString auditTemplate;
  bool mutation = false;
  bool body = false;
};

ApiError parseRoute(const HttpRequest &p_request, Route *p_route, bool p_headersOnly);
QJsonObject info(const QString &p_instance, qint64 p_maxBodyBytes, bool p_trash);
} // namespace vnotex::apiprotocol

#endif // VNOTEX_APIPROTOCOL_H
