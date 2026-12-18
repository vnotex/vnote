#include "imageinsertdialog.h"

#include <QBuffer>
#include <QButtonGroup>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <net/networkutils.h>
#include <vtextedit/markdownutils.h>

#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/sessionconfig.h>
#include <gui/utils/imageutils.h>
#include <utils/fileutils2.h>
#include <utils/pathutils.h>
#include <widgets/lineedit.h>
#include <widgets/widgetsfactory.h>

using namespace vnotex;

namespace {
constexpr int c_imageByteLimit = 32 * 1024 * 1024;
constexpr int c_imageDimensionLimit = 8192;
constexpr qint64 c_imagePixelLimit = 16 * 1024 * 1024;

// Tests find widgets by object name, never by label text.
const char *kImagePathEditName = "imagePathEdit";
const char *kImageAltEditName = "imageAltEdit";
const char *kImageWidthEditName = "imageWidthEdit";
const char *kImageHeightEditName = "imageHeightEdit";

int positiveIntOrZero(const QLineEdit *p_edit) {
  bool ok = false;
  const int value = p_edit->text().trimmed().toInt(&ok);
  return (ok && value > 0) ? value : 0;
}
} // namespace

ImageInsertDialog::ImageInsertDialog(const QString &p_title, const QString &p_imageTitle,
                                     const QString &p_imageAlt, const QString &p_imagePath,
                                     ConfigMgr2 *p_configMgr, bool p_browserEnabled,
                                     QWidget *p_parent)
    : Dialog(p_parent), m_browserEnabled(p_browserEnabled), m_configMgr(p_configMgr) {
  m_imagePathCheckTimer = new QTimer(this);
  m_imagePathCheckTimer->setSingleShot(true);
  m_imagePathCheckTimer->setInterval(500);
  connect(m_imagePathCheckTimer, &QTimer::timeout, this, &ImageInsertDialog::checkImagePathInput);

  setupUI(p_title, p_imageTitle, p_imageAlt, p_imagePath);

  connect(this, &QDialog::finished, this, [this]() {
    if (usesHostSource()) {
      m_requests.finished = true;
      m_requests.pending = false;
      m_imagePathCheckTimer->stop();
      ++m_imageSourceRevision;
      checkInput();
    }
  });

  checkInput();
}

