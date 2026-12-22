#include "protocol.h"

#include "management.h"
#include <QDir>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QtEndian>

namespace vnotex::owneripc {
namespace {
using Action = ManagementAction;
constexpr const char *c_actions[] = {"notebook.create", "notebook.open", "notebook.close",
                                     "folder.create",   "folder.rename", "folder.move",
                                     "note.move",       "tag.list",      "tag.create",
                                     "tag.add",         "tag.remove",    "tag.delete"};

bool validRequest(const ManagementRequest &r) {
  const bool create = r.action == Action::CreateNotebook;
  const bool registration = create || r.action == Action::OpenNotebook;
  const bool move = r.action == Action::MoveNote || r.action == Action::MoveFolder;
  const bool conditional = move || r.action == Action::RenameFolder;
  const bool tagFile = r.action == Action::AddTag || r.action == Action::RemoveTag;
  const bool folderName = r.action == Action::CreateFolder || r.action == Action::RenameFolder;
  const bool named = create || folderName || tagFile || r.action == Action::CreateTag ||
                     r.action == Action::DeleteTag;
  static const QRegularExpression id(R"(\A[A-Za-z0-9_-]{1,128}\z)");
  const auto identifier = [](const QString &value, bool required) {
    return required ? id.match(value).hasMatch() : value.isEmpty();
  };
  if (!identifier(r.notebookId, !registration) || !identifier(r.nodeId, conditional || tagFile) ||
      !identifier(r.destinationNotebookId, move) ||
      (!r.parentId.isEmpty() &&
       (!(move || r.action == Action::CreateFolder) || !id.match(r.parentId).hasMatch())))
    return false;
  if (registration) {
    if ((r.type != "raw" && r.type != "bundled") || !QDir::isAbsolutePath(r.root) ||
        r.root.startsWith(':') || r.root.contains(QChar::Null) || !r.root.isValidUtf16() ||
        QDir::cleanPath(r.root) != r.root || QDir(r.root).isRoot())
      return false;
  } else if (!r.root.isEmpty() || !r.type.isEmpty()) {
    return false;
  }
  if (conditional != !r.expectedVersion.isEmpty() || r.expectedVersion.size() > 254 ||
      named != !r.name.isEmpty() || r.name.size() > 255 || !r.name.isValidUtf16() ||
      r.name.trimmed() != r.name)
    return false;
  for (const auto ch : r.name) {
    if (ch.unicode() < 32 || ch.unicode() == 127)
      return false;
  }
  if (folderName) {
    static const QRegularExpression reserved(
        R"rx([/\\:*?"<>|]|^\.|\.$|^vx_notebook$|\.v(?:ne|swp)$|^(?:con|prn|aux|nul|clock\$|conin\$|conout\$|com[1-9¹²³]|lpt[1-9¹²³]) *(?:\.|$))rx",
        QRegularExpression::CaseInsensitiveOption);
    if (reserved.match(r.name).hasMatch())
      return false;
  }
  return true;
}
} // namespace

QByteArray encodeManagement(const ManagementRequest &r) {
  QJsonObject data{{"action", QLatin1String(c_actions[static_cast<int>(r.action)])}};
  const auto put = [&](const char *key, const QString &value) {
    if (!value.isEmpty())
      data.insert(QLatin1String(key), value);
  };
  put("book", r.notebookId);
  put("node", r.nodeId);
  put("parent", r.parentId);
  put("destination", r.destinationNotebookId);
  put("name", r.name);
  put("root", r.root);
  put("type", r.type);
  put("version", r.expectedVersion);
  return QJsonDocument(data).toJson(QJsonDocument::Compact);
}

bool decodeManagement(const QByteArray &p_bytes, ManagementRequest &r) {
  if (p_bytes.size() > 64 * 1024 || !p_bytes.isValidUtf8())
    return false;
  const auto data = QJsonDocument::fromJson(p_bytes).object();
  const auto action = data.value("action").toString();
  for (size_t i = 0; i < std::size(c_actions); ++i) {
    if (action != QLatin1String(c_actions[i]))
      continue;
    r.action = static_cast<Action>(i);
    r.notebookId = data.value("book").toString();
    r.nodeId = data.value("node").toString();
    r.parentId = data.value("parent").toString();
    r.destinationNotebookId = data.value("destination").toString();
    r.name = data.value("name").toString();
    r.root = data.value("root").toString();
    r.type = data.value("type").toString();
    r.expectedVersion = data.value("version").toString();
    // Private frames have a single canonical encoding: no duplicate keys,
    // unrecognized fields or ambiguous coercions at this authority boundary.
    return validRequest(r) && encodeManagement(r) == p_bytes;
  }
  return false;
}

QByteArray frame(const QByteArray &p_payload) {
  QByteArray bytes(4, Qt::Uninitialized);
  qToBigEndian<quint32>(static_cast<quint32>(p_payload.size()), bytes.data());
  return bytes + p_payload;
}

QByteArray requestFrame(const QString &p_instance, const QByteArray &p_method,
                        const QByteArray &p_target, const QByteArray &p_version,
                        const QByteArray &p_body) {
  return frame("VN1\n" + p_instance.toLatin1() + '\n' + p_method + '\n' + p_target + '\n' +
               p_version + '\n' + p_body);
}

FrameReader::State FrameReader::read(QLocalSocket &p_socket) {
  const auto available = p_socket.bytesAvailable();
  if (available > c_maxPayload + 4 - m_bytes.size()) {
    return State::Invalid;
  }
  m_bytes += p_socket.read(available);
  if (!m_size) {
    if (m_bytes.size() < 4) {
      return State::Incomplete;
    }
    m_size = qFromBigEndian<quint32>(m_bytes.constData());
    if (!m_size || m_size > c_maxPayload) {
      return State::Invalid;
    }
    m_bytes.remove(0, 4);
  }
  if (m_bytes.size() > m_size) {
    return State::Invalid;
  }
  return m_bytes.size() == m_size ? State::Ready : State::Incomplete;
}
} // namespace vnotex::owneripc
