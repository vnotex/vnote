#ifndef DOCUMENTRENDERQUEUE_H
#define DOCUMENTRENDERQUEUE_H

#include <QFutureWatcher>
#include <QPointer>
#include <QUuid>

#include <atomic>
#include <memory>
#include <optional>
#include <utility>

namespace vnotex {

using DocumentRenderCancellation = std::shared_ptr<std::atomic_bool>;

// Owned by one controller, on its thread. Request::run() transfers immutable input to
// the pool. The controller checks admission before starting and currentness on delivery.
template <typename Request> class DocumentRenderQueue {
public:
  DocumentRenderQueue() = default;
  ~DocumentRenderQueue() { invalidate(); }
  Q_DISABLE_COPY_MOVE(DocumentRenderQueue)

  QString submit(Request p_request) {
    invalidate();
    m_pending.emplace(std::move(p_request));
    m_token = m_prefix + QString::number(++m_sequence);
    return m_token;
  }

  void invalidate() {
    m_token.clear();
    m_pending.reset();
    if (m_active)
      m_active->store(true, std::memory_order_relaxed);
  }

  bool isCurrent(const QString &p_token) const { return !p_token.isEmpty() && p_token == m_token; }
  bool isBusy() const { return m_active || m_pending; }
  bool ready() const { return !m_active && m_pending; }

  template <typename Completion> void start(QObject *p_owner, Completion p_complete) {
    Q_ASSERT(ready());
    m_active = std::make_shared<std::atomic_bool>(false);
    auto future = std::move(*m_pending).run(m_active);
    m_pending.reset();

    // The watcher must outlive a destroyed owner to dispose of the result (which
    // can hold a protected lease). Never wait for a non-interruptible native parse.
    using Result = decltype(future.takeResult());
    auto *watcher = new QFutureWatcher<Result>();
    QObject::connect(
        watcher, &QFutureWatcher<Result>::finished, watcher,
        [this, watcher, guard = QPointer<QObject>(p_owner), token = m_token,
         complete = std::move(p_complete)]() {
          auto output = watcher->future().takeResult();
          watcher->deleteLater();
          if (guard) {
            // Delivery may re-enter, start a new job, or destroy the owner.
            m_active.reset();
            complete(token, std::move(output));
          }
        },
        Qt::SingleShotConnection);
    watcher->setFuture(future);
  }

private:
  const QString m_prefix = QUuid::createUuid().toString(QUuid::WithoutBraces) + QLatin1Char(':');
  quint64 m_sequence = 0;
  QString m_token;
  DocumentRenderCancellation m_active;
  std::optional<Request> m_pending;
};

} // namespace vnotex

#endif // DOCUMENTRENDERQUEUE_H
