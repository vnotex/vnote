#include "../commandline.h"
#include "../notebookclient.h"
#include "../output.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QUrl>
#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

namespace {
using Action = CommandLine::Action;
constexpr int c_maxNodes = 10000;
constexpr int c_maxContentBytes = 16 * 1024 * 1024;

CliResult notFound() {
  return {{}, 5, "not_found", "The requested notebook or node was not found."};
}

CliResult ambiguous() {
  return {{}, 6, "ambiguous_name", "Multiple entries match this name. Select a stable ID."};
}

CliResult changed() {
  return {{}, 6, "precondition_failed", "The requested snapshot has changed."};
}

bool validVersion(const QJsonValue &p_value) {
  const auto text = p_value.toString();
  return !text.isEmpty() && text.size() <= 254;
}

bool validNode(const QJsonObject &p_node, const QString &p_book) {
  const auto caps = p_node.value("capabilities").toObject();
  const auto id = p_node.value("id");
  const auto version = p_node.value("metadataVersion");
  return p_node.size() == (version.isUndefined() ? 8 : 9) &&
         p_node.value(QLatin1String(vxcore::kJsonKeyNotebookId)) == p_book &&
         p_node.value("name").isString() && p_node.value("path").isString() &&
         p_node.value("type").isString() && p_node.value("contentReadable").isBool() &&
         p_node.value(QLatin1String(vxcore::kJsonKeyReadOnly)).isBool() &&
         (version.isUndefined() || validVersion(version)) && caps.size() == 5 &&
         caps.value("readContent").isBool() && caps.value("writeContent").isBool() &&
         caps.value("rename").isBool() && caps.value("trash").isBool() &&
         (id.isNull() || isCliId(id.toString())) &&
         caps.value("stableId") == QJsonValue(!id.isNull());
}

QString cursorParam(const QString &p_cursor) {
  return p_cursor.isEmpty() ? QString()
                            : "&cursor=" + QString::fromLatin1(QUrl::toPercentEncoding(p_cursor));
}

bool validCursor(const QJsonValue &p_next, const QString &p_current) {
  if (p_next.isNull()) {
    return true;
  }
  const auto next = p_next.toString();
  return !next.isEmpty() && next.size() <= 2048 && next != p_current;
}

// Resolution must inspect every page, including display-only entries. Keep only the
// matching record while resolving, not entire ancestor listings.
CliResult children(NotebookClient &p_client, const CommandLine &p_options, const QString &p_book,
                   const QString &p_parent, const QString &p_match = {}) {
  const bool resolving = !p_match.isEmpty();
  const bool onePage = !resolving && p_options.limit;
  const int limit = onePage ? p_options.limit : 200;
  QString path = "/notebooks/" + p_book + "/nodes?limit=" + QString::number(limit);
  if (!p_parent.isEmpty()) {
    path += "&parentId=" + p_parent;
  }
  QString cursor = onePage ? p_options.cursor : QString();
  QJsonObject match;
  QJsonArray items;
  int count = 0;
  for (;;) {
    const auto page = p_client.request(path + cursorParam(cursor));
    if (page.exitCode) {
      return page;
    }
    const auto nodes = page.data.value("items");
    const auto next = page.data.value("nextCursor");
    if (page.data.size() != 2 || !nodes.isArray() || nodes.toArray().size() > limit ||
        !validCursor(next, cursor) || (!next.isNull() && nodes.toArray().isEmpty())) {
      return invalidResponse();
    }
    for (const auto &entry : nodes.toArray()) {
      const auto node = entry.toObject();
      if (++count > c_maxNodes || !validNode(node, p_book)) {
        return invalidResponse();
      }
      if (resolving) {
        if (node.value("name") == p_match) {
          if (!match.isEmpty()) {
            return ambiguous();
          }
          match = node;
        }
      } else if (p_options.action == Action::ListFolder || node.value("type") != "folder") {
        items.append(entry);
      }
    }
    if (onePage || next.isNull()) {
      if (resolving) {
        return match.isEmpty() ? notFound() : CliResult{match};
      }
      return {QJsonObject{{"items", items}, {"nextCursor", next}}};
    }
    cursor = next.toString();
  }
}

CliResult readNote(NotebookClient &p_client, const CommandLine &p_options, const QString &p_book,
                   const QString &p_id, const QString &p_path) {
  const int limit = p_options.limit ? p_options.limit : 65536;
  const auto path = p_path + "/content?view=" + (p_options.live ? "live" : "saved") +
                    "&limit=" + QString::number(limit);
  QString cursor = p_options.cursor;
  qint64 offset = p_options.offset;
  QJsonObject snapshot;
  QString text;
  for (;;) {
    auto page = p_client.request(path + "&offset=" + QString::number(offset) + cursorParam(cursor));
    if (page.exitCode) {
      return page;
    }
    auto &data = page.data;
    const auto view = data.value("view").toString();
    const bool saved = view == "saved";
    const auto chunk = data.value("text");
    const auto bytes = data.value("returnedBytes").toInteger(-1);
    const auto total = data.value("totalBytes").toInteger(-1);
    const auto next = data.value("nextCursor");
    static const QStringList endings{"LF", "CRLF", "CR", "mixed"};
    if (data.size() != (saved ? 13 : 12) || data.value("id") != p_id ||
        data.value(QLatin1String(vxcore::kJsonKeyNotebookId)) != p_book ||
        (!saved && (!p_options.live || view != "live")) || !data.value("encoding").isString() ||
        !endings.contains(data.value("lineEnding").toString()) || !data.value("dirty").isBool() ||
        !validVersion(data.value("contentVersion")) ||
        (saved && !validVersion(data.value("noteStateVersion"))) ||
        data.value("offset").toInteger(-1) != offset || !chunk.isString() || bytes < 0 ||
        bytes > limit || bytes != chunk.toString().toUtf8().size() || total > c_maxContentBytes ||
        offset + bytes > total || !validCursor(next, cursor) ||
        next.isNull() != (offset + bytes == total) || (!next.isNull() && !bytes)) {
      return invalidResponse();
    }
    if (p_options.limit || (offset == 0 && next.isNull())) {
      return page;
    }
    // Only page position and text may change within a complete read. Never stream
    // a prefix to stdout before all pages have passed the snapshot checks.
    data.remove("text");
    data.remove("offset");
    data.remove("returnedBytes");
    data.remove("nextCursor");
    if (offset == 0) {
      snapshot = std::move(data);
    } else if (snapshot != data) {
      return changed();
    }
    text += chunk.toString();
    offset += bytes;
    if (next.isNull()) {
      snapshot.insert("text", text);
      snapshot.insert("offset", 0);
      snapshot.insert("returnedBytes", offset);
      snapshot.insert("nextCursor", QJsonValue::Null);
      return {snapshot};
    }
    cursor = next.toString();
  }
}

CliResult search(NotebookClient &p_client, const CommandLine &p_options, const QString &p_book,
                 const QJsonArray &p_notebooks) {
  const int limit = p_options.limit ? p_options.limit : 50;
  QJsonObject body{
      {"query", p_options.query}, {"searchContent", !p_options.names}, {"limit", limit}};
  QSet<QString> allowed;
  if (p_book.isEmpty()) {
    for (const auto &book : p_notebooks) {
      allowed.insert(book.toObject().value("id").toString());
    }
  } else {
    allowed.insert(p_book);
    body.insert("notebookIds", QJsonArray{p_book});
  }
  auto result = p_client.request("/search", QJsonDocument(body).toJson(QJsonDocument::Compact));
  if (result.exitCode) {
    return result;
  }
  const auto items = result.data.value("items");
  // Desktop v1 also labels the complete result with its saved view.
  const auto view = result.data.value("view");
  if (result.data.size() != (view.isUndefined() ? 2 : 3) ||
      (!view.isUndefined() && view != "saved") || !result.data.value("truncated").isBool() ||
      !items.isArray() || items.toArray().size() > limit) {
    return invalidResponse();
  }
  for (const auto &item : items.toArray()) {
    const auto hit = item.toObject();
    if (hit.size() != 6 ||
        !allowed.contains(hit.value(QLatin1String(vxcore::kJsonKeyNotebookId)).toString()) ||
        !isCliId(hit.value("id").toString()) || hit.value("view") != "saved" ||
        !hit.value("name").isString() || !hit.value("path").isString() ||
        !hit.value("snippet").isString()) {
      return invalidResponse();
    }
  }
  return result;
}
} // namespace

