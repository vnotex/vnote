# vnote-cli implementation plan

`vnote-cli` is VNote's console application for people, scripts and the future
[MCP adapter](vnote-mcp-plan.md). It belongs to the VNote repository, not to the existing
`vxcli` library utility. Deliver HTTP access first, then personal desktop access and finally
local operation with the desktop closed. Each milestone below has its own acceptance criteria.

## M1: HTTP discovery

Build the `vnote-cli` target with the normal VNote build configuration. This is a build-tree
executable until packaging in M8. It uses C++17, `QCoreApplication`, Qt Core and Qt Network,
not Widgets or WebEngine. Help and version work without VNote or a credential.

```text
vnote-cli --help
vnote-cli --version
vnote-cli --auth client --backend http info
vnote-cli --auth client --backend http notebook list
vnote-cli --auth client --backend http --json notebook list
```

Enable the [HTTP API](http-api.md) in VNote and issue a dedicated token for selected notebooks.
Have the launcher inject `VNOTE_API_TOKEN` into the CLI process environment. Do not put the
bearer in arguments, command history, logs, a URL or ordinary preferences. Stdin is reserved for
note content. `info` requires a valid token; listing additionally requires `notes:read`.

`VNOTE_API_URL` defaults to `http://127.0.0.1:18765/api/v1`. Use the configured listener port;
the other supported host is `[::1]`. M1 requires an explicit port and exact base path; no
hostnames, public hosts, proxies, redirects or cookies. Verify API v1 before listing. Apply a
single deadline across discovery and listing (`--timeout` in seconds, 1–300, default 30) and
bound each response to 1 MiB while receiving it. Validate results against the
[OpenAPI contract](http-api.openapi.yaml). Advertised server and notebook capabilities are not
token grants. Do not infer a notebook's type or effective write permission from them.

Verify the real executable with GUI-less process tests against an isolated API server. Check
help, version, parsing, human and JSON output, grants, expiry, invalid tokens, unavailable
listeners, malformed and oversized responses, redirects, timeouts and credential privacy.
Smoke-test against a disposable desktop profile with a pre-provisioned notebook and token.

## Command and output contract

```text
vnote-cli [global-options] <command> [subcommand] [arguments] [options]
```

Use `-h`/`--help` for help, `-v`/`--version` for version, `--json` for machine output,
`-q`/`--quiet` to suppress normal human output and `--verbose` for safe diagnostics on stderr.
M1 requires explicit `--auth client --backend http` for data commands. The remaining modes and
selectors below are roadmap items, not silent fallbacks.

One command produces one structured result. In JSON mode write one versioned object to stdout,
including on failure. Identify the selected backend for executed requests. For example:

```json
{"version":1,"ok":true,"backend":"http","data":{"items":[]}}
```

```json
{"version":1,"ok":false,"backend":"http","error":{"code":"invalid_token","message":"A valid client token is required."}}
```

| Exit | Meaning |
| ---: | --- |
| 0 | Success |
| 1 | General failure, including an invalid response |
| 2 | Invalid command, arguments or endpoint |
| 3 | Authentication failure |
| 4 | Permission denied |
| 5 | Resource not found |
| 6 | Conflict or stale version |
| 7 | Backend unavailable or busy |
| 8 | Unsupported operation, backend or API version |
| 9 | Deadline exceeded |
| 10 | Partial or uncertain mutation outcome |

Separate argument parsing, command workflows and rendering from transport. Introduce a shared
backend interface when adding the second implementation. Reuse the existing `ApiCommand` and
`ApiResult` operation vocabulary where applicable; `IApiBackend` is a server-side interface,
not an HTTP client. Share domain operations, not wire parsing, between the desktop and CLI.
Keep credentials, notebook payloads, paths and queries out of diagnostics and audits.

## M2: Read-only notebook access

Add `doctor`, `notebook info`, `folder list`, `note list`, `note info`, `note read` and `search`.

```text
vnote-cli folder list -n Development "Programming/Qt"
vnote-cli note read -n Development "Programming/Qt/Signals.md"
vnote-cli search -n Development --names "Qt"
vnote-cli --auth client --json note read --notebook-id <notebook-id> --id <note-id>
```

These examples show the eventual defaults. Until automatic routing is available, select an
implemented backend explicitly. Prefer stable IDs in scripts. Resolve `-n`/`--notebook` and
relative paths through authorized listings, never as OS paths. Reject ambiguous names,
traversal, absolute paths and missing stable identities. Revalidate IDs before mutations.

Read saved content by default. Plain `note read` emits only content for pipes. Live reads are
explicit, require both read scopes for clients, and report the actual view and dirty state.
Preserve UTF-8 byte offsets and opaque cursors; never join different snapshots. Verify nested
raw and bundled folders, duplicate names, Unicode boundaries, stale cursors, live fallback,
protected-note exclusion, grant isolation and search truncation.

## M3: HTTP writes

