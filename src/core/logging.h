#ifndef LOGGING_H
#define LOGGING_H

#include <QElapsedTimer>
#include <QLoggingCategory>

Q_DECLARE_LOGGING_CATEGORY(lcSync)
Q_DECLARE_LOGGING_CATEGORY(lcBuffer)
Q_DECLARE_LOGGING_CATEGORY(lcWorkspace)
Q_DECLARE_LOGGING_CATEGORY(lcWebJs)
Q_DECLARE_LOGGING_CATEGORY(lcVim)
Q_DECLARE_LOGGING_CATEGORY(lcVxBridge)
Q_DECLARE_LOGGING_CATEGORY(lcUi)
Q_DECLARE_LOGGING_CATEGORY(lcConfig)
// Diagnostics for the in-place (edit mode) preview pipeline. Shared by
// MarkdownViewWindow2, MarkdownViewerAdapter and PreviewHelper, which is why it
// lives here rather than being repeated file-locally.
Q_DECLARE_LOGGING_CATEGORY(lcPerfPreview)
Q_DECLARE_LOGGING_CATEGORY(lcPerfNoteOpen)

namespace vnotex {

void installDefaultLoggingRules();

// One launch, GUI thread only. Capture times before the early log buffer is flushed.
class StartupTrace {
public:
  StartupTrace();
  void checkpoint(const char *p_stage);
  void firstEditorReady();
  void firstMarkdownReady();
  void finish();
  bool isStarting() const { return m_starting; }

private:
  QElapsedTimer m_timer;
  qint64 m_lastNs = 0;
  bool m_starting = true;
  bool m_editorReady = false;
  bool m_markdownReady = false;
};

// Stack-only, same-thread spans. Names/stages must be static string literals.
// Nested durations are inclusive; scope exit does not imply a successful open.
class NoteOpenTrace {
public:
  // Value-only snapshot for generation-guarded asynchronous milestones.
  struct Context {
    quint64 m_traceId = 0;
    quint64 m_spanId = 0;
    QElapsedTimer m_timer;

    void mark(const char *p_stage) const;
  };

  // Detailed hot-path spans may join an open without tracing unrelated reads/edits.
  explicit NoteOpenTrace(const char *p_scope, bool p_onlyIfNested = false);
  ~NoteOpenTrace();
  Q_DISABLE_COPY_MOVE(NoteOpenTrace)

  void checkpoint(const char *p_stage);
  static Context currentContext();

private:
  const char *m_scope;
  Context m_context;
  NoteOpenTrace *m_parent = nullptr;
  qint64 m_startedNs = 0;
  qint64 m_lastNs = 0;
};

} // namespace vnotex

#endif // LOGGING_H
