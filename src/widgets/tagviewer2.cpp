#include "tagviewer2.h"

#include <QDebug>
#include <QEvent>
#include <QFont>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPainter>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <utility>

#include <core/global.h>
#include <core/nodeidentifier.h>
#include <core/servicelocator.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/tagcoreservice.h>
#include <core/services/tagservice.h>
#include <gui/services/themeservice.h>
#include <gui/utils/iconutils.h>

#include <vxcore/notebook_json_keys.h>

#include "listwidget.h"

using namespace vnotex;

namespace {
// Keep the raw name searchable and accessible. The marker is decoration only.
constexpr int c_sourceRole = Qt::UserRole + 10;

class TagDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem &p_option, const QModelIndex &p_index) const override {
    auto size = QStyledItemDelegate::sizeHint(p_option, p_index);
    size.rwidth() += markerWidth(p_option, p_index.data(c_sourceRole).toString());
    return size;
  }

  void paint(QPainter *p_painter, const QStyleOptionViewItem &p_option,
             const QModelIndex &p_index) const override {
    const auto marker = p_index.data(c_sourceRole).toString();
    if (marker.isEmpty()) {
      QStyledItemDelegate::paint(p_painter, p_option, p_index);
      return;
    }
    auto option = p_option;
    const int width = markerWidth(option, marker);
    const auto &rect = p_option.rect;
    option.rect = QStyle::visualRect(option.direction, rect, rect.adjusted(0, 0, -width, 0));
    QStyledItemDelegate::paint(p_painter, option, p_index);
    const auto badge = QStyle::visualRect(
        option.direction, rect, QRect(rect.right() - width + 1, rect.top(), width, rect.height()));
    p_painter->save();
    p_painter->setFont(markerFont(option));
    p_painter->setPen(option.palette.color(QPalette::Text));
    p_painter->drawText(badge, Qt::AlignCenter, marker);
    p_painter->restore();
  }

private:
  static QFont markerFont(const QStyleOptionViewItem &p_option) {
    auto font = p_option.font;
    font.setPixelSize(qMax(1, p_option.fontMetrics.height() * 2 / 3));
    font.setWeight(QFont::DemiBold);
    return font;
  }

  static int markerWidth(const QStyleOptionViewItem &p_option, const QString &p_marker) {
    return p_marker.isEmpty() ? 0
                              : QFontMetrics(markerFont(p_option)).horizontalAdvance(p_marker) + 8;
  }
};
} // namespace

TagViewer2::TagViewer2(ServiceLocator &p_services, QWidget *p_parent)
    : QFrame(p_parent), m_services(p_services) {
  initIcons();
  setupUI();
  m_loadTimer.setSingleShot(true);
  connect(&m_loadTimer, &QTimer::timeout, this, &TagViewer2::loadTagSources);

  auto *themeService = m_services.get<ThemeService>();
  if (themeService) {
    connect(themeService, &ThemeService::themeChanged, this, &TagViewer2::refreshIcons);
  }
}

void TagViewer2::initIcons() {
  auto *themeService = m_services.get<ThemeService>();
  if (themeService) {
    m_tagIcon = IconUtils::fetchIcon(themeService->getIconFile(QStringLiteral("tag.svg")));
    m_selectedTagIcon =
        IconUtils::fetchIcon(themeService->getIconFile(QStringLiteral("tag_selected.svg")));
  }
}

void TagViewer2::setupUI() {
  auto *mainLayout = new QVBoxLayout(this);

  m_searchEdit = new QLineEdit(this);
  m_searchEdit->setPlaceholderText(tr("Search tags..."));
  m_searchEdit->setClearButtonEnabled(true);
  connect(m_searchEdit, &QLineEdit::textChanged, this, &TagViewer2::filterTags);
  connect(m_searchEdit, &QLineEdit::returnPressed, this, &TagViewer2::handleReturnPressed);
  mainLayout->addWidget(m_searchEdit);

  setFocusProxy(m_searchEdit);

  m_tagList = new ListWidget(this);
  m_tagList->setItemDelegate(new TagDelegate(m_tagList));
  m_tagList->setWrapping(true);
  m_tagList->setFlow(QListView::LeftToRight);
  m_tagList->setIconSize(QSize(18, 18));
  connect(m_tagList, &QListWidget::itemClicked, this, &TagViewer2::toggleItemTag);
  // itemActivated is deliberately NOT connected: on styles where
  // SH_ItemView_ActivateItemOnSingleClick is set, Qt emits it alongside
  // itemClicked, and a double-click emits it on top of two itemClicked. The
  // tri-state cycle is not self-inverse (Partial -> All -> None), so a
  // double-fire would take a mixed tag straight into removedTags() and untag it
  // from every file that had it. Return is handled explicitly below instead.
  m_tagList->installEventFilter(this);
  mainLayout->addWidget(m_tagList);
}

