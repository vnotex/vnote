#include "markdowneditor.h"

#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMimeDatabase>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QProgressDialog>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScrollBar>
#include <QShortcut>
#include <QTemporaryFile>
#include <QTextLayout>
#include <QTimer>

#include <algorithm>

#include <vtextedit/htmlimgscanner.h>
#include <vtextedit/markdowneditorconfig.h>
#include <vtextedit/markdownutils.h>
#include <vtextedit/previewdata.h>
#include <vtextedit/previewmgr.h>
#include <vtextedit/textblockdata.h>
#include <vtextedit/texteditutils.h>
#include <vtextedit/theme.h>
#include <vtextedit/vtextedit.h>

#include <widgets/dialogs/addtodotasksdialog.h>
#include <widgets/dialogs/imageinsertdialog.h>
#include <widgets/dialogs/imagesizedialog.h>
#include <widgets/dialogs/linkinsertdialog.h>
#include <widgets/dialogs/tableinsertdialog.h>
#include <widgets/editors/imagesizeedits.h>
#include <widgets/editors/imageuploadplaceholder.h>
#include <widgets/messageboxhelper.h>
#include <widgets/promoteattachmenthelper.h>

#include <widgets/dialogs/selectdialog.h>

#include <controllers/attachmentcontroller.h>
#include <controllers/imagehostcontroller.h>
#include <controllers/markdowneditorcontroller.h>
#include <core/clipboarddata.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/logging.h>
#include <core/markdowneditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/sessionconfig.h>
#include <gui/services/themeservice.h>
#include <gui/utils/imageutils.h>
#include <imagehost/imagehostpath.h>
#include <imagehost/imagehosttypes.h>
#include <net/networkutils.h>
#include <utils/clipboardutils.h>
#include <utils/fileutils2.h>
#include <utils/htmlutils.h>
#include <utils/imagedestinationrewriter.h>
#include <utils/markdownhtmlrenderer.h>
#include <utils/markdownlinkrewriter.h>
#include <utils/pathutils.h>
#include <utils/urlutils.h>
#include <utils/webutils.h>
#include <utils/widgetutils.h>

#include "../outlineprovider.h"
#include "imagelinklookup.h"
#include "linkinsertutils.h"
#include "markdowntablehelper.h"
#include "markdowntagcompleter.h"
#include "previewhelper.h"

using namespace vnotex;

namespace {
QPair<QString, QString> getSelectDialogShortcutColors(ServiceLocator &p_services) {
  auto *themeService = p_services.get<ThemeService>();
  return qMakePair(
      themeService->paletteColor(QStringLiteral("widgets#quickselector#item_icon#fg")),
      themeService->paletteColor(QStringLiteral("widgets#quickselector#item_icon#border")));
}

} // namespace

MarkdownEditor::Heading::Heading(const QString &p_name, int p_level, int p_blockNumber,
                                 const QString &p_anchor, int p_startPos, int p_endPos)
    : m_name(p_name), m_level(p_level), m_blockNumber(p_blockNumber), m_anchor(p_anchor),
      m_startPos(p_startPos), m_endPos(p_endPos) {}

MarkdownEditor::MarkdownEditor(ServiceLocator &p_services, const MarkdownEditorConfig &p_config,
                               const QSharedPointer<vte::MarkdownEditorConfig> &p_editorConfig,
                               const QSharedPointer<vte::TextEditorParameters> &p_editorParas,
                               QWidget *p_parent)
    : vte::VMarkdownEditor(p_editorConfig, p_editorParas, p_parent), m_config(p_config),
      m_services(p_services) {
  // This begins after the vte::VMarkdownEditor base/member initializers.
  NoteOpenTrace perf("markdown.editor_construct_body", true);
  init();
}

void MarkdownEditor::init() {
  NoteOpenTrace perf("markdown.editor_init", true);
  setupShortcuts();
  perf.checkpoint("editor_shortcuts_done");

  connect(m_textEdit, &vte::VTextEdit::canInsertFromMimeDataRequested, this,
          &MarkdownEditor::handleCanInsertFromMimeData);
  connect(m_textEdit, &vte::VTextEdit::insertFromMimeDataRequested, this,
          &MarkdownEditor::handleInsertFromMimeData);
  connect(m_textEdit, &vte::VTextEdit::createMimeDataFromSelectionRequested, this,
          [this](QMimeData *p_source) {
            if (!m_protectedBuffer && !m_contentPath.isEmpty()) {
              p_source->setData(c_contentSourceMimeType, m_contentPath.toUtf8());
            }
          });
  connect(m_textEdit, &vte::VTextEdit::contextMenuEventRequested, this,
          &MarkdownEditor::handleContextMenuEvent);

  m_textEdit->viewport()->installEventFilter(this);
  connect(m_textEdit, &vte::VTextEdit::mouseReleased, this, &MarkdownEditor::handleMouseReleased);

  connect(this, &vte::VMarkdownEditor::headingsUpdated, this, &MarkdownEditor::updateHeadings);

  connect(this, &vte::VMarkdownEditor::imageInsertionRequested, this,
          &MarkdownEditor::showImageInsertDialog);
  connect(this, &vte::VMarkdownEditor::tableLinkActivated, this,
          [this](const QString &p_url) { openLink(p_url, false); });
  connect(this, &vte::VMarkdownEditor::tableImageContextMenuRequested, this,
          &MarkdownEditor::handleTableImageContextMenu);

  perf.checkpoint("editor_signal_wiring_done");
  setupTableHelper();
  perf.checkpoint("table_helper_done");

  m_headingTimer = new QTimer(this);
  m_headingTimer->setInterval(500);
  m_headingTimer->setSingleShot(true);
  connect(m_headingTimer, &QTimer::timeout, this, &MarkdownEditor::currentHeadingChanged);
  connect(m_textEdit, &vte::VTextEdit::cursorLineChanged, m_headingTimer,
          QOverload<>::of(&QTimer::start));

  perf.checkpoint("heading_timer_done");
  updateFromConfig(false);
}

MarkdownEditor::~MarkdownEditor() {
  clearPendingImageUploads();
  if (m_protectedBuffer) {
    revokeProtectedResources();
  }
}

void MarkdownEditor::refreshPreviewHighlight() {
  if (auto highlighter = getHighlighter()) {
    highlighter->updateHighlight();
  }
}

void MarkdownEditor::setPreviewHelper(PreviewHelper *p_helper) {
  auto highlighter = getHighlighter();
  connect(highlighter, &vte::MarkdownHighlighter::codeBlocksUpdated, p_helper,
          &PreviewHelper::codeBlocksUpdated);
  connect(highlighter, &vte::MarkdownHighlighter::mathBlocksUpdated, p_helper,
          &PreviewHelper::mathBlocksUpdated);

  auto previewMgr = getPreviewMgr();
  connect(p_helper, &PreviewHelper::inplacePreviewCodeBlockUpdated, this,
          [this, previewMgr](const QVector<QSharedPointer<vte::PreviewItem>> &p_items) {
            if (!m_protectedBuffer || !m_protectedResourcesRevoked) {
              previewMgr->updateCodeBlocks(p_items);
            }
          });
  connect(p_helper, &PreviewHelper::inplacePreviewMathBlockUpdated, this,
          [this, previewMgr](const QVector<QSharedPointer<vte::PreviewItem>> &p_items) {
            if (!m_protectedBuffer || !m_protectedResourcesRevoked) {
              previewMgr->updateMathBlocks(p_items);
            }
          });
  connect(p_helper, &PreviewHelper::potentialObsoletePreviewBlocksUpdated, previewMgr,
          &vte::PreviewMgr::checkBlocksForObsoletePreview);
}

void MarkdownEditor::typeHeading(int p_level) {
  handleTypeAction(vte::TypeAction::TypeHeading, p_level);
}

void MarkdownEditor::typeBold() { handleTypeAction(vte::TypeAction::TypeBold); }

void MarkdownEditor::typeItalic() { handleTypeAction(vte::TypeAction::TypeItalic); }

void MarkdownEditor::typeStrikethrough() { handleTypeAction(vte::TypeAction::TypeStrikethrough); }

void MarkdownEditor::typeMark() { handleTypeAction(vte::TypeAction::TypeMark); }

void MarkdownEditor::typeUnorderedList() { handleTypeAction(vte::TypeAction::TypeUnorderedList); }

void MarkdownEditor::typeOrderedList() { handleTypeAction(vte::TypeAction::TypeOrderedList); }

void MarkdownEditor::typeTodoList(bool p_checked) {
  handleTypeAction(vte::TypeAction::TypeTodoList, p_checked);
}

void MarkdownEditor::typeCode() { handleTypeAction(vte::TypeAction::TypeCode); }

void MarkdownEditor::typeCodeBlock() { handleTypeAction(vte::TypeAction::TypeCodeBlock); }

void MarkdownEditor::typeMath() { handleTypeAction(vte::TypeAction::TypeMath); }

void MarkdownEditor::typeMathBlock() { handleTypeAction(vte::TypeAction::TypeMathBlock); }

void MarkdownEditor::typeQuote() { handleTypeAction(vte::TypeAction::TypeQuote); }

void MarkdownEditor::typeLink() {
  const bool inViewportWidget = m_textEdit->isViewportWidgetFocused();
  QString tableSelectedText;
  const quint64 tableRequestId = beginTableCellInsertion(&tableSelectedText);
  if (inViewportWidget && !tableRequestId) {
    return;
  }
  if (!tableRequestId && handleTypeAction(vte::TypeAction::TypeLink)) {
    return;
  }

  QString linkText;
  QString linkUrl;

  // Try get Url or text from selection. Use VTextEdit's selection accessor so
  // that the Vi visual-mode overridden selection (inclusive of the character
  // under the cursor) is respected, not the off-by-one visible QTextCursor.
  QRegularExpression urlReg("[\\.\\\\/]");
  if (tableRequestId) {
    const QString text = tableSelectedText.trimmed();
    if (!text.isEmpty() && !text.contains(QLatin1Char('\n'))) {
      if (text.contains(urlReg) && QUrl::fromUserInput(text).isValid()) {
        linkUrl = text;
      } else {
        linkText = text;
      }
    }
  } else {
    const auto &selection = m_textEdit->getSelection();
    if (selection.isValid()) {
      auto cursor = m_textEdit->textCursor();
      cursor.setPosition(selection.start());
      cursor.setPosition(selection.end(), QTextCursor::KeepAnchor);
      auto text = vte::TextEditUtils::getSelectedText(cursor).trimmed();
      if (!text.isEmpty() && !text.contains(QLatin1Char('\n'))) {
        if (text.contains(urlReg) && QUrl::fromUserInput(text).isValid()) {
          linkUrl = text;
        } else {
          linkText = text;
        }
      }
    }
  }

  // Fetch link from clipboard.
  if (linkUrl.isEmpty() && linkText.isEmpty()) {
    const auto clipboard = QApplication::clipboard();
    const auto mimeData = clipboard->mimeData();
    const QString text = mimeData->text().trimmed();
    // No multi-line.
    if (!text.isEmpty() && !text.contains(QLatin1Char('\n'))) {
      if (text.contains(urlReg) && QUrl::fromUserInput(text).isValid()) {
        linkUrl = text;
      } else {
        linkText = text;
      }
    }
  }

  const QPointer<MarkdownEditor> guard(this);
  ServiceLocator *services = &m_services;
  Buffer2 bufferSnapshot = m_buffer2 ? *m_buffer2 : Buffer2();
  QPointer<LinkInsertDialog> dialog(
      new LinkInsertDialog(tr("Insert Link"), linkText, linkUrl, false, this));
  const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
  const QString notebookId =
      bufferSnapshot.isValid() ? bufferSnapshot.nodeId().notebookId : QString();
  const QString bufferId = bufferSnapshot.isValid() ? bufferSnapshot.id() : QString();
  const QString baseDir =
      m_contentPath.isEmpty() && m_buffer2 ? m_buffer2->getResourceBasePath() : m_contentPath;
  dialog->setLocationSearchContext(services, notebookId, baseDir,
                                   m_config.getPrependDotInRelativeLink(), bufferId);
  QVector<LocationCreatedResource> createdResources;
  dialog->setResourceCreatedCallback(
      [&createdResources](const LocationCreatedResource &p_resource) {
        createdResources.append(p_resource);
      });
  const int result = dialog->exec();
  if (result != QDialog::Accepted || !guard || !dialog || isReadOnly() ||
      (m_buffer2 ? m_buffer2->id() : QString()) != bufferId ||
      (m_protectedBuffer && m_protectedResourcesRevoked)) {
    if (guard && tableRequestId) {
      cancelTableCellInsertion(tableRequestId);
    }
    for (const auto &resource : createdResources) {
      LocationInputSearchController::rollbackCreatedResource(services, resource, bufferSnapshot);
    }
    return;
  }
  linkText = dialog->getLinkText();
  linkUrl = dialog->getLinkUrl();

  if (tableRequestId) {
    auto sanitizeSingleLine = [](QString p_text) {
      p_text.replace(QLatin1String("\r\n"), QLatin1String(" "));
      p_text.replace(QLatin1Char('\r'), QLatin1Char(' '));
      p_text.replace(QLatin1Char('\n'), QLatin1Char(' '));
      p_text.replace(QChar::LineSeparator, QLatin1Char(' '));
      p_text.replace(QChar::ParagraphSeparator, QLatin1Char(' '));
      return p_text;
    };
    const QString mdLink =
        QStringLiteral("[%1](%2)").arg(sanitizeSingleLine(linkText), sanitizeSingleLine(linkUrl));
    const bool inserted = completeTableCellInsertion(tableRequestId, mdLink);
    if (!inserted) {
      for (const auto &resource : createdResources) {
        LocationInputSearchController::rollbackCreatedResource(services, resource, bufferSnapshot);
      }
      return;
    }
    if (guard && !createdResources.isEmpty()) {
      emit createdLinkInserted(bufferId, createdResources.constLast().openTarget());
    }
    return;
  }

  const auto revision = m_textEdit->document()->revision();
  handleTypeAction(vte::TypeAction::TypeLink, QStringList{linkText, linkUrl});
  if (guard && !createdResources.isEmpty() && m_textEdit->document()->revision() != revision) {
    emit createdLinkInserted(bufferId, createdResources.constLast().openTarget());
  }
}

void MarkdownEditor::typeImage() {
  if (isReadOnly() || (m_protectedBuffer && m_protectedResourcesRevoked)) {
    return;
  }

  if (handleTypeAction(vte::TypeAction::TypeImage)) {
    return;
  }

  showImageInsertDialog();
}

void MarkdownEditor::showImageInsertDialog(quint64 p_requestId, const QString &p_selectedText) {
  if (p_requestId) {
    // The library already invalidated older targets. Release their upload bytes too.
    clearPendingImageUploads(true);
  }
  if (isReadOnly() || (m_protectedBuffer && m_protectedResourcesRevoked) ||
      (m_buffer2 && (!m_buffer2->isValid() || m_buffer2->isReadOnly()))) {
    if (p_requestId) {
      cancelImageInsertion(p_requestId);
    }
    return;
  }
  const auto generation = m_imageInsertionGeneration;
  ImageInsertDialog dialog(tr("Insert Image"), p_selectedText, "", "", m_services.get<ConfigMgr2>(),
                           true, this);
  dialog.setEncryptedNote(m_protectedBuffer);
  if (m_protectedBuffer) {
    connect(m_services.get<BufferService>()->asQObject(), SIGNAL(protectedLockingChanged(bool)),
            &dialog, SLOT(reject()));
  }

  // Try fetch image from clipboard.
  {
    QClipboard *clipboard = QApplication::clipboard();
    const QMimeData *mimeData = clipboard->mimeData();

    QUrl url;
    if (mimeData && mimeData->hasImage()) {
      QImage im = qvariant_cast<QImage>(mimeData->imageData());
      if (im.isNull()) {
        if (p_requestId) {
          cancelImageInsertion(p_requestId);
        }
        return;
      }

      dialog.setImage(im);
      dialog.setImageSource(ImageInsertDialog::Source::ImageData);
    } else if (mimeData && mimeData->hasUrls()) {
      QList<QUrl> urls = mimeData->urls();
      if (urls.size() == 1) {
        url = urls[0];
      }
    } else if (mimeData && mimeData->hasText()) {
      url = QUrl::fromUserInput(mimeData->text());
    }

    if (url.isValid()) {
      if (url.isLocalFile()) {
        dialog.setImagePath(url.toLocalFile());
      } else {
        dialog.setImagePath(url.toString());
      }
    }
  }

  if (dialog.exec() != QDialog::Accepted || generation != m_imageInsertionGeneration) {
    if (p_requestId) {
      cancelImageInsertion(p_requestId);
    }
    return;
  }

  insertImageFromDialog(dialog, p_requestId);
}

