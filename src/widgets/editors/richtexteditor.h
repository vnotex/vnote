#ifndef RICHTEXTEDITOR_H
#define RICHTEXTEDITOR_H

#include <vtextedit/vrichtexteditor.h>

class QContextMenuEvent;
class QMenu;

namespace vnotex {

// Thin config-agnostic leaf widget over vte::VRichTextEditor.
// Adds VNote context menu entries (table actions, Open/Copy Link, Insert Snippet)
// without holding any services.
class RichTextEditor : public vte::VRichTextEditor {
  Q_OBJECT
public:
  explicit RichTextEditor(const QSharedPointer<vte::RichTextEditorConfig> &p_config = nullptr,
                          QWidget *p_parent = nullptr);

  void setApplySnippetShortcut(const QString &p_shortcut);

signals:
  void applySnippetRequested();
  void editLinkRequested();
  void openLinkFromContextMenuRequested(const QString &p_href);
  void viewImageRequested(const QImage &p_image, const QString &p_src);
  void copyImageAddressRequested(const QString &p_src);
  void copyLinkRequested(const QString &p_href);
private slots:
  void handleContextMenuEvent(QContextMenuEvent *p_event, bool *p_handled,
                              QScopedPointer<QMenu> *p_menu);

private:
  bool prependAlignedImageMenu(QContextMenuEvent *p_event, QMenu *p_menu);

  QString m_applySnippetShortcut;
};

} // namespace vnotex

#endif // RICHTEXTEDITOR_H
