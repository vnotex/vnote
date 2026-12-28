#include "momomodels.h"

#include <QSet>

using namespace vnotex;

QString MomoEntry::localCreatedText() const {
  if (m_createdAtUtc.isValid()) {
    return m_createdAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
  }
  return m_heading;
}

QString MomoEntry::localModifiedText() const {
  if (m_modifiedAtUtc.isValid()) {
    return m_modifiedAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
  }
  return QString();
}

QDate MomoEntry::localCreatedDate() const {
  return m_createdAtUtc.isValid() ? m_createdAtUtc.toLocalTime().date() : QDate();
}

MomoListModel::MomoListModel(QObject *p_parent) : QAbstractListModel(p_parent) {}

int MomoListModel::rowCount(const QModelIndex &p_parent) const {
  return p_parent.isValid() ? 0 : m_entries.size();
}

QVariant MomoListModel::data(const QModelIndex &p_index, int p_role) const {
  if (!p_index.isValid() || p_index.row() < 0 || p_index.row() >= m_entries.size()) {
    return {};
  }
  const auto &entry = m_entries.at(p_index.row());
  switch (p_role) {
  case Qt::DisplayRole:
  case BodyRole:
    return entry.m_body;
  case IdRole:
    return entry.m_id;
  case CreatedAtRole:
    return entry.m_createdAtUtc;
  case ModifiedAtRole:
    return entry.m_modifiedAtUtc;
  case LocalCreatedTextRole:
    return entry.localCreatedText();
  case LocalModifiedTextRole:
    return entry.localModifiedText();
  case HeadingRole:
    return entry.m_heading;
  case TagsRole:
    return entry.m_tags;
  case SourceIndexRole:
    return entry.m_sourceIndex;
  default:
    return {};
  }
}

void MomoListModel::setEntries(QVector<MomoEntry> p_entries) {
  beginResetModel();
  m_entries = std::move(p_entries);
  endResetModel();
}

const MomoEntry *MomoListModel::entryAt(int p_row) const {
  if (p_row < 0 || p_row >= m_entries.size()) {
    return nullptr;
  }
  return &m_entries.at(p_row);
}

int MomoListModel::findRowById(const QString &p_id) const {
  for (int i = 0; i < m_entries.size(); ++i) {
    if (m_entries.at(i).m_id == p_id) {
      return i;
    }
  }
  return -1;
}

int MomoListModel::todayCount(const QDate &p_localToday) const {
  int count = 0;
  for (const auto &entry : m_entries) {
    if (entry.localCreatedDate() == p_localToday) {
      ++count;
    }
  }
  return count;
}

int MomoListModel::last7DaysCount(const QDate &p_localToday) const {
  const QDate cutoff = p_localToday.addDays(-6);
  int count = 0;
  for (const auto &entry : m_entries) {
    const QDate d = entry.localCreatedDate();
    if (d.isValid() && d >= cutoff && d <= p_localToday) {
      ++count;
    }
  }
  return count;
}

int MomoListModel::untaggedCount() const {
  int count = 0;
  for (const auto &entry : m_entries) {
    if (entry.m_tags.isEmpty()) {
      ++count;
    }
  }
  return count;
}

QMap<QString, int> MomoListModel::hierarchicalTagCounts() const {
  QMap<QString, int> counts;
  for (const auto &entry : m_entries) {
    QSet<QString> memoPrefixes;
    for (const auto &tag : entry.m_tags) {
      const QStringList parts = tag.split(QLatin1Char('/'), Qt::SkipEmptyParts);
      QString prefix;
      for (const auto &part : parts) {
        prefix = prefix.isEmpty() ? part : (prefix + QLatin1Char('/') + part);
        memoPrefixes.insert(prefix);
      }
    }
    for (const auto &prefix : memoPrefixes) {
      counts[prefix] = counts.value(prefix, 0) + 1;
    }
  }
  return counts;
}

