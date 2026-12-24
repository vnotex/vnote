#include "markdowneditorpage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/fileopensettings.h>
#include <core/markdowneditorconfig.h>
#include <core/nodeidentifier.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/hookmanager.h>
#include <widgets/widgetsfactory.h>

#include "editorpage.h"
#include "settingspagehelper.h"
#include <widgets/editors/graphvizhelper.h>
#include <widgets/editors/plantumlhelper.h>
#include <widgets/lineedit.h>
#include <widgets/locationinputwithbrowsebutton.h>
#include <widgets/messageboxhelper.h>
#include <widgets/propertydefs.h>

using namespace vnotex;

namespace {
constexpr auto c_protectMarkdownFromXssCheckBox = "protectMarkdownFromXssCheckBox";
}

MarkdownEditorPage::MarkdownEditorPage(ServiceLocator &p_services, QWidget *p_parent)
    : SettingsPage(p_services, p_parent) {
  setupUI();
}

void MarkdownEditorPage::setupUI() {
  auto *mainLayout = new QVBoxLayout(this);

  auto *menuLayout = SettingsPageHelper::addSection(
      mainLayout, tr("Editor Toolbar Options"), tr("Options in the toolbar of the editor"), this);
  const auto addMenuHint = [this, menuLayout](const QString &p_label,
                                              const QString &p_description) {
    auto *row = SettingsPageHelper::createSettingRow(p_label, p_description, nullptr, this);
    menuLayout->addWidget(row);
    addSearchItem(p_label, p_description,
                  row->findChild<QLabel *>(QString(), Qt::FindDirectChildrenOnly));
  };
  addMenuHint(QObject::tr("Live Preview"),
              tr("Show a rendered preview beside the Markdown source while editing"));
  menuLayout->addWidget(SettingsPageHelper::createSeparator(this));
  addMenuHint(QObject::tr("In-Place Preview"),
              tr("Show previews of images, code blocks, math and tables inside the source editor "
                 "(choose which sources to preview in the Edit section below)"));
  menuLayout->addWidget(SettingsPageHelper::createSeparator(this));
  addMenuHint(
      QObject::tr("Markers Concealment"),
      tr("None: show all Markdown source. Passive: show syntax and shorten long link, image and "
         "reference URLs. Moderate: hide supported Markdown markers and link syntax, reveal them "
         "on cursor entry, and shorten long image and reference URLs. Aggressive: hide supported "
         "Markdown markers and link syntax, and shorten long image and reference URLs; link syntax "
         "reappears when the cursor enters it"));

  setupGeneralGroup();
  setupReadGroup();
  setupEditGroup();

  mainLayout->addStretch();
}