void ImageInsertDialog::setupUI(const QString &p_title, const QString &p_imageTitle,
                                const QString &p_imageAlt, const QString &p_imagePath) {
  auto mainWidget = new QWidget(this);
  setCentralWidget(mainWidget);

  auto mainLayout = new QVBoxLayout(mainWidget);

  auto gridLayout = new QGridLayout();
  mainLayout->addLayout(gridLayout);

  mainLayout->addStretch();

  // Image Path.
  m_imagePathEdit = WidgetsFactory::createLineEdit(p_imagePath, mainWidget);
  m_imagePathEdit->setObjectName(QLatin1String(kImagePathEditName));
  m_imagePathEdit->setReadOnly(!m_browserEnabled);
  gridLayout->addWidget(new QLabel(tr("From"), mainWidget), 0, 0, 1, 1);
  gridLayout->addWidget(m_imagePathEdit, 0, 1, 1, 3);
  connect(m_imagePathEdit, &QLineEdit::textChanged, this, [this]() {
    setImage(QImage());
    if (!m_requests.finished) {
      m_imagePathCheckTimer->start();
    }
  });

  m_browseBtn = new QPushButton(tr("&Browse"), mainWidget);
  m_browseBtn->setEnabled(m_browserEnabled);
  gridLayout->addWidget(m_browseBtn, 0, 4, 1, 1);
  connect(m_browseBtn, &QPushButton::clicked, this, &ImageInsertDialog::browseFile);

  // Image Title.
  m_imageTitleEdit = WidgetsFactory::createLineEdit(p_imageTitle, mainWidget);
  auto titleValidator = new QRegularExpressionValidator(
      QRegularExpression(QStringLiteral("[^\\[\\]]*")), m_imageTitleEdit);
  m_imageTitleEdit->setValidator(titleValidator);
  m_imageTitleLabel = new QLabel(tr("Title"), mainWidget);
  gridLayout->addWidget(m_imageTitleLabel, 1, 0, 1, 1);
  gridLayout->addWidget(m_imageTitleEdit, 1, 1, 1, 3);
  connect(m_imageTitleEdit, &QLineEdit::textChanged, this, &ImageInsertDialog::checkInput);

  // Image Alt.
  m_imageAltEdit = WidgetsFactory::createLineEdit(p_imageAlt, mainWidget);
  m_imageAltEdit->setObjectName(QLatin1String(kImageAltEditName));
  auto altValidator = new QRegularExpressionValidator(
      QRegularExpression(QStringLiteral("[^\"'()]*")), m_imageAltEdit);
  m_imageAltEdit->setValidator(altValidator);
  m_imageAltLabel = new QLabel(tr("Alt text"), mainWidget);
  gridLayout->addWidget(m_imageAltLabel, 2, 0, 1, 1);
  gridLayout->addWidget(m_imageAltEdit, 2, 1, 1, 3);

  // Optional size. Left EMPTY by default on purpose: pre-filling the source
  // image's natural size would turn every single insert into an HTML `<img>`.
  // The natural size is offered as a placeholder instead.
  auto sizeValidator =
      new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[0-9]{0,6}")), mainWidget);

  m_imageWidthEdit = WidgetsFactory::createLineEdit(QString(), mainWidget);
  m_imageWidthEdit->setObjectName(QLatin1String(kImageWidthEditName));
  m_imageWidthEdit->setValidator(sizeValidator);
  m_imageWidthLabel = new QLabel(tr("Width (px)"), mainWidget);
  gridLayout->addWidget(m_imageWidthLabel, 3, 0, 1, 1);
  gridLayout->addWidget(m_imageWidthEdit, 3, 1, 1, 1);

  m_imageHeightEdit = WidgetsFactory::createLineEdit(QString(), mainWidget);
  m_imageHeightEdit->setObjectName(QLatin1String(kImageHeightEditName));
  m_imageHeightEdit->setValidator(sizeValidator);
  m_imageHeightLabel = new QLabel(tr("Height (px)"), mainWidget);
  gridLayout->addWidget(m_imageHeightLabel, 3, 2, 1, 1);
  gridLayout->addWidget(m_imageHeightEdit, 3, 3, 1, 1);

  m_imageFileRadio = new QRadioButton(tr("Image file"), mainWidget);
  m_imageFileRadio->setObjectName(QStringLiteral("imageInsertFile"));
  m_base64Radio = new QRadioButton(tr("Base64"), mainWidget);
  m_base64Radio->setObjectName(QStringLiteral("imageInsertBase64"));
  auto *insertGroup = new QButtonGroup(mainWidget);
  insertGroup->addButton(m_imageFileRadio);
  insertGroup->addButton(m_base64Radio);
  auto *insertLayout = new QHBoxLayout();
  insertLayout->addWidget(m_imageFileRadio);
  insertLayout->addWidget(m_base64Radio);
  insertLayout->addStretch();
  m_insertLabel = new QLabel(tr("Insert"), mainWidget);
  gridLayout->addWidget(m_insertLabel, 4, 0, 1, 1);
  gridLayout->addLayout(insertLayout, 4, 1, 1, 3);
  connect(m_base64Radio, &QRadioButton::toggled, this, [this](bool p_base64) {
    // Reference-style Markdown has no portable width/height syntax. The file
    // choice retains the existing HTML size controls and their entered values.
    const bool sized = m_mindMapMode || usesHostSource() || !p_base64;
    m_imageWidthEdit->setEnabled(sized);
    m_imageHeightEdit->setEnabled(sized);
  });
  const auto insertToolTip =
      tr("Base64 keeps the image inside the note body. "
         "Image files are not encrypted. Referenced images ignore the customized size.");
  m_imageFileRadio->setToolTip(insertToolTip);
  m_base64Radio->setToolTip(insertToolTip);
  setEncryptedNote(false);

  // Preview area.
  m_imageLabel = new QLabel(mainWidget);
  m_imageLabel->setScaledContents(true);
  m_previewArea = new QScrollArea(mainWidget);
  m_previewArea->setBackgroundRole(QPalette::Dark);
  m_previewArea->setWidget(m_imageLabel);
  m_previewArea->setMinimumSize(256, 256);
  gridLayout->addWidget(m_previewArea, 5, 0, 1, 5);

  setImageControlsVisible(false);

  gridLayout->setColumnStretch(0, 0);
  gridLayout->setColumnStretch(1, 0);
  gridLayout->setColumnStretch(2, 1);
  gridLayout->setColumnStretch(3, 1);
  gridLayout->setColumnStretch(4, 0);

  setDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);

  setWindowTitle(p_title);
}

void ImageInsertDialog::setImageControlsVisible(bool p_visible) {
  m_previewArea->setVisible(p_visible);
}

