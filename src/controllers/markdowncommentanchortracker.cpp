#include "markdowncommentanchortracker.h"

#include <utility>

#include <QCryptographicHash>
#include <QStringView>

using namespace vnotex;

namespace {
namespace Range = MarkdownRangeAnchor;

constexpr int c_context = 32;
constexpr size_t c_maxEdits = 1024;
constexpr qsizetype c_maxHistoryCost = 8 * 1024 * 1024;

bool isBoundary(QStringView p_text, int p_pos) {
  return p_pos >= 0 && p_pos <= p_text.size() &&
         (p_pos == p_text.size() || !p_text[p_pos].isLowSurrogate());
}

void position(QJsonObject &p_anchor, int p_start, int p_end) {
  p_anchor.insert(QStringLiteral("start"), p_start);
  p_anchor.insert(QStringLiteral("end"), p_end);
  p_anchor.insert(QStringLiteral("detached"), false);
}

void detach(QJsonObject &p_anchor) {
  p_anchor.remove(QStringLiteral("start"));
  p_anchor.remove(QStringLiteral("end"));
  p_anchor.insert(QStringLiteral("detached"), true);
}

// This is deliberately separate from position(). Typing can shift thousands
// of ranges; extracting the text and context waits until publication or save.
void quote(QJsonObject &p_anchor, QStringView p_source) {
  const int start = Range::start(p_anchor);
  const int end = Range::end(p_anchor);
  int left = qMax(0, start - c_context);
  int right = static_cast<int>(qMin(p_source.size(), qsizetype(end) + c_context));
  if (!isBoundary(p_source, left)) {
    ++left;
  }
  if (!isBoundary(p_source, right)) {
    --right;
  }
  const auto store = [&p_anchor](const QString &p_key, QStringView p_text) {
    if (p_anchor.value(p_key).toString() != p_text || !p_anchor.contains(p_key)) {
      p_anchor.insert(p_key, p_text.toString());
    }
  };
  store(QStringLiteral("text"), p_source.sliced(start, end - start));
  store(QStringLiteral("prefix"), p_source.sliced(left, start - left));
  store(QStringLiteral("suffix"), p_source.sliced(end, right - end));
}

// Match only whole, exact quotes. A repeated quote needs a unique context
// winner; proximity to an old offset is not evidence after an external edit.
int locate(const QJsonObject &p_anchor, QStringView p_source) {
  const auto text = Range::text(p_anchor);
  const auto first = p_source.indexOf(text);
  if (first < 0 || p_source.indexOf(text, first + 1) < 0) {
    return static_cast<int>(first);
  }
  const auto prefix = p_anchor.value(QStringLiteral("prefix")).toString();
  const auto suffix = p_anchor.value(QStringLiteral("suffix")).toString();
  int best = -1;
  int score = 0;
  int runnerUp = 0;
  for (auto pos = first; pos >= 0; pos = p_source.indexOf(text, pos + 1)) {
    const auto end = pos + text.size();
    int left = 0;
    while (left < prefix.size() && left < pos &&
           prefix.at(prefix.size() - left - 1) == p_source[pos - left - 1]) {
      ++left;
    }
    int right = 0;
    while (right < suffix.size() && end + right < p_source.size() &&
           suffix.at(right) == p_source[end + right]) {
      ++right;
    }
    if (left + right > score) {
      runnerUp = score;
      score = left + right;
      best = static_cast<int>(pos);
    } else {
      runnerUp = qMax(runnerUp, left + right);
    }
  }
  return score >= 4 && score >= runnerUp + 2 ? best : -1;
}

void reconcile(QJsonObject &p_anchor, QStringView p_source, bool p_sameSource) {
  if (Range::isDetached(p_anchor)) {
    return;
  }
  int start = Range::start(p_anchor);
  const int end = Range::end(p_anchor);
  const auto text = Range::text(p_anchor);
  if (!p_sameSource || end > p_source.size() || p_source.sliced(start, end - start) != text) {
    start = locate(p_anchor, p_source);
  }
  if (start < 0) {
    detach(p_anchor);
    return;
  }
  position(p_anchor, start, start + static_cast<int>(text.size()));
  quote(p_anchor, p_source);
}
} // namespace

MarkdownCommentAnchorTracker::MarkdownCommentAnchorTracker(CommentSet &p_comments,
                                                           QString p_anchorType,
                                                           QString p_fingerprintKey)
    : m_comments(p_comments), m_anchorType(std::move(p_anchorType)),
      m_fingerprintKey(std::move(p_fingerprintKey)) {}

