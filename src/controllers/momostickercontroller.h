#ifndef VNOTEX_MOMOSTICKERCONTROLLER_H
#define VNOTEX_MOMOSTICKERCONTROLLER_H

#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

#include <core/nodeidentifier.h>

namespace vnotex {

class HookManager;
class ServiceLocator;

// Source-bound controller for the Momo dashboard sticker. BufferService owns
// every read/edit lifetime; this controller holds only the latest snapshot and
// coordinates file binding, auto-creation, and memo appending.
class MomoStickerController : public QObject {
  Q_OBJECT
public:
  explicit MomoStickerController(ServiceLocator &p_services, QObject *p_parent = nullptr);
  ~MomoStickerController() override;

  void initialize();
  void refresh();
  QString getFilePath() const { return m_filePath; }
  const QString &getError() const { return m_error; }
  bool isReady() const { return m_ready; }
  bool isBusy() const { return m_editing || m_refreshing; }
  bool canRecord() const { return m_ready && !m_readOnly; }
  int recordMemo(const QString &p_body);
  bool setFilePath(const QString &p_path);

  // Must be set before initialize(); production uses ConfigMgr2's default root.
  void setDefaultNotebookPathForTest(const QString &p_path);

signals:
  void stateChanged();
  void errorOccurred(const QString &p_message);
  void memoRecorded(int p_token, bool p_recorded);

private slots:
  void handleBufferChanged(const QString &p_bufferId);
  void handleContentReplacementStateChanged(const QString &p_bufferId, bool p_active,
                                            bool p_readOnly, bool p_busy);

private:
  void subscribe();
  void scheduleRefresh();
  void cancelEdit();
  void changeBinding(const QString &p_path);
  void unavailable(const QString &p_error);
  void reportError(const QString &p_error);
  bool resolveFile(const QString &p_path, NodeIdentifier *p_node, QString *p_canonical,
                   QString *p_error, bool p_allowMissing = false) const;
  bool ensureBundledFileIndexed(const NodeIdentifier &p_node, const QString &p_canonical,
                                QString *p_error) const;
  bool ensureBackingFile(const QString &p_path, NodeIdentifier *p_node, QString *p_canonical,
                         QString *p_error);
  QString resolveDefault(QString *p_error);
  void retarget(const QString &p_notebookId, const QString &p_oldPath,
                const QString &p_newNotebookId, const QString &p_newPath, bool p_folder);

  ServiceLocator &m_services;
  QPointer<HookManager> m_hooks;
  QVector<int> m_hookIds;
  NodeIdentifier m_node;
  QString m_filePath;
  QString m_notebookRoot;
  QString m_source;
  QString m_pendingMemoId;
  QString m_error;
  QString m_defaultNotebookPathForTest;
  QString m_currentNotebook;
  quint64 m_generation = 0;
  int m_editToken = 0;
  bool m_initialized = false;
  bool m_ready = false;
  bool m_readOnly = true;
  bool m_editing = false;
  bool m_refreshing = false;
  bool m_refreshScheduled = false;
  bool m_refreshAgain = false;
};

} // namespace vnotex

#endif // VNOTEX_MOMOSTICKERCONTROLLER_H
