#include "asciidocviewwindowcontroller.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QTemporaryFile>
#include <QUrl>
#include <QWidget>

#include <vtextedit/textutils.h>
#include <vxcore/notebook_json_keys.h>

#include "asciidocrendercontroller.h"
#include "notelinkcontroller.h"
#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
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

bool AsciiDocViewWindowController::saveAs(const Buffer2 &p_buffer, const QString &p_path,
                                          const QString &p_text) const {
  auto *buffers = m_services.get<BufferService>();
  auto *notebooks = m_services.get<NotebookCoreService>();
  const auto *types = m_services.get<FileTypeCoreService>();
  const QFileInfo info(p_path);
  if (!buffers || !p_buffer.isValid() || p_buffer.isEncrypted() || info.exists() ||
      info.isSymLink() || info.fileName().isEmpty()) {
    return false;
  }
  const auto suffix = info.suffix().toLower();
  if (types ? types->getFileTypeBySuffix(suffix).m_typeName.compare(QLatin1String("AsciiDoc"),
                                                                    Qt::CaseInsensitive) != 0
            : suffix != "adoc" && suffix != "asciidoc" && suffix != "asc") {
    return false;
  }
  const auto directory = info.dir().canonicalPath();
  if (directory.isEmpty()) {
    return false;
  }
  const auto target = QDir(directory).filePath(info.fileName());
  const auto notebook = notebooks ? notebooks->resolvePathToNotebook(target) : QJsonObject();
  const auto id = notebook.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString();
  const auto data = buffers->encodeContent(p_buffer.id(), p_text);
  // Publish a new sibling only. A race with a concurrently created file must
  // never turn a source copy into an overwrite of another open note.
  const auto write = [&]() {
    QTemporaryFile output(target + QStringLiteral(".XXXXXX"));
    if (!output.open() || output.write(data) != data.size() || !output.flush()) {
      return false;
    }
    output.close();
    if (!output.rename(target)) {
      return false;
    }
    output.setAutoRemove(false);
    return true;
  };
  if (id.isEmpty()) {
    return write();
  }
  auto *gate = m_services.get<NotebookIoGate>();
  if (!gate || notebooks->isNotebookReadOnly(id)) {
    return false;
  }
  NotebookIoGate::ScopedTryLock lock(*gate, id, 0);
  return lock.isLocked() && write();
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
