#include "dashboardcontroller.h"

#include <QJsonArray>

#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <core/widgetconfig.h>
#include <gui/services/stickerfactory.h>

using namespace vnotex;

namespace {
constexpr int kDefaultColumns = 12;
constexpr int kDefaultRowSpan = 3;
constexpr int kDefaultColSpan = 4;
// Defensive bounds so a corrupt/hand-edited vnotex.json cannot hang the app.
// (kMaxRows / kMaxRowSpan are public on DashboardController: the drag path and
// its tests assert against them.)
constexpr int kMaxColumns = 64;
constexpr int kMaxRows = DashboardController::kMaxRows;
constexpr int kMaxStickers = 512;
} // namespace

DashboardController::DashboardController(ServiceLocator &p_services, QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {}

StickerFactory *DashboardController::factory() const { return m_services.get<StickerFactory>(); }

QStringList DashboardController::availableStickerTypes() const {
  auto *fac = factory();
  return fac ? fac->registeredTypes() : QStringList();
}

DashboardController::StickerRecord *DashboardController::recordById(const QString &p_id) {
  for (StickerRecord &rec : m_records) {
    if (rec.id == p_id) {
      return &rec;
    }
  }
  return nullptr;
}

const DashboardController::StickerRecord *
DashboardController::recordById(const QString &p_id) const {
  for (const StickerRecord &rec : m_records) {
    if (rec.id == p_id) {
      return &rec;
    }
  }
  return nullptr;
}

// ============ Persistence ============

void DashboardController::load() {
  m_loading = true;
  m_records.clear();

  auto *configMgr = m_services.get<ConfigMgr2>();
  QJsonObject layout;
  if (configMgr) {
    layout = configMgr->getWidgetConfig().getDashboardLayout();
  }

  if (layout.isEmpty()) {
    seedDefaultLayout();
    m_loading = false;
    emit layoutReloaded(m_records, m_columns);
    persist();
    return;
  }

  m_columns = layout.value(QStringLiteral("columns")).toInt(kDefaultColumns);
  if (m_columns <= 0) {
    m_columns = kDefaultColumns;
  }
  m_columns = qBound(1, m_columns, kMaxColumns);

  const QJsonArray stickers = layout.value(QStringLiteral("stickers")).toArray();
  const int count = qMin(stickers.size(), kMaxStickers);
  for (int i = 0; i < count; ++i) {
    const QJsonObject obj = stickers.at(i).toObject();
    placeRecord(
        obj.value(QStringLiteral("type")).toString(), obj.value(QStringLiteral("row")).toInt(0),
        obj.value(QStringLiteral("col")).toInt(0), obj.value(QStringLiteral("rowSpan")).toInt(1),
        obj.value(QStringLiteral("colSpan")).toInt(1),
        obj.value(QStringLiteral("settings")).toObject());
  }

  m_loading = false;
  emit layoutReloaded(m_records, m_columns);
}

void DashboardController::resetLayout() {
  // Discard the current layout and rebuild from the built-in defaults, then
  // persist so the reset survives a restart. Mirrors the empty-config branch of
  // load(): seed, notify the view to rebuild, then write once.
  m_loading = true;
  m_records.clear();
  m_nextId = 0;
  seedDefaultLayout();
  m_loading = false;
  emit layoutReloaded(m_records, m_columns);
  persist();
}

void DashboardController::seedDefaultLayout() {
  m_columns = kDefaultColumns;
  auto *fac = factory();
  // Seed a short Greeting banner across the top of the left column.
  if (fac && fac->hasCreator(QStringLiteral("greeting"))) {
    constexpr int kGreetingRowSpan = 1;
    placeRecord(QStringLiteral("greeting"), 0, 0, kGreetingRowSpan, kDefaultColSpan, QJsonObject());
  }
  // Seed a Calendar sticker directly below the Greeting banner.
  if (fac && fac->hasCreator(QStringLiteral("calendar"))) {
    placeRecord(QStringLiteral("calendar"), 1, 0, kDefaultRowSpan, kDefaultColSpan, QJsonObject());
  }
  if (fac && fac->hasCreator(QStringLiteral("todos"))) {
    placeRecord(QStringLiteral("todos"), 1 + kDefaultRowSpan, 0, kDefaultRowSpan, kDefaultColSpan,
                QJsonObject());
  }
  // The right column (starting at kDefaultColSpan) stacks the Activity sticker
  // at the top with the History sticker directly below it. Both share the same
  // width (one extra column wider than the default) so the column aligns.
  constexpr int kRightColSpan = kDefaultColSpan + 1;
  constexpr int kActivityRowSpan = 2;
  // Seed an Activity sticker at the top of the right column.
  if (fac && fac->hasCreator(QStringLiteral("activity"))) {
    placeRecord(QStringLiteral("activity"), 0, kDefaultColSpan, kActivityRowSpan, kRightColSpan,
                QJsonObject());
  }
  // Seed a History sticker in the right column, directly below Activity. Give it
  // a taller span so several recent files are visible at once.
  if (fac && fac->hasCreator(QStringLiteral("history"))) {
    constexpr int kHistoryRowSpan = 4;
    placeRecord(QStringLiteral("history"), kActivityRowSpan, kDefaultColSpan, kHistoryRowSpan,
                kRightColSpan, QJsonObject());
  }
  // Seed a Momo quick-capture sticker in the right column, directly below History.
  if (fac && fac->hasCreator(QStringLiteral("momo"))) {
    constexpr int kMomoRowSpan = 2;
    placeRecord(QStringLiteral("momo"), kActivityRowSpan + 4, kDefaultColSpan, kMomoRowSpan,
                kRightColSpan, QJsonObject());
  }
}

void DashboardController::persist() {
  if (m_loading) {
    return;
  }

  QJsonObject layout;
  layout[QStringLiteral("columns")] = m_columns;

  QJsonArray stickers;
  for (const StickerRecord &rec : m_records) {
    QJsonObject obj;
    obj[QStringLiteral("type")] = rec.type;
    obj[QStringLiteral("row")] = rec.row;
    obj[QStringLiteral("col")] = rec.col;
    obj[QStringLiteral("rowSpan")] = rec.rowSpan;
    obj[QStringLiteral("colSpan")] = rec.colSpan;
    obj[QStringLiteral("settings")] = rec.settings;
    stickers.append(obj);
  }
  layout[QStringLiteral("stickers")] = stickers;

  auto *configMgr = m_services.get<ConfigMgr2>();
  if (configMgr) {
    configMgr->getWidgetConfig().setDashboardLayout(layout);
  }

  emit contentChanged();
}

// ============ Placement ============

QString DashboardController::placeRecord(const QString &p_typeId, int p_row, int p_col,
                                         int p_rowSpan, int p_colSpan,
                                         const QJsonObject &p_settings) {
  auto *fac = factory();
  if (!fac || !fac->hasCreator(p_typeId)) {
    return QString();
  }

  const int rowSpan = qBound(1, p_rowSpan, kMaxRowSpan);
  const int colSpan = qBound(1, p_colSpan, m_columns);
  const int row = qBound(0, p_row, kMaxRows);
  const int col = qBound(0, p_col, m_columns - colSpan);

  if (m_records.size() >= kMaxStickers) {
    return QString();
  }

  if (!regionFree(row, col, rowSpan, colSpan)) {
    return QString();
  }

  StickerRecord rec;
  rec.id = QStringLiteral("s%1").arg(m_nextId++);
  rec.type = p_typeId.toLower();
  rec.row = row;
  rec.col = col;
  rec.rowSpan = rowSpan;
  rec.colSpan = colSpan;
  rec.settings = p_settings;

  m_records.append(rec);
  return rec.id;
}

// ============ Mutations ============

bool DashboardController::addStickerOfType(const QString &p_typeId) {
  auto *fac = factory();
  if (!fac || !fac->hasCreator(p_typeId)) {
    return false;
  }
  const QPair<int, int> cell = nextFreeCell(kDefaultRowSpan, kDefaultColSpan);
  const QString id = placeRecord(p_typeId, cell.first, cell.second, kDefaultRowSpan,
                                 kDefaultColSpan, QJsonObject());
  if (id.isEmpty()) {
    return false;
  }

  // Emit a detached snapshot: the view may synchronously roll the record back
  // (via removeSticker) if it cannot realize the sticker widget, which would
  // otherwise mutate m_records out from under the signal argument.
  const StickerRecord snapshot = *recordById(id);
  emit stickerPlaced(snapshot);

  // If the view rolled the placement back, it already persisted; do not persist
  // again and report failure.
  if (!recordById(id)) {
    return false;
  }
  persist();
  return true;
}

void DashboardController::moveSticker(const QString &p_id, int p_dRow, int p_dCol) {
  const StickerRecord *rec = recordById(p_id);
  if (!rec) {
    return;
  }
  setStickerGeometry(p_id, rec->row + p_dRow, rec->col + p_dCol, rec->rowSpan, rec->colSpan);
}

bool DashboardController::previewStickerGeometry(const QString &p_id, const StickerGeometry &p_geo,
                                                 StickerGeometry *p_normalized,
                                                 bool *p_unchanged) const {
  if (p_unchanged) {
    *p_unchanged = false;
  }

  const StickerRecord *rec = recordById(p_id);
  if (!rec) {
    return false;
  }

  // The ONLY place board bounds are applied. Keep the clamp order: colSpan is
  // clamped first because col's upper bound depends on it.
  StickerGeometry geo;
  geo.rowSpan = qBound(1, p_geo.rowSpan, kMaxRowSpan);
  geo.colSpan = qBound(1, p_geo.colSpan, m_columns);
  geo.row = qBound(0, p_geo.row, kMaxRows);
  geo.col = qBound(0, p_geo.col, m_columns - geo.colSpan);
  if (p_normalized) {
    *p_normalized = geo;
  }

  const StickerGeometry current{rec->row, rec->col, rec->rowSpan, rec->colSpan};
  if (geo == current) {
    if (p_unchanged) {
      *p_unchanged = true;
    }
    return true;
  }

  // Reject-and-noop on collision (this iteration's policy).
  return regionFree(geo.row, geo.col, geo.rowSpan, geo.colSpan, rec);
}

void DashboardController::setStickerGeometry(const QString &p_id, int p_row, int p_col,
                                             int p_rowSpan, int p_colSpan) {
  const StickerGeometry requested{p_row, p_col, p_rowSpan, p_colSpan};
  StickerGeometry geo;
  bool unchanged = false;
  if (!previewStickerGeometry(p_id, requested, &geo, &unchanged) || unchanged) {
    return;
  }

  // previewStickerGeometry already proved the record exists.
  StickerRecord *rec = recordById(p_id);
  rec->row = geo.row;
  rec->col = geo.col;
  rec->rowSpan = geo.rowSpan;
  rec->colSpan = geo.colSpan;

  const StickerRecord snapshot = *rec;
  emit stickerMoved(snapshot);
  persist();
}

void DashboardController::removeSticker(const QString &p_id) {
  for (int i = 0; i < m_records.size(); ++i) {
    if (m_records.at(i).id == p_id) {
      m_records.remove(i);
      emit stickerRemoved(p_id);
      persist();
      return;
    }
  }
}

void DashboardController::updateStickerSettings(const QString &p_id,
                                                const QJsonObject &p_settings) {
  StickerRecord *rec = recordById(p_id);
  if (!rec) {
    return;
  }
  rec->settings = p_settings;
  persist();
}

void DashboardController::setInitialStickerSettings(const QString &p_id,
                                                    const QJsonObject &p_settings) {
  StickerRecord *rec = recordById(p_id);
  if (rec) {
    rec->settings = p_settings;
  }
}

// ============ Occupancy ============

bool DashboardController::regionFree(int p_row, int p_col, int p_rowSpan, int p_colSpan,
                                     const StickerRecord *p_exclude) const {
  if (p_col < 0 || p_col + p_colSpan > m_columns || p_row < 0) {
    return false;
  }
  for (const StickerRecord &rec : m_records) {
    if (&rec == p_exclude) {
      continue;
    }
    const bool rowOverlap = p_row < rec.row + rec.rowSpan && rec.row < p_row + p_rowSpan;
    const bool colOverlap = p_col < rec.col + rec.colSpan && rec.col < p_col + p_colSpan;
    if (rowOverlap && colOverlap) {
      return false;
    }
  }
  return true;
}

QPair<int, int> DashboardController::nextFreeCell(int p_rowSpan, int p_colSpan) const {
  const int colSpan = qBound(1, p_colSpan, m_columns);
  for (int row = 0;; ++row) {
    for (int col = 0; col + colSpan <= m_columns; ++col) {
      if (regionFree(row, col, p_rowSpan, colSpan)) {
        return qMakePair(row, col);
      }
    }
  }
}