void TagViewer2::setNodeId(const NodeIdentifier &p_nodeId) { setNodeIds({p_nodeId}); }

void TagViewer2::setNodeIds(const QList<NodeIdentifier> &p_nodeIds) {
  m_nodeIds.clear();
  for (const auto &id : p_nodeIds) {
    if (id.isValid()) {
      m_nodeIds.append(id);
    }
  }

  m_tagStates.clear();
  m_originalStates.clear();
  m_tagCounts.clear();
  m_loadTimer.stop();
  m_sources.clear();
  m_suggestions.clear();
  m_assigned.clear();
  m_readableCount = 0;
  m_searchEdit->clear();
  updateTagList();
}

int TagViewer2::unreadableTargetCount() const { return m_nodeIds.size() - m_readableCount; }

QString TagViewer2::notebookId() const {
  return m_nodeIds.isEmpty() ? QString() : m_nodeIds.first().notebookId;
}

void TagViewer2::updateTagList() {
  m_tagList->clear();
  m_tagList->setEnabled(true);
  m_searchEdit->setPlaceholderText(tr("Search tags..."));

  if (m_nodeIds.isEmpty()) {
    return;
  }

  // Count, per tag, how many targets carry it.
  //
  // NotebookCoreService::getFileInfo returns an EMPTY object on failure, which is
  // indistinguishable from "this file has no tags" — so the error out-param is
  // mandatory here. Counting an unreadable file as untagged would show a tag that
  // every file actually carries as Partial, and two clicks on it (Partial -> All
  // -> None) would then untag it from every file that legitimately had it.
  // Unreadable targets are therefore excluded from BOTH the counts and the
  // denominator, and reported via unreadableTargetCount() so the dialog can warn.
  auto *notebookSvc = m_services.get<NotebookCoreService>();
  QJsonArray fileIds;
  if (notebookSvc) {
    for (const auto &id : m_nodeIds) {
      VxCoreError err = VXCORE_OK;
      auto fileInfo = notebookSvc->getFileInfo(id.notebookId, id.relativePath, &err);
      if (err != VXCORE_OK) {
        continue;
      }
      ++m_readableCount;
      fileIds.append(fileInfo.value(QLatin1String(vxcore::kJsonKeyId)));
      const auto tagsArray = fileInfo.value(QLatin1String(vxcore::kJsonKeyTags)).toArray();
      QSet<QString> seenForThisFile;
      for (const auto &tagVal : tagsArray) {
        const auto tagName = tagVal.toString();
        if (tagName.isEmpty() || seenForThisFile.contains(tagName)) {
          continue;
        }
        seenForThisFile.insert(tagName);
        if (!m_tagCounts.contains(tagName)) {
          m_assigned.append(tagName);
        }
        m_tagCounts[tagName] = m_tagCounts.value(tagName) + 1;
      }
    }
  }

  m_fileIdsJson = m_readableCount && isTagSupported()
                      ? QJsonDocument(fileIds).toJson(QJsonDocument::Compact)
                      : QByteArray();
  loadTagSources();
}

void TagViewer2::hideEvent(QHideEvent *p_event) {
  m_loadTimer.stop();
  QFrame::hideEvent(p_event);
}

