#include "notelinkservice.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QFuture>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QUrl>
#include <QtConcurrent>

#include <algorithm>
#include <limits>

#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/eventbridge.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/nodetransferservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <vxcore/notebook_json_keys.h>
#include <vxcore/vxcore_results.h>

using namespace vnotex;

namespace {
QString fromView(VxCoreUtf8View p_value) {
  return p_value.size ? QString::fromUtf8(p_value.data, static_cast<qsizetype>(p_value.size))
                      : QString();
}

QByteArray fingerprint(const QString &p_text) {
  // Undo identity follows logical editor text, independent of save-time EOL/BOM spelling.
  QString text = p_text;
  text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  if (text.startsWith(QChar::ByteOrderMark))
    text.remove(0, 1);
  return QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256);
}

QByteArray serializeBindings(const QHash<QString, QString> &p_bindings) {
  auto urls = p_bindings.keys();
  std::sort(urls.begin(), urls.end());
  QJsonArray array;
  for (const auto &url : urls)
    array.append(QJsonObject{{QLatin1String(vxcore::kJsonKeyUrl), url},
                             {QLatin1String(vxcore::kJsonKeyTargetId), p_bindings.value(url)}});
  return QJsonDocument(array).toJson(QJsonDocument::Compact);
}

QString sourceId(NotebookCoreService *p_notebooks, const Buffer2 &p_buffer, QString *p_error) {
  VxCoreError error = VXCORE_OK;
  const auto info = p_notebooks->getFileInfo(p_buffer.nodeId().notebookId,
                                             p_buffer.nodeId().relativePath, &error);
  const auto id = info.value(QLatin1String(vxcore::kJsonKeyId)).toString();
  if (p_error && (error != VXCORE_OK || id.isEmpty()))
    *p_error =
        QString::fromUtf8(vxcore_error_message(error == VXCORE_OK ? VXCORE_ERR_NOT_FOUND : error));
  return id;
}

QString localDestination(const QString &p_url, const QString &p_base) {
  const QUrl url(p_url, QUrl::StrictMode);
  if (!url.isValid())
    return {};
  QString path;
  if (url.isLocalFile()) {
    path = url.toLocalFile();
  } else if (url.scheme().isEmpty()) {
    path = url.path(QUrl::FullyDecoded);
#ifdef Q_OS_WIN
  } else if (url.scheme().size() == 1 && p_url.size() > 2 && p_url.at(1) == QLatin1Char(':')) {
    path = p_url.left(2) + url.path(QUrl::FullyDecoded);
#endif
  } else {
    return {};
  }
  if (path.isEmpty())
    return {};
  return QDir::cleanPath(QDir::isAbsolutePath(path) ? path : QDir(p_base).absoluteFilePath(path));
}

bool samePath(const QString &p_left, const QString &p_right) {
#ifdef Q_OS_WIN
  constexpr auto sensitivity = Qt::CaseInsensitive;
#else
  constexpr auto sensitivity = Qt::CaseSensitive;
#endif
  return QDir::cleanPath(p_left).compare(QDir::cleanPath(p_right), sensitivity) == 0;
}

QString relocatedUrl(const QString &p_old, const QString &p_base, const QString &p_absolute) {
  qsizetype suffixStart = p_old.indexOf(QLatin1Char('#'));
  const auto query = p_old.indexOf(QLatin1Char('?'));
  if (query >= 0 && (suffixStart < 0 || query < suffixStart))
    suffixStart = query;
  const QString suffix = suffixStart < 0 ? QString() : p_old.mid(suffixStart);
  const QUrl old(p_old, QUrl::StrictMode);
  if (old.isLocalFile())
    return QUrl::fromLocalFile(p_absolute).toString(QUrl::FullyEncoded) + suffix;
  QUrl destination;
  if (QDir::isAbsolutePath(old.path(QUrl::FullyDecoded))) {
    destination.setPath(QDir::fromNativeSeparators(p_absolute));
  } else {
    destination.setPath(QDir::fromNativeSeparators(QDir(p_base).relativeFilePath(p_absolute)));
  }
  return destination.toString(QUrl::FullyEncoded) + suffix;
}

QString spellDestination(QString p_url, const QString &p_oldRaw, const QString &p_fileTypeName) {
  if (p_fileTypeName.compare(QLatin1String("Typst"), Qt::CaseInsensitive) == 0) {
    p_url.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    p_url.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + p_url + QLatin1Char('"');
  }
  p_url.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
  p_url.replace(QLatin1Char('<'), QStringLiteral("\\<"));
  p_url.replace(QLatin1Char('>'), QStringLiteral("\\>"));
  if (p_oldRaw.startsWith(QLatin1Char('<')) || p_url.contains(QLatin1Char(' ')) ||
      p_url.contains(QLatin1Char('(')) || p_url.contains(QLatin1Char(')')))
    return QLatin1Char('<') + p_url + QLatin1Char('>');
  return p_url;
}
} // namespace

struct NoteLinkService::RefreshTask {
  QString notebookId;
  std::unique_ptr<PreparedNoteLinkRefresh> operation;
  QFuture<VxCoreError> future;
  QFutureWatcher<VxCoreError> *watcher = nullptr;
};

