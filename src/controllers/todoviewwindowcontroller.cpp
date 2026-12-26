#include "todoviewwindowcontroller.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QScopeGuard>
#include <QTextCursor>
#include <QTextDocumentFragment>
#include <QUrl>
#include <QUuid>
#include <algorithm>
#include <iterator>
#include <utility>

#include <cmark.h>
#include <core/logging.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notelinkservice.h>
#include <core/services/noteoperationservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <cstdlib>
#include <utils/markdownlinkrewriter.h>
#include <utils/pathutils.h>
#include <vtextedit/markdowntext.h>
#include <vtextedit/markdownutils.h>

using namespace vnotex;

namespace {
QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QString runtimeKey(const QString &p_id) { return QStringLiteral("id:") + p_id; }

// Stable names, independent of sidebar order, translations and enum values.
const struct {
  TodoViewKind m_kind;
  QString m_name;
} c_persistentViews[] = {{TodoViewKind::List, QStringLiteral("list")},
                         {TodoViewKind::MyDay, QStringLiteral("myDay")},
                         {TodoViewKind::Important, QStringLiteral("important")},
                         {TodoViewKind::Planned, QStringLiteral("planned")},
                         {TodoViewKind::All, QStringLiteral("all")},
                         {TodoViewKind::Tasks, QStringLiteral("tasks")},
                         {TodoViewKind::Report, QStringLiteral("report")}};

using TitleContext = vte::MarkdownText::Context;

bool appendTitleLine(QString &p_out, const QString &p_title, TitleContext p_context) {
  const auto encoded = vte::MarkdownText::toMarkdown(p_title, p_context);
  if (encoded.isNull()) {
    return false;
  }
  p_out += encoded;
  p_out += QLatin1Char('\n');
  return true;
}

QString groupBlock(const QString &p_title, const QString &p_id, bool p_default = false) {
  QJsonObject properties{{QStringLiteral("id"), p_id}};
  if (p_default) {
    properties.insert(QStringLiteral("default"), true);
  }
  QString block = QStringLiteral("# ");
  if (!appendTitleLine(block, p_title, TitleContext::AtxHeading)) {
    return {};
  }
  block += TodoDocument::encodeMetadata(QStringLiteral("todo-group"), properties);
  block += QLatin1Char('\n');
  return block;
}

QString listBlock(const QString &p_title, const QString &p_id, bool p_default = false) {
  QJsonObject properties{{QStringLiteral("id"), p_id}};
  if (p_default) {
    properties.insert(QStringLiteral("default"), true);
  }
  QString block = QStringLiteral("## ");
  if (!appendTitleLine(block, p_title, TitleContext::AtxHeading)) {
    return {};
  }
  block += TodoDocument::encodeMetadata(QStringLiteral("todo-list"), properties);
  block += QLatin1Char('\n');
  return block;
}

bool singleLine(const QString &p_text) {
  return !p_text.contains(QLatin1Char('\n')) && !p_text.contains(QLatin1Char('\r')) &&
         !p_text.contains(QChar::ParagraphSeparator) && !p_text.contains(QChar::LineSeparator);
}

QString normalizedMarkdown(QString p_text) {
  p_text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
  p_text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  return p_text;
}

QStringList editedTags(const QStringList &p_tags) {
  QStringList result;
  for (const auto &tag : p_tags) {
    const auto trimmed = tag.trimmed();
    if (!trimmed.isEmpty() && !result.contains(trimmed, Qt::CaseInsensitive)) {
      result.append(trimmed);
    }
  }
  return result;
}

void setOptional(QJsonObject &p_properties, const QString &p_name, const QJsonValue &p_value,
                 bool p_present) {
  if (p_present) {
    p_properties.insert(p_name, p_value);
  } else {
    p_properties.remove(p_name);
  }
}

QString diagnosticMessage(const TodoDocument &p_document) {
  if (p_document.m_diagnostics.isEmpty()) {
    return {};
  }
  const auto &diagnostic = p_document.m_diagnostics.first();
  return TodoViewWindowController::tr("Line %1: %2")
      .arg(diagnostic.m_line)
      .arg(diagnostic.m_message);
}

// Only new/relocated blocks acquire separators. Existing unrelated EOF spelling
// is not normalized by a checkbox, title or metadata replacement.
QString separatedBlock(const QString &p_source, int p_position, QString p_block,
                       bool p_blankBefore = true, bool p_blankAfter = true) {
  if (p_block.isEmpty()) {
    return {};
  }
  QString prefix;
  if (p_position > 0) {
    if (p_source.at(p_position - 1) != QLatin1Char('\n')) {
      prefix += QLatin1Char('\n');
    }
    if (p_blankBefore &&
        (p_position < 2 || p_source.mid(p_position - 2, 2) != QLatin1String("\n\n"))) {
      prefix += QLatin1Char('\n');
    }
  }
  if (!p_block.endsWith(QLatin1Char('\n'))) {
    p_block += QLatin1Char('\n');
  }
  if (p_blankAfter && !p_block.endsWith(QLatin1String("\n\n"))) {
    p_block += QLatin1Char('\n');
  }
  return prefix + p_block;
}

TodoSourceEdit insertBlock(const TodoDocument &p_document, int p_position, QString p_block) {
  if (p_block.isNull()) {
    return {};
  }
  return p_document.edit({p_position, p_position},
                         separatedBlock(p_document.m_source, p_position, std::move(p_block)));
}

// Preserve construction order for coincident insertions (header, identity,
// note, steps). An insertion at a replacement's start is its prefix.
bool mergeEdits(QVector<TodoSourceEdit> &p_edits) {
  std::stable_sort(p_edits.begin(), p_edits.end(), [](const auto &p_a, const auto &p_b) {
    return p_a.m_range.m_start < p_b.m_range.m_start;
  });
  QVector<TodoSourceEdit> merged;
  merged.reserve(p_edits.size());
  for (const auto &edit : p_edits) {
    if (!edit.m_range.isValid()) {
      return false;
    }
    if (edit.m_expected == edit.m_replacement) {
      continue;
    }
    if (!merged.isEmpty() && merged.last().m_range.m_start == edit.m_range.m_start) {
      auto &previous = merged.last();
      if (previous.m_range.length() && edit.m_range.length()) {
        return false;
      }
      if (!previous.m_range.length() && edit.m_range.length()) {
        previous.m_range = edit.m_range;
        previous.m_expected = edit.m_expected;
        previous.m_replacement += edit.m_replacement;
      } else if (previous.m_range.length()) {
        previous.m_replacement.prepend(edit.m_replacement);
      } else {
        previous.m_replacement += edit.m_replacement;
      }
    } else {
      merged.append(edit);
    }
  }
  p_edits = std::move(merged);
  return true;
}

int mappedPosition(const QVector<TodoSourceEdit> &p_edits, int p_position,
                   bool p_includeInsertion = true) {
  int delta = 0;
  for (const auto &edit : p_edits) {
    const auto &range = edit.m_range;
    if (range.m_start > p_position || (!p_includeInsertion && range.m_start == p_position)) {
      break;
    }
    if (range.m_end <= p_position) {
      delta += int(edit.m_replacement.size()) - range.length();
    } else if (range.m_start == p_position && !edit.m_replacement.isEmpty()) {
      return p_position + delta;
    } else {
      return -1;
    }
  }
  return p_position + delta;
}

QString taskBlock(const TodoTaskFields &p_fields, const QString &p_id) {
  QJsonObject properties{
      {QStringLiteral("id"), p_id},
      {QStringLiteral("createdAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
  setOptional(properties, QStringLiteral("completedAt"),
              QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs), p_fields.m_checked);
  setOptional(properties, QStringLiteral("important"), true, p_fields.m_important);
  setOptional(properties, QStringLiteral("due"), p_fields.m_due.toString(Qt::ISODate),
              p_fields.m_due.isValid());
  setOptional(properties, QStringLiteral("myDay"), p_fields.m_myDay.toString(Qt::ISODate),
              p_fields.m_myDay.isValid());
  const auto tags = editedTags(p_fields.m_tags);
  setOptional(properties, QStringLiteral("tags"), QJsonArray::fromStringList(tags),
              !tags.isEmpty());
  QString block = p_fields.m_checked ? QStringLiteral("- [x] ") : QStringLiteral("- [ ] ");
  if (!appendTitleLine(block, p_fields.m_title, TitleContext::TaskItem)) {
    return {};
  }
  block += QStringLiteral("  ") +
           TodoDocument::encodeMetadata(QStringLiteral("todo-item"), properties) +
           QLatin1Char('\n');
  if (!p_fields.m_note.isEmpty()) {
    block += QLatin1Char('\n') + TodoDocument::quoteMarkdown(p_fields.m_note, QStringLiteral("  "));
  }
  return block;
}

QString exportItemTitle(const TodoItem &p_item) {
  return p_item.m_fields.m_title.trimmed().isEmpty() ? TodoViewWindowController::tr("Untitled task")
                                                     : p_item.m_fields.m_title;
}
QString formatExportDate(const QDate &p_date) {
  return p_date.toString(QStringLiteral("yyyy/M/d"));
}

QString formatExportDateRange(const QDate &p_start, const QDate &p_end) {
  if (!p_start.isValid() || !p_end.isValid()) {
    return {};
  }
  if (p_start == p_end) {
    return formatExportDate(p_start);
  }
  return formatExportDate(p_start) + QStringLiteral(" - ") + formatExportDate(p_end);
}

QString appendExportDateRange(const QString &p_heading, const QString &p_range) {
  if (p_range.isEmpty()) {
    return p_heading;
  }
  return p_heading + QStringLiteral(" (") + p_range + QLatin1Char(')');
}

QString exportStepTitle(const TodoStep &p_step) {
  return p_step.m_title.trimmed().isEmpty() ? TodoViewWindowController::tr("Untitled step")
                                            : p_step.m_title;
}

QString plainExportText(const QString &p_markdown) {
  if (p_markdown.isEmpty()) {
    return {};
  }
  constexpr QTextDocument::MarkdownFeatures features{QTextDocument::MarkdownDialectGitHub,
                                                     QTextDocument::MarkdownNoHTML};
  auto text = QTextDocumentFragment::fromMarkdown(p_markdown, features).toPlainText();
  text.replace(QChar::LineSeparator, QLatin1Char('\n'));
  text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
  text.remove(QChar::ObjectReplacementCharacter);
  return normalizedMarkdown(std::move(text)).trimmed();
}

void appendExportItemPlainText(QString &p_out, const TodoItem &p_item) {
  const auto appendTitle = [&](bool p_checked, const QString &p_title) {
    p_out += p_checked ? QStringLiteral("✓ ") : QStringLiteral("○ ");
    p_out += p_title + QLatin1Char('\n');
  };
  appendTitle(p_item.m_fields.m_checked, exportItemTitle(p_item));
  auto note = plainExportText(p_item.m_fields.m_note);
  if (!note.isEmpty()) {
    p_out += QStringLiteral("  ") + note.replace(QLatin1Char('\n'), QStringLiteral("\n  ")) +
             QLatin1Char('\n');
  }
  for (const auto &step : p_item.m_steps) {
    p_out += QStringLiteral("  ");
    appendTitle(step.m_checked, exportStepTitle(step));
  }
}

bool appendExportItemMarkdown(QString &p_out, const TodoItem &p_item) {
  p_out += p_item.m_fields.m_checked ? QStringLiteral("- [x] ") : QStringLiteral("- [ ] ");
  if (!appendTitleLine(p_out, exportItemTitle(p_item), TitleContext::TaskItem)) {
    return false;
  }
  if (!p_item.m_fields.m_note.trimmed().isEmpty()) {
    p_out += TodoDocument::quoteMarkdown(p_item.m_fields.m_note, QStringLiteral("  "));
  }
  for (const auto &step : p_item.m_steps) {
    p_out += step.m_checked ? QStringLiteral("  - [x] ") : QStringLiteral("  - [ ] ");
    if (!appendTitleLine(p_out, exportStepTitle(step), TitleContext::TaskItem)) {
      return false;
    }
  }
  return true;
}

bool exportMatchesView(const TodoItem &p_item, const TodoList &p_list, TodoViewKind p_view,
                       const QString &p_listKey, const QDate &p_today,
                       const TodoList *p_defaultList) {
  switch (p_view) {
  case TodoViewKind::List:
    return p_list.m_key == p_listKey;
  case TodoViewKind::MyDay:
    return p_today.isValid() && p_item.m_fields.m_myDay == p_today;
  case TodoViewKind::Important:
    return p_item.m_fields.m_important;
  case TodoViewKind::Planned:
    return p_item.m_fields.m_due.isValid();
  case TodoViewKind::All:
    return true;
  case TodoViewKind::Tasks:
    return &p_list == p_defaultList;
  case TodoViewKind::Report:
    return false;
  }
  return false;
}

bool exportMatchesFilters(const TodoItem &p_item, bool p_ownerMatches,
                          const TodoProjection &p_projection) {
  const auto &fields = p_item.m_fields;
  if (p_projection.m_dueDate.isValid() && fields.m_due != p_projection.m_dueDate) {
    return false;
  }
  if (!p_projection.m_tag.isEmpty() &&
      !fields.m_tags.contains(p_projection.m_tag, Qt::CaseInsensitive)) {
    return false;
  }
  const auto &search = p_projection.m_search;
  if (search.isEmpty() || p_ownerMatches || fields.m_title.contains(search, Qt::CaseInsensitive) ||
      fields.m_note.contains(search, Qt::CaseInsensitive)) {
    return true;
  }
  for (const auto &tag : fields.m_tags) {
    if (tag.contains(search, Qt::CaseInsensitive)) {
      return true;
    }
  }
  for (const auto &step : p_item.m_steps) {
    if (step.m_title.contains(search, Qt::CaseInsensitive)) {
      return true;
    }
  }
  return false;
}

// Work on the extracted document, never rewrite the offsets used to remove the source tasks.
// The parser supplies the raw span, including a shared reference definition when applicable.
bool planArchiveAssets(ServiceLocator &p_services, const QString &p_archive,
                       NoteArchiveAssets &p_assets,
                       const std::function<QByteArray(const QString &)> &p_encode) {
  auto *notebooks = p_services.get<NotebookCoreService>();
  const auto base = p_assets.source.getResourceBasePath();
  p_assets.sourceFolder = NoteArchiveAssets::folder(*notebooks, p_assets.source.nodeId());
  if (base.isEmpty() || p_assets.sourceFolder.isEmpty())
    return false;
  MarkdownLinkRewriter edits(p_archive);
  const auto add = [&](const QString &p_url, int p_start, int p_end, bool p_html) {
    const QUrl url(p_url);
    if (!url.isLocalFile() && (!url.isRelative() || !url.authority().isEmpty()))
      return true;
    const auto path = url.isLocalFile() ? url.toLocalFile() : url.path(QUrl::FullyDecoded);
    if (path.isEmpty() || path.contains(QChar::Null))
      return true;
    const QFileInfo file(QDir(base), QDir::cleanPath(path));
    if (!PathUtils::areSamePaths(file.absolutePath(), p_assets.sourceFolder))
      return true;
    if (p_html && path.contains(QLatin1Char('&')))
      return false;
    auto name = file.fileName();
#ifdef Q_OS_WIN
    // URLs differing only in case may resolve to the same on-disk entry.
    const auto actual = QFileInfo(file.canonicalFilePath()).fileName();
    if (actual.compare(name, Qt::CaseInsensitive) == 0)
      name = actual;
#endif
    p_assets.names.insert(name);
    return edits.replacePath(p_start, p_end, url, name);
  };
  QString error;
  const auto links = NoteLinkService::parseMarkdownLinks(p_archive, &error);
  if (!error.isEmpty())
    return false;
  for (const auto &link : links) {
    if (!add(link.url, link.destinationStart, link.destinationEnd, false))
      return false;
  }
  // Sized images use HTML, whose src span excludes its quotes.
  using Link = vte::MarkdownLink;
  const auto images = vte::MarkdownUtils::fetchImageLinks(
      p_archive, base,
      Link::LocalRelativeInternal | Link::LocalRelativeExternal | Link::LocalAbsolute);
  for (const auto &image : images) {
    if (image.m_syntax == Link::Syntax::Html &&
        !add(image.m_urlInLink, image.m_urlStart, image.m_urlEnd, true))
      return false;
  }
  if (edits.isEmpty())
    return true;
  p_assets.render = [edits = std::move(edits), p_encode](const QString &p_folder) {
    return p_encode(edits.rewritten(p_folder));
  };
  return true;
}
} // namespace

struct TodoViewWindowController::Change {
  struct Relocation {
    TodoSourceRange m_range;
    int m_destination;
    QString m_payload;
    QVector<TodoSourceEdit> m_localEdits;
  };
  QVector<TodoSourceEdit> m_edits;
  QHash<QString, QString> m_keys;
  QVector<Relocation> m_relocations;
  QString m_selectKey;
};

TodoViewWindowController::TodoViewWindowController(ServiceLocator &p_services,
                                                   QTextDocument *p_document,
                                                   const Buffer2 &p_buffer, QObject *p_parent)
    : QObject(p_parent), m_services(p_services), m_document(p_document),
      m_buffers(p_services.get<BufferService>()), m_buffer(p_buffer),
      m_listModel(new TodoListModel(p_services, this)),
      m_taskModel(new TodoTaskModel(p_services, this)) {
  NoteOpenTrace perf("todo.controller_construct", true);
  m_projection.m_today = QDate::currentDate();
  if (m_document) {
    connect(m_document, &QTextDocument::contentsChanged, this, [this]() {
      if (!m_applying) {
        endCoalescing();
        if (m_sourceRefreshEnabled) {
          refreshFromSource();
        }
      }
    });
    connect(m_document, &QObject::destroyed, this, [this]() {
      endCoalescing();
      m_revision = -1;
      refreshModels();
    });
  }
  connect(m_listModel, &TodoListModel::groupMoveRequested, this,
          [this](const QString &p_key, const QString &p_beforeKey, int p_revision) {
            if (admitModelIntent(p_revision, m_listModel->getRevision())) {
              moveGroup(p_key, p_beforeKey);
            }
          });
  connect(m_listModel, &TodoListModel::listMoveRequested, this,
          [this](const QString &p_key, const QString &p_groupKey, const QString &p_beforeKey,
                 int p_revision) {
            if (admitModelIntent(p_revision, m_listModel->getRevision())) {
              moveList(p_key, p_groupKey, p_beforeKey);
            }
          });
  connect(m_taskModel, &TodoTaskModel::checkedChangeRequested, this,
          [this](const QString &p_key, bool p_checked, int p_revision) {
            if (admitModelIntent(p_revision, m_taskModel->getRevision())) {
              if (const auto *item = m_snapshot.findItem(p_key)) {
                auto fields = item->m_fields;
                fields.m_checked = p_checked;
                updateTask(p_key, fields);
              } else {
                reject(tr("The task no longer exists."));
              }
            }
          });
  connect(m_taskModel, &TodoTaskModel::importanceChangeRequested, this,
          [this](const QString &p_key, bool p_important, int p_revision) {
            if (admitModelIntent(p_revision, m_taskModel->getRevision())) {
              if (const auto *item = m_snapshot.findItem(p_key)) {
                auto fields = item->m_fields;
                fields.m_important = p_important;
                updateTask(p_key, fields);
              } else {
                reject(tr("The task no longer exists."));
              }
            }
          });
  connect(m_taskModel, &TodoTaskModel::myDayChangeRequested, this,
          [this](const QString &p_key, bool p_inMyDay, int p_revision) {
            if (admitModelIntent(p_revision, m_taskModel->getRevision())) {
              if (const auto *item = m_snapshot.findItem(p_key)) {
                const auto today = m_projection.m_today;
                const bool inMyDay = today.isValid() && item->m_fields.m_myDay == today;
                if (p_inMyDay == inMyDay || (p_inMyDay && !today.isValid())) {
                  return;
                }
                setTaskInMyDay(p_key, p_inMyDay);
              } else {
                reject(tr("The task no longer exists."));
              }
            }
          });
  connect(m_taskModel, &TodoTaskModel::moveRequested, this,
          [this](const QString &p_key, const QString &p_listKey, const QString &p_beforeKey,
                 int p_revision) {
            if (admitModelIntent(p_revision, m_taskModel->getRevision())) {
              moveTask(p_key, p_listKey, p_beforeKey);
            }
          });
  connect(m_taskModel, &TodoTaskModel::completedExpansionRequested, this,
          &TodoViewWindowController::setCompletedExpanded);
  connect(m_taskModel, &TodoTaskModel::reportSectionExpansionRequested, this,
          &TodoViewWindowController::setReportSectionExpanded);
  perf.checkpoint("controller_wiring_done");
  refreshFromSource();
}

void TodoViewWindowController::setBuffer(const Buffer2 &p_buffer) {
  endCoalescing();
  ++m_bufferGeneration;
  m_buffer = p_buffer;
  m_selectedItemKey.clear();
  m_unfilteredSelection.clear();
  m_projection = TodoProjection();
  m_projection.m_today = QDate::currentDate();
  m_initialized = false;
  m_revision = -1;
  // Replacement detaches old handles immediately; the window then loads source.
  m_snapshot = TodoDocument();
  refreshModels();
  emit documentChanged();
  emit selectionChanged();
}

void TodoViewWindowController::setEditable(bool p_editable) {
  if (m_editable != p_editable) {
    endCoalescing();
    m_editable = p_editable;
    refreshModels(-1, true);
  }
}

void TodoViewWindowController::setSourceRefreshEnabled(bool p_enabled) {
  if (m_sourceRefreshEnabled == p_enabled) {
    return;
  }
  endCoalescing();
  m_sourceRefreshEnabled = p_enabled;
  if (p_enabled) {
    refreshFromSource();
  }
}

void TodoViewWindowController::setMutationGuard(std::function<bool()> p_guard) {
  m_mutationGuard = std::move(p_guard);
}

void TodoViewWindowController::setArchiveContext(
    quintptr p_writerKey, std::function<QByteArray(const QString &)> p_encodeArchive) {
  m_archiveWriterKey = p_writerKey;
  m_encodeArchive = std::move(p_encodeArchive);
}

bool TodoViewWindowController::canArchiveCompletedTasks() const {
  return !m_archiving && m_editable && m_archiveWriterKey && m_encodeArchive &&
         m_buffer.isFileBacked() && !m_buffer.isEncrypted() && bufferIsWritable() &&
         m_snapshot.isValid() && m_snapshot.getCompletedTaskCount() > 0 &&
         m_services.get<NotebookCoreService>() && m_services.get<SyncWorkQueueManager>();
}

bool TodoViewWindowController::archiveCompletedTasks() {
  if (!canArchiveCompletedTasks() || !admit())
    return false;
  QString archive;
  Change change;
  if (!m_snapshot.buildCompletedTaskArchive(&archive, &change.m_edits))
    return reject(tr("There are no completed tasks to archive."));
  const auto source = m_snapshot.m_source;
  const auto generation = m_bufferGeneration;
  auto buffer = m_buffer;
  const QPointer<TodoViewWindowController> self(this);
  const auto current = [&]() {
    if (!self || generation != m_bufferGeneration || !m_document || m_buffer.id() != buffer.id() ||
        !m_editable || !snapshotIsCurrent() || !bufferIsWritable() ||
        m_snapshot.m_source != source ||
        !m_buffers->isActiveWriter(buffer.id(), m_archiveWriterKey))
      return false;
    QString text;
    return m_buffers->captureActiveWriterContent(buffer.id(), &text) && self &&
           normalizedMarkdown(text) == source &&
           m_buffers->isActiveWriter(buffer.id(), m_archiveWriterKey);
  };
  const bool admitted = current();
  if (!self)
    return false;
  if (!admitted)
    return reject(tr("The TODO document changed in another view. Try archiving again."));
  m_archiving = true;
  endCoalescing();
  const auto finish = qScopeGuard([self]() {
    if (self) {
      self->m_archiving = false;
      self->refreshModels(-1, true);
      if (self)
        emit self->archiveStateChanged();
    }
  });
  refreshModels(-1, true);
  if (!self)
    return false;
  emit archiveStateChanged();
  if (!self)
    return false;
  // A real save receipt drains any older autosave before the archive can exist.
  const bool saved = buffer.save();
  if (!self)
    return false;
  const bool savedCurrent = saved && !m_buffers->isSaveQueueBusy(buffer.id()) && current();
  if (!self)
    return false;
  if (!savedCurrent)
    return reject(tr("Unable to save the current TODO document. No tasks were archived."));
  const auto resolved = m_buffers->getBufferHandle(buffer.id());
  const auto node = resolved.nodeId();
  auto *notebooks = m_services.get<NotebookCoreService>();
  auto *queues = m_services.get<SyncWorkQueueManager>();
  auto maintenance = queues->tryAcquireMaintenance({node.notebookId});
  if (!node.notebookId.isEmpty() && !maintenance)
    return reject(tr("The notebook is busy syncing. Try archiving after sync finishes."));
  const QFileInfo file(resolved.resolvedPath());
  const auto folder = node.notebookId.isEmpty()
                          ? file.absolutePath()
                          : node.relativePath.left(qMax(0, node.relativePath.lastIndexOf('/')));
  const auto name = file.completeBaseName() + QStringLiteral(".archived.todo");
  NoteArchiveAssets assets;
  assets.source = resolved;
  if (!planArchiveAssets(m_services, archive, assets, [self, generation](const QString &p_body) {
        return self && self->m_bufferGeneration == generation ? self->m_encodeArchive(p_body)
                                                              : QByteArray();
      }))
    return reject(tr("Could not resolve the archived tasks' attachments and images."));
  const auto created =
      assets.names.isEmpty()
          ? notebooks->createFileWithContent(node.notebookId, folder, name,
                                             m_encodeArchive(archive))
          : notebooks->createFileWithContent(node.notebookId, folder, name, {}, false, &assets);
  if (!self)
    return false;
  if (!created.saved || created.recoveryRequired || !created.errorCode.isEmpty()) {
    return reject(tr("Tasks were left in the original document. Archive destination: %1\n%2")
                      .arg(created.relativePath, created.errorMessage));
  }
  const auto unchanged = assets.unchanged() && current() &&
                         !m_buffers->isSaveQueueBusy(buffer.id()) &&
                         m_buffers->getBufferHandle(buffer.id()).nodeId() == node;
  if (!self)
    return false;
  const bool changed = unchanged && commit(change);
  if (!self)
    return false;
  if (!changed)
    return reject(tr("The archive was written to %1, but the original document changed. "
                     "Its tasks were not removed.")
                      .arg(created.relativePath));
  const bool sourceSaved = buffer.save();
  if (!self)
    return false;
  if (!sourceSaved || generation != m_bufferGeneration || m_buffers->isSaveQueueBusy(buffer.id()) ||
      !m_buffers->isActiveWriter(buffer.id(), m_archiveWriterKey)) {
    return reject(tr("The archive was written to %1, but the original document could not be "
                     "saved. The move is incomplete; save the original document to finish.")
                      .arg(created.relativePath));
  }
  if (!assets.copies.isEmpty()) {
    emit archiveAssetsCommitted(assets.copies);
    if (!self)
      return false;
  }
  emit tasksArchived(created.relativePath);
  return true;
}

bool TodoViewWindowController::snapshotIsCurrent() const {
  return m_document && m_revision == m_document->revision();
}

bool TodoViewWindowController::bufferIsWritable() const {
  return m_buffers && m_buffer.isValid() && !m_buffer.isReadOnly() &&
         m_buffers->snapshotPublication(m_buffer.id()).live;
}

bool TodoViewWindowController::reject(const QString &p_message) {
  endCoalescing();
  emit operationRejected(p_message);
  return false;
}

bool TodoViewWindowController::admit() {
  if (m_applying || m_archiving || !m_editable || !bufferIsWritable()) {
    return reject(tr("The TODO document is unavailable or read-only."));
  }
  if (!snapshotIsCurrent()) {
    return reject(tr("The source changed. Refresh Tasks before trying again."));
  }
  if (!m_snapshot.isValid()) {
    return reject(diagnosticMessage(m_snapshot));
  }
  const int revision = m_revision;
  const int generation = m_bufferGeneration;
  if (m_mutationGuard && !m_mutationGuard()) {
    return reject(tr("The document changed or is no longer editable. Please try again."));
  }
  if (generation != m_bufferGeneration || revision != m_revision || !snapshotIsCurrent() ||
      !m_editable || !bufferIsWritable()) {
    return reject(tr("The document changed during this operation. Please try again."));
  }
  return true;
}

bool TodoViewWindowController::admitModelIntent(int p_revision, int p_publishedRevision) {
  endCoalescing();
  return p_revision == p_publishedRevision && snapshotIsCurrent()
             ? true
             : reject(tr("This row is out of date. Please try again."));
}

void TodoViewWindowController::refreshFromSource() {
  NoteOpenTrace perf("todo.refresh_source", true);
  if (!m_document || m_applying) {
    return;
  }
  const auto source = m_document->toPlainText();
  perf.checkpoint("plain_text_done");
  if (m_initialized && source == m_snapshot.m_source) {
    const bool changedRevision = m_revision != m_document->revision();
    m_revision = m_document->revision();
    if (changedRevision) {
      endCoalescing();
      // Formatting changes the QTextDocument revision, not source ownership.
      // Keep published row/drag intents; commits still check the live revision.
    }
    return;
  }
  endCoalescing();
  const auto previousSelection = m_selectedItemKey;
  const int row = m_taskModel->rowForKey(previousSelection);
  perf.checkpoint("parse_begin");
  auto document = TodoDocument::parse(source);
  perf.checkpoint("parse_done");
  QString selection = previousSelection;
  QString listKey = m_projection.m_listKey;
  // QTextDocument source edits provide no owner mapping. Persisted IDs survive;
  // synthetic offsets are snapshot-local and must not accidentally select another owner.
  if (selection.startsWith(QLatin1String("source:"))) {
    selection.clear();
  }
  if (m_unfilteredSelection.startsWith(QLatin1String("source:"))) {
    m_unfilteredSelection.clear();
  }
  if (listKey.startsWith(QLatin1String("source:"))) {
    listKey.clear();
  }
  if (m_projection.m_groupKey.startsWith(QLatin1String("source:"))) {
    m_projection.m_groupKey.clear();
  }
  for (auto it = m_projection.m_collapsedGroups.begin();
       it != m_projection.m_collapsedGroups.end();) {
    if (it->startsWith(QLatin1String("source:"))) {
      it = m_projection.m_collapsedGroups.erase(it);
    } else {
      ++it;
    }
  }
  m_revision = m_document->revision();
  if (!m_initialized) {
    m_projection.m_view = document.m_lists.isEmpty() ? TodoViewKind::Tasks : TodoViewKind::List;
    listKey = document.m_lists.isEmpty() ? QString() : document.m_lists.first().m_key;
    m_initialized = true;
  }
  perf.checkpoint("selection_reconciliation_done");
  publishSnapshot(std::move(document), selection, listKey, row);
}

void TodoViewWindowController::publishSnapshot(TodoDocument p_document, const QString &p_selection,
                                               const QString &p_listKey, int p_nearestRow) {
  NoteOpenTrace perf("todo.publish_snapshot", true);
  const auto oldSelection = m_selectedItemKey;
  m_snapshot = std::move(p_document);
  m_selectedItemKey = p_selection;
  m_projection.m_listKey = p_listKey;
  if (m_projection.m_view == TodoViewKind::List && !m_snapshot.findList(p_listKey)) {
    if (m_snapshot.m_lists.isEmpty()) {
      m_projection.m_view = TodoViewKind::Tasks;
      m_projection.m_listKey.clear();
    } else {
      m_projection.m_listKey = m_snapshot.m_lists.first().m_key;
    }
  }
  const auto *defaultList = m_snapshot.defaultTaskList();
  if (m_projection.m_view == TodoViewKind::List && defaultList &&
      m_projection.m_listKey == defaultList->m_key) {
    m_projection.m_view = TodoViewKind::Tasks;
    m_projection.m_listKey.clear();
  }
  if (!m_snapshot.findGroup(m_projection.m_groupKey)) {
    const auto *list = m_snapshot.findList(m_projection.m_listKey);
    const auto *group = list ? m_snapshot.groupForList(*list) : m_snapshot.defaultGroup();
    if (!group && !m_snapshot.m_groups.isEmpty()) {
      group = &m_snapshot.m_groups.first();
    }
    m_projection.m_groupKey = group ? group->m_key : QString();
  }
  for (auto it = m_projection.m_collapsedGroups.begin();
       it != m_projection.m_collapsedGroups.end();) {
    if (!m_snapshot.findGroup(*it)) {
      it = m_projection.m_collapsedGroups.erase(it);
    } else {
      ++it;
    }
  }
  perf.checkpoint("snapshot_selection_done");
  refreshModels(p_nearestRow, true);
  perf.checkpoint("refresh_models_done");
  emit documentChanged();
  perf.checkpoint("document_changed_delivery_done");
  if (oldSelection != m_selectedItemKey) {
    emit selectionChanged();
  }
}

void TodoViewWindowController::refreshModels(int p_nearestRow, bool p_preserveHiddenSelection) {
  NoteOpenTrace perf("todo.refresh_models", true);
  const bool editable = !m_archiving && m_editable && snapshotIsCurrent() && bufferIsWritable();
  perf.checkpoint("model_editability_done");
  m_listModel->setSnapshot(m_snapshot, m_projection, editable, m_revision);
  perf.checkpoint("list_model_done");
  m_taskModel->setSnapshot(m_snapshot, m_projection, editable, m_revision);
  perf.checkpoint("task_model_done");
  if (p_preserveHiddenSelection && m_snapshot.findItem(m_selectedItemKey)) {
    emit projectionChanged();
    return;
  }
  if (m_taskModel->rowForKey(m_selectedItemKey) < 0) {
    m_selectedItemKey.clear();
    const int count = m_taskModel->rowCount();
    if (count) {
      const int nearest = qBound(0, p_nearestRow < 0 ? 0 : p_nearestRow, count - 1);
      for (int distance = 0; distance < count && m_selectedItemKey.isEmpty(); ++distance) {
        for (int row : {nearest + distance, nearest - distance}) {
          if (const auto *item = m_taskModel->itemAt(row)) {
            m_selectedItemKey = item->m_key;
            break;
          }
        }
      }
    }
  }
  perf.checkpoint("model_selection_done");
  emit projectionChanged();
}

void TodoViewWindowController::setSelectedItemKey(const QString &p_key) {
  if (p_key == m_selectedItemKey || (!p_key.isEmpty() && !m_snapshot.findItem(p_key))) {
    return;
  }
  endCoalescing();
  m_selectedItemKey = p_key;
  emit selectionChanged();
}

bool TodoViewWindowController::revealTask(const QString &p_anchor) {
  if (!m_snapshot.isValid() || p_anchor.isEmpty()) {
    return false;
  }
  const TodoList *list = nullptr;
  const TodoItem *item = m_snapshot.findItemByAnchor(p_anchor, &list);
  if (!item || !list) {
    return false;
  }
  const QString listKey = list->m_key;
  const QString itemKey = item->m_key;
  const bool completed = item->m_fields.m_checked;
  setView(TodoViewKind::List, listKey);
  setSearch(QString());
  setTagFilter(QString());
  if (completed) {
    setCompletedExpanded(true);
  }
  setSelectedItemKey(itemKey);
  return true;
}

QJsonObject TodoViewWindowController::captureViewPosition() const {
  if (!snapshotIsCurrent() || !m_snapshot.isValid()) {
    return {};
  }
  QJsonObject position;
  for (const auto &view : c_persistentViews) {
    if (view.m_kind == m_projection.m_view) {
      position.insert(QStringLiteral("view"), view.m_name);
      break;
    }
  }
  // Search results span all lists. Remember the underlying view, not a hit in another list.
  const bool filtered = !m_projection.m_search.isEmpty() || !m_projection.m_tag.isEmpty();
  const auto &key = filtered ? m_unfilteredSelection : m_selectedItemKey;
  const auto *item = filtered ? nullptr : m_taskModel->itemAt(m_taskModel->rowForKey(key));
  if (!item && !key.isEmpty()) {
    // The details pane can retain a selection under a collapsed Completed header.
    item = m_snapshot.findItem(key);
  }
  if (m_projection.m_view == TodoViewKind::List) {
    const auto *list = m_snapshot.findList(m_projection.m_listKey);
    if (!list) {
      return {};
    }
    if (item && item->m_listKey != list->m_key) {
      item = nullptr;
    }
    if (!list->m_id.isEmpty()) {
      position.insert(QStringLiteral("listId"), list->m_id);
    } else if (!item) {
      // An owner without metadata is addressable only through a validated task anchor.
      return {};
    }
  }
  if (item) {
    position.insert(QStringLiteral("taskAnchor"), TodoDocument::taskLinkAnchor(m_snapshot, *item));
  }
  return position;
}

bool TodoViewWindowController::restoreViewPosition(const QJsonObject &p_position) {
  if (!snapshotIsCurrent() || !m_snapshot.isValid() || !m_projection.m_search.isEmpty() ||
      !m_projection.m_tag.isEmpty() || m_projection.m_dueDate.isValid()) {
    return false;
  }
  const auto name = p_position.value(QStringLiteral("view")).toString();
  const auto view = std::find_if(std::begin(c_persistentViews), std::end(c_persistentViews),
                                 [&name](const auto &p_view) { return p_view.m_name == name; });
  if (view == std::end(c_persistentViews)) {
    return false;
  }

  const auto anchor = p_position.value(QStringLiteral("taskAnchor")).toString();
  const TodoList *owner = nullptr;
  // findItemByAnchor also accepts bare source keys for live navigation, never for persistence.
  const auto *item =
      anchor.startsWith(QLatin1String("id:")) ||
              (anchor.startsWith(QLatin1String("source:")) && anchor.count(QLatin1Char(':')) == 2)
          ? m_snapshot.findItemByAnchor(anchor, &owner)
          : nullptr;
  QString listKey;
  if (view->m_kind == TodoViewKind::List) {
    const auto id = p_position.value(QStringLiteral("listId")).toString();
    const auto *list = id.isEmpty() ? owner : m_snapshot.findList(runtimeKey(id));
    if (!list) {
      return false;
    }
    listKey = list->m_key;
  }
  // Model resets notify the editor synchronously; don't carry snapshot pointers across them.
  const QString itemKey = item ? item->m_key : QString();
  const bool revealCompleted =
      item && item->m_fields.m_checked &&
      exportMatchesView(*item, *owner, view->m_kind, listKey, m_projection.m_today,
                        m_snapshot.defaultTaskList());
  setView(view->m_kind, listKey);
  if (!itemKey.isEmpty()) {
    if (view->m_kind == TodoViewKind::Report) {
      const int section = m_taskModel->reportSectionForKey(itemKey);
      if (section >= 0) {
        setReportSectionExpanded(static_cast<TodoTaskModel::ReportSection>(section), true);
      }
    } else if (revealCompleted) {
      setCompletedExpanded(true);
    }
    // A smart view may no longer include this task (e.g. My Day after midnight).
    if (m_taskModel->rowForKey(itemKey) >= 0) {
      setSelectedItemKey(itemKey);
    }
  }
  return true;
}

QJsonObject TodoViewWindowController::captureNavigationSnapshot() const {
  if (!m_snapshot.isValid()) {
    return {};
  }
  QJsonObject snapshot;
  snapshot.insert(QStringLiteral("view"), static_cast<int>(m_projection.m_view));
  if (!m_projection.m_listKey.isEmpty()) {
    snapshot.insert(QStringLiteral("listKey"), m_projection.m_listKey);
  }
  if (!m_projection.m_groupKey.isEmpty()) {
    snapshot.insert(QStringLiteral("groupKey"), m_projection.m_groupKey);
  }
  if (!m_projection.m_search.isEmpty()) {
    snapshot.insert(QStringLiteral("search"), m_projection.m_search);
  }
  if (!m_projection.m_tag.isEmpty()) {
    snapshot.insert(QStringLiteral("tag"), m_projection.m_tag);
  }
  if (m_projection.m_dueDate.isValid()) {
    snapshot.insert(QStringLiteral("dueDate"), m_projection.m_dueDate.toString(Qt::ISODate));
  }
  snapshot.insert(QStringLiteral("snapshotRevision"), m_revision);
  if (!m_selectedItemKey.isEmpty()) {
    snapshot.insert(QStringLiteral("selectedItemKey"), m_selectedItemKey);
  }
  snapshot.insert(QStringLiteral("unfilteredSelection"), m_unfilteredSelection);
  return snapshot;
}

bool TodoViewWindowController::restoreNavigationSnapshot(const QJsonObject &p_snapshot) {
  if (!snapshotIsCurrent() || !m_snapshot.isValid() ||
      !p_snapshot.contains(QStringLiteral("view"))) {
    return false;
  }
  const bool sameRevision =
      (p_snapshot.value(QStringLiteral("snapshotRevision")).toInt(-1) == m_revision);
  auto isStaleSynthetic = [sameRevision](const QString &p_key) {
    return !sameRevision && p_key.startsWith(QLatin1String("source:"));
  };

  const auto view = static_cast<TodoViewKind>(p_snapshot.value(QStringLiteral("view")).toInt(-1));
  const QString listKey = p_snapshot.value(QStringLiteral("listKey")).toString();
  if (isStaleSynthetic(listKey) || (view == TodoViewKind::List && !m_snapshot.findList(listKey))) {
    return false;
  }
  const QString groupKey = p_snapshot.value(QStringLiteral("groupKey")).toString();
  if (isStaleSynthetic(groupKey) || (!groupKey.isEmpty() && !m_snapshot.findGroup(groupKey))) {
    return false;
  }
  const QString targetKey = p_snapshot.value(QStringLiteral("selectedItemKey")).toString();
  if (isStaleSynthetic(targetKey)) {
    return false;
  }

  const QString search = p_snapshot.value(QStringLiteral("search")).toString();
  const QString tag = p_snapshot.value(QStringLiteral("tag")).toString();
  const bool targetFiltered = !search.isEmpty() || !tag.isEmpty();
  const QString dueStr = p_snapshot.value(QStringLiteral("dueDate")).toString();

  // Probe candidate projection on a scratch model before mutating live models or UI state.
  TodoProjection candidate = m_projection;
  candidate.m_view = view;
  candidate.m_listKey = (view == TodoViewKind::List) ? listKey : QString();
  candidate.m_groupKey = groupKey;
  candidate.m_search = search;
  candidate.m_tag = tag;
  candidate.m_dueDate = dueStr.isEmpty() ? QDate() : QDate::fromString(dueStr, Qt::ISODate);

  bool expandCompleted = false;
  int expandReportSection = -1;
  if (!targetKey.isEmpty()) {
    const auto *item = m_snapshot.findItem(targetKey);
    if (!item) {
      return false;
    }
    TodoTaskModel probeModel(m_services);
    probeModel.setSnapshot(m_snapshot, candidate, false, m_revision);
    if (probeModel.rowForKey(targetKey) < 0) {
      if (view == TodoViewKind::Report) {
        const int section = probeModel.reportSectionForKey(targetKey);
        if (section >= 0) {
          expandReportSection = section;
          probeModel.setReportSectionExpanded(static_cast<TodoTaskModel::ReportSection>(section),
                                              true);
        }
      } else if (item->m_fields.m_checked) {
        expandCompleted = true;
        probeModel.setCompletedExpanded(true);
      }
    }
    if (probeModel.rowForKey(targetKey) < 0) {
      return false;
    }
  }

  endCoalescing();
  const QString prevSelection = m_selectedItemKey;
  m_projection = candidate;
  if (targetFiltered) {
    if (p_snapshot.contains(QStringLiteral("unfilteredSelection"))) {
      const QString savedUnfiltered =
          p_snapshot.value(QStringLiteral("unfilteredSelection")).toString();
      m_unfilteredSelection = isStaleSynthetic(savedUnfiltered) ? QString() : savedUnfiltered;
    }
  } else {
    m_unfilteredSelection = targetKey;
  }

  refreshModels();
  if (expandReportSection >= 0) {
    setReportSectionExpanded(static_cast<TodoTaskModel::ReportSection>(expandReportSection), true);
  } else if (expandCompleted) {
    setCompletedExpanded(true);
  }
  if (!targetKey.isEmpty()) {
    m_selectedItemKey = targetKey;
  }
  if (prevSelection != m_selectedItemKey) {
    emit selectionChanged();
  }
  return true;
}

void TodoViewWindowController::setView(TodoViewKind p_view, const QString &p_listKey) {
  const auto *defaultList = m_snapshot.defaultTaskList();
  const auto *list = p_view == TodoViewKind::Tasks  ? defaultList
                     : p_view == TodoViewKind::List ? m_snapshot.findList(p_listKey)
                                                    : nullptr;
  if (p_view == TodoViewKind::List && !list) {
    return;
  }
  if (list && list == defaultList) {
    p_view = TodoViewKind::Tasks;
  }
  const QString listKey = p_view == TodoViewKind::List ? p_listKey : QString();
  const auto *group = list ? m_snapshot.groupForList(*list) : nullptr;
  const bool sameView = m_projection.m_view == p_view && m_projection.m_listKey == listKey;
  const bool groupChanged = group && m_projection.m_groupKey != group->m_key;
  const bool expandGroup = group && m_projection.m_collapsedGroups.contains(group->m_key);
  if (sameView && !groupChanged && !expandGroup) {
    return;
  }
  endCoalescing();
  m_projection.m_view = p_view;
  m_projection.m_listKey = listKey;
  if (group) {
    m_projection.m_groupKey = group->m_key;
    m_projection.m_collapsedGroups.remove(group->m_key);
  }
  if (sameView) {
    if (expandGroup) {
      m_listModel->setGroupExpanded(group->m_key, true);
    }
    emit projectionChanged();
    return;
  }
  const auto oldSelection = m_selectedItemKey;
  refreshModels();
  if (oldSelection != m_selectedItemKey) {
    emit selectionChanged();
  }
}

void TodoViewWindowController::setSelectedGroupKey(const QString &p_key) {
  if (p_key == m_projection.m_groupKey || (!p_key.isEmpty() && !m_snapshot.findGroup(p_key))) {
    return;
  }
  endCoalescing();
  m_projection.m_groupKey = p_key;
  emit projectionChanged();
}

void TodoViewWindowController::setGroupExpanded(const QString &p_key, bool p_expanded) {
  if (!m_snapshot.findGroup(p_key) ||
      m_projection.m_collapsedGroups.contains(p_key) != p_expanded) {
    return;
  }
  endCoalescing();
  if (p_expanded) {
    m_projection.m_collapsedGroups.remove(p_key);
  } else {
    m_projection.m_collapsedGroups.insert(p_key);
  }
  m_listModel->setGroupExpanded(p_key, p_expanded);
  emit projectionChanged();
}

void TodoViewWindowController::setSearch(const QString &p_search) {
  if (m_projection.m_search == p_search) {
    return;
  }
  endCoalescing();
  const bool wasFiltered = !m_projection.m_search.isEmpty() || !m_projection.m_tag.isEmpty();
  if (!wasFiltered) {
    m_unfilteredSelection = m_selectedItemKey;
  }
  m_projection.m_search = p_search;
  const auto oldSelection = m_selectedItemKey;
  if (m_projection.m_search.isEmpty() && m_projection.m_tag.isEmpty()) {
    m_selectedItemKey = m_unfilteredSelection;
  }
  refreshModels(-1, p_search.isEmpty() && m_projection.m_tag.isEmpty());
  if (oldSelection != m_selectedItemKey) {
    emit selectionChanged();
  }
}

void TodoViewWindowController::setTagFilter(const QString &p_tag) {
  if (m_projection.m_tag == p_tag) {
    return;
  }
  endCoalescing();
  const bool wasFiltered = !m_projection.m_search.isEmpty() || !m_projection.m_tag.isEmpty();
  if (!wasFiltered) {
    m_unfilteredSelection = m_selectedItemKey;
  }
  m_projection.m_tag = p_tag;
  const auto oldSelection = m_selectedItemKey;
  if (m_projection.m_search.isEmpty() && m_projection.m_tag.isEmpty()) {
    m_selectedItemKey = m_unfilteredSelection;
  }
  refreshModels(-1, p_tag.isEmpty() && m_projection.m_search.isEmpty());
  if (oldSelection != m_selectedItemKey) {
    emit selectionChanged();
  }
}

void TodoViewWindowController::setSortOrder(TodoSortOrder p_order) {
  if (m_projection.m_sort != p_order) {
    endCoalescing();
    m_projection.m_sort = p_order;
    refreshModels(-1, true);
  }
}

void TodoViewWindowController::setSortCompletedByCompletionDate(bool p_enabled) {
  if (m_projection.m_sortCompletedByCompletionDate != p_enabled) {
    endCoalescing();
    m_projection.m_sortCompletedByCompletionDate = p_enabled;
    refreshModels(-1, true);
  }
}

void TodoViewWindowController::setCompletedExpanded(bool p_expanded) {
  if (m_projection.m_completedExpanded != p_expanded) {
    endCoalescing();
    m_projection.m_completedExpanded = p_expanded;
    m_taskModel->setCompletedExpanded(p_expanded);
  }
}

void TodoViewWindowController::setReportSectionExpanded(TodoTaskModel::ReportSection p_section,
                                                        bool p_expanded) {
  bool *target = nullptr;
  switch (p_section) {
  case TodoTaskModel::ReportSection::Today:
    target = &m_projection.m_reportTodayExpanded;
    break;
  case TodoTaskModel::ReportSection::Yesterday:
    target = &m_projection.m_reportYesterdayExpanded;
    break;
  case TodoTaskModel::ReportSection::Last7Days:
    target = &m_projection.m_reportLast7DaysExpanded;
    break;
  }
  if (target && *target != p_expanded) {
    endCoalescing();
    *target = p_expanded;
    m_taskModel->setReportSectionExpanded(p_section, p_expanded);
  }
}

QString TodoViewWindowController::exportViewTitle(const QString &p_listKey) const {
  if (!p_listKey.isEmpty()) {
    if (const auto *list = m_snapshot.findList(p_listKey)) {
      return TodoListModel::displayTitle(*list, list == m_snapshot.defaultTaskList());
    }
    return tr("Untitled list");
  }
  const bool filtered = !m_projection.m_search.isEmpty() || !m_projection.m_tag.isEmpty() ||
                        m_projection.m_dueDate.isValid();
  if (filtered) {
    return tr("Search results");
  }
  switch (m_projection.m_view) {
  case TodoViewKind::List:
    if (const auto *list = m_snapshot.findList(m_projection.m_listKey)) {
      return TodoListModel::displayTitle(*list, list == m_snapshot.defaultTaskList());
    }
    return tr("Untitled list");
  case TodoViewKind::MyDay:
    return tr("My Day");
  case TodoViewKind::Important:
    return tr("Important");
  case TodoViewKind::Planned:
    return tr("Planned");
  case TodoViewKind::All:
    return tr("All Tasks");
  case TodoViewKind::Tasks:
    return tr("Tasks");
  case TodoViewKind::Report:
    return tr("Report");
  }
  return tr("Tasks");
}

QString TodoViewWindowController::exportCurrentViewAsPlainText(const QString &p_listKey) const {
  return exportCurrentView(p_listKey, Qt::PlainText);
}

QString TodoViewWindowController::exportCurrentViewAsMarkdown(const QString &p_listKey) const {
  return exportCurrentView(p_listKey, Qt::MarkdownText);
}

QString TodoViewWindowController::exportCurrentView(const QString &p_listKey,
                                                    Qt::TextFormat p_format) const {
  if (!m_snapshot.isValid()) {
    return {};
  }
  const TodoList *explicitList = !p_listKey.isEmpty() ? m_snapshot.findList(p_listKey) : nullptr;
  if (!p_listKey.isEmpty() && !explicitList) {
    return {};
  }
  const bool filtered =
      !explicitList && (!m_projection.m_search.isEmpty() || !m_projection.m_tag.isEmpty() ||
                        m_projection.m_dueDate.isValid());
  const bool report = !explicitList && !filtered && m_projection.m_view == TodoViewKind::Report;
  const QString title = exportViewTitle(p_listKey);
  const bool markdown = p_format == Qt::MarkdownText;
  QString output;
  const auto appendHeading = [&](const QString &p_title, bool p_section = false) {
    if (p_section) {
      output += QLatin1Char('\n');
    }
    if (markdown) {
      output += p_section ? QStringLiteral("## ") : QStringLiteral("# ");
      return appendTitleLine(output, p_title, TitleContext::AtxHeading);
    }
    output += p_title;
    output += QLatin1Char('\n');
    return true;
  };
  const auto appendItems = [&](const QVector<const TodoItem *> &p_items) {
    if (!p_items.isEmpty()) {
      output += QLatin1Char('\n');
    }
    for (const auto *item : p_items) {
      if (!markdown) {
        appendExportItemPlainText(output, *item);
      } else if (!appendExportItemMarkdown(output, *item)) {
        return false;
      }
    }
    return true;
  };
  if (report) {
    QVector<const TodoItem *> buckets[3];
    const auto today = m_projection.m_today;
    const QDate yesterday = today.isValid() ? today.addDays(-1) : QDate();
    const QDate last7DaysEnd = today.isValid() ? today.addDays(-2) : QDate();
    const QDate sevenDaysStart = today.isValid() ? today.addDays(-6) : QDate();
    const QString reportRange = formatExportDateRange(sevenDaysStart, today);
    if (!appendHeading(appendExportDateRange(title, reportRange))) {
      return {};
    }
    if (today.isValid()) {
      for (const auto &list : m_snapshot.m_lists) {
        for (const auto &item : list.m_items) {
          if (!item.m_fields.m_checked || !item.m_completedAt.isValid()) {
            continue;
          }
          const auto completedDate = item.m_completedAt.toLocalTime().date();
          if (!completedDate.isValid() || completedDate > today || completedDate < sevenDaysStart) {
            continue;
          }
          int section = static_cast<int>(TodoTaskModel::ReportSection::Last7Days);
          if (completedDate == today) {
            section = static_cast<int>(TodoTaskModel::ReportSection::Today);
          } else if (completedDate == yesterday) {
            section = static_cast<int>(TodoTaskModel::ReportSection::Yesterday);
          }
          buckets[section].append(&item);
        }
      }
    }
    const QString sectionTitles[3] = {
        appendExportDateRange(tr("Today"), formatExportDateRange(today, today)),
        appendExportDateRange(tr("Yesterday"), formatExportDateRange(yesterday, yesterday)),
        appendExportDateRange(tr("Last 7 Days"),
                              formatExportDateRange(sevenDaysStart, last7DaysEnd))};
    for (int section = 0; section < 3; ++section) {
      std::stable_sort(buckets[section].begin(), buckets[section].end(),
                       [](const TodoItem *p_left, const TodoItem *p_right) {
                         return p_left->m_completedAt > p_right->m_completedAt;
                       });
      if (!appendHeading(sectionTitles[section], true) || !appendItems(buckets[section])) {
        return {};
      }
    }
    return output;
  }
  if (!appendHeading(title)) {
    return {};
  }

  const TodoList *targetList = explicitList
                                   ? explicitList
                                   : (!filtered && m_projection.m_view == TodoViewKind::List
                                          ? m_snapshot.findList(m_projection.m_listKey)
                                          : nullptr);
  if (targetList) {
    const auto description =
        markdown ? targetList->m_description.trimmed() : plainExportText(targetList->m_description);
    if (!description.isEmpty()) {
      output += QLatin1Char('\n') + description + QLatin1Char('\n');
    }
  }

  QVector<const TodoItem *> active;
  QVector<const TodoItem *> completed;
  const auto *defaultList = m_snapshot.defaultTaskList();
  for (const auto &list : m_snapshot.m_lists) {
    if (explicitList && &list != explicitList) {
      continue;
    }
    const auto &group = m_snapshot.m_groups.at(list.m_groupIndex);
    const QString groupTitleText = group.m_isDefault                   ? QString()
                                   : group.m_title.trimmed().isEmpty() ? tr("Untitled group")
                                                                       : group.m_title;
    const bool ownerMatches =
        !explicitList && ((!group.m_isDefault && !m_projection.m_search.isEmpty() &&
                           groupTitleText.contains(m_projection.m_search, Qt::CaseInsensitive)) ||
                          m_projection.matchesListTitle(list, &list == defaultList));
    for (const auto &item : list.m_items) {
      if (!explicitList) {
        if ((!filtered &&
             !exportMatchesView(item, list, m_projection.m_view, m_projection.m_listKey,
                                m_projection.m_today, defaultList)) ||
            !exportMatchesFilters(item, ownerMatches, m_projection)) {
          continue;
        }
      }
      if (item.m_fields.m_checked) {
        completed.append(&item);
      } else {
        active.append(&item);
      }
    }
  }

  if (m_projection.m_sort != TodoSortOrder::Manual) {
    const auto less = [this](const TodoItem *p_left, const TodoItem *p_right) {
      const auto &left = p_left->m_fields;
      const auto &right = p_right->m_fields;
      switch (m_projection.m_sort) {
      case TodoSortOrder::Importance:
        return left.m_important && !right.m_important;
      case TodoSortOrder::DueDate:
        if (left.m_due.isValid() != right.m_due.isValid()) {
          return left.m_due.isValid();
        }
        return left.m_due.isValid() && left.m_due < right.m_due;
      case TodoSortOrder::Title:
        return QString::compare(left.m_title, right.m_title, Qt::CaseInsensitive) < 0;
      case TodoSortOrder::AddedToMyDay:
        if (left.m_myDay.isValid() != right.m_myDay.isValid()) {
          return left.m_myDay.isValid();
        }
        return left.m_myDay.isValid() && left.m_myDay > right.m_myDay;
      case TodoSortOrder::CreationDate:
        if (p_left->m_createdAt.isValid() != p_right->m_createdAt.isValid()) {
          return p_left->m_createdAt.isValid();
        }
        return p_left->m_createdAt.isValid() && p_left->m_createdAt > p_right->m_createdAt;
      case TodoSortOrder::Manual:
        return false;
      }
      return false;
    };
    std::stable_sort(active.begin(), active.end(), less);
    if (!m_projection.m_sortCompletedByCompletionDate) {
      std::stable_sort(completed.begin(), completed.end(), less);
    }
  }
  if (m_projection.m_sortCompletedByCompletionDate) {
    std::stable_sort(
        completed.begin(), completed.end(), [](const TodoItem *p_left, const TodoItem *p_right) {
          if (p_left->m_completedAt.isValid() != p_right->m_completedAt.isValid()) {
            return p_left->m_completedAt.isValid();
          }
          return p_left->m_completedAt.isValid() && p_left->m_completedAt > p_right->m_completedAt;
        });
  }

  if (!appendItems(active)) {
    return {};
  }
  if (!completed.isEmpty() && (!appendHeading(tr("Completed"), true) || !appendItems(completed))) {
    return {};
  }
  return output;
}

QString TodoViewWindowController::exportCurrentViewAsHtml(const QString &p_listKey,
                                                          bool p_standalone) const {
  const QString markdown = exportCurrentViewAsMarkdown(p_listKey);
  if (markdown.isEmpty()) {
    return {};
  }
  const QByteArray utf8 = markdown.toUtf8();
  char *rawHtml = cmark_markdown_to_html(utf8.constData(), static_cast<size_t>(utf8.size()),
                                         CMARK_OPT_DEFAULT | CMARK_OPT_TASKLISTS);
  QString fragment;
  if (rawHtml) {
    fragment = QString::fromUtf8(rawHtml);
    std::free(rawHtml);
  }
  if (!p_standalone) {
    return fragment;
  }
  const QString escapedTitle = exportViewTitle(p_listKey).toHtmlEscaped();
  return QStringLiteral("<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n<title>") +
         escapedTitle + QStringLiteral("</title>\n</head>\n<body>\n") + fragment +
         QStringLiteral("</body>\n</html>\n");
}
void TodoViewWindowController::setToday(const QDate &p_today) {
  if (m_projection.m_today != p_today) {
    m_projection.m_today = p_today;
    const auto oldSelection = m_selectedItemKey;
    refreshModels();
    if (oldSelection != m_selectedItemKey) {
      emit selectionChanged();
    }
  }
}

void TodoViewWindowController::setCoalescingKey(const QString &p_key) {
  if (p_key != m_coalescingKey) {
    endCoalescing();
    m_coalescingKey = p_key;
  }
}

void TodoViewWindowController::endCoalescing() {
  m_coalescingKey.clear();
  m_lastCoalescingKey.clear();
}

void TodoViewWindowController::ensureHeader(Change &p_change) const {
  if (!m_snapshot.m_metadataRange.isValid()) {
    const QString header =
        TodoDocument::encodeMetadata(QStringLiteral("todo"),
                                     QJsonObject{{QStringLiteral("version"), 1}}) +
        QStringLiteral("\n\n");
    p_change.m_edits.append(
        m_snapshot.edit({m_snapshot.m_metadataInsertion, m_snapshot.m_metadataInsertion}, header));
  }
}

void TodoViewWindowController::appendMetadata(Change &p_change, const QString &p_kind,
                                              const QJsonObject &p_properties,
                                              const TodoSourceRange &p_range, int p_insertion,
                                              const QString &p_indent) const {
  QString text = p_indent + TodoDocument::encodeMetadata(p_kind, p_properties);
  if (p_range.isValid()) {
    if (m_snapshot.text(p_range).endsWith(QLatin1Char('\n'))) {
      text += QLatin1Char('\n');
    }
    p_change.m_edits.append(m_snapshot.edit(p_range, text));
  } else {
    if (p_insertion > 0 && m_snapshot.m_source.at(p_insertion - 1) != QLatin1Char('\n')) {
      text.prepend(QLatin1Char('\n'));
    }
    text += QLatin1Char('\n');
    p_change.m_edits.append(m_snapshot.edit({p_insertion, p_insertion}, text));
  }
}

QString TodoViewWindowController::ensureGroupIdentity(Change &p_change,
                                                      const TodoGroup &p_group) const {
  if (!p_group.m_id.isEmpty()) {
    return p_group.m_key;
  }
  if (p_change.m_keys.contains(p_group.m_key)) {
    return p_change.m_keys.value(p_group.m_key);
  }
  const auto id = newId();
  if (p_group.m_implicit) {
    const int position = p_group.m_range.m_start;
    p_change.m_edits.append(
        insertBlock(m_snapshot, position, groupBlock(p_group.m_title, id, true)));
  } else {
    auto properties = p_group.m_properties;
    properties.insert(QStringLiteral("id"), id);
    appendMetadata(p_change, QStringLiteral("todo-group"), properties, p_group.m_metadataRange,
                   p_group.m_metadataInsertion);
  }
  const auto key = runtimeKey(id);
  p_change.m_keys.insert(p_group.m_key, key);
  return key;
}

QString TodoViewWindowController::ensureDefaultGroup(Change &p_change, int *p_insertion) const {
  if (const auto *group = m_snapshot.defaultGroup()) {
    *p_insertion = group->m_listInsertion;
    return ensureGroupIdentity(p_change, *group);
  }
  *p_insertion = int(m_snapshot.m_source.size());
  const auto id = newId();
  const auto title = TodoGroup::defaultTitle();
  p_change.m_edits.append(insertBlock(m_snapshot, *p_insertion, groupBlock(title, id, true)));
  return runtimeKey(id);
}

void TodoViewWindowController::ensureListOwners(Change &p_change, const TodoList &p_list) const {
  ensureGroupIdentity(p_change, *m_snapshot.groupForList(p_list));
  ensureListIdentity(p_change, p_list);
}

QString TodoViewWindowController::ensureListIdentity(Change &p_change,
                                                     const TodoList &p_list) const {
  if (!p_list.m_id.isEmpty()) {
    return p_list.m_key;
  }
  if (p_change.m_keys.contains(p_list.m_key)) {
    return p_change.m_keys.value(p_list.m_key);
  }
  const auto id = newId();
  auto properties = p_list.m_properties;
  properties.insert(QStringLiteral("id"), id);
  appendMetadata(p_change, QStringLiteral("todo-list"), properties, p_list.m_metadataRange,
                 p_list.m_metadataInsertion);
  const auto key = runtimeKey(id);
  p_change.m_keys.insert(p_list.m_key, key);
  return key;
}

QString TodoViewWindowController::ensureItemIdentity(Change &p_change,
                                                     const TodoItem &p_item) const {
  if (!p_item.m_id.isEmpty()) {
    return p_item.m_key;
  }
  if (p_change.m_keys.contains(p_item.m_key)) {
    return p_change.m_keys.value(p_item.m_key);
  }
  const auto id = newId();
  auto properties = p_item.m_properties;
  properties.insert(QStringLiteral("id"), id);
  appendMetadata(p_change, QStringLiteral("todo-item"), properties, p_item.m_metadataRange,
                 p_item.m_metadataInsertion, p_item.m_continuationIndent);
  const auto key = runtimeKey(id);
  p_change.m_keys.insert(p_item.m_key, key);
  return key;
}

bool TodoViewWindowController::commit(Change &p_change, bool p_typing) {
  if (!mergeEdits(p_change.m_edits)) {
    return reject(tr("Conflicting source edits were rejected."));
  }
  if (p_change.m_edits.isEmpty()) {
    return true;
  }
  if (!snapshotIsCurrent() || !m_editable || !bufferIsWritable() ||
      m_document->toPlainText() != m_snapshot.m_source) {
    return reject(tr("The source snapshot is out of date."));
  }
  QString tentative;
  QString error;
  if (!TodoDocument::applyEdits(m_snapshot.m_source, p_change.m_edits, &tentative, &error)) {
    return reject(error);
  }
  auto parsed = TodoDocument::parse(tentative);
  if (!parsed.isValid()) {
    return reject(diagnosticMessage(parsed));
  }
  enum class OwnerKind { Group, List, Item };
  const auto remap = [&](const QString &p_key, OwnerKind p_kind) -> QString {
    if (p_change.m_keys.contains(p_key)) {
      return p_change.m_keys.value(p_key);
    }
    if (!p_key.startsWith(QLatin1String("source:"))) {
      return p_key;
    }
    const auto *oldGroup = p_kind == OwnerKind::Group ? m_snapshot.findGroup(p_key) : nullptr;
    const auto *oldList = p_kind == OwnerKind::List ? m_snapshot.findList(p_key) : nullptr;
    const auto *oldItem = p_kind == OwnerKind::Item ? m_snapshot.findItem(p_key) : nullptr;
    if (!oldGroup && !oldList && !oldItem) {
      return {};
    }
    const int original = oldGroup ? oldGroup->m_range.m_start
                                  : (oldList ? oldList->m_range.m_start : oldItem->m_range.m_start);
    int position = mappedPosition(p_change.m_edits, original);
    for (const auto &relocation : p_change.m_relocations) {
      if (original >= relocation.m_range.m_start && original < relocation.m_range.m_end) {
        const int local =
            mappedPosition(relocation.m_localEdits, original - relocation.m_range.m_start);
        position = -1;
        for (const auto &edit : p_change.m_edits) {
          if (edit.m_range.m_start == relocation.m_destination) {
            const int payload = edit.m_replacement.indexOf(relocation.m_payload);
            if (payload >= 0 && local >= 0) {
              position = mappedPosition(p_change.m_edits, relocation.m_destination, false) +
                         payload + local;
            }
            break;
          }
        }
        break;
      }
    }
    if (position < 0) {
      return {};
    }
    const auto key = QStringLiteral("source:") + QString::number(position);
    const bool found = p_kind == OwnerKind::Group  ? parsed.findGroup(key) != nullptr
                       : p_kind == OwnerKind::List ? parsed.findList(key) != nullptr
                                                   : parsed.findItem(key) != nullptr;
    return found ? key : QString();
  };
  const int nearest = m_taskModel->rowForKey(m_selectedItemKey);
  const auto selection = p_change.m_selectKey.isEmpty() ? remap(m_selectedItemKey, OwnerKind::Item)
                                                        : p_change.m_selectKey;
  const auto listKey = remap(m_projection.m_listKey, OwnerKind::List);
  m_unfilteredSelection = remap(m_unfilteredSelection, OwnerKind::Item);
  m_projection.m_groupKey = remap(m_projection.m_groupKey, OwnerKind::Group);
  QSet<QString> collapsed;
  for (const auto &key : std::as_const(m_projection.m_collapsedGroups)) {
    const auto mapped = remap(key, OwnerKind::Group);
    if (parsed.findGroup(mapped)) {
      collapsed.insert(mapped);
    }
  }
  m_projection.m_collapsedGroups = std::move(collapsed);
  if (!p_typing) {
    endCoalescing();
  }
  const bool join =
      p_typing && !m_coalescingKey.isEmpty() && m_lastCoalescingKey == m_coalescingKey;
  m_applying = true;
  QTextCursor cursor(m_document);
  if (join) {
    cursor.joinPreviousEditBlock();
  } else {
    cursor.beginEditBlock();
  }
  for (auto it = p_change.m_edits.crbegin(); it != p_change.m_edits.crend(); ++it) {
    cursor.setPosition(it->m_range.m_start);
    cursor.setPosition(it->m_range.m_end, QTextCursor::KeepAnchor);
    cursor.insertText(it->m_replacement);
  }
  cursor.endEditBlock();
  m_applying = false;
  m_revision = m_document->revision();
  m_lastCoalescingKey = p_typing ? m_coalescingKey : QString();
  publishSnapshot(std::move(parsed), selection, listKey, nearest);
  return true;
}

bool TodoViewWindowController::addGroup(const QString &p_title, QString *p_createdGroupKey) {
  if (p_createdGroupKey) {
    p_createdGroupKey->clear();
  }
  if (!admit()) {
    return false;
  }
  if (p_title.trimmed().isEmpty() || !singleLine(p_title)) {
    return reject(tr("A new group needs a nonempty, single-line title."));
  }
  Change change;
  ensureHeader(change);
  const auto id = newId();
  const int position = int(m_snapshot.m_source.size());
  change.m_edits.append(insertBlock(m_snapshot, position, groupBlock(p_title, id)));
  const bool added = commit(change);
  if (added && p_createdGroupKey) {
    *p_createdGroupKey = runtimeKey(id);
  }
  return added;
}

bool TodoViewWindowController::renameGroup(const QString &p_groupKey, const QString &p_title) {
  if (!admit()) {
    return false;
  }
  const auto *group = m_snapshot.findGroup(p_groupKey);
  if (!group || !singleLine(p_title)) {
    return reject(tr("The group is missing or its title contains a line break."));
  }
  if (group->m_title == p_title) {
    return true;
  }
  Change change;
  ensureHeader(change);
  if (group->m_implicit) {
    const auto id = newId();
    const int position = group->m_range.m_start;
    change.m_edits.append(insertBlock(m_snapshot, position, groupBlock(p_title, id, true)));
    change.m_keys.insert(group->m_key, runtimeKey(id));
  } else {
    change.m_edits.append(m_snapshot.titleEdit(*group, p_title));
    ensureGroupIdentity(change, *group);
  }
  return commit(change, true);
}

bool TodoViewWindowController::ungroupLists(const QString &p_groupKey) {
  if (!admit()) {
    return false;
  }
  const auto *group = m_snapshot.findGroup(p_groupKey);
  if (!group || group->m_isDefault) {
    return reject(tr("Choose an existing custom group to ungroup."));
  }
  Change change;
  ensureHeader(change);
  change.m_keys.insert(group->m_key, QString());
  const auto *fallback = m_snapshot.defaultGroup();
  if (!fallback) {
    if (!group->m_listCount && group->m_commentRanges.isEmpty()) {
      change.m_edits.append(m_snapshot.edit(group->m_range, {}));
    } else {
      // Replace the entire heading (including a Setext underline), not the
      // children: their synthetic identities remain offset-remappable.
      const auto block = groupBlock(TodoGroup::defaultTitle(), newId(), true);
      if (block.isNull()) {
        return reject(tr("A new group needs a nonempty, single-line title."));
      }
      change.m_edits.append(m_snapshot.edit(group->m_headingRange, block));
      if (group->m_metadataRange.isValid()) {
        change.m_edits.append(m_snapshot.edit(group->m_metadataRange, {}));
      }
    }
    return commit(change);
  }

  ensureGroupIdentity(change, *fallback);
  const int bodyStart = group->m_listCount
                            ? m_snapshot.m_lists.at(group->m_firstList).m_range.m_start
                            : group->m_range.m_end;
  if (!group->m_commentRanges.isEmpty()) {
    // Group comments belong before Default's first list, never after its last
    // task. Discard only the dissolved group's metadata from this preamble.
    const TodoSourceRange preambleRange{group->m_headingRange.m_end, bodyStart};
    QString preamble = m_snapshot.text(preambleRange);
    if (group->m_metadataRange.isValid()) {
      preamble.remove(group->m_metadataRange.m_start - preambleRange.m_start,
                      group->m_metadataRange.length());
    }
    const int position = fallback->m_implicit ? fallback->m_range.m_start
                                              : (fallback->m_metadataRange.isValid()
                                                     ? fallback->m_metadataRange.m_end
                                                     : fallback->m_headingRange.m_end);
    change.m_edits.append(
        m_snapshot.edit({position, position},
                        separatedBlock(m_snapshot.m_source, position, preamble, false, false)));
  }
  if (group->m_listCount) {
    const TodoSourceRange bodyRange{bodyStart, group->m_range.m_end};
    const auto body = m_snapshot.text(bodyRange);
    const int destination = fallback->m_listInsertion;
    change.m_relocations.append({bodyRange, destination, body, {}});
    change.m_edits.append(m_snapshot.edit({destination, destination},
                                          separatedBlock(m_snapshot.m_source, destination, body)));
  }
  // One whole-span deletion also supports an adjacent Default insertion at
  // this start: mergeEdits folds both into a single replacement.
  change.m_edits.append(m_snapshot.edit(group->m_range, {}));
  return commit(change);
}

bool TodoViewWindowController::moveGroup(const QString &p_groupKey,
                                         const QString &p_beforeGroupKey) {
  if (!admit()) {
    return false;
  }
  const auto *group = m_snapshot.findGroup(p_groupKey);
  const auto *before =
      p_beforeGroupKey.isEmpty() ? nullptr : m_snapshot.findGroup(p_beforeGroupKey);
  if (!group || (!p_beforeGroupKey.isEmpty() && !before)) {
    return reject(tr("The source or destination group no longer exists."));
  }
  const int destination = before ? before->m_range.m_start : int(m_snapshot.m_source.size());
  if (before == group || destination == group->m_range.m_end) {
    return true;
  }
  Change change;
  Change owned;
  ensureHeader(change);
  ensureGroupIdentity(owned, *group);
  change.m_keys = owned.m_keys;
  for (auto &edit : owned.m_edits) {
    edit.m_range.m_start -= group->m_range.m_start;
    edit.m_range.m_end -= group->m_range.m_start;
  }
  mergeEdits(owned.m_edits);
  QString block;
  QString error;
  if (!TodoDocument::applyEdits(m_snapshot.text(group->m_range), owned.m_edits, &block, &error)) {
    return reject(error);
  }
  change.m_relocations.append({group->m_range, destination, block, owned.m_edits});
  change.m_edits.append(m_snapshot.edit(group->m_range, {}));
  change.m_edits.append(m_snapshot.edit({destination, destination},
                                        separatedBlock(m_snapshot.m_source, destination, block)));
  return commit(change);
}

bool TodoViewWindowController::addList(const QString &p_title, const QString &p_groupKey,
                                       QString *p_createdListKey) {
  if (p_createdListKey) {
    p_createdListKey->clear();
  }
  if (!admit()) {
    return false;
  }
  if (p_title.trimmed().isEmpty() || !singleLine(p_title)) {
    return reject(tr("A new list needs a nonempty, single-line title."));
  }
  const auto *group = p_groupKey.isEmpty() ? nullptr : m_snapshot.findGroup(p_groupKey);
  if (!p_groupKey.isEmpty() && !group) {
    return reject(tr("Choose an existing destination group."));
  }
  Change change;
  ensureHeader(change);
  int position;
  if (group) {
    ensureGroupIdentity(change, *group);
    position = group->m_listInsertion;
  } else {
    ensureDefaultGroup(change, &position);
  }
  const auto id = newId();
  change.m_edits.append(insertBlock(m_snapshot, position, listBlock(p_title, id)));
  const bool added = commit(change);
  if (added && p_createdListKey) {
    *p_createdListKey = runtimeKey(id);
  }
  return added;
}

bool TodoViewWindowController::renameList(const QString &p_listId, const QString &p_title) {
  if (!admit()) {
    return false;
  }
  const auto *list = m_snapshot.findList(p_listId);
  if (!list || !singleLine(p_title)) {
    return reject(tr("The list is missing or its title contains a line break."));
  }
  if (list->m_title == p_title) {
    return true;
  }
  Change change;
  ensureHeader(change);
  // Parent headings precede the title; metadata follows even at an empty-title EOF.
  ensureGroupIdentity(change, *m_snapshot.groupForList(*list));
  change.m_edits.append(m_snapshot.titleEdit(*list, p_title));
  ensureListIdentity(change, *list);
  return commit(change, true);
}

bool TodoViewWindowController::setListDescription(const QString &p_listId,
                                                  const QString &p_markdown) {
  if (!admit()) {
    return false;
  }
  const auto *list = m_snapshot.findList(p_listId);
  if (!list) {
    return reject(tr("The list no longer exists."));
  }
  const auto markdown = normalizedMarkdown(p_markdown);
  if (list->m_description == markdown) {
    return true;
  }
  Change change;
  ensureHeader(change);
  ensureListOwners(change, *list);
  QString quote = TodoDocument::quoteMarkdown(markdown);
  if (list->m_descriptionRange.isValid()) {
    if (!m_snapshot.text(list->m_descriptionRange).endsWith(QLatin1Char('\n')) &&
        quote.endsWith(QLatin1Char('\n'))) {
      quote.chop(1);
    }
    change.m_edits.append(m_snapshot.edit(list->m_descriptionRange, quote));
  } else {
    change.m_edits.append(
        m_snapshot.edit({list->m_descriptionInsertion, list->m_descriptionInsertion},
                        separatedBlock(m_snapshot.m_source, list->m_descriptionInsertion, quote)));
  }
  return commit(change, true);
}

bool TodoViewWindowController::setListIcon(const QString &p_listKey, const QString &p_icon) {
  if (!admit()) {
    return false;
  }
  const auto *list = m_snapshot.findList(p_listKey);
  if (!list || !singleLine(p_icon)) {
    return reject(tr("The list is missing or its icon contains a line break."));
  }
  if (list->m_properties.value(QStringLiteral("icon")).toString() == p_icon) {
    return true;
  }
  Change change;
  ensureHeader(change);
  ensureGroupIdentity(change, *m_snapshot.groupForList(*list));
  auto properties = list->m_properties;
  if (list->m_id.isEmpty()) {
    const auto id = newId();
    properties.insert(QStringLiteral("id"), id);
    change.m_keys.insert(list->m_key, runtimeKey(id));
  }
  setOptional(properties, QStringLiteral("icon"), p_icon, !p_icon.isEmpty());
  appendMetadata(change, QStringLiteral("todo-list"), properties, list->m_metadataRange,
                 list->m_metadataInsertion);
  return commit(change);
}

bool TodoViewWindowController::removeList(const QString &p_listId) {
  if (!admit()) {
    return false;
  }
  const auto *list = m_snapshot.findList(p_listId);
  if (!list) {
    return reject(tr("The list no longer exists."));
  }
  Change change;
  ensureHeader(change);
  ensureGroupIdentity(change, *m_snapshot.groupForList(*list));
  change.m_edits.append(m_snapshot.edit(list->m_range, {}));
  return commit(change);
}

bool TodoViewWindowController::duplicateList(const QString &p_listKey, QString *p_createdKey) {
  if (p_createdKey) {
    p_createdKey->clear();
  }
  if (!admit()) {
    return false;
  }
  const auto *list = m_snapshot.findList(p_listKey);
  if (!list) {
    return reject(tr("The list no longer exists."));
  }
  Change change;
  Change copied;
  ensureHeader(change);
  ensureGroupIdentity(change, *m_snapshot.groupForList(*list));
  const auto title = list->m_title.trimmed().isEmpty() ? tr("Untitled list") : list->m_title;
  copied.m_edits.append(m_snapshot.titleEdit(*list, tr("%1 (copy)").arg(title)));
  const auto id = newId();
  auto properties = list->m_properties;
  properties.insert(QStringLiteral("id"), id);
  properties.remove(QStringLiteral("default"));
  appendMetadata(copied, QStringLiteral("todo-list"), properties, list->m_metadataRange,
                 list->m_metadataInsertion);
  const auto createdAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
  for (const auto &item : list->m_items) {
    auto itemProperties = item.m_properties;
    itemProperties.insert(QStringLiteral("id"), newId());
    itemProperties.insert(QStringLiteral("createdAt"), createdAt);
    appendMetadata(copied, QStringLiteral("todo-item"), itemProperties, item.m_metadataRange,
                   item.m_metadataInsertion, item.m_continuationIndent);
  }
  for (auto &edit : copied.m_edits) {
    edit.m_range.m_start -= list->m_range.m_start;
    edit.m_range.m_end -= list->m_range.m_start;
  }
  if (!mergeEdits(copied.m_edits)) {
    return reject(tr("Conflicting source edits were rejected."));
  }
  QString block;
  QString error;
  if (!TodoDocument::applyEdits(m_snapshot.text(list->m_range), copied.m_edits, &block, &error)) {
    return reject(error);
  }
  const int position = list->m_range.m_end;
  change.m_edits.append(
      m_snapshot.edit({position, position}, separatedBlock(m_snapshot.m_source, position, block)));
  const bool duplicated = commit(change);
  if (duplicated && p_createdKey) {
    *p_createdKey = runtimeKey(id);
  }
  return duplicated;
}

bool TodoViewWindowController::moveList(const QString &p_listId, const QString &p_groupKey,
                                        const QString &p_beforeListId) {
  if (!admit()) {
    return false;
  }
  const auto *list = m_snapshot.findList(p_listId);
  const auto *group =
      p_groupKey.isEmpty() ? m_snapshot.defaultGroup() : m_snapshot.findGroup(p_groupKey);
  const auto *before = p_beforeListId.isEmpty() ? nullptr : m_snapshot.findList(p_beforeListId);
  if (!list || (!p_groupKey.isEmpty() && !group) ||
      (!p_beforeListId.isEmpty() && (!before || m_snapshot.groupForList(*before) != group))) {
    return reject(tr("The source or destination list/group no longer exists."));
  }
  const auto *sourceGroup = m_snapshot.groupForList(*list);
  int destination = before ? before->m_range.m_start
                           : (group ? group->m_listInsertion : int(m_snapshot.m_source.size()));
  if (sourceGroup == group && (before == list || destination == list->m_range.m_end)) {
    return true;
  }
  Change change;
  Change owned;
  ensureHeader(change);
  ensureGroupIdentity(change, *sourceGroup);
  const QString destinationGroup =
      group ? ensureGroupIdentity(change, *group) : ensureDefaultGroup(change, &destination);
  ensureListIdentity(owned, *list);
  for (auto it = owned.m_keys.cbegin(); it != owned.m_keys.cend(); ++it) {
    change.m_keys.insert(it.key(), it.value());
  }
  for (auto &edit : owned.m_edits) {
    edit.m_range.m_start -= list->m_range.m_start;
    edit.m_range.m_end -= list->m_range.m_start;
  }
  mergeEdits(owned.m_edits);
  QString block;
  QString error;
  if (!TodoDocument::applyEdits(m_snapshot.text(list->m_range), owned.m_edits, &block, &error)) {
    return reject(error);
  }
  change.m_relocations.append({list->m_range, destination, block, owned.m_edits});
  change.m_edits.append(m_snapshot.edit(list->m_range, {}));
  change.m_edits.append(m_snapshot.edit({destination, destination},
                                        separatedBlock(m_snapshot.m_source, destination, block)));
  const bool moved = commit(change);
  if (moved) {
    setGroupExpanded(destinationGroup, true);
  }
  return moved;
}

bool TodoViewWindowController::addTask(const QString &p_listId, const TodoTaskFields &p_fields) {
  if (!admit()) {
    return false;
  }
  if (p_fields.m_title.trimmed().isEmpty() || !singleLine(p_fields.m_title)) {
    return reject(tr("A new task needs a nonempty, single-line title."));
  }
  const auto *list =
      p_listId.isEmpty() ? m_snapshot.defaultTaskList() : m_snapshot.findList(p_listId);
  if (!p_listId.isEmpty() && !list) {
    return reject(tr("Choose an existing destination list."));
  }
  Change change;
  ensureHeader(change);
  const auto id = newId();
  QString block = taskBlock(p_fields, id);
  if (block.isNull()) {
    return reject(tr("A new task needs a nonempty, single-line title."));
  }
  change.m_selectKey = runtimeKey(id);
  insertTaskBlock(change, list, std::move(block));
  return commit(change);
}

void TodoViewWindowController::insertTaskBlock(Change &p_change, const TodoList *p_list,
                                               QString p_block, const TodoItem *p_before) const {
  int position;
  if (p_list) {
    ensureListOwners(p_change, *p_list);
    position = p_before ? p_before->m_range.m_start : p_list->m_taskInsertion;
  } else {
    ensureDefaultGroup(p_change, &position);
    const auto heading = listBlock(QStringLiteral("Tasks"), newId(), true);
    if (heading.isNull()) {
      p_block = QString();
    } else {
      p_block.prepend(heading + QLatin1Char('\n'));
    }
  }
  p_change.m_edits.append(insertBlock(m_snapshot, position, std::move(p_block)));
}

bool TodoViewWindowController::setTaskInMyDay(const QString &p_itemId, bool p_inMyDay) {
  const auto *item = m_snapshot.findItem(p_itemId);
  if (!item) {
    return reject(tr("The task no longer exists."));
  }
  const auto key = item->m_key;
  auto fields = item->m_fields;
  const auto today = QDate::currentDate();
  fields.m_myDay = p_inMyDay ? today : QDate();
  const QPointer<TodoViewWindowController> self(this);
  if (!updateTask(key, fields)) {
    return false;
  }
  // Refresh only after the captured task/intent is committed: rollover may change selection.
  if (self) {
    setToday(today);
  }
  return true;
}

bool TodoViewWindowController::updateTask(const QString &p_itemId, const TodoTaskFields &p_fields) {
  if (!admit()) {
    return false;
  }
  const TodoList *list = nullptr;
  const auto *item = m_snapshot.findItem(p_itemId, &list);
  if (!item || !singleLine(p_fields.m_title)) {
    return reject(tr("The task is missing or its title contains a line break."));
  }
  const auto &old = item->m_fields;
  const auto note = normalizedMarkdown(p_fields.m_note);
  const bool titleChanged = old.m_title != p_fields.m_title;
  const bool checkedChanged = old.m_checked != p_fields.m_checked;
  const bool importantChanged = old.m_important != p_fields.m_important;
  const bool dueChanged = old.m_due != p_fields.m_due;
  const bool dayChanged = old.m_myDay != p_fields.m_myDay;
  const bool tagsEdited = old.m_tags != p_fields.m_tags;
  const auto tags = tagsEdited ? editedTags(p_fields.m_tags) : old.m_tags;
  const bool tagsChanged = old.m_tags != tags;
  const bool noteChanged = old.m_note != note;
  if (!titleChanged && !checkedChanged && !importantChanged && !dueChanged && !dayChanged &&
      !tagsChanged && !noteChanged) {
    return true;
  }
  Change change;
  ensureHeader(change);
  ensureListOwners(change, *list);
  if (titleChanged) {
    change.m_edits.append(m_snapshot.titleEdit(*item, p_fields.m_title));
  }
  if (checkedChanged) {
    change.m_edits.append(m_snapshot.edit(
        item->m_checkboxRange, p_fields.m_checked ? QStringLiteral("x") : QStringLiteral(" ")));
  }
  auto properties = item->m_properties;
  if (item->m_id.isEmpty()) {
    const auto id = newId();
    properties.insert(QStringLiteral("id"), id);
    change.m_keys.insert(item->m_key, runtimeKey(id));
  }
  if (checkedChanged) {
    setOptional(properties, QStringLiteral("completedAt"),
                QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs), p_fields.m_checked);
  }
  if (importantChanged) {
    setOptional(properties, QStringLiteral("important"), true, p_fields.m_important);
  }
  if (dueChanged) {
    setOptional(properties, QStringLiteral("due"), p_fields.m_due.toString(Qt::ISODate),
                p_fields.m_due.isValid());
  }
  if (dayChanged) {
    setOptional(properties, QStringLiteral("myDay"), p_fields.m_myDay.toString(Qt::ISODate),
                p_fields.m_myDay.isValid());
  }
  if (tagsChanged) {
    setOptional(properties, QStringLiteral("tags"), QJsonArray::fromStringList(tags),
                !tags.isEmpty());
  }
  if (properties != item->m_properties) {
    appendMetadata(change, QStringLiteral("todo-item"), properties, item->m_metadataRange,
                   item->m_metadataInsertion, item->m_continuationIndent);
  }
  if (noteChanged) {
    QString quote = TodoDocument::quoteMarkdown(note, item->m_continuationIndent);
    if (item->m_noteRange.isValid()) {
      if (!m_snapshot.text(item->m_noteRange).endsWith(QLatin1Char('\n')) &&
          quote.endsWith(QLatin1Char('\n'))) {
        quote.chop(1);
      }
      change.m_edits.append(m_snapshot.edit(item->m_noteRange, quote));
    } else {
      change.m_edits.append(
          m_snapshot.edit({item->m_noteInsertion, item->m_noteInsertion},
                          separatedBlock(m_snapshot.m_source, item->m_noteInsertion, quote)));
    }
  }
  const bool typing = !checkedChanged && !importantChanged && !dueChanged && !dayChanged &&
                      !tagsChanged && (titleChanged != noteChanged);
  return commit(change, typing);
}

bool TodoViewWindowController::removeTask(const QString &p_itemId) {
  if (!admit()) {
    return false;
  }
  const TodoList *list = nullptr;
  const auto *item = m_snapshot.findItem(p_itemId, &list);
  if (!item) {
    return reject(tr("The task no longer exists."));
  }
  Change change;
  ensureHeader(change);
  ensureListOwners(change, *list);
  change.m_edits.append(m_snapshot.edit(item->m_range, {}));
  return commit(change);
}

bool TodoViewWindowController::duplicateTask(const QString &p_itemKey, QString *p_createdKey) {
  if (p_createdKey) {
    p_createdKey->clear();
  }
  if (!admit()) {
    return false;
  }
  const TodoList *list = nullptr;
  const auto *item = m_snapshot.findItem(p_itemKey, &list);
  if (!item || !list) {
    return reject(tr("The task no longer exists."));
  }
  Change change;
  Change copied;
  ensureHeader(change);
  ensureListOwners(change, *list);
  const auto title =
      item->m_fields.m_title.trimmed().isEmpty() ? tr("Untitled task") : item->m_fields.m_title;
  copied.m_edits.append(m_snapshot.titleEdit(*item, tr("%1 (copy)").arg(title)));
  const auto id = newId();
  auto properties = item->m_properties;
  properties.insert(QStringLiteral("id"), id);
  properties.insert(QStringLiteral("createdAt"),
                    QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
  appendMetadata(copied, QStringLiteral("todo-item"), properties, item->m_metadataRange,
                 item->m_metadataInsertion, item->m_continuationIndent);
  for (auto &edit : copied.m_edits) {
    edit.m_range.m_start -= item->m_range.m_start;
    edit.m_range.m_end -= item->m_range.m_start;
  }
  if (!mergeEdits(copied.m_edits)) {
    return reject(tr("Conflicting source edits were rejected."));
  }
  QString block;
  QString error;
  if (!TodoDocument::applyEdits(m_snapshot.text(item->m_range), copied.m_edits, &block, &error)) {
    return reject(error);
  }
  const int position = item->m_range.m_end;
  const auto createdKey = runtimeKey(id);
  change.m_selectKey = createdKey;
  change.m_edits.append(
      m_snapshot.edit({position, position}, separatedBlock(m_snapshot.m_source, position, block)));
  const bool duplicated = commit(change);
  if (duplicated && p_createdKey) {
    *p_createdKey = createdKey;
  }
  return duplicated;
}

bool TodoViewWindowController::moveTask(const QString &p_itemId, const QString &p_listId,
                                        const QString &p_beforeItemId) {
  if (!admit()) {
    return false;
  }
  const TodoList *sourceList = nullptr;
  const auto *item = m_snapshot.findItem(p_itemId, &sourceList);
  const auto *list =
      p_listId.isEmpty() ? m_snapshot.defaultTaskList() : m_snapshot.findList(p_listId);
  const auto *before = p_beforeItemId.isEmpty() ? nullptr : m_snapshot.findItem(p_beforeItemId);
  if (!item || (!p_listId.isEmpty() && !list) ||
      (!p_beforeItemId.isEmpty() && (!list || !before || before->m_listKey != list->m_key))) {
    return reject(tr("The task or its move destination no longer exists."));
  }
  if (list == sourceList &&
      (before == item || (before && item != &list->m_items.last() && before == item + 1))) {
    return true;
  }
  if (list == sourceList && !before && item == &list->m_items.last()) {
    return true;
  }
  Change change;
  Change owned;
  ensureHeader(change);
  ensureListOwners(change, *sourceList);
  ensureItemIdentity(owned, *item);
  for (auto it = owned.m_keys.cbegin(); it != owned.m_keys.cend(); ++it) {
    change.m_keys.insert(it.key(), it.value());
  }
  for (auto &edit : owned.m_edits) {
    edit.m_range.m_start -= item->m_range.m_start;
    edit.m_range.m_end -= item->m_range.m_start;
  }
  mergeEdits(owned.m_edits);
  QString block;
  QString error;
  if (!TodoDocument::applyEdits(m_snapshot.text(item->m_range), owned.m_edits, &block, &error)) {
    return reject(error);
  }
  change.m_edits.append(m_snapshot.edit(item->m_range, {}));
  insertTaskBlock(change, list, std::move(block), before);
  return commit(change);
}

bool TodoViewWindowController::addStep(const QString &p_itemId, const QString &p_title) {
  if (!admit()) {
    return false;
  }
  const TodoList *list = nullptr;
  const auto *item = m_snapshot.findItem(p_itemId, &list);
  if (!item || p_title.trimmed().isEmpty() || !singleLine(p_title)) {
    return reject(tr("A new step needs an existing task and a nonempty, single-line title."));
  }
  Change change;
  ensureHeader(change);
  ensureListOwners(change, *list);
  ensureItemIdentity(change, *item);
  QString block = item->m_continuationIndent + QStringLiteral("- [ ] ");
  if (!appendTitleLine(block, p_title, TitleContext::TaskItem)) {
    return reject(tr("A new step needs an existing task and a nonempty, single-line title."));
  }
  change.m_edits.append(insertBlock(m_snapshot, item->m_stepInsertion, std::move(block)));
  return commit(change);
}

bool TodoViewWindowController::updateStep(const QString &p_itemId, int p_index,
                                          const QString &p_title, bool p_checked) {
  if (!admit()) {
    return false;
  }
  const TodoList *list = nullptr;
  const auto *item = m_snapshot.findItem(p_itemId, &list);
  if (!item || p_index < 0 || p_index >= item->m_steps.size() || !singleLine(p_title)) {
    return reject(tr("The step no longer exists or its title contains a line break."));
  }
  const auto &step = item->m_steps[p_index];
  if (step.m_title == p_title && step.m_checked == p_checked) {
    return true;
  }
  Change change;
  ensureHeader(change);
  ensureListOwners(change, *list);
  ensureItemIdentity(change, *item);
  if (step.m_title != p_title) {
    change.m_edits.append(m_snapshot.titleEdit(step, p_title));
  }
  if (step.m_checked != p_checked) {
    change.m_edits.append(m_snapshot.edit(step.m_checkboxRange,
                                          p_checked ? QStringLiteral("x") : QStringLiteral(" ")));
  }
  return commit(change, step.m_checked == p_checked);
}

bool TodoViewWindowController::removeStep(const QString &p_itemId, int p_index) {
  if (!admit()) {
    return false;
  }
  const TodoList *list = nullptr;
  const auto *item = m_snapshot.findItem(p_itemId, &list);
  if (!item || p_index < 0 || p_index >= item->m_steps.size()) {
    return reject(tr("The step no longer exists."));
  }
  Change change;
  ensureHeader(change);
  ensureListOwners(change, *list);
  ensureItemIdentity(change, *item);
  change.m_edits.append(m_snapshot.edit(item->m_steps[p_index].m_range, {}));
  return commit(change);
}

bool TodoViewWindowController::promoteStep(const QString &p_itemId, int p_index) {
  if (!admit()) {
    return false;
  }
  const TodoList *list = nullptr;
  const auto *item = m_snapshot.findItem(p_itemId, &list);
  if (!item || p_index < 0 || p_index >= item->m_steps.size() || item->m_steps[p_index].m_checked) {
    return reject(tr("Only an existing, incomplete step can be promoted."));
  }
  const auto &step = item->m_steps[p_index];
  if (step.m_title.trimmed().isEmpty() || !singleLine(step.m_title)) {
    return reject(tr("A new task needs a nonempty, single-line title."));
  }
  Change change;
  ensureHeader(change);
  ensureListOwners(change, *list);
  ensureItemIdentity(change, *item);
  TodoTaskFields fields;
  fields.m_title = step.m_title;
  const int position = list->m_taskInsertion;
  change.m_edits.append(m_snapshot.edit(step.m_range, {}));
  change.m_edits.append(insertBlock(m_snapshot, position, taskBlock(fields, newId())));
  return commit(change);
}

bool TodoViewWindowController::moveStep(const QString &p_itemId, int p_from, int p_to) {
  if (!admit()) {
    return false;
  }
  const TodoList *list = nullptr;
  const auto *item = m_snapshot.findItem(p_itemId, &list);
  if (!item || p_from < 0 || p_from >= item->m_steps.size() || p_to < 0 ||
      p_to >= item->m_steps.size()) {
    return reject(tr("The step move is out of range."));
  }
  if (p_from == p_to) {
    return true;
  }
  Change change;
  ensureHeader(change);
  ensureListOwners(change, *list);
  ensureItemIdentity(change, *item);
  const auto &step = item->m_steps[p_from];
  const int destination =
      p_to < p_from ? item->m_steps[p_to].m_range.m_start : item->m_steps[p_to].m_range.m_end;
  change.m_edits.append(m_snapshot.edit(step.m_range, {}));
  change.m_edits.append(m_snapshot.edit(
      {destination, destination}, separatedBlock(m_snapshot.m_source, destination,
                                                 m_snapshot.text(step.m_range), false, false)));
  return commit(change);
}
