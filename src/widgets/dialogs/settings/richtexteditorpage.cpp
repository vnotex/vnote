#include "richtexteditorpage.h"

#include <limits>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QVBoxLayout>

#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/richtexteditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/hookmanager.h>
#include <widgets/widgetsfactory.h>

#include "editorpage.h"
#include "settingspagehelper.h"

using namespace vnotex;

RichTextEditorPage::RichTextEditorPage(ServiceLocator &p_services, QWidget *p_parent)
    : SettingsPage(p_services, p_parent) {
  setupUI();
}

void RichTextEditorPage::setupUI() {
  auto *mainLayout = new QVBoxLayout(this);

  auto *cardLayout =
      SettingsPageHelper::addSection(mainLayout, tr("Rich Text Editor"), QString(), this);

  {
    m_centerCursorComboBox = WidgetsFactory::createComboBox(this);
    m_centerCursorComboBox->setObjectName(QStringLiteral("richTextCenterCursor"));
    m_centerCursorComboBox->setToolTip(tr("Force to center text cursor"));

    m_centerCursorComboBox->addItem(
        tr("Never"), static_cast<int>(RichTextEditorConfig::CenterCursor::NeverCenter));
    m_centerCursorComboBox->addItem(
        tr("Always center"), static_cast<int>(RichTextEditorConfig::CenterCursor::AlwaysCenter));
    m_centerCursorComboBox->addItem(
        tr("Center on bottom"),
        static_cast<int>(RichTextEditorConfig::CenterCursor::CenterOnBottom));

    const QString label(tr("Center cursor"));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_centerCursorComboBox->toolTip(), m_centerCursorComboBox, this));
    addSearchItem(label, m_centerCursorComboBox->toolTip(), m_centerCursorComboBox);
    connect(m_centerCursorComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &RichTextEditorPage::pageIsChanged);
  }

  {
    m_wrapModeComboBox = WidgetsFactory::createComboBox(this);
    m_wrapModeComboBox->setObjectName(QStringLiteral("richTextWrapMode"));
    m_wrapModeComboBox->setToolTip(tr("Word wrap mode of editor"));

    m_wrapModeComboBox->addItem(tr("No wrap"),
                                static_cast<int>(RichTextEditorConfig::WrapMode::NoWrap));
    m_wrapModeComboBox->addItem(tr("Word wrap"),
                                static_cast<int>(RichTextEditorConfig::WrapMode::WordWrap));
    m_wrapModeComboBox->addItem(tr("Wrap anywhere"),
                                static_cast<int>(RichTextEditorConfig::WrapMode::WrapAnywhere));
    m_wrapModeComboBox->addItem(
        tr("Word wrap or wrap anywhere"),
        static_cast<int>(RichTextEditorConfig::WrapMode::WordWrapOrAnywhere));

    const QString label(tr("Wrap mode"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(label, m_wrapModeComboBox->toolTip(),
                                                               m_wrapModeComboBox, this));
    addSearchItem(label, m_wrapModeComboBox->toolTip(), m_wrapModeComboBox);
    connect(m_wrapModeComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &RichTextEditorPage::pageIsChanged);
  }

  {
    m_tabStopWidthSpinBox = WidgetsFactory::createSpinBox(this);
    m_tabStopWidthSpinBox->setObjectName(QStringLiteral("richTextTabStopWidth"));
    m_tabStopWidthSpinBox->setToolTip(tr("Number of spaces to use where Tab is needed"));
    m_tabStopWidthSpinBox->setRange(1, 32);
    m_tabStopWidthSpinBox->setSingleStep(1);

    const QString label(tr("Tab stop width"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_tabStopWidthSpinBox->toolTip(), m_tabStopWidthSpinBox, this));
    addSearchItem(label, m_tabStopWidthSpinBox->toolTip(), m_tabStopWidthSpinBox);
    connect(m_tabStopWidthSpinBox, QOverload<int>::of(&QSpinBox::valueChanged), this,
            &RichTextEditorPage::pageIsChanged);
  }

  {
    m_lineSpacingSpinBox = WidgetsFactory::createDoubleSpinBox(this);
    m_lineSpacingSpinBox->setObjectName(QStringLiteral("richTextLineSpacing"));
    m_lineSpacingSpinBox->setToolTip(
        tr("Line spacing multiplier (1.0 = default; applies when a note is loaded or has no undo "
           "history)"));
    m_lineSpacingSpinBox->setRange(1.0, 5.0);
    m_lineSpacingSpinBox->setSingleStep(0.1);
    m_lineSpacingSpinBox->setDecimals(2);

    const QString label(tr("Line spacing"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_lineSpacingSpinBox->toolTip(), m_lineSpacingSpinBox, this));
    addSearchItem(label, m_lineSpacingSpinBox->toolTip(), m_lineSpacingSpinBox);
    connect(m_lineSpacingSpinBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            &RichTextEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Highlight cursor line"));
    m_highlightCursorLineCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_highlightCursorLineCheckBox->setObjectName(QStringLiteral("richTextHighlightCursorLine"));
    m_highlightCursorLineCheckBox->setToolTip(tr("Highlight the current cursor line"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_highlightCursorLineCheckBox, m_highlightCursorLineCheckBox->toolTip(), this));
    addSearchItem(label, m_highlightCursorLineCheckBox->toolTip(), m_highlightCursorLineCheckBox);
    connect(m_highlightCursorLineCheckBox, &QCheckBox::stateChanged, this,
            &RichTextEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Constrain image width to viewport"));
    m_constrainImageWidthCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_constrainImageWidthCheckBox->setObjectName(QStringLiteral("richTextConstrainImageWidth"));
    m_constrainImageWidthCheckBox->setToolTip(
        tr("Proportionally clamp wide images to fit within the available editor width"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_constrainImageWidthCheckBox, m_constrainImageWidthCheckBox->toolTip(), this));
    addSearchItem(label, m_constrainImageWidthCheckBox->toolTip(), m_constrainImageWidthCheckBox);
    connect(m_constrainImageWidthCheckBox, &QCheckBox::stateChanged, this,
            &RichTextEditorPage::pageIsChanged);
  }

  {
    m_maxImageWidthSpinBox = WidgetsFactory::createSpinBox(this);
    m_maxImageWidthSpinBox->setObjectName(QStringLiteral("richTextMaxImageWidth"));
    m_maxImageWidthSpinBox->setToolTip(
        tr("Maximum displayed image width in pixels (0 = no fixed pixel cap)"));
    m_maxImageWidthSpinBox->setRange(0, std::numeric_limits<int>::max());
    m_maxImageWidthSpinBox->setSingleStep(50);
    m_maxImageWidthSpinBox->setSuffix(tr(" px"));
    m_maxImageWidthSpinBox->setSpecialValueText(tr("No limit"));

    const QString label(tr("Maximum image width"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_maxImageWidthSpinBox->toolTip(), m_maxImageWidthSpinBox, this));
    addSearchItem(label, m_maxImageWidthSpinBox->toolTip(), m_maxImageWidthSpinBox);
    connect(m_maxImageWidthSpinBox, QOverload<int>::of(&QSpinBox::valueChanged), this,
            &RichTextEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Code block language selector"));
    m_codeBlockLanguageSelectorCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_codeBlockLanguageSelectorCheckBox->setObjectName(
        QStringLiteral("richTextCodeBlockLanguageSelector"));
    m_codeBlockLanguageSelectorCheckBox->setToolTip(
        tr("Show a floating syntax-selector toolbar on the active or hovered code block"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_codeBlockLanguageSelectorCheckBox, m_codeBlockLanguageSelectorCheckBox->toolTip(), this));
    addSearchItem(label, m_codeBlockLanguageSelectorCheckBox->toolTip(),
                  m_codeBlockLanguageSelectorCheckBox);
    connect(m_codeBlockLanguageSelectorCheckBox, &QCheckBox::stateChanged, this,
            &RichTextEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Wrap lines in code blocks"));
    m_codeBlockLineWrapCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_codeBlockLineWrapCheckBox->setObjectName(QStringLiteral("richTextCodeBlockLineWrap"));
    m_codeBlockLineWrapCheckBox->setToolTip(
        tr("Wrap long lines in code blocks using the editor wrap mode (applies to new code blocks "
           "and when a note is loaded or has no undo history)"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_codeBlockLineWrapCheckBox, m_codeBlockLineWrapCheckBox->toolTip(), this));
    addSearchItem(label, m_codeBlockLineWrapCheckBox->toolTip(), m_codeBlockLineWrapCheckBox);
    connect(m_codeBlockLineWrapCheckBox, &QCheckBox::stateChanged, this,
            &RichTextEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Auto Section Number"));
    m_autoSectionNumberCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_autoSectionNumberCheckBox->setObjectName(QStringLiteral("richTextAutoSectionNumber"));
    m_autoSectionNumberCheckBox->setToolTip(
        tr("Write section numbers into headings and update existing numbers. Turning this off "
           "leaves the numbers in the note"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_autoSectionNumberCheckBox, m_autoSectionNumberCheckBox->toolTip(), this));
    addSearchItem(label, m_autoSectionNumberCheckBox->toolTip(), m_autoSectionNumberCheckBox);
    connect(m_autoSectionNumberCheckBox, &QCheckBox::stateChanged, this,
            &RichTextEditorPage::pageIsChanged);
  }

  mainLayout->addStretch();
}

void RichTextEditorPage::loadInternal() {
  const auto &richConfig =
      m_services.get<ConfigMgr2>()->getEditorConfig().getRichTextEditorConfig();

  {
    int idx = m_centerCursorComboBox->findData(static_cast<int>(richConfig.getCenterCursor()));
    Q_ASSERT(idx != -1);
    m_centerCursorComboBox->setCurrentIndex(idx);
  }

  {
    int idx = m_wrapModeComboBox->findData(static_cast<int>(richConfig.getWrapMode()));
    Q_ASSERT(idx != -1);
    m_wrapModeComboBox->setCurrentIndex(idx);
  }

  m_tabStopWidthSpinBox->setValue(richConfig.getTabStopWidth());
  m_lineSpacingSpinBox->setValue(richConfig.getLineSpacing());
  m_highlightCursorLineCheckBox->setChecked(richConfig.getHighlightCursorLine());
  m_constrainImageWidthCheckBox->setChecked(richConfig.getConstrainImageWidthToViewport());
  m_maxImageWidthSpinBox->setValue(richConfig.getMaxImageWidth());
  m_codeBlockLanguageSelectorCheckBox->setChecked(richConfig.getCodeBlockLanguageSelectorEnabled());
  m_codeBlockLineWrapCheckBox->setChecked(richConfig.getCodeBlockLineWrapEnabled());
  m_autoSectionNumberCheckBox->setChecked(richConfig.getAutoSectionNumberEnabled());
}

bool RichTextEditorPage::saveInternal() {
  auto &richConfig = m_services.get<ConfigMgr2>()->getEditorConfig().getRichTextEditorConfig();

  {
    auto centerCursor = m_centerCursorComboBox->currentData().toInt();
    richConfig.setCenterCursor(static_cast<RichTextEditorConfig::CenterCursor>(centerCursor));
  }

  {
    auto wrapMode = m_wrapModeComboBox->currentData().toInt();
    richConfig.setWrapMode(static_cast<RichTextEditorConfig::WrapMode>(wrapMode));
  }

  richConfig.setTabStopWidth(m_tabStopWidthSpinBox->value());
  richConfig.setLineSpacing(m_lineSpacingSpinBox->value());
  richConfig.setHighlightCursorLine(m_highlightCursorLineCheckBox->isChecked());
  richConfig.setConstrainImageWidthToViewport(m_constrainImageWidthCheckBox->isChecked());
  richConfig.setMaxImageWidth(m_maxImageWidthSpinBox->value());
  richConfig.setCodeBlockLanguageSelectorEnabled(m_codeBlockLanguageSelectorCheckBox->isChecked());

  richConfig.setCodeBlockLineWrapEnabled(m_codeBlockLineWrapCheckBox->isChecked());
  richConfig.setAutoSectionNumberEnabled(m_autoSectionNumberCheckBox->isChecked());
  EditorPage::notifyEditorConfigChange(m_services.get<HookManager>());

  return true;
}

QString RichTextEditorPage::title() const { return tr("Rich Text Editor"); }

QString RichTextEditorPage::slug() const { return QStringLiteral("richtexteditor"); }
