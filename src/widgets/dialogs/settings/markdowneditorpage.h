#ifndef MARKDOWNEDITORPAGE_H
#define MARKDOWNEDITORPAGE_H

#include "settingspage.h"

class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;

namespace vnotex {
class LocationInputWithBrowseButton;

class MarkdownEditorPage : public SettingsPage {
  Q_OBJECT
public:
  explicit MarkdownEditorPage(ServiceLocator &p_services, QWidget *p_parent = nullptr);

  QString title() const Q_DECL_OVERRIDE;

  QString slug() const Q_DECL_OVERRIDE;

protected:
  void loadInternal() Q_DECL_OVERRIDE;

  bool saveInternal() Q_DECL_OVERRIDE;

private:
  void setupUI();

  void setupGeneralGroup();

  void setupReadGroup();

  void setupEditGroup();

  QCheckBox *m_constrainImageWidthCheckBox = nullptr;

  QCheckBox *m_imageAlignCenterCheckBox = nullptr;

  QCheckBox *m_headingFoldingCheckBox = nullptr;

  QCheckBox *m_autoSectionNumberCheckBox = nullptr;

  QCheckBox *m_autoSectionNumberInEditModeCheckBox = nullptr;

  QCheckBox *m_constrainInplacePreviewWidthCheckBox = nullptr;

  QCheckBox *m_inplacePreviewSourceImageLinkCheckBox = nullptr;

  QCheckBox *m_inplacePreviewSourceCodeBlockCheckBox = nullptr;

  QCheckBox *m_inplacePreviewSourceMathCheckBox = nullptr;

  QCheckBox *m_inplacePreviewSourceTableCheckBox = nullptr;

  QCheckBox *m_fetchImagesToLocalCheckBox = nullptr;

  QCheckBox *m_htmlTagCheckBox = nullptr;

  QCheckBox *m_protectMarkdownFromXssCheckBox = nullptr;

  QCheckBox *m_autoBreakCheckBox = nullptr;

  QCheckBox *m_linkifyCheckBox = nullptr;

  QCheckBox *m_indentFirstLineCheckBox = nullptr;

  QCheckBox *m_codeBlockLineNumberCheckBox = nullptr;

  QCheckBox *m_codeBlockLineWrapCheckBox = nullptr;

  QSpinBox *m_inactiveReaderTimeoutMinutesSpinBox = nullptr;

  QCheckBox *m_smartTableCheckBox = nullptr;

  QCheckBox *m_autoTagCompletionCheckBox = nullptr;

  QCheckBox *m_autoNumberOrderedListsCheckBox = nullptr;

  QCheckBox *m_alignTableSourceCheckBox = nullptr;

  QCheckBox *m_autoFoldPreviewedBlocksCheckBox = nullptr;

  QCheckBox *m_spellCheckCheckBox = nullptr;

  QComboBox *m_plantUmlModeComboBox = nullptr;

  QComboBox *m_plantUmlFormatComboBox = nullptr;

  LocationInputWithBrowseButton *m_plantUmlJarFileInput = nullptr;

  QLineEdit *m_plantUmlWebServiceLineEdit = nullptr;

  QComboBox *m_graphvizModeComboBox = nullptr;

  LocationInputWithBrowseButton *m_graphvizFileInput = nullptr;

  QComboBox *m_mathRendererComboBox = nullptr;

  QLineEdit *m_mathJaxScriptLineEdit = nullptr;

  QCheckBox *m_richPasteByDefaultCheckBox = nullptr;
};
} // namespace vnotex

#endif // MARKDOWNEDITORPAGE_H
