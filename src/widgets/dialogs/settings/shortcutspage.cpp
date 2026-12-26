#include "shortcutspage.h"

#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMetaEnum>
#include <QPushButton>
#include <QScrollArea>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

#include "settingspagehelper.h"
#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/editorconfig.h>
#include <core/mindmapeditorconfig.h>
#include <core/servicelocator.h>
#include <widgets/editors/mindmapshortcuts.h>

using namespace vnotex;

namespace {
enum Column { Action, Binding, Scope };
enum class Group { General, Global, Editor, MindMap };

QList<QKeySequence> singleBinding(const QString &p_text) {
  if (p_text.isEmpty()) {
    return {};
  }
  return {QKeySequence::fromString(p_text, QKeySequence::PortableText)};
}
} // namespace

struct ShortcutsPage::Entry : public QTreeWidgetItem {
  Entry(QTreeWidget *p_table, Group p_group, int p_index, const QString &p_id,
        const QString &p_label, const QString &p_scope, const QList<QKeySequence> &p_defaults)
      : QTreeWidgetItem(p_table, {p_label, QString(), p_scope}), group(p_group), index(p_index),
        id(p_id), defaults(p_defaults) {
    setToolTip(Action, id);
  }

  void display() {
    const auto text = QKeySequence::listToString(keys, QKeySequence::NativeText);
    setText(Binding, keys.isEmpty() ? ShortcutsPage::tr("Unassigned") : text);
    setToolTip(Binding, text);
    auto f = font(Binding);
    f.setBold(!useDefault);
    setFont(Binding, f);
  }

  Group group;
  int index;
  QString id;
  QList<QKeySequence> defaults;
  QList<QKeySequence> keys;
  bool useDefault = true;
  bool edited = false;
};

