#ifndef ASCIIDOCVIEWWINDOWCONTROLLER_H
#define ASCIIDOCVIEWWINDOWCONTROLLER_H

#include "textviewwindowcontroller.h"

#include <core/fileopensettings.h>
#include <core/markdowneditorconfig.h>
#include <vtextedit/asciidocdocument.h>
#include <vtextedit/global.h>

#include <optional>

class QWidget;

namespace vnotex {
class NoteLinkController;

class AsciiDocViewWindowController : public TextViewWindowController {
  Q_OBJECT
public:
  AsciiDocViewWindowController(ServiceLocator &p_services, QObject *p_parent);

  // Only the parser/editor projection is normalized. Keep the exact decoded input
  // until the first edit, including mixed line endings and a possible UTF-8 BOM.
  bool load(const Buffer2 &p_buffer);
  const QString &source() const { return m_source; }
  QString serialize(QString p_source, vte::LineEndingPolicy p_policy) const;
  vte::AsciiDocHtmlOptions renderOptions() const;
  void setConcealmentMode(MarkdownEditorConfig::ConcealmentMode p_mode);
  void openLink(const Buffer2 &p_buffer, const QString &p_link, const FileOpenSettings &p_settings,
                QWidget *p_window);

  struct ImageSizeEdit {
    int start = 0;
    int end = 0;
    int width = 0;
    int height = 0;
    QStringList otherFields;

    QString attributes(int p_width, int p_height) const;
  };
  // Only for an image macro range supplied by the current native document.
  static std::optional<ImageSizeEdit> imageSizeEdit(QStringView p_source, int p_start, int p_end);

signals:
  void message(const QString &p_message);

private:
  ServiceLocator &m_services;
  NoteLinkController *m_links;
  QString m_source;
  QString m_original;
  vte::LineEnding m_lineEnding = vte::LineEnding::LF;
  bool m_bom = false;
};
} // namespace vnotex

#endif // ASCIIDOCVIEWWINDOWCONTROLLER_H
