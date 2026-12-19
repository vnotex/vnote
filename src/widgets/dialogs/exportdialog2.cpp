#include "exportdialog2.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPageLayout>
#include <QPageSetupDialog>
#include <QPlainTextEdit>
#include <QPrinter>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStackedLayout>
#include <QStandardItemModel>
#include <QTextCursor>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

#include <controllers/exportcontroller.h>
#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/workspacecoreservice.h>
#include <core/sessionconfig.h>
#include <export/exportstylesheet.h>
#include <gui/services/themeservice.h>
#include <gui/utils/iconutils.h>
#include <vtextedit/syntaxhighlighting.h>
#include <vxcore/notebook_json_keys.h>

#include "../locationinputwithbrowsebutton.h"
#include "../widgetsfactory.h"

namespace {
// Object names used for test discovery (findChild<>). See dialogs/AGENTS.md.
constexpr const char *kSourceComboName = "sourceCombo";
constexpr const char *kFormatComboName = "formatCombo";
constexpr const char *kRecursiveCheckName = "recursiveCheck";
constexpr const char *kExportAttachmentsCheckName = "exportAttachmentsCheck";
constexpr const char *kExportButtonName = "exportButton";
constexpr const char *kUseWkhtmltopdfCheckName = "useWkhtmltopdfCheck";
constexpr const char *kPdfAllInOneCheckName = "pdfAllInOneCheck";
constexpr const char *kPageLayoutButtonName = "pageLayoutButton";
constexpr const char *kNativeFormatInfoName = "nativeFormatInfo";
constexpr const char *kMixedFormatInfoName = "mixedFormatInfo";
constexpr const char *kOptionsGroupBoxName = "optionsGroupBox";
constexpr const char *kFormatGroupBoxName = "formatGroupBox";
constexpr const char *kSourceOptionsPageName = "sourceOptionsPage";
constexpr const char *kHtmlOptionsPageName = "htmlOptionsPage";
constexpr const char *kPdfOptionsPageName = "pdfOptionsPage";
constexpr const char *kCustomOptionsPageName = "customOptionsPage";
constexpr const char *kRenderingStyleLabelName = "renderingStyleLabel";
constexpr const char *kSyntaxStyleLabelName = "syntaxStyleLabel";
constexpr const char *kTransparentBgCheckName = "transparentBgCheck";
constexpr const char *kOutputDirInputName = "outputDirInput";
constexpr const char *kEmbedStylesCheckName = "embedStylesCheck";
constexpr const char *kApplyCustomizedStylesCheckName = "applyCustomizedStylesCheck";
constexpr const char *kEditExportStyleButtonName = "editExportStyleButton";
constexpr const char *kEmbedImagesCheckName = "embedImagesCheck";
constexpr const char *kCompletePageCheckName = "completePageCheck";
constexpr const char *kAddOutlinePanelCheckName = "addOutlinePanelCheck";
constexpr const char *kUseMimeHtmlFormatCheckName = "useMimeHtmlFormatCheck";
constexpr const char *kScrollableCheckName = "scrollableCheck";
constexpr const char *kAddTableOfContentsCheckName = "addTableOfContentsCheck";
constexpr const char *kWkhtmltopdfExePathEditName = "wkhtmltopdfExePathEdit";
#ifdef Q_OS_WIN
constexpr const char *kWkhtmltopdfExePathRowName = "wkhtmltopdfExePathRow";
constexpr const char *kDownloadWkhtmltopdfButtonName = "downloadWkhtmltopdfButton";
constexpr const char *kDownloadPandocRowName = "downloadPandocRow";
constexpr const char *kDownloadPandocButtonName = "downloadPandocButton";
#endif
constexpr const char *kWkhtmltopdfArgsEditName = "wkhtmltopdfArgsEdit";
constexpr const char *kCustomSchemeComboName = "customSchemeCombo";
constexpr const char *kCustomSchemeMenuButtonName = "customSchemeMenuButton";
constexpr const char *kAddSchemeActionName = "addSchemeAction";
constexpr const char *kDuplicateSchemeActionName = "duplicateSchemeAction";
constexpr const char *kDeleteSchemeActionName = "deleteSchemeAction";
constexpr const char *kTargetSuffixEditName = "targetSuffixEdit";
constexpr const char *kResourceSeparatorEditName = "resourceSeparatorEdit";
constexpr const char *kUseHtmlInputCheckName = "useHtmlInputCheck";
constexpr const char *kCustomAllInOneCheckName = "customAllInOneCheck";
constexpr const char *kTargetScrollableCheckName = "targetScrollableCheck";
constexpr const char *kCustomCommandEditName = "customCommandEdit";
constexpr const char *kCancelButtonName = "cancelButton";
constexpr const char *kOpenOutputDirButtonName = "openOutputDirButton";
constexpr const char *kLogEditName = "logEdit";
constexpr const char *kProgressBarName = "progressBar";
constexpr const char *kRenderingStyleComboName = "renderingStyleCombo";
constexpr const char *kSyntaxStyleComboName = "syntaxStyleCombo";
constexpr const char *kFollowThemeButtonName = "followThemeButton";
constexpr const char *kPdfHeaderLeftName = "pdfHeaderLeftEdit";
constexpr const char *kPdfHeaderCenterName = "pdfHeaderCenterEdit";
constexpr const char *kPdfHeaderRightName = "pdfHeaderRightEdit";
constexpr const char *kPdfFooterLeftName = "pdfFooterLeftEdit";
constexpr const char *kPdfFooterCenterName = "pdfFooterCenterEdit";
constexpr const char *kPdfFooterRightName = "pdfFooterRightEdit";
} // namespace

class StackedScrollWidget : public QWidget {
public:
  explicit StackedScrollWidget(QWidget *p_parent = nullptr)
      : QWidget(p_parent), m_layout(new QStackedLayout(this)) {
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSizeConstraint(QLayout::SetDefaultConstraint);

    connect(m_layout, &QStackedLayout::currentChanged, this, [this](int p_idx) {
      Q_UNUSED(p_idx);
      if (auto *w = m_layout->currentWidget()) {
        QSizePolicy sp = w->sizePolicy();
        sp.setHeightForWidth(w->hasHeightForWidth());
        setSizePolicy(sp);
      }
      m_layout->invalidate();
      updateGeometry();
    });
  }

  QStackedLayout *stackedLayout() const { return m_layout; }

  QSize sizeHint() const override {
    if (auto *w = m_layout->currentWidget()) {
      return w->sizeHint();
    }
    return QWidget::sizeHint();
  }

  QSize minimumSizeHint() const override {
    if (auto *w = m_layout->currentWidget()) {
      return w->minimumSizeHint();
    }
    return QWidget::minimumSizeHint();
  }

  bool hasHeightForWidth() const override {
    if (auto *w = m_layout->currentWidget()) {
      return w->hasHeightForWidth();
    }
    return QWidget::hasHeightForWidth();
  }

  int heightForWidth(int p_width) const override {
    if (auto *w = m_layout->currentWidget()) {
      return w->hasHeightForWidth() ? w->heightForWidth(p_width) : w->sizeHint().height();
    }
    return QWidget::heightForWidth(p_width);
  }

private:
  QStackedLayout *m_layout = nullptr;
};

using namespace vnotex;