void MarkdownEditorPage::loadInternal() {
  const auto &markdownConfig =
      m_services.get<ConfigMgr2>()->getEditorConfig().getMarkdownEditorConfig();

  m_constrainImageWidthCheckBox->setChecked(markdownConfig.getConstrainImageWidthEnabled());

  m_imageAlignCenterCheckBox->setChecked(markdownConfig.getImageAlignCenterEnabled());

  m_headingFoldingCheckBox->setChecked(markdownConfig.getHeadingFoldingEnabled());

  m_autoSectionNumberCheckBox->setChecked(markdownConfig.getAutoSectionNumberEnabled());
  m_autoSectionNumberInEditModeCheckBox->setChecked(
      markdownConfig.getAutoSectionNumberInEditModeEnabled());

  m_constrainInplacePreviewWidthCheckBox->setChecked(
      markdownConfig.getConstrainInplacePreviewWidthEnabled());

  {
    auto srcs = markdownConfig.getInplacePreviewSources();
    m_inplacePreviewSourceImageLinkCheckBox->setChecked(
        srcs & MarkdownEditorConfig::InplacePreviewSource::ImageLink);
    m_inplacePreviewSourceCodeBlockCheckBox->setChecked(
        srcs & MarkdownEditorConfig::InplacePreviewSource::CodeBlock);
    m_inplacePreviewSourceMathCheckBox->setChecked(
        srcs & MarkdownEditorConfig::InplacePreviewSource::Math);
    m_inplacePreviewSourceTableCheckBox->setChecked(
        srcs & MarkdownEditorConfig::InplacePreviewSource::Table);
  }

  m_fetchImagesToLocalCheckBox->setChecked(markdownConfig.getFetchImagesInParseAndPaste());

  m_htmlTagCheckBox->setChecked(markdownConfig.getHtmlTagEnabled());

  m_protectMarkdownFromXssCheckBox->setChecked(markdownConfig.getProtectFromXss());

  m_autoBreakCheckBox->setChecked(markdownConfig.getAutoBreakEnabled());

  m_linkifyCheckBox->setChecked(markdownConfig.getLinkifyEnabled());

  m_indentFirstLineCheckBox->setChecked(markdownConfig.getIndentFirstLineEnabled());

  m_codeBlockLineNumberCheckBox->setChecked(markdownConfig.getCodeBlockLineNumberEnabled());
  m_codeBlockLineWrapCheckBox->setChecked(markdownConfig.getCodeBlockLineWrapEnabled());
  m_inactiveReaderTimeoutMinutesSpinBox->setValue(markdownConfig.getInactiveReaderTimeoutMinutes());

  m_smartTableCheckBox->setChecked(markdownConfig.getSmartTableEnabled());

  m_autoTagCompletionCheckBox->setChecked(markdownConfig.getAutoTagCompletionEnabled());

  m_autoNumberOrderedListsCheckBox->setChecked(markdownConfig.getAutoNumberOrderedListsEnabled());

  m_alignTableSourceCheckBox->setChecked(markdownConfig.getAlignTableSourceEnabled());

  m_autoFoldPreviewedBlocksCheckBox->setChecked(markdownConfig.getAutoFoldPreviewedBlocksEnabled());

  m_spellCheckCheckBox->setChecked(markdownConfig.isSpellCheckEnabled());

  {
    int idx = m_plantUmlModeComboBox->findData(markdownConfig.getWebPlantUml() ? 0 : 1);
    m_plantUmlModeComboBox->setCurrentIndex(idx);
  }

  const int formatIndex = m_plantUmlFormatComboBox->findData(markdownConfig.getPlantUmlFormat());
  m_plantUmlFormatComboBox->setCurrentIndex(formatIndex < 0 ? 0 : formatIndex);

  m_plantUmlJarFileInput->setText(markdownConfig.getPlantUmlJar());

  m_plantUmlWebServiceLineEdit->setText(markdownConfig.getPlantUmlWebService());

  {
    int idx = m_graphvizModeComboBox->findData(markdownConfig.getWebGraphviz() ? 0 : 1);
    m_graphvizModeComboBox->setCurrentIndex(idx);
  }

  m_graphvizFileInput->setText(markdownConfig.getGraphvizExe());

  const int rendererIndex = m_mathRendererComboBox->findData(markdownConfig.getMathRenderer());
  m_mathRendererComboBox->setCurrentIndex(rendererIndex < 0 ? 0 : rendererIndex);
  m_mathJaxScriptLineEdit->setEnabled(markdownConfig.getMathRenderer() ==
                                      QStringLiteral("mathjax"));
  m_mathJaxScriptLineEdit->setText(markdownConfig.getMathJaxScript());

  m_richPasteByDefaultCheckBox->setChecked(markdownConfig.getRichPasteByDefaultEnabled());
}