void MarkdownEditor::typeTable() {
  if (handleTypeAction(vte::TypeAction::TypeTable)) {
    return;
  }

  TableInsertDialog dialog(tr("Insert Table"), this);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }

  insertTable(dialog.getRowCount(), dialog.getColumnCount(), dialog.getAlignment());
}

void MarkdownEditor::typeTable(int p_bodyRows, int p_columns) {
  if (handleTypeAction(vte::TypeAction::TypeTable)) {
    return;
  }

  insertTable(p_bodyRows, p_columns, Alignment::None);
}

void MarkdownEditor::insertTable(int p_bodyRows, int p_columns, Alignment p_alignment) {
  auto cursor = m_textEdit->textCursor();
  cursor.beginEditBlock();
  if (cursor.hasSelection()) {
    cursor.setPosition(qMax(cursor.selectionStart(), cursor.selectionEnd()));
  }

  bool newBlock = !cursor.atBlockEnd();
  if (!newBlock && !cursor.atBlockStart()) {
    QString text = cursor.block().text().trimmed();
    if (!text.isEmpty() && text != QStringLiteral(">")) {
      // Insert a new block before inserting table.
      newBlock = true;
    }
  }

  if (newBlock) {
    auto indentationStr = vte::TextEditUtils::fetchIndentationSpaces(cursor.block());
    vte::TextEditUtils::insertBlock(cursor, false);
    cursor.insertText(indentationStr);
  }

  cursor.endEditBlock();
  m_textEdit->setTextCursor(cursor);

  // Insert table.
  m_tableHelper->insertTable(p_bodyRows, p_columns, p_alignment);
}

void MarkdownEditor::setBuffer2(Buffer2 *p_buffer) {
  ++m_imageInsertionGeneration;
  clearPendingImageUploads();
  const bool wasProtected = m_protectedBuffer;
  if (wasProtected) {
    revokeProtectedResources();
    disconnect(m_protectedLockConnection);
  }
  m_buffer2 = p_buffer;
  m_protectedBuffer = p_buffer && p_buffer->isEncrypted();
  abortCompletion();
  m_tagCompleter.reset();
  updateTagCompletion();
  if (m_protectedBuffer) {
    m_protectedLockConnection =
        connect(m_services.get<BufferService>()->asQObject(), SIGNAL(protectedLockingChanged(bool)),
                this, SLOT(onProtectedLockingChanged(bool)));
    installProtectedResourceReader();
  } else if (wasProtected && p_buffer) {
    // A detached protected document stays deny-all until it is replaced.
    getPreviewMgr()->setResourceReader({}, false);
  }
}

void MarkdownEditor::installProtectedResourceReader() {
  if (!m_protectedBuffer || !m_buffer2) {
    return;
  }
  if (m_services.get<BufferService>()->isProtectedLocking()) {
    revokeProtectedResources();
    return;
  }
  m_protectedResourcesRevoked = false;
  const auto generation = ++m_protectedResourceGeneration;
  getPreviewMgr()->setResourceReader(
      [this, generation](const QString &p_url, QByteArray &p_data) {
        if (m_protectedResourcesRevoked || generation != m_protectedResourceGeneration) {
          p_data.clear();
          return false;
        }
        const bool ok = readProtectedImage(p_url, p_data);
        if (m_protectedResourcesRevoked || generation != m_protectedResourceGeneration) {
          p_data.fill('\0');
          p_data.clear();
          return false;
        }
        return ok;
      },
      true);
}

void MarkdownEditor::revokeProtectedResources() {
  if (!m_protectedBuffer) {
    return;
  }
  m_protectedResourcesRevoked = true;
  ++m_protectedResourceGeneration;
  ++m_imageInsertionGeneration;
  ++m_timeStamp;
  getPreviewMgr()->setResourceReader({}, true);
  clearPendingImageUploads();
  m_lastPastedImagesCopied.clear();
  m_lastPastedImagesSkipped.clear();
}

void MarkdownEditor::onProtectedLockingChanged(bool p_locking) {
  if (p_locking) {
    revokeProtectedResources();
  } else {
    installProtectedResourceReader();
  }
}

bool MarkdownEditor::readProtectedImage(const QString &p_url, QByteArray &p_data,
                                        QByteArray *p_mime) const {
  p_data.clear();
  if (p_mime) {
    p_mime->clear();
  }
  if (!m_protectedBuffer || m_protectedResourcesRevoked || !m_buffer2) {
    return false;
  }
  QByteArray input;
  if (p_url.startsWith(QStringLiteral("data:image/"), Qt::CaseInsensitive)) {
    // Data URLs also belong to this live note generation; a closed/locking
    // buffer must not keep rendering them merely because no asset IO is needed.
    const auto lease = m_services.get<BufferService>()->acquireProtectedLease(*m_buffer2);
    if (!lease || !lease->isCurrent()) {
      return false;
    }
    const int comma = p_url.indexOf(QLatin1Char(','));
    if (comma < 0) {
      return false;
    }
    auto header = p_url.left(comma).toLower();
    const bool base64 = header.endsWith(QStringLiteral(";base64"));
    if (base64) {
      header.chop(7);
    }
    if (header.contains(QLatin1Char(';')) || header.size() <= 11) {
      return false;
    }
    auto payload = QByteArray::fromPercentEncoding(p_url.mid(comma + 1).toUtf8());
    if (base64) {
      auto decoded =
          QByteArray::fromBase64Encoding(payload, QByteArray::AbortOnBase64DecodingErrors);
      payload.fill('\0');
      if (!decoded) {
        decoded.decoded.fill('\0');
        return false;
      }
      input = std::move(decoded.decoded);
    } else {
      input = std::move(payload);
    }
  } else {
    const QUrl url(p_url);
    if (!url.isRelative() || !url.host().isEmpty()) {
      return false;
    }
    const auto parent = m_buffer2->nodeId().parentPath();
    const auto path = QDir::cleanPath(QDir(parent).filePath(url.path(QUrl::FullyDecoded)));
    VxCoreError error = VXCORE_OK;
    input = m_buffer2->readResource(path, &error);
    if (error != VXCORE_OK) {
      input.fill('\0');
      return false;
    }
  }
  QByteArray mime;
  const bool ok = ImageUtils::protectedImageData(input, p_data, p_mime ? *p_mime : mime);
  input.fill('\0');
  return ok;
}

void MarkdownEditor::setContentPath(const QString &p_contentPath) { m_contentPath = p_contentPath; }

EditorConfig &MarkdownEditor::getEditorConfig() const {
  return m_services.get<ConfigMgr2>()->getEditorConfig();
}

bool MarkdownEditor::insertImageToBufferFromLocalFile(
    const QString &p_title, const QString &p_altText, const QString &p_srcImagePath,
    bool p_insertText, QString *p_urlInLink, int p_width, int p_height, quint64 p_requestId) {
  if (isReadOnly() || (m_protectedBuffer && m_protectedResourcesRevoked) ||
      (m_buffer2 && (!m_buffer2->isValid() || m_buffer2->isReadOnly()))) {
    return false;
  }
  auto destFileName = generateImageFileNameToInsertAs(p_title, QFileInfo(p_srcImagePath).suffix());

  if (!m_protectedBuffer && m_imageHostController && m_imageHostController->getDefaultProvider()) {
    // Save to image host, retaining the captured target until upload completion.
    QByteArray ba;
    Error err = FileUtils2::readFile(p_srcImagePath, &ba);
    if (err) {
      MessageBoxHelper::notify(
          MessageBoxHelper::Warning,
          tr("Failed to read local image file (%1) (%2).").arg(p_srcImagePath, err.what()), this);
      return false;
    }
    return saveToImageHost(ba, destFileName, p_title, p_altText, p_width, p_height, p_requestId) >=
           0;
  }
  if (!m_buffer2 || !m_buffer2->isValid()) {
    MessageBoxHelper::notify(
        MessageBoxHelper::Warning,
        tr("Image insertion from local file is not supported without a buffer."), this);
    return false;
  }
  auto buffer = *m_buffer2;
  const auto assetPath = buffer.insertAsset(p_srcImagePath);
  auto destFilePath = assetPath;
  // Convert relative asset path to absolute for getRelativeLink().
  if (!destFilePath.isEmpty() && QDir::isRelativePath(destFilePath)) {
    const auto assetsFolder = buffer.getAssetsFolder();
    if (!assetsFolder.isEmpty()) {
      destFilePath = QDir(assetsFolder).filePath(QFileInfo(destFilePath).fileName());
    }
  }
  if (destFilePath.isEmpty()) {
    MessageBoxHelper::notify(MessageBoxHelper::Warning,
                             tr("Failed to insert image from local file (%1).").arg(p_srcImagePath),
                             this);
    return false;
  }

  const bool inserted = insertImageLink(p_title, p_altText, destFilePath, p_insertText, p_urlInLink,
                                        p_width, p_height, p_requestId);
  if (!inserted && p_requestId && !buffer.deleteAsset(assetPath)) {
    qWarning() << "Failed to clean up rejected table image asset";
  }
  return inserted;
}

QString MarkdownEditor::generateImageFileNameToInsertAs(const QString &p_title,
                                                        const QString &p_suffix) {
  return FileUtils2::generateRandomFileName(p_title, p_suffix);
}

bool MarkdownEditor::insertImageToBufferFromData(const QString &p_title, const QString &p_altText,
                                                 const QByteArray &p_data, int p_width,
                                                 int p_height, quint64 p_requestId) {
  if (p_data.isEmpty() || isReadOnly() || (m_protectedBuffer && m_protectedResourcesRevoked) ||
      (m_buffer2 && (!m_buffer2->isValid() || m_buffer2->isReadOnly()))) {
    return false;
  }
  const auto suffix = ImageUtils::guessImageSuffix(p_data);
  const auto destFileName = generateImageFileNameToInsertAs(p_title, suffix);
  if (!m_protectedBuffer && m_imageHostController && m_imageHostController->getDefaultProvider()) {
    // Ordinary notes retain their configured image-host workflow. Protected
    // notes never upload implicitly when the user chooses a plaintext file.
    return saveToImageHost(p_data, destFileName, p_title, p_altText, p_width, p_height,
                           p_requestId) >= 0;
  }
  if (!m_buffer2 || !m_buffer2->isValid()) {
    MessageBoxHelper::notify(MessageBoxHelper::Warning,
                             tr("Image insertion from data is not supported without a buffer."),
                             this);
    return false;
  }
  auto buffer = *m_buffer2;
  const auto assetPath = buffer.insertAssetRaw(destFileName, p_data);
  auto destFilePath = assetPath;
  if (!destFilePath.isEmpty() && QDir::isRelativePath(destFilePath)) {
    const auto assetsFolder = buffer.getAssetsFolder();
    if (!assetsFolder.isEmpty()) {
      destFilePath = QDir(assetsFolder).filePath(QFileInfo(destFilePath).fileName());
    }
  }
  if (destFilePath.isEmpty()) {
    MessageBoxHelper::notify(MessageBoxHelper::Warning, tr("Failed to insert image from data."),
                             this);
    return false;
  }
  const bool inserted = insertImageLink(p_title, p_altText, destFilePath, true, nullptr, p_width,
                                        p_height, p_requestId);
  if (!inserted && p_requestId && !buffer.deleteAsset(assetPath)) {
    qWarning() << "Failed to clean up rejected table image asset";
  }
  return inserted;
}

void MarkdownEditor::insertImageFromDialog(const ImageInsertDialog &p_dialog, quint64 p_requestId) {
  if (isReadOnly() || (m_protectedBuffer && m_protectedResourcesRevoked) ||
      (m_buffer2 && (!m_buffer2->isValid() || m_buffer2->isReadOnly()))) {
    if (p_requestId) {
      cancelImageInsertion(p_requestId);
    }
    return;
  }
  bool inserted = false;
  if (p_dialog.insertAsBase64()) {
    auto data = p_dialog.getImageData();
    inserted =
        insertImageAsBase64(p_dialog.getImageTitle(), p_dialog.getImageAltText(), data,
                            p_dialog.getImageWidth(), p_dialog.getImageHeight(), p_requestId);
    data.fill('\0');
  } else {
    if (!p_requestId) {
      enterInsertModeIfApplicable();
    }
    if (p_dialog.getImageSource() == ImageInsertDialog::Source::LocalFile) {
      inserted = insertImageToBufferFromLocalFile(
          p_dialog.getImageTitle(), p_dialog.getImageAltText(), p_dialog.getImagePath(), true,
          nullptr, p_dialog.getImageWidth(), p_dialog.getImageHeight(), p_requestId);
    } else {
      auto data = p_dialog.getImageData();
      inserted = insertImageToBufferFromData(p_dialog.getImageTitle(), p_dialog.getImageAltText(),
                                             data, p_dialog.getImageWidth(),
                                             p_dialog.getImageHeight(), p_requestId);
      data.fill('\0');
    }
  }
  if (p_requestId && !inserted) {
    cancelImageInsertion(p_requestId);
  }
}

bool MarkdownEditor::insertImageAsBase64(const QString &p_title, const QString &p_altText,
                                         const QByteArray &p_data, int p_width, int p_height,
                                         quint64 p_requestId) {
  if (isReadOnly() || (m_protectedBuffer && m_protectedResourcesRevoked) ||
      (m_buffer2 && (!m_buffer2->isValid() || m_buffer2->isReadOnly()))) {
    return false;
  }
  if (p_requestId) {
    QByteArray bytes;
    QByteArray mime;
    if (!ImageUtils::protectedImageData(p_data, bytes, mime)) {
      emit statusMessageRequested(tr("Unable to embed image: unsupported or invalid image data"));
      return false;
    }
    auto encoded = bytes.toBase64();
    const auto url = QStringLiteral("data:%1;base64,%2")
                         .arg(QString::fromLatin1(mime), QString::fromLatin1(encoded));
    encoded.fill('\0');
    const auto imageLink =
        formatTableImageSource(p_requestId, p_title, url, p_altText, p_width, p_height);
    if (auto *previewMgr = getPreviewMgr()) {
      previewMgr->seedImageData(url, bytes);
    }
    bytes.fill('\0');
    // A table completion accepts one inline reference, never source definitions.
    return completeImageInsertion(p_requestId, imageLink);
  }
  auto cursor = m_textEdit->textCursor();
  const auto &selection = m_textEdit->getSelection();
  if (selection.isValid()) {
    cursor.setPosition(selection.start());
    cursor.setPosition(selection.end(), QTextCursor::KeepAnchor);
  }
  if (!MarkdownEditorController::insertImageAsBase64(cursor, p_title, p_altText, p_data)) {
    emit statusMessageRequested(tr("Unable to embed image: unsupported or invalid image data"));
    return false;
  }
  enterInsertModeIfApplicable();
  m_textEdit->setTextCursor(cursor);
  return true;
}

bool MarkdownEditor::insertImageLink(const QString &p_title, const QString &p_altText,
                                     const QString &p_destImagePath, bool p_insertText,
                                     QString *p_urlInLink, int p_width, int p_height,
                                     quint64 p_requestId) {
  if (isReadOnly() || (m_protectedBuffer && m_protectedResourcesRevoked) ||
      (m_buffer2 && (!m_buffer2->isValid() || m_buffer2->isReadOnly()))) {
    return false;
  }
  const auto urlInLink = getRelativeLink(p_destImagePath);
  if (p_requestId) {
    const auto imageLink =
        formatTableImageSource(p_requestId, p_title, urlInLink, p_altText, p_width, p_height);
    if (!p_insertText || !completeImageInsertion(p_requestId, imageLink)) {
      return false;
    }
  }
  if (p_urlInLink) {
    *p_urlInLink = urlInLink;
  }
  emit imageInserted(p_destImagePath, urlInLink);
  if (p_insertText && !p_requestId) {
    const auto imageLink =
        vte::MarkdownUtils::generateImageLink(p_title, urlInLink, p_altText, p_width, p_height);
    m_textEdit->insertPlainText(imageLink);
  }
  return true;
}

QString MarkdownEditor::formatTableImageSource(quint64 p_requestId, const QString &p_title,
                                               const QString &p_url, const QString &p_altText,
                                               int p_width, int p_height) const {
  return isHtmlOnlyTableImageRequest(p_requestId)
             ? vte::MarkdownUtils::generateImageTag(p_title, p_url, p_altText, p_width, p_height)
             : vte::MarkdownUtils::generateImageLink(p_title, p_url, p_altText, p_width, p_height);
}