namespace {
QString formatText(ExportFormat p_format) {
  switch (p_format) {
  case ExportFormat::Markdown:
    return ExportDialog2::tr("Markdown");
  case ExportFormat::AsciiDoc:
    return ExportDialog2::tr("AsciiDoc");
  case ExportFormat::HTML:
    return ExportDialog2::tr("HTML");
  case ExportFormat::PDF:
    return ExportDialog2::tr("PDF");
  case ExportFormat::Custom:
    return ExportDialog2::tr("Custom");
  case ExportFormat::Typst:
    return ExportDialog2::tr("Typst");
  case ExportFormat::MindMap:
    return ExportDialog2::tr("MindMap");
  }
  return QString();
}

QString sourceText(ExportSource p_source, const ExportContext &p_context,
                   ServiceLocator &p_services) {
  switch (p_source) {
  case ExportSource::CurrentBuffer:
    if (!p_context.bufferName.isEmpty()) {
      return ExportDialog2::tr("Current buffer (%1)").arg(p_context.bufferName);
    }
    return ExportDialog2::tr("Current buffer");

  case ExportSource::CurrentNote:
    if (p_context.currentNodeId.isValid()) {
      return ExportDialog2::tr("Current note (%1)").arg(p_context.currentNodeId.relativePath);
    }
    return ExportDialog2::tr("Current note");

  case ExportSource::CurrentFolder:
    if (p_context.currentFolderId.isValid()) {
      return ExportDialog2::tr("Current folder (%1)").arg(p_context.currentFolderId.relativePath);
    }
    return ExportDialog2::tr("Current folder");

  case ExportSource::CurrentNotebook:
    if (!p_context.notebookId.isEmpty()) {
      if (auto *notebookService = p_services.get<NotebookCoreService>()) {
        const auto notebookName = notebookService->getNotebookConfig(p_context.notebookId)
                                      .value(QLatin1String(vxcore::kJsonKeyName))
                                      .toString();
        if (!notebookName.isEmpty()) {
          return ExportDialog2::tr("Current notebook (%1)").arg(notebookName);
        }
      }
    }
    return ExportDialog2::tr("Current notebook");
  }

  return ExportDialog2::tr("Unknown source");
}

bool sourceAvailable(ExportSource p_source, const ExportContext &p_context) {
  switch (p_source) {
  case ExportSource::CurrentBuffer:
    return p_context.hasFileBuffer();

  case ExportSource::CurrentNote:
    return p_context.currentNodeId.isValid() && !p_context.currentNodeId.relativePath.isEmpty();

  case ExportSource::CurrentFolder:
    return p_context.currentFolderId.isValid();

  case ExportSource::CurrentNotebook:
    return !p_context.notebookId.isEmpty();
  }

  return false;
}

QString sourceUnavailableReason(ExportSource p_source) {
  switch (p_source) {
  case ExportSource::CurrentBuffer:
    return ExportDialog2::tr("No current buffer content available");

  case ExportSource::CurrentNote:
    return ExportDialog2::tr("No current note available");

  case ExportSource::CurrentFolder:
    return ExportDialog2::tr("No current folder available");

  case ExportSource::CurrentNotebook:
    return ExportDialog2::tr("No current notebook available");
  }

  return QString();
}

// Returns true if the workspace has at least one buffer that resolves to a real
// (non-virtual, on-disk) file. Mirrors ExportController::collectWorkspaceFiles so
// the greyed-out state matches what the controller will actually export.
bool workspaceHasExportableBuffers(BufferService *p_bufferService, const QJsonObject &p_wsObj) {
  const auto bufferIds = p_wsObj.value(QStringLiteral("bufferIds")).toArray();
  if (bufferIds.isEmpty()) {
    return false;
  }
  if (!p_bufferService) {
    // Cannot resolve; fall back to "has ids" so the item stays selectable and the
    // controller's own empty-result guard handles any residual mismatch.
    return true;
  }

  for (const auto &bufferValue : bufferIds) {
    const auto bufferId = bufferValue.toString();
    if (bufferId.isEmpty()) {
      continue;
    }
    const Buffer2 buffer = p_bufferService->getBufferHandle(bufferId);
    if (!buffer.isValid()) {
      continue;
    }
    if (ExportController::isExportableNode(buffer.nodeId())) {
      return true;
    }
  }
  return false;
}

int findCustomOption(const QVector<ExportCustomOption> &p_options, const QString &p_name) {
  if (p_name.isEmpty()) {
    return -1;
  }

  for (int i = 0; i < p_options.size(); ++i) {
    if (p_options[i].m_name == p_name) {
      return i;
    }
  }

  return -1;
}
} // namespace

ExportDialog2::ExportDialog2(ServiceLocator &p_services, const ExportContext &p_context,
                             QWidget *p_parent)
    : ScrollDialog(p_parent), m_services(p_services), m_context(p_context),
      m_rendererFactory(p_services) {
  registerBuiltinExportRenderers(m_rendererFactory);
  m_controller = new ExportController(m_services, this, this);

  setupUI();

  connect(this, &QDialog::finished, this, [this](int) {
    m_finished = true;
    saveConfig();
    m_controller->stop();
  });

  connect(m_controller, &ExportController::exportFinished, this, &ExportDialog2::onExportFinished);
  connect(m_controller, &ExportController::progressUpdated, this,
          &ExportDialog2::onProgressUpdated);
  connect(m_controller, &ExportController::logRequested, this, &ExportDialog2::onLogRequested);
#ifdef Q_OS_WIN
  connect(m_controller, &ExportController::utilDownloadStateChanged, this, [this](bool) {
    updatePdfWidgetsByWkhtmltopdf();
    if (m_downloadPandocBtn) {
      m_downloadPandocBtn->setEnabled(!m_controller->isDownloadingUtil());
    }
  });
  connect(m_controller, &ExportController::wkhtmltopdfDownloaded, this,
          [this](const QString &p_exePath) {
            if (m_finished) {
              return;
            }
            (void)m_controller->takePendingDownloadedWkhtmltopdfPath();
            m_wkhtmltopdfExePathEdit->setText(p_exePath);
          });
#endif

  loadConfig();
  m_sourceCombo->setFocus();
}

ExportDialog2::~ExportDialog2() = default;

void ExportDialog2::followTheme() {
  auto *theme = m_services.get<ThemeService>();
  const int renderingIdx =
      m_renderingStyleCombo->findData(theme->getFile(Theme::File::WebStyleSheet));
  const int syntaxIdx = m_syntaxStyleCombo->findData(QString());
  if (renderingIdx >= 0) {
    m_renderingStyleCombo->setCurrentIndex(renderingIdx);
  }
  if (syntaxIdx >= 0) {
    m_syntaxStyleCombo->setCurrentIndex(syntaxIdx);
  }
}