ShortcutsPage::ShortcutsPage(ServiceLocator &p_services, QWidget *p_parent)
    : SettingsPage(p_services, p_parent) {
  auto *layout = new QVBoxLayout(this);
  layout->addWidget(SettingsPageHelper::createCardTitle(tr("Keyboard Shortcuts"), this));
  layout->addWidget(SettingsPageHelper::createDescription(
      tr("Double-click an action to record a shortcut. Custom bindings are bold. "
         "Apply your changes and restart VNote to use them."),
      this));
  m_filter = new QLineEdit(this);
  m_filter->setPlaceholderText(tr("Filter by action, shortcut or scope"));
  m_filter->setClearButtonEnabled(true);
  layout->addWidget(m_filter);

  m_table = new QTreeWidget(this);
  m_table->setRootIsDecorated(false);
  m_table->setUniformRowHeights(true);
  m_table->setHeaderLabels({tr("Action"), tr("Shortcut"), tr("Scope")});
  m_table->header()->setStretchLastSection(false);
  m_table->header()->setSectionResizeMode(Action, QHeaderView::Stretch);
  m_table->header()->setSectionResizeMode(Scope, QHeaderView::ResizeToContents);
  m_table->setColumnWidth(Binding, fontMetrics().horizontalAdvance(QLatin1Char('M')) * 15);
  m_table->setMinimumHeight(fontMetrics().height() * 10);
  layout->addWidget(m_table, 1);

  auto *buttons = new QHBoxLayout();
  m_edit = new QPushButton(tr("Edit…"), this);
  m_clear = new QPushButton(tr("Clear"), this);
  m_restore = new QPushButton(tr("Restore Default"), this);
  buttons->addWidget(m_edit);
  buttons->addWidget(m_clear);
  buttons->addWidget(m_restore);
  buttons->addStretch();
  layout->addLayout(buttons);
  m_warning = SettingsPageHelper::createDescription(QString(), this);
  m_warning->setTextFormat(Qt::PlainText);
  layout->addWidget(m_warning);
  layout->addWidget(SettingsPageHelper::createDescription(
      tr("Ctrl+Alt bindings only work when Allow Ctrl+Alt shortcuts is enabled in General. "
         "Global shortcuts also need to be available system-wide."),
      this));

  // List actions with a runtime consumer, not legacy JSON keys such as Search or Copy.
  const auto core = [this](CoreConfig::Shortcut p_id, const QString &p_label) {
    const bool global = p_id == CoreConfig::NewQuickNote || p_id == CoreConfig::Global_WakeUp;
    const auto name = QMetaEnum::fromType<CoreConfig::Shortcut>().valueToKey(p_id);
    new Entry(m_table, global ? Group::Global : Group::General, p_id, QLatin1String(name), p_label,
              global ? tr("Global") : tr("General"),
              singleBinding(CoreConfig::defaultShortcuts().at(p_id)));
  };
  core(CoreConfig::FullScreen, tr("Full Screen"));
  core(CoreConfig::StayOnTop, tr("Stay on Top"));
  core(CoreConfig::ExpandContentArea, tr("Expand Content Area"));
  core(CoreConfig::Settings, tr("Open Settings"));
  core(CoreConfig::NewNote, tr("New Note"));
  core(CoreConfig::NewFolder, tr("New Folder"));
  core(CoreConfig::NewQuickNote, tr("New Quick Note"));
  core(CoreConfig::Global_WakeUp, tr("Show Main Window"));
  core(CoreConfig::CloseFocus, tr("Close Focused Dock or Tab"));
  core(CoreConfig::CloseAllTabs, tr("Close All Tabs"));
  core(CoreConfig::CloseOtherTabs, tr("Close Other Tabs"));
  core(CoreConfig::CloseTabsToTheLeft, tr("Close Tabs to the Left"));
  core(CoreConfig::CloseTabsToTheRight, tr("Close Tabs to the Right"));
  core(CoreConfig::NavigationDock, tr("Notebooks Dock"));
  core(CoreConfig::OutlineDock, tr("Outline Dock"));
  core(CoreConfig::SearchDock, tr("Search Dock"));
  core(CoreConfig::SnippetDock, tr("Snippets Dock"));
  core(CoreConfig::LocationListDock, tr("Location List Dock"));
  core(CoreConfig::HistoryDock, tr("History Dock"));
  core(CoreConfig::TagDock, tr("Tags Dock"));
  core(CoreConfig::ConsoleDock, tr("Console Dock"));
  core(CoreConfig::NavigationMode, tr("Navigation Mode"));
  core(CoreConfig::LocateNode, tr("Locate Current Note"));
  core(CoreConfig::VerticalSplit, tr("Split Right"));
  core(CoreConfig::HorizontalSplit, tr("Split Below"));
  core(CoreConfig::MaximizeSplit, tr("Maximize Split"));
  core(CoreConfig::DistributeSplits, tr("Distribute Splits"));
  core(CoreConfig::RemoveSplitAndWorkspace, tr("Remove Split and Workspace"));
  core(CoreConfig::NewWorkspace, tr("New Workspace"));
  core(CoreConfig::Export, tr("Export"));
  core(CoreConfig::Quit, tr("Quit"));
  core(CoreConfig::QuickAccess, tr("Open First Quick Access Item"));
  for (int i = 0; i < 9; ++i) {
    core(static_cast<CoreConfig::Shortcut>(CoreConfig::ActivateTab1 + i),
         tr("Activate Tab %1").arg(i + 1));
  }
  core(CoreConfig::AlternateTab, tr("Switch to Last Active Tab"));
  core(CoreConfig::ActivateNextTab, tr("Next Tab"));
  core(CoreConfig::ActivatePreviousTab, tr("Previous Tab"));
  core(CoreConfig::FocusContentArea, tr("Focus Content Area"));
  core(CoreConfig::OneSplitLeft, tr("Focus Left Split"));
  core(CoreConfig::OneSplitDown, tr("Focus Lower Split"));
  core(CoreConfig::OneSplitUp, tr("Focus Upper Split"));
  core(CoreConfig::OneSplitRight, tr("Focus Right Split"));
  core(CoreConfig::MoveOneSplitLeft, tr("Move Tab to Left Split"));
  core(CoreConfig::MoveOneSplitDown, tr("Move Tab to Lower Split"));
  core(CoreConfig::MoveOneSplitUp, tr("Move Tab to Upper Split"));
  core(CoreConfig::MoveOneSplitRight, tr("Move Tab to Right Split"));
  core(CoreConfig::Detach, tr("Detach Tab"));
  core(CoreConfig::OpenLastClosedFile, tr("Reopen Last Closed File"));
  core(CoreConfig::UnitedEntry, tr("United Entry"));

  const auto editor = [this](EditorConfig::Shortcut p_id, const QString &p_label) {
    const auto name = QMetaEnum::fromType<EditorConfig::Shortcut>().valueToKey(p_id);
    new Entry(m_table, Group::Editor, p_id, QLatin1String(name), p_label, tr("Editor"),
              singleBinding(EditorConfig::defaultShortcuts().at(p_id)));
  };
  editor(EditorConfig::Save, tr("Save"));
  editor(EditorConfig::EditRead, tr("Edit or Save and Read"));
  editor(EditorConfig::Discard, tr("Discard Changes"));
  for (int i = 0; i < 6; ++i) {
    editor(static_cast<EditorConfig::Shortcut>(EditorConfig::TypeHeading1 + i),
           tr("Heading %1").arg(i + 1));
  }
  editor(EditorConfig::TypeHeadingNone, tr("Clear Heading"));
  editor(EditorConfig::TypeBold, tr("Bold"));
  editor(EditorConfig::TypeItalic, tr("Italic"));
  editor(EditorConfig::TypeUnderline, tr("Underline"));
  editor(EditorConfig::TypeStrikethrough, tr("Strikethrough"));
  editor(EditorConfig::TypeUnorderedList, tr("Unordered List"));
  editor(EditorConfig::TypeOrderedList, tr("Ordered List"));
  editor(EditorConfig::TypeTodoList, tr("Todo List"));
  editor(EditorConfig::TypeCheckedTodoList, tr("Checked Todo List"));
  editor(EditorConfig::TypeCode, tr("Inline Code"));
  editor(EditorConfig::TypeCodeBlock, tr("Code Block"));
  editor(EditorConfig::TypeMath, tr("Inline Math"));
  editor(EditorConfig::TypeMathBlock, tr("Math Block"));
  editor(EditorConfig::TypeQuote, tr("Quote"));
  editor(EditorConfig::TypeLink, tr("Insert Link"));
  editor(EditorConfig::TypeImage, tr("Insert Image"));
  editor(EditorConfig::TypeTable, tr("Insert Table"));
  editor(EditorConfig::TypeMark, tr("Mark"));
  editor(EditorConfig::TypeHorizontalRule, tr("Horizontal Rule"));
  editor(EditorConfig::TypeTextColor, tr("Text Color"));
  editor(EditorConfig::TypeBackgroundColor, tr("Background Color"));
  editor(EditorConfig::Outline, tr("Show Outline"));
  editor(EditorConfig::AltPaste, tr("Alternate Paste"));
  editor(EditorConfig::FindAndReplace, tr("Find and Replace"));
  editor(EditorConfig::FindNext, tr("Find Next"));
  editor(EditorConfig::FindPrevious, tr("Find Previous"));
  editor(EditorConfig::ApplySnippet, tr("Insert Snippet"));
  editor(EditorConfig::Tag, tr("Tags"));
  editor(EditorConfig::Debug, tr("Debug"));
  editor(EditorConfig::Print, tr("Print"));
  editor(EditorConfig::ClearHighlights, tr("Clear Search Highlights"));
  editor(EditorConfig::WordCount, tr("Word Count"));
  editor(EditorConfig::Attachment, tr("Attachments"));
  editor(EditorConfig::AlternateViewMode, tr("Toggle Live Preview"));
  editor(EditorConfig::ParseToMarkdownAndPaste, tr("Paste as Markdown"));
  editor(EditorConfig::ToggleLayoutMode, tr("Toggle Layout Mode"));
  editor(EditorConfig::PresentationMode, tr("Presentation Mode"));
  editor(EditorConfig::LinksGraph,
         QCoreApplication::translate("vnotex::ViewWindow2", "Links Graph"));
  editor(EditorConfig::MindMap, tr("Mind Map"));
  editor(EditorConfig::NavigateBack, tr("Navigate Back"));
  editor(EditorConfig::NavigateForward, tr("Navigate Forward"));

  const auto defaults = MindMapShortcut::defaultShortcuts();
  for (const auto &command : c_mindMapShortcuts) {
    new Entry(m_table, Group::MindMap, -1, QLatin1String(command.name), tr(command.label),
              tr("Mind Map"), defaults.*(command.bindings));
  }
  QStringList keywords{tr("Keyboard Shortcuts"), tr("Global"), tr("General"), tr("Editor"),
                       tr("Mind Map")};
  for (int i = 0; i < m_table->topLevelItemCount(); ++i) {
    const auto *entry = static_cast<Entry *>(m_table->topLevelItem(i));
    keywords << entry->text(Action) << entry->id;
  }
  addSearchItem(keywords.join(QLatin1Char('\n')), m_filter);
  connect(m_filter, &QLineEdit::textChanged, this, &ShortcutsPage::filter);
  connect(m_table, &QTreeWidget::currentItemChanged, this, &ShortcutsPage::updateSelection);
  connect(m_table, &QTreeWidget::itemActivated, this, &ShortcutsPage::editShortcut);
  connect(m_edit, &QPushButton::clicked, this, &ShortcutsPage::editShortcut);
  connect(m_clear, &QPushButton::clicked, this, [this]() { setBindings({}); });
  connect(m_restore, &QPushButton::clicked, this,
          [this]() { setBindings(currentEntry()->defaults, true); });
}

