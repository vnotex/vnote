#include "asciidocviewwindowcontroller.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QStringTokenizer>
#include <QUrl>
#include <QWidget>

#include <vtextedit/textutils.h>
#include <vxcore/notebook_json_keys.h>

#include "asciidocrendercontroller.h"
#include "notelinkcontroller.h"
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <gui/services/themeservice.h>
#include <gui/utils/externallinkconfirmation.h>

using namespace vnotex;

AsciiDocViewWindowController::AsciiDocViewWindowController(ServiceLocator &p_services,
                                                           QObject *p_parent)
    : TextViewWindowController(p_services, p_parent), m_services(p_services),
      m_links(new NoteLinkController(p_services, this)) {
  connect(m_links, &NoteLinkController::statusMessage, this,
          &AsciiDocViewWindowController::message);
}

void AsciiDocViewWindowController::setConcealmentMode(
    MarkdownEditorConfig::ConcealmentMode p_mode) {
  auto &config = m_services.get<ConfigMgr2>()->getEditorConfig();
  if (config.getAsciiDocConcealmentMode() != p_mode) {
    config.setAsciiDocConcealmentMode(p_mode);
    m_services.get<HookManager>()->doAction(HookNames::ConfigEditorChanged);
  }
}

bool AsciiDocViewWindowController::load(const Buffer2 &p_buffer) {
  m_source.clear();
  m_original.clear();
  if (!p_buffer.isValid() || p_buffer.isEncrypted() || p_buffer.getBuffer().isEmpty()) {
    return false;
  }
  VxCoreError error = VXCORE_OK;
  const auto bytes = p_buffer.peekContentRaw(&error);
  if (error != VXCORE_OK) {
    return false;
  }
  m_original = p_buffer.decode(bytes);
  m_bom = bytes.startsWith(QByteArrayView("\xef\xbb\xbf")) &&
          p_buffer.encoding().compare(QLatin1String("UTF-8"), Qt::CaseInsensitive) == 0;
  if (m_bom && !m_original.startsWith(QChar::ByteOrderMark)) {
    m_original.prepend(QChar::ByteOrderMark);
  }
  m_source = m_original;
  if (m_bom) {
    m_source.remove(0, 1);
  }
  m_lineEnding = vte::TextUtils::detectLineEnding(m_source);
  if (m_source.contains(QLatin1Char('\r'))) {
    m_source.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace('\r', '\n');
  }
  return true;
}

QString AsciiDocViewWindowController::serialize(QString p_source,
                                                vte::LineEndingPolicy p_policy) const {
  if (p_source == m_source) {
    return m_original;
  }
  using Policy = vte::LineEndingPolicy;
  using Ending = vte::LineEnding;
  Ending ending = Ending::LF;
  switch (p_policy) {
  case Policy::File:
    ending = m_lineEnding;
    break;
  case Policy::CRLF:
    ending = Ending::CRLF;
    break;
  case Policy::CR:
    ending = Ending::CR;
    break;
  case Policy::Platform:
#ifdef Q_OS_WIN
    ending = Ending::CRLF;
#endif
    break;
  case Policy::LF:
    break;
  }
  if (ending != Ending::LF) {
    vte::TextUtils::transformLineEnding(p_source, Ending::LF, ending);
  }
  if (m_bom) {
    p_source.prepend(QChar::ByteOrderMark);
  }
  return p_source;
}

vte::AsciiDocHtmlOptions AsciiDocViewWindowController::renderOptions() const {
  const auto *themes = m_services.get<ThemeService>();
  vte::AsciiDocHtmlOptions options;
  options.m_syntaxTheme = vte::SyntaxHighlighting::resolveTheme(
      themes->getEditorHighlightTheme(), qGray(themes->getBaseBackground().rgb()) < 128);
  options.m_diagramLanguages = AsciiDocRenderController::diagramLanguages();
  return options;
}

QString AsciiDocViewWindowController::ImageSizeEdit::attributes(int p_width, int p_height) const {
  auto fields = otherFields;
  if (p_width > 0) {
    fields.append(QStringLiteral("width=%1").arg(p_width));
  }
  if (p_height > 0) {
    fields.append(QStringLiteral("height=%1").arg(p_height));
  }
  return fields.join(u',');
}

