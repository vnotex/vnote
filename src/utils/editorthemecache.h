#ifndef EDITORTHEMECACHE_H
#define EDITORTHEMECACHE_H

#include <QCoreApplication>
#include <QGuiApplication>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <QSharedPointer>
#include <QString>
#include <QVector>
#include <atomic>

#include <vtextedit/theme.h>

namespace vnotex {

// Process-wide bounded cache for parsed vte::Theme instances keyed by resolved
// theme JSON content.
//
// Callers always receive an isolated shallow copy of the cached canonical theme
// because consumers such as vte::MarkdownEditorConfig mutate m_theme->editorStyle()
// in place.
//
// Thread-safety: theme parsing is serialized under the cache mutex because
// vte::Format::Format() increments a non-atomic global id counter. Cache entries
// are invalidated automatically on QGuiApplication::fontDatabaseChanged when a
// QGuiApplication is active; GUI-less callers remain safe.
class EditorThemeCache {
public:
  static QSharedPointer<vte::Theme> themeFromContent(const QString &p_themeContent) {
    if (p_themeContent.isEmpty()) {
      return QSharedPointer<vte::Theme>();
    }

    auto &state = cacheState();
    QMutexLocker locker(&state.m_mutex);
    ensureFontDatabaseInvalidationLocked(state);

    const quint64 currentGen = state.m_fontGeneration.load(std::memory_order_acquire);
    if (state.m_entriesFontGeneration != currentGen) {
      state.m_entries.clear();
      state.m_entriesFontGeneration = currentGen;
    }

    for (int i = 0; i < state.m_entries.size(); ++i) {
      if (state.m_entries[i].m_content == p_themeContent) {
        if (i != 0) {
          const auto hit = state.m_entries.takeAt(i);
          state.m_entries.prepend(hit);
        }
        return QSharedPointer<vte::Theme>::create(*state.m_entries.first().m_theme);
      }
    }

    auto parsed = vte::Theme::createThemeFromContent(p_themeContent);
    if (!parsed) {
      return QSharedPointer<vte::Theme>();
    }

    // Only cache if fonts did not change while parsing.
    if (state.m_fontGeneration.load(std::memory_order_acquire) == currentGen) {
      state.m_entries.prepend({p_themeContent, parsed});
      while (state.m_entries.size() > c_maxEntries) {
        state.m_entries.removeLast();
      }
    }

    return QSharedPointer<vte::Theme>::create(*parsed);
  }

  static void clear() {
    auto &state = cacheState();
    QMutexLocker locker(&state.m_mutex);
    state.m_entries.clear();
    state.m_entriesFontGeneration = state.m_fontGeneration.load(std::memory_order_acquire);
  }

private:
  struct Entry {
    QString m_content;
    QSharedPointer<vte::Theme> m_theme;
  };

  struct State {
    QMutex m_mutex;
    QVector<Entry> m_entries;
    QPointer<QGuiApplication> m_connectedApp;
    std::atomic<quint64> m_fontGeneration{0};
    quint64 m_entriesFontGeneration = 0;
  };

  static constexpr int c_maxEntries = 4;

  static State &cacheState() {
    static State s_state;
    return s_state;
  }

  static void ensureFontDatabaseInvalidationLocked(State &p_state) {
    auto *guiApp = qobject_cast<QGuiApplication *>(QCoreApplication::instance());
    if (guiApp && p_state.m_connectedApp != guiApp) {
      p_state.m_connectedApp = guiApp;
      // Do NOT acquire m_mutex in this direct callback: Qt emits fontDatabaseChanged
      // while holding its internal font-database mutex, whereas theme parsing acquires
      // the font-database mutex under m_mutex. Bumping an atomic generation avoids deadlock.
      QObject::connect(
          guiApp, &QGuiApplication::fontDatabaseChanged, guiApp,
          []() { cacheState().m_fontGeneration.fetch_add(1, std::memory_order_acq_rel); },
          Qt::DirectConnection);
    }
  }
};

} // namespace vnotex

#endif // EDITORTHEMECACHE_H
