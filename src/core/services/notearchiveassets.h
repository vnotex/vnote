#ifndef NOTEARCHIVEASSETS_H
#define NOTEARCHIVEASSETS_H

#include <QSet>
#include <functional>

#include "buffer2.h"

namespace vnotex {
class NotebookCoreService;

// Evidence retained until the last view releases its undo history.
struct ArchivedAsset {
  QString sourcePath;
  QString copyPath;
  QString archivePath;
  QByteArray assetHash;
  QByteArray archiveHash;
  bool indexed = false;

  bool unchanged() const;
};

// Native sibling creation: the destination directory is known only after the file has an ID.
struct NoteArchiveAssets {
  Buffer2 source;
  QString sourceFolder;
  QSet<QString> names;
  std::function<QByteArray(const QString &)> render;
  QVector<ArchivedAsset> copies;

  // Non-creating lookup for a notebook or standalone note.
  static QString folder(NotebookCoreService &p_notebooks, const NodeIdentifier &p_node);
  static bool safeFolder(const QString &p_base, const QString &p_folder);
  bool validSources(NotebookCoreService &p_notebooks) const;
  bool stage(NotebookCoreService &p_notebooks, const NodeIdentifier &p_target,
             const QString &p_path, QByteArray &p_body);
  void rollback(NotebookCoreService &p_notebooks, const NodeIdentifier &p_target);
  bool unchanged() const;

private:
  QString m_createdFolder;
  bool m_indexed = false;
};
} // namespace vnotex

#endif // NOTEARCHIVEASSETS_H