void TagViewer2::loadTagSources() {
  auto *core = m_services.get<TagCoreService>();
  if (!core)
    return;
  bool pending = false;
  const auto sources = !m_fileIdsJson.isEmpty()
                           ? core->tagSources(notebookId(), m_fileIdsJson, pending)
                           : QVector<TagSourceCounts>();
  if (pending) {
    m_tagList->setEnabled(false);
    m_searchEdit->setPlaceholderText(tr("Loading tags..."));
    m_loadTimer.start(0);
    return;
  }
  m_tagList->setEnabled(true);
  m_searchEdit->setPlaceholderText(tr("Search tags..."));
  for (const auto &source : sources) {
    if (source.m_markdown > 0) {
      m_sources.insert(source.m_name, source);
      if (!m_tagCounts.contains(source.m_name))
        m_assigned.append(source.m_name);
    }
  }

  // Sort by effective membership, keeping the metadata order within each group.
  for (const auto wanted : {TagState::All, TagState::Partial}) {
    for (const auto &tagName : std::as_const(m_assigned)) {
      const auto manual = stateForCount(m_tagCounts.value(tagName));
      if (effectiveState(tagName, manual) != wanted)
        continue;
      m_originalStates.insert(tagName, manual);
      addTagItem(tagName, manual);
    }
  }
  // Legacy manual assignments can also lack a configured definition. Only an
  // explicit addition to more files should promote them.
  m_suggestions = QSet<QString>(m_assigned.cbegin(), m_assigned.cend());
  for (const auto &tag : core->listTags(notebookId())) {
    m_suggestions.remove(tag.m_name);
    if (!tag.m_name.isEmpty() && !m_tagStates.contains(tag.m_name)) {
      addTagItem(tag.m_name, TagState::None);
    }
  }
  for (const auto &source : sources) {
    if (!m_tagStates.contains(source.m_name)) {
      m_suggestions.insert(source.m_name);
      addTagItem(source.m_name, TagState::None);
    }
  }

  if (m_tagList->count()) {
    m_tagList->setCurrentRow(0);
    m_tagList->setWrapping(true);
    if (!m_searchEdit->text().isEmpty())
      filterTags(m_searchEdit->text());
  }
}

bool TagViewer2::isContentOnly(const QString &p_name) const {
  return m_sources.contains(p_name) && !m_tagCounts.contains(p_name);
}

TagViewer2::TagState TagViewer2::stateForCount(int p_count) const {
  if (p_count == 0)
    return TagState::None;
  return p_count >= m_readableCount ? TagState::All : TagState::Partial;
}

TagViewer2::TagState TagViewer2::effectiveState(const QString &p_name, TagState p_manual) const {
  if (p_manual == TagState::All)
    return TagState::All;
  const auto content = m_sources.value(p_name);
  const int manualOnly =
      p_manual == TagState::Partial ? m_tagCounts.value(p_name) - content.m_manualOverlap : 0;
  return stateForCount(content.m_markdown + manualOnly);
}

void TagViewer2::addTagItem(const QString &p_tagName, TagState p_state, bool p_prepend) {
  auto *item = new QListWidgetItem(p_tagName);
  if (!p_prepend) {
    m_tagList->addItem(item);
  } else {
    m_tagList->insertItem(0, item);
  }

  item->setData(Qt::UserRole, p_tagName);
  setItemTagState(item, p_state);
}

QString TagViewer2::itemTag(const QListWidgetItem *p_item) const {
  return p_item->data(Qt::UserRole).toString();
}

TagViewer2::TagState TagViewer2::itemTagState(const QListWidgetItem *p_item) const {
  return static_cast<TagState>(p_item->data(UserRole2).toInt());
}

QString TagViewer2::tooltipForState(const QString &p_tagName, TagState p_state) const {
  QStringList lines{p_tagName};
  const auto content = m_sources.value(p_tagName);
  const int manual = p_state == TagState::All       ? m_readableCount
                     : p_state == TagState::Partial ? m_tagCounts.value(p_tagName)
                                                    : 0;
  const bool single = m_readableCount == 1;
  if (manual)
    lines << (single ? tr("Manual tag")
                     : tr("Manual: %1 of %2 notes").arg(manual).arg(m_readableCount));
  if (content.m_inline)
    lines << (single ? tr("Inline tag")
                     : tr("Inline: %1 of %2 notes").arg(content.m_inline).arg(m_readableCount));
  if (content.m_yaml)
    lines << (single ? tr("YAML tag")
                     : tr("YAML: %1 of %2 notes").arg(content.m_yaml).arg(m_readableCount));
  if (content.m_markdown) {
    lines << (isContentOnly(p_tagName) ? tr("Edit this tag in the note")
                                       : tr("Toggle only the manual assignment"));
  } else if (m_suggestions.contains(p_tagName) && !m_tagCounts.contains(p_tagName)) {
    lines << tr("Found in other notes — apply as a manual tag");
  }
  return lines.join(QLatin1Char('\n'));
}

