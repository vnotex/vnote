#ifndef VNOTEX_VNOTEAPIBACKEND_H
#define VNOTEX_VNOTEAPIBACKEND_H

#include <QObject>
#include <api/iapibackend.h>
#include <memory>

namespace vnotex {
class ServiceLocator;

// Owner-thread adapter. Workers retain only owned snapshot inputs, never services or this object.
class VNoteApiBackend final : public QObject, public IApiBackend {
public:
  enum class Mode { Desktop, Offline };
  explicit VNoteApiBackend(ServiceLocator &p_services, QObject *p_parent = nullptr,
                           Mode p_mode = Mode::Desktop);
  ~VNoteApiBackend() override;
  void execute(ApiCommand p_command, ApiRequestContext p_context, Completion p_complete) override;
  void stop() override;

private:
  struct Impl;
  std::unique_ptr<Impl> m_impl;
};
} // namespace vnotex
#endif