void MarkdownEditor::handleCanInsertFromMimeData(const QMimeData *p_source, bool *p_handled,
                                                 bool *p_allowed) {
  m_shouldTriggerRichPaste =
      getEditorConfig().getMarkdownEditorConfig().getRichPasteByDefaultEnabled();

  if (m_plainTextPasteAsked) {
    m_shouldTriggerRichPaste = false;
    return;
  }

  if (m_richPasteAsked) {
    m_shouldTriggerRichPaste = true;
    *p_handled = true;
    *p_allowed = true;
    return;
  }

  if (QGuiApplication::keyboardModifiers() == Qt::ShiftModifier) {
    m_shouldTriggerRichPaste = !m_shouldTriggerRichPaste;
  }

  if (m_shouldTriggerRichPaste) {
    *p_handled = true;
    *p_allowed = true;
    return;
  }

  const auto hasEncodedImage = [](const QMimeData *p_mime) {
    if (!p_mime) {
      return false;
    }
    if (p_mime->hasImage()) {
      return true;
    }
    for (const auto &fmt : p_mime->formats()) {
      if (fmt.startsWith(QLatin1String("image/"), Qt::CaseInsensitive)) {
        return true;
      }
    }
    return false;
  };

  if (hasEncodedImage(p_source)) {
    m_shouldTriggerRichPaste = true;
    *p_handled = true;
    *p_allowed = true;
    return;
  }

  if (p_source->hasUrls()) {
    *p_handled = true;
    *p_allowed = true;
    return;
  }
}

void MarkdownEditor::handleInsertFromMimeData(const QMimeData *p_source, bool *p_handled) {
  if (m_protectedBuffer && m_protectedResourcesRevoked) {
    *p_handled = true;
    return;
  }
  if (hasActiveTableMimeTarget()) {
    m_shouldTriggerRichPaste = false;
    const quint64 tableRequestId = beginTableCellInsertion();
    if (!tableRequestId) {
      *p_handled = true;
      return;
    }
    if (processImageFromMimeData(p_source, tableRequestId)) {
      *p_handled = true;
      return;
    }
    if (processUrlFromMimeData(p_source, tableRequestId)) {
      *p_handled = true;
      return;
    }
    cancelTableCellInsertion(tableRequestId);
    *p_handled = !p_source->hasText();
    return;
  }
  if (!m_shouldTriggerRichPaste) {
    // Default paste.
    // Give tips about the Rich Paste and Parse to Markdown And Paste features.
    emit statusMessageRequested(
        tr("For advanced paste, try the \"Rich Paste\" and \"Parse to Markdown and Paste\" on the "
           "editor's context menu"));
    return;
  }

  m_shouldTriggerRichPaste = false;

  if (processRelativeImagesFromMimeData(p_source)) {
    *p_handled = true;
    return;
  }

  if (processHtmlFromMimeData(p_source)) {
    *p_handled = true;
    return;
  }

  if (processImageFromMimeData(p_source)) {
    *p_handled = true;
    return;
  }

  if (processUrlFromMimeData(p_source)) {
    *p_handled = true;
    return;
  }

  if (processMultipleUrlsFromMimeData(p_source)) {
    *p_handled = true;
    return;
  }
}

bool MarkdownEditor::processRelativeImagesFromMimeData(const QMimeData *p_source) {
  // 1. Check for custom MIME type indicating source content path.
  if (!p_source->hasFormat(c_contentSourceMimeType)) {
    return false;
  }

  // 2. Extract source base path.
  QString sourceBasePath = QString::fromUtf8(p_source->data(c_contentSourceMimeType));
  if (sourceBasePath.isEmpty()) {
    return false;
  }

  // 3. Get clipboard text.
  QString text = p_source->text();
  if (text.isEmpty()) {
    return false;
  }

  // 4. Resolve relative images.
  const auto images = relativeImagesForRewrite(text, sourceBasePath, true);
  if (images.isEmpty()) {
    return false;
  }

  // 5. Check if at least one image exists.
  bool anyExists = false;
  for (const auto &img : images) {
    if (img.m_exists) {
      anyExists = true;
      break;
    }
  }
  if (!anyExists) {
    return false;
  }

  // 6. Show SelectDialog.
  const auto colors = getSelectDialogShortcutColors(m_services);
  SelectDialog dialog(tr("Paste with Linked Images"), colors.first, colors.second, this);
  dialog.addSelection(tr("Paste with Linked Images"), 0);
  dialog.addSelection(tr("Paste as Plain Text"), 1);

  if (dialog.exec() != QDialog::Accepted) {
    return true; // User cancelled — prevent fallthrough.
  }

  int selection = dialog.getSelection();

  if (selection == 1) {
    // Paste as plain text.
    enterInsertModeIfApplicable();
    m_textEdit->insertPlainText(text);
    return true;
  }

  // selection == 0: Paste with Linked Images.
  m_lastPastedImagesCopied.clear();
  m_lastPastedImagesSkipped.clear();

  // Deduplication: track already-copied source paths -> new URL.
  QHash<QString, QString> copiedPaths;

  MarkdownLinkRewriter edits(text);
  // Check for an unsafe shared definition even when another occurrence was copied already.
  for (const auto &img : images) {
    if (!img.hasUrlSpan()) {
      m_lastPastedImagesSkipped.append(
          QStringLiteral("%1 (reference-style link)").arg(img.m_urlInLink));
      continue;
    }

    if (!img.m_exists) {
      m_lastPastedImagesSkipped.append(QStringLiteral("%1 (file not found)").arg(img.m_urlInLink));
      continue;
    }

    // Check dedup — same source image already copied.
    auto it = copiedPaths.find(img.m_path);
    if (it != copiedPaths.end()) {
      addImageDestination(edits, img, it.value());
      continue;
    }

    // Copy image via Buffer2::insertAsset.
    QString urlInLink;
    bool ret =
        insertImageToBufferFromLocalFile(img.m_title, img.m_alt, img.m_path, false, &urlInLink);

    if (!ret || urlInLink.isEmpty()) {
      m_lastPastedImagesSkipped.append(QStringLiteral("%1 (copy failed)").arg(img.m_urlInLink));
      continue;
    }

    // The SOURCE-NEUTRAL url: the same asset may be referenced from both
    // syntaxes, and each occurrence spells it its own way.
    copiedPaths.insert(img.m_path, urlInLink);

    addImageDestination(edits, img, urlInLink);

    m_lastPastedImagesCopied.append(img.m_urlInLink);
  }

  if (!edits.isValid()) {
    emit statusMessageRequested(tr("Could not safely update the pasted image links"));
    return true;
  }
  enterInsertModeIfApplicable();
  m_textEdit->insertPlainText(edits.rewritten());

  // Show info dialog if any images were processed.
  if (!m_lastPastedImagesCopied.isEmpty() || !m_lastPastedImagesSkipped.isEmpty()) {
    QMessageBox msgBox(this);
    msgBox.setWindowTitle(tr("Pasted with Linked Images"));
    msgBox.setIcon(QMessageBox::Information);

    // Build summary line.
    QStringList summaryParts;
    if (!m_lastPastedImagesCopied.isEmpty()) {
      summaryParts << tr("Copied %1 image(s).").arg(m_lastPastedImagesCopied.size());
    }
    if (!m_lastPastedImagesSkipped.isEmpty()) {
      summaryParts << tr("Skipped %1 image(s).").arg(m_lastPastedImagesSkipped.size());
    }
    msgBox.setText(summaryParts.join(QStringLiteral(" ")));

    // Build detailed list.
    QString details;
    if (!m_lastPastedImagesCopied.isEmpty()) {
      details += tr("Copied:") + QStringLiteral("\n");
      for (const auto &img : m_lastPastedImagesCopied) {
        details += QStringLiteral("  ") + img + QStringLiteral("\n");
      }
    }
    if (!m_lastPastedImagesSkipped.isEmpty()) {
      if (!details.isEmpty())
        details += QStringLiteral("\n");
      details += tr("Skipped:") + QStringLiteral("\n");
      for (const auto &img : m_lastPastedImagesSkipped) {
        details += QStringLiteral("  ") + img + QStringLiteral("\n");
      }
    }
    msgBox.setDetailedText(details);

    msgBox.exec();
  }

  return true;
}

bool MarkdownEditor::processHtmlFromMimeData(const QMimeData *p_source) {
  if (!p_source->hasHtml()) {
    return false;
  }

  const QString html(p_source->html());

  // Process <img>.
  // image-parser-allow: this scans CLIPBOARD html, not note source. Note-source
  // `<img>` parsing has exactly one implementation, vte::scanHtmlImgTags()
  // (libs/vtextedit/src/include/vtextedit/htmlimgscanner.h); this regex must
  // never be used for it, and it must never grow into a note-source parser.
  QRegularExpression reg(
      "<img ([^>]*)src=\"([^\"]+)\"([^>]*)>"); // image-parser-allow: clipboard html only
  QRegularExpressionMatch match;
  if (html.indexOf(reg, 0, &match) != -1 && HtmlUtils::hasOnlyImgTag(html)) {
    if (p_source->hasImage()) {
      // Both image data and URL are embedded.
      const auto colors = getSelectDialogShortcutColors(m_services);
      SelectDialog dialog(tr("Insert From Clipboard"), colors.first, colors.second, this);
      if (m_protectedBuffer) {
        dialog.addSelection(tr("Insert as Base64"), 3);
        connect(m_services.get<BufferService>()->asQObject(), SIGNAL(protectedLockingChanged(bool)),
                &dialog, SLOT(reject()));
      }
      dialog.addSelection(tr("Insert From URL"), 0);
      dialog.addSelection(tr("Insert From Image Data"), 1);
      dialog.addSelection(tr("Insert As Image Link"), 2);
      if (!m_protectedBuffer) {
        dialog.addSelection(tr("Insert as Base64"), 3);
      }

      if (dialog.exec() == QDialog::Accepted) {
        int selection = dialog.getSelection();
        if (selection == 1 || selection == 3) {
          insertImageFromMimeData(p_source, selection == 3);
          return true;
        } else if (selection == 2) {
          // Insert as link.
          auto imageLink = vte::MarkdownUtils::generateImageLink("", match.captured(2), "");
          m_textEdit->insertPlainText(imageLink);
          return true;
        } else {
          insertImageFromUrl(match.captured(2), false, false);
          return true;
        }
      } else {
        return true;
      }
    }

    insertImageFromUrl(match.captured(2), false, m_protectedBuffer);
    return true;
  }

  return false;
}

bool MarkdownEditor::processImageFromMimeData(const QMimeData *p_source, quint64 p_tableRequestId) {
  auto decodeMimeImage = [](const QMimeData *p_mime) -> QImage {
    if (!p_mime) {
      return QImage();
    }
    if (p_mime->hasImage()) {
      const QImage img = qvariant_cast<QImage>(p_mime->imageData());
      if (!img.isNull()) {
        return img;
      }
    }
    for (const auto &fmt : p_mime->formats()) {
      if (fmt.startsWith(QLatin1String("image/"), Qt::CaseInsensitive)) {
        const QImage img = QImage::fromData(p_mime->data(fmt));
        if (!img.isNull()) {
          return img;
        }
      }
    }
    return QImage();
  };

  const QImage image = decodeMimeImage(p_source);
  if (image.isNull()) {
    return false;
  }

  // Snapshot text before opening any modal dialog (system MIME data can expire).
  const bool hadText = p_source->hasText();
  const QString mimeText = hadText ? p_source->text() : QString();

  // Image url in the clipboard.
  if (hadText) {
    const QPointer<MarkdownEditor> guard(this);
    const QString bufferId = m_buffer2 ? m_buffer2->id() : QString();
    const auto colors = getSelectDialogShortcutColors(m_services);
    QPointer<SelectDialog> dialog(
        new SelectDialog(tr("Insert From Clipboard"), colors.first, colors.second, this));
    const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
    if (m_protectedBuffer) {
      dialog->addSelection(tr("Insert as Base64"), 3);
      connect(m_services.get<BufferService>()->asQObject(), SIGNAL(protectedLockingChanged(bool)),
              dialog.data(), SLOT(reject()));
    }
    dialog->addSelection(tr("Insert As Image"), 0);
    dialog->addSelection(tr("Insert As Text"), 1);
    dialog->addSelection(tr("Insert As Image Link"), 2);
    if (!m_protectedBuffer) {
      dialog->addSelection(tr("Insert as Base64"), 3);
    }

    const int result = dialog->exec();
    if (result != QDialog::Accepted || !guard || !dialog || isReadOnly() ||
        (m_buffer2 ? m_buffer2->id() : QString()) != bufferId ||
        (m_protectedBuffer && m_protectedResourcesRevoked)) {
      if (guard && p_tableRequestId) {
        cancelTableCellInsertion(p_tableRequestId);
      }
      return true;
    }
    int selection = dialog->getSelection();
    if (selection == 1) {
      // Insert as text.
      if (p_tableRequestId) {
        QString text = mimeText;
        text.replace(QLatin1String("\r\n"), QLatin1String(" "));
        text.replace(QLatin1Char('\r'), QLatin1Char(' '));
        text.replace(QLatin1Char('\n'), QLatin1Char(' '));
        text.replace(QChar::LineSeparator, QLatin1Char(' '));
        text.replace(QChar::ParagraphSeparator, QLatin1Char(' '));
        completeTableCellInsertion(p_tableRequestId, text);
      } else {
        QMimeData textMime;
        textMime.setText(mimeText);
        m_textEdit->insertFromMimeDataOfBase(&textMime);
      }
      return true;
    } else if (selection == 2) {
      // Insert as link.
      if (p_tableRequestId) {
        completeImageInsertion(p_tableRequestId,
                               formatTableImageSource(p_tableRequestId, "", mimeText, ""));
      } else {
        m_textEdit->insertPlainText(vte::MarkdownUtils::generateImageLink("", mimeText, ""));
      }
      return true;
    } else {
      QMimeData snapshotMime;
      snapshotMime.setImageData(image);
      insertImageFromMimeData(&snapshotMime, selection == 3, p_tableRequestId);
      return true;
    }
  }

  QMimeData snapshotMime;
  snapshotMime.setImageData(image);
  insertImageFromMimeData(&snapshotMime, m_protectedBuffer, p_tableRequestId);
  return true;
}