bool MarkdownEditorPage::saveInternal() {
  auto &markdownConfig = m_services.get<ConfigMgr2>()->getEditorConfig().getMarkdownEditorConfig();

  markdownConfig.setConstrainImageWidthEnabled(m_constrainImageWidthCheckBox->isChecked());

  markdownConfig.setImageAlignCenterEnabled(m_imageAlignCenterCheckBox->isChecked());

  markdownConfig.setHeadingFoldingEnabled(m_headingFoldingCheckBox->isChecked());

  markdownConfig.setAutoSectionNumberEnabled(m_autoSectionNumberCheckBox->isChecked());
  markdownConfig.setAutoSectionNumberInEditModeEnabled(
      m_autoSectionNumberInEditModeCheckBox->isChecked());

  markdownConfig.setConstrainInplacePreviewWidthEnabled(
      m_constrainInplacePreviewWidthCheckBox->isChecked());

  {
    MarkdownEditorConfig::InplacePreviewSources srcs =
        MarkdownEditorConfig::InplacePreviewSource::NoInplacePreview;
    if (m_inplacePreviewSourceImageLinkCheckBox->isChecked()) {
      srcs |= MarkdownEditorConfig::InplacePreviewSource::ImageLink;
    }
    if (m_inplacePreviewSourceCodeBlockCheckBox->isChecked()) {
      srcs |= MarkdownEditorConfig::InplacePreviewSource::CodeBlock;
    }
    if (m_inplacePreviewSourceMathCheckBox->isChecked()) {
      srcs |= MarkdownEditorConfig::InplacePreviewSource::Math;
    }
    if (m_inplacePreviewSourceTableCheckBox->isChecked()) {
      srcs |= MarkdownEditorConfig::InplacePreviewSource::Table;
    }

    markdownConfig.setInplacePreviewSources(srcs);
  }

  markdownConfig.setFetchImagesInParseAndPaste(m_fetchImagesToLocalCheckBox->isChecked());

  markdownConfig.setHtmlTagEnabled(m_htmlTagCheckBox->isChecked());

  markdownConfig.setProtectFromXss(m_protectMarkdownFromXssCheckBox->isChecked());

  markdownConfig.setAutoBreakEnabled(m_autoBreakCheckBox->isChecked());

  markdownConfig.setLinkifyEnabled(m_linkifyCheckBox->isChecked());

  markdownConfig.setIndentFirstLineEnabled(m_indentFirstLineCheckBox->isChecked());

  markdownConfig.setCodeBlockLineNumberEnabled(m_codeBlockLineNumberCheckBox->isChecked());
  markdownConfig.setCodeBlockLineWrapEnabled(m_codeBlockLineWrapCheckBox->isChecked());
  markdownConfig.setInactiveReaderTimeoutMinutes(m_inactiveReaderTimeoutMinutesSpinBox->value());

  markdownConfig.setSmartTableEnabled(m_smartTableCheckBox->isChecked());

  markdownConfig.setAutoTagCompletionEnabled(m_autoTagCompletionCheckBox->isChecked());

  markdownConfig.setAutoNumberOrderedListsEnabled(m_autoNumberOrderedListsCheckBox->isChecked());

  markdownConfig.setAlignTableSourceEnabled(m_alignTableSourceCheckBox->isChecked());

  markdownConfig.setAutoFoldPreviewedBlocksEnabled(m_autoFoldPreviewedBlocksCheckBox->isChecked());

  markdownConfig.setSpellCheckEnabled(m_spellCheckCheckBox->isChecked());

  markdownConfig.setWebPlantUml(m_plantUmlModeComboBox->currentData().toInt() == 0);

  markdownConfig.setPlantUmlFormat(m_plantUmlFormatComboBox->currentData().toString());

  markdownConfig.setPlantUmlJar(m_plantUmlJarFileInput->text());

  markdownConfig.setPlantUmlWebService(m_plantUmlWebServiceLineEdit->text());

  markdownConfig.setWebGraphviz(m_graphvizModeComboBox->currentData().toInt() == 0);

  markdownConfig.setGraphvizExe(m_graphvizFileInput->text());

  markdownConfig.setMathRenderer(m_mathRendererComboBox->currentData().toString());
  markdownConfig.setMathJaxScript(m_mathJaxScriptLineEdit->text());

  markdownConfig.setRichPasteByDefaultEnabled(m_richPasteByDefaultCheckBox->isChecked());

  EditorPage::notifyEditorConfigChange(m_services.get<HookManager>());

  return true;
}

QString MarkdownEditorPage::title() const { return tr("Markdown Editor"); }

QString MarkdownEditorPage::slug() const { return QStringLiteral("markdowneditor"); }