NoteLinkService::NoteLinkService(ServiceLocator &p_services, QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {
  if (auto *bridge = m_services.get<EventBridge>()) {
    connect(bridge, &EventBridge::fileChanged, this,
            [this](const QString &, const QString &) { emit linksChanged(); });
    connect(bridge, &EventBridge::syncFinished, this,
            [this](const QString &, VxCoreError) { emit linksChanged(); });
  }
}

NoteLinkService::~NoteLinkService() {
  finishRefresh(false);
  if (auto *buffers = m_services.get<BufferService>())
    buffers->setNoteLinkService(nullptr);
}

bool NoteLinkService::supports(const Buffer2 &p_buffer) const {
  const auto *buffers = m_services.get<BufferService>();
  const auto *notebooks = m_services.get<NotebookCoreService>();
  return p_buffer.isValid() && p_buffer.isFileBacked() && !p_buffer.isEncrypted() && buffers &&
         notebooks && buffers->isNotebookBundled(p_buffer.nodeId().notebookId) &&
         notebooks->isNoteLinkTrackable(p_buffer.nodeId().relativePath);
}

QVector<NoteLinkOccurrence> NoteLinkService::parseLinks(const QString &p_text,
                                                        QString *p_error) const {
  return parseLinks(QStringLiteral("Markdown"), p_text, p_error);
}

QVector<NoteLinkOccurrence> NoteLinkService::parseLinks(const QString &p_fileTypeName,
                                                        const QString &p_text,
                                                        QString *p_error) const {
  if (p_error)
    p_error->clear();
  const auto bytes = p_text.toUtf8();
  VxCoreNoteLinkParseResult *raw = nullptr;
  VxCoreError error = VXCORE_OK;
  if (auto *notebooks = m_services.get<NotebookCoreService>()) {
    error = notebooks->parseNoteLinksForType(p_fileTypeName, bytes, &raw);
  } else if (p_fileTypeName.compare(QLatin1String("Markdown"), Qt::CaseInsensitive) == 0) {
    error = vxcore_note_links_parse(bytes.constData(), static_cast<size_t>(bytes.size()), &raw);
  } else {
    error = VXCORE_ERR_UNSUPPORTED;
  }
  const std::unique_ptr<VxCoreNoteLinkParseResult, decltype(&vxcore_note_link_parse_result_free)>
      owner(raw, vxcore_note_link_parse_result_free);
  if (error != VXCORE_OK) {
    if (p_error)
      *p_error = QString::fromUtf8(vxcore_error_message(error));
    return {};
  }
  const auto *view = vxcore_note_link_parse_result_view(raw);
  struct Position {
    size_t byte;
    int utf16 = -1;
  };
  QVector<Position> positions;
  positions.reserve(static_cast<qsizetype>(view->count * 4));
  for (size_t i = 0; i < view->count; ++i) {
    const auto &span = view->spans[i];
    for (const size_t offset :
         {span.source_start, span.source_end, span.destination_start, span.destination_end}) {
      if (offset != std::numeric_limits<size_t>::max())
        positions.append({offset, -1});
    }
  }
  std::sort(positions.begin(), positions.end(),
            [](const auto &a, const auto &b) { return a.byte < b.byte; });
  positions.erase(std::unique(positions.begin(), positions.end(),
                              [](const auto &a, const auto &b) { return a.byte == b.byte; }),
                  positions.end());
  size_t cursor = 0;
  int utf16 = 0;
  for (auto &position : positions) {
    if (position.byte > static_cast<size_t>(bytes.size()))
      continue;
    while (cursor < position.byte) {
      const auto lead = static_cast<unsigned char>(bytes.at(static_cast<qsizetype>(cursor)));
      const size_t length = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
      if (cursor + length > position.byte)
        break;
      cursor += length;
      utf16 += length == 4 ? 2 : 1;
    }
    if (cursor == position.byte)
      position.utf16 = utf16;
  }
  const auto convert = [&](size_t p_offset) {
    const auto it = std::lower_bound(
        positions.cbegin(), positions.cend(), p_offset,
        [](const auto &p_position, size_t p_value) { return p_position.byte < p_value; });
    return it != positions.cend() && it->byte == p_offset ? it->utf16 : -1;
  };
  QVector<NoteLinkOccurrence> result;
  result.reserve(static_cast<qsizetype>(view->count));
  for (size_t i = 0; i < view->count; ++i) {
    const auto &span = view->spans[i];
    NoteLinkOccurrence occurrence;
    occurrence.url = fromView(span.url);
    occurrence.sourceStart = convert(span.source_start);
    occurrence.sourceEnd = convert(span.source_end);
    occurrence.destinationStart = convert(span.destination_start);
    occurrence.destinationEnd = convert(span.destination_end);
    occurrence.lineNumber = span.line_number;
    occurrence.isImage = span.is_image != 0;
    occurrence.isReference = span.is_reference != 0;
    occurrence.nodeId = fromView(span.node_id);
    occurrence.context = fromView(span.context);
    if (occurrence.nodeId.isEmpty() &&
        (occurrence.sourceStart < 0 || occurrence.sourceEnd < occurrence.sourceStart)) {
      if (p_error)
        *p_error = tr("The note link positions do not match the displayed text.");
      return {};
    }
    result.append(std::move(occurrence));
  }
  return result;
}

QVector<NoteLinkBinding> NoteLinkService::bindings(const Buffer2 &p_buffer,
                                                   QString *p_error) const {
  if (p_error)
    p_error->clear();
  auto *notebooks = m_services.get<NotebookCoreService>();
  if (!supports(p_buffer) || !notebooks) {
    if (p_error)
      *p_error = tr("Link tracking requires an ordinary supported note in a bundled notebook.");
    return {};
  }
  const auto id = sourceId(notebooks, p_buffer, p_error);
  return id.isEmpty() ? QVector<NoteLinkBinding>()
                      : notebooks->noteLinkBindings(p_buffer.nodeId(), id, p_error);
}

NoteLinkLocation NoteLinkService::resolve(const QString &p_targetId) const {
  auto *notebooks = m_services.get<NotebookCoreService>();
  if (!notebooks) {
    NoteLinkLocation result;
    result.targetId = p_targetId;
    result.status = NoteLinkStatus::Unsupported;
    return result;
  }
  auto result = notebooks->resolveNoteLink(p_targetId);
  if (!result.pendingTransferId.isEmpty() && !result.node.notebookId.isEmpty())
    m_pendingMoves.insert(result.pendingTransferId, {result.node.notebookId, p_targetId});
  return result;
}

NoteLinkLocation NoteLinkService::resolveLink(const Buffer2 &p_buffer, const QString &p_url,
                                              bool *p_registered) const {
  if (p_registered)
    *p_registered = false;
  if (!supports(p_buffer)) {
    NoteLinkLocation result;
    result.status = NoteLinkStatus::Unsupported;
    return result;
  }
  const auto draft = m_drafts.constFind(p_buffer.id());
  QString error;
  const auto persisted = bindings(p_buffer, &error);
  if (!error.isEmpty()) {
    if (p_registered)
      *p_registered = true; // Broken metadata must not redirect through a possibly reused path.
    NoteLinkLocation result;
    result.status = NoteLinkStatus::RecoveryError;
    result.error = error;
    return result;
  }
  if (draft != m_drafts.cend()) {
    QHash<QString, QString> authoritative;
    for (const auto &binding : persisted)
      authoritative.insert(binding.url, binding.targetId);
    const auto currentFingerprint =
        QCryptographicHash::hash(serializeBindings(authoritative), QCryptographicHash::Sha256);
    const auto epoch =
        m_services.get<BufferService>()->snapshotPublication(p_buffer.id()).bufferEpoch;
    if (draft->epoch != epoch ||
        draft->sourceId != sourceId(m_services.get<NotebookCoreService>(), p_buffer, nullptr) ||
        currentFingerprint != draft->authoritativeFingerprint) {
      if (p_registered)
        *p_registered = true;
      NoteLinkLocation result;
      result.status = NoteLinkStatus::RecoveryError;
      result.error =
          tr("The source note's registered link identities changed. Reload before following them.");
      return result;
    }
    const auto target = draft->currentBindings.constFind(p_url);
    if (target != draft->currentBindings.cend()) {
      if (p_registered)
        *p_registered = true;
      return resolve(*target);
    }
    if (draft->removedUrls.contains(p_url)) {
      // User deleted this URL in the current session before syncing metadata.
      return {};
    }
  }
  for (const auto &binding : persisted) {
    if (binding.url == p_url) {
      if (p_registered)
        *p_registered = true;
      return resolve(binding.targetId);
    }
  }
  return {};
}

NoteLinkService::DraftState *NoteLinkService::draftState(const Buffer2 &p_buffer,
                                                         QString *p_error) {
  if (!supports(p_buffer)) {
    if (p_error)
      *p_error = tr("This buffer does not support persistent note links.");
    return nullptr;
  }
  auto *buffers = m_services.get<BufferService>();
  const auto publication = buffers->snapshotPublication(p_buffer.id());
  auto it = m_drafts.find(p_buffer.id());
  if (it != m_drafts.end() && it->epoch == publication.bufferEpoch)
    return &it.value();
  DraftState state;
  state.epoch = publication.bufferEpoch;
  state.sourceId = sourceId(m_services.get<NotebookCoreService>(), p_buffer, p_error);
  if (state.sourceId.isEmpty())
    return nullptr;
  QString error;
  for (const auto &binding : bindings(p_buffer, &error))
    state.currentBindings.insert(binding.url, binding.targetId);
  if (!error.isEmpty()) {
    if (p_error)
      *p_error = error;
    return nullptr;
  }
  state.authoritativeFingerprint = QCryptographicHash::hash(
      serializeBindings(state.currentBindings), QCryptographicHash::Sha256);
  it = m_drafts.insert(p_buffer.id(), std::move(state));
  return &it.value();
}

bool NoteLinkService::claimOpenCheck(const Buffer2 &p_buffer) {
  auto *state = draftState(p_buffer, nullptr);
  if (!state || state->checked)
    return false;
  state->checked = true;
  return true;
}

void NoteLinkService::registerDraftHistory(const QString &p_bufferId, QObject *p_owner,
                                           quint64 p_writerKey,
                                           std::function<NoteLinkHistory()> p_provider) {
  unregisterDraftHistory(p_bufferId, p_owner);
  m_historyProviders[p_bufferId].append({p_owner, p_writerKey, std::move(p_provider)});
}

void NoteLinkService::unregisterDraftHistory(const QString &p_bufferId, QObject *p_owner) {
  auto it = m_historyProviders.find(p_bufferId);
  if (it == m_historyProviders.end())
    return;
  auto &providers = it.value();
  providers.erase(std::remove_if(providers.begin(), providers.end(),
                                 [&](const auto &provider) {
                                   return !provider.owner || provider.owner == p_owner;
                                 }),
                  providers.end());
  if (providers.isEmpty())
    m_historyProviders.erase(it);
}

void NoteLinkService::observeDraftHistory(const Buffer2 &p_buffer, const QString &p_text,
                                          const NoteLinkHistory &p_history) {
  // Only track draft history when a draft/repair session is active or the note
  // already has persisted links (avoiding parsing/IO on every keystroke for
  // ordinary notes with no registered links).
  if (!m_drafts.contains(p_buffer.id())) {
    auto *state = draftState(p_buffer, nullptr);
    if (!state || state->currentBindings.isEmpty()) {
      m_drafts.remove(p_buffer.id());
      return;
    }
  }
  updateDraft(p_buffer, p_text, &p_history, nullptr);
}

bool NoteLinkService::updateDraft(const Buffer2 &p_buffer, const QString &p_text,
                                  const NoteLinkHistory *p_history, QString *p_error) {
  if (p_error)
    p_error->clear();
  auto *state = draftState(p_buffer, p_error);
  if (!state)
    return false;
  QString metadataError;
  const auto persisted = bindings(p_buffer, &metadataError);
  QHash<QString, QString> authoritative;
  for (const auto &binding : persisted)
    authoritative.insert(binding.url, binding.targetId);
  if (!metadataError.isEmpty() ||
      QCryptographicHash::hash(serializeBindings(authoritative), QCryptographicHash::Sha256) !=
          state->authoritativeFingerprint) {
    if (p_error)
      *p_error =
          metadataError.isEmpty()
              ? tr("The note's registered links changed outside this editor. Reload before saving.")
              : metadataError;
    return false;
  }
  const auto *types = m_services.get<FileTypeCoreService>();
  const auto typeName = types ? types->getFileType(p_buffer.nodeId().relativePath).m_typeName
                              : QStringLiteral("Markdown");
  QString error;
  const auto occurrences = parseLinks(typeName, p_text, &error);
  if (!error.isEmpty()) {
    if (p_error)
      *p_error = error;
    return false;
  }
  QSet<QString> present;
  for (const auto &occurrence : occurrences) {
    if (!occurrence.isImage)
      present.insert(occurrence.url);
  }
  const auto hash = fingerprint(p_text);
  auto current = state->currentBindings;
  if (p_history && state->hasHistory) {
    if (p_history->editSerial != state->history.editSerial) {
      auto future = state->versions.upperBound(state->history.undoSteps);
      state->versions.erase(future, state->versions.end());
    } else if (p_history->undoSteps != state->history.undoSteps) {
      auto previous = state->versions.upperBound(p_history->undoSteps);
      if (previous != state->versions.begin()) {
        --previous;
        current = previous->bindings;
      }
    }
  }
  if (!state->repairFingerprint.isEmpty() && state->repairFingerprint == hash) {
    current = state->repairBindings;
    state->repairFingerprint.clear();
    state->repairBindings.clear();
  }
  for (const auto &binding : persisted) {
    if (!present.contains(binding.url)) {
      state->removedUrls.insert(binding.url);
      continue;
    }
    if (state->removedUrls.contains(binding.url) && !current.contains(binding.url)) {
      // Deleted earlier in this session and now freshly retyped; do not resurrect old UUID.
      continue;
    }
    if (current.contains(binding.url) && current.value(binding.url) != binding.targetId) {
      if (p_error)
        *p_error =
            tr("The note's link identities changed outside this editor. Reload before saving.");
      return false;
    }
    current.insert(binding.url, binding.targetId);
    state->removedUrls.remove(binding.url);
  }
  for (auto it = current.begin(); it != current.end();) {
    if (!present.contains(it.key()))
      it = current.erase(it);
    else
      ++it;
  }
  state->currentBindings = std::move(current);
  state->fingerprint = hash;
  if (p_history) {
    state->history = *p_history;
    state->hasHistory = true;
    state->versions[p_history->undoSteps] = {hash, state->currentBindings};
  }
  return true;
}

QByteArray NoteLinkService::draftBindings(const Buffer2 &p_buffer, const QString &p_text,
                                          QString *p_error, bool p_useEditorHistory) {
  NoteLinkHistory history;
  const NoteLinkHistory *selected = nullptr;
  auto *buffers = m_services.get<BufferService>();
  const auto providers = m_historyProviders.constFind(p_buffer.id());
  if (p_useEditorHistory && providers != m_historyProviders.cend()) {
    for (const auto &provider : *providers) {
      if (provider.owner && provider.get &&
          buffers->isActiveWriter(p_buffer.id(), provider.writerKey)) {
        history = provider.get();
        selected = &history;
        break;
      }
    }
  }
  if (p_useEditorHistory && !updateDraft(p_buffer, p_text, selected, p_error))
    return {};
  auto *state = draftState(p_buffer, p_error);
  if (!state)
    return {};
  QString error;
  const auto known = p_useEditorHistory ? serializeBindings(state->currentBindings)
                                        : persistedBindings(p_buffer, &error);
  if (!error.isEmpty()) {
    if (p_error)
      *p_error = error;
    return {};
  }
  const auto resolved = m_services.get<NotebookCoreService>()->bindNoteLinkSnapshot(
      p_buffer.nodeId(), state->sourceId, p_text.toUtf8(), known, &error);
  if (!error.isEmpty()) {
    if (p_error)
      *p_error = error;
    return {};
  }
  QHash<QString, QString> fullMap;
  for (const auto &binding : resolved)
    fullMap.insert(binding.url, binding.targetId);
  if (p_useEditorHistory) {
    state->currentBindings = fullMap;
    if (state->hasHistory)
      state->versions[state->history.undoSteps] = {fingerprint(p_text), fullMap};
  }
  if (p_error)
    p_error->clear();
  return serializeBindings(fullMap);
}

QByteArray NoteLinkService::persistedBindings(const Buffer2 &p_buffer, QString *p_error) const {
  QHash<QString, QString> map;
  QString error;
  for (const auto &binding : bindings(p_buffer, &error))
    map.insert(binding.url, binding.targetId);
  const auto serialized = serializeBindings(map);
  const auto state = m_drafts.constFind(p_buffer.id());
  if (error.isEmpty() && state != m_drafts.cend() &&
      QCryptographicHash::hash(serialized, QCryptographicHash::Sha256) !=
          state->authoritativeFingerprint)
    error = tr("The registered links changed outside this editor. Reload before saving.");
  if (p_error)
    *p_error = error;
  return error.isEmpty() ? serialized : QByteArray();
}

void NoteLinkService::didSave(const Buffer2 &p_buffer) {
  auto state = m_drafts.find(p_buffer.id());
  if (state != m_drafts.end()) {
    QString error;
    const auto current = metadataFingerprint(p_buffer, &error);
    if (error.isEmpty())
      state->authoritativeFingerprint = current;
    state->removedUrls.clear();
  }
  QMetaObject::invokeMethod(this, [this]() { emit linksChanged(); }, Qt::QueuedConnection);
}

bool NoteLinkService::syncBufferLinks(const Buffer2 &p_buffer, QString *p_error) {
  if (p_error)
    p_error->clear();
  auto *buffers = m_services.get<BufferService>();
  auto *notebooks = m_services.get<NotebookCoreService>();
  auto *gate = m_services.get<NotebookIoGate>();
  if (!buffers || !notebooks || !gate || !supports(p_buffer) || p_buffer.isReadOnly()) {
    return false;
  }
  const auto bufferId = p_buffer.id();
  if (buffers->isDirty(bufferId) || buffers->isSaveQueueBusy(bufferId) || p_buffer.isModified()) {
    return false;
  }
  QString text;
  bool readOnly = false;
  QString error;
  if (!buffers->readTextSnapshot(p_buffer.nodeId(), &text, &readOnly, &error) || readOnly) {
    if (p_error && !error.isEmpty())
      *p_error = error;
    return false;
  }
  const auto id = sourceId(notebooks, p_buffer, &error);
  if (id.isEmpty()) {
    if (p_error && !error.isEmpty())
      *p_error = error;
    return false;
  }
  QByteArray knownBindings = QByteArrayLiteral("[]");
  bool draftIsComplete = false;
  const auto publication = buffers->snapshotPublication(bufferId);
  auto stateIt = m_drafts.find(bufferId);
  if (stateIt != m_drafts.end() && stateIt->epoch == publication.bufferEpoch) {
    // Refresh draft bindings against the durable text so undo/repair/deletion
    // state is reflected accurately.
    if (updateDraft(p_buffer, text, nullptr, nullptr)) {
      knownBindings = serializeBindings(stateIt->currentBindings);
      draftIsComplete = !stateIt->removedUrls.isEmpty();
    } else {
      knownBindings = serializeBindings(stateIt->currentBindings);
    }
  } else {
    const auto persisted = bindings(p_buffer, &error);
    if (!error.isEmpty()) {
      qWarning() << "NoteLinkService::syncBufferLinks: failed to read bindings for"
                 << p_buffer.nodeId().relativePath << ":" << error;
      if (p_error)
        *p_error = error;
      return false;
    }
    QHash<QString, QString> map;
    for (const auto &b : persisted)
      map.insert(b.url, b.targetId);
    knownBindings = serializeBindings(map);
  }

  bool changed = false;
  bool ok = false;
  {
    NotebookIoGate::ScopedTryLock lock(*gate, p_buffer.nodeId().notebookId, 0);
    if (!lock.isLocked()) {
      qDebug() << "NoteLinkService::syncBufferLinks: skipped while notebook IO gate is busy for"
               << p_buffer.nodeId().relativePath;
      return false;
    }
    ok = notebooks->syncNoteLinks(p_buffer.nodeId(), id, text.toUtf8(), knownBindings,
                                  draftIsComplete, &changed, &error);
  }
  if (!ok) {
    qWarning() << "NoteLinkService::syncBufferLinks: best-effort sync failed for"
               << p_buffer.nodeId().relativePath << ":" << error;
    if (p_error)
      *p_error = error;
    return false;
  }
  stateIt = m_drafts.find(bufferId);
  if (stateIt != m_drafts.end()) {
    QString fpError;
    const auto current = metadataFingerprint(p_buffer, &fpError);
    if (fpError.isEmpty())
      stateIt->authoritativeFingerprint = current;
    stateIt->removedUrls.clear();
  }
  if (changed) {
    QMetaObject::invokeMethod(this, [this]() { emit linksChanged(); }, Qt::QueuedConnection);
  }
  return true;
}

void NoteLinkService::didReload(const QString &p_bufferId) {
  m_drafts.remove(p_bufferId);
  emit linksChanged();
}

QByteArray NoteLinkService::metadataFingerprint(const Buffer2 &p_buffer, QString *p_error) const {
  QHash<QString, QString> map;
  for (const auto &binding : bindings(p_buffer, p_error))
    map.insert(binding.url, binding.targetId);
  return QCryptographicHash::hash(serializeBindings(map), QCryptographicHash::Sha256);
}

NoteLinkRepairPlan NoteLinkService::prepareRepair(const Buffer2 &p_buffer, const QString &p_text,
                                                  quint64 p_viewGeneration) {
  NoteLinkRepairPlan plan;
  if (draftBindings(p_buffer, p_text, &plan.error).isEmpty())
    return plan;
  auto *state = draftState(p_buffer, &plan.error);
  if (!state)
    return plan;
  auto *buffers = m_services.get<BufferService>();
  auto *notebooks = m_services.get<NotebookCoreService>();
  plan.bufferId = p_buffer.id();
  plan.sourceId = state->sourceId;
  plan.source = p_buffer.nodeId();
  plan.bufferEpoch = state->epoch;
  plan.viewGeneration = p_viewGeneration;
  plan.editorRevision = buffers->currentRevision(p_buffer.id());
  plan.expectedText = p_text;
  plan.metadataFingerprint = metadataFingerprint(p_buffer, &plan.error);
  if (!plan.error.isEmpty())
    return plan;
  const auto *types = m_services.get<FileTypeCoreService>();
  const auto typeName = types ? types->getFileType(p_buffer.nodeId().relativePath).m_typeName
                              : QStringLiteral("Markdown");
  const auto occurrences = parseLinks(typeName, p_text, &plan.error);
  if (!plan.error.isEmpty())
    return plan;
  auto resulting = state->currentBindings;
  QHash<QString, NoteLinkLocation> locations;
  const auto registered = notebooks->queryNoteLinks(plan.sourceId, false, &plan.error);
  if (!plan.error.isEmpty())
    return plan;
  for (const auto &row : registered)
    locations.insert(row.targetId, row.target);
  QHash<quint64, qsizetype> spans;
  for (auto binding = state->currentBindings.cbegin(); binding != state->currentBindings.cend();
       ++binding) {
    if (!locations.contains(binding.value()))
      locations.insert(binding.value(), resolve(binding.value()));
    const auto target = locations.value(binding.value());
    if (target.status != NoteLinkStatus::Unique)
      continue;
    const auto absolute =
        notebooks->buildAbsolutePath(target.node.notebookId, target.node.relativePath);
    const auto oldPath = localDestination(binding.key(), p_buffer.getResourceBasePath());
    if (absolute.isEmpty() || oldPath.isEmpty() || samePath(oldPath, absolute))
      continue;
    const auto replacementUrl =
        relocatedUrl(binding.key(), p_buffer.getResourceBasePath(), absolute);
    if (resulting.contains(replacementUrl) && resulting.value(replacementUrl) != binding.value()) {
      plan.error = tr("A repaired URL would conflict with another registered note identity.");
      plan.replacements.clear();
      return plan;
    }
    bool foundUse = false;
    for (const auto &occurrence : occurrences) {
      if (occurrence.url != binding.key() || occurrence.isImage)
        continue;
      if (occurrence.destinationStart < 0 ||
          occurrence.destinationEnd <= occurrence.destinationStart) {
        plan.error = tr("A registered link has no safely editable destination.");
        plan.replacements.clear();
        return plan;
      }
      foundUse = true;
      const quint64 key = (quint64(quint32(occurrence.destinationStart)) << 32) |
                          quint32(occurrence.destinationEnd);
      if (spans.contains(key))
        continue;
      NoteLinkReplacement replacement;
      replacement.oldUrl = binding.key();
      replacement.newUrl = replacementUrl;
      replacement.targetId = binding.value();
      replacement.start = occurrence.destinationStart;
      replacement.end = occurrence.destinationEnd;
      replacement.rawBefore = p_text.mid(replacement.start, replacement.end - replacement.start);
      replacement.rawAfter = spellDestination(replacementUrl, replacement.rawBefore, typeName);
      for (const auto &use : occurrences) {
        if (use.destinationStart == replacement.start && use.destinationEnd == replacement.end) {
          ++replacement.occurrenceCount;
          replacement.imageCount += use.isImage;
        }
      }
      spans.insert(key, plan.replacements.size());
      plan.replacements.append(std::move(replacement));
    }
    if (foundUse) {
      resulting.remove(binding.key());
      resulting.insert(replacementUrl, binding.value());
    }
  }
  for (auto it = resulting.cbegin(); it != resulting.cend(); ++it)
    plan.bindings.append({it.key(), it.value()});
  std::sort(plan.replacements.begin(), plan.replacements.end(),
            [](const auto &a, const auto &b) { return a.start > b.start; });
  return plan;
}

bool NoteLinkService::validateRepair(const Buffer2 &p_buffer, const QString &p_text,
                                     quint64 p_viewGeneration, const NoteLinkRepairPlan &p_plan,
                                     QString *p_error) const {
  if (p_error)
    p_error->clear();
  const auto fail = [&](const QString &message) {
    if (p_error)
      *p_error = message;
    return false;
  };
  auto *buffers = m_services.get<BufferService>();
  auto *notebooks = m_services.get<NotebookCoreService>();
  if (!supports(p_buffer) || p_buffer.isReadOnly() || p_buffer.id() != p_plan.bufferId ||
      p_buffer.nodeId() != p_plan.source || p_viewGeneration != p_plan.viewGeneration ||
      p_text != p_plan.expectedText ||
      buffers->snapshotPublication(p_buffer.id()).bufferEpoch != p_plan.bufferEpoch ||
      buffers->currentRevision(p_buffer.id()) != p_plan.editorRevision ||
      sourceId(notebooks, p_buffer, nullptr) != p_plan.sourceId)
    return fail(tr("The note changed while its links were being reviewed. Review it again."));
  QString error;
  if (metadataFingerprint(p_buffer, &error) != p_plan.metadataFingerprint || !error.isEmpty())
    return fail(error.isEmpty() ? tr("The registered links changed while the review was open.")
                                : error);
  QHash<QString, NoteLinkLocation> locations;
  const auto registered = notebooks->queryNoteLinks(p_plan.sourceId, false, &error);
  if (!error.isEmpty())
    return fail(error);
  for (const auto &row : registered)
    locations.insert(row.targetId, row.target);
  int previousStart = p_text.size();
  for (const auto &replacement : p_plan.replacements) {
    if (replacement.start < 0 || replacement.end > previousStart ||
        p_text.mid(replacement.start, replacement.end - replacement.start) != replacement.rawBefore)
      return fail(tr("The reviewed link destination no longer matches the source."));
    previousStart = replacement.start;
    if (!locations.contains(replacement.targetId))
      locations.insert(replacement.targetId, resolve(replacement.targetId));
    const auto target = locations.value(replacement.targetId);
    const auto absolute =
        target.status == NoteLinkStatus::Unique
            ? notebooks->buildAbsolutePath(target.node.notebookId, target.node.relativePath)
            : QString();
    if (absolute.isEmpty() || relocatedUrl(replacement.oldUrl, p_buffer.getResourceBasePath(),
                                           absolute) != replacement.newUrl)
      return fail(
          tr("A linked note moved again. Review the new destinations before applying them."));
  }
  return true;
}

bool NoteLinkService::rememberRepair(const Buffer2 &p_buffer, const NoteLinkRepairPlan &p_plan,
                                     QString *p_error) {
  if (!validateRepair(p_buffer, p_plan.expectedText, p_plan.viewGeneration, p_plan, p_error) ||
      draftBindings(p_buffer, p_plan.expectedText, p_error).isEmpty())
    return false;
  auto *state = draftState(p_buffer, p_error);
  if (!state)
    return false;
  state->repairFingerprint = fingerprint(repairedText(p_plan));
  state->repairBindings.clear();
  for (const auto &binding : p_plan.bindings)
    state->repairBindings.insert(binding.url, binding.targetId);
  return true;
}

QString NoteLinkService::repairedText(const NoteLinkRepairPlan &p_plan) {
  QString result = p_plan.expectedText;
  for (const auto &replacement : p_plan.replacements)
    result.replace(replacement.start, replacement.end - replacement.start, replacement.rawAfter);
  return result;
}

void NoteLinkService::forgetBuffer(const QString &p_bufferId) {
  m_drafts.remove(p_bufferId);
  m_historyProviders.remove(p_bufferId);
}

QVector<NoteLinkRow> NoteLinkService::linkEdges(const QString &p_rootId, bool p_incoming,
                                                QString *p_error) const {
  if (p_error)
    p_error->clear();
  auto *notebooks = m_services.get<NotebookCoreService>();
  auto *buffers = m_services.get<BufferService>();
  if (!notebooks || !buffers || p_rootId.isEmpty()) {
    if (p_error)
      *p_error = tr("The note identity or notebook services are unavailable.");
    return {};
  }
  const auto root = resolve(p_rootId);
  if (root.status != NoteLinkStatus::Unique) {
    if (p_error)
      *p_error = root.error.isEmpty() ? tr("The graph note identity is unavailable or ambiguous.")
                                      : root.error;
    return {};
  }
  auto edges = notebooks->queryNoteLinks(p_rootId, p_incoming, p_error);
  for (const auto &edge : edges) {
    if (!edge.target.pendingTransferId.isEmpty())
      m_pendingMoves.insert(edge.target.pendingTransferId,
                            {edge.target.node.notebookId, edge.targetId});
  }
  return edges;
}

QVector<NoteLinkRow> NoteLinkService::expandOccurrences(const QVector<NoteLinkRow> &p_edges) const {
  auto *notebooks = m_services.get<NotebookCoreService>();
  auto *buffers = m_services.get<BufferService>();
  if (!notebooks || !buffers || p_edges.isEmpty()) {
    return {};
  }
  struct SourceSnapshot {
    QString text;
    QVector<NoteLinkOccurrence> occurrences;
    bool valid = false;
  };
  QHash<NodeIdentifier, SourceSnapshot> snapshots;
  QVector<NoteLinkRow> result;
  result.reserve(p_edges.size());
  for (const auto &edge : p_edges) {
    if (!edge.target.pendingTransferId.isEmpty())
      m_pendingMoves.insert(edge.target.pendingTransferId,
                            {edge.target.node.notebookId, edge.targetId});
    auto snapshot = snapshots.find(edge.source);
    if (snapshot == snapshots.end()) {
      SourceSnapshot source;
      // Query supplied a complete identity snapshot. Revalidate this selected path,
      // not the entire notebook forest again for every referring source.
      const auto info = notebooks->getFileInfo(edge.source.notebookId, edge.source.relativePath);
      if (info.value(QLatin1String(vxcore::kJsonKeyId)).toString() == edge.sourceId) {
        const bool protectedSource = info.value(QLatin1String(vxcore::kJsonKeyMetadata))
                                         .toObject()
                                         .value(QLatin1String(vxcore::kJsonKeyEncrypted))
                                         .toBool();
        bool readOnly = false;
        QString error;
        if (!protectedSource &&
            buffers->readTextSnapshot(edge.source, &source.text, &readOnly, &error)) {
          const auto *types = m_services.get<FileTypeCoreService>();
          const auto typeName = types ? types->getFileType(edge.source.relativePath).m_typeName
                                      : QStringLiteral("Markdown");
          source.occurrences = parseLinks(typeName, source.text, &error);
          source.valid = error.isEmpty();
        }
      }
      snapshot = snapshots.insert(edge.source, std::move(source));
    }
    bool found = false;
    if (snapshot->valid) {
      for (const auto &occurrence : snapshot->occurrences) {
        if (occurrence.isImage || occurrence.url != edge.url)
          continue;
        auto row = edge;
        if (!occurrence.nodeId.isEmpty()) {
          row.nodeId = occurrence.nodeId;
          row.context = occurrence.context;
          row.lineNumber = 0;
          row.columnStart = 0;
          row.columnEnd = 0;
          row.sourceStart = -1;
          row.sourceEnd = -1;
          row.occurrenceCount = 1;
        } else {
          const int start =
              occurrence.sourceStart > 0
                  ? snapshot->text.lastIndexOf(QLatin1Char('\n'), occurrence.sourceStart - 1) + 1
                  : 0;
          int end = snapshot->text.indexOf(QLatin1Char('\n'), occurrence.sourceStart);
          if (end < 0)
            end = snapshot->text.size();
          row.context = snapshot->text.mid(start, end - start);
          row.lineNumber = occurrence.lineNumber;
          row.columnStart = occurrence.sourceStart - start;
          row.columnEnd = std::min(occurrence.sourceEnd, end) - start;
          row.sourceStart = occurrence.sourceStart;
          row.sourceEnd = occurrence.sourceEnd;
          row.occurrenceCount = 1;
        }
        result.append(std::move(row));
        found = true;
      }
    }
    if (!found) {
      auto stale = edge;
      stale.needsRefresh = true;
      result.append(std::move(stale));
    }
  }
  return result;
}

QVector<NoteLinkRow> NoteLinkService::links(const QString &p_rootId, bool p_incoming,
                                            QString *p_error) const {
  const auto edges = linkEdges(p_rootId, p_incoming, p_error);
  if (edges.isEmpty())
    return {};
  return expandOccurrences(edges);
}

void NoteLinkService::refreshNotebook(const QString &p_notebookId) {
  if (m_refreshRunning) {
    emit refreshFinished(p_notebookId, false, tr("A link metadata refresh is already running."));
    return;
  }
  auto *notebooks = m_services.get<NotebookCoreService>();
  auto *buffers = m_services.get<BufferService>();
  auto *gate = m_services.get<NotebookIoGate>();
  if (!notebooks || !buffers || !gate) {
    emit refreshFinished(p_notebookId, false, tr("The notebook services are unavailable."));
    return;
  }
  QStringList deferred;
  for (const auto &value : buffers->listBuffers()) {
    const auto record = value.toObject();
    const auto bufferId = record.value(QLatin1String(vxcore::kJsonKeyId)).toString();
    const auto buffer = buffers->getBufferHandle(bufferId);
    if (buffer.isValid() && buffer.nodeId().notebookId == p_notebookId &&
        (buffers->isDirty(bufferId) || buffers->isSaveQueueBusy(bufferId))) {
      const auto id = sourceId(notebooks, buffer, nullptr);
      if (!id.isEmpty())
        deferred.append(id);
    }
  }
  QString error;
  auto operation = notebooks->prepareNoteLinkRefresh(p_notebookId, deferred, &error);
  if (!operation) {
    emit refreshFinished(p_notebookId, false, error);
    return;
  }
  m_refresh = std::make_unique<RefreshTask>();
  m_refresh->notebookId = p_notebookId;
  m_refresh->operation = std::move(operation);
  m_refresh->watcher = new QFutureWatcher<VxCoreError>(this);
  m_refreshRunning = true;
  auto *prepared = m_refresh->operation.get();
  m_refresh->future = QtConcurrent::run([prepared, gate, p_notebookId]() {
    NotebookIoGate::ScopedLock lock(*gate, p_notebookId);
    return prepared->execute();
  });
  connect(m_refresh->watcher, &QFutureWatcher<VxCoreError>::finished, this,
          [this]() { finishRefresh(true); });
  m_refresh->watcher->setFuture(m_refresh->future);
}

void NoteLinkService::finishRefresh(bool p_notify) {
  if (!m_refresh)
    return;
  m_refresh->future.waitForFinished();
  const auto notebookId = m_refresh->notebookId;
  const auto summary =
      m_services.get<NotebookCoreService>()->completeNoteLinkRefresh(*m_refresh->operation);
  disconnect(m_refresh->watcher, nullptr, this, nullptr);
  delete m_refresh->watcher;
  m_refresh.reset();
  m_refreshRunning = false;
  if (summary.error == VXCORE_OK) {
    auto *buffers = m_services.get<BufferService>();
    for (auto state = m_drafts.begin(); state != m_drafts.end(); ++state) {
      const auto buffer = buffers->getBufferHandle(state.key());
      if (!buffer.isValid() || buffer.nodeId().notebookId != notebookId)
        continue;
      QString error;
      const auto current = metadataFingerprint(buffer, &error);
      if (error.isEmpty())
        state->authoritativeFingerprint = current;
    }
  }
  if (p_notify) {
    emit linksChanged();
    const auto message =
        summary.error == VXCORE_OK
            ? tr("Refreshed %1 notes; %2 changed, %3 deferred, %4 unresolved links.")
                  .arg(summary.scanned)
                  .arg(summary.changed)
                  .arg(summary.deferred)
                  .arg(summary.unavailable)
            : tr("Link metadata refresh did not finish completely: %1")
                  .arg(QString::fromUtf8(vxcore_error_message(summary.error)));
    emit refreshFinished(notebookId, summary.error == VXCORE_OK, message);
  }
}

void NoteLinkService::resumeMove(const QString &p_transferId) {
  const auto location = m_pendingMoves.constFind(p_transferId);
  auto *transfers = m_services.get<NodeTransferService>();
  if (location == m_pendingMoves.cend() || !transfers) {
    emit moveResumeFinished(false, tr("Refresh the links to locate the pending move."));
    return;
  }
  const auto result = transfers->resumePendingMove(location->first, location->second);
  const bool success = result.m_status == NodeTransferItemResult::Status::Moved;
  if (success)
    m_pendingMoves.remove(p_transferId);
  emit linksChanged();
  emit moveResumeFinished(success, success ? tr("The pending move has been finalized.")
                                           : result.m_errorMessage);
}

bool NoteLinkService::isRefreshRunning() const { return m_refreshRunning; }