void ImageInsertDialog::setMindMapMode() {
  m_mindMapMode = true;
  m_imageTitleLabel->hide();
  m_imageTitleEdit->hide();
  m_imageAltLabel->hide();
  m_imageAltEdit->hide();
  m_imageWidthEdit->setEnabled(true);
  m_imageHeightEdit->setEnabled(true);
  // QLineEdit's default 32767-character limit truncates common embedded image URLs.
  // Match the controller's bound for percent-encoded Base64 plus its header.
  m_imagePathEdit->setMaxLength(257 + ((c_imageByteLimit + 2) / 3) * 4 * 3);
  const auto insertToolTip =
      tr("Base64 keeps the image inside the note body. Image files are not encrypted");
  m_imageFileRadio->setToolTip(insertToolTip);
  m_base64Radio->setToolTip(insertToolTip);
}

void ImageInsertDialog::setFileOnly() {
  m_fileOnly = true;
  m_insertLabel->hide();
  m_imageFileRadio->hide();
  m_base64Radio->hide();
  m_base64Radio->setEnabled(false);
  setInsertAsBase64(false);
}

void ImageInsertDialog::setFileOnlyMode(bool p_allowSize) {
  m_hostFileMode = true;
  m_imageTitleLabel->hide();
  m_imageTitleEdit->hide();
  m_imageAltLabel->show();
  m_imageAltEdit->show();
  m_imageAltEdit->setValidator(nullptr);
  setFileOnly();
  m_imageWidthEdit->setEnabled(true);
  m_imageHeightEdit->setEnabled(true);
  m_imageWidthLabel->setVisible(p_allowSize);
  m_imageWidthEdit->setVisible(p_allowSize);
  m_imageHeightLabel->setVisible(p_allowSize);
  m_imageHeightEdit->setVisible(p_allowSize);
  // Allow the same bounded data-image input as the mind-map host.
  m_imagePathEdit->setMaxLength(257 + ((c_imageByteLimit + 2) / 3) * 4 * 3);
}

void ImageInsertDialog::setAsciiDocMode() {
  setFileOnlyMode(false);
  m_imageAltEdit->setValidator(new QRegularExpressionValidator(
      QRegularExpression(QStringLiteral("[^\\[\\]\\r\\n\\x{2028}\\x{2029}]*")), m_imageAltEdit));
}

void ImageInsertDialog::setTypstMode() {
  setFileOnlyMode(true);
  const auto insertToolTip = tr("Saved as an image file inside the Typst project");
  m_imagePathEdit->setToolTip(insertToolTip);
  m_imageFileRadio->setToolTip(insertToolTip);
  m_base64Radio->setToolTip(insertToolTip);
  const auto sizeToolTip = tr("Pixels at 96 dpi; converted to Typst points");
  m_imageWidthEdit->setToolTip(sizeToolTip);
  m_imageHeightEdit->setToolTip(sizeToolTip);
}

void ImageInsertDialog::setRichTextMode() {
  m_richTextMode = true;
  m_imageWidthEdit->setEnabled(true);
  m_imageHeightEdit->setEnabled(true);
  m_imagePathEdit->setMaxLength(257 + ((c_imageByteLimit + 2) / 3) * 4 * 3);
  const auto insertToolTip =
      tr("Base64 keeps the image inside the note body. Image files are not encrypted");
  m_imageFileRadio->setToolTip(insertToolTip);
  m_base64Radio->setToolTip(insertToolTip);
}

void ImageInsertDialog::showEvent(QShowEvent *p_event) {
  Dialog::showEvent(p_event);

  auto *input = (m_mindMapMode || m_hostFileMode) ? m_imagePathEdit : m_imageTitleEdit;
  input->selectAll();
  input->setFocus();
}

