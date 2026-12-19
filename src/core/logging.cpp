#include "logging.h"

#include <QCoreApplication>
#include <QDebug>
#include <QLoggingCategory>

#include <atomic>

Q_LOGGING_CATEGORY(lcSync, "vnote.sync")
Q_LOGGING_CATEGORY(lcBuffer, "vnote.buffer")
Q_LOGGING_CATEGORY(lcWorkspace, "vnote.workspace")
Q_LOGGING_CATEGORY(lcWebJs, "vnote.web.js")
Q_LOGGING_CATEGORY(lcVim, "vnote.vim")
Q_LOGGING_CATEGORY(lcVxBridge, "vnote.vxbridge")
Q_LOGGING_CATEGORY(lcUi, "vnote.ui")
Q_LOGGING_CATEGORY(lcConfig, "vnote.config")
Q_LOGGING_CATEGORY(lcPerfPreview, "vnote.perf.preview")
Q_LOGGING_CATEGORY(lcPerfNoteOpen, "vnote.perf.noteopen", QtWarningMsg)

namespace vnotex {

StartupTrace::StartupTrace() { m_timer.start(); }

void StartupTrace::checkpoint(const char *p_stage) {
  const auto now = m_timer.nsecsElapsed();
  qInfo().nospace() << "[startup] stage=" << p_stage << " step_ms=" << (now - m_lastNs) / 1e6
                    << " total_ms=" << now / 1e6;
  m_lastNs = now;
}

void StartupTrace::firstEditorReady() {
  if (m_starting && !m_editorReady) {
    m_editorReady = true;
    qInfo().nospace() << "[startup] stage=first_editor_ready total_ms="
                      << m_timer.nsecsElapsed() / 1e6;
  }
}

void StartupTrace::firstMarkdownReady() {
  if (!m_markdownReady) {
    m_markdownReady = true;
    qInfo().nospace() << "[startup] stage=first_markdown_document_ready total_ms="
                      << m_timer.nsecsElapsed() / 1e6;
  }
}

void StartupTrace::finish() {
  m_starting = false;
  checkpoint("post_init_finished");
}

namespace {
thread_local NoteOpenTrace *s_noteOpenTrace = nullptr;
std::atomic<quint64> s_noteOpenSpanId{0};
} // namespace

NoteOpenTrace::NoteOpenTrace(const char *p_scope, bool p_onlyIfNested) : m_scope(p_scope) {
  if (!lcPerfNoteOpen().isInfoEnabled() || (p_onlyIfNested && !s_noteOpenTrace)) {
    return;
  }
  m_parent = s_noteOpenTrace;
  if (m_parent) {
    m_context = m_parent->m_context;
  } else {
    m_context.m_timer.start();
  }
  m_context.m_spanId = s_noteOpenSpanId.fetch_add(1, std::memory_order_relaxed) + 1;
  if (!m_parent) {
    m_context.m_traceId = m_context.m_spanId;
  }
  m_startedNs = m_lastNs = m_context.m_timer.nsecsElapsed();
  s_noteOpenTrace = this;
  checkpoint("begin");
}

NoteOpenTrace::~NoteOpenTrace() {
  if (m_context.m_spanId) {
    checkpoint("end");
    s_noteOpenTrace = m_parent;
  }
}

void NoteOpenTrace::checkpoint(const char *p_stage) {
  if (!m_context.m_spanId || !lcPerfNoteOpen().isInfoEnabled()) {
    return;
  }
  const auto now = m_context.m_timer.nsecsElapsed();
  qCInfo(lcPerfNoteOpen).nospace()
      << "[noteopen] trace=" << m_context.m_traceId << " span=" << m_context.m_spanId
      << " parent=" << (m_parent ? m_parent->m_context.m_spanId : 0) << " scope=" << m_scope
      << " stage=" << p_stage << " elapsed_ms=" << (now - m_startedNs) / 1000000.0
      << " step_ms=" << (now - m_lastNs) / 1000000.0 << " total_ms=" << now / 1000000.0;
  m_lastNs = now;
}

NoteOpenTrace::Context NoteOpenTrace::currentContext() {
  return lcPerfNoteOpen().isInfoEnabled() && s_noteOpenTrace ? s_noteOpenTrace->m_context
                                                             : Context{};
}

void NoteOpenTrace::Context::mark(const char *p_stage) const {
  if (m_spanId && lcPerfNoteOpen().isInfoEnabled()) {
    qCInfo(lcPerfNoteOpen).nospace()
        << "[noteopen] trace=" << m_traceId << " span=" << m_spanId
        << " event=async stage=" << p_stage << " total_ms=" << m_timer.nsecsElapsed() / 1000000.0;
  }
}

void installDefaultLoggingRules() {
  QString rules = QStringLiteral("*.debug=false\n"
                                 "vnote.perf.noteopen.info=false\n"
                                 "vnote.web.js.debug=false\n"
                                 "vnote.vim.debug=false\n"
                                 "qt.qpa.*.debug=false\n"
                                 // vtextedit emits bare qDebug() calls that are caught by
                                 // the global *.debug=false above. These extra rules are
                                 // belt-and-suspenders in case vtextedit later adopts
                                 // categories like qt.text.* or vnote.text.*:
                                 "qt.text.*.debug=false\n"
                                 "vtextedit.*.debug=false");

  QByteArray extra = qgetenv("VNOTE_LOG_RULES");
  if (!extra.isEmpty()) {
    rules += '\n';
    rules += QString::fromLocal8Bit(extra);
  }

  QLoggingCategory::setFilterRules(rules);
}

} // namespace vnotex