bool MarkdownEditor::processUrlFromMimeData(const QMimeData *p_source, quint64 p_tableRequestId) {
  const auto urls = p_source->urls();
  if (urls.size() > 1) {
    return false;
  }

  QUrl url;
  if (p_source->hasUrls()) {
    if (urls.size() == 1) {
      url = urls[0];
    }
  } else if (p_source->hasText()) {
    // Try to get URL from text.
    const QString text = p_source->text();
    if (QFileInfo::exists(text)) {
      url = QUrl::fromLocalFile(text);
    } else {
      url.setUrl(text);
      if (url.scheme() != QStringLiteral("https") && url.scheme() != QStringLiteral("http")) {
        url.clear();
      }
    }
  }

  if (!url.isValid()) {
    return false;
  }

  const bool isImage = PathUtils::isImageUrl(PathUtils::urlToPath(url));
  // Preserve any heading anchor (fragment) so relative links keep pointing to the
  // specific section, e.g. FileName#My-Heading (issue #2656).
  const QString urlFragment = url.fragment(QUrl::FullyEncoded);
  QString localFile = url.toLocalFile();
  if (!url.isLocalFile() || !QFileInfo::exists(localFile)) {
    localFile.clear();
  }

  bool isTextFile = false;
  const QString initialBufferId = m_buffer2 ? m_buffer2->id() : QString();
  if (!isImage && !localFile.isEmpty()) {
    const auto mimeType = QMimeDatabase().mimeTypeForFile(localFile);
    if (mimeType.isValid() && mimeType.inherits(QStringLiteral("text/plain"))) {
      isTextFile = true;
    }
  }

  const bool hadMimeText = p_source->hasText();
  const QString snapshotMimeText = hadMimeText ? p_source->text() : QString();
  const QPointer<MarkdownEditor> guard(this);
  int selection = -1;
  {
    const auto colors = getSelectDialogShortcutColors(m_services);
    QPointer<SelectDialog> dialog(
        new SelectDialog(tr("Insert From Clipboard"), colors.first, colors.second, this));
    const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
    if (m_protectedBuffer) {
      connect(m_services.get<BufferService>()->asQObject(), SIGNAL(protectedLockingChanged(bool)),
              dialog.data(), SLOT(reject()));
    }
    if (isImage) {
      if (m_protectedBuffer) {
        dialog->addSelection(tr("Insert as Base64"), 8);
      }
      dialog->addSelection(tr("Insert As Image"), 0);
      dialog->addSelection(tr("Insert As Image Link"), 1);
      if (!localFile.isEmpty()) {
        dialog->addSelection(tr("Insert As Relative Image Link"), 7);
      }
      if (!m_protectedBuffer) {
        dialog->addSelection(tr("Insert as Base64"), 8);
      }
    }

    dialog->addSelection(tr("Insert As Link"), 2);
    if (!localFile.isEmpty()) {
      dialog->addSelection(tr("Insert As Relative Link"), 3);

      if (m_buffer2 && m_buffer2->isAttachmentSupported() &&
          !PathUtils::pathContains(m_buffer2->getAttachmentsFolder(), localFile) &&
          !PathUtils::isDir(localFile)) {
        dialog->addSelection(tr("Attach And Insert Link"), 6);
      }
    }

    dialog->addSelection(tr("Insert As Text"), 4);
    if (!p_tableRequestId && !localFile.isEmpty() && isTextFile) {
      dialog->addSelection(tr("Insert File Content"), 5);
    }

    // FIXME: After calling dialog->exec(), p_source->hasUrl() returns false.
    if (dialog->exec() == QDialog::Accepted && guard && dialog) {
      selection = dialog->getSelection();
    }
  }

  if (!guard || isReadOnly() || (m_buffer2 ? m_buffer2->id() : QString()) != initialBufferId ||
      (m_protectedBuffer && m_protectedResourcesRevoked)) {
    if (guard && p_tableRequestId) {
      cancelTableCellInsertion(p_tableRequestId);
    }
    return true;
  }

  if (selection != -1) {
    bool relativeLink = false;
    QString attachedFilename;
    QString attachedBufferId;
    QString attachedFolder;
    switch (selection) {
    case 8:
    case 0: {
      insertImageFromUrl(PathUtils::urlToPath(url), false, selection == 8, p_tableRequestId);
      return true;
    }

    case 7:
      // Insert As Relative Image Link.
      relativeLink = true;
      Q_FALLTHROUGH();

    case 1: {
      // Insert As Image Link.
      QString urlInLink;
      if (relativeLink) {
        urlInLink = getRelativeLink(localFile);
      } else {
        urlInLink = url.toString(QUrl::EncodeSpaces);
      }

      if (p_tableRequestId) {
        completeImageInsertion(p_tableRequestId,
                               formatTableImageSource(p_tableRequestId, "", urlInLink, ""));
      } else {
        enterInsertModeIfApplicable();
        m_textEdit->insertPlainText(vte::MarkdownUtils::generateImageLink("", urlInLink, ""));
      }
      return true;
    }

    case 6: {
      // Attach And Insert Link.
      if (m_buffer2 && m_buffer2->isValid()) {
        Buffer2 attachBuffer = *m_buffer2;
        attachedBufferId = attachBuffer.id();
        attachedFolder = attachBuffer.getAttachmentsFolder();
        attachedFilename = attachBuffer.insertAttachment(localFile);
        if (!guard || isReadOnly() || !m_buffer2 || m_buffer2->id() != attachedBufferId ||
            m_buffer2->getAttachmentsFolder() != attachedFolder ||
            (m_protectedBuffer && m_protectedResourcesRevoked)) {
          if (!attachedFilename.isEmpty() && guard && attachBuffer.isValid() &&
              attachBuffer.getAttachmentsFolder() == attachedFolder) {
            attachBuffer.deleteAttachment(attachedFilename);
          }
          if (guard && p_tableRequestId) {
            cancelTableCellInsertion(p_tableRequestId);
          }
          return true;
        }
        if (!attachedFilename.isEmpty()) {
          localFile = QDir(attachedFolder).filePath(attachedFilename);
        }
      }
      Q_FALLTHROUGH();
    }

    case 3:
      // Insert As Relative link.
      relativeLink = true;
      Q_FALLTHROUGH();

    case 2: {
      // Insert As Link.
      const bool sameFile = isCurrentFile(localFile);
      QString linkText;
      if (!localFile.isEmpty()) {
        linkText = QFileInfo(localFile).fileName();
        if (sameFile && !urlFragment.isEmpty() && selection != 6) {
          const QString decodedFrag = url.fragment(QUrl::FullyDecoded);
          QString headingTitle;
          for (const auto &heading : m_headings) {
            if (!heading.m_isPlaceholder && heading.m_anchor == decodedFrag) {
              headingTitle = heading.m_name;
              break;
            }
          }
          linkText =
              LinkInsertUtils::resolveSelfHeadingLinkText(headingTitle, decodedFrag, linkText);
        }
      }

      QString linkUrl;
      if (relativeLink) {
        Q_ASSERT(!localFile.isEmpty());
        linkUrl = getRelativeLink(localFile);
        // Re-append the heading anchor stripped by url.toLocalFile(). Skip for the
        // "Attach And Insert Link" flow (selection 6), whose target is a freshly
        // attached copy where the original fragment no longer applies.
        if (selection == 3) {
          // A link to a heading in the file being edited collapses to a bare
          // "#anchor" -- the file part would just be a self-reference.
          linkUrl = LinkInsertUtils::composeRelativeLink(linkUrl, urlFragment, sameFile);
        }
      } else {
        linkUrl = url.toString(QUrl::EncodeSpaces);
      }

      ServiceLocator *services = &m_services;
      Buffer2 bufferSnapshot = m_buffer2 ? *m_buffer2 : Buffer2();
      QPointer<LinkInsertDialog> linkDialog(
          new LinkInsertDialog(tr("Insert Link"), linkText, linkUrl, false, this));
      const auto cleanup = qScopeGuard([linkDialog] { delete linkDialog.data(); });
      const QString notebookId =
          bufferSnapshot.isValid() ? bufferSnapshot.nodeId().notebookId : QString();
      const QString bufferId = bufferSnapshot.isValid() ? bufferSnapshot.id() : QString();
      const QString baseDir =
          m_contentPath.isEmpty() && m_buffer2 ? m_buffer2->getResourceBasePath() : m_contentPath;
      linkDialog->setLocationSearchContext(services, notebookId, relativeLink ? baseDir : QString(),
                                           m_config.getPrependDotInRelativeLink(), bufferId);
      if (!relativeLink && !baseDir.isEmpty()) {
        linkDialog->setSelfLinkBaseDir(baseDir);
      }
      linkDialog->setInitialLinkTextAutoGenerated();
      QVector<LocationCreatedResource> createdResources;
      linkDialog->setResourceCreatedCallback(
          [&createdResources](const LocationCreatedResource &p_resource) {
            createdResources.append(p_resource);
          });
      const int result = linkDialog->exec();
      if (result != QDialog::Accepted || !guard || !linkDialog || isReadOnly() ||
          (m_buffer2 ? m_buffer2->id() : QString()) != bufferId ||
          (m_protectedBuffer && m_protectedResourcesRevoked)) {
        if (guard && p_tableRequestId) {
          cancelTableCellInsertion(p_tableRequestId);
        }
        if (!attachedFilename.isEmpty() && bufferSnapshot.isValid() &&
            bufferSnapshot.id() == attachedBufferId &&
            bufferSnapshot.getAttachmentsFolder() == attachedFolder) {
          bufferSnapshot.deleteAttachment(attachedFilename);
        }
        for (const auto &resource : createdResources) {
          LocationInputSearchController::rollbackCreatedResource(services, resource,
                                                                 bufferSnapshot);
        }
        return true;
      }
      linkText = linkDialog->getLinkText();
      linkUrl = linkDialog->getLinkUrl();

      if (p_tableRequestId) {
        auto sanitizeSingleLine = [](QString p_text) {
          p_text.replace(QLatin1String("\r\n"), QLatin1String(" "));
          p_text.replace(QLatin1Char('\r'), QLatin1Char(' '));
          p_text.replace(QLatin1Char('\n'), QLatin1Char(' '));
          p_text.replace(QChar::LineSeparator, QLatin1Char(' '));
          p_text.replace(QChar::ParagraphSeparator, QLatin1Char(' '));
          return p_text;
        };
        const QString mdLink = QStringLiteral("[%1](%2)")
                                   .arg(sanitizeSingleLine(linkText), sanitizeSingleLine(linkUrl));
        const bool inserted = completeTableCellInsertion(p_tableRequestId, mdLink);
        if (!inserted) {
          if (!attachedFilename.isEmpty() && bufferSnapshot.isValid() &&
              bufferSnapshot.id() == attachedBufferId &&
              bufferSnapshot.getAttachmentsFolder() == attachedFolder) {
            bufferSnapshot.deleteAttachment(attachedFilename);
          }
          for (const auto &resource : createdResources) {
            LocationInputSearchController::rollbackCreatedResource(services, resource,
                                                                   bufferSnapshot);
          }
          return true;
        }
        if (guard && !createdResources.isEmpty()) {
          emit createdLinkInserted(bufferId, createdResources.constLast().openTarget());
        }
        return true;
      }

      enterInsertModeIfApplicable();
      const auto revision = m_textEdit->document()->revision();
      vte::MarkdownUtils::typeLink(m_textEdit, linkText, linkUrl);
      if (guard && !createdResources.isEmpty() && m_textEdit->document()->revision() != revision) {
        emit createdLinkInserted(bufferId, createdResources.constLast().openTarget());
      }

      return true;
    }

    case 4: {
      // Insert As Text.
      const QString text = hadMimeText ? snapshotMimeText : url.toString();
      if (p_tableRequestId) {
        QString singleLine = text;
        singleLine.replace(QLatin1String("\r\n"), QLatin1String(" "));
        singleLine.replace(QLatin1Char('\r'), QLatin1Char(' '));
        singleLine.replace(QLatin1Char('\n'), QLatin1Char(' '));
        singleLine.replace(QChar::LineSeparator, QLatin1Char(' '));
        singleLine.replace(QChar::ParagraphSeparator, QLatin1Char(' '));
        completeTableCellInsertion(p_tableRequestId, singleLine);
      } else {
        enterInsertModeIfApplicable();
        m_textEdit->insertPlainText(text);
      }

      return true;
    }

    case 5: {
      // Insert File Content.
      Q_ASSERT(!localFile.isEmpty() && isTextFile);
      enterInsertModeIfApplicable();
      QString fileContent;
      Error err = FileUtils2::readTextFile(localFile, &fileContent);
      if (err) {
        qWarning() << err.what();
        return true;
      }
      m_textEdit->insertPlainText(fileContent);
      return true;
    }

    default:
      Q_ASSERT(false);
      break;
    }
  } else {
    // Nothing happens.
    if (p_tableRequestId) {
      cancelTableCellInsertion(p_tableRequestId);
    }
    return true;
  }

  return false;
}

bool MarkdownEditor::processMultipleUrlsFromMimeData(const QMimeData *p_source) {
  const auto urls = p_source->urls();
  if (urls.size() <= 1) {
    return false;
  }

  bool isProcessed = false;
  // Judgment if all QMimeData are images.
  bool isAllImage = true;
  for (const QUrl &url : urls) {
    if (!PathUtils::isImageUrl(PathUtils::urlToPath(url))) {
      isAllImage = false;
      break;
    }
  }

  const auto colors = getSelectDialogShortcutColors(m_services);
  SelectDialog dialog(tr("Insert From Clipboard (%n items)", "", urls.size()), colors.first,
                      colors.second, this);
  if (m_protectedBuffer) {
    connect(m_services.get<BufferService>()->asQObject(), SIGNAL(protectedLockingChanged(bool)),
            &dialog, SLOT(reject()));
  }
  if (isAllImage) {
    if (m_protectedBuffer) {
      dialog.addSelection(tr("Insert as Base64"), 2);
    }
    dialog.addSelection(tr("Insert As Image"), 0);
    if (!m_protectedBuffer) {
      dialog.addSelection(tr("Insert as Base64"), 2);
    }
  }
  bool attachmentSupported = m_buffer2 && m_buffer2->isAttachmentSupported();
  if (attachmentSupported) {
    dialog.addSelection(tr("Attach And Insert Link"), 1);
  }
  dialog.setMinimumWidth(400);

  if (dialog.exec() == QDialog::Accepted) {
    switch (dialog.getSelection()) {
    case 2:
    case 0: {
      // Insert As Image.
      for (const QUrl &url : urls) {
        if (m_protectedBuffer && m_protectedResourcesRevoked) {
          break;
        }
        insertImageFromUrl(PathUtils::urlToPath(url), true, dialog.getSelection() == 2);
        if (!m_protectedBuffer || !m_protectedResourcesRevoked) {
          m_textEdit->insertPlainText("\n\n");
        }
      }
      isProcessed = true;
      break;
    }
    case 1: {
      // Attach And Insert Link.
      QStringList resultFiles;
      for (const QUrl &url : urls) {
        QString filename = m_buffer2->insertAttachment(url.toLocalFile());
        if (!filename.isEmpty()) {
          resultFiles << QDir(m_buffer2->getAttachmentsFolder()).filePath(filename);
        }
      }
      enterInsertModeIfApplicable();
      for (int i = 0; i < resultFiles.length(); ++i) {
        vte::MarkdownUtils::typeLink(m_textEdit, QFileInfo(resultFiles[i]).fileName(),
                                     getRelativeLink(resultFiles[i]));
        m_textEdit->insertPlainText("\n\n");
      }
      isProcessed = true;
      break;
    }
    }
  }

  return isProcessed;
}

void MarkdownEditor::insertImageFromMimeData(const QMimeData *p_source, bool p_base64,
                                             quint64 p_tableRequestId) {
  const QImage image = qvariant_cast<QImage>(p_source->imageData());
  if (image.isNull()) {
    if (p_tableRequestId) {
      cancelTableCellInsertion(p_tableRequestId);
    }
    return;
  }

  const QPointer<MarkdownEditor> guard(this);
  const QString bufferId = m_buffer2 ? m_buffer2->id() : QString();
  QPointer<ImageInsertDialog> dialog(new ImageInsertDialog(
      tr("Insert Image From Clipboard"), "", "", "", m_services.get<ConfigMgr2>(), false, this));
  const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
  dialog->setImage(image);
  dialog->setImageSource(ImageInsertDialog::Source::ImageData);
  dialog->setEncryptedNote(m_protectedBuffer);
  dialog->setInsertAsBase64(p_base64);
  if (m_protectedBuffer) {
    connect(m_services.get<BufferService>()->asQObject(), SIGNAL(protectedLockingChanged(bool)),
            dialog.data(), SLOT(reject()));
  }
  if (dialog->exec() == QDialog::Accepted && guard && dialog && !isReadOnly() &&
      (m_buffer2 ? m_buffer2->id() : QString()) == bufferId &&
      !(m_protectedBuffer && m_protectedResourcesRevoked)) {
    insertImageFromDialog(*dialog, p_tableRequestId);
  } else if (guard && p_tableRequestId) {
    cancelTableCellInsertion(p_tableRequestId);
  }
}

void MarkdownEditor::insertImageFromUrl(const QString &p_url, bool p_quiet, bool p_base64,
                                        quint64 p_tableRequestId) {
  if (isReadOnly() || (m_protectedBuffer && m_protectedResourcesRevoked)) {
    if (p_tableRequestId) {
      cancelTableCellInsertion(p_tableRequestId);
    }
    return;
  }
  if (p_quiet) {
    const auto generation = m_protectedResourceGeneration;
    const auto url = QUrl::fromUserInput(p_url);
    QByteArray data;
    if (url.isLocalFile()) {
      if (FileUtils2::readFile(url.toLocalFile(), &data)) {
        if (p_tableRequestId) {
          cancelTableCellInsertion(p_tableRequestId);
        }
        emit statusMessageRequested(tr("Unable to read the selected image"));
        return;
      }
    } else {
      data = NetworkAccess::request(url).m_data;
    }
    if (m_protectedBuffer &&
        (m_protectedResourcesRevoked || generation != m_protectedResourceGeneration)) {
      data.fill('\0');
      if (p_tableRequestId) {
        cancelTableCellInsertion(p_tableRequestId);
      }
      return;
    }
    if (p_base64) {
      insertImageAsBase64(QString(), QString(), data, 0, 0, p_tableRequestId);
    } else {
      QByteArray preview;
      QByteArray mime;
      const bool valid = m_protectedBuffer ? ImageUtils::protectedImageData(data, preview, mime)
                                           : !QImage::fromData(data).isNull();
      if (!valid) {
        if (p_tableRequestId) {
          cancelTableCellInsertion(p_tableRequestId);
        }
        emit statusMessageRequested(
            tr("Unable to insert image: unsupported or invalid image data"));
        return;
      }
      if (!p_tableRequestId) {
        enterInsertModeIfApplicable();
      }
      if (url.isLocalFile()) {
        insertImageToBufferFromLocalFile(QString(), QString(), url.toLocalFile(), true, nullptr, 0,
                                         0, p_tableRequestId);
      } else {
        insertImageToBufferFromData(QString(), QString(), data, 0, 0, p_tableRequestId);
      }
    }
    return;
  }
  const QPointer<MarkdownEditor> guard(this);
  const QString bufferId = m_buffer2 ? m_buffer2->id() : QString();
  QPointer<ImageInsertDialog> dialog(new ImageInsertDialog(
      tr("Insert Image From URL"), "", "", "", m_services.get<ConfigMgr2>(), false, this));
  const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
  dialog->setEncryptedNote(m_protectedBuffer);
  dialog->setInsertAsBase64(p_base64);
  dialog->setImagePath(p_url);
  if (m_protectedBuffer) {
    connect(m_services.get<BufferService>()->asQObject(), SIGNAL(protectedLockingChanged(bool)),
            dialog.data(), SLOT(reject()));
  }
  if (dialog->exec() == QDialog::Accepted && guard && dialog && !isReadOnly() &&
      (m_buffer2 ? m_buffer2->id() : QString()) == bufferId &&
      !(m_protectedBuffer && m_protectedResourcesRevoked)) {
    insertImageFromDialog(*dialog, p_tableRequestId);
  } else if (guard && p_tableRequestId) {
    cancelTableCellInsertion(p_tableRequestId);
  }
}

