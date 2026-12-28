#ifndef VNOTEX_MOMOMODELS_H
#define VNOTEX_MOMOMODELS_H

#include <QAbstractListModel>
#include <QDate>
#include <QDateTime>
#include <QMap>
#include <QSortFilterProxyModel>
#include <QString>
#include <QStringList>
#include <QVector>

namespace vnotex {

struct MomoEntry {
  QString m_id;
  QDateTime m_createdAtUtc;
  QDateTime m_modifiedAtUtc;
  QString m_heading;
  QString m_body;
  QStringList m_tags;
  bool m_isDraft = false;
  int m_sourceIndex = 0;

  QString localCreatedText() const;
  QString localModifiedText() const;
  QDate localCreatedDate() const;
};

// Pure Qt Core list model holding finalized Momo entries for Browse mode.
class MomoListModel : public QAbstractListModel {
  Q_OBJECT
public:
  enum Role {
    IdRole = Qt::UserRole + 1,
    CreatedAtRole,
    ModifiedAtRole,
    LocalCreatedTextRole,
    LocalModifiedTextRole,
    HeadingRole,
    BodyRole,
    TagsRole,
    SourceIndexRole
  };

  explicit MomoListModel(QObject *p_parent = nullptr);

  int rowCount(const QModelIndex &p_parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &p_index, int p_role = Qt::DisplayRole) const override;

  void setEntries(QVector<MomoEntry> p_entries);
  const QVector<MomoEntry> &entries() const { return m_entries; }
  const MomoEntry *entryAt(int p_row) const;
  int findRowById(const QString &p_id) const;

  int totalCount() const { return m_entries.size(); }
  int todayCount(const QDate &p_localToday = QDate::currentDate()) const;
  int last7DaysCount(const QDate &p_localToday = QDate::currentDate()) const;
  int untaggedCount() const;

  // Returns per-tag memo counts including hierarchical parent rollups
  // (deduplicated per memo so "#work" + "#work/vnote" in one memo counts "#work" once).
  QMap<QString, int> hierarchicalTagCounts() const;

private:
  QVector<MomoEntry> m_entries;
};

class MomoFilterProxyModel : public QSortFilterProxyModel {
  Q_OBJECT
public:
  enum class Scope { All, Today, Last7Days, Untagged };

  explicit MomoFilterProxyModel(QObject *p_parent = nullptr);

  void setScope(Scope p_scope);
  Scope scope() const { return m_scope; }

  void setTagFilter(const QString &p_tag);
  const QString &tagFilter() const { return m_tagFilter; }

  void setSearchText(const QString &p_text);
  const QString &searchText() const { return m_searchText; }

  void setNewestFirst(bool p_newestFirst);
  bool newestFirst() const { return m_newestFirst; }

  void setLocalToday(const QDate &p_today);

protected:
  bool filterAcceptsRow(int p_sourceRow, const QModelIndex &p_sourceParent) const override;
  bool lessThan(const QModelIndex &p_left, const QModelIndex &p_right) const override;

private:
  Scope m_scope = Scope::All;
  QString m_tagFilter;
  QString m_searchText;
  bool m_newestFirst = true;
  QDate m_localToday;
};

} // namespace vnotex

#endif // VNOTEX_MOMOMODELS_H
