#ifndef MARKDOWNVIEWERPOOL_H
#define MARKDOWNVIEWERPOOL_H

#include <QColor>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <memory>

#include <core/noncopyable.h>

namespace vnotex {

class MarkdownViewer;
class MarkdownViewWindow2;
class ServiceLocator;
class ViewWindow2;

// 1-slot pre-warmed shell pool for ordinary (non-encrypted) MarkdownViewer pages.
// Pre-constructs one off-screen MarkdownViewer with the current viewer template loaded
// against an inert about:blank <base>, so the next new tab or inactive-reader resume
// skips WebEngine construction, setHtml(), and QWebChannel bootstrap.
//
// Protected/encrypted views NEVER use this pool. Must be destroyed before
// WebEngineProfileService so no page outlives the shared ordinary profile.
class MarkdownViewerPool : public QObject, private Noncopyable {
  Q_OBJECT

public:
  explicit MarkdownViewerPool(ServiceLocator &p_services, QObject *p_parent = nullptr);
  ~MarkdownViewerPool() override;

  // Schedule asynchronous creation of a spare viewer shell after an idle delay.
  void scheduleWarmUp(int p_delayMs = 500);

  // Claim the spare viewer if available and compatible with an ordinary (non-encrypted) view.
  // Returns nullptr if unavailable (caller falls back to cold creation).
  // Caller takes ownership of the returned MarkdownViewer.
  MarkdownViewer *take(const ViewWindow2 *p_owner, const QColor &p_background, qreal p_zoomFactor);

  // Discard any spare viewer (e.g., on theme or editor config change) and optionally
  // schedule a fresh warm-up with the new settings.
  void invalidate(bool p_reschedule = false);

  bool hasSpare() const;
  bool isSpareReady() const;
  MarkdownViewer *spareForTesting() const { return m_spare.get(); }
  void retireSpareDeferred(MarkdownViewer *p_viewer);

  // The views own their pages. Keep only the two most recently hidden ordinary readers warm.
  void trackHiddenReader(MarkdownViewWindow2 *p_window, bool p_recent);
  void forgetHiddenReader(MarkdownViewWindow2 *p_window);
  void scheduleTrim();

private:
  void warmUpNow();
  void trimHiddenReaders();

  static constexpr int c_maxHiddenReaders = 2;
  QList<QPointer<MarkdownViewWindow2>> m_hiddenReaders; // Oldest first.
  bool m_trimScheduled = false;

  ServiceLocator &m_services;
  QTimer m_warmUpTimer;
  // Deferred retirements kept owned so ~MarkdownViewerPool still destroys them before the profile.
  QList<MarkdownViewer *> m_retiring;
  std::unique_ptr<MarkdownViewer> m_spare;
  int m_templateRevision = -1;
  QString m_themeName;
  bool m_destroying = false;
};

} // namespace vnotex

#endif // MARKDOWNVIEWERPOOL_H