MomoFilterProxyModel::MomoFilterProxyModel(QObject *p_parent)
    : QSortFilterProxyModel(p_parent), m_localToday(QDate::currentDate()) {
  setDynamicSortFilter(true);
  sort(0, Qt::AscendingOrder);
}

void MomoFilterProxyModel::setScope(Scope p_scope) {
  if (m_scope == p_scope) {
    return;
  }
  m_scope = p_scope;
  invalidateFilter();
}

void MomoFilterProxyModel::setTagFilter(const QString &p_tag) {
  if (m_tagFilter == p_tag) {
    return;
  }
  m_tagFilter = p_tag;
  invalidateFilter();
}

void MomoFilterProxyModel::setSearchText(const QString &p_text) {
  const QString trimmed = p_text.trimmed();
  if (m_searchText == trimmed) {
    return;
  }
  m_searchText = trimmed;
  invalidateFilter();
}

void MomoFilterProxyModel::setNewestFirst(bool p_newestFirst) {
  if (m_newestFirst == p_newestFirst) {
    return;
  }
  m_newestFirst = p_newestFirst;
  invalidate();
  sort(0, Qt::AscendingOrder);
}

void MomoFilterProxyModel::setLocalToday(const QDate &p_today) {
  if (m_localToday == p_today) {
    return;
  }
  m_localToday = p_today;
  if (m_scope == Scope::Today || m_scope == Scope::Last7Days) {
    invalidateFilter();
  }
}

bool MomoFilterProxyModel::filterAcceptsRow(int p_sourceRow,
                                            const QModelIndex &p_sourceParent) const {
  auto *model = qobject_cast<const MomoListModel *>(sourceModel());
  if (!model) {
    return true;
  }
  const MomoEntry *entry = model->entryAt(p_sourceRow);
  if (!entry) {
    return false;
  }

  const QDate today = m_localToday.isValid() ? m_localToday : QDate::currentDate();
  switch (m_scope) {
  case Scope::All:
    break;
  case Scope::Today:
    if (entry->localCreatedDate() != today) {
      return false;
    }
    break;
  case Scope::Last7Days: {
    const QDate d = entry->localCreatedDate();
    if (!d.isValid() || d < today.addDays(-6) || d > today) {
      return false;
    }
    break;
  }
  case Scope::Untagged:
    if (!entry->m_tags.isEmpty()) {
      return false;
    }
    break;
  }

  if (!m_tagFilter.isEmpty()) {
    const QString prefix = m_tagFilter + QLatin1Char('/');
    bool tagMatched = false;
    for (const auto &tag : entry->m_tags) {
      if (tag == m_tagFilter || tag.startsWith(prefix)) {
        tagMatched = true;
        break;
      }
    }
    if (!tagMatched) {
      return false;
    }
  }

  if (!m_searchText.isEmpty()) {
    bool textMatched = entry->m_body.contains(m_searchText, Qt::CaseInsensitive);
    if (!textMatched) {
      for (const auto &tag : entry->m_tags) {
        if (tag.contains(m_searchText, Qt::CaseInsensitive)) {
          textMatched = true;
          break;
        }
      }
    }
    if (!textMatched) {
      return false;
    }
  }

  return true;
}

bool MomoFilterProxyModel::lessThan(const QModelIndex &p_left, const QModelIndex &p_right) const {
  const auto leftTime = sourceModel()->data(p_left, MomoListModel::CreatedAtRole).toDateTime();
  const auto rightTime = sourceModel()->data(p_right, MomoListModel::CreatedAtRole).toDateTime();
  if (leftTime != rightTime) {
    return m_newestFirst ? (leftTime > rightTime) : (leftTime < rightTime);
  }
  const int leftIdx = sourceModel()->data(p_left, MomoListModel::SourceIndexRole).toInt();
  const int rightIdx = sourceModel()->data(p_right, MomoListModel::SourceIndexRole).toInt();
  return m_newestFirst ? (leftIdx > rightIdx) : (leftIdx < rightIdx);
}