QString MarkdownEditor::getRelativeLink(const QString &p_path) {
  if (PathUtils::isLocalFile(p_path)) {
    const auto base =
        m_contentPath.isEmpty() && m_buffer2 ? m_buffer2->getResourceBasePath() : m_contentPath;
    if (base.isEmpty()) {
      return QString();
    }
    auto relativePath = PathUtils::relativePath(base, p_path);
    auto link = PathUtils::encodeSpacesInPath(QDir::fromNativeSeparators(relativePath));
    if (m_config.getPrependDotInRelativeLink()) {
      PathUtils::prependDotIfRelative(link);
    }

    return link;
  } else {
    return p_path;
  }
}

bool MarkdownEditor::isCurrentFile(const QString &p_filePath) const {
  if (p_filePath.isEmpty() || !m_buffer2) {
    return false;
  }

  const auto currentPath = m_buffer2->resolvedPath();
  if (currentPath.isEmpty()) {
    return false;
  }

  return PathUtils::areSamePaths(currentPath, p_filePath);
}

const QVector<MarkdownEditor::Heading> &MarkdownEditor::getHeadings() const { return m_headings; }

bool MarkdownEditor::getHeadingsHaveSectionNumber() const { return m_headingsHaveSectionNumber; }

int MarkdownEditor::getCurrentHeadingIndex() const {
  int blockNumber = m_textEdit->textCursor().blockNumber();
  return getHeadingIndexByBlockNumber(blockNumber);
}

void MarkdownEditor::updateHeadings(const QVector<vte::md::HeadingInfo> &p_headings,
                                    bool p_hasSectionNumber) {
  const auto nativeHeadings = MarkdownHtmlRenderer::buildHeadings(p_headings);

  QVector<Heading> headings;
  headings.reserve(p_headings.size());

  // The shared native builder assigns duplicate IDs in final render order,
  // including headings relocated into footnotes. Outline positions stay source-ordered.
  // A setext heading's start position identifies its title line.
  auto doc = document();
  for (int i = 0; i < p_headings.size(); ++i) {
    const auto &elem = p_headings[i];
    auto block = doc->findBlock(elem.m_startPos);
    if (!block.isValid()) {
      continue;
    }

    const auto &anchor = nativeHeadings[i].anchor;
    headings.append(Heading(elem.m_title, elem.m_level, block.blockNumber(), anchor,
                            elem.m_startPos, elem.m_endPos));
  }

  OutlineProvider::makePerfectHeadings(headings, m_headings);
  m_headingsHaveSectionNumber = p_hasSectionNumber && !m_headings.isEmpty();

  emit headingsChanged();

  emit currentHeadingChanged();
}

int MarkdownEditor::getHeadingIndexByBlockNumber(int p_blockNumber) const {
  if (m_headings.isEmpty()) {
    return -1;
  }

  int left = 0, right = m_headings.size() - 1;
  while (left < right) {
    int mid = left + (right - left + 1) / 2;
    int val = m_headings[mid].m_blockNumber;
    if (val == -1) {
      // Search to right.
      for (int i = mid + 1; i <= right; ++i) {
        if (m_headings[i].m_blockNumber != -1) {
          mid = i;
          val = m_headings[i].m_blockNumber;
          break;
        }
      }

      if (val == -1) {
        // Search to left.
        for (int i = mid - 1; i >= left; --i) {
          if (m_headings[i].m_blockNumber != -1) {
            mid = i;
            val = m_headings[i].m_blockNumber;
            break;
          }
        }
      }
    }

    if (val == -1) {
      // No more valid values.
      break;
    }

    if (val == p_blockNumber) {
      return mid;
    } else if (val > p_blockNumber) {
      // Skip the -1 headings.
      // Bad case: [0, 2, 3, 43, 44, -1, 46, 60].
      // If not skipped, [left, right] will be stuck at [4, 5].
      right = mid - 1;
      while (right >= left && m_headings[right].m_blockNumber == -1) {
        --right;
      }
    } else {
      left = mid;
    }
  }

  if (m_headings[left].m_blockNumber <= p_blockNumber && m_headings[left].m_blockNumber != -1) {
    return left;
  }

  return -1;
}

void MarkdownEditor::scrollToHeading(int p_idx) {
  if (p_idx < 0 || p_idx >= m_headings.size()) {
    return;
  }

  if (m_headings[p_idx].m_blockNumber == -1) {
    return;
  }

  scrollToLine(m_headings[p_idx].m_blockNumber, true);
}

void MarkdownEditor::handleContextMenuEvent(QContextMenuEvent *p_event, bool *p_handled,
                                            QScopedPointer<QMenu> *p_menu) {
  const auto &editorConfig = getEditorConfig();

  *p_handled = true;
  p_menu->reset(m_textEdit->createStandardContextMenu(p_event->pos()));
  auto menu = p_menu->data();

  const auto actions = menu->actions();
  QAction *firstAct = actions.isEmpty() ? nullptr : actions.first();
  // QAction *copyAct = WidgetUtils::findActionByObjectName(actions, "edit-copy");
  QAction *pasteAct = WidgetUtils::findActionByObjectName(actions, "edit-paste");

  if (!m_textEdit->hasSelection()) {
    auto readAct = new QAction(tr("&Read"), menu);
    WidgetUtils::addActionShortcutText(readAct,
                                       editorConfig.getShortcut(EditorConfig::Shortcut::EditRead));
    connect(readAct, &QAction::triggered, this, &MarkdownEditor::readRequested);
    menu->insertAction(firstAct, readAct);
    if (firstAct) {
      menu->insertSeparator(firstAct);
    }

    insertContextSensitiveMenu(menu, p_event, firstAct);
  }

  if (pasteAct && pasteAct->isEnabled()) {
    QClipboard *clipboard = QApplication::clipboard();
    const QMimeData *mimeData = clipboard->mimeData();

    // Rich Paste or Plain Text Paste.
    const bool richPasteByDefault =
        editorConfig.getMarkdownEditorConfig().getRichPasteByDefaultEnabled();
    auto altPasteAct =
        new QAction(richPasteByDefault ? tr("Paste as Plain Text") : tr("Rich Paste"), menu);
    WidgetUtils::addActionShortcutText(altPasteAct,
                                       editorConfig.getShortcut(EditorConfig::Shortcut::AltPaste));
    connect(altPasteAct, &QAction::triggered, this, &MarkdownEditor::altPaste);
    WidgetUtils::insertActionAfter(menu, pasteAct, altPasteAct);

    if (mimeData->hasHtml()) {
      // Parse to Markdown and Paste.
      auto parsePasteAct = new QAction(tr("Parse to Markdown and Paste"), menu);
      WidgetUtils::addActionShortcutText(
          parsePasteAct, editorConfig.getShortcut(EditorConfig::Shortcut::ParseToMarkdownAndPaste));
      connect(parsePasteAct, &QAction::triggered, this, &MarkdownEditor::parseToMarkdownAndPaste);
      WidgetUtils::insertActionAfter(menu, altPasteAct, parsePasteAct);
    }
  }

  {
    menu->addSeparator();

    auto snippetAct =
        menu->addAction(tr("Insert Snippet"), this, &MarkdownEditor::applySnippetRequested);
    WidgetUtils::addActionShortcutText(
        snippetAct, editorConfig.getShortcut(EditorConfig::Shortcut::ApplySnippet));
    const bool hasSelection = m_textEdit->hasSelection() &&
                              !m_textEdit->isViewportWidgetFocused() &&
                              !(m_protectedBuffer && m_protectedResourcesRevoked);
    if (hasSelection && !isReadOnly() && m_buffer2 && m_buffer2->isValid() &&
        m_buffer2->isAttachmentSupported() && !m_buffer2->isReadOnly()) {
      auto *promoteAct = menu->addAction(tr("Promote as Attachment"), this,
                                         &MarkdownEditor::promoteSelectionAsAttachment);
      promoteAct->setObjectName(QStringLiteral("promoteAsAttachment"));
    }
    if (hasSelection) {
      auto *addTodoAct = menu->addAction(tr("Add as TODO"));
      addTodoAct->setObjectName(QStringLiteral("addAsTodo"));
      connect(addTodoAct, &QAction::triggered, this, &MarkdownEditor::addSelectionAsTodo,
              Qt::QueuedConnection);
    }
  }

  appendSpellCheckMenu(p_event, menu);
}

void MarkdownEditor::altPaste() {
  const bool richPasteByDefault =
      getEditorConfig().getMarkdownEditorConfig().getRichPasteByDefaultEnabled();

  if (richPasteByDefault) {
    // Paste as plain text.
    m_plainTextPasteAsked = true;
    m_richPasteAsked = false;
  } else {
    // Rich paste.
    m_plainTextPasteAsked = false;
    m_richPasteAsked = true;
  }

  // handleCanInsertFromMimeData() is called before this function. Call it manually.
  if (m_textEdit->canPaste()) {
    m_textEdit->paste();
  }

  m_plainTextPasteAsked = false;
  m_richPasteAsked = false;
}

void MarkdownEditor::addSelectionAsTodo() {
  if (!m_textEdit || !m_textEdit->hasSelection() || m_textEdit->isViewportWidgetFocused() ||
      (m_protectedBuffer && m_protectedResourcesRevoked)) {
    return;
  }
  auto *bufSvc = m_services.get<BufferService>();
  if (m_protectedBuffer && bufSvc && bufSvc->isProtectedLocking()) {
    return;
  }
  const QString selectedText = PromoteAttachmentHelper::extractSelectedText(m_textEdit);
  if (selectedText.trimmed().isEmpty()) {
    return;
  }
  const QPointer<MarkdownEditor> self(this);
  const QString bufferId = m_buffer2 ? m_buffer2->id() : QString();
  AddTodoTasksDialog::SelectionOptions options;
  options.m_fromProtectedNote = m_protectedBuffer;
  if (m_buffer2 && m_buffer2->isValid() && m_buffer2->isFileBacked()) {
    options.m_sourceFilePath = m_buffer2->resolvedPath();
    options.m_sourceNotebookId = m_buffer2->nodeId().notebookId;
  }
  options.m_sourceValid = [self, bufferId]() {
    return self && !(self->m_protectedBuffer && self->m_protectedResourcesRevoked) &&
           (bufferId.isEmpty() || (self->m_buffer2 && self->m_buffer2->id() == bufferId));
  };
  AddTodoTasksDialog::runFromSelection(m_services, selectedText, this, options);
}

void MarkdownEditor::promoteSelectionAsAttachment() {
  if (isReadOnly() || m_textEdit->isViewportWidgetFocused() || !m_textEdit->hasSelection() ||
      !m_buffer2 || !m_buffer2->isValid() || !m_buffer2->isAttachmentSupported() ||
      m_buffer2->isReadOnly() || (m_protectedBuffer && m_protectedResourcesRevoked)) {
    return;
  }

  ServiceLocator *services = &m_services;
  auto *bufSvc = services->get<BufferService>();
  if (!bufSvc) {
    return;
  }

  Buffer2 bufferSnapshot = *m_buffer2;
  const QString bufferId = bufferSnapshot.id();
  const NodeIdentifier nodeId = bufferSnapshot.nodeId();
  const QString resolvedPath = bufferSnapshot.resolvedPath();
  const QString baseDir =
      m_contentPath.isEmpty() ? bufferSnapshot.getResourceBasePath() : m_contentPath;
  const bool prependDot = m_config.getPrependDotInRelativeLink();
  const bool protectedBuffer = m_protectedBuffer;
  const auto selection = m_textEdit->getSelection();
  const QString selectedText = PromoteAttachmentHelper::extractSelectedText(m_textEdit);
  if (!selection.isValid() || baseDir.isEmpty()) {
    return;
  }

  const QPointer<MarkdownEditor> guard(this);
  const QPointer<QObject> bufSvcGuard(bufSvc->asQObject());
  bool contentChanged = false;
  const auto watch = connect(m_textEdit, &vte::VTextEdit::contentsChanged, this,
                             [&contentChanged]() { contentChanged = true; });
  const auto unwatch = qScopeGuard([&]() { QObject::disconnect(watch); });

  const auto current = [&]() {
    if (!guard || !bufSvcGuard || contentChanged || isReadOnly() ||
        m_textEdit->isViewportWidgetFocused() || !m_buffer2 || m_buffer2->id() != bufferId ||
        (m_protectedBuffer && m_protectedResourcesRevoked) ||
        !(m_textEdit->getSelection() == selection)) {
      return false;
    }
    const Buffer2 live = bufSvc->getBufferHandle(bufferId);
    return live.isValid() && live.isAttachmentSupported() && !live.isReadOnly() &&
           live.nodeId() == nodeId && live.resolvedPath() == resolvedPath;
  };

  const QString fileName = PromoteAttachmentHelper::promptForAttachmentFileName(
      this, bufSvc, protectedBuffer, QFileInfo(resolvedPath).suffix());
  if (fileName.isEmpty() || !current()) {
    return;
  }

  const QByteArray expectedUtf8 = selectedText.toUtf8();
  const auto result = AttachmentController::createAttachmentWithContent(services, bufferSnapshot,
                                                                        fileName, selectedText);
  if (!result.isSuccess()) {
    if (!result.filename.isEmpty() && bufSvcGuard) {
      if (!AttachmentController::rollbackCreatedAttachment(services, bufferId, nodeId, resolvedPath,
                                                           result.filename, expectedUtf8) &&
          guard) {
        emit statusMessageRequested(
            tr("Unable to clean up uncommitted attachment: %1").arg(result.filename));
      }
    }
    if (guard && !result.errorMessage.isEmpty()) {
      emit statusMessageRequested(result.errorMessage);
    }
    return;
  }

  const QString link = AttachmentController::formatMarkdownAttachmentLink(
      baseDir, result.absolutePath, result.filename, prependDot);
  const bool verified = AttachmentController::verifyCreatedAttachmentMatches(
      services, bufferId, nodeId, resolvedPath, result.filename, expectedUtf8);
  if (!current() || !verified || link.isEmpty() ||
      !PromoteAttachmentHelper::replaceSelection(this, link)) {
    if (bufSvcGuard) {
      if (!AttachmentController::rollbackCreatedAttachment(services, bufferId, nodeId, resolvedPath,
                                                           result.filename, expectedUtf8) &&
          guard) {
        emit statusMessageRequested(
            tr("Unable to clean up uncommitted attachment: %1").arg(result.filename));
      }
    }
    return;
  }
}

void MarkdownEditor::setupShortcuts() {
  const auto &editorConfig = getEditorConfig();

  // Alt paste.
  {
    auto shortcut = WidgetUtils::createShortcut(
        editorConfig.getShortcut(EditorConfig::Shortcut::AltPaste), this);
    if (shortcut) {
      connect(shortcut, &QShortcut::activated, this, &MarkdownEditor::altPaste);
    }
  }

  // Parse to Markdown and Paste.
  {
    auto shortcut = WidgetUtils::createShortcut(
        editorConfig.getShortcut(EditorConfig::Shortcut::ParseToMarkdownAndPaste), this);
    if (shortcut) {
      connect(shortcut, &QShortcut::activated, this, &MarkdownEditor::parseToMarkdownAndPaste);
    }
  }
}

void MarkdownEditor::parseToMarkdownAndPaste() {
  if (isReadOnly()) {
    return;
  }

  QClipboard *clipboard = QApplication::clipboard();
  const QMimeData *mimeData = clipboard->mimeData();
  QString html(mimeData->html());
  if (!html.isEmpty()) {
    emit htmlToMarkdownRequested(0, ++m_timeStamp, html);
  }
}

