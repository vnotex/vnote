#ifndef IMAGEINSERTDIALOG_H
#define IMAGEINSERTDIALOG_H

#include "dialog.h"

#include <QByteArray>
#include <QImage>

class QLineEdit;
class QPushButton;
class QRadioButton;
class QLabel;
class QTimer;
class QScrollArea;

namespace vnotex {
class ConfigMgr2;
class NetworkAccess;
struct NetworkReply;

class ImageInsertDialog : public Dialog {
  Q_OBJECT
public:
  enum Source { LocalFile, ImageData };

  ImageInsertDialog(const QString &p_title, const QString &p_imageTitle, const QString &p_imageAlt,
                    const QString &p_imagePath, ConfigMgr2 *p_configMgr,
                    bool p_browserEnabled = true, QWidget *p_parent = nullptr);

  QString getImageTitle() const;

  QString getImageAltText() const;

  // Optional size, in pixels. 0 means "not specified". Markdown emits HTML for
  // explicit sizes; the Typst host converts pixels at 96 dpi to points.
  int getImageWidth() const;

  int getImageHeight() const;

  QString getImagePath() const;
  void setImagePath(const QString &p_path);

  // Changes whenever the path, pixels or source bytes are replaced, even by the same source.
  quint64 getImageSourceRevision() const;

  ImageInsertDialog::Source getImageSource() const;
  void setImageSource(ImageInsertDialog::Source p_source);

  const QImage &getImage() const;
  void setImage(const QImage &p_image);

  // Retains the original source bytes; mind-map/Typst/encrypted previews validate passive data.
  // The dialog owns its QByteArray value; callers may release their input after this call.
  void setSourceImageData(const QByteArray &p_data);

  // Original source bytes, or the configured JPEG/PNG for a clipboard QImage saved as a file.
  // JPEG uses quality 100 and composites alpha onto white; PNG (the default) preserves it.
  // Base64 keeps lossless PNG and alpha. Typst and AsciiDoc always use files.
  // Never staged on disk.
  QByteArray getImageData() const;

  // Encrypted notes default to Base64 and only preview validated passive bytes.
  void setEncryptedNote(bool p_encrypted);
  void setInsertAsBase64(bool p_base64);
  bool insertAsBase64() const;

  // Keep Markdown inputs but store images as files, never as Base64.
  void setFileOnly();

  // Call before supplying a source. Hides title/alt controls; mind map images always support size.
  void setMindMapMode();

  // Call before supplying a source. Keeps alt/size, hides title/storage choices,
  // and delegates every path to the host without interpreting project-relative input.
  void setTypstMode();

  // Image macros support a file and alt text only. The host supplies passive bytes.
  void setAsciiDocMode();

  // Call before supplying a source. Keeps title/alt/size/storage choices (width/height remain
  // enabled for Base64 HTML images) and delegates every path/URL to the host via
  // imageSourceRequested() so passive-raster validation happens before preview decoding.
  void setRichTextMode();

signals:
  // Synchronous mind-map-only acquisition. Capture getImageSourceRevision() and the URL,
  // then recheck both and the host operation before replying with setSourceImageData().
  void imageDataUrlRequested(const QString &p_url);

  // Host acquisition. Recheck source revision, exact source and host operation before
  // supplying bytes, even for synchronous requests that pump events.
  // Finishing the dialog retires pending requests and refuses later source updates.
  void imageSourceRequested(const QString &p_source);

protected:
  void showEvent(QShowEvent *p_event) Q_DECL_OVERRIDE;

private slots:
  void checkImagePathInput();

  void checkInput();

  void browseFile();

  void handleImageDownloaded(const vnotex::NetworkReply &p_data, const QString &p_url);

private:
  void setupUI(const QString &p_title, const QString &p_imageTitle, const QString &p_imageAlt,
               const QString &p_imagePath);

  void setImageControlsVisible(bool p_visible);
  void setFileOnlyMode(bool p_allowSize);
  bool usesHostSource() const { return m_hostFileMode || m_richTextMode; }

  bool m_browserEnabled = true;
  bool m_fileOnly = false;
  bool m_encryptedNote = false;
  bool m_mindMapMode = false;
  bool m_hostFileMode = false;
  bool m_richTextMode = false;
  struct {
    bool active = false;
    bool pending = false;
    bool finished = false;
  } m_requests;

  quint64 m_imageSourceRevision = 0;

  // ConfigMgr2 (owner-supplied) for the default image format and session media path.
  ConfigMgr2 *m_configMgr = nullptr;

  Source m_source = Source::LocalFile;

  QLineEdit *m_imagePathEdit = nullptr;

  QPushButton *m_browseBtn = nullptr;

  QLabel *m_imageTitleLabel = nullptr;

  QLineEdit *m_imageTitleEdit = nullptr;

  QLabel *m_imageAltLabel = nullptr;

  QLineEdit *m_imageAltEdit = nullptr;

  QLabel *m_imageWidthLabel = nullptr;
  QLineEdit *m_imageWidthEdit = nullptr;

  QLabel *m_imageHeightLabel = nullptr;
  QLineEdit *m_imageHeightEdit = nullptr;

  QLabel *m_insertLabel = nullptr;

  QRadioButton *m_imageFileRadio = nullptr;
  QRadioButton *m_base64Radio = nullptr;
  QLabel *m_imageLabel = nullptr;

  QScrollArea *m_previewArea = nullptr;

  QImage m_image;
  QByteArray m_imageData;

  // Managed by QObject.
  vnotex::NetworkAccess *m_downloader = nullptr;

  // Managed by QObject.
  QTimer *m_imagePathCheckTimer = nullptr;
};
} // namespace vnotex

#endif // IMAGEINSERTDIALOG_H