void ImageInsertDialog::checkImagePathInput() {
  if (usesHostSource()) {
    if (m_requests.finished) {
      return;
    }
    if (m_requests.active) {
      // The synchronous host request may pump timers for a replacement path.
      // Acquire only the latest input after that request has returned.
      m_requests.pending = true;
      return;
    }

    setImage(QImage());
    m_source = Source::ImageData;
    const auto source = getImagePath();
    if (source.isEmpty()) {
      return;
    }

    m_requests.active = true;
    QPointer<ImageInsertDialog> guard(this);
    emit imageSourceRequested(source);
    if (!guard) {
      return;
    }
    if (m_richTextMode && !source.startsWith(QLatin1String("data:"), Qt::CaseInsensitive) &&
        guard->m_imageTitleEdit->text().isEmpty()) {
      guard->m_imageTitleEdit->setText(QFileInfo(source).baseName());
    }
    guard->m_requests.active = false;
    if (guard->m_requests.finished) {
      return;
    }
    if (guard->m_requests.pending) {
      guard->m_requests.pending = false;
      if (!guard->getImagePath().isEmpty()) {
        guard->m_imagePathCheckTimer->start();
      }
    }
    guard->checkInput();
    return;
  }

  const QString text = m_imagePathEdit->text();
  if (m_mindMapMode && text.startsWith(QLatin1String("data:image/"), Qt::CaseInsensitive)) {
    setImage(QImage());
    m_source = Source::ImageData;
    // The host owns data-URL decoding and its buffer/operation lifetime checks.
    // It may replace this source or destroy the dialog while handling the signal.
    emit imageDataUrlRequested(text);
    return;
  }

  QUrl url = QUrl::fromUserInput(text);
  if (text.isEmpty() || !url.isValid()) {
    setImage(QImage());
    return;
  }

  if (url.isLocalFile()) {
    const auto localFile = url.toLocalFile();
    if (m_mindMapMode) {
      const QFileInfo info(localFile);
      QFile input(localFile);
      if (!info.isFile() || info.size() > c_imageByteLimit || !input.open(QIODevice::ReadOnly) ||
          input.size() > c_imageByteLimit) {
        setImage(QImage());
      } else {
        auto data = input.read(qMin(input.size(), qint64(c_imageByteLimit)));
        if (input.error() != QFileDevice::NoError || !input.atEnd()) {
          setImage(QImage());
        } else {
          setSourceImageData(data);
        }
        data.fill('\0');
      }
    } else if (QFileInfo::exists(localFile)) {
      QByteArray data;
      if (FileUtils2::readFile(localFile, &data)) {
        setImage(QImage());
      } else {
        setSourceImageData(data);
      }
    } else {
      setImage(QImage());
    }

    m_source = Source::LocalFile;
  } else {
    setImage(QImage());
    m_source = Source::ImageData;
    if (m_mindMapMode && url.scheme() != QLatin1String("http") &&
        url.scheme() != QLatin1String("https")) {
      return;
    }

    if (!m_downloader) {
      m_downloader = new NetworkAccess(this);
      connect(m_downloader, &NetworkAccess::requestFinished, this,
              &ImageInsertDialog::handleImageDownloaded);
    }

    m_downloader->requestAsync(url);
  }

  m_imageTitleEdit->setText(QFileInfo(text).baseName());

  checkInput();
}

void ImageInsertDialog::checkInput() {
  setButtonEnabled(QDialogButtonBox::Ok,
                   !m_image.isNull() && !m_requests.active && !m_requests.finished);
}

void ImageInsertDialog::browseFile() {
  if (!m_configMgr) {
    return;
  }
  auto &sessionConfig = m_configMgr->getSessionConfig();
  QPointer<ImageInsertDialog> guard(this);
  QString filePath = QFileDialog::getOpenFileName(
      this, tr("Select Image To Insert"), sessionConfig.getExternalMediaDefaultPath(),
      tr("Images (*.png *.xpm *.jpg *.bmp *.gif *.svg *.webp);;All (*.*)"));
  if (!guard || filePath.isEmpty() || m_requests.finished) {
    return;
  }

  sessionConfig.setExternalMediaDefaultPath(PathUtils::parentDirPath(filePath));

  m_source = Source::LocalFile;

  setImagePath(filePath);

  auto *input = (m_mindMapMode || m_hostFileMode) ? m_imagePathEdit : m_imageTitleEdit;
  input->selectAll();
  input->setFocus();
}

QString ImageInsertDialog::getImageTitle() const { return m_imageTitleEdit->text(); }

QString ImageInsertDialog::getImageAltText() const { return m_imageAltEdit->text(); }

int ImageInsertDialog::getImageWidth() const { return positiveIntOrZero(m_imageWidthEdit); }

int ImageInsertDialog::getImageHeight() const { return positiveIntOrZero(m_imageHeightEdit); }

QString ImageInsertDialog::getImagePath() const {
  const auto text = m_imagePathEdit->text();
  if (m_hostFileMode ||
      (m_mindMapMode && text.startsWith(QLatin1String("data:image/"), Qt::CaseInsensitive))) {
    return text;
  }
  const auto url = QUrl::fromUserInput(text);
  return url.isLocalFile() ? url.toLocalFile() : text;
}

quint64 ImageInsertDialog::getImageSourceRevision() const { return m_imageSourceRevision; }

ImageInsertDialog::Source ImageInsertDialog::getImageSource() const { return m_source; }

void ImageInsertDialog::setImageSource(ImageInsertDialog::Source p_source) { m_source = p_source; }