void MarkdownEditor::handleHtmlToMarkdownData(quint64 p_id, TimeStamp p_timeStamp,
                                              const QString &p_text) {
  Q_UNUSED(p_id);
  if (m_timeStamp == p_timeStamp && !p_text.isEmpty()) {
    QString text(p_text);

    const auto &editorConfig = getEditorConfig().getMarkdownEditorConfig();
    if (!m_protectedBuffer && editorConfig.getFetchImagesInParseAndPaste()) {
      fetchImagesToLocalAndReplace(text);
    }

    insertText(text);
  }
}

static QString purifyImageTitle(QString p_title) {
  return p_title.remove(QRegularExpression("[\\r\\n\\[\\]]"));
}

void MarkdownEditor::fetchImagesToLocalAndReplace(QString &p_text) {
  if (m_protectedBuffer) {
    return;
  }
  const auto allTypes = vte::MarkdownLink::TypeFlag::LocalRelativeInternal |
                        vte::MarkdownLink::TypeFlag::LocalRelativeExternal |
                        vte::MarkdownLink::TypeFlag::LocalAbsolute |
                        vte::MarkdownLink::TypeFlag::QtResource |
                        vte::MarkdownLink::TypeFlag::Remote;
  auto infos = vte::MarkdownUtils::fetchImageLinks(p_text, getBasePath(), allTypes);
  if (infos.isEmpty()) {
    return;
  }

  // This rewrites whole REGIONS, not destinations, so it needs region order --
  // not the destination order fetchImageLinks() sorts by. Descending, so a
  // replacement never disturbs a region still to be visited. Reference-style
  // images have no destination span but a perfectly good region, and are
  // rewritten into inline links like any other.
  std::sort(infos.begin(), infos.end(),
            [](const vte::MarkdownLink &p_a, const vte::MarkdownLink &p_b) {
              return p_a.m_regionStart > p_b.m_regionStart;
            });

  // CommonMark allows an image inside another image's description
  // (`![foo ![bar](/a)](/b)`), and cmark reports both, with the inner region
  // CONTAINED in the outer one. Rewriting the inner first would leave the
  // outer's stored end offset stale and corrupt the text around it -- and the
  // inner image is not rendered anyway: it is alt-text syntax, which the outer
  // replacement flattens into its title. Keep only outermost images.
  {
    QVector<vte::MarkdownLink> outermost;
    outermost.reserve(infos.size());
    for (const auto &info : infos) {
      bool nested = false;
      for (const auto &other : infos) {
        if (&other == &info) {
          continue;
        }
        if (other.m_regionStart <= info.m_regionStart && info.m_regionEnd <= other.m_regionEnd &&
            (other.m_regionStart != info.m_regionStart || other.m_regionEnd != info.m_regionEnd)) {
          nested = true;
          break;
        }
      }
      if (!nested) {
        outermost.append(info);
      }
    }
    infos = outermost;
  }

  MarkdownLinkRewriter edits(p_text);
  QProgressDialog proDlg(tr("Fetching images to local..."), tr("Abort"), 0, infos.size(), this);
  proDlg.setWindowModality(Qt::WindowModal);
  proDlg.setWindowTitle(tr("Fetch Images To Local"));

  QRegularExpression zhihuRegExp("^https?://www\\.zhihu\\.com/equation\\?tex=(.+)$");

  for (int i = 0; i < infos.size(); ++i) {
    proDlg.setValue(i);
    if (proDlg.wasCanceled()) {
      break;
    }

    const auto &info = infos[i];
    if (info.m_regionStart < 0 || info.m_regionEnd > p_text.size() ||
        info.m_regionEnd <= info.m_regionStart) {
      continue;
    }

    const QString imageTitle = purifyImageTitle(info.m_alt.trimmed());
    QString imageUrl = info.m_urlInLink;

    qDebug() << "fetching image link"
             << p_text.mid(info.m_regionStart, info.m_regionEnd - info.m_regionStart);

    const int maxUrlLength = 100;
    QString urlToDisplay(imageUrl);
    if (urlToDisplay.size() > maxUrlLength) {
      urlToDisplay = urlToDisplay.left(maxUrlLength) + "...";
    }
    proDlg.setLabelText(tr("Fetching image (%1)").arg(urlToDisplay));

    // Handle equation from zhihu.com like http://www.zhihu.com/equation?tex=P.
    QRegularExpressionMatch zhihuMatch;
    if (imageUrl.indexOf(zhihuRegExp, 0, &zhihuMatch) != -1) {
      QString tex = zhihuMatch.captured(1).trimmed();

      // Remove the +.
      tex.replace(QChar('+'), " ");

      tex = QUrl::fromPercentEncoding(tex.toUtf8());
      if (tex.isEmpty()) {
        continue;
      }

      tex = "$" + tex + "$";
      edits.replace(info.m_regionStart, info.m_regionEnd, tex);
      continue;
    }

    // Only handle absolute file path or network path.
    QString srcImagePath;
    QFileInfo fileInfo(WebUtils::purifyUrl(imageUrl));

    // For network image.
    QScopedPointer<QTemporaryFile> tmpFile;

    if (fileInfo.exists()) {
      if (fileInfo.isAbsolute()) {
        // Absolute local path.
        srcImagePath = fileInfo.absoluteFilePath();
      }
    } else {
      // Network path.
      // Prepend the protocol if missing.
      if (imageUrl.startsWith(QStringLiteral("//"))) {
        imageUrl.prepend(QStringLiteral("https:"));
      }
      QByteArray data = NetworkAccess::request(QUrl(imageUrl)).m_data;
      if (!data.isEmpty()) {
        // Prefer the suffix from the real data.
        auto suffix = ImageUtils::guessImageSuffix(data);
        if (suffix.isEmpty()) {
          suffix = fileInfo.suffix();
        } else if (fileInfo.suffix() != suffix) {
          qWarning() << "guess a different suffix from image data" << fileInfo.suffix() << suffix;
        }
        tmpFile.reset(FileUtils2::createTemporaryFile(suffix));
        if (tmpFile->open() && tmpFile->write(data) > -1) {
          srcImagePath = tmpFile->fileName();
        }

        // Need to close it explicitly to flush cache of small file.
        tmpFile->close();
      }
    }

    if (srcImagePath.isEmpty()) {
      continue;
    }

    // Insert image without inserting text.
    QString urlInLink;
    bool ret =
        insertImageToBufferFromLocalFile(imageTitle, QString(), srcImagePath, false, &urlInLink);
    if (!ret || urlInLink.isEmpty()) {
      continue;
    }

    if (info.hasUrlSpan()) {
      // Preserve inline Markdown labels, titles and all non-src HTML attributes.
      addImageDestination(edits, info, urlInLink);
      continue;
    }

    // Fetch converts reference images to inline images without altering a shared definition.
    QString titleText;
    if (!info.m_title.isEmpty()) {
      titleText = QStringLiteral(" \"%1\"").arg(info.m_title);
    }
    const auto newLink =
        QStringLiteral("![%1](%2%3)")
            .arg(imageTitle, MarkdownLinkRewriter::spellDestination(urlInLink), titleText);
    edits.replace(info.m_regionStart, info.m_regionEnd, newLink);
  }

  p_text = edits.rewritten();
  proDlg.setValue(infos.size());
}

void MarkdownEditor::updateTagCompletion() {
  if (!m_config.getAutoTagCompletionEnabled()) {
    if (m_tagCompleter) {
      abortCompletion();
      m_tagCompleter.reset();
    }
    return;
  }
  if (!m_tagCompleter && m_buffer2 && m_buffer2->isValid() && !m_protectedBuffer &&
      !m_buffer2->isReadOnly() && !m_buffer2->isMemoryBacked() && m_buffer2->nodeId().isValid()) {
    m_tagCompleter.reset(
        new MarkdownTagCompleter(m_services, this, m_buffer2->nodeId().notebookId));
  }
}

void MarkdownEditor::updateFromConfig(bool p_initialized) {
  zoom(m_services.get<ConfigMgr2>()->getSessionConfig().getTextEditorZoomDelta());
  updateTagCompletion();

  if (p_initialized) {
    getHighlighter()->updateHighlight();
  }
}

void MarkdownEditor::setupTableHelper() {
  m_tableHelper = new MarkdownTableHelper(this, getEditorConfig().getMarkdownEditorConfig(), this);
  connect(getHighlighter(), &vte::MarkdownHighlighter::tableBlocksUpdated, m_tableHelper,
          &MarkdownTableHelper::updateTableBlocks);
}

void MarkdownEditor::setImageHostController(ImageHostController *p_controller) {
  if (m_imageHostController == p_controller) {
    return;
  }
  clearPendingImageUploads();
  if (m_imageHostController) {
    disconnect(m_imageHostController, &ImageHostController::uploadFinished, this,
               &MarkdownEditor::onUploadFinished);
  }
  m_imageHostController = p_controller;
  if (m_imageHostController) {
    connect(m_imageHostController, &ImageHostController::uploadFinished, this,
            &MarkdownEditor::onUploadFinished);
  }
}

int MarkdownEditor::saveToImageHost(const QByteArray &p_imageData, const QString &p_destFileName,
                                    const QString &p_title, const QString &p_altText, int p_width,
                                    int p_height, quint64 p_requestId) {
  if (p_imageData.isEmpty() || isReadOnly() || m_protectedBuffer || !m_imageHostController ||
      (m_buffer2 && (!m_buffer2->isValid() || m_buffer2->isReadOnly()))) {
    return -1;
  }
  // Generate remote path: <name of the note's own folder>/<destFileName>.
  // m_contentPath is the note's parent DIRECTORY (see setContentPath()).
  const QString remotePath = ImageHostPath::remotePath(m_contentPath, p_destFileName);
  int token = m_imageHostController->uploadAsync(p_imageData, remotePath);
  if (token < 0) {
    return -1;
  }
  PlaceholderInfo info;
  if (!p_requestId) {
    info.placeholderMarkdown = generatePlaceholder(token, p_destFileName);
  }
  info.destFileName = p_destFileName;
  info.title = p_title;
  info.altText = p_altText;
  info.requestId = p_requestId;
  info.width = p_width;
  info.height = p_height;
  info.data = p_imageData;
  m_pendingUploads.insert(token, info);
  if (!p_requestId) {
    m_textEdit->insertPlainText(info.placeholderMarkdown + "\n");
  }
  return token;
}

void MarkdownEditor::clearPendingImageUploads(bool p_tableOnly) {
  for (auto it = m_pendingUploads.begin(); it != m_pendingUploads.end();) {
    if (p_tableOnly && !it->requestId) {
      ++it;
      continue;
    }
    if (it->requestId) {
      cancelImageInsertion(it->requestId);
    }
    it->data.fill('\0');
    it = m_pendingUploads.erase(it);
  }
}

// Thin forwarders. The logic lives in ImageUploadPlaceholder so it can be
// gated directly -- MarkdownEditor is not compiled by any test target.
QString MarkdownEditor::generatePlaceholder(int p_token, const QString &p_fileName) {
  return ImageUploadPlaceholder::generate(p_token, p_fileName);
}

QString MarkdownEditor::replacePlaceholder(const QString &p_content, int p_token,
                                           const QString &p_realUrl, const QString &p_title,
                                           int p_width, int p_height) {
  return ImageUploadPlaceholder::replace(p_content, p_token, p_realUrl, p_title, p_width, p_height);
}

QString MarkdownEditor::removePlaceholder(const QString &p_content, int p_token) {
  return ImageUploadPlaceholder::remove(p_content, p_token);
}
void MarkdownEditor::onUploadFinished(int p_token, const ImageHostAsyncResult &p_result) {
  auto it = m_pendingUploads.find(p_token);
  if (it == m_pendingUploads.end()) {
    return;
  }
  auto info = std::move(it.value());
  m_pendingUploads.erase(it);
  if (isReadOnly() || m_protectedBuffer ||
      (m_buffer2 && (!m_buffer2->isValid() || m_buffer2->isReadOnly()))) {
    if (info.requestId) {
      cancelImageInsertion(info.requestId);
    }
    info.data.fill('\0');
    return;
  }

  const bool success = p_result.success && !p_result.url.isEmpty();
  if (success) {
    // Hand the uploaded bytes to the preview manager BEFORE the text edit: the
    // edit triggers the re-highlight that produces the image link, so the seed
    // must already be present when the preview resolves the URL.
    if (auto *previewMgr = getPreviewMgr()) {
      previewMgr->seedImageData(p_result.url, info.data);
    }
  }
  info.data.fill('\0');
  if (info.requestId) {
    if (success &&
        completeImageInsertion(info.requestId,
                               formatTableImageSource(info.requestId, info.title, p_result.url,
                                                      info.altText, info.width, info.height))) {
      emit imageInserted(p_result.url, p_result.url);
    } else {
      cancelImageInsertion(info.requestId);
      if (!success) {
        qWarning() << "Image host upload failed:" << p_result.errorMessage;
      }
    }
    // The captured target is authoritative, including on failure: never touch
    // the outer document or fall back to its current cursor.
    return;
  }

  if (success) {
    auto doc = m_textEdit->document();
    QString content = doc->toPlainText();
    QString newContent = replacePlaceholder(content, p_token, p_result.url, info.destFileName,
                                            info.width, info.height);
    if (newContent != content) {
      QTextCursor cursor(doc);
      cursor.beginEditBlock();
      cursor.select(QTextCursor::Document);
      cursor.insertText(newContent);
      cursor.endEditBlock();
    }
    emit imageInserted(p_result.url, p_result.url);
  } else {
    auto doc = m_textEdit->document();
    QString content = doc->toPlainText();
    QString newContent = removePlaceholder(content, p_token);
    if (newContent != content) {
      QTextCursor cursor(doc);
      cursor.beginEditBlock();
      cursor.select(QTextCursor::Document);
      cursor.insertText(newContent);
      cursor.endEditBlock();
    }
    qWarning() << "Image host upload failed:" << p_result.errorMessage;
  }
}

void MarkdownEditor::insertContextSensitiveMenu(QMenu *p_menu, QContextMenuEvent *p_event,
                                                QAction *p_before) {
  const bool keyboard = p_event && p_event->reason() == QContextMenuEvent::Keyboard;
  const QPoint viewportPos = keyboard || !p_event ? QPoint(-1, -1) : p_event->pos();
  auto cursor = keyboard ? m_textEdit->textCursor() : m_textEdit->cursorForPosition(viewportPos);
  const int pos = cursor.position();
  const auto block = cursor.block();

  const bool hasImage = prependImageMenu(p_menu, p_before, pos, block, viewportPos);
  const bool hasLink = prependLinkMenu(p_menu, p_before, pos);
  if (hasImage || hasLink) {
    return;
  }

  const bool hasPreview = prependInPlacePreviewMenu(p_menu, p_before, pos, block, viewportPos);
  const bool hasHeader = prependHeaderMenu(p_menu, p_before, pos, block);
  if (hasPreview && !hasHeader) {
    p_menu->insertSeparator(p_before);
  }
}

void MarkdownEditor::viewImage(const QString &p_destination) {
  if (p_destination.isEmpty()) {
    return;
  }
  if (m_protectedBuffer) {
    const auto generation = m_protectedResourceGeneration;
    if (m_protectedResourcesRevoked || generation != m_protectedResourceGeneration) {
      return;
    }
    QByteArray bytes;
    QByteArray mime;
    const bool valid = readProtectedImage(p_destination, bytes, &mime);
    if (!valid || m_protectedResourcesRevoked || generation != m_protectedResourceGeneration) {
      bytes.fill('\0');
      bytes.clear();
      emit statusMessageRequested(tr("This image is blocked or unavailable"));
      return;
    }
    auto base64 = bytes.toBase64();
    bytes.fill('\0');
    bytes.clear();
    const auto url = QStringLiteral("data:%1;base64,%2")
                         .arg(QString::fromLatin1(mime), QString::fromLatin1(base64));
    base64.fill('\0');
    base64.clear();
    emit imageViewRequested(url);
    return;
  }

  const QString imgPath = vte::MarkdownUtils::linkUrlToPath(getBasePath(), p_destination);
  auto url = PathUtils::pathToUrl(imgPath);
  if (url.scheme().isEmpty() && !url.host().isEmpty()) {
    url.setScheme(QStringLiteral("https"));
  } else if (url.isRelative()) {
    url = QUrl::fromLocalFile(QDir(getBasePath()).absolutePath() + QLatin1Char('/')).resolved(url);
  }
  emit imageViewRequested(url.toString(QUrl::FullyEncoded));
}