void TagViewer2::setItemTagState(QListWidgetItem *p_item, TagState p_state) {
  const auto tag = itemTag(p_item);
  const auto displayed = effectiveState(tag, p_state);
  p_item->setIcon(displayed == TagState::All ? m_selectedTagIcon : m_tagIcon);
  p_item->setData(UserRole2, static_cast<int>(displayed));
  const auto source = m_sources.value(tag);
  QStringList markers;
  if (source.m_markdown && p_state != TagState::None)
    markers << tr("M", "Manual tag marker");
  if (source.m_inline)
    markers << QStringLiteral("#");
  if (source.m_yaml)
    markers << QStringLiteral("YAML");
  p_item->setData(c_sourceRole, markers.join(QLatin1Char(' ')));

  QFont f = p_item->font();
  f.setItalic(displayed == TagState::Partial || p_state == TagState::Partial);
  p_item->setFont(f);

  p_item->setToolTip(tooltipForState(tag, p_state));
  m_tagStates[tag] = p_state;
}

bool TagViewer2::eventFilter(QObject *p_obj, QEvent *p_event) {
  // Keyboard activation of the current tag. This replaces the itemActivated
  // connection (see setupUI) so exactly ONE toggle happens per gesture.
  if (p_obj == m_tagList && p_event->type() == QEvent::KeyPress) {
    auto *keyEvent = static_cast<QKeyEvent *>(p_event);
    if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
      if (auto *item = m_tagList->currentItem()) {
        toggleItemTag(item);
      }
      return true;
    }
  }
  return QFrame::eventFilter(p_obj, p_event);
}

void TagViewer2::toggleItemTag(
    QListWidgetItem *p_item) { // Partial -> All, All -> None, None -> All.
  const auto tag = itemTag(p_item);
  if (!m_readableCount || isContentOnly(tag))
    return;
  const TagState next = m_tagStates.value(tag) == TagState::All ? TagState::None : TagState::All;
  setItemTagState(p_item, next);
}

QSet<QString> TagViewer2::addedTags() const {
  QSet<QString> result;
  for (auto it = m_tagStates.constBegin(); it != m_tagStates.constEnd(); ++it) {
    if (it.value() == TagState::All &&
        m_originalStates.value(it.key(), TagState::None) != TagState::All) {
      result.insert(it.key());
    }
  }
  return result;
}

QSet<QString> TagViewer2::removedTags() const {
  QSet<QString> result;
  for (auto it = m_tagStates.constBegin(); it != m_tagStates.constEnd(); ++it) {
    if (it.value() == TagState::None &&
        m_originalStates.value(it.key(), TagState::None) != TagState::None) {
      result.insert(it.key());
    }
  }
  return result;
}

QListWidgetItem *TagViewer2::findItem(const QString &p_tagName) const {
  return ListWidget::findItem(m_tagList, p_tagName);
}

void TagViewer2::filterTags(const QString &p_text) {
  auto text = p_text.trimmed();
  if (text.startsWith(QLatin1Char('#')))
    text.remove(0, 1);

  if (text.isEmpty()) {
    ListWidget::forEachItem(m_tagList, [](QListWidgetItem *p_item) {
      p_item->setHidden(false);
      return true;
    });
    return;
  }

  QListWidgetItem *firstHit = nullptr;
  ListWidget::forEachItem(m_tagList, [this, &text, &firstHit](QListWidgetItem *p_item) {
    if (itemTag(p_item).contains(text, Qt::CaseInsensitive)) {
      p_item->setHidden(false);
      if (!firstHit) {
        firstHit = p_item;
      }
    } else {
      p_item->setHidden(true);
    }
    return true;
  });
  m_tagList->setCurrentItem(firstHit);
}