void ExportDialog2::setupUI() {
  auto *mainWidget = new QWidget(this);
  auto *mainLayout = new QVBoxLayout(mainWidget);

  // Common options (including source + format).
  auto *optionsGroupBox = new QGroupBox(tr("Options"), mainWidget);
  m_optionsGroupBox = optionsGroupBox;
  optionsGroupBox->setObjectName(QLatin1String(kOptionsGroupBoxName));
  auto *commonLayout = new QGridLayout(optionsGroupBox);
  commonLayout->setColumnStretch(1, 1);
  commonLayout->setColumnStretch(3, 1);

  // Row 0: Source + Format.
  m_sourceCombo = WidgetsFactory::createComboBox(optionsGroupBox);
  m_sourceCombo->setObjectName(QLatin1String(kSourceComboName));
  for (int i = static_cast<int>(ExportSource::CurrentBuffer);
       i <= static_cast<int>(ExportSource::CurrentNotebook); ++i) {
    auto source = static_cast<ExportSource>(i);
    m_sourceCombo->addItem(sourceText(source, m_context, m_services), i);
    const int idx = m_sourceCombo->count() - 1;

    if (!sourceAvailable(source, m_context)) {
      // Disable the item via QStandardItem flags (the proper Qt API).
      auto *stdModel = qobject_cast<QStandardItemModel *>(m_sourceCombo->model());
      if (stdModel) {
        if (auto *stdItem = stdModel->item(idx)) {
          stdItem->setEnabled(false);
        }
      }
      m_sourceCombo->setItemData(idx, sourceUnavailableReason(source), Qt::ToolTipRole);
    }
  }

  // Append one entry per split-pane workspace. These are ephemeral (never
  // persisted / never a preset). Item data mirrors the fixed enum at
  // Qt::UserRole (so currentData().toInt() still yields the enum), with the
  // workspace id carried at Qt::UserRole + 1.
  if (auto *workspaceService = m_services.get<WorkspaceCoreService>()) {
    auto *bufferService = m_services.get<BufferService>();
    const auto workspaces = workspaceService->listWorkspaces();
    for (const auto &wsValue : workspaces) {
      const auto wsObj = wsValue.toObject();
      const auto wsId = wsObj.value(QStringLiteral("id")).toString();
      if (wsId.isEmpty()) {
        continue;
      }

      auto wsName = wsObj.value(QStringLiteral("name")).toString();
      if (wsName.isEmpty()) {
        wsName = wsId;
      }

      m_sourceCombo->addItem(tr("Workspace: %1").arg(wsName),
                             static_cast<int>(ExportSource::Workspace));
      const int idx = m_sourceCombo->count() - 1;
      m_sourceCombo->setItemData(idx, wsId, Qt::UserRole + 1);

      // Grey out a workspace that resolves to zero exportable buffers (empty, or
      // only stale/virtual vx:// buffers). Mirrors ExportController::collectWorkspaceFiles.
      if (!workspaceHasExportableBuffers(bufferService, wsObj)) {
        auto *stdModel = qobject_cast<QStandardItemModel *>(m_sourceCombo->model());
        if (stdModel) {
          if (auto *stdItem = stdModel->item(idx)) {
            stdItem->setEnabled(false);
          }
        }
        m_sourceCombo->setItemData(idx, tr("Workspace has no exportable buffers"), Qt::ToolTipRole);
      }
    }
  }

  m_formatCombo = WidgetsFactory::createComboBox(optionsGroupBox);
  m_formatCombo->setObjectName(QLatin1String(kFormatComboName));

  commonLayout->addWidget(new QLabel(tr("Source"), optionsGroupBox), 0, 0);
  commonLayout->addWidget(m_sourceCombo, 0, 1);
  commonLayout->addWidget(new QLabel(tr("Format"), optionsGroupBox), 0, 2);
  commonLayout->addWidget(m_formatCombo, 0, 3, 1, 2);

  // Row 1: Output directory.
  m_outputDirInput = new LocationInputWithBrowseButton(optionsGroupBox, getDefaultOutputDir());
  m_outputDirInput->setObjectName(QLatin1String(kOutputDirInputName));
  m_outputDirInput->setBrowseType(LocationInputWithBrowseButton::Folder,
                                  tr("Select Export Output Directory"));
  commonLayout->addWidget(new QLabel(tr("Output directory"), optionsGroupBox), 1, 0);
  commonLayout->addWidget(m_outputDirInput, 1, 1, 1, 4);

  // Row 2: Rendering style + Syntax style + Follow Theme.
  auto *themeService = m_services.get<ThemeService>();
  const auto webStyles = themeService->getWebStyles();
  const auto syntaxStyles = vte::SyntaxHighlighting::themes();

  m_renderingStyleCombo = WidgetsFactory::createComboBox(optionsGroupBox);
  m_renderingStyleCombo->setObjectName(QLatin1String(kRenderingStyleComboName));
  m_syntaxStyleCombo = WidgetsFactory::createComboBox(optionsGroupBox);
  m_syntaxStyleCombo->setObjectName(QLatin1String(kSyntaxStyleComboName));
  for (const auto &style : webStyles) {
    m_renderingStyleCombo->addItem(style.first, style.second);
  }
  m_syntaxStyleCombo->addItem(tr("Follow current Markdown syntax theme"), QString());
  for (const auto &style : syntaxStyles) {
    m_syntaxStyleCombo->addItem(style.first, style.second);
  }

  m_renderingStyleLabel = new QLabel(tr("Rendering style"), optionsGroupBox);
  m_renderingStyleLabel->setObjectName(QLatin1String(kRenderingStyleLabelName));
  commonLayout->addWidget(m_renderingStyleLabel, 2, 0);
  commonLayout->addWidget(m_renderingStyleCombo, 2, 1);
  m_syntaxStyleLabel = new QLabel(tr("Syntax theme"), optionsGroupBox);
  m_syntaxStyleLabel->setObjectName(QLatin1String(kSyntaxStyleLabelName));
  commonLayout->addWidget(m_syntaxStyleLabel, 2, 2);
  commonLayout->addWidget(m_syntaxStyleCombo, 2, 3);

  auto *followThemeButton = new QToolButton(optionsGroupBox);
  m_followThemeButton = followThemeButton;
  followThemeButton->setObjectName(QLatin1String(kFollowThemeButtonName));
  followThemeButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
  followThemeButton->setIcon(
      IconUtils::fetchIcon(themeService->getIconFile(QStringLiteral("palette.svg"))));
  followThemeButton->setToolTip(tr("Follow Theme"));
  followThemeButton->setAccessibleName(tr("Follow Theme"));
  commonLayout->addWidget(followThemeButton, 2, 4);
  connect(followThemeButton, &QToolButton::clicked, this, &ExportDialog2::followTheme);

  // Row 3: Checkboxes.
  m_transparentBgCheck =
      WidgetsFactory::createCheckBox(tr("Use transparent background"), optionsGroupBox);
  m_transparentBgCheck->setObjectName(QLatin1String(kTransparentBgCheckName));
  m_recursiveCheck = WidgetsFactory::createCheckBox(tr("Process sub-folders"), optionsGroupBox);
  m_recursiveCheck->setObjectName(QLatin1String(kRecursiveCheckName));
  commonLayout->addWidget(m_transparentBgCheck, 3, 0, 1, 2);
  commonLayout->addWidget(m_recursiveCheck, 3, 2, 1, 3);
  m_exportAttachmentsCheck =
      WidgetsFactory::createCheckBox(tr("Export attachments"), optionsGroupBox);
  m_exportAttachmentsCheck->setObjectName(QLatin1String(kExportAttachmentsCheckName));
  commonLayout->addWidget(m_exportAttachmentsCheck, 4, 0, 1, 5);

  mainLayout->addWidget(optionsGroupBox);

  // Middle: format-specific stacked pages in a group box.
  auto *stackedScrollWidget = new StackedScrollWidget(mainWidget);
  m_stackedLayout = stackedScrollWidget->stackedLayout();

  // Native and projected source formats share a page, independently of combo order.
  m_sourcePage = new QWidget(stackedScrollWidget);
  m_sourcePage->setObjectName(QLatin1String(kSourceOptionsPageName));
  m_stackedLayout->addWidget(m_sourcePage);

  // HTML page.
  {
    auto *page = new QWidget(stackedScrollWidget);
    m_htmlPage = page;
    page->setObjectName(QLatin1String(kHtmlOptionsPageName));
    auto *layout = WidgetsFactory::createFormLayout(page);
    m_htmlLayout = layout;
    layout->setContentsMargins(0, 0, 0, 0);

    m_embedStylesCheck = WidgetsFactory::createCheckBox(tr("Embed styles"), page);
    m_embedStylesCheck->setObjectName(QLatin1String(kEmbedStylesCheckName));
    layout->addRow(m_embedStylesCheck);

    m_embedImagesCheck = WidgetsFactory::createCheckBox(tr("Embed images"), page);
    m_embedImagesCheck->setObjectName(QLatin1String(kEmbedImagesCheckName));
    layout->addRow(m_embedImagesCheck);

    m_completePageCheck =
        WidgetsFactory::createCheckBox(tr("Complete page (pack all resources)"), page);
    m_completePageCheck->setObjectName(QLatin1String(kCompletePageCheckName));
    m_completePageCheck->setToolTip(
        tr("Copy referenced resources next to the exported file (or embed them when "
           "Embed images is checked), so the page renders standalone"));
    layout->addRow(m_completePageCheck);
    connect(m_completePageCheck, &QCheckBox::stateChanged, this,
            [this](int p_state) { m_embedImagesCheck->setEnabled(p_state == Qt::Checked); });

    m_addOutlinePanelCheck = WidgetsFactory::createCheckBox(tr("Add outline panel"), page);
    m_addOutlinePanelCheck->setObjectName(QLatin1String(kAddOutlinePanelCheckName));
    layout->addRow(m_addOutlinePanelCheck);

    m_useMimeHtmlFormatCheck = WidgetsFactory::createCheckBox(tr("MIME HTML format"), page);
    m_useMimeHtmlFormatCheck->setObjectName(QLatin1String(kUseMimeHtmlFormatCheckName));
    // MIME HTML format is not yet supported by WebViewExporter.
    m_useMimeHtmlFormatCheck->setChecked(false);
    m_useMimeHtmlFormatCheck->setEnabled(false);
    m_useMimeHtmlFormatCheck->setVisible(false);
    layout->addRow(m_useMimeHtmlFormatCheck);
    connect(m_useMimeHtmlFormatCheck, &QCheckBox::stateChanged, this, [this](int p_state) {
      const bool checked = p_state == Qt::Checked;
      m_embedStylesCheck->setEnabled(!checked);
      m_completePageCheck->setEnabled(!checked);
    });

    m_scrollableCheck = WidgetsFactory::createCheckBox(tr("Scrollable page"), page);
    m_scrollableCheck->setObjectName(QLatin1String(kScrollableCheckName));
    layout->addRow(m_scrollableCheck);

    m_stackedLayout->addWidget(page);
  }

  // PDF page.
  {
    auto *page = new QWidget(stackedScrollWidget);
    m_pdfPage = page;
    page->setObjectName(QLatin1String(kPdfOptionsPageName));
    auto *layout = WidgetsFactory::createFormLayout(page);
    m_pdfLayout = layout;
    layout->setContentsMargins(0, 0, 0, 0);

    m_pageLayoutBtn = new QPushButton(tr("Settings"), page);
    m_pageLayoutBtn->setObjectName(QLatin1String(kPageLayoutButtonName));
    layout->addRow(tr("Page layout"), m_pageLayoutBtn);
    connect(m_pageLayoutBtn, &QPushButton::clicked, this, [this]() {
      QPrinter printer;
      if (m_pageLayout) {
        printer.setPageLayout(*m_pageLayout);
      }

      QPageSetupDialog dlg(&printer, this);
      if (dlg.exec() != QDialog::Accepted) {
        return;
      }

      if (!m_pageLayout) {
        m_pageLayout.reset(new QPageLayout(printer.pageLayout()));
      }

      m_pageLayout->setUnits(QPageLayout::Millimeter);
      m_pageLayout->setPageSize(printer.pageLayout().pageSize());
      m_pageLayout->setMargins(printer.pageLayout().margins(QPageLayout::Millimeter));
      m_pageLayout->setOrientation(printer.pageLayout().orientation());
      updatePageLayoutButtonLabel();
    });

    m_addTableOfContentsCheck = WidgetsFactory::createCheckBox(tr("Add table of contents"), page);
    m_addTableOfContentsCheck->setObjectName(QLatin1String(kAddTableOfContentsCheckName));
    layout->addRow(m_addTableOfContentsCheck);

    m_useWkhtmltopdfCheck =
        WidgetsFactory::createCheckBox(tr("Use wkhtmltopdf (outline supported)"), page);
    m_useWkhtmltopdfCheck->setObjectName(QLatin1String(kUseWkhtmltopdfCheckName));
    layout->addRow(m_useWkhtmltopdfCheck);

#ifdef Q_OS_WIN
    m_wkhtmltopdfExePathRow = new QWidget(page);
    m_wkhtmltopdfExePathRow->setObjectName(QLatin1String(kWkhtmltopdfExePathRowName));
    auto *wkhtmltopdfPathLayout = new QHBoxLayout(m_wkhtmltopdfExePathRow);
    wkhtmltopdfPathLayout->setContentsMargins(0, 0, 0, 0);
    m_wkhtmltopdfExePathEdit = WidgetsFactory::createLineEdit(m_wkhtmltopdfExePathRow);
    m_wkhtmltopdfExePathEdit->setObjectName(QLatin1String(kWkhtmltopdfExePathEditName));
    wkhtmltopdfPathLayout->addWidget(m_wkhtmltopdfExePathEdit, 1);
    m_downloadWkhtmltopdfBtn = new QPushButton(tr("Download"), m_wkhtmltopdfExePathRow);
    m_downloadWkhtmltopdfBtn->setObjectName(QLatin1String(kDownloadWkhtmltopdfButtonName));
    m_downloadWkhtmltopdfBtn->setToolTip(tr("Download and extract wkhtmltopdf next to VNote"));
    wkhtmltopdfPathLayout->addWidget(m_downloadWkhtmltopdfBtn);
    connect(m_downloadWkhtmltopdfBtn, &QPushButton::clicked, this,
            [this]() { m_controller->downloadWkhtmltopdf(); });
    connect(m_wkhtmltopdfExePathEdit, &QLineEdit::textChanged, this,
            [this](const QString &) { updatePdfWidgetsByWkhtmltopdf(); });
    layout->addRow(tr("Wkhtmltopdf path"), m_wkhtmltopdfExePathRow);
    if (auto *pathLabel = qobject_cast<QLabel *>(layout->labelForField(m_wkhtmltopdfExePathRow))) {
      pathLabel->setBuddy(m_wkhtmltopdfExePathEdit);
    }
#else
    m_wkhtmltopdfExePathEdit = WidgetsFactory::createLineEdit(page);
    m_wkhtmltopdfExePathEdit->setObjectName(QLatin1String(kWkhtmltopdfExePathEditName));
    layout->addRow(tr("Wkhtmltopdf path"), m_wkhtmltopdfExePathEdit);
#endif

    m_wkhtmltopdfArgsEdit = WidgetsFactory::createLineEdit(page);
    m_wkhtmltopdfArgsEdit->setObjectName(QLatin1String(kWkhtmltopdfArgsEditName));
    layout->addRow(tr("Wkhtmltopdf arguments"), m_wkhtmltopdfArgsEdit);

    m_pdfHeaderLeftEdit = WidgetsFactory::createLineEdit(page);
    m_pdfHeaderLeftEdit->setObjectName(QLatin1String(kPdfHeaderLeftName));
    layout->addRow(tr("Header left"), m_pdfHeaderLeftEdit);

    m_pdfHeaderCenterEdit = WidgetsFactory::createLineEdit(page);
    m_pdfHeaderCenterEdit->setObjectName(QLatin1String(kPdfHeaderCenterName));
    layout->addRow(tr("Header center"), m_pdfHeaderCenterEdit);

    m_pdfHeaderRightEdit = WidgetsFactory::createLineEdit(page);
    m_pdfHeaderRightEdit->setObjectName(QLatin1String(kPdfHeaderRightName));
    layout->addRow(tr("Header right"), m_pdfHeaderRightEdit);

    m_pdfFooterLeftEdit = WidgetsFactory::createLineEdit(page);
    m_pdfFooterLeftEdit->setObjectName(QLatin1String(kPdfFooterLeftName));
    layout->addRow(tr("Footer left"), m_pdfFooterLeftEdit);

    m_pdfFooterCenterEdit = WidgetsFactory::createLineEdit(page);
    m_pdfFooterCenterEdit->setObjectName(QLatin1String(kPdfFooterCenterName));
    layout->addRow(tr("Footer center"), m_pdfFooterCenterEdit);

    m_pdfFooterRightEdit = WidgetsFactory::createLineEdit(page);
    m_pdfFooterRightEdit->setObjectName(QLatin1String(kPdfFooterRightName));
    m_pdfFooterRightEdit->setToolTip(
        tr("Supports placeholders such as [page], [title] and [date]"));
    layout->addRow(tr("Footer right"), m_pdfFooterRightEdit);

    m_pdfAllInOneCheck = WidgetsFactory::createCheckBox(tr("All-in-one"), page);
    m_pdfAllInOneCheck->setObjectName(QLatin1String(kPdfAllInOneCheckName));
    m_pdfAllInOneCheck->setToolTip(tr("Export all source files into one file"));
    layout->addRow(m_pdfAllInOneCheck);

    // Keep the form labels in sync with the fields they name, otherwise a disabled field is
    // still introduced by a fully enabled label.
    m_wkhtmltopdfLabels.clear();
    for (auto *field :
#ifdef Q_OS_WIN
         {
           static_cast<QWidget *>(m_wkhtmltopdfExePathRow),
#else
         {static_cast<QWidget *>(m_wkhtmltopdfExePathEdit),
#endif
               static_cast<QWidget *>(m_wkhtmltopdfArgsEdit),
               static_cast<QWidget *>(m_pdfHeaderLeftEdit),
               static_cast<QWidget *>(m_pdfHeaderCenterEdit),
               static_cast<QWidget *>(m_pdfHeaderRightEdit),
               static_cast<QWidget *>(m_pdfFooterLeftEdit),
               static_cast<QWidget *>(m_pdfFooterCenterEdit),
               static_cast<QWidget *>(m_pdfFooterRightEdit)
         }) {
      if (auto *label = layout->labelForField(field)) {
        m_wkhtmltopdfLabels.append(label);
      }
    }

    connect(m_useWkhtmltopdfCheck, &QCheckBox::toggled, this,
            &ExportDialog2::updateOptionVisibility);

    m_stackedLayout->addWidget(page);
  }

  // Custom page.
  {
    auto *page = new QWidget(stackedScrollWidget);
    m_customPage = page;
    page->setObjectName(QLatin1String(kCustomOptionsPageName));
    auto *layout = WidgetsFactory::createFormLayout(page);
    m_customLayout = layout;
    layout->setContentsMargins(0, 0, 0, 0);

    auto *schemeLayout = new QHBoxLayout();
    m_customSchemeCombo = WidgetsFactory::createComboBox(page);
    m_customSchemeCombo->setObjectName(QLatin1String(kCustomSchemeComboName));
    schemeLayout->addWidget(m_customSchemeCombo, 1);

    // Single split button: clicking the body runs the default "New" action;
    // the dropdown menu holds "Duplicate" and "Delete".
    auto *schemeMenuBtn = new QToolButton(page);
    schemeMenuBtn->setObjectName(QLatin1String(kCustomSchemeMenuButtonName));
    schemeMenuBtn->setPopupMode(QToolButton::MenuButtonPopup);
    schemeMenuBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    auto *themeService = m_services.get<ThemeService>();
    auto *newSchemeAction =
        new QAction(IconUtils::fetchIcon(themeService->getIconFile(QStringLiteral("add.svg"))),
                    tr("New"), schemeMenuBtn);
    m_addSchemeAction = newSchemeAction;
    newSchemeAction->setObjectName(QLatin1String(kAddSchemeActionName));
    connect(newSchemeAction, &QAction::triggered, this, &ExportDialog2::addCustomScheme);
    schemeMenuBtn->setDefaultAction(newSchemeAction);

    auto *schemeMenu = new QMenu(schemeMenuBtn);
    auto *duplicateSchemeAction = schemeMenu->addAction(tr("Duplicate"));
    m_duplicateSchemeAction = duplicateSchemeAction;
    duplicateSchemeAction->setObjectName(QLatin1String(kDuplicateSchemeActionName));
    connect(duplicateSchemeAction, &QAction::triggered, this,
            &ExportDialog2::duplicateCustomScheme);
    m_deleteSchemeAction = schemeMenu->addAction(tr("Delete"));
    m_deleteSchemeAction->setObjectName(QLatin1String(kDeleteSchemeActionName));
    connect(m_deleteSchemeAction, &QAction::triggered, this, &ExportDialog2::removeCustomScheme);
    schemeMenuBtn->setMenu(schemeMenu);

    schemeLayout->addWidget(schemeMenuBtn);

    layout->addRow(tr("Scheme"), schemeLayout);

    m_targetSuffixEdit = WidgetsFactory::createLineEdit(page);
    m_targetSuffixEdit->setObjectName(QLatin1String(kTargetSuffixEditName));
    layout->addRow(tr("Target suffix"), m_targetSuffixEdit);

    m_resourceSeparatorEdit = WidgetsFactory::createLineEdit(page);
    m_resourceSeparatorEdit->setObjectName(QLatin1String(kResourceSeparatorEditName));
    layout->addRow(tr("Resource path separator"), m_resourceSeparatorEdit);

    m_useHtmlInputCheck = WidgetsFactory::createCheckBox(tr("Use HTML input"), page);
    m_useHtmlInputCheck->setObjectName(QLatin1String(kUseHtmlInputCheckName));
    m_useHtmlInputCheck->setToolTip(
        tr("Pass original files from disk to the command; enable HTML input to render the "
           "current buffer snapshot"));
    layout->addRow(m_useHtmlInputCheck);

    m_customAllInOneCheck = WidgetsFactory::createCheckBox(tr("All-in-one"), page);
    m_customAllInOneCheck->setObjectName(QLatin1String(kCustomAllInOneCheckName));
    m_customAllInOneCheck->setToolTip(tr("Export all source files into one file"));
    layout->addRow(m_customAllInOneCheck);

    m_targetScrollableCheck = WidgetsFactory::createCheckBox(tr("Target page scrollable"), page);
    m_targetScrollableCheck->setObjectName(QLatin1String(kTargetScrollableCheckName));
    layout->addRow(m_targetScrollableCheck);

    m_customCommandEdit = WidgetsFactory::createPlainTextEdit(page);
    m_customCommandEdit->setObjectName(QLatin1String(kCustomCommandEditName));
    m_customCommandEdit->setMaximumHeight(m_customCommandEdit->minimumSizeHint().height());
    layout->addRow(tr("Command"), m_customCommandEdit);

    connect(m_customSchemeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &ExportDialog2::onCustomSchemeChanged);

    m_stackedLayout->addWidget(page);
  }

  m_formatGroupBox = new QGroupBox(mainWidget);
  m_formatGroupBox->setObjectName(QLatin1String(kFormatGroupBoxName));
  auto *groupBoxLayout = new QVBoxLayout(m_formatGroupBox);
  groupBoxLayout->setContentsMargins(0, 0, 0, 0);
  m_nativeFormatInfo = new QLabel(m_formatGroupBox);
  m_nativeFormatInfo->setObjectName(QLatin1String(kNativeFormatInfoName));
  m_nativeFormatInfo->setWordWrap(true);
  groupBoxLayout->addWidget(m_nativeFormatInfo);
  m_mixedFormatInfo =
      new QLabel(tr("Some options apply only to compatible source types."), m_formatGroupBox);
  m_mixedFormatInfo->setObjectName(QLatin1String(kMixedFormatInfoName));
  m_mixedFormatInfo->setWordWrap(true);
  groupBoxLayout->addWidget(m_mixedFormatInfo);

#ifdef Q_OS_WIN
  m_downloadPandocRow = new QWidget(m_formatGroupBox);
  m_downloadPandocRow->setObjectName(QLatin1String(kDownloadPandocRowName));
  auto *pandocLayout = new QHBoxLayout(m_downloadPandocRow);
  pandocLayout->setContentsMargins(0, 0, 0, 0);
  m_downloadPandocBtn = new QPushButton(tr("Download Pandoc"), m_downloadPandocRow);
  m_downloadPandocBtn->setObjectName(QLatin1String(kDownloadPandocButtonName));
  m_downloadPandocBtn->setToolTip(tr("Download and extract Pandoc next to VNote"));
  pandocLayout->addWidget(m_downloadPandocBtn);
  pandocLayout->addStretch();
  groupBoxLayout->addWidget(m_downloadPandocRow);
  connect(m_downloadPandocBtn, &QPushButton::clicked, this,
          [this]() { m_controller->downloadPandoc(); });
#endif

  m_customStylesRow = new QWidget(m_formatGroupBox);
  auto *styleLayout = new QHBoxLayout(m_customStylesRow);
  styleLayout->setContentsMargins(0, 0, 0, 0);
  m_applyCustomizedStylesCheck =
      WidgetsFactory::createCheckBox(tr("Apply custom styles"), m_customStylesRow);
  m_applyCustomizedStylesCheck->setObjectName(QLatin1String(kApplyCustomizedStylesCheckName));
  const auto styleTip = tr("Save export.css before exporting. These styles apply to HTML and "
                           "HTML inputs for PDF and Custom exports, not native Typst PDF");
  m_applyCustomizedStylesCheck->setToolTip(styleTip);
  styleLayout->addWidget(m_applyCustomizedStylesCheck);
  m_editExportStyleButton = new QPushButton(tr("Edit"), m_customStylesRow);
  m_editExportStyleButton->setObjectName(QLatin1String(kEditExportStyleButtonName));
  m_editExportStyleButton->setToolTip(styleTip);
  styleLayout->addWidget(m_editExportStyleButton);
  styleLayout->addStretch();
  groupBoxLayout->addWidget(m_customStylesRow);
  connect(m_applyCustomizedStylesCheck, &QCheckBox::toggled, this,
          [this](bool p_checked) { m_applyCustomizedStyles = p_checked; });
  connect(m_editExportStyleButton, &QPushButton::clicked, this, &ExportDialog2::editExportStyle);

  groupBoxLayout->addWidget(stackedScrollWidget);
  mainLayout->addWidget(m_formatGroupBox);

  // Bottom: progress + log.
  m_progressBar = new QProgressBar(mainWidget);
  m_progressBar->setObjectName(QLatin1String(kProgressBarName));
  m_progressBar->hide();
  m_progressBar->setRange(0, 0);
  mainLayout->addWidget(m_progressBar);

  m_logEdit = WidgetsFactory::createPlainTextConsole(mainWidget);
  m_logEdit->setObjectName(QLatin1String(kLogEditName));
  m_logEdit->setReadOnly(true);
  m_logEdit->setMaximumHeight(m_logEdit->minimumSizeHint().height());
  mainLayout->addWidget(m_logEdit);

  setCentralWidget(mainWidget);

  // Bottom buttons.
  setDialogButtonBox(QDialogButtonBox::Cancel);
  auto *box = getDialogButtonBox();

  m_exportBtn = box->addButton(tr("Export"), QDialogButtonBox::ActionRole);
  m_exportBtn->setObjectName(QLatin1String(kExportButtonName));
  connect(m_exportBtn, &QPushButton::clicked, this, &ExportDialog2::onExportClicked);

  m_openOutputDirBtn = box->addButton(tr("Open Output Dir"), QDialogButtonBox::ActionRole);
  m_openOutputDirBtn->setObjectName(QLatin1String(kOpenOutputDirButtonName));
  connect(m_openOutputDirBtn, &QPushButton::clicked, this, [this]() {
    const auto dir = m_outputDirInput->text();
    if (!dir.isEmpty()) {
      QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    }
  });

  m_cancelBtn = box->button(QDialogButtonBox::Cancel);
  m_cancelBtn->setObjectName(QLatin1String(kCancelButtonName));
  connect(m_cancelBtn, &QPushButton::clicked, this, [this]() {
    if (m_exporting || m_controller->isExporting()) {
      m_controller->stop();
    } else {
      close();
    }
  });

  connect(m_sourceCombo, &QComboBox::currentIndexChanged, this,
          &ExportDialog2::updateSourceCapabilities);
  connect(m_recursiveCheck, &QCheckBox::toggled, this, &ExportDialog2::updateSourceCapabilities);
  connect(m_formatCombo, &QComboBox::currentIndexChanged, this, [this](int p_index) {
    if (p_index >= 0) {
      m_targetFormat = static_cast<ExportFormat>(m_formatCombo->itemData(p_index).toInt());
    }
    updateOptionVisibility();
  });

  // Save edits before changing schemes without writing partially restored fields back.
  const auto customFieldsChanged = [this]() {
    saveCurrentCustomScheme();
    updateOptionVisibility();
  };
  connect(m_targetSuffixEdit, &QLineEdit::textChanged, this, customFieldsChanged);
  connect(m_resourceSeparatorEdit, &QLineEdit::textChanged, this, customFieldsChanged);
  connect(m_useHtmlInputCheck, &QCheckBox::toggled, this, customFieldsChanged);
  connect(m_customAllInOneCheck, &QCheckBox::toggled, this, customFieldsChanged);
  connect(m_targetScrollableCheck, &QCheckBox::toggled, this, customFieldsChanged);
  connect(m_customCommandEdit, &QPlainTextEdit::textChanged, this, customFieldsChanged);

  setWindowTitle(tr("Export"));
}

void ExportDialog2::loadConfig() {
  const QSignalBlocker sourceBlocker(m_sourceCombo);
  const QSignalBlocker recursiveBlocker(m_recursiveCheck);
  auto *cfg = m_services.get<ConfigMgr2>();
  const auto option = cfg->getSessionConfig().getExportOption();
  m_customOptions = cfg->getSessionConfig().getCustomExportOptions();

  // Prepend read-only built-in schemes, skipping any whose name collides with a
  // loaded user scheme (user scheme wins / clone-to-edit upgrade path). Built-ins
  // live in m_customOptions at runtime so export can resolve them, but they are
  // filtered out again in saveConfig() so they are never persisted.
  ExportCustomOption::seedBuiltins(m_customOptions);

  refreshCustomSchemes(option.m_customExport);
  restoreFields(option);
#ifdef Q_OS_WIN
  const auto downloadedPath = m_controller->takePendingDownloadedWkhtmltopdfPath();
  if (!downloadedPath.isEmpty() && QFileInfo(downloadedPath).isFile()) {
    m_wkhtmltopdfExePathEdit->setText(downloadedPath);
  }
#endif

  const int presetIdx = m_sourceCombo->findData(static_cast<int>(m_context.presetSource));
  if (presetIdx >= 0 && m_sourceCombo->model()
                            ->flags(m_sourceCombo->model()->index(presetIdx, 0))
                            .testFlag(Qt::ItemIsEnabled)) {
    m_sourceCombo->setCurrentIndex(presetIdx);
  }
  updateSourceCapabilities();
}

void ExportDialog2::saveConfig() {
  // Workspace is an ephemeral source: it must never be persisted as the default.
  // Strip it (and its runtime-only workspace id) before writing to session config
  // so reopening the dialog in the same process never restores a workspace source.
  ExportOption option = collectFields();
  if (option.m_source == ExportSource::Workspace) {
    option.m_source = ExportSource::CurrentBuffer;
    option.m_workspaceId.clear();
  }
  m_services.get<ConfigMgr2>()->getSessionConfig().setExportOption(option);

  // Never persist built-in schemes; they are re-seeded from code on load.
  m_services.get<ConfigMgr2>()->getSessionConfig().setCustomExportOptions(
      ExportCustomOption::withoutBuiltins(m_customOptions));
}

void ExportDialog2::restoreFields(const ExportOption &p_option) {
  int idx = m_sourceCombo->findData(static_cast<int>(p_option.m_source));
  if (idx >= 0 && m_sourceCombo->model()
                      ->flags(m_sourceCombo->model()->index(idx, 0))
                      .testFlag(Qt::ItemIsEnabled)) {
    m_sourceCombo->setCurrentIndex(idx);
  }

  m_targetFormat = p_option.m_targetFormat;

  m_outputDirInput->setText(p_option.m_outputDir.isEmpty() ? getDefaultOutputDir()
                                                           : p_option.m_outputDir);
  m_transparentBgCheck->setChecked(p_option.m_useTransparentBg);
  m_recursiveCheck->setChecked(p_option.m_recursive);
  m_exportAttachmentsCheck->setChecked(p_option.m_exportAttachments);

  auto *themeService = m_services.get<ThemeService>();

  idx = m_renderingStyleCombo->findData(p_option.m_renderingStyleFile);
  if (idx < 0) {
    // Persisted value not available (e.g. stale/removed). Fall back to the current theme's
    // web.css so the combo defaults to a sensible, matching rendering style.
    idx = m_renderingStyleCombo->findData(themeService->getFile(Theme::File::WebStyleSheet));
  }
  m_renderingStyleCombo->setCurrentIndex(idx >= 0 ? idx : 0);

  idx = m_syntaxStyleCombo->findData(p_option.m_syntaxHighlightTheme);
  if (idx < 0) {
    // Keep an unavailable explicit choice visible and let export diagnose/default it.
    m_syntaxStyleCombo->addItem(tr("Unavailable theme: %1").arg(p_option.m_syntaxHighlightTheme),
                                p_option.m_syntaxHighlightTheme);
    idx = m_syntaxStyleCombo->count() - 1;
  }
  m_syntaxStyleCombo->setCurrentIndex(idx);

  restoreHtmlFields(p_option.m_htmlOption);
  restorePdfFields(p_option.m_pdfOption);

  const int customIdx = findCustomOption(m_customOptions, p_option.m_customExport);
  if (customIdx >= 0) {
    m_customSchemeCombo->setCurrentIndex(customIdx);
  } else {
    onCustomSchemeChanged(m_customSchemeCombo->currentIndex());
  }
}

ExportOption ExportDialog2::collectFields() {
  ExportOption option;
  option.m_source = static_cast<ExportSource>(m_sourceCombo->currentData().toInt());
  if (option.m_source == ExportSource::Workspace) {
    option.m_workspaceId = m_sourceCombo->currentData(Qt::UserRole + 1).toString();
  }
  option.m_targetFormat = m_targetFormat;
  option.m_outputDir = m_outputDirInput->text();
  option.m_useTransparentBg = m_transparentBgCheck->isChecked();
  option.m_recursive = m_recursiveCheck->isChecked();
  option.m_exportAttachments = m_exportAttachmentsCheck->isChecked();
  option.m_renderingStyleFile = m_renderingStyleCombo->currentData().toString();
  option.m_syntaxHighlightTheme = m_syntaxStyleCombo->currentData().toString();

  saveHtmlFields(option.m_htmlOption);
  savePdfFields(option.m_pdfOption);

  saveCurrentCustomScheme();
  option.m_customExport = m_customSchemeCombo->currentData().toString();
  const int customIdx = findCustomOption(m_customOptions, option.m_customExport);
  if (customIdx >= 0) {
    option.m_customOption = &m_customOptions[customIdx];
  }

  return option;
}

void ExportDialog2::restoreHtmlFields(const ExportHtmlOption &p_option) {
  const QSignalBlocker blocker(m_applyCustomizedStylesCheck);
  m_applyCustomizedStyles = p_option.m_applyCustomizedStyles;
  m_applyCustomizedStylesCheck->setChecked(m_applyCustomizedStyles.value_or(false));
  m_embedStylesCheck->setChecked(p_option.m_embedStyles);
  m_embedImagesCheck->setChecked(p_option.m_embedImages);
  m_completePageCheck->setChecked(p_option.m_completePage);
  m_addOutlinePanelCheck->setChecked(p_option.m_addOutlinePanel);
  m_useMimeHtmlFormatCheck->setChecked(false);
  m_scrollableCheck->setChecked(p_option.m_scrollable);
}

void ExportDialog2::saveHtmlFields(ExportHtmlOption &p_option) const {
  p_option.m_applyCustomizedStyles = m_applyCustomizedStyles;
  p_option.m_embedStyles = m_embedStylesCheck->isChecked();
  p_option.m_embedImages = m_embedImagesCheck->isChecked();
  p_option.m_completePage = m_completePageCheck->isChecked();
  p_option.m_addOutlinePanel = m_addOutlinePanelCheck->isChecked();
  p_option.m_useMimeHtmlFormat = false;
  p_option.m_scrollable = m_scrollableCheck->isChecked();
}

void ExportDialog2::editExportStyle() {
  auto *config = m_services.get<ConfigMgr2>();
  auto *buffers = m_services.get<BufferService>();
  if (!config || !buffers) {
    setInformationText(tr("The export stylesheet editor is unavailable."),
                       ScrollDialog::InformationLevel::Error);
    return;
  }
  QString error;
  const auto path = ExportStyleSheet::ensureUserFile(*config, &error);
  if (path.isEmpty()) {
    setInformationText(error, ScrollDialog::InformationLevel::Error);
    return;
  }
  // FileAfterOpen displays this external buffer without replacing the export snapshot.
  NodeIdentifier node;
  node.relativePath = QFileInfo(path).absoluteFilePath();
  if (!buffers->openBuffer(node, FileOpenSettings()).isValid()) {
    setInformationText(tr("Failed to open the export stylesheet: %1").arg(path),
                       ScrollDialog::InformationLevel::Error);
    return;
  }
  clearInformationText();
}

void ExportDialog2::restorePdfFields(const ExportPdfOption &p_option) {
  m_pageLayout = p_option.m_layout;
  updatePageLayoutButtonLabel();

  m_addTableOfContentsCheck->setChecked(p_option.m_addTableOfContents);
  m_useWkhtmltopdfCheck->setChecked(p_option.m_useWkhtmltopdf);
  m_wkhtmltopdfExePathEdit->setText(p_option.m_wkhtmltopdfExePath);
  m_wkhtmltopdfArgsEdit->setText(p_option.m_wkhtmltopdfArgs);
  m_pdfHeaderLeftEdit->setText(p_option.m_headerLeft);
  m_pdfHeaderCenterEdit->setText(p_option.m_headerCenter);
  m_pdfHeaderRightEdit->setText(p_option.m_headerRight);
  m_pdfFooterLeftEdit->setText(p_option.m_footerLeft);
  m_pdfFooterCenterEdit->setText(p_option.m_footerCenter);
  m_pdfFooterRightEdit->setText(p_option.m_footerRight);
  m_pdfAllInOneCheck->setChecked(p_option.m_allInOne);

  updatePdfWidgetsByWkhtmltopdf();
}

void ExportDialog2::savePdfFields(ExportPdfOption &p_option) const {
  p_option.m_layout = m_pageLayout;
  p_option.m_addTableOfContents = m_addTableOfContentsCheck->isChecked();
  p_option.m_useWkhtmltopdf = m_useWkhtmltopdfCheck->isChecked();
  p_option.m_wkhtmltopdfExePath = m_wkhtmltopdfExePathEdit->text();
  p_option.m_wkhtmltopdfArgs = m_wkhtmltopdfArgsEdit->text();
  p_option.m_headerLeft = m_pdfHeaderLeftEdit->text();
  p_option.m_headerCenter = m_pdfHeaderCenterEdit->text();
  p_option.m_headerRight = m_pdfHeaderRightEdit->text();
  p_option.m_footerLeft = m_pdfFooterLeftEdit->text();
  p_option.m_footerCenter = m_pdfFooterCenterEdit->text();
  p_option.m_footerRight = m_pdfFooterRightEdit->text();
  p_option.m_allInOne = m_pdfAllInOneCheck->isChecked();
}

void ExportDialog2::refreshCustomSchemes(const QString &p_currentName) {
  const QSignalBlocker blocker(m_customSchemeCombo);
  m_customSchemeCombo->clear();
  for (const auto &opt : m_customOptions) {
    // Keep data = raw name so findCustomOption/collectFields still resolve; only
    // decorate the display text for built-ins.
    const QString display = opt.m_builtin ? opt.m_name + tr(" (built-in)") : opt.m_name;
    m_customSchemeCombo->addItem(display, opt.m_name);
  }

  int idx = findCustomOption(m_customOptions, p_currentName);
  if (idx < 0 && !m_customOptions.isEmpty()) {
    idx = 0;
  }

  m_customSchemeCombo->setCurrentIndex(idx);
  onCustomSchemeChanged(idx);
}

void ExportDialog2::onCustomSchemeChanged(int p_comboIdx) {
  const QSignalBlocker suffixBlocker(m_targetSuffixEdit);
  const QSignalBlocker separatorBlocker(m_resourceSeparatorEdit);
  const QSignalBlocker htmlBlocker(m_useHtmlInputCheck);
  const QSignalBlocker allInOneBlocker(m_customAllInOneCheck);
  const QSignalBlocker scrollableBlocker(m_targetScrollableCheck);
  const QSignalBlocker commandBlocker(m_customCommandEdit);
  const bool enabled = p_comboIdx >= 0;
  m_duplicateSchemeAction->setEnabled(enabled);
  m_targetSuffixEdit->setEnabled(enabled);
  m_resourceSeparatorEdit->setEnabled(enabled);
  m_useHtmlInputCheck->setEnabled(enabled);
  m_customAllInOneCheck->setEnabled(enabled);
  m_targetScrollableCheck->setEnabled(enabled);
  m_customCommandEdit->setEnabled(enabled);

  if (!enabled) {
    m_targetSuffixEdit->clear();
    m_resourceSeparatorEdit->clear();
    m_useHtmlInputCheck->setChecked(false);
    m_customAllInOneCheck->setChecked(false);
    m_targetScrollableCheck->setChecked(false);
    m_customCommandEdit->clear();
    m_deleteSchemeAction->setEnabled(false);
    updateOptionVisibility();
    return;
  }

  const auto &opt = m_customOptions[p_comboIdx];
  m_targetSuffixEdit->setText(opt.m_targetSuffix);
  m_resourceSeparatorEdit->setText(opt.m_resourcePathSeparator);
  m_useHtmlInputCheck->setChecked(opt.m_useHtmlInput);
  m_customAllInOneCheck->setChecked(opt.m_allInOne);
  m_targetScrollableCheck->setChecked(opt.m_targetPageScrollable);
  m_customCommandEdit->setPlainText(opt.m_command);

  // Built-in schemes are read-only; users clone them via "New" to customize.
  const bool builtin = opt.m_builtin;
  m_targetSuffixEdit->setReadOnly(builtin);
  m_resourceSeparatorEdit->setReadOnly(builtin);
  m_useHtmlInputCheck->setEnabled(!builtin);
  m_customAllInOneCheck->setEnabled(!builtin);
  m_targetScrollableCheck->setEnabled(!builtin);
  m_customCommandEdit->setReadOnly(builtin);
  if (m_deleteSchemeAction) {
    m_deleteSchemeAction->setEnabled(!builtin);
  }
  updateOptionVisibility();
}

void ExportDialog2::addCustomScheme() {
  saveCurrentCustomScheme();

  QString name;
  while (true) {
    name = QInputDialog::getText(this, tr("New Custom Export Scheme"), tr("Scheme name:"));
    if (name.isEmpty()) {
      return;
    }

    if (findCustomOption(m_customOptions, name) != -1) {
      setInformationText(tr("Name conflicts with existing scheme."),
                         ScrollDialog::InformationLevel::Warning);
      continue;
    }

    break;
  }

  // "New" creates a blank, editable user scheme with default fields.
  ExportCustomOption option;
  option.m_name = name;
  option.m_builtin = false;

  m_customOptions.append(option);
  refreshCustomSchemes(name);
}

void ExportDialog2::duplicateCustomScheme() {
  const int idx = m_customSchemeCombo->currentIndex();
  if (idx < 0) {
    return;
  }

  saveCurrentCustomScheme();

  // Suggest a unique default name derived from the source scheme.
  const QString baseName = m_customOptions[idx].m_name;
  QString suggested = tr("%1 (copy)").arg(baseName);
  for (int i = 2; findCustomOption(m_customOptions, suggested) != -1; ++i) {
    suggested = tr("%1 (copy %2)").arg(baseName).arg(i);
  }

  QString name;
  while (true) {
    name = QInputDialog::getText(this, tr("Duplicate Custom Export Scheme"), tr("Scheme name:"),
                                 QLineEdit::Normal, suggested);
    if (name.isEmpty()) {
      return;
    }

    if (findCustomOption(m_customOptions, name) != -1) {
      setInformationText(tr("Name conflicts with existing scheme."),
                         ScrollDialog::InformationLevel::Warning);
      continue;
    }

    break;
  }

  // Clone the current selection (built-in or user) into a new editable user scheme.
  ExportCustomOption option = m_customOptions[idx];
  option.m_name = name;
  option.m_builtin = false;

  m_customOptions.append(option);
  refreshCustomSchemes(name);
}

void ExportDialog2::removeCustomScheme() {
  const int idx = m_customSchemeCombo->currentIndex();
  if (idx < 0) {
    return;
  }

  // Built-in schemes cannot be removed.
  if (m_customOptions[idx].m_builtin) {
    return;
  }

  m_customOptions.remove(idx);
  refreshCustomSchemes();
}

void ExportDialog2::saveCurrentCustomScheme() {
  const int idx = m_customSchemeCombo->currentIndex();
  if (idx < 0) {
    return;
  }

  // Built-in schemes are read-only; never write the edit widgets back into them.
  if (m_customOptions[idx].m_builtin) {
    return;
  }

  auto &opt = m_customOptions[idx];
  opt.m_targetSuffix = m_targetSuffixEdit->text().trimmed();
  opt.m_resourcePathSeparator = m_resourceSeparatorEdit->text().trimmed();
  opt.m_useHtmlInput = m_useHtmlInputCheck->isChecked();
  opt.m_allInOne = m_customAllInOneCheck->isChecked();
  opt.m_targetPageScrollable = m_targetScrollableCheck->isChecked();
  opt.m_command = m_customCommandEdit->toPlainText().trimmed();
  const int lineIdx = opt.m_command.indexOf(QLatin1Char('\n'));
  if (lineIdx > -1) {
    opt.m_command = opt.m_command.left(lineIdx);
  }
}

void ExportDialog2::updatePageLayoutButtonLabel() {
  if (!m_pageLayout) {
    m_pageLayout.reset(new QPageLayout());
  }

  m_pageLayoutBtn->setText(QStringLiteral("%1, %2").arg(
      m_pageLayout->pageSize().name(),
      m_pageLayout->orientation() == QPageLayout::Portrait ? tr("Portrait") : tr("Landscape")));
}

QString ExportDialog2::getDefaultOutputDir() const {
  return ConfigMgr2::getDocumentOrHomePath() + QStringLiteral("/") + tr("vnote_exports");
}

void ExportDialog2::onExportClicked() {
  if (m_exporting || m_controller->isExporting() || m_formatCombo->currentIndex() < 0) {
    return;
  }

  clearInformationText();
  m_logEdit->clear();
  saveCurrentCustomScheme();

  // Scroll the log viewer into view so the user can sense the progress.
  ensureWidgetVisible(m_logEdit);

  auto option = collectFields();
  // Hidden preferences still persist; only this operation loses unsupported all-in-one.
  if (!m_pdfAllInOneAvailable) {
    option.m_pdfOption.m_allInOne = false;
  }
  updateUiOnExportState(true);
  m_controller->doExport(option, m_context);
}

void ExportDialog2::onExportFinished(const QStringList &p_outputFiles) {
  updateUiOnExportState(false);
  m_logEdit->appendPlainText(tr("Export finished: %1 file(s)").arg(p_outputFiles.size()));
}

void ExportDialog2::onProgressUpdated(int p_val, int p_maximum) {
  if (p_maximum < m_progressBar->value()) {
    m_progressBar->setValue(p_val);
    m_progressBar->setMaximum(p_maximum);
  } else {
    m_progressBar->setMaximum(p_maximum);
    m_progressBar->setValue(p_val);
  }
}

void ExportDialog2::onLogRequested(const QString &p_log) {
  m_logEdit->appendPlainText(QStringLiteral(">>> ") + p_log);
  m_logEdit->moveCursor(QTextCursor::End);
  QCoreApplication::sendPostedEvents();
}

void ExportDialog2::updatePdfWidgetsByWkhtmltopdf() {
  const bool enabled = m_useWkhtmltopdfCheck->isChecked();
  m_wkhtmltopdfExePathEdit->setEnabled(enabled);
#ifdef Q_OS_WIN
  if (m_downloadWkhtmltopdfBtn) {
    const bool pathEmpty = m_wkhtmltopdfExePathEdit->text().trimmed().isEmpty();
    m_downloadWkhtmltopdfBtn->setVisible(pathEmpty);
    m_downloadWkhtmltopdfBtn->setEnabled(enabled && !m_controller->isDownloadingUtil());
  }
#endif
  m_wkhtmltopdfArgsEdit->setEnabled(enabled);
  m_pdfHeaderLeftEdit->setEnabled(enabled);
  m_pdfHeaderCenterEdit->setEnabled(enabled);
  m_pdfHeaderRightEdit->setEnabled(enabled);
  m_pdfFooterLeftEdit->setEnabled(enabled);
  m_pdfFooterCenterEdit->setEnabled(enabled);
  m_pdfFooterRightEdit->setEnabled(enabled);
  m_pdfAllInOneCheck->setEnabled(enabled);
  for (auto *label : m_wkhtmltopdfLabels) {
    label->setEnabled(enabled);
  }
}

void ExportDialog2::updateSourceCapabilities() {
  if (m_exporting) {
    return;
  }

  ExportOption selection;
  selection.m_source = static_cast<ExportSource>(m_sourceCombo->currentData().toInt());
  selection.m_workspaceId = m_sourceCombo->currentData(Qt::UserRole + 1).toString();
  selection.m_recursive = m_recursiveCheck->isChecked();
  const auto fileTypes = m_controller->sourceFileTypes(selection, m_context);
  if (!m_applyCustomizedStyles.has_value()) {
    const QSignalBlocker blocker(m_applyCustomizedStylesCheck);
    m_applyCustomizedStylesCheck->setChecked(
        std::all_of(fileTypes.cbegin(), fileTypes.cend(), [](const QString &p_fileType) {
          return ExportHtmlOption::defaultApplyCustomizedStyles(p_fileType);
        }));
  }
  m_sourceCapabilities.clear();
  m_sourceCapabilities.reserve(fileTypes.size());
  for (const auto &fileType : fileTypes) {
    m_sourceCapabilities.append(m_rendererFactory.capabilities(fileType));
  }

  // Intersect in the first source's declared order without constructing renderers.
  const QSignalBlocker blocker(m_formatCombo);
  m_formatCombo->clear();
  if (!m_sourceCapabilities.isEmpty()) {
    for (const auto &target : m_sourceCapabilities.constFirst().targets) {
      const bool supported = std::all_of(
          m_sourceCapabilities.cbegin(), m_sourceCapabilities.cend(),
          [&target](const ExportCapabilities &p_capabilities) {
            return std::any_of(p_capabilities.targets.cbegin(), p_capabilities.targets.cend(),
                               [&target](const ExportTargetCapability &p_candidate) {
                                 return p_candidate.format == target.format;
                               });
          });
      if (supported) {
        m_formatCombo->addItem(formatText(target.format), static_cast<int>(target.format));
      }
    }
  }

  int index = m_formatCombo->findData(static_cast<int>(m_targetFormat));
  if (index < 0) {
    index = m_formatCombo->findData(static_cast<int>(ExportFormat::HTML));
  }
  if (index < 0 && m_formatCombo->count() > 0) {
    index = 0;
  }
  m_formatCombo->setCurrentIndex(index);
  if (index >= 0) {
    m_targetFormat = static_cast<ExportFormat>(m_formatCombo->currentData().toInt());
  }
  updateOptionVisibility();
}

void ExportDialog2::updateOptionVisibility() {
  if (m_exporting) {
    return;
  }

  const bool hasTarget = m_formatCombo->currentIndex() >= 0;
  const auto source = static_cast<ExportSource>(m_sourceCombo->currentData().toInt());
  const bool recursive =
      source == ExportSource::CurrentFolder || source == ExportSource::CurrentNotebook;
  const bool batch = recursive || source == ExportSource::Workspace;
  const bool custom = hasTarget && m_targetFormat == ExportFormat::Custom;
  const bool pdf = hasTarget && m_targetFormat == ExportFormat::PDF;
  const bool html = hasTarget && m_targetFormat == ExportFormat::HTML;

  ExportOptionGroups groups;
  ExportOptionGroups sharedGroups;
  bool first = true;
  bool anyHtmlPdf = false;
  bool allHtmlPdf = pdf && !m_sourceCapabilities.isEmpty();
  for (const auto &capabilities : std::as_const(m_sourceCapabilities)) {
    const auto target = std::find_if(capabilities.targets.cbegin(), capabilities.targets.cend(),
                                     [this](const ExportTargetCapability &p_target) {
                                       return p_target.format == m_targetFormat;
                                     });
    if (!hasTarget || target == capabilities.targets.cend()) {
      allHtmlPdf = false;
      continue;
    }
    groups |= target->options;
    sharedGroups = first ? target->options : sharedGroups & target->options;
    first = false;
    anyHtmlPdf = anyHtmlPdf || (pdf && target->pdfBackend == ExportPdfBackend::Html);
    allHtmlPdf = allHtmlPdf && target->pdfBackend == ExportPdfBackend::Html;
  }
  if (custom && !m_useHtmlInputCheck->isChecked()) {
    groups = {};
    sharedGroups = {};
  }

  const auto command = custom ? m_customCommandEdit->toPlainText() : QString();
  const bool renderingStyle =
      groups.testFlag(ExportOptionGroup::WebStyles) || command.contains(QLatin1String("%3"));
  const bool syntaxStyle =
      groups.testFlag(ExportOptionGroup::WebStyles) || command.contains(QLatin1String("%4"));
  m_renderingStyleCombo->setVisible(renderingStyle);
  m_renderingStyleLabel->setVisible(renderingStyle);
  m_syntaxStyleCombo->setVisible(syntaxStyle);
  m_syntaxStyleLabel->setVisible(syntaxStyle);
  m_followThemeButton->setVisible(renderingStyle || syntaxStyle);
  m_transparentBgCheck->setVisible(groups.testFlag(ExportOptionGroup::TransparentBackground));
  m_recursiveCheck->setVisible(recursive);

  const bool htmlOptions = html && groups.testFlag(ExportOptionGroup::Html);
  for (auto *field : {m_embedStylesCheck, m_embedImagesCheck, m_completePageCheck,
                      m_addOutlinePanelCheck, m_scrollableCheck}) {
    m_htmlLayout->setRowVisible(field, htmlOptions);
  }
  m_htmlLayout->setRowVisible(m_useMimeHtmlFormatCheck, false);
  m_embedImagesCheck->setEnabled(m_completePageCheck->isChecked());
  m_customStylesRow->setVisible(html || anyHtmlPdf || (custom && m_useHtmlInputCheck->isChecked()));
#ifdef Q_OS_WIN
  if (m_downloadPandocRow) {
    m_downloadPandocRow->setVisible(custom);
  }
  if (m_downloadPandocBtn) {
    m_downloadPandocBtn->setEnabled(!m_controller->isDownloadingUtil());
  }
#endif

  m_pdfLayout->setRowVisible(m_pageLayoutBtn, pdf && groups.testFlag(ExportOptionGroup::PdfLayout));
  m_pdfLayout->setRowVisible(m_addTableOfContentsCheck,
                             pdf && groups.testFlag(ExportOptionGroup::PdfToc));
  const bool wkhtmltopdf = pdf && groups.testFlag(ExportOptionGroup::Wkhtmltopdf);
  m_pdfLayout->setRowVisible(m_useWkhtmltopdfCheck, wkhtmltopdf);
  for (auto *field :
#ifdef Q_OS_WIN
       {
         static_cast<QWidget *>(m_wkhtmltopdfExePathRow),
#else
       {static_cast<QWidget *>(m_wkhtmltopdfExePathEdit),
#endif
             static_cast<QWidget *>(m_wkhtmltopdfArgsEdit),
             static_cast<QWidget *>(m_pdfHeaderLeftEdit),
             static_cast<QWidget *>(m_pdfHeaderCenterEdit),
             static_cast<QWidget *>(m_pdfHeaderRightEdit),
             static_cast<QWidget *>(m_pdfFooterLeftEdit),
             static_cast<QWidget *>(m_pdfFooterCenterEdit),
             static_cast<QWidget *>(m_pdfFooterRightEdit)
       }) {
    m_pdfLayout->setRowVisible(field, wkhtmltopdf);
  }
  m_pdfAllInOneAvailable = batch && allHtmlPdf && m_useWkhtmltopdfCheck->isChecked();
  m_pdfLayout->setRowVisible(m_pdfAllInOneCheck, m_pdfAllInOneAvailable);
  updatePdfWidgetsByWkhtmltopdf();

  m_customLayout->setRowVisible(m_customAllInOneCheck, custom && batch);
  m_customLayout->setRowVisible(m_targetScrollableCheck,
                                custom && m_useHtmlInputCheck->isChecked() &&
                                    groups.testFlag(ExportOptionGroup::CustomScrollable));

  QString nativeInfo;
  if (hasTarget) {
    switch (m_targetFormat) {
    case ExportFormat::Markdown:
    case ExportFormat::AsciiDoc:
    case ExportFormat::MindMap:
    case ExportFormat::Typst:
      m_stackedLayout->setCurrentWidget(m_sourcePage);
      nativeInfo = m_targetFormat == ExportFormat::Typst
                       ? tr("Relative internal images are copied. Imported sources and dynamic "
                            "image references are not bundled.")
                       : tr("Relative internal images are copied.");
      break;
    case ExportFormat::HTML:
      m_stackedLayout->setCurrentWidget(m_htmlPage);
      break;
    case ExportFormat::PDF:
      m_stackedLayout->setCurrentWidget(m_pdfPage);
      break;
    case ExportFormat::Custom:
      m_stackedLayout->setCurrentWidget(m_customPage);
      break;
    }
    m_formatGroupBox->setTitle(tr("%1 options").arg(m_formatCombo->currentText()));
  }
  m_nativeFormatInfo->setText(nativeInfo);
  m_nativeFormatInfo->setVisible(!nativeInfo.isEmpty());
  m_mixedFormatInfo->setVisible(groups != sharedGroups);
  m_formatGroupBox->setVisible(hasTarget);
  m_exportBtn->setEnabled(hasTarget);
}

void ExportDialog2::updateUiOnExportState(bool p_exporting) {
  m_exporting = p_exporting;
  m_exportBtn->setEnabled(!p_exporting && m_formatCombo->currentIndex() >= 0);
  // Disable parents, not individual fields: scheme read-only and transport-specific
  // child states must survive the event-loop-pumping export operation.
  m_optionsGroupBox->setEnabled(!p_exporting);
  m_formatGroupBox->setEnabled(!p_exporting);
  // Popup actions do not inherit their owning widgets' enabled state.
  const int schemeIndex = m_customSchemeCombo->currentIndex();
  m_addSchemeAction->setEnabled(!p_exporting);
  m_duplicateSchemeAction->setEnabled(!p_exporting && schemeIndex >= 0);
  m_deleteSchemeAction->setEnabled(!p_exporting && schemeIndex >= 0 &&
                                   !m_customOptions[schemeIndex].m_builtin);

  if (p_exporting) {
    m_progressBar->setMaximum(0);
    m_progressBar->show();
  } else {
    m_progressBar->hide();
    updateSourceCapabilities();
  }
}

void ExportDialog2::rejectedButtonClicked() {
  if (m_exporting || m_controller->isExporting()) {
    m_controller->stop();
    return;
  }

  Dialog::rejectedButtonClicked();
}
