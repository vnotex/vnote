#ifndef RICHTEXTEDITORPAGE_H
#define RICHTEXTEDITORPAGE_H

#include "settingspage.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QSpinBox;

namespace vnotex {
class RichTextEditorPage : public SettingsPage {
  Q_OBJECT
public:
  explicit RichTextEditorPage(ServiceLocator &p_services, QWidget *p_parent = nullptr);

  QString title() const override;

  QString slug() const override;

protected:
  void loadInternal() override;

  bool saveInternal() override;

private:
  void setupUI();

  QComboBox *m_centerCursorComboBox = nullptr;

  QComboBox *m_wrapModeComboBox = nullptr;

  QSpinBox *m_tabStopWidthSpinBox = nullptr;

  QDoubleSpinBox *m_lineSpacingSpinBox = nullptr;

  QCheckBox *m_highlightCursorLineCheckBox = nullptr;

  QCheckBox *m_constrainImageWidthCheckBox = nullptr;

  QSpinBox *m_maxImageWidthSpinBox = nullptr;

  QCheckBox *m_codeBlockLanguageSelectorCheckBox = nullptr;

  QCheckBox *m_codeBlockLineWrapCheckBox = nullptr;

  QCheckBox *m_autoSectionNumberCheckBox = nullptr;
};
} // namespace vnotex

#endif // RICHTEXTEDITORPAGE_H