void TagViewer2::handleReturnPressed() {
  if (m_loadTimer.isActive() || !m_readableCount)
    return;
  auto tagName = m_searchEdit->text().trimmed();
  if (tagName.startsWith(QLatin1Char('#')) && !findItem(tagName))
    tagName.remove(0, 1);
  if (tagName.isEmpty()) {
    return;
  }

  // Determine the display name (leaf segment for paths, full name otherwise).
  const bool isPath = tagName.contains(QLatin1Char('/'));
  const auto leafName = isPath ? tagName.section(QLatin1Char('/'), -1) : tagName;

  if (leafName.isEmpty()) {
    m_searchEdit->clear();
    return;
  }

  // A discovered path is an exact identity, not the configured leaf of another path.
  auto *item = findItem(tagName);
  if (!item && isPath && !m_suggestions.contains(leafName))
    item = findItem(leafName);
  if (item) {
    if (!isContentOnly(itemTag(item)))
      setItemTagState(item, TagState::All);
  } else if (m_tagStates.contains(tagName)) {
    // An earlier path creation configured this parent without displaying a row.
    addTagItem(tagName, TagState::All, true);
  } else if (auto *tagSvc = m_services.get<TagService>()) {
    const bool created = isPath ? tagSvc->createTagPath(notebookId(), tagName)
                                : tagSvc->createTag(notebookId(), tagName);
    if (created) {
      if (isPath) {
        const auto parents = tagName.left(tagName.lastIndexOf(QLatin1Char('/')))
                                 .split(QLatin1Char('/'), Qt::SkipEmptyParts);
        for (const auto &parent : parents) {
          m_tagStates.tryEmplace(parent, TagState::None);
          m_suggestions.remove(parent);
        }
      }
      if (auto *leaf = findItem(leafName)) {
        // An explicit path can create a manual leaf already present in Markdown.
        // Reuse the row and allow undo without changing the original coverage.
        m_suggestions.remove(leafName);
        if (!m_tagCounts.contains(leafName))
          m_tagCounts.insert(leafName, 0);
        setItemTagState(leaf, TagState::All);
      } else {
        addTagItem(leafName, TagState::All, true);
      }
    }
  }

  m_searchEdit->clear();
}

bool TagViewer2::prepareAssignments() {
  if (m_suggestions.isEmpty())
    return true;
  auto names = addedTags();
  names.intersect(m_suggestions);
  if (names.isEmpty())
    return true;
  auto *tags = m_services.get<TagService>();
  if (!tags)
    return false;
  for (const auto &tag : tags->listTags(notebookId()))
    names.remove(tag.m_name);
  if (names.isEmpty())
    return true;
  QStringList ordered = names.values();
  ordered.sort();
  return tags->createTags(notebookId(), ordered);
}

bool TagViewer2::save() {
  if (m_nodeIds.isEmpty()) {
    return true;
  }

  // LEGACY single-node overwrite path (TagPopup2 only). It writes the whole tag
  // array of ONE file and collapses Partial to "not selected", so it must never
  // be reached from a batch selection — the dialog path uses addedTags() /
  // removedTags() and a per-id delta apply instead.
  if (m_nodeIds.size() != 1) {
    qWarning() << "TagViewer2::save() is the single-node legacy path; a multi-node "
                  "selection must use addedTags()/removedTags()";
    return false;
  }

  const auto &nodeId = m_nodeIds.first();

  QSet<QString> selected;
  for (auto it = m_tagStates.constBegin(); it != m_tagStates.constEnd(); ++it) {
    if (it.value() == TagState::All) {
      selected.insert(it.key());
    }
  }

  QSet<QString> original;
  for (auto it = m_originalStates.constBegin(); it != m_originalStates.constEnd(); ++it) {
    if (it.value() == TagState::All) {
      original.insert(it.key());
    }
  }

  if (selected == original) {
    return true;
  }

  if (!prepareAssignments())
    return false;

  // Build JSON array from selected tags.
  QJsonArray tagsArray;
  for (const auto &tag : selected) {
    tagsArray.append(tag);
  }
  auto tagsJson = QString::fromUtf8(QJsonDocument(tagsArray).toJson(QJsonDocument::Compact));

  auto *tagSvc = m_services.get<TagService>();
  if (!tagSvc) {
    return false;
  }

  return tagSvc->updateFileTags(nodeId.notebookId, nodeId.relativePath, tagsJson);
}

bool TagViewer2::isTagSupported() const {
  if (m_nodeIds.isEmpty()) {
    return false;
  }

  auto *notebookSvc = m_services.get<NotebookCoreService>();
  if (!notebookSvc) {
    return false;
  }

  auto config = notebookSvc->getNotebookConfig(notebookId());
  return config.value(QStringLiteral("type")).toString() == QStringLiteral("bundled");
}

void TagViewer2::refreshIcons() {
  initIcons();
  // Re-apply icons to existing tag list items.
  for (int i = 0; i < m_tagList->count(); ++i) {
    auto *item = m_tagList->item(i);
    item->setIcon(itemTagState(item) == TagState::All ? m_selectedTagIcon : m_tagIcon);
  }
}
