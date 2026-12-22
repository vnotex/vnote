#ifndef OPENNOTEBOOKCONTROLLER_H
#define OPENNOTEBOOKCONTROLLER_H

#include <QMetaType>
#include <QObject>
#include <QString>

#include <memory>

#include <core/services/syncsettings.h>

namespace vnotex {

class ServiceLocator;

// Input data structure for opening an existing notebook.
struct OpenNotebookInput {
  QString rootFolderPath;
  // When true, expand leading "~" and environment variables in rootFolderPath.
  // Concrete paths from OS folder pickers should set this to false.
  bool expandRootFolderPath = true;
  // Explicit local-folder read-only option; remote downloads remain writable.
  bool readOnly = false;
};

// Result structure for notebook open operation.
struct OpenNotebookResult {
  bool success = false;
  QString notebookId;
  QString notebookName;
  QString errorMessage;
};

// Validation result structure for open notebook.
struct OpenNotebookValidationResult {
  bool valid = true;
  QString message;
};

// The controller downloads into an owned sibling staging directory, then renames
// to a destination that MUST NOT already exist. Empty credentials request an
// anonymous, writable download with partial sync settings (S2).
struct CloneAndOpenInput {
  SyncSettings syncSettings;
  QString finalDestDir;
  // When true, expand leading "~" and environment variables in finalDestDir.
  // Concrete paths from OS folder pickers should set this to false.
  bool expandFinalDestDir = true;
  bool autoSyncEnabled = true;
};

// T22: Result of a clone-then-open operation.
//
// errorMessage is populated only when success == false. notebookName is the
// human-readable name from the cloned vx_notebook/config.json (empty if the
// clone failed before that point).
struct CloneAndOpenResult {
  bool success = false;
  QString notebookId;
  QString notebookName;
  QString errorMessage;
  // Remote downloads are writable, including anonymous partial-sync downloads.
  bool isReadOnly = false;
  // True for a silent S2 open without saved credentials or runtime registration.
  bool partialSyncMissingCredentials = false;
};

// T22: Pre-flight validation result for CloneAndOpenInput. Mirrors the shape
// of OpenNotebookValidationResult so dialog code can share UX patterns.
struct CloneAndOpenValidationResult {
  bool valid = true;
  QString message;
};

// Controller for opening existing notebooks (local folder or remote URL).
//
// Remote downloads use shared settings validation and never write remotely.
// Authenticated downloads enable sync only after final rename and open.
class OpenNotebookController : public QObject {
  Q_OBJECT

public:
  explicit OpenNotebookController(ServiceLocator &p_services, QObject *p_parent = nullptr);
  ~OpenNotebookController() override;

  // Validate root folder path for opening.
  // Checks: path exists, is a valid VNote notebook, not already open.
  OpenNotebookValidationResult validateRootFolder(const QString &p_path,
                                                  bool p_expandEnvVars = true) const;

  // Open an existing notebook with the given input.
  // Returns result with success status and notebook ID or error message.
  // When p_input.readOnly is true the notebook opens read-only (T23).
  OpenNotebookResult openNotebook(const OpenNotebookInput &p_input);

  // Shared URL/backend validation; destination must not exist, including an
  // empty directory. Parent must be an existing writable directory.
  CloneAndOpenValidationResult validateCloneInput(const CloneAndOpenInput &p_input) const;

  // T22: Clone a remote notebook into p_input.finalDestDir and open it.
  // The download runs on a worker. The controller publishes the result and
  // delivers cloneFinished on the GUI thread.
  //
  // Download to unregistered staging, rename, then open the final root and
  // register authenticated sync or persist anonymous S2 settings. Failure
  // removes only owned, unregistered trees. A failed close preserves the root.
  //
  // Cancellation and destruction both roll back an unpublished download.
  // Destruction joins the worker even after the GUI event loop has stopped.
  void cloneAndOpen(const CloneAndOpenInput &p_input);

  // GUI-thread only. Requests cancellation until publication begins.
  void cancelClone();

signals:
  // T22: Coarse-grained progress hook for the dialog's status label. phase is
  // a short human-readable string ("Cloning...", "Registering sync...", etc.)
  // not intended for parsing. current/total are advisory; libgit2's clone is
  // largely opaque so callers typically use this for "alive" feedback.
  void cloneProgressUpdated(int current, int total, const QString &phase);

  // Fires once per call unless the controller or application is shutting down.
  // On failure result.errorMessage is non-empty.
  void cloneFinished(const CloneAndOpenResult &p_result);

private:
  struct Clone;
  void finishDownload(const QString &p_finalDir, const SyncSettings &p_settings,
                      bool p_autoSyncEnabled);
  void finishClone(const CloneAndOpenResult &p_result);
  void resetClone();

  ServiceLocator &m_services;
  std::shared_ptr<Clone> m_clone;
};

} // namespace vnotex

// Allow queued connections to cloneFinished.
Q_DECLARE_METATYPE(vnotex::CloneAndOpenResult)

#endif // OPENNOTEBOOKCONTROLLER_H