std::optional<AsciiDocViewWindowController::ImageSizeEdit>
AsciiDocViewWindowController::imageSizeEdit(QStringView p_source, int p_start, int p_end) {
  const auto macro = p_source.sliced(p_start, p_end - p_start).trimmed();
  const auto bracket = macro.indexOf(u'[');
  if (!macro.startsWith(u"image:") || bracket < 0 || !macro.endsWith(u']') ||
      macro.contains(u'\n')) {
    return {};
  }
  // A preceding block attribute list can override the macro's dimensions.
  if (macro.startsWith(u"image::")) {
    auto before = p_source.first(p_start);
    while (!before.isEmpty()) {
      before.chop(1); // LF before the macro or its caption.
      const auto line = before.lastIndexOf(u'\n') + 1;
      const auto previous = before.sliced(line).trimmed();
      if (previous.startsWith(u'[') && previous.endsWith(u']')) {
        return {};
      }
      if (!previous.startsWith(u'.')) {
        break;
      }
      before.truncate(line);
    }
  }
  const auto attrs = macro.sliced(bracket + 1).chopped(1);
  // Don't split quoted, escaped or nested values, or flatten attribute references.
  for (const auto ch : attrs) {
    if (QStringView(u"\"'\\[]{}").contains(ch)) {
      return {};
    }
  }
  ImageSizeEdit edit;
  edit.start = int(attrs.data() - p_source.data());
  edit.end = edit.start + int(attrs.size());
  int index = 0;
  bool named = false;
  for (const auto raw : attrs.tokenize(u',')) {
    const auto field = raw.trimmed();
    const auto eq = field.indexOf(u'=');
    int *dimension = nullptr;
    if (eq >= 0) {
      named = true;
      const auto key = field.first(eq);
      if (key.isEmpty() || key.trimmed() != key || key.front().isDigit()) {
        return {};
      }
      if (key == u"width" || key == u"height") {
        dimension = key == u"width" ? &edit.width : &edit.height;
      }
    } else if (index > 0) {
      // Inline and block parsers count empty/mixed positional fields differently.
      if (named || index > 2 || edit.otherFields.isEmpty()) {
        return {};
      }
      dimension = index == 1 ? &edit.width : &edit.height;
    }
    if (dimension) {
      const auto value = field.sliced(eq + 1);
      if (*dimension || value.isEmpty() || value.size() > 6) {
        return {};
      }
      for (const auto ch : value) {
        if (ch < u'0' || ch > u'9') {
          return {};
        }
        *dimension = *dimension * 10 + ch.digitValue();
      }
      if (!*dimension) {
        return {};
      }
    } else if (!field.isEmpty()) {
      edit.otherFields.append(raw.toString());
    }
    ++index;
  }
  return edit;
}

void AsciiDocViewWindowController::openLink(const Buffer2 &p_buffer, const QString &p_link,
                                            const FileOpenSettings &p_settings, QWidget *p_window) {
  if (p_link.isEmpty() || !p_buffer.isValid() || p_buffer.isEncrypted() ||
      p_link.contains(QChar::Null) || p_link.contains('\\')) {
    return;
  }
  const QUrl url(p_link);
  if (!url.isValid()) {
    return;
  }
  const auto scheme = url.scheme();
  if (scheme == "https" || scheme == "http" || scheme == "mailto" || scheme == "ftp") {
    const QPointer<AsciiDocViewWindowController> guard(this);
    const auto node = p_buffer.nodeId();
    const auto confirmation =
        ExternalLinkConfirmation::ask(url, m_services.get<ConfigMgr2>(), p_window);
    if (guard && p_buffer.isValid() && p_buffer.nodeId() == node && confirmation.accept()) {
      QDesktopServices::openUrl(url);
    }
    return;
  }
  if (!scheme.isEmpty() || !url.authority().isEmpty()) {
    return;
  }
  if (m_links->openRegisteredLink(p_buffer, p_link, p_settings)) {
    return;
  }
  const auto base = p_buffer.getResourceBasePath();
  const auto relative = url.path(QUrl::FullyDecoded);
  if (base.isEmpty() || relative.isEmpty() || QDir::isAbsolutePath(relative) ||
      relative.contains('\\') || relative.contains(':') || relative.contains(QChar::Null)) {
    return;
  }
  const QFileInfo file(QDir(base), relative);
  auto *notebooks = m_services.get<NotebookCoreService>();
  auto *buffers = m_services.get<BufferService>();
  const auto *types = m_services.get<FileTypeCoreService>();
  if (!notebooks || !buffers || !types || !file.isFile()) {
    emit message(tr("Link target is unavailable"));
    return;
  }
  const auto path = file.canonicalFilePath();
  const auto resolved = notebooks->resolvePathToNotebook(path);
  const auto canonicalBase = QDir(base).canonicalPath();
  const auto within = QDir(canonicalBase).relativeFilePath(path);
  if (path.isEmpty() || canonicalBase.isEmpty() ||
      (resolved.isEmpty() && (QDir::isAbsolutePath(within) || within == ".." ||
                              within.startsWith(QLatin1String("../")))) ||
      types->getFileType(path).m_typeName == QLatin1String("Others")) {
    emit message(tr("Link target is unavailable"));
    return;
  }
  NodeIdentifier target;
  target.notebookId = resolved.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString();
  target.relativePath = resolved.value(QStringLiteral("relativePath")).toString();
  if (!target.isValid()) {
    target.relativePath = path;
  }
  auto settings = p_settings;
  settings.m_anchor = url.fragment(QUrl::FullyDecoded);
  settings.m_useInternalViewer = true;
  buffers->openBuffer(target, settings);
}