QString ShortcutsPage::title() const { return tr("Shortcuts"); }

QString ShortcutsPage::slug() const { return QStringLiteral("shortcuts"); }

void ShortcutsPage::loadInternal() {
  auto *manager = m_services.get<ConfigMgr2>();
  const auto &core = manager->getCoreConfig().getConfiguredShortcuts();
  const auto &editor = manager->getEditorConfig().getConfiguredShortcuts();
  const auto &map = manager->getEditorConfig().getMindMapEditorConfig().getConfiguredShortcuts();
  for (int i = 0; i < m_table->topLevelItemCount(); ++i) {
    auto *entry = static_cast<Entry *>(m_table->topLevelItem(i));
    if (entry->group == Group::MindMap) {
      const auto value = map.value(entry->id);
      entry->useDefault = value.isUndefined();
      entry->keys = value.isArray() ? MindMapShortcut::parse(value.toArray()) : entry->defaults;
    } else {
      const auto &bindings = entry->group == Group::Editor ? editor : core;
      entry->keys = singleBinding(bindings.at(entry->index));
      entry->useDefault = entry->keys == entry->defaults;
    }
    entry->edited = false;
    entry->display();
  }
  filter();
}

bool ShortcutsPage::saveInternal() {
  auto *manager = m_services.get<ConfigMgr2>();
  auto &mapConfig = manager->getEditorConfig().getMindMapEditorConfig();
  auto core = manager->getCoreConfig().getConfiguredShortcuts();
  auto editor = manager->getEditorConfig().getConfiguredShortcuts();
  auto map = mapConfig.getConfiguredShortcuts();
  for (int i = 0; i < m_table->topLevelItemCount(); ++i) {
    auto *entry = static_cast<Entry *>(m_table->topLevelItem(i));
    if (!entry->edited) {
      continue;
    }
    if (entry->group == Group::MindMap) {
      if (entry->useDefault) {
        map.remove(entry->id);
      } else {
        QJsonArray values;
        for (const auto &key : std::as_const(entry->keys)) {
          values.append(key.toString(QKeySequence::PortableText));
        }
        map.insert(entry->id, values);
      }
    } else {
      auto &bindings = entry->group == Group::Editor ? editor : core;
      bindings[entry->index] = entry->keys.value(0).toString(QKeySequence::PortableText);
    }
    entry->edited = false;
  }
  manager->getCoreConfig().setConfiguredShortcuts(core);
  manager->getEditorConfig().setConfiguredShortcuts(editor);
  mapConfig.setConfiguredShortcuts(map);
  return true;
}

