#ifndef VIEWPOSITIONHISTORY_H
#define VIEWPOSITIONHISTORY_H

#include <QJsonObject>
#include <QPointer>
#include <QString>
#include <QTextCursor>
#include <QTextDocument>
#include <QVector>
#include <QWidget>

#include <cstdlib>
#include <optional>

#include <core/global.h>

namespace vnotex {

// Per-ViewWindow2 bounded back/forward position history.
// Supports both caret-based text editors (with live QTextCursor tracking + logical
// line/column fallback) and jump-based non-caret views (top-line or custom JSON state).
class ViewPositionHistory {
public:
  static constexpr int c_defaultMaxSize = 64;
  static constexpr int c_defaultLineJumpThreshold = 8;

  struct Entry {
    ViewWindowMode m_mode = ViewWindowMode::Read;
    int m_cursorLine = -1;
    int m_cursorPositionInBlock = -1;
    int m_topLineNumber = -1;
    QPointer<QTextDocument> m_document;
    QTextCursor m_textCursor;
    QJsonObject m_customState;
    QString m_anchorKey;
    QPointer<QWidget> m_widget;

    bool hasCursor() const { return m_cursorLine >= 0; }
    bool hasTopLine() const { return m_topLineNumber >= 0; }
    bool hasCustomState() const { return !m_customState.isEmpty(); }
    bool isValid() const { return hasCursor() || hasTopLine() || hasCustomState(); }

    // Effective cursor line, preferring the live QTextCursor when still attached
    // to its document so edits above the saved spot do not drift.
    int effectiveCursorLine() const {
      if (m_document && !m_textCursor.isNull() && m_textCursor.document() == m_document.data()) {
        return m_textCursor.blockNumber();
      }
      return m_cursorLine;
    }

    int effectiveCursorPositionInBlock() const {
      if (m_document && !m_textCursor.isNull() && m_textCursor.document() == m_document.data()) {
        return m_textCursor.positionInBlock();
      }
      return m_cursorPositionInBlock;
    }
  };

  class ScopedNavigation {
  public:
    explicit ScopedNavigation(ViewPositionHistory &p_history) : m_history(&p_history) {
      ++m_history->m_navigationDepth;
    }

    ~ScopedNavigation() {
      if (m_history && m_history->m_navigationDepth > 0) {
        --m_history->m_navigationDepth;
      }
    }

    ScopedNavigation(const ScopedNavigation &) = delete;
    ScopedNavigation &operator=(const ScopedNavigation &) = delete;

  private:
    ViewPositionHistory *m_history = nullptr;
  };

  explicit ViewPositionHistory(int p_maxSize = c_defaultMaxSize,
                               int p_lineJumpThreshold = c_defaultLineJumpThreshold)
      : m_maxSize(p_maxSize > 0 ? p_maxSize : c_defaultMaxSize),
        m_lineJumpThreshold(p_lineJumpThreshold > 0 ? p_lineJumpThreshold
                                                    : c_defaultLineJumpThreshold) {}

  bool isNavigating() const { return m_navigationDepth > 0; }

  bool canGoBack() const { return m_index > 0; }

  bool canGoForward() const { return m_index >= 0 && m_index + 1 < m_entries.size(); }

  int size() const { return m_entries.size(); }

  int currentIndex() const { return m_index; }

  int maxSize() const { return m_maxSize; }

  void clear() {
    m_entries.clear();
    m_index = -1;
    m_restoredAnchor.reset();
    m_pendingDeparture.reset();
  }

  // Drop live QTextCursor anchors across wholesale document reloads (e.g. setPlainText)
  // while keeping logical line/column fallback coordinates intact.
  void invalidateTextCursors() {
    for (auto &entry : m_entries) {
      entry.m_document.clear();
      entry.m_textCursor = QTextCursor();
    }
    if (m_restoredAnchor) {
      m_restoredAnchor->m_document.clear();
      m_restoredAnchor->m_textCursor = QTextCursor();
    }
  }

  // Record a position. Nearby movements coalesce into the current slot (preserving
  // any forward branch); significant jumps or p_forceNew push a new slot and truncate
  // the forward branch.
  void record(const Entry &p_entry, bool p_forceNew = false) {
    if (isNavigating() || !p_entry.isValid()) {
      return;
    }

    if (m_entries.isEmpty()) {
      m_entries.push_back(p_entry);
      m_index = 0;
      m_restoredAnchor.reset();
      m_pendingDeparture.reset();
      return;
    }

    const auto &baseline = m_restoredAnchor ? *m_restoredAnchor : m_entries[m_index];
    if (isSamePosition(baseline, p_entry)) {
      m_pendingDeparture.reset();
      return;
    }

    m_pendingDeparture.reset();
    if (!p_forceNew && isNearby(baseline, p_entry)) {
      m_entries[m_index] = p_entry;
      m_restoredAnchor.reset();
      return;
    }

    pushEntry(p_entry);
  }