Add `note create`, `note append`, `note edit`, `note replace`, `note rename` and `operation get`.
Accept text via `--stdin` or an explicitly selected local `--input` file for personal use.
Never expose arbitrary input files through RPC. Require `notes:write` for client mutations.

- Use the observed saved `contentVersion` for editing and `metadataVersion` for rename, not a
  page ETag. Reject stale versions, collisions and dirty editors. Append exact text. For a
  targeted edit, require exactly one nonempty literal match in a complete bounded snapshot.
- Creation with content is two operations: create, then verify the new note is still empty and
  initialize it conditionally. Report the created identity if initialization fails.
- HTTP 202 is acceptance only. Poll within the deadline using the original backend and identity.
  Preserve operation IDs, `committed`, `saved` and `recoveryRequired` where available, including
  on failure. Distinguish pending from unknown and never replay an uncertain mutation.

Test concurrent edits, ambiguous matches, partial creation, failed saves, after-hook failures,
lost responses, polling expiry and previous-instance operations. This is the first complete
HTTP read/write release candidate.

## M4: Personal access through owner IPC

Add a dedicated owner-only `QLocalServer`/`QLocalSocket` protocol with OS peer verification,
bounded framing, concurrency and deadlines. Leave `SingleInstanceGuard` activation IPC alone.
Start after session restoration, independently of the HTTP listener; stop admission and detach
waiters before service shutdown. Dispatch through shared notebook services. Do not expose shell
execution or general application control. Verify access with HTTP disabled, peer rejection,
client-mode isolation, partial messages, disconnects, concurrent processes and startup/exit races.

## M5: Headless ownership and offline reads

Use a shared cross-process ownership protocol for the profile and overlapping notebook roots,
from admission through I/O drains and final context destruction. Give a waiting desktop priority
after the current bounded operation. An idle agent must not retain ownership.

Add a native headless vxcore policy. Load application configuration and discover registered
notebooks without restoring desktop buffers or workspaces. Suppress desktop session persistence
on notebook admission, shutdown and destruction, not just implicit restoration. Preserve raw IDs,
trust and read-only flags. Verify unchanged session files on success, failure and teardown.

Reuse `ApiAuth` and `ApiCredentialStore`. Client access requires explicit `notes:offline` in
addition to existing action scopes and notebook grants. Existing tokens gain nothing. Establish
durable invalidation before credential changes; a failed revocation save must not leave a stale
registry usable offline. Require durable recovery before restoring access. Test expiry, revocation,
failed persistence, upgrade and downgrade behavior. Recheck authorization at commitment.

## M6: Offline writes and automatic handoff

Reuse domain operations including `NoteOperationService`, buffer reservations, save queues and
`NotebookIoGate`. Preserve encoding, metadata, comments, hooks and recovery semantics. Before
allowing writes to synced notebooks, record pending changes durably and reconcile with Git and
WebDAV on desktop restart. Process-local dirty events are not durable. Do not start automatic
network synchronization in the CLI.

| Identity | Running desktop | Desktop stopped |
| --- | --- | --- |
| Personal owner | Owner IPC | Exclusive local access |
| Restricted client | Authenticated HTTP | Exclusive local access with offline grant |

`--auth owner|client` selects authority; `--backend auto|http|ipc|local` selects transport.
Default personal commands to owner unless a client credential is supplied. Reject contradictory
settings. A client never selects owner IPC. A remote endpoint, if supported later, stays HTTP-only.
Choose one eligible backend before execution. An unreachable listener, denial or timeout does not
prove the desktop stopped. Refuse ambiguous ownership; never broaden permissions or replay a write.
OS peer checks identify the account, not whether a human typed the command. Isolate untrusted
agents from owner privileges using an OS boundary when needed.

Verify desktop launch during reads and writes, competing CLI processes, desktop shutdown during
HTTP writes, crashes, disabled HTTP, stale grants, sync reconciliation and stable IDs across handoff.

## M7: Notebook management

Add owner IPC and local operations for `notebook create/open/close`, `folder create/rename/move`,
`note move/trash` and `tag list/create/add/remove/delete`. Notebook registration is an explicit
session-management workflow, separate from headless note access. Keep clients restricted to
supported operations with explicit grants. Require `notes:trash` and reversible trash support;
raw notebooks never fall back to permanent deletion. Use `NodeTransferService` for cross-notebook
operations. Test backend capability differences, failed transfers, denied actions and recycling.

## M8: RPC and distribution

Start with one versioned JSON request per `rpc` invocation. Require client authentication, typed
parameters, bounded input/output and request/operation correlation. Test that requests cannot
select owner access, inject flags or override the endpoint. Keep the MCP server separate.

Ship beside `vnote.exe` on Windows, in the standard binary directory and supported AppImage
layout on Linux, and inside the macOS app bundle with documented invocation. Test deployed
binaries without a display, Widgets or WebEngine initialization.