ShortcutsPage::Entry *ShortcutsPage::currentEntry() const {
  return static_cast<Entry *>(m_table->currentItem());
}

void ShortcutsPage::filter() {
  const auto query = m_filter->text().trimmed();
  Entry *first = nullptr;
  for (int i = 0; i < m_table->topLevelItemCount(); ++i) {
    auto *entry = static_cast<Entry *>(m_table->topLevelItem(i));
    const bool match = query.isEmpty() ||
                       entry->text(Action).contains(query, Qt::CaseInsensitive) ||
                       entry->id.contains(query, Qt::CaseInsensitive) ||
                       entry->text(Scope).contains(query, Qt::CaseInsensitive) ||
                       entry->text(Binding).contains(query, Qt::CaseInsensitive) ||
                       QKeySequence::listToString(entry->keys).contains(query, Qt::CaseInsensitive);
    entry->setHidden(!match);
    if (match && !first) {
      first = entry;
    }
  }
  if (!currentEntry() || currentEntry()->isHidden()) {
    m_table->setCurrentItem(first);
  }
  updateSelection();
}

void ShortcutsPage::updateSelection() {
  const auto *entry = currentEntry();
  m_edit->setEnabled(entry);
  m_clear->setEnabled(entry && !entry->keys.isEmpty());
  m_restore->setEnabled(entry && !entry->useDefault);
  m_warning->setText(entry ? conflicts(*entry, entry->keys) : tr("No matching actions"));
  m_warning->setVisible(!m_warning->text().isEmpty());
}

