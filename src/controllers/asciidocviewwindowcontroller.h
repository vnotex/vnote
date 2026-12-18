#ifndef ASCIIDOCVIEWWINDOWCONTROLLER_H
#define ASCIIDOCVIEWWINDOWCONTROLLER_H

#include "textviewwindowcontroller.h"

#include <core/fileopensettings.h>
#include <vtextedit/asciidocdocument.h>
#include <vtextedit/global.h>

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
  bool saveAs(const Buffer2 &p_buffer, const QString &p_path, const QString &p_text) const;
  void openLink(const Buffer2 &p_buffer, const QString &p_link, const FileOpenSettings &p_settings,
                QWidget *p_window);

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
