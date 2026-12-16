#ifndef VNOTEX_SHORTCUTSPAGE_H
#define VNOTEX_SHORTCUTSPAGE_H

#include "settingspage.h"

class QKeySequence;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

namespace vnotex {
class ShortcutsPage : public SettingsPage {
  Q_OBJECT
public:
  explicit ShortcutsPage(ServiceLocator &p_services, QWidget *p_parent = nullptr);

  QString title() const override;
  QString slug() const override;

protected:
  void loadInternal() override;
  bool saveInternal() override;

private:
  struct Entry;
  Entry *currentEntry() const;
  void filter();
  void updateSelection();
  void editShortcut();
  void setBindings(const QList<QKeySequence> &p_keys, bool p_restore = false);
  QString conflicts(const Entry &p_entry, const QList<QKeySequence> &p_keys) const;

  QLineEdit *m_filter = nullptr;
  QTreeWidget *m_table = nullptr;
  QPushButton *m_edit = nullptr;
  QPushButton *m_clear = nullptr;
  QPushButton *m_restore = nullptr;
  QLabel *m_warning = nullptr;
};
} // namespace vnotex

#endif // VNOTEX_SHORTCUTSPAGE_H