const QImage &ImageInsertDialog::getImage() const { return m_image; }

QByteArray ImageInsertDialog::getImageData() const {
  if (!m_imageData.isEmpty()) {
    return m_imageData;
  }
  const bool png = insertAsBase64() || !m_configMgr ||
                   m_configMgr->getEditorConfig().getDefaultImageFormat() == QLatin1String("png");
  QImage image = m_image;
  if (!png && image.hasAlphaChannel()) {
    // JPEG has no alpha channel. Composite onto white rather than discarding alpha.
    image = QImage(m_image.size(), QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.drawImage(image.rect(), m_image);
  }
  QByteArray data;
  QBuffer output(&data);
  if (!output.open(QIODevice::WriteOnly) ||
      !image.save(&output, png ? "PNG" : "JPEG", png ? -1 : 100)) {
    return QByteArray();
  }
  return data;
}

void ImageInsertDialog::setEncryptedNote(bool p_encrypted) {
  m_encryptedNote = p_encrypted;
  setInsertAsBase64(p_encrypted);
}

void ImageInsertDialog::setInsertAsBase64(bool p_base64) {
  (p_base64 && !m_fileOnly ? m_base64Radio : m_imageFileRadio)->setChecked(true);
}

bool ImageInsertDialog::insertAsBase64() const { return !m_fileOnly && m_base64Radio->isChecked(); }

void ImageInsertDialog::setImage(const QImage &p_image) {
  if (m_requests.finished) {
    return;
  }
  ++m_imageSourceRevision;
  if (m_mindMapMode || usesHostSource()) {
    m_imagePathCheckTimer->stop();
  }
  m_requests.pending = false;
  m_imageData.clear();
  // Reject oversized clipboard pixels before either preview allocation or encoding.
  m_image = m_hostFileMode && (p_image.width() > c_imageDimensionLimit ||
                               p_image.height() > c_imageDimensionLimit ||
                               qint64(p_image.width()) * p_image.height() > c_imagePixelLimit)
                ? QImage()
                : p_image;
  if (m_image.isNull()) {
    m_imageLabel->clear();
    setImageControlsVisible(false);
    m_imageWidthEdit->setPlaceholderText(QString());
    m_imageHeightEdit->setPlaceholderText(QString());
  } else {
    m_imageLabel->setPixmap(QPixmap::fromImage(m_image));
    m_imageLabel->adjustSize();
    setImageControlsVisible(true);
    // A hint only -- never prefilled; see setupUI().
    m_imageWidthEdit->setPlaceholderText(QString::number(m_image.width()));
    m_imageHeightEdit->setPlaceholderText(QString::number(m_image.height()));
  }

  checkInput();
}

void ImageInsertDialog::setSourceImageData(const QByteArray &p_data) {
  if (m_requests.finished) {
    return;
  }
  m_source = Source::ImageData;
  QByteArray preview;
  if (m_richTextMode) {
    // In RichText mode, the host controller has already validated passive raster bounds
    // (<= 32 MiB, <= 16384x16384, no SVG/SVGZ) via RichTextViewWindowController::readImageData().
    // Avoid re-filtering through ImageUtils::protectedImageData() which has stricter 8192px/16MP
    // limits and a narrower format allowlist.
    preview = p_data;
  } else if (m_encryptedNote || m_mindMapMode || m_hostFileMode) {
    QByteArray mime;
    if (!ImageUtils::protectedImageData(p_data, preview, mime)) {
      setImage(QImage());
      return;
    }
  } else {
    preview = p_data;
  }
  setImage(QImage::fromData(preview));
  if (m_encryptedNote || m_mindMapMode || m_hostFileMode) {
    preview.fill('\0');
  }
  if ((!m_mindMapMode && !usesHostSource()) || !m_image.isNull()) {
    m_imageData = p_data;
  }
}

void ImageInsertDialog::setImagePath(const QString &p_path) {
  if (m_requests.finished) {
    return;
  }
  setImage(QImage());
  m_imagePathEdit->setText(p_path);
  if (m_mindMapMode || usesHostSource()) {
    m_imagePathCheckTimer->start();
  }
}

void ImageInsertDialog::handleImageDownloaded(const NetworkReply &p_data, const QString &p_url) {
  if (usesHostSource()) {
    return;
  }
  if (QUrl(p_url) != QUrl::fromUserInput(m_imagePathEdit->text())) {
    return;
  }
  if (m_mindMapMode && p_data.m_error != QNetworkReply::NoError) {
    setImage(QImage());
    return;
  }
  setSourceImageData(p_data.m_data);
  m_source = Source::ImageData;
}