bool MarkdownCommentAnchorTracker::isTrackedAnchor(const QJsonObject &p_anchor) const {
  if (p_anchor.value(QStringLiteral("type")).toString() != m_anchorType) {
    return false;
  }
  if (m_anchorType == MarkdownRangeAnchor::type()) {
    return MarkdownRangeAnchor::isValid(p_anchor);
  }
  if (m_anchorType == AsciiDocRangeAnchor::type()) {
    return AsciiDocRangeAnchor::isValid(p_anchor);
  }
  return false;
}

bool MarkdownCommentAnchorTracker::setFingerprint() {
  const auto hash = QString::fromLatin1(
      QCryptographicHash::hash(m_durableSource.toUtf8(), QCryptographicHash::Sha256).toHex());
  if (m_comments.m_extraKeys.value(m_fingerprintKey).toString() == hash) {
    return false;
  }
  m_comments.m_extraKeys.insert(m_fingerprintKey, hash);
  return true;
}

bool MarkdownCommentAnchorTracker::initialize(const QString &p_source) {
  m_source = m_durableSource = p_source;
  bool fingerprintChanged = false;
  bool changed = false;
  for (auto &comment : m_comments.m_comments) {
    auto &anchor = comment.m_anchor;
    if (!isTrackedAnchor(anchor)) {
      continue;
    }
    if (m_durable.isEmpty()) {
      fingerprintChanged = setFingerprint();
    }
    const auto original = anchor;
    reconcile(anchor, p_source, !fingerprintChanged);
    changed |= original != anchor;
    m_durable.insert(comment.m_id, anchor);
  }
  return changed || fingerprintChanged;
}

QJsonObject MarkdownCommentAnchorTracker::highlight(int p_start, int p_end,
                                                    QJsonObject p_anchor) const {
  if (p_start >= p_end || !isBoundary(m_source, p_start) || !isBoundary(m_source, p_end)) {
    return {};
  }
  p_anchor.insert(QStringLiteral("type"), m_anchorType);
  position(p_anchor, p_start, p_end);
  quote(p_anchor, m_source);
  return p_anchor;
}

void MarkdownCommentAnchorTracker::track(const Comment &p_comment) {
  if (m_durable.isEmpty()) {
    setFingerprint();
  }
  m_attachedAt.insert(p_comment.m_id, m_revision);
  m_cutOffsets.remove(p_comment.m_id);
  auto anchor = p_comment.m_anchor;
  if (m_source != m_durableSource) {
    // A manual reattachment after a live deletion must not destroy the last
    // saved range on discard. A brand-new quote has no such range to restore.
    const auto old = m_durable.constFind(p_comment.m_id);
    if (old != m_durable.cend() && !Range::isDetached(old.value())) {
      return;
    }
    detach(anchor);
  }
  m_durable.insert(p_comment.m_id, anchor);
}

void MarkdownCommentAnchorTracker::remove(const QString &p_id) {
  m_attachedAt.remove(p_id);
  m_cutOffsets.remove(p_id);
  if (m_durable.remove(p_id) && m_durable.isEmpty()) {
    m_comments.m_extraKeys.remove(m_fingerprintKey);
    m_history.clear();
    m_historyCost = 0;
    m_cut.clear();
  }
}

void MarkdownCommentAnchorTracker::remember(Edit &&p_edit) {
  ++m_revision;
  p_edit.m_cost = p_edit.m_removed.size() * sizeof(QChar);
  for (const auto &anchor : std::as_const(p_edit.m_exceptions)) {
    p_edit.m_cost += 256 + Range::text(anchor).size() * sizeof(QChar);
  }
  m_historyCost += p_edit.m_cost;
  m_history.push_back(std::move(p_edit));
  while (m_history.size() > c_maxEdits || m_historyCost > c_maxHistoryCost) {
    m_historyCost -= m_history.front().m_cost;
    m_history.pop_front();
  }
}

// Undo step counts are not consecutive command IDs: Qt merges typing and a
// single edit block can span many steps. Verify the actual preimage, including
// when a save completes after more typing or after an undo/redo branch.
int MarkdownCommentAnchorTracker::findRevision(const QString &p_source, int p_steps) const {
  QString source = m_source;
  int distance = 0;
  for (auto it = m_history.crbegin(); it != m_history.crend(); ++it) {
    if (p_steps >= 0 && it->m_reset) {
      break; // A reset invalidates Qt's undo stack, not in-flight saves.
    }
    ++distance;
    source.replace(it->m_position, it->m_added, it->m_removed);
    if ((p_steps < 0 || it->m_undoSteps < 0 || it->m_undoSteps == p_steps) && source == p_source) {
      return distance;
    }
  }
  return -1;
}