CliResult vnotex::resolveTarget(NotebookClient &p_client, const CommandLine &p_options,
                                const QJsonArray &p_notebooks, QString &book, QString &id) {
  const bool create = p_options.action == Action::CreateNote;
  book = p_options.notebookId;
  if (!p_options.notebookName.isEmpty() || p_options.action == Action::NotebookInfo ||
      (create && p_options.hasInput())) {
    QJsonObject selected;
    for (const auto &entry : p_notebooks) {
      const auto item = entry.toObject();
      if (book.isEmpty() ? item.value("name") == p_options.notebookName
                         : item.value("id") == book) {
        if (!selected.isEmpty()) {
          return ambiguous();
        }
        selected = item;
      }
    }
    if (selected.isEmpty()) {
      return notFound();
    }
    if (p_options.action == Action::NotebookInfo) {
      return {selected};
    }
    book = selected.value("id").toString();
  }
  using Op = owneripc::ManagementAction;
  const bool folderTarget =
      create || p_options.action == Action::ListFolder || p_options.action == Action::ListNotes ||
      (p_options.management() &&
       (p_options.owner.action == Op::CreateFolder || p_options.owner.action == Op::RenameFolder ||
        p_options.owner.action == Op::MoveFolder));
  id = p_options.nodeId;
  for (qsizetype i = 0; i < p_options.path.size(); ++i) {
    const auto match = children(p_client, p_options, book, id, p_options.path.at(i));
    if (match.exitCode) {
      return match;
    }
    id = match.data.value("id").toString();
    if (id.isEmpty()) {
      return {{}, 8, "unstable_id", "The selected entry has no stable identity."};
    }
    const bool folder = folderTarget || i + 1 < p_options.path.size();
    if ((match.data.value("type") == "folder") != folder) {
      return notFound();
    }
  }
  return {};
}

CliResult vnotex::runReadCommand(NotebookClient &p_client, const CommandLine &p_options,
                                 const QJsonArray &p_notebooks) {
  QString book, id;
  auto resolution = resolveTarget(p_client, p_options, p_notebooks, book, id);
  if (resolution.exitCode || p_options.action == Action::NotebookInfo) {
    return resolution;
  }
  if (p_options.action == Action::Search) {
    return search(p_client, p_options, book, p_notebooks);
  }

  const bool listing =
      p_options.action == Action::ListFolder || p_options.action == Action::ListNotes;
  if (listing) {
    return children(p_client, p_options, book, id);
  }
  const auto path = "/notebooks/" + book + "/notes/" + id;
  if (p_options.action == Action::ReadNote) {
    return readNote(p_client, p_options, book, id, path);
  }
  auto result = p_client.request(path);
  if (!result.exitCode && (!validNode(result.data, book) || result.data.value("id") != id ||
                           result.data.value("type") == "folder" ||
                           !validVersion(result.data.value("metadataVersion")))) {
    return invalidResponse();
  }
  return result;
}