  // Synchronize the live position before stepping back so navigating forward can
  // return to where the user actually was. Does not truncate forward history if
  // the live position matches the last restored cross-mode anchor or is nearby.
  void syncCurrentBeforeBack(const Entry &p_current) {
    if (!p_current.isValid() || m_entries.isEmpty() || m_index < 0) {
      return;
    }
    if (m_pendingDeparture && isSamePosition(*m_pendingDeparture, p_current)) {
      return;
    }

    const auto &baseline = m_restoredAnchor ? *m_restoredAnchor : m_entries[m_index];
    if (isSamePosition(baseline, p_current)) {
      return;
    }

    if (isNearby(baseline, p_current)) {
      if (!m_restoredAnchor) {
        m_entries[m_index] = p_current;
      }
      return;
    }

    pushEntry(p_current);
  }

  // Step backward one entry without modifying state if at index 0.
  std::optional<Entry> stepBack() {
    if (!canGoBack()) {
      return std::nullopt;
    }
    --m_index;
    m_restoredAnchor.reset();
    return m_entries[m_index];
  }

  // Step forward one entry without modifying state if at tail.
  std::optional<Entry> stepForward() {
    if (!canGoForward()) {
      return std::nullopt;
    }
    ++m_index;
    m_restoredAnchor.reset();
    return m_entries[m_index];
  }

  // Set index explicitly (used to roll back on failed restore or skip stale entries).
  void setCurrentIndex(int p_index) {
    if (m_entries.isEmpty()) {
      m_index = -1;
      return;
    }
    if (p_index >= 0 && p_index < m_entries.size()) {
      m_index = p_index;
    }
  }

  // Record the effective post-restore position so cross-mode replay does not treat
  // the projected spot as a new user jump on the next Back/Forward press.
  void setRestoredAnchor(const Entry &p_effective,
                         const std::optional<Entry> &p_pendingDeparture = std::nullopt) {
    if (p_effective.isValid()) {
      m_restoredAnchor = p_effective;
    } else {
      m_restoredAnchor.reset();
    }
    if (p_pendingDeparture && p_pendingDeparture->isValid()) {
      m_pendingDeparture = *p_pendingDeparture;
    } else {
      m_pendingDeparture.reset();
    }
  }
  // Adopt the actual landing position reported by an async reader for the active
  // replay without recording a new jump or truncating the forward branch.
  void adoptRestoredPosition(const Entry &p_actual) {
    if (p_actual.isValid()) {
      m_restoredAnchor = p_actual;
    }
    m_pendingDeparture.reset();
  }

  const Entry *entryAt(int p_index) const {
    if (p_index < 0 || p_index >= m_entries.size()) {
      return nullptr;
    }
    return &m_entries[p_index];
  }

  static bool isSamePosition(const Entry &p_a, const Entry &p_b) {
    if (p_a.m_mode != p_b.m_mode) {
      return false;
    }
    if (p_a.hasCustomState() || p_b.hasCustomState()) {
      return p_a.m_widget == p_b.m_widget && p_a.m_anchorKey == p_b.m_anchorKey &&
             p_a.m_customState == p_b.m_customState;
    }
    if (p_a.hasCursor() && p_b.hasCursor()) {
      return p_a.effectiveCursorLine() == p_b.effectiveCursorLine() &&
             p_a.effectiveCursorPositionInBlock() == p_b.effectiveCursorPositionInBlock();
    }
    if (p_a.hasTopLine() && p_b.hasTopLine() && !p_a.hasCursor() && !p_b.hasCursor()) {
      return p_a.m_topLineNumber == p_b.m_topLineNumber && p_a.m_anchorKey == p_b.m_anchorKey;
    }
    return false;
  }

private:
  void pushEntry(const Entry &p_entry) {
    if (m_index + 1 < m_entries.size()) {
      m_entries.resize(m_index + 1);
    }
    m_entries.push_back(p_entry);
    while (m_entries.size() > m_maxSize) {
      m_entries.removeFirst();
    }
    m_index = m_entries.size() - 1;
    m_restoredAnchor.reset();
  }

  bool isNearby(const Entry &p_a, const Entry &p_b) const {
    if (p_a.m_mode != p_b.m_mode) {
      return false;
    }
    // Never treat two absent (-1) channels as nearby; compare only valid channels.
    if (p_a.hasCustomState() || p_b.hasCustomState()) {
      if (!p_a.hasCustomState() || !p_b.hasCustomState()) {
        return false;
      }
      if (!p_a.m_anchorKey.isEmpty() || !p_b.m_anchorKey.isEmpty()) {
        return p_a.m_anchorKey == p_b.m_anchorKey;
      }
      return false;
    }
    if (p_a.hasCursor() && p_b.hasCursor()) {
      return std::abs(p_a.effectiveCursorLine() - p_b.effectiveCursorLine()) < m_lineJumpThreshold;
    }
    if (p_a.hasTopLine() && p_b.hasTopLine() && !p_a.hasCursor() && !p_b.hasCursor()) {
      return std::abs(p_a.m_topLineNumber - p_b.m_topLineNumber) < m_lineJumpThreshold;
    }
    return false;
  }

  int m_maxSize = c_defaultMaxSize;
  int m_lineJumpThreshold = c_defaultLineJumpThreshold;
  QVector<Entry> m_entries;
  int m_index = -1;
  int m_navigationDepth = 0;
  std::optional<Entry> m_pendingDeparture;
  std::optional<Entry> m_restoredAnchor;
};

} // namespace vnotex

#endif // VIEWPOSITIONHISTORY_H