void MarkdownEditorPage::setupReadGroup() {
  auto *mainLayout = qobject_cast<QVBoxLayout *>(layout());
  auto *cardLayout = SettingsPageHelper::addSection(mainLayout, tr("Read"), QString(), this);

  {
    const QString label(tr("Constrain image width"));
    m_constrainImageWidthCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_constrainImageWidthCheckBox->setToolTip(tr("Constrain image width to the window"));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_constrainImageWidthCheckBox, m_constrainImageWidthCheckBox->toolTip(), this));
    addSearchItem(label, m_constrainImageWidthCheckBox->toolTip(), m_constrainImageWidthCheckBox);
    connect(m_constrainImageWidthCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Center image"));
    m_imageAlignCenterCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_imageAlignCenterCheckBox->setToolTip(tr("Center images"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_imageAlignCenterCheckBox, m_imageAlignCenterCheckBox->toolTip(), this));
    addSearchItem(label, m_imageAlignCenterCheckBox->toolTip(), m_imageAlignCenterCheckBox);
    connect(m_imageAlignCenterCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Heading folding"));
    m_headingFoldingCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_headingFoldingCheckBox->setToolTip(
        tr("Make every heading foldable in read mode and HTML export"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_headingFoldingCheckBox, m_headingFoldingCheckBox->toolTip(), this));
    addSearchItem(label, m_headingFoldingCheckBox->toolTip(), m_headingFoldingCheckBox);
    connect(m_headingFoldingCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Auto Section Number"));
    m_autoSectionNumberCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_autoSectionNumberCheckBox->setToolTip(
        tr("Automatically number headings in read mode unless the document is already numbered"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_autoSectionNumberCheckBox, m_autoSectionNumberCheckBox->toolTip(), this));
    addSearchItem(label, m_autoSectionNumberCheckBox->toolTip(), m_autoSectionNumberCheckBox);
    connect(m_autoSectionNumberCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("HTML tag"));
    m_htmlTagCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_htmlTagCheckBox->setToolTip(tr("Allow HTML tags in source"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_htmlTagCheckBox, m_htmlTagCheckBox->toolTip(), this));
    addSearchItem(label, m_htmlTagCheckBox->toolTip(), m_htmlTagCheckBox);
    connect(m_htmlTagCheckBox, &QCheckBox::stateChanged, this, &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Protect Markdown from XSS"));
    m_protectMarkdownFromXssCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_protectMarkdownFromXssCheckBox->setObjectName(
        QLatin1String(c_protectMarkdownFromXssCheckBox));
    m_protectMarkdownFromXssCheckBox->setToolTip(
        tr("Block unsafe HTML and URLs in Markdown views and exports. Disable only for trusted "
           "notes; protected notes always remain filtered"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_protectMarkdownFromXssCheckBox, m_protectMarkdownFromXssCheckBox->toolTip(), this));
    addSearchItem(label, m_protectMarkdownFromXssCheckBox->toolTip(),
                  m_protectMarkdownFromXssCheckBox);
    connect(m_protectMarkdownFromXssCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Auto break"));
    m_autoBreakCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_autoBreakCheckBox->setToolTip(tr("Automatically break a line with '\\n'"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_autoBreakCheckBox, m_autoBreakCheckBox->toolTip(), this));
    addSearchItem(label, m_autoBreakCheckBox->toolTip(), m_autoBreakCheckBox);
    connect(m_autoBreakCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Linkify"));
    m_linkifyCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_linkifyCheckBox->setToolTip(tr("Convert URL-like text to links"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_linkifyCheckBox, m_linkifyCheckBox->toolTip(), this));
    addSearchItem(label, m_linkifyCheckBox->toolTip(), m_linkifyCheckBox);
    connect(m_linkifyCheckBox, &QCheckBox::stateChanged, this, &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Indent first line"));
    m_indentFirstLineCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_indentFirstLineCheckBox->setToolTip(tr("Indent the first line of each paragraph"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_indentFirstLineCheckBox, m_indentFirstLineCheckBox->toolTip(), this));
    addSearchItem(label, m_indentFirstLineCheckBox->toolTip(), m_indentFirstLineCheckBox);
    connect(m_indentFirstLineCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Code block line number"));
    m_codeBlockLineNumberCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_codeBlockLineNumberCheckBox->setToolTip(tr("Add line number to code block"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_codeBlockLineNumberCheckBox, m_codeBlockLineNumberCheckBox->toolTip(), this));
    addSearchItem(label, m_codeBlockLineNumberCheckBox->toolTip(), m_codeBlockLineNumberCheckBox);
    connect(m_codeBlockLineNumberCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Code block line wrap"));
    m_codeBlockLineWrapCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_codeBlockLineWrapCheckBox->setToolTip(tr("Wrap long lines in code blocks in read mode"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_codeBlockLineWrapCheckBox, m_codeBlockLineWrapCheckBox->toolTip(), this));
    addSearchItem(label, m_codeBlockLineWrapCheckBox->toolTip(), m_codeBlockLineWrapCheckBox);
    connect(m_codeBlockLineWrapCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    m_inactiveReaderTimeoutMinutesSpinBox = WidgetsFactory::createSpinBox(this);
    m_inactiveReaderTimeoutMinutesSpinBox->setObjectName(
        QStringLiteral("inactiveReaderTimeoutMinutesSpinBox"));
    m_inactiveReaderTimeoutMinutesSpinBox->setRange(0, 1440);
    m_inactiveReaderTimeoutMinutesSpinBox->setSingleStep(1);
    m_inactiveReaderTimeoutMinutesSpinBox->setSuffix(tr(" min"));
    m_inactiveReaderTimeoutMinutesSpinBox->setSpecialValueText(tr("Never"));
    m_inactiveReaderTimeoutMinutesSpinBox->setToolTip(
        tr("Unload hidden Markdown readers after this many minutes. Only the two most recently "
           "hidden unencrypted readers stay loaded until then. Never disables both limits. "
           "Unsaved text and undo history are preserved"));

    const QString label(tr("Unload inactive web view after"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_inactiveReaderTimeoutMinutesSpinBox->toolTip(),
        m_inactiveReaderTimeoutMinutesSpinBox, this));
    addSearchItem(label, m_inactiveReaderTimeoutMinutesSpinBox->toolTip(),
                  m_inactiveReaderTimeoutMinutesSpinBox);
    connect(m_inactiveReaderTimeoutMinutesSpinBox, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &MarkdownEditorPage::pageIsChanged);
  }

  {
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));

    auto *row = new QWidget(this);
    row->setProperty(PropertyDefs::c_settingsRow, true);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(16, 6, 16, 6);
    rowLayout->setSpacing(12);

    const QString label(tr("Customize global styles"));
    auto *btn = new QPushButton(label, this);
    btn->setToolTip(
        tr("Open user.css to add global styles applied in read mode under every theme"));
    rowLayout->addWidget(btn, 0, Qt::AlignLeft | Qt::AlignVCenter);
    rowLayout->addStretch(1);

    cardLayout->addWidget(row);
    addSearchItem(label, btn->toolTip(), btn);

    connect(btn, &QPushButton::clicked, this, [this]() {
      const QString path = m_services.get<ConfigMgr2>()->getMarkdownUserStyleFile();
      if (!QFileInfo::exists(path)) {
        // Seed from bundled default; fall back to an empty file.
        if (QFile::copy(QStringLiteral(":/vnotex/data/extra/web/css/user.css"), path)) {
          // Copied qrc resources are read-only; make it writable so the user can edit.
          QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
        } else {
          QFile f(path);
          // Create an empty file.
          if (!f.open(QIODevice::WriteOnly)) {
            return;
          }
          f.close();
        }
      }
      if (!QFileInfo::exists(path)) {
        return;
      }

      // Open in VNote's built-in editor, mirroring MainWindow2::doOpenFiles: an
      // external file is addressed by an empty notebookId and an absolute path;
      // the FileAfterOpen hook drives ViewAreaController to display the buffer.
      auto *bufferSvc = m_services.get<BufferService>();
      if (!bufferSvc) {
        return;
      }
      NodeIdentifier nodeId;
      nodeId.relativePath = QFileInfo(path).absoluteFilePath();
      bufferSvc->openBuffer(nodeId, FileOpenSettings());
    });
  }
}

void MarkdownEditorPage::setupEditGroup() {
  auto *mainLayout = qobject_cast<QVBoxLayout *>(layout());
  auto *cardLayout = SettingsPageHelper::addSection(mainLayout, tr("Edit"), QString(), this);

  {
    const QString label(tr("Auto Section Number"));
    m_autoSectionNumberInEditModeCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_autoSectionNumberInEditModeCheckBox->setToolTip(
        tr("Write and maintain section numbers in Markdown headings, replacing existing numeric "
           "prefixes"));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_autoSectionNumberInEditModeCheckBox, m_autoSectionNumberInEditModeCheckBox->toolTip(),
        this));
    addSearchItem(label, m_autoSectionNumberInEditModeCheckBox->toolTip(),
                  m_autoSectionNumberInEditModeCheckBox);
    connect(m_autoSectionNumberInEditModeCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
  {
    const QString label(tr("Constrain in-place preview width"));
    m_constrainInplacePreviewWidthCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_constrainInplacePreviewWidthCheckBox->setToolTip(
        tr("Constrain in-place preview width to the window"));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_constrainInplacePreviewWidthCheckBox, m_constrainInplacePreviewWidthCheckBox->toolTip(),
        this));
    addSearchItem(label, m_constrainInplacePreviewWidthCheckBox->toolTip(),
                  m_constrainInplacePreviewWidthCheckBox);
    connect(m_constrainInplacePreviewWidthCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    auto *srcRow = new QWidget(this);
    srcRow->setProperty(PropertyDefs::c_settingsRow, true);
    auto *srcRowLayout = new QVBoxLayout(srcRow);
    srcRowLayout->setContentsMargins(16, 6, 16, 6);
    srcRowLayout->setSpacing(4);
    auto *srcLabel = new QLabel(tr("In-place preview sources"), srcRow);
    srcLabel->setWordWrap(true);
    srcRowLayout->addWidget(srcLabel);

    m_inplacePreviewSourceImageLinkCheckBox =
        WidgetsFactory::createCheckBox(tr("Image link"), this);
    srcRowLayout->addWidget(m_inplacePreviewSourceImageLinkCheckBox);
    connect(m_inplacePreviewSourceImageLinkCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);

    m_inplacePreviewSourceCodeBlockCheckBox =
        WidgetsFactory::createCheckBox(tr("Code block"), this);
    srcRowLayout->addWidget(m_inplacePreviewSourceCodeBlockCheckBox);
    connect(m_inplacePreviewSourceCodeBlockCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);

    m_inplacePreviewSourceMathCheckBox = WidgetsFactory::createCheckBox(tr("Math"), this);
    srcRowLayout->addWidget(m_inplacePreviewSourceMathCheckBox);
    connect(m_inplacePreviewSourceMathCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);

    m_inplacePreviewSourceTableCheckBox = WidgetsFactory::createCheckBox(tr("Table"), this);
    m_inplacePreviewSourceTableCheckBox->setToolTip(
        tr("Render a table as an editable sheet which writes back to the Markdown source"));
    srcRowLayout->addWidget(m_inplacePreviewSourceTableCheckBox);
    connect(m_inplacePreviewSourceTableCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);

    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(srcRow);
  }

  {
    const QString label(tr("Suggest tags when typing #"));
    m_autoTagCompletionCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_autoTagCompletionCheckBox->setObjectName(QStringLiteral("autoTagCompletionCheckBox"));
    m_autoTagCompletionCheckBox->setToolTip(
        tr("Automatically show matching tags from the current notebook"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_autoTagCompletionCheckBox, m_autoTagCompletionCheckBox->toolTip(), this));
    addSearchItem(label, m_autoTagCompletionCheckBox->toolTip(), m_autoTagCompletionCheckBox);
    connect(m_autoTagCompletionCheckBox, &QCheckBox::checkStateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Automatically renumber ordered lists"));
    m_autoNumberOrderedListsCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_autoNumberOrderedListsCheckBox->setObjectName(
        QStringLiteral("autoNumberOrderedListsCheckBox"));
    m_autoNumberOrderedListsCheckBox->setToolTip(
        tr("Keep ordered-list numbering consistent after edits while preserving each list's "
           "starting number. Loading a note does not renumber it"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_autoNumberOrderedListsCheckBox, m_autoNumberOrderedListsCheckBox->toolTip(), this));
    addSearchItem(label, m_autoNumberOrderedListsCheckBox->toolTip(),
                  m_autoNumberOrderedListsCheckBox);
    connect(m_autoNumberOrderedListsCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Align table source"));
    m_alignTableSourceCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_alignTableSourceCheckBox->setToolTip(
        tr("Write an edited table sheet back as a column-aligned pipe table. Only affects tables "
           "you edit afterwards; existing source is never reformatted"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_alignTableSourceCheckBox, m_alignTableSourceCheckBox->toolTip(), this));
    addSearchItem(label, m_alignTableSourceCheckBox->toolTip(), m_alignTableSourceCheckBox);
    connect(m_alignTableSourceCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Auto fold previewed blocks"));
    m_autoFoldPreviewedBlocksCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_autoFoldPreviewedBlocksCheckBox->setToolTip(
        tr("Fold the source of a block as soon as it gets an in-place preview. Requires text "
           "folding; turning it off does not unfold blocks that are already folded"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_autoFoldPreviewedBlocksCheckBox, m_autoFoldPreviewedBlocksCheckBox->toolTip(), this));
    addSearchItem(label, m_autoFoldPreviewedBlocksCheckBox->toolTip(),
                  m_autoFoldPreviewedBlocksCheckBox);
    connect(m_autoFoldPreviewedBlocksCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Fetch images to local in Parse And Paste"));
    m_fetchImagesToLocalCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_fetchImagesToLocalCheckBox->setToolTip(
        tr("Fetch images to local in Parse To Markdown And Paste"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_fetchImagesToLocalCheckBox, m_fetchImagesToLocalCheckBox->toolTip(), this));
    addSearchItem(label, m_fetchImagesToLocalCheckBox->toolTip(), m_fetchImagesToLocalCheckBox);
    connect(m_fetchImagesToLocalCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Smart table"));
    m_smartTableCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_smartTableCheckBox->setToolTip(tr("Smart table formation"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_smartTableCheckBox, m_smartTableCheckBox->toolTip(), this));
    addSearchItem(label, m_smartTableCheckBox->toolTip(), m_smartTableCheckBox);
    connect(m_smartTableCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Spell check"));
    m_spellCheckCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_spellCheckCheckBox->setToolTip(tr("Spell check"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_spellCheckCheckBox, m_spellCheckCheckBox->toolTip(), this));
    addSearchItem(label, m_spellCheckCheckBox->toolTip(), m_spellCheckCheckBox);
    connect(m_spellCheckCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    const QString label(tr("Use Rich Paste by default"));
    m_richPasteByDefaultCheckBox = WidgetsFactory::createCheckBox(label, this);
    m_richPasteByDefaultCheckBox->setToolTip(tr("Use Rich Paste by default when pasting text"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createCheckBoxRow(
        m_richPasteByDefaultCheckBox, m_richPasteByDefaultCheckBox->toolTip(), this));
    addSearchItem(label, m_richPasteByDefaultCheckBox->toolTip(), m_richPasteByDefaultCheckBox);
    connect(m_richPasteByDefaultCheckBox, &QCheckBox::stateChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }
}

void MarkdownEditorPage::setupGeneralGroup() {
  auto *mainLayout = qobject_cast<QVBoxLayout *>(layout());
  auto *cardLayout = SettingsPageHelper::addSection(mainLayout, tr("General"), QString(), this);

  {
    m_plantUmlModeComboBox = WidgetsFactory::createComboBox(this);
    m_plantUmlModeComboBox->setToolTip(
        tr("Use web service or local JAR file to render PlantUml graphs"));

    m_plantUmlModeComboBox->addItem(tr("Web service"), 0);
    m_plantUmlModeComboBox->addItem(tr("Local JAR"), 1);

    const QString label(tr("PlantUml"));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_plantUmlModeComboBox->toolTip(), m_plantUmlModeComboBox, this));
    addSearchItem(label, m_plantUmlModeComboBox->toolTip(), m_plantUmlModeComboBox);
    connect(m_plantUmlModeComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    m_plantUmlFormatComboBox = WidgetsFactory::createComboBox(this);
    m_plantUmlFormatComboBox->setToolTip(tr("Image format for PlantUml graphs in read mode and "
                                            "exports; editor previews always use PNG"));
    m_plantUmlFormatComboBox->addItem(tr("SVG"), QStringLiteral("svg"));
    m_plantUmlFormatComboBox->addItem(tr("PNG"), QStringLiteral("png"));

    const QString label(tr("PlantUml format"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_plantUmlFormatComboBox->toolTip(), m_plantUmlFormatComboBox, this));
    addSearchItem(label, m_plantUmlFormatComboBox->toolTip(), m_plantUmlFormatComboBox);
    connect(m_plantUmlFormatComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    auto *jarWidget = new QWidget(this);
    jarWidget->setProperty(PropertyDefs::c_settingsContainer, true);
    auto *jarLayout = new QHBoxLayout(jarWidget);
    jarLayout->setContentsMargins(0, 0, 0, 0);

    m_plantUmlJarFileInput = new LocationInputWithBrowseButton(this);
    m_plantUmlJarFileInput->setProperty(PropertyDefs::c_settingsContainer, true);
    m_plantUmlJarFileInput->setToolTip(tr("Local JAR file to render PlantUml graphs"));
    m_plantUmlJarFileInput->setBrowseType(LocationInputWithBrowseButton::File,
                                          tr("Select PlantUml JAR File"),
                                          QStringLiteral("PlantUml JAR (*.jar)"));
    jarLayout->addWidget(m_plantUmlJarFileInput, 1);

    auto *testBtn = new QPushButton(tr("Test"), this);
    testBtn->setToolTip(tr("Test PlantUml JAR and Java Runtime Environment"));
    connect(testBtn, &QPushButton::clicked, this, [this]() {
      const auto jar = m_plantUmlJarFileInput->text();
      if (jar.isEmpty() || !QFileInfo::exists(jar)) {
        MessageBoxHelper::notify(MessageBoxHelper::Warning,
                                 tr("The JAR file (%1) specified does not exist.").arg(jar), this);
        return;
      }

      auto testRet = PlantUmlHelper::testPlantUml(jar);
      MessageBoxHelper::notify(MessageBoxHelper::Information,
                               tr("Test %1.").arg(testRet.first ? tr("succeeded") : tr("failed")),
                               QString(), testRet.second, this);
    });
    jarLayout->addWidget(testBtn);

    const QString label(tr("PlantUml JAR file"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_plantUmlJarFileInput->toolTip(), jarWidget, this,
        SettingsPageHelper::RowLayout::FullWidth,
        m_plantUmlJarFileInput->findChild<QLineEdit *>(QString(), Qt::FindDirectChildrenOnly)));
    addSearchItem(label, m_plantUmlJarFileInput->toolTip(), m_plantUmlJarFileInput);
    connect(m_plantUmlJarFileInput, &LocationInputWithBrowseButton::textChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    m_plantUmlWebServiceLineEdit = WidgetsFactory::createLineEdit(this);
    m_plantUmlWebServiceLineEdit->setToolTip(
        tr("Override the web service used to render PlantUml graphs"));
    m_plantUmlWebServiceLineEdit->setPlaceholderText(tr("Empty to use default one"));

    const QString label(tr("Override PlantUml web service"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_plantUmlWebServiceLineEdit->toolTip(), m_plantUmlWebServiceLineEdit, this,
        SettingsPageHelper::RowLayout::FullWidth));
    addSearchItem(label, m_plantUmlWebServiceLineEdit->toolTip(), m_plantUmlWebServiceLineEdit);
    connect(m_plantUmlWebServiceLineEdit, &QLineEdit::textChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    m_graphvizModeComboBox = WidgetsFactory::createComboBox(this);
    m_graphvizModeComboBox->setToolTip(
        tr("Use web service or local executable file to render Graphviz graphs"));

    m_graphvizModeComboBox->addItem(tr("Web service"), 0);
    m_graphvizModeComboBox->addItem(tr("Local executable"), 1);

    const QString label(tr("Graphviz"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_graphvizModeComboBox->toolTip(), m_graphvizModeComboBox, this));
    addSearchItem(label, m_graphvizModeComboBox->toolTip(), m_graphvizModeComboBox);
    connect(m_graphvizModeComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    auto *fileWidget = new QWidget(this);
    fileWidget->setProperty(PropertyDefs::c_settingsContainer, true);
    auto *fileLayout = new QHBoxLayout(fileWidget);
    fileLayout->setContentsMargins(0, 0, 0, 0);

    m_graphvizFileInput = new LocationInputWithBrowseButton(this);
    m_graphvizFileInput->setProperty(PropertyDefs::c_settingsContainer, true);
    m_graphvizFileInput->setToolTip(tr("Local executable file to render Graphviz graphs"));
    m_graphvizFileInput->setBrowseType(LocationInputWithBrowseButton::File,
                                       tr("Select Graphviz Executable File"));
    fileLayout->addWidget(m_graphvizFileInput, 1);

    auto *testBtn = new QPushButton(tr("Test"), this);
    testBtn->setToolTip(tr("Test Graphviz executable file"));
    connect(testBtn, &QPushButton::clicked, this, [this]() {
      const auto exe = m_graphvizFileInput->text();
      if (exe.isEmpty() || !QFileInfo::exists(exe)) {
        MessageBoxHelper::notify(MessageBoxHelper::Warning,
                                 tr("The executable file (%1) specified does not exist.").arg(exe),
                                 this);
        return;
      }

      auto testRet = GraphvizHelper::testGraphviz(exe);
      MessageBoxHelper::notify(MessageBoxHelper::Information,
                               tr("Test %1.").arg(testRet.first ? tr("succeeded") : tr("failed")),
                               QString(), testRet.second, this);
    });
    fileLayout->addWidget(testBtn);

    const QString label(tr("Graphviz executable file"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_graphvizFileInput->toolTip(), fileWidget, this,
        SettingsPageHelper::RowLayout::FullWidth,
        m_graphvizFileInput->findChild<QLineEdit *>(QString(), Qt::FindDirectChildrenOnly)));
    addSearchItem(label, m_graphvizFileInput->toolTip(), m_graphvizFileInput);
    connect(m_graphvizFileInput, &LocationInputWithBrowseButton::textChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }

  {
    m_mathRendererComboBox = WidgetsFactory::createComboBox(this);
    m_mathRendererComboBox->setToolTip(
        tr("Choose how math formulas are rendered in reading mode and previews. Typst uses Typst "
           "syntax inside existing dollar delimiters; encrypted notes use Typst when selected, "
           "otherwise bundled KaTeX"));
    m_mathRendererComboBox->addItem(tr("KaTeX"), QStringLiteral("katex"));
    m_mathRendererComboBox->addItem(tr("MathJax"), QStringLiteral("mathjax"));
    m_mathRendererComboBox->addItem(tr("Typst"), QStringLiteral("typst"));
    const QString label(tr("Math renderer"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_mathRendererComboBox->toolTip(), m_mathRendererComboBox, this));
    addSearchItem(label, m_mathRendererComboBox->toolTip(), m_mathRendererComboBox);
    connect(m_mathRendererComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &MarkdownEditorPage::pageIsChanged);
    connect(m_mathRendererComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this]() {
              m_mathJaxScriptLineEdit->setEnabled(
                  m_mathRendererComboBox->currentData().toString() == QStringLiteral("mathjax"));
            });
  }

  {
    m_mathJaxScriptLineEdit = WidgetsFactory::createLineEdit(this);
    m_mathJaxScriptLineEdit->setToolTip(
        tr("Override the MathJax script used to render math formulas"));
    m_mathJaxScriptLineEdit->setPlaceholderText(tr("Empty to use default one"));

    const QString label(tr("Override MathJax script"));
    cardLayout->addWidget(SettingsPageHelper::createSeparator(this));
    cardLayout->addWidget(SettingsPageHelper::createSettingRow(
        label, m_mathJaxScriptLineEdit->toolTip(), m_mathJaxScriptLineEdit, this,
        SettingsPageHelper::RowLayout::FullWidth));
    addSearchItem(label, m_mathJaxScriptLineEdit->toolTip(), m_mathJaxScriptLineEdit);
    connect(m_mathJaxScriptLineEdit, &QLineEdit::textChanged, this,
            &MarkdownEditorPage::pageIsChanged);
  }
}
