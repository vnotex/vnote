#ifndef CODEBLOCKHIGHLIGHTCONTROLLER_H
#define CODEBLOCKHIGHLIGHTCONTROLLER_H

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>

#include <functional>
#include <memory>

#include <core/services/buffer2.h>
#include <vtextedit/syntaxhighlighting.h>

namespace vnotex {
class ServiceLocator;

// Page-owned scheduling and authorization. All public calls run on the owning thread;
// pool jobs receive only values, cancellation state and a protected-operation lease.
class CodeBlockHighlightController : public QObject {
  Q_OBJECT
public:
  static constexpr qsizetype c_maxBlocks = 128;
  static constexpr qsizetype c_maxSourceUnits = 8 * 1024 * 1024;
  static constexpr qsizetype c_maxIdentifierUnits = 256;

  CodeBlockHighlightController(ServiceLocator *p_services,
                               const vte::SyntaxHighlighting::ThemeSnapshot &p_theme,
                               QObject *p_parent = nullptr);
  ~CodeBlockHighlightController() override;

  void setTheme(const vte::SyntaxHighlighting::ThemeSnapshot &p_theme);
  void setDocument(const QString &p_generation);
  void resetPage();
  void cancel();
  void setProtectedView(bool p_protected);
  void setProtectedContext(const Buffer2 &p_buffer, std::function<bool()> p_authorize);
  void revokeProtected();

  void highlight(const QString &p_requestId, const QString &p_generation,
                 const QJsonArray &p_blocks);
  QString styleSheet() const;
  bool isBusy() const;
  bool isCurrent(const QString &p_generation) const;

signals:
  void highlighted(const QString &p_requestId, const QString &p_generation,
                   const QJsonObject &p_result);
  // Includes release of worker source, token buffers and protected-operation leases.
  void drained();

private slots:
  void onProtectedLockingChanged(bool p_locking);

private:
  struct Input;
  struct Request;
  struct Output;

  bool authorized(std::shared_ptr<ProtectedBufferLease> *p_lease = nullptr) const;
  void retire(bool p_notify);
  void startNext();
  void complete(Output p_output);
  void notifyDrained();
  void clearStyles();

  ServiceLocator *m_services;
  vte::SyntaxHighlighting::ThemeSnapshot m_theme;
  Buffer2 m_buffer;
  std::function<bool()> m_authorize;
  QString m_generation;
  QString m_lastSettledId;
  QString m_css;
  QSet<QString> m_cssParts;
  std::unique_ptr<Request> m_active;
  std::unique_ptr<Request> m_pending;
  quint64 m_pageEpoch = 0;
  quint64 m_revision = 0;
  quint64 m_admission = 0;
  int m_deliveries = 0;
  bool m_protected = false;
  bool m_revoked = false;
  bool m_accepting = false;
  bool m_wasBusy = false;
};
} // namespace vnotex

#endif // CODEBLOCKHIGHLIGHTCONTROLLER_H