bool MarkdownEditor::prependImageMenu(QMenu *p_menu, QAction *p_before, int p_cursorPos,
                                      const QTextBlock &p_block, const QPoint &p_viewportPos) {
  const auto text = p_block.text();

  // Positional query against the live document, so the spans computed by the
  // parse that produced the on-screen highlighting are reused directly. There
  // is no second parser here: the destination arrives already resolved.
  const auto &links = getHighlighter()->getImageLinks();
  int index = -1;
  const auto hit =
      ImageLinkLookup::imageLinkAt(links, p_cursorPos, p_block.position(), text.size(), &index);
  if (hit == ImageLinkLookup::ImageLinkHit::None) {
    return false;
  }

  // An image with no destination at all (a reference-style image, or `![a]()`)
  // is recognised as an image but offers no actions -- every action below needs
  // a resolvable path. Multiline images (SpansBeyondBlock) can still be viewed
  // and copied, while Resize Image stays restricted to single-block spans.
  if (index < 0 || links[index].m_destination.isEmpty()) {
    return true;
  }
  const bool singleBlock = hit != ImageLinkLookup::ImageLinkHit::SpansBeyondBlock &&
                           links[index].m_region.m_startPos >= p_block.position() &&
                           links[index].m_region.m_endPos <= p_block.position() + text.size();
  const bool canResize = !isReadOnly() && singleBlock;
  const auto link = links[index];
  populateImageMenuActions(
      p_menu, p_before, link, canResize, [this, link]() { setImageSize(link); },
      [this]() { typeImage(); },
      [this, p_cursorPos, p_block, p_viewportPos](QMenu *p_targetMenu, QAction *p_targetBefore) {
        prependInPlacePreviewMenu(p_targetMenu, p_targetBefore, p_cursorPos, p_block,
                                  p_viewportPos);
      });

  return true;
}

void MarkdownEditor::handleTableImageContextMenu(QMenu *p_menu, QAction *p_before,
                                                 const vte::TableImageContext &p_context) {
  if (!p_menu || p_context.m_link.m_destination.isEmpty()) {
    return;
  }

  const bool canMutate = !isReadOnly() && !p_context.m_readOnly && p_context.m_editToken != 0;
  const quint64 editToken = p_context.m_editToken;
  const auto generation = m_protectedResourceGeneration;
  // Never retain a decrypted preview pixmap in popup callbacks for protected buffers.
  vte::TableImageContext resizeContext = p_context;
  if (m_protectedBuffer) {
    resizeContext.m_previewImage = QPixmap();
  }
  const QPixmap previewImage = m_protectedBuffer ? QPixmap() : p_context.m_previewImage;
  const QRgb previewBackground = p_context.m_previewBackgroundColor;

  std::function<void()> importCallback;
  if (canMutate) {
    importCallback = [this, editToken, generation]() {
      if (isReadOnly() || (m_protectedBuffer && (m_protectedResourcesRevoked ||
                                                 generation != m_protectedResourceGeneration))) {
        return;
      }
      const quint64 requestId = beginTableImageReplacement(editToken);
      if (requestId == 0) {
        return;
      }
      showImageInsertDialog(requestId, QString());
    };
  }

  populateImageMenuActions(
      p_menu, p_before, p_context.m_link, canMutate,
      [this, resizeContext]() { setTableImageSize(resizeContext); }, importCallback,
      [this, previewImage, previewBackground](QMenu *p_targetMenu, QAction *p_targetBefore) {
        if (previewImage.isNull()) {
          return;
        }
        auto *act = new QAction(tr("Copy In-Place Preview"), p_targetMenu);
        connect(act, &QAction::triggered, this, [this, previewImage, previewBackground]() {
          QColor color(previewBackground);
          if (previewBackground == 0) {
            color = m_textEdit->palette().color(QPalette::Base);
          }
          QImage img(previewImage.size(), QImage::Format_ARGB32);
          img.fill(color);
          QPainter painter(&img);
          painter.drawPixmap(img.rect(), previewImage);
          painter.end();

          auto clipboard = QApplication::clipboard();
          clipboard->clear();
          ClipboardUtils::setImageToClipboard(clipboard, img);
        });
        p_targetMenu->insertAction(p_targetBefore, act);
      });
}

void MarkdownEditor::populateImageMenuActions(
    QMenu *p_menu, QAction *p_before, const vte::md::ImageLinkInfo &p_link, bool p_canResize,
    const std::function<void()> &p_resizeCallback, const std::function<void()> &p_importCallback,
    const std::function<void(QMenu *, QAction *)> &p_inPlacePreviewFallback) {
  if (m_protectedBuffer) {
    const auto resource = p_link.m_destination;
    const auto generation = m_protectedResourceGeneration;
    {
      auto *viewAction = new QAction(tr("&View Image"), p_menu);
      connect(viewAction, &QAction::triggered, this, [this, resource, generation]() {
        if (!m_protectedResourcesRevoked && generation == m_protectedResourceGeneration) {
          viewImage(resource);
        }
      });
      p_menu->insertAction(p_before, viewAction);
    }
    {
      auto *copyAction = new QAction(tr("Copy Ima&ge"), p_menu);
      connect(copyAction, &QAction::triggered, this, [this, resource, generation]() {
        if (m_protectedResourcesRevoked || generation != m_protectedResourceGeneration) {
          return;
        }
        QByteArray bytes;
        if (!readProtectedImage(resource, bytes)) {
          emit statusMessageRequested(tr("This image is blocked or unavailable"));
          return;
        }
        auto image = QImage::fromData(bytes);
        bytes.fill('\0');
        if (!image.isNull()) {
          ClipboardUtils::setImageToClipboard(QApplication::clipboard(), image);
        }
      });
      p_menu->insertAction(p_before, copyAction);
    }
    if (!isReadOnly() && p_importCallback) {
      auto *importAction = new QAction(tr("Import Image..."), p_menu);
      connect(importAction, &QAction::triggered, this, p_importCallback);
      p_menu->insertAction(p_before, importAction);
    }
    auto *copyAddress = new QAction(tr("Copy Image Address"), p_menu);
    connect(copyAddress, &QAction::triggered, this, [this, resource, generation]() {
      if (!m_protectedResourcesRevoked && generation == m_protectedResourceGeneration) {
        ClipboardUtils::setLinkToClipboard(resource);
      }
    });
    p_menu->insertAction(p_before, copyAddress);
    if (p_canResize && p_resizeCallback) {
      auto *size = new QAction(tr("Resize Image"), p_menu);
      connect(size, &QAction::triggered, this, [this, p_resizeCallback, generation]() {
        if (!m_protectedResourcesRevoked && generation == m_protectedResourceGeneration) {
          p_resizeCallback();
        }
      });
      p_menu->insertAction(p_before, size);
    }
    p_menu->insertSeparator(p_before);
    return;
  }

  const QString imgPath = vte::MarkdownUtils::linkUrlToPath(getBasePath(), p_link.m_destination);

  {
    const QString destination = p_link.m_destination;
    auto act = new QAction(tr("&View Image"), p_menu);
    connect(act, &QAction::triggered, this, [this, destination]() { viewImage(destination); });
    p_menu->insertAction(p_before, act);
  }

  if (QFileInfo::exists(imgPath)) {
    // Local image.
    auto act = new QAction(tr("Copy Ima&ge"), p_menu);
    connect(act, &QAction::triggered, p_menu, [imgPath]() {
      auto clipboard = QApplication::clipboard();
      clipboard->clear();

      // Copy local GIF to clipboard to ensure no frame loss
      if (imgPath.endsWith(QStringLiteral(".gif"), Qt::CaseInsensitive) &&
          FileUtils2::existsCaseInsensitive(imgPath)) {
        ClipboardUtils::setLocalFileToClipboard(clipboard, imgPath, QClipboard::Clipboard);
        return;
      }

      auto img = ImageUtils::imageFromFile(imgPath);
      if (!img.isNull()) {
        ClipboardUtils::setImageToClipboard(clipboard, img);
      }
    });
    p_menu->insertAction(p_before, act);
  } else if (p_inPlacePreviewFallback) {
    // Online image: offer Copy In-Place Preview when available.
    p_inPlacePreviewFallback(p_menu, p_before);
  }

  {
    auto act = new QAction(tr("Copy Image Address"), p_menu);
    connect(act, &QAction::triggered, p_menu,
            [imgPath]() { ClipboardUtils::setLinkToClipboard(imgPath); });
    p_menu->insertAction(p_before, act);
  }

  if (p_canResize && p_resizeCallback) {
    // Enabled for BOTH syntaxes: setting a size on a Markdown image converts it
    // to HTML, clearing it on an HTML image may convert it back.
    auto act = new QAction(tr("Resize Image"), p_menu);
    connect(act, &QAction::triggered, this, p_resizeCallback);
    p_menu->insertAction(p_before, act);
  }

  p_menu->insertSeparator(p_before);
}

namespace {
// Whether @p_candidate is a lossless Markdown spelling of the given values.
//
// A verified ROUND TRIP, not a character blacklist: a blacklist is provably
// insufficient, because a bare `a\_b.png` destination parses back as `a_b.png`
// -- a silently different file. The round trip compares only the EFFECTIVE
// (first-wins) values, so it cannot observe a discarded duplicate attribute;
// the caller must separately require !hasDuplicateAttrs().
bool markdownRoundTrips(const QString &p_candidate, const QString &p_basePath, const QString &p_url,
                        const QString &p_alt, const QString &p_title) {
  const auto flags = vte::MarkdownLink::TypeFlag::LocalRelativeInternal |
                     vte::MarkdownLink::TypeFlag::LocalRelativeExternal |
                     vte::MarkdownLink::TypeFlag::LocalAbsolute |
                     vte::MarkdownLink::TypeFlag::QtResource | vte::MarkdownLink::TypeFlag::Remote;
  const auto links = vte::MarkdownUtils::fetchImageLinks(p_candidate, p_basePath, flags);
  if (links.size() != 1) {
    return false;
  }

  const auto &link = links.first();
  return link.m_syntax == vte::MarkdownLink::Syntax::Markdown && link.m_regionStart == 0 &&
         link.m_regionEnd == p_candidate.size() && link.m_urlInLink == p_url &&
         link.m_alt == p_alt && link.m_title == p_title;
}

QVector<SpanEdit> computeImageSizeEdits(const vte::md::ImageLinkInfo &p_link,
                                        const QString &p_content, const QString &p_basePath,
                                        bool p_protectedBuffer, bool p_allowMarkdownConversion,
                                        int p_newWidth, int p_newHeight) {
  const int regionStart = p_link.m_region.m_startPos;
  const int regionEnd = p_link.m_region.m_endPos;
  const QString region = p_content.mid(regionStart, regionEnd - regionStart);
  QVector<SpanEdit> edits;

  if (p_link.m_syntax == vte::md::ImageLinkInfo::Syntax::Markdown) {
    if (p_newWidth <= 0 && p_newHeight <= 0) {
      if (p_link.m_width <= 0 && p_link.m_height <= 0) {
        // No declared size, so nothing to remove.
        return edits;
      }
      // A Markdown image CAN carry a size, via the `=WxH` extension this editor
      // parses and previews. Dropping it keeps the Markdown form -- converting
      // to HTML here would be the opposite of what the user asked for.
      edits.append({regionStart, regionEnd,
                    vte::MarkdownUtils::generateImageLink(p_link.m_alt, p_link.m_destination,
                                                          p_link.m_title, 0, 0)});
    } else {
      edits.append({regionStart, regionEnd,
                    vte::MarkdownUtils::generateImageTag(p_link.m_alt, p_link.m_destination,
                                                         p_link.m_title, p_newWidth, p_newHeight)});
    }
    return edits;
  }

  vte::RawTextState state;
  const auto tags = vte::scanHtmlImgTags(region, regionStart, &state);
  if (tags.size() != 1) {
    if (!p_protectedBuffer) {
      qWarning() << "skipped resizing an HTML image whose tag could not be re-scanned"
                 << p_link.m_destination;
    }
    return edits;
  }
  const auto &tag = tags.first();
  if (!tag.attr("src")) {
    return edits;
  }

  const bool wantsSize = p_newWidth > 0 || p_newHeight > 0;
  if (!wantsSize && p_allowMarkdownConversion && !tag.hasUnknownAttrs() &&
      !tag.hasDuplicateAttrs()) {
    // Only convert back to Markdown when the conversion is VERIFIABLY
    // lossless. Both gates are needed: the round trip checks the effective
    // values, the duplicate check catches a value it could never see.
    const QString candidate =
        vte::MarkdownUtils::generateImageLink(tag.alt(), tag.src(), tag.title(), 0, 0);
    if (markdownRoundTrips(candidate, p_basePath, tag.src(), tag.alt(), tag.title())) {
      edits.append({regionStart, regionEnd, candidate});
    }
  }

  if (edits.isEmpty()) {
    // Edit the dimensions in place, keeping every attribute VNote did not
    // author. planHtmlImageSizeEdits() owns the duplicate, insertion and
    // ordering rules, and is tested directly.
    edits = planHtmlImageSizeEdits(p_content, regionStart, tag, p_newWidth, p_newHeight);
  }
  return edits;
}
} // namespace

void MarkdownEditor::setImageSize(const vte::md::ImageLinkInfo &p_link) {
  if (isReadOnly()) {
    return;
  }
  const quint64 generation = m_protectedResourceGeneration;
  const int regionStart = p_link.m_region.m_startPos;
  const int regionEnd = p_link.m_region.m_endPos;
  bool stillCurrent = false;
  for (const auto &live : getHighlighter()->getImageLinks()) {
    if (live.m_region.m_startPos == regionStart && live.m_region.m_endPos == regionEnd &&
        live.m_destination == p_link.m_destination && live.m_syntax == p_link.m_syntax &&
        live.m_alt == p_link.m_alt && live.m_title == p_link.m_title &&
        live.m_width == p_link.m_width && live.m_height == p_link.m_height) {
      stillCurrent = true;
      break;
    }
  }
  if (!stillCurrent) {
    return;
  }
  const QString content = m_textEdit->document()->toPlainText();
  if (regionStart < 0 || regionEnd > content.size() || regionEnd <= regionStart) {
    return;
  }
  const QString region = content.mid(regionStart, regionEnd - regionStart);

  QSize previewFallbackSize;
  if (p_link.m_width <= 0 || p_link.m_height <= 0) {
    // Reuse an already-loaded preview for remote images; never fetch just to resize.
    const auto block = m_textEdit->document()->findBlock(regionStart);
    const auto data = vte::TextBlockData::get(block);
    const auto previews = data ? data->getBlockPreviewData() : nullptr;
    if (previews) {
      const int startInBlock = regionStart - block.position();
      const int endInBlock = regionEnd - block.position();
      for (const auto *preview : previews->getPreviewData()) {
        const auto *image = preview->getImageData();
        if (preview->source() == vte::PreviewData::ImageLink && image &&
            image->m_startPos == startInBlock && image->m_endPos == endInBlock) {
          previewFallbackSize = image->m_imageSize;
          break;
        }
      }
    }
  }
  const QSize imageSize = resolveImageSize(p_link, previewFallbackSize);
  ImageSizeDialog dialog(tr("Resize Image"), p_link.m_width, p_link.m_height, imageSize, this);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }
  if (isReadOnly() || (m_protectedBuffer && (m_protectedResourcesRevoked ||
                                             generation != m_protectedResourceGeneration))) {
    return;
  }
  const QString currentContent = m_textEdit->document()->toPlainText();
  if (regionEnd > currentContent.size() ||
      currentContent.mid(regionStart, regionEnd - regionStart) != region) {
    return;
  }

  const int newWidth = dialog.getImageWidth();
  const int newHeight = dialog.getImageHeight();

  const auto edits = computeImageSizeEdits(p_link, currentContent, getBasePath(), m_protectedBuffer,
                                           true, newWidth, newHeight);

  if (edits.isEmpty()) {
    return;
  }

  // Already in application order: each whole-region branch above appends
  // exactly ONE edit, and planHtmlImageSizeEdits() sorts before returning.
  auto cursor = m_textEdit->textCursor();
  cursor.beginEditBlock();
  for (const auto &edit : edits) {
    cursor.setPosition(edit.m_start);
    cursor.setPosition(edit.m_end, QTextCursor::KeepAnchor);
    cursor.insertText(edit.m_text);
  }
  cursor.endEditBlock();
}

