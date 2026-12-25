#ifndef VNOTEX_MINDMAPSHORTCUTS_H
#define VNOTEX_MINDMAPSHORTCUTS_H

#include <algorithm>

#include <QJsonArray>
#include <QJsonValue>

#include <m3/qt/editor.h>

namespace vnotex {
// Only commands owned by the native map editor. Zoom is owned by ViewWindow2.
struct MindMapShortcut {
  using Shortcuts = m3::qt::EditorConfig::Shortcuts;
  const char *name;
  QList<QKeySequence> Shortcuts::*bindings;
  const char *label;

  static QList<QKeySequence> parse(const QJsonArray &p_values) {
    QList<QKeySequence> result;
    for (const auto &value : p_values) {
      const auto sequence = QKeySequence::fromString(value.toString(), QKeySequence::PortableText);
      bool valid = !sequence.isEmpty();
      for (int i = 0; valid && i < sequence.count(); ++i) {
        valid = sequence[i].key() != Qt::Key_unknown;
      }
      if (valid) {
        result.append(sequence);
      }
    }
    return result;
  }

  static Shortcuts defaultShortcuts() {
    Shortcuts defaults;
    // ViewWindow2 reserves Ctrl+Up/Down for viewport scrolling.
    defaults.moveUp = {QKeySequence(Qt::ALT | Qt::Key_Up)};
    defaults.moveDown = {QKeySequence(Qt::ALT | Qt::Key_Down)};
    return defaults;
  }

  static void stripReservedScrollShortcuts(QList<QKeySequence> &p_bindings) {
    static const QKeySequence c_scrollUp(Qt::CTRL | Qt::Key_Up);
    static const QKeySequence c_scrollDown(Qt::CTRL | Qt::Key_Down);
    p_bindings.erase(std::remove_if(p_bindings.begin(), p_bindings.end(),
                                    [](const QKeySequence &p_seq) {
                                      return p_seq == c_scrollUp || p_seq == c_scrollDown;
                                    }),
                     p_bindings.end());
  }
};

inline constexpr MindMapShortcut c_mindMapShortcuts[] = {
#define MAP_SHORTCUT(member, label) {#member, &MindMapShortcut::Shortcuts::member, label}
    MAP_SHORTCUT(undo, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Undo")),
    MAP_SHORTCUT(redo, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Redo")),
    MAP_SHORTCUT(addChild, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Add Child")),
    MAP_SHORTCUT(addSibling, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Add Sibling")),
    MAP_SHORTCUT(addSiblingBefore,
                 QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Add Sibling Before")),
    MAP_SHORTCUT(editSelection, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Edit Selection")),
    MAP_SHORTCUT(acceptTopic, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Accept Topic Edit")),
    MAP_SHORTCUT(deleteSelection, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Delete Selection")),
    MAP_SHORTCUT(toggleExpanded, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Expand or Collapse")),
    MAP_SHORTCUT(moveNode, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Move Node")),
    MAP_SHORTCUT(moveUp, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Move Node Up")),
    MAP_SHORTCUT(moveDown, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Move Node Down")),
    MAP_SHORTCUT(selectParent, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Select Parent")),
    MAP_SHORTCUT(selectChild, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Select First Child")),
    MAP_SHORTCUT(previousSibling, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Previous Sibling")),
    MAP_SHORTCUT(nextSibling, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Next Sibling")),
    MAP_SHORTCUT(selectRoot, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Focus Main Node")),
    MAP_SHORTCUT(clearSelection, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Clear Selection")),
    MAP_SHORTCUT(fit, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Fit Page")),
    MAP_SHORTCUT(toggleBold, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Bold")),
    MAP_SHORTCUT(toggleItalic, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Italic")),
    MAP_SHORTCUT(resetStyle, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Reset Style")),
    MAP_SHORTCUT(textColor, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Node Text Color")),
    MAP_SHORTCUT(fillColor, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Node Fill Color")),
    MAP_SHORTCUT(editTags, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Edit Tags")),
    MAP_SHORTCUT(editIcons, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Edit Icons")),
    MAP_SHORTCUT(editNote, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Edit Node Note")),
    MAP_SHORTCUT(editTopic, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Edit Topic")),
    MAP_SHORTCUT(showHelp, QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Shortcuts Help")),
    MAP_SHORTCUT(toggleProperties,
                 QT_TRANSLATE_NOOP("vnotex::ShortcutsPage", "Toggle Properties"))};
#undef MAP_SHORTCUT
} // namespace vnotex

#endif // VNOTEX_MINDMAPSHORTCUTS_H