QString ShortcutsPage::conflicts(const Entry &p_entry, const QList<QKeySequence> &p_keys) const {
  QStringList matches;
  static const QKeySequence c_scrollUp(Qt::CTRL | Qt::Key_Up);
  static const QKeySequence c_scrollDown(Qt::CTRL | Qt::Key_Down);
  for (const auto &key : p_keys) {
    if (key.matches(c_scrollUp) != QKeySequence::NoMatch ||
        c_scrollUp.matches(key) != QKeySequence::NoMatch) {
      matches << tr("%1 (%2)").arg(tr("Scroll Up"), tr("View"));
    } else if (key.matches(c_scrollDown) != QKeySequence::NoMatch ||
               c_scrollDown.matches(key) != QKeySequence::NoMatch) {
      matches << tr("%1 (%2)").arg(tr("Scroll Down"), tr("View"));
    }
  }
  for (int i = 0; i < m_table->topLevelItemCount(); ++i) {
    const auto *other = static_cast<Entry *>(m_table->topLevelItem(i));
    if (&p_entry == other) {
      continue;
    }
    for (const auto &key : p_keys) {
      if (std::any_of(other->keys.cbegin(), other->keys.cend(), [&key](const QKeySequence &p_key) {
            return key.matches(p_key) != QKeySequence::NoMatch ||
                   p_key.matches(key) != QKeySequence::NoMatch;
          })) {
        matches << tr("%1 (%2)").arg(other->text(Action), other->text(Scope));
        break;
      }
    }
    if (matches.size() == 3) {
      matches << QStringLiteral("…");
      break;
    }
  }
  return matches.isEmpty() ? QString()
                           : tr("Possible shortcut conflict with: %1").arg(matches.join(", "));
}

