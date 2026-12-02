# VNote Logging System

VNote provides a structured logging system using Qt's `QLoggingCategory` framework. This document explains how to use and configure logging.

## Logging Categories

VNote defines the following logging categories:

| Category | Name | Purpose |
|----------|------|---------|
| `lcSync` | `vnote.sync` | Sync backend and notebook synchronization operations |
| `lcBuffer` | `vnote.buffer` | Buffer management, file open/close/save operations |
| `lcWorkspace` | `vnote.workspace` | Workspace and view split operations |
| `lcWebJs` | `vnote.web.js` | JavaScript console messages from web viewers |
| `lcVim` | `vnote.vim` | Vim mode and input handling |
| `lcVxBridge` | `vnote.vxbridge` | VxCore library integration and communication |
| `lcUi` | `vnote.ui` | User interface events and state changes |
| `lcConfig` | `vnote.config` | Configuration loading and management |
| `lcPerfNoteOpen` | `vnote.perf.noteopen` | Opt-in note activation, buffer, tab and Markdown setup timings |
| `lcApiAudit` (API-local) | `vnote.api.audit` | Privacy-safe HTTP access and asynchronous mutation audit records |

## HTTP API Access Auditing

Normal launches emit compact JSON at INFO for API requests/rejections and asynchronous mutation
results. Look for `"event":"api.access"`, `api.operation`, `api.operation_interrupted` and
`api.connection_rejected` after the normal log prefix. Join request and operation records by the
server-generated `requestId`, also returned as `X-Request-Id`. Records include UTC timestamps,
route templates, authenticated token IDs (never bearer secrets), status and monotonic duration.
Unknown outcomes are explicit, not rollback claims. Field semantics and privacy exclusions:
[HTTP API access auditing](http-api.md#access-auditing).

This uses the existing log sink: `--quiet` and INFO filters suppress it; debug builds and
`--log-stderr` use stderr. File mode writes local-data `vnote.log` (portable
`config/local/vnote.log`), falling back to stderr if it cannot open the file. At startup a file
of at least 5 MiB is truncated, not archived; within a session it can grow beyond that size.
There is no tamper protection, per-record fsync or crash-durable audit guarantee. Preserve logs
externally for longer retention; enabling audit logging does not change application behavior
when logging is unavailable.

## Git Sync Diagnostics

Normal launches record sync lifecycle and Git phase diagnostics at INFO; no `--verbose`
or debug logging rules are required. Do not use `--quiet` when collecting a report.

For a sync failure, use **Sync Now** on the affected notebook, wait for the result (or
note that it remains running), and share the complete `vnote.log` with the VNote version
and approximate attempt time. Do not paste a PAT or credentials into the report.

Read the sequence as follows:

- `SyncService::triggerSyncNow` / `enqueueAutoSync`: accepted, coalesced, full or rejected
  queue submission. Accepted does not mean the worker has started.
- `SyncOps::triggerSync start`: worker entry, followed by IO-gate wait/acquisition,
  `stage_commit`, `network`, and the final numeric result and `elapsed_ms`.
- `GitSync ... phase=... event=start|finish`: phases are `config`, `stage`, `commit`,
  `fetch`, `rebase`, `push`, `initialize`, `clone`, `bootstrap-fetch`,
  `bootstrap-checkout`, `remote-probe` and `continue-rebase`. Nonzero `code` is a failure;
  an unmatched start identifies the last phase entered, not necessarily the cause of a stall.
- `phase=push-retry`: existing attempt limit and backoff delay. Fetch failures do not
  enter a new retry policy; only the existing push-retry loop is instrumented.
- `SyncService::onSyncFinished`: result delivered to the GUI, including ordinary success
  and non-authentication failures previously hidden at DEBUG.

Join GUI lifecycle entries by `notebookId`. Join a `SyncOps` worker entry to its Git
phases by the matching `worker` hash; `context` is an opaque in-process object identifier.
These identifiers may be reused and must not be compared across application sessions.
GUI callbacks run on a different thread and do not carry the Git worker identifier.

Credential diagnostics report only provider/PAT presence, URL-username presence or
`username_source=url|default`, allowed credential types and callback results. The first
three credential callbacks are logged, followed by one suppression marker; the network
phase summary contains the total `callback_attempts`. Callback `code=0` means credentials
were constructed, not accepted by the server. Zero callbacks can occur with anonymous or
preemptive authentication and does not prove a PAT was absent.

The added diagnostics never record credential values, remote URLs, HTTP headers/bodies,
usernames, branch/file names or note content. No raw HTTP tracing is enabled. Existing
log messages may still contain local paths and underlying error text; review before
sharing. A generic libgit2 "redirects or authentication replays" error remains ambiguous:
callback counts help distinguish the paths, but are not an HTTP status trace.

## Note Conversion Diagnostics

Encrypt/Decrypt Note records `NoteConversion` preparation results, apply start/success
and cancellation at INFO, and failures at WARNING. Normal launches include these
entries; `--verbose` is not required. Do not use `--quiet` when collecting a report.
Share the full `vnote.log`, VNote version and approximate attempt time, and say whether
the note was open and had unsaved edits. Never share a password or encryption key.

Correlate entries by `notebookId`, `fileId`, and `bufferId` when present. `encrypt true`
means encryption, `false` means decryption. Read the failure's `phase`, numeric `code`
and `recoveryRequired` fields:

- `checkpoint` includes a separate rejection `reason`: node config/identity/type,
  encryption/editor state, node path, notebook read-only state, view/buffer
  participants, comments, buffer reservation/read-only state, revision, save queue
  or protected operations. Revision refusals also record expected/current revisions.
- `maintenance` or `io-gate` means conversion could not acquire its exclusion boundary.
- `key-setup`, `protect` or `unprotect` means the backend failed, not the GUI checkpoint.
  For example, `protect` with code 18 (`VXCORE_ERR_FILE_CHANGED_OUTSIDE`) means the
  backend detected an external change; it is distinct from checkpoint code 10
  (`VXCORE_ERR_INVALID_STATE`). The phase/code does not identify every backend cause.
- `release-buffer`, `reopen-buffer`, `restore-workspace` or `restore-views` identifies
  a failure after storage conversion. Follow the recovery guidance in the dialog;
  do not assume the original plaintext file is still the authoritative note.

These new entries contain opaque identifiers, direction, counts, revisions and status
only, never paths, filenames, note text, passwords, keys or source hashes. Existing log
messages may contain paths and underlying error text; review the log before sharing.

## Note Opening Performance Diagnostics

To investigate a delay between double-clicking a note and seeing its window, close VNote,
then launch the instrumented build from PowerShell with only this diagnostic category enabled:

```powershell
$env:VNOTE_LOG_RULES = 'vnote.perf.noteopen.info=true'
& .\vnote.exe --log-stderr 2> note-open.log
```

Use the executable's directory or adjust its relative path. These opt-in INFO messages work
in Release builds without `--verbose`; that flag alone does not enable this category.
Do not pass `--quiet`, which suppresses these messages. Reproduce one slow open, then open a
second note and reactivate an already-open note for comparison. Record whether VNote reused
the current tab, the note type, and Read/Edit mode. Share the `[noteopen]` lines; review other
log entries before sharing the whole log, since existing messages may contain paths.
These new entries contain no filenames, paths, note text, URLs, credentials or content hashes.
Remove the environment override afterward:

```powershell
Remove-Item Env:VNOTE_LOG_RULES
```

All timings use a monotonic clock and milliseconds, including fractional milliseconds:

- `trace` groups a synchronous activation and its captured asynchronous milestones.
  `span` identifies one timed scope; `parent` identifies its enclosing scope. IDs are local
  to one process. Reentrant opens get distinct spans within the active trace.
- `elapsed_ms` is time since that scope began, `step_ms` is time since its preceding
  checkpoint, and `total_ms` is time since the root trace began. Durations are inclusive:
  **do not sum parent and child timings**. Logging itself adds overhead when enabled.
- `stage=begin` / `stage=end` bracket scope lifetime, including early exits. An `end`
  does not assert success or that pixels have appeared. The last checkpoint before a long
  gap identifies the next region to investigate, not necessarily its underlying cause.
- `explorer.*` starts at double-click event handling (both explorer layouts), activation,
  or controller entry; it does not measure OS input delivery or the double-click interval.
  It separates node lookup, automatic import, file preflight and synchronous activation.
- `buffer.*` separates before-open hooks, core buffer opening, protected-note preparation /
  migration / IO-gate waits, buffer facts and after-open hooks. The latter includes view creation.
- `view.*` distinguishes activating an existing tab, creating a new window, and replacing
  a tab's buffer. Factory construction, tab insertion, registration, focus, open settings,
  and Home retirement are separate checkpoints. Replacement also reports comment flushing,
  save/close preparation, resource release, rebinding, content synchronization and mode setup.
- `markdown.*` separates controller/UI/editor/WebEngine construction, template preparation,
  buffer-state loading, `setText`, and `processEvents`. Event pumping, modal interaction,
  and save/comment waits include any unrelated work dispatched during those intervals.
- `view.factory` records the selected viewer type and separates creator lookup, creation,
  and type assignment. `view.base_construct` covers shared window UI, initial revision,
  and signal wiring before the concrete viewer's constructor body.
- `todo.*` separates the hidden source editor, planner UI, details-note editor, controller
  binding, raw loading, decoding, newline normalization, source installation, parsing,
  list/task model rebuilds, and synchronous UI refresh triggered by their signals.
- `embedded_markdown.*` breaks down theme/style preparation and toolbar construction for
  TODO's two embedded editors. `markdown.editor_init` separates shortcuts, signal wiring,
  table helper, and configuration application. Scopes ending in `construct_body` begin
  **after** upstream base/member initialization: the preceding gap in the outer creation
  span also includes argument evaluation and allocation, not just the base constructor.
- `markdown.prepare_buffer_state` separates borrowed content retrieval, decoding, path
  resolution, base-path extraction, read-only/modified state and revision retrieval.
  Nested `buffer.*` spans distinguish service admission, the `vxcore_buffer_get_content_raw`
  call, owning-byte copying (only `get_raw`), encoding lookup and conversion. The vxcore
  interval includes any lazy loading; enable the backend timings below to separate its phases.
  Detailed read/refresh spans only join an active opening trace; unrelated editing and
  background reads do not start their own detailed traces.
- `event=async` retains the originating trace/span even after synchronous scope exit.
  `markdown.shell_ready` is the first accepted reader-shell readiness notification for that
  binding; `markdown.document_ready` is the first accepted rendered-document completion.
  These honor the existing source/page/buffer-generation guards. They are not frame-presented
  timestamps, and neither is expected for an Edit-only open that creates no reader. A failed,
  cancelled or superseded render may never produce a document-ready entry.

The category is disabled by default. Disabled spans do not start clocks, allocate IDs,
fetch extra metadata or schedule work. No saved configuration or migration is involved.

For library-level editor initialization, enable both categories:

```powershell
$env:VNOTE_LOG_RULES = "vnote.perf.noteopen.info=true`nvte.perf.editorinit.info=true"
& .\vnote.exe --log-stderr 2> note-open.log
```

`[editorinit]` separates shared text-widget construction, font metrics and stylesheet
application, Markdown layout/highlighter/preview setup, syntax repository construction,
theme lookup/file hashing, and theme style groups. The reusable library also traces custom search
paths, but VNote does not register any. These records use independent library `span` IDs plus
`thread`; they do not join the `[noteopen]` IDs.
Worker records can interleave. `elapsed_ms` and `step_ms` have the same inclusive semantics;
do not sum overlapping scopes. Both categories add logging overhead while enabled.
The library trace retains no editor/document data and adds no reads or cache sharing.

In VNote, `syntax.load_catalog` identifies first population of the embedded syntax catalog;
its discovery cost is paid once per process. Subsequent `syntax.create_repository` spans clone
immutable metadata into independent repositories without directory scans or XML metadata parsing.
VNote does not install or discover user-added syntax definitions or catalog themes from custom
or standard data folders. Existing profile `syntax-highlighting` files are left untouched and
ignored. Theme switches, explicit theme refresh and `--watch-themes` callbacks do not reload
the syntax catalog or discover folders. Application theme customization, refresh/watch behavior
and fresh explicit theme-file colors remain unchanged, including same-path replacements.
The reusable vtextedit library still supports custom search paths and explicit catalog refresh
for other embedders; those APIs are not VNote's catalog policy.

### Backend Raw-Content Timings

To investigate a long `vxcore_read_begin` → `vxcore_read_done` interval, close VNote and launch:

```powershell
$env:VNOTE_LOG_RULES = 'vnote.perf.noteopen.info=true'
$env:VXCORE_PERF_BUFFER_READ = '1'
& .\vnote.exe --log-stderr 2> note-open.log
```

`[bufferread]` records separate lookup and cached access from lazy loading. Ordinary file loads
report `path_ms`, `exists_ms`, `open_ms` (including the initial seek-to-end), `size_ms`,
`resize_ms`, `seek_ms`, `read_ms` and `close_ms`. Subsequent phases cover classification,
`mtime_ms`, bundled-note `hash_ms`, state publication and `logger_ms`.

`logger_ms` wraps the existing successful-load debug statement. Even when DEBUG is disabled,
the level check acquires vxcore's logger mutex. With DEBUG enabled, formatting, callbacks and
output are included too; this is not a mutex-only measurement in that mode.

Each completed raw-content call emits one buffered summary, including failures. `read` is a
process-local call ID; `thread` distinguishes worker tags. These IDs are independent of
`[noteopen]` IDs; a synchronous call's record appears inside its caller's vxcore interval.
`result` is the numeric core error code; `cached` records whether bytes were already loaded;
`protected` records encryption classification. Unknown flags are `-1`. `bytes` appears only
on successful unprotected reads. No buffer IDs, paths, note contents or content hashes are logged.

Timings use a monotonic clock and locale-independent fractional milliseconds. Only entered
phases appear; cached reads have no file-load phases. `load_ms`, `provider_ms` and
`protected_load_ms` include their children: **do not sum parent and child timings**.
On errors, cleanup is included in the active phase. A call that has not returned has no summary yet.

The opt-in is sampled once on first use and applies to all raw-content calls, not only note opens.
These records go directly to stderr, bypassing normal logger levels, sinks and callbacks so
reporting does not reacquire the mutex being measured. `total_ms` excludes summary formatting
and output; caller timings include that overhead, and stderr itself can block. No saved
configuration or migration is involved. Remove the overrides afterward and restart:

```powershell
Remove-Item Env:VXCORE_PERF_BUFFER_READ
Remove-Item Env:VNOTE_LOG_RULES
```

## Rule Precedence (CANONICAL)

Qt logging rules apply in order; the LAST matching rule wins. `installDefaultLoggingRules()` sets:
```
*.debug=false
vnote.perf.noteopen.info=false
vnote.web.js.debug=false
vnote.vim.debug=false
qt.qpa.*.debug=false
```

Then APPENDS `VNOTE_LOG_RULES` env if set. Therefore:
- Setting `vnote.web.js.debug=true` via env → web.js Debug ON (later rule wins over the explicit `=false`)
- Setting `*.debug=true` via env → web.js Debug ON AND vim Debug ON (wildcard rule, set after the explicit `=false` lines, wins)
- To get "everything debug except the loud ones": `*.debug=true;vnote.web.js.debug=false;vnote.vim.debug=false`

## Configuration

Logging is automatically configured by `installDefaultLoggingRules()` which is called during application startup before QApplication is created.

### Default Rules

By default, VNote silences Debug messages from:
- All categories (`*.debug=false`)
- Web JavaScript console (`vnote.web.js.debug=false`) — can be re-enabled for debugging
- Vim input handling (`vnote.vim.debug=false`) — can be re-enabled for input debugging
- Qt platform abstraction (`qt.qpa.*.debug=false`)

Warning and higher severity messages always display regardless of the rules.

### Environment Variables

Override logging with the `VNOTE_LOG_RULES` environment variable. Rules are appended to the default set, so later rules override earlier ones.

## Recipes

### 1. Enable all sync debug messages

```bash
# Linux/macOS
export QT_LOGGING_RULES="vnote.sync.debug=true"
vnote

# Windows (PowerShell)
$env:QT_LOGGING_RULES = "vnote.sync.debug=true"
& "path/to/vnote.exe"

# Windows (Command Prompt)
set QT_LOGGING_RULES=vnote.sync.debug=true
vnote.exe
```

### 2. Enable buffer and workspace debug

```bash
export QT_LOGGING_RULES="vnote.buffer.debug=true;vnote.workspace.debug=true"
vnote
```

### 3. Enable JavaScript console (verbose)

```bash
export QT_LOGGING_RULES="vnote.web.js.debug=true"
vnote
```

Expect chatty output from Markdown viewer JavaScript.

### 4. Enable vxcore debug logging

```bash
export VXCORE_LOG_LEVEL=debug
vnote
```

This enables logging from the vxcore C library used for notebook backend operations.

### 5. Everything debug EXCEPT the loud ones

```bash
export VNOTE_LOG_RULES="*.debug=true;vnote.web.js.debug=false;vnote.vim.debug=false"
vnote
```

This enables debug output for all categories except web.js and vim, keeping the logs manageable.

## Using Logging in Code

Use Qt's logging macros with VNote categories:

```cpp
#include <core/logging.h>

// In source files:
using namespace vnotex;

void MyClass::doSomething() {
  qDebug(lcSync) << "Sync started for notebook" << notebookId;
  qInfo(lcBuffer) << "Opened buffer:" << bufferPath;
  qWarning(lcConfig) << "Config key missing:" << key;
  qCritical(lcUi) << "Critical UI error:" << error;
}
```

Each category is a `QLoggingCategory` constant that can be passed to Qt's logging macros.

## Viewing Logs

By default, VNote writes logs to:
- **Linux/macOS**: `~/.local/share/VNote/vnote.log`
- **Windows**: `%LOCALAPPDATA%/VNote/vnote.log`

View logs with a text editor or command line:

```bash
# Follow logs in real-time (Linux/macOS)
tail -f ~/.local/share/VNote/vnote.log

# On Windows
Get-Content "$env:LOCALAPPDATA/VNote/vnote.log" -Wait
```

## Trade-offs and Caveats

### Chromium Logging Suppression

At startup (in `src/main.cpp`), VNote **merges** its default flags into `QTWEBENGINE_CHROMIUM_FLAGS` instead of overwriting the variable. On every platform it adds `--disable-logging`; on Linux it also adds `--no-sandbox`. Any flags you set yourself are preserved, and a default is skipped when you already supplied it (or its counterpart). `--disable-logging` suppresses verbose Chromium debug output, particularly:
- `[####:####:date/time:WARNING:viz_main_impl.cc(...)] VizNullHypothesis is disabled` (spurious warning from Chromium's graphics pipeline)
- Other internal Chromium chatter

**Trade-off**: `--disable-logging` also hides some genuine Chromium ERROR and WARNING lines that may be useful when debugging WebEngine rendering issues or JavaScript errors in the Markdown viewer.

**Restore Chromium logs**: run VNote with `--enable-logging` in the variable; VNote detects it and skips its own `--disable-logging`:

```bash
# Linux/macOS
export QTWEBENGINE_CHROMIUM_FLAGS=--enable-logging
vnote

# Windows (PowerShell)
$env:QTWEBENGINE_CHROMIUM_FLAGS = "--enable-logging"
& "path/to/vnote.exe"

# Windows (Command Prompt)
set QTWEBENGINE_CHROMIUM_FLAGS=--enable-logging
vnote.exe
```

**Pass Chromium workaround flags**: because VNote no longer clobbers this variable, you can add your own flags to work around platform-specific QtWebEngine crashes (for example the `Failed to parse extension manifest` abort seen on some Linux stacks) and VNote keeps them alongside its defaults:

```bash
# Linux example: try single-process / software rendering
export QTWEBENGINE_CHROMIUM_FLAGS="--single-process --disable-gpu"
vnote
```

### VTextEdit Debug Suppression

VTextEdit (the editor library) emits bare `qDebug()` calls (e.g., `"XXX : not implemented yet"`). These are suppressed by the default logging rule `*.debug=false`. To see them during development:

```bash
# Linux/macOS
export QT_LOGGING_RULES="*.debug=true"
vnote

# Windows (PowerShell)
$env:QT_LOGGING_RULES = "*.debug=true"
& "path/to/vnote.exe"

# Windows (Command Prompt)
set QT_LOGGING_RULES=*.debug=true
vnote.exe
```

This will enable debug output for all categories, including VTextEdit. To selectively re-enable only VTextEdit debug while keeping VNote's web.js and vim categories suppressed:

```bash
export QT_LOGGING_RULES="*.debug=true;vnote.web.js.debug=false;vnote.vim.debug=false"
vnote
```

## Related

- [Architecture Documentation](../AGENTS.md) - Overall VNote architecture
- [Qt Logging Documentation](https://doc.qt.io/qt-6/qloggingcategory.html) - Qt logging framework reference
