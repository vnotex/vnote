#ifndef MARKDOWNIMAGETRACKER_H
#define MARKDOWNIMAGETRACKER_H

#include <QPointer>
#include <QStringList>
#include <functional>
#include <optional>

namespace vnotex {
struct ArchivedAsset;
class Buffer2;
class ImageHostController;
class MarkdownImageSession;
class ServiceLocator;
class ViewWindow2;

// Each view holds one binding. Split views share the opening and inserted destinations.
class MarkdownImageTracker {
  Q_DISABLE_COPY(MarkdownImageTracker)
public:
  explicit MarkdownImageTracker(ServiceLocator &p_services);
  ~MarkdownImageTracker();

  void bind(const Buffer2 &p_buffer, const QString *p_source = nullptr);
  void retarget(const Buffer2 &p_buffer);
  static bool isLastWindow(ServiceLocator &p_services, const QString &p_id);
  void track(const QString &p_url);
  void trackArchive(const QVector<ArchivedAsset> &p_assets);
  void migrate(const QString &p_oldUrl, const QString &p_newUrl);
  std::optional<QStringList> excludedPaths(const QStringList &p_sources,
                                           const QString &p_base) const;

  // Only run the returned action after the close or replacement is committed.
  std::function<void()> prepareCleanup(ViewWindow2 &p_view, bool p_force, bool p_discard,
                                       ImageHostController *p_host = nullptr);

private:
  void unbind();

  ServiceLocator &m_services;
  QPointer<MarkdownImageSession> m_session;
};
} // namespace vnotex

#endif // MARKDOWNIMAGETRACKER_H