QJsonObject MarkdownCommentAnchorTracker::rewind(const Comment &p_comment, int p_distance) const {
  if (p_distance < 0 || m_attachedAt.value(p_comment.m_id) > m_revision - p_distance) {
    return {};
  }
  auto anchor = p_comment.m_anchor;
  auto it = m_history.crbegin();
  for (; p_distance > 0; --p_distance, ++it) {
    const auto previous = it->m_exceptions.constFind(p_comment.m_id);
    if (previous != it->m_exceptions.cend()) {
      anchor = previous.value();
      continue;
    }
    if (Range::isDetached(anchor)) {
      continue;
    }
    const int start = Range::start(anchor);
    const int end = Range::end(anchor);
    const int boundary = it->m_position + it->m_added;
    const int shift = static_cast<int>(it->m_removed.size()) - it->m_added;
    if (start >= boundary) {
      position(anchor, start + shift, end + shift);
    } else if (end > boundary) {
      position(anchor, start, end + shift);
    }
  }
  return anchor;
}

bool MarkdownCommentAnchorTracker::update(const QString &p_inserted, int p_position, int p_removed,
                                          int p_undoSteps, int p_redoSteps, bool p_newCommand) {
  const int added = static_cast<int>(p_inserted.size());
  if (p_position < 0 || p_removed < 0 || p_removed > m_source.size() - p_position ||
      (added == p_removed && QStringView(m_source).sliced(p_position, p_removed) == p_inserted)) {
    return false;
  }
  Edit edit;
  edit.m_undoSteps = m_undoSteps;
  const bool undo = !p_newCommand && (p_undoSteps < m_undoSteps || p_redoSteps > m_redoSteps);
  const bool redo =
      !p_newCommand && (p_redoSteps < m_redoSteps || (m_undone && p_undoSteps > m_undoSteps));
  // availableRedoSteps() can already be zero with one redo remaining.
  m_undone = undo || redo || p_redoSteps > 0;
  m_undoSteps = p_undoSteps;
  m_redoSteps = p_redoSteps;
  if (m_durable.isEmpty()) {
    m_source.replace(p_position, p_removed, p_inserted);
    return false;
  }

  edit.m_position = p_position;
  edit.m_added = added;
  edit.m_removed = m_source.mid(p_position, p_removed);
  int distance = -1;
  if (undo || redo) {
    QString target = m_source;
    target.replace(p_position, p_removed, p_inserted);
    distance = findRevision(target, p_undoSteps);
  }
  const int oldEnd = p_position + p_removed;
  const int newEnd = p_position + added;
  const int shift = added - p_removed;
  const bool paste =
      !m_cutOffsets.isEmpty() && !p_removed && p_inserted == m_cut && !m_source.contains(m_cut);
  if (p_removed) {
    m_cut.clear();
    m_cutOffsets.clear();
  }
  bool changed = false;
  for (auto &comment : m_comments.m_comments) {
    if (!m_durable.contains(comment.m_id)) {
      continue;
    }
    auto &anchor = comment.m_anchor;
    const int start = Range::start(anchor);
    const int end = Range::end(anchor);
    const auto restored = rewind(comment, distance);
    if (!restored.isEmpty()) {
      // Record the reverse of undo too: redo must restore the same state, not
      // re-run a heuristic on text which may already have repeated quotes.
      if (anchor != restored || (shift && end > p_position)) {
        edit.m_exceptions.insert(comment.m_id, anchor);
        anchor = restored;
      }
      changed = true;
    } else if (Range::isDetached(anchor)) {
      const auto offset = m_cutOffsets.constFind(comment.m_id);
      if (paste && offset != m_cutOffsets.cend()) {
        edit.m_exceptions.insert(comment.m_id, anchor);
        const int pos = p_position + offset.value();
        position(anchor, pos, pos + static_cast<int>(Range::text(anchor).size()));
        changed = true;
      }
    } else if (end <= p_position) {
      continue;
    } else if (start >= oldEnd) {
      // Insertion at the start moves the whole range; at the end it does
      // nothing. Only strictly interior insertion grows a highlight.
      if (shift) {
        position(anchor, start + shift, end + shift);
        changed = true;
      }
    } else if (start < p_position && end > oldEnd) {
      position(anchor, start, end + shift);
      changed = true;
    } else {
      edit.m_exceptions.insert(comment.m_id, anchor);
      changed = true;
      if (start == p_position && end == oldEnd && added) {
        position(anchor, start, newEnd);
      } else if (start < p_position) {
        position(anchor, start, end == oldEnd ? newEnd : p_position);
      } else if (end > oldEnd) {
        position(anchor, start == p_position ? p_position : newEnd, end + shift);
      } else {
        // A larger replacement can be a paragraph reorder. Only a verified
        // quote inside the replaced block can carry a fully covered range.
        quote(anchor, m_source);
        const int match = added ? locate(anchor, p_inserted) : -1;
        if (match >= 0) {
          position(anchor, p_position + match, p_position + match + end - start);
        } else {
          detach(anchor);
          if (!added) {
            m_cut = edit.m_removed;
            m_cutOffsets.insert(comment.m_id, start - p_position);
          }
        }
      }
    }
  }
  if (paste) {
    m_cut.clear();
    m_cutOffsets.clear();
  }
  m_source.replace(p_position, p_removed, p_inserted);
  remember(std::move(edit));
  if (distance >= 0) {
    // Journal entries can predate a quote refresh, even outside this edit.
    m_firstDirty = 0;
    m_lastDirty = static_cast<int>(m_source.size());
  } else {
    m_lastDirty = m_firstDirty >= 0 && m_lastDirty > oldEnd ? m_lastDirty + shift : newEnd;
    m_firstDirty = m_firstDirty < 0 ? p_position : qMin(m_firstDirty, p_position);
  }
  return changed;
}