QSize MarkdownEditor::resolveImageSize(const vte::md::ImageLinkInfo &p_link,
                                       const QSize &p_fallbackPreviewSize) const {
  QSize imageSize(p_link.m_width, p_link.m_height);
  if (!imageSize.isEmpty()) {
    return imageSize;
  }

  if (m_protectedBuffer) {
    QByteArray bytes;
    if (readProtectedImage(p_link.m_destination, bytes)) {
      QBuffer buffer(&bytes);
      buffer.open(QIODevice::ReadOnly);
      QImageReader reader(&buffer);
      reader.setDecideFormatFromContent(true);
      imageSize = reader.size();
    }
    bytes.fill('\0');
    bytes.clear();
  } else {
    const auto path = vte::MarkdownUtils::linkUrlToPath(getBasePath(), p_link.m_destination);
    if (QFileInfo::exists(path)) {
      QImageReader reader(path);
      reader.setDecideFormatFromContent(true);
      imageSize = reader.size();
    }
  }

  if (imageSize.isEmpty()) {
    imageSize = p_fallbackPreviewSize;
  }
  return imageSize;
}

void MarkdownEditor::setTableImageSize(const vte::TableImageContext &p_context) {
  if (isReadOnly() || p_context.m_readOnly || p_context.m_editToken == 0) {
    return;
  }
  const quint64 generation = m_protectedResourceGeneration;
  const int regionStart = p_context.m_link.m_region.m_startPos;
  const int regionEnd = p_context.m_link.m_region.m_endPos;
  if (regionStart < 0 || regionEnd > p_context.m_cellSource.size() || regionEnd <= regionStart) {
    return;
  }

  const QSize imageSize = resolveImageSize(p_context.m_link, p_context.m_previewImageSize);
  ImageSizeDialog dialog(tr("Resize Image"), p_context.m_link.m_width, p_context.m_link.m_height,
                         imageSize, this);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }
  if (isReadOnly() || (m_protectedBuffer && (m_protectedResourcesRevoked ||
                                             generation != m_protectedResourceGeneration))) {
    return;
  }

  const int newWidth = dialog.getImageWidth();
  const int newHeight = dialog.getImageHeight();
  const auto edits = computeImageSizeEdits(p_context.m_link, p_context.m_cellSource, getBasePath(),
                                           m_protectedBuffer, p_context.m_allowMarkdownSyntax,
                                           newWidth, newHeight);
  if (edits.isEmpty()) {
    return;
  }

  QString newRegion = p_context.m_cellSource.mid(regionStart, regionEnd - regionStart);
  for (const auto &edit : edits) {
    newRegion.replace(edit.m_start - regionStart, edit.m_end - edit.m_start, edit.m_text);
  }
  newRegion.replace(QStringLiteral("\r\n"), QStringLiteral("&#10;"));
  newRegion.replace(QLatin1Char('\n'), QStringLiteral("&#10;"));
  newRegion.replace(QLatin1Char('\r'), QStringLiteral("&#10;"));
  replaceTableCellImage(p_context.m_editToken, newRegion);
}
bool MarkdownEditor::prependInPlacePreviewMenu(QMenu *p_menu, QAction *p_before, int p_cursorPos,
                                               const QTextBlock &p_block,
                                               const QPoint &p_viewportPos) {
  const auto *imageData = previewImageAt(p_block, p_cursorPos, p_viewportPos);
  if (!imageData) {
    return false;
  }

  QPixmap image;
  QString protectedImageName;
  QRgb background = 0;
  const auto *img = findImageFromDocumentResourceMgr(imageData->m_imageName);
  if (img) {
    image = *img;
    if (m_protectedBuffer) {
      protectedImageName = imageData->m_imageName;
    }
    background = imageData->m_backgroundColor;
  }
  if (image.isNull()) {
    return false;
  }

  auto act = new QAction(tr("Copy In-Place Preview"), p_menu);
  if (m_protectedBuffer) {
    const auto generation = m_protectedResourceGeneration;
    // Do not retain a decrypted pixmap in a popup after the resource is revoked.
    connect(act, &QAction::triggered, this, [this, protectedImageName, background, generation]() {
      if (m_protectedResourcesRevoked || generation != m_protectedResourceGeneration) {
        return;
      }
      const auto *image = findImageFromDocumentResourceMgr(protectedImageName);
      if (!image) {
        return;
      }
      QImage copy(image->size(), QImage::Format_ARGB32);
      copy.fill(background == 0 ? m_textEdit->palette().color(QPalette::Base) : QColor(background));
      QPainter painter(&copy);
      painter.drawPixmap(copy.rect(), *image);
      painter.end();
      ClipboardUtils::setImageToClipboard(QApplication::clipboard(), copy);
    });
    p_menu->insertAction(p_before, act);
    return true;
  }
  connect(act, &QAction::triggered, p_menu, [this, image, background]() {
    QColor color(background);
    if (background == 0) {
      color = m_textEdit->palette().color(QPalette::Base);
    }
    QImage img(image.size(), QImage::Format_ARGB32);
    img.fill(color);
    QPainter painter(&img);
    painter.drawPixmap(img.rect(), image);

    auto clipboard = QApplication::clipboard();
    clipboard->clear();
    ClipboardUtils::setImageToClipboard(clipboard, img);
  });

  p_menu->insertAction(p_before, act);

  return true;
}

bool MarkdownEditor::prependLinkMenu(QMenu *p_menu, QAction *p_before, int p_cursorPos) {
  const QString linkUrl = resolveLinkUrlAt(p_cursorPos);
  if (linkUrl.isEmpty()) {
    return false;
  }

  {
    auto act = new QAction(tr("Open Link"), p_menu);
    connect(act, &QAction::triggered, p_menu, [this, linkUrl]() { openLink(linkUrl, true); });
    p_menu->insertAction(p_before, act);
  }

  {
    auto act = new QAction(tr("Copy Link"), p_menu);
    connect(act, &QAction::triggered, p_menu,
            [this, linkUrl]() { ClipboardUtils::setLinkToClipboard(resolveLinkUrl(linkUrl)); });
    p_menu->insertAction(p_before, act);
  }

  p_menu->insertSeparator(p_before);

  return true;
}

void MarkdownEditor::setHeadingLinkResolver(HeadingLinkResolver p_resolver) {
  m_headingLinkResolver = std::move(p_resolver);
}

bool MarkdownEditor::prependHeaderMenu(QMenu *p_menu, QAction *p_before, int p_cursorPos,
                                       const QTextBlock &p_block) {
  Q_UNUSED(p_cursorPos);

  if (!m_headingLinkResolver) {
    return false;
  }

  // The whole clicked block qualifies, so there is no need to test the cursor
  // position against a region (and no end-exclusive pitfall to work around).
  if (!MarkdownEditorController::isLinkableHeadingLine(p_block.text())) {
    return false;
  }

  // Capture the block number, NOT the QTextBlock: the latter is a handle into
  // the document and may dangle once the document is edited.
  const int blockNumber = p_block.blockNumber();

  auto act = new QAction(tr("Copy Link"), p_menu);
  connect(act, &QAction::triggered, p_menu, [this, blockNumber]() {
    QPointer<MarkdownEditor> self(this);
    m_headingLinkResolver(getText(), blockNumber, [self](bool p_ok, const QString &p_link) {
      if (!self) {
        return;
      }
      if (!p_ok) {
        qWarning() << "failed to resolve the anchor of the heading to copy its link";
        return;
      }
      ClipboardUtils::setLinkToClipboard(p_link);
    });
  });
  p_menu->insertAction(p_before, act);

  p_menu->insertSeparator(p_before);

  return true;
}

QString MarkdownEditor::resolveLinkUrlAt(int p_cursorPos) const {
  for (const auto &link : getHighlighter()->getLinks()) {
    if (link.m_region.contains(p_cursorPos)) {
      return link.m_destination;
    }
  }

  return QString();
}

QString MarkdownEditor::resolveLinkUrl(const QString &p_linkText) const {
  if (p_linkText.isEmpty() || m_protectedBuffer || p_linkText.startsWith(QLatin1Char('#'))) {
    return p_linkText;
  }
  const auto fragment = vnotex::splitUrlFragment(p_linkText);
  const QUrl url(fragment.path);
  if (getBasePath().isEmpty() && url.isRelative() && QDir::isRelativePath(fragment.path)) {
    return {};
  }
  const auto path = vte::MarkdownUtils::linkUrlToPath(getBasePath(), fragment.path);
  return fragment.fragment.isEmpty() ? path : path + QLatin1Char('#') + fragment.fragment;
}

QRect MarkdownEditor::visibleLinkRect(const QTextBlock &p_block, int p_start, int p_end) const {
  if (!p_block.isValid() || !p_block.isVisible() || p_start < 0 || p_end <= p_start ||
      p_end > p_block.text().size()) {
    return {};
  }
  const auto *layout = p_block.layout();
  if (!layout) {
    return {};
  }
  const auto viewportRect = m_textEdit->viewport()->rect();
  for (int index = 0; index < layout->lineCount(); ++index) {
    const auto line = layout->lineAt(index);
    const int start = qMax(p_start, line.textStart());
    const int end = qMin(p_end, line.textStart() + line.textLength());
    if (end <= start) {
      continue;
    }
    QTextCursor cursor(p_block);
    cursor.setPosition(p_block.position() + line.textStart());
    const auto caret = m_textEdit->cursorRect(cursor);
    const qreal originX = caret.left() - line.cursorToX(line.textStart());
    const qreal x1 = originX + line.cursorToX(start);
    const qreal x2 = originX + line.cursorToX(end);
    const QRectF fragment(qMin(x1, x2), caret.top(), qAbs(x2 - x1), line.height());
    if (fragment.isEmpty()) {
      continue;
    }
    const auto clipped = fragment.toAlignedRect().intersected(viewportRect);
    if (!clipped.isEmpty()) {
      return clipped;
    }
  }
  return {};
}

QVector<NavigationTarget> MarkdownEditor::getNavigationTargets() {
  QVector<NavigationTarget> targets;
  auto *viewport = m_textEdit->viewport();
  if (!isVisible() || !viewport->isVisible() || viewport->rect().isEmpty() ||
      (m_protectedBuffer && m_protectedResourcesRevoked)) {
    return targets;
  }

  const QPointer<MarkdownEditor> self(this);
  const auto sequence = document()->revision();
  for (const auto &link : getHighlighter()->getLinks()) {
    const int start = link.m_region.m_startPos;
    const int end = link.m_region.m_endPos;
    const auto url = link.m_destination;
    const auto block = document()->findBlock(start);
    const auto rect =
        visibleLinkRect(block, start - block.position(),
                        qMin(end, block.position() + block.length() - 1) - block.position());
    if (url.isEmpty() || rect.isEmpty()) {
      continue;
    }
    auto valid = [self, sequence, start, end, url, rect]() {
      if (!self || !self->isVisible() || !self->m_textEdit->viewport()->isVisible() ||
          self->document()->revision() != sequence ||
          (self->m_protectedBuffer && self->m_protectedResourcesRevoked)) {
        return false;
      }
      for (const auto &current : self->getHighlighter()->getLinks()) {
        if (current.m_region.m_startPos == start && current.m_region.m_endPos == end &&
            current.m_destination == url) {
          const auto block = self->document()->findBlock(start);
          return self->visibleLinkRect(block, start - block.position(),
                                       qMin(end, block.position() + block.length() - 1) -
                                           block.position()) == rect;
        }
      }
      return false;
    };
    targets.append({viewport, rect, [self, url, valid]() {
                      if (!valid()) {
                        return;
                      }
                      self->m_textEdit->setFocus(Qt::ShortcutFocusReason);
                      if (valid()) {
                        self->openLink(url, false);
                      }
                    }});
  }

  for (const auto &location : getVisiblePreviewWidgetLocations()) {
    const auto identity = location.m_identity;
    const auto rect = location.m_rect;
    targets.append({viewport, rect, [self, identity, rect]() {
                      if (!self || !self->isVisible() ||
                          (self->m_protectedBuffer && self->m_protectedResourcesRevoked)) {
                        return;
                      }
                      for (const auto &current : self->getVisiblePreviewWidgetLocations()) {
                        if (current.m_identity == identity && current.m_rect == rect) {
                          self->focusPreviewWidget(identity);
                          return;
                        }
                      }
                    }});
  }
  std::stable_sort(targets.begin(), targets.end(),
                   [](const NavigationTarget &p_left, const NavigationTarget &p_right) {
                     return p_left.m_rect.y() == p_right.m_rect.y()
                                ? p_left.m_rect.x() < p_right.m_rect.x()
                                : p_left.m_rect.y() < p_right.m_rect.y();
                   });
  return targets;
}

void MarkdownEditor::openLink(const QString &p_url, bool p_fromContextMenu) {
  if (m_protectedBuffer && m_protectedResourcesRevoked) {
    return;
  }
  if (p_url.startsWith(QStringLiteral("data:"), Qt::CaseInsensitive)) {
    emit statusMessageRequested(tr("Use the image menu to copy an embedded image"));
    return;
  }
  emit openFileRequested(p_url, p_fromContextMenu);
}

bool MarkdownEditor::eventFilter(QObject *p_obj, QEvent *p_event) {
  if (p_obj == m_textEdit->viewport()) {
    switch (p_event->type()) {
    case QEvent::MouseButtonPress: {
      const auto *event = static_cast<QMouseEvent *>(p_event);
      m_linkPressActive = event->button() == Qt::LeftButton;
      m_linkSelectionDrag = false;
      if (m_linkPressActive) {
        m_linkPressPosition = event->pos();
      }
      break;
    }
    case QEvent::MouseMove:
      if (m_linkPressActive &&
          (static_cast<QMouseEvent *>(p_event)->pos() - m_linkPressPosition).manhattanLength() >
              QApplication::startDragDistance()) {
        m_linkSelectionDrag = true;
      }
      break;
    case QEvent::MouseButtonDblClick:
    case QEvent::Hide:
      m_linkPressActive = false;
      m_linkSelectionDrag = false;
      break;
    default:
      break;
    }
  }
  return vte::VMarkdownEditor::eventFilter(p_obj, p_event);
}

void MarkdownEditor::handleMouseReleased(QMouseEvent *p_event) {
  // VTextEdit emits after QTextEdit handles the release, so its final selection wins.
  const bool click =
      m_linkPressActive && !m_linkSelectionDrag &&
      (p_event->pos() - m_linkPressPosition).manhattanLength() <= QApplication::startDragDistance();
  m_linkPressActive = false;
  m_linkSelectionDrag = false;
  if (p_event->button() != Qt::LeftButton || !p_event->modifiers().testFlag(Qt::ControlModifier) ||
      !click || m_textEdit->textCursor().hasSelection()) {
    return;
  }

  auto cursor = m_textEdit->cursorForPosition(p_event->pos());
  const auto block = cursor.block();
  const bool atBlockEnd = cursor.position() == block.position() + block.text().size();
  if (atBlockEnd) {
    const QPoint docPos(p_event->pos().x() + m_textEdit->horizontalScrollBar()->value(),
                        p_event->pos().y() + m_textEdit->verticalScrollBar()->value());
    const QRectF blockRect = m_textEdit->document()->documentLayout()->blockBoundingRect(block);
    if (!blockRect.contains(docPos)) {
      return;
    }
  }
  const auto &imageLinks = getHighlighter()->getImageLinks();
  int imageIndex = -1;
  const auto imageHit = ImageLinkLookup::imageLinkAt(
      imageLinks, cursor.position(), block.position(), block.text().size(), &imageIndex);
  if (imageHit != ImageLinkLookup::ImageLinkHit::None && imageIndex >= 0 &&
      !imageLinks[imageIndex].m_destination.isEmpty()) {
    viewImage(imageLinks[imageIndex].m_destination);
    p_event->accept();
    return;
  }
  // Clicking a block in-place image preview maps to block end even with trailing spaces.
  if (atBlockEnd) {
    const QString blockText = block.text();
    const auto data = vte::TextBlockData::get(block);
    const auto previews = data ? data->getBlockPreviewData() : nullptr;
    if (previews) {
      for (const auto &preview : previews->getPreviewData()) {
        const auto *image = preview->getImageData();
        if (preview->source() == vte::PreviewData::ImageLink && image && !image->m_inline &&
            image->m_endPos >= 0 && image->m_endPos <= blockText.size() &&
            QStringView(blockText).mid(image->m_endPos).trimmed().isEmpty()) {
          const int start = block.position() + image->m_startPos;
          const int end = block.position() + image->m_endPos;
          for (const auto &link : imageLinks) {
            if (link.m_region.m_startPos <= start && link.m_region.m_endPos == end &&
                !link.m_destination.isEmpty()) {
              viewImage(link.m_destination);
              p_event->accept();
              return;
            }
          }
        }
      }
    }
  }

  const QString linkUrl = resolveLinkUrlAt(cursor.position());
  if (linkUrl.isEmpty()) {
    return;
  }

  openLink(linkUrl, false);
  p_event->accept();
}