void ShortcutsPage::setBindings(const QList<QKeySequence> &p_keys, bool p_restore) {
  auto *entry = currentEntry();
  const bool useDefault = entry->group == Group::MindMap ? p_restore : p_keys == entry->defaults;
  if (entry->keys == p_keys && entry->useDefault == useDefault) {
    return;
  }
  entry->keys = p_keys;
  entry->useDefault = useDefault;
  entry->edited = true;
  entry->display();
  filter();
  pageIsChangedWithRestartNeeded();
}

void ShortcutsPage::editShortcut() {
  const auto *entry = currentEntry();
  if (!entry) {
    return;
  }
  QDialog dialog(this);
  dialog.setWindowTitle(tr("Edit Shortcut — %1").arg(entry->text(Action)));
  auto *layout = new QVBoxLayout(&dialog);
  const bool global = entry->group == Group::Global;
  const bool multiple = entry->group == Group::MindMap;
  layout->addWidget(new QLabel(global ? tr("Press a single key combination.")
                                      : tr("Press up to four key combinations in sequence."),
                               &dialog));
  auto *fields = new QWidget(&dialog);
  auto *rows = new QVBoxLayout(fields);
  rows->setContentsMargins(0, 0, 0, 0);
  auto *scroll = new QScrollArea(&dialog);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidget(fields);
  layout->addWidget(scroll);
  auto *warning = SettingsPageHelper::createDescription(QString(), &dialog);
  warning->setTextFormat(Qt::PlainText);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  const auto recorded = [fields]() {
    QList<QKeySequence> keys;
    for (auto *edit : fields->findChildren<QKeySequenceEdit *>()) {
      const auto key = edit->keySequence();
      if (!key.isEmpty() && !keys.contains(key)) {
        keys.append(key);
      }
    }
    return keys;
  };
  const auto refresh = [=]() {
    const auto keys = recorded();
    buttons->button(QDialogButtonBox::Ok)->setEnabled(!keys.isEmpty());
    warning->setText(conflicts(*entry, keys));
    warning->setVisible(!warning->text().isEmpty());
  };
  const auto addField = [&](const QKeySequence &p_key) {
    auto *edit = new QKeySequenceEdit(fields);
    edit->setMaximumSequenceLength(global ? 1 : 4);
    if (multiple) {
      // Tab is a native map binding. Elsewhere keep Tab for keyboard focus traversal.
      edit->setFinishingKeyCombinations({});
    }
    edit->setClearButtonEnabled(multiple);
    edit->setKeySequence(p_key);
    edit->setAccessibleName(entry->text(Action));
    rows->addWidget(edit);
    connect(edit, &QKeySequenceEdit::keySequenceChanged, &dialog, refresh);
    return edit;
  };
  auto *first = addField(entry->keys.value(0));
  for (int i = 1; i < entry->keys.size(); ++i) {
    addField(entry->keys.at(i));
  }
  first->setFocus();
  const int fieldHeight = first->sizeHint().height();
  scroll->setMinimumHeight(qMin(rows->sizeHint().height(), fieldHeight * 5));
  scroll->setMaximumHeight(multiple ? fieldHeight * 5 : fieldHeight);
  if (multiple) {
    auto *add = new QPushButton(tr("Add Alternative"), &dialog);
    layout->addWidget(add);
    connect(add, &QPushButton::clicked, &dialog, [&]() {
      auto *edit = addField({});
      edit->show();
      edit->setFocus();
      scroll->ensureWidgetVisible(edit);
    });
  }
  layout->addWidget(warning);
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  refresh();
  if (dialog.exec() == QDialog::Accepted) {
    const auto keys = recorded();
    if (!keys.isEmpty() && keys != entry->keys) {
      setBindings(keys);
    }
  }
}