void MarkdownCommentAnchorTracker::refreshQuotes() {
  if (m_firstDirty < 0) {
    return;
  }
  for (auto &comment : m_comments.m_comments) {
    if (m_durable.contains(comment.m_id) && !Range::isDetached(comment.m_anchor) &&
        Range::end(comment.m_anchor) >= m_firstDirty - c_context &&
        Range::start(comment.m_anchor) - c_context <= m_lastDirty) {
      quote(comment.m_anchor, m_source);
    }
  }
  m_firstDirty = -1;
}

bool MarkdownCommentAnchorTracker::saved(const QString &p_source) {
  if (m_durable.isEmpty()) {
    m_durableSource = p_source;
    return false;
  }
  const bool current = p_source == m_source;
  if (!current && p_source == m_durableSource) {
    return false;
  }
  const int distance = current ? 0 : findRevision(p_source);
  bool changed = false;
  for (const auto &comment : std::as_const(m_comments.m_comments)) {
    auto durable = m_durable.find(comment.m_id);
    if (durable == m_durable.end()) {
      continue;
    }
    auto anchor = rewind(comment, distance);
    if (anchor.isEmpty()) {
      // Replacement outside the tracked document, or older than the journal.
      // Never apply live coordinates to that file. Recover only from the last
      // durable quote, preserving a new unsaved comment as detached.
      anchor = durable.value();
      reconcile(anchor, p_source, false);
    } else if (!Range::isDetached(anchor)) {
      quote(anchor, p_source);
    }
    if (anchor != durable.value()) {
      durable.value() = anchor;
      changed = true;
    }
  }
  m_durableSource = p_source;
  return setFingerprint() || changed;
}

bool MarkdownCommentAnchorTracker::reset(const QString &p_source, bool p_durable) {
  const bool changed = p_durable && p_source != m_durableSource && saved(p_source);
  const bool restore = p_source == m_durableSource;
  const int distance = restore || p_source == m_source ? 0 : findRevision(p_source);
  refreshQuotes();
  Edit reset;
  reset.m_reset = true;
  reset.m_removed = m_source;
  reset.m_added = static_cast<int>(p_source.size());
  for (auto &comment : m_comments.m_comments) {
    const auto durable = m_durable.constFind(comment.m_id);
    if (durable == m_durable.cend()) {
      continue;
    }
    reset.m_exceptions.insert(comment.m_id, comment.m_anchor);
    if (restore) {
      comment.m_anchor = durable.value();
    } else {
      auto anchor = rewind(comment, distance);
      if (anchor.isEmpty()) {
        reconcile(comment.m_anchor, p_source, false);
      } else {
        comment.m_anchor = anchor;
      }
    }
  }
  m_source = p_source;
  m_firstDirty = restore ? -1 : 0;
  m_lastDirty = static_cast<int>(m_source.size());
  if (!reset.m_exceptions.isEmpty()) {
    remember(std::move(reset));
  }
  m_cut.clear();
  m_cutOffsets.clear();
  m_undoSteps = -1;
  m_redoSteps = 0;
  m_undone = false;
  return changed;
}

CommentSet MarkdownCommentAnchorTracker::durableComments() const {
  CommentSet result = m_comments;
  for (auto &comment : result.m_comments) {
    const auto durable = m_durable.constFind(comment.m_id);
    if (durable != m_durable.cend()) {
      comment.m_anchor = durable.value();
    }
  }
  return result;
}
