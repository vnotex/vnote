# vnote-cli implementation plan

`vnote-cli` is VNote's console application for people, scripts and the future
[MCP adapter](vnote-mcp-plan.md). It belongs to the VNote repository, not to the existing
`vxcli` library utility. Personal commands use the running desktop over local IPC; restricted
clients use the opt-in HTTP API. With VNote closed, [automatic handoff](#m6-offline-writes-and-automatic-handoff)
uses exclusive local access for saved reads and changes. [M7](#m7-notebook-management)
adds explicit owner commands for notebook registration, organization and recycling.
See [M4](#m4-personal-access-through-owner-ipc) for personal access to the running desktop.

## M1: HTTP discovery

Build the `vnote-cli` target with the normal VNote build configuration, or use the
[packaged executable](#running-the-packaged-cli). It uses `QCoreApplication` and does not
start Widgets or WebEngine. Help and version work without VNote or a credential.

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
With no connection options or HTTP environment settings, commands use `--auth owner --backend auto`.
The M1–M3 examples explicitly select `--auth client --backend http` for automation. Use
`--backend local` to require that VNote is closed. No command falls back to another backend.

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

Notebook commands share validation and result formats. `backend` is `http`, `ipc` or `local`.
An error before automatic selection completes can report `auto`. The operation registry belongs
to the online backend instance that accepted the write; local operations have no polling ID.
Keep credentials, notebook payloads, paths and queries out of diagnostics and audits.

## M2: Read-only notebook access

Use the M1 listener and token setup with `notes:read`. `doctor` verifies API compatibility,
authentication and notebook listing. Its `visibleNotebookCount` counts currently open notebooks
visible to the token, not all grants. Zero visible notebooks is a successful check.

```text
vnote-cli --auth client --backend http doctor
vnote-cli --auth client --backend http notebook info -n Development
vnote-cli --auth client --backend http folder list -n Development "Programming/Qt"
vnote-cli --auth client --backend http note list --notebook-id <notebook-id> --id <folder-id>
vnote-cli --auth client --backend http note info -n Development "Programming/Qt/Signals.md"
vnote-cli --auth client --backend http note read -n Development "Programming/Qt/Signals.md"
vnote-cli --auth client --backend http --json note read --notebook-id <notebook-id> --id <note-id> --live
vnote-cli --auth client --backend http search -n Development --names "Qt" --limit 10
```

Select one notebook by exact, case-sensitive name (`-n`/`--notebook`) or `--notebook-id`.
Prefer stable IDs in scripts. Use a slash-separated notebook-relative path or `--id` for the
target. `folder list` shows direct children; `note list` excludes folders. Omit the target to
list the root. Resolve paths only through authorized listings, never as OS paths. Absolute paths,
traversal and ambiguous names fail. An entry without a stable ID can be listed but not addressed.

`note read` returns saved text by default. Plain stdout is only UTF-8 note text, without an added
newline. `--live` requires `notes:read-live` as well. If no editor is writing the note, VNote
returns the saved snapshot. The actual view and dirty state appear on stderr for plain `--live`
and in the content object for JSON. Reads never save an editor.

Listings and reads normally follow all pages under one deadline, returning nothing partial if a
snapshot changes. Limits are 10,000 direct children, 16 MiB of UTF-8 content and 128 MiB of total
HTTP response bodies per command, in addition to the 1 MiB per-response limit. For one page use
`--json --limit N` (1–200 listing entries or 1–131072 UTF-8 bytes). Continue with the same options
and `--cursor <nextCursor>` until `nextCursor` is null. A read continuation also needs `--offset`
equal to the preceding `offset + returnedBytes`. Choose at least four bytes to fit any character.
`note list` filters each listing page after pagination; an empty page may have a continuation.
On exit 6 for a changed snapshot, discard earlier pages and start over.

`search` accepts one case-insensitive literal query (1–1024 UTF-16 units) and searches saved
content, or names with `--names`. Omit the notebook selector to search across the token's grant.
`--limit` selects 1–50 hits (default 50). Narrow the query if `truncated` is true. Protected
notes remain unavailable, even if unlocked in an editor.

## M3: HTTP writes

Use a token with `notes:write`. To resolve names and paths, edit a saved snapshot, or create
with input, also grant `notes:read`. A write-only token can create an empty note by notebook
and optional parent ID, or append, replace and rename by stable IDs with a known validator.

```text
vnote-cli --auth client --backend http --json note create -n Work "Meetings/Today.md" --input draft.md
vnote-cli --auth client --backend http note append -n Work "Meetings/Today.md" --if-match <contentVersion> --stdin
vnote-cli --auth client --backend http note edit -n Work "Meetings/Today.md" --if-match <contentVersion> --input edit.json
vnote-cli --auth client --backend http note replace --notebook-id <book> --id <note> --if-match <contentVersion> --stdin
vnote-cli --auth client --backend http note rename -n Work "Meetings/Today.md" --name Final.md --if-match <metadataVersion>
vnote-cli --auth client --backend http --json operation get <operation-id>
```

For create, include the extension. The default format is `text` for `.txt`, otherwise `markdown`;
use `--format text` or `--format markdown` for other configured extensions. A filename alone
creates at the root unless `--parent-id` selects an existing folder. Rename takes a filename,
not a destination path. It preserves the note ID.

Use exactly one of `--stdin` or `--input <file>` for append, replace and edit; omit both to create
an empty note. Input must be UTF-8 without NUL characters and at most 1 MiB. The JSON-encoded
write must also fit the server request limit. Whitespace and trailing newlines are significant.
Empty replacement input clears the note. `--input` is a local CLI option, never an RPC parameter.

For `note edit`, the input is a JSON object with exactly these two string fields:

```json
{"oldText":"- [ ] Review minutes","newText":"- [x] Review minutes"}
```

Matching is case-sensitive and literal, including line endings. Empty, missing or multiple matches
(even overlapping ones) fail. `newText` may be empty. Pass `--if-match` the exact version string
from `note read --json` (saved view) or `note info --json` (rename), without HTTP quotes.

### Outcomes and recovery

- Revalidate notebook, parent and note IDs before mutation. A previously resolved name or path
  is not proof that the same resource is still there.
- Use the observed saved `contentVersion` for editing and `metadataVersion` for rename, not a
  page ETag. Reject stale versions, collisions and dirty editors. Append exact text. For a
  targeted edit, require exactly one nonempty literal match in a complete bounded snapshot.
- Creation with content is two operations: create, then verify the new note is still empty and
  initialize it conditionally. Report the created identity if initialization fails.
- HTTP 202 is acceptance only. Poll within the deadline using the original backend and identity.
  Preserve operation IDs, `committed`, `saved` and `recoveryRequired` where available, including
  on failure. Distinguish pending from unknown and never replay an uncertain mutation.

In JSON mode a successful operation is in `data`; a failed or unfinished one is in
`error.operation` when available. `id` is the operation ID, **not** the note ID (`resource.id`).
The resource may supply new versions or `refreshRequired`. For two-stage creation, `creation`
records the first operation, including the new note ID, even if the second stage fails.

Exit 6 means an uncommitted conflict: resolve unsaved edits or read again and reconsider the
change. Exit 10 means partial, pending or uncertain. `operation get` checks once with the same
backend and identity. If `state` is `pending` or `running`, check again later. `unknown` means the response was
lost or the operation is no longer available; unknown commitment and save flags are null. Check
the actual resource before taking further action. Never blindly repeat a write. A failed save
can leave changes in memory, and a failed after-save hook can leave a saved note on disk.
The command deadline starts after input has been read; all requests and polls share that deadline.

## M4: Personal access through owner IPC

Start VNote normally and wait for session restoration. Use the CLI from the same installation
and OS account. For a portable profile, keep the executable beside VNote and its `config/`
directory. On Windows, use the same login session and elevation level. No HTTP listener or
client token is required.

```text
vnote-cli doctor
vnote-cli notebook list
vnote-cli --json note read -n Work "Meetings/Today.md"
vnote-cli --auth owner --backend ipc search --names "Today"
vnote-cli note append -n Work "Meetings/Today.md" --if-match <contentVersion> --stdin
vnote-cli operation get <operation-id>
```

The owner can browse open notebooks, search, read saved and live text, and perform the conditional
writes in M3. Read-only notebooks, unsaved editor conflicts, protected-note exclusions and version
checks still apply. Owner management and reversible trash are described in M7. No permanent
note deletion, arbitrary file access, token administration, shell or GUI commands are exposed.

For online-only automation use `--auth client --backend http`. Either `--auth client`,
`--backend http` or the presence of `VNOTE_API_TOKEN` or `VNOTE_API_URL` selects restricted access,
even if the variable is empty. Combining these with `--auth owner` or `--backend ipc` is an error. Unset both variables for a
personal shell. A denied or unavailable request never changes backend. **An OS account is the
owner boundary:** another process with the same user privileges can also request personal access.
Run untrusted automation under an isolated identity if it must be limited to token grants.

Both peers verify OS credentials before exchanging notebook data. Local IPC accepts one bounded
request per connection, up to 16 concurrent connections. Partial requests and stalled replies
expire after five seconds; backend reads have a 20-second deadline. A restart invalidates the
discovered desktop instance. Disconnecting cancels reads but does not undo an admitted mutation.
The listener shuts down before notebook services. The separate show/open-file IPC is unchanged;
the testing flag `--no-single-instance` starts neither IPC listener.

## M5: Headless ownership and offline reads

Exit VNote and use the CLI from the same installation. The local backend discovers registered
raw and bundled notebooks in that profile; it does not accept arbitrary notebook directories.

```text
vnote-cli --backend local doctor
vnote-cli --backend local notebook list
vnote-cli --backend local folder list -n Work "Meetings"
vnote-cli --backend local note read -n Work "Meetings/Today.md"
vnote-cli --backend local --json search "release notes"
vnote-cli --auth client --backend local --json note list --notebook-id <notebook-id>
```

Unset `VNOTE_API_URL` for local commands. With neither a token nor `--auth client`, the CLI runs
as the OS owner. If `VNOTE_API_TOKEN` is set, the CLI requires **both** `notes:read` and
`notes:offline`, even when `--auth` is omitted. Select both permissions when issuing a new token
in **Settings → HTTP API**. Existing grants are unchanged. Invalid, expired, revoked or
unpublished credentials never select owner mode. See [grant recovery](http-api.md#offline-client-grants).

Use the M2 selectors and pagination controls. Offline access does not support `--live`,
operation lookups or synchronization. It does not restore tabs, save the desktop session or run
desktop notebook repairs. Normal discovery can update the profile's local metadata index. A raw
notebook needs its existing compatible identity database. Open unavailable notebooks in the
desktop to resolve missing data, pending recovery or version mismatches. Registrations with
IDs outside the CLI's supported character set (ASCII letters, digits, `_` and `-`, 1–128
characters) are omitted, not rewritten.

Desktop and local commands exclude concurrent access to the same profile and overlapping
notebook trees. A busy or unavailable lock returns exit 7. Wait for shutdown to finish or use
IPC with a running desktop. The CLI holds ownership for one command through worker and context
teardown. A starting desktop takes priority over new local commands and waits up to five
minutes plus five seconds for the current command to finish. Only cooperating versions
participate; close older releases before using offline mode.

## M6: Offline writes and automatic handoff

Use the same note commands whether VNote is open or closed. With the default `--backend auto`,
the CLI chooses one backend for the entire command **after** reading stdin or `--input`.
It checks ownership of the profile, not whether a network connection succeeds.

| Identity | Running desktop | Desktop stopped |
| --- | --- | --- |
| Personal owner | Owner IPC | Exclusive local access |
| Restricted client | Authenticated HTTP | Exclusive local access with offline grant |

`--auth owner|client` selects authority; `--backend auto|http|ipc|local` selects transport.
Set only `VNOTE_API_TOKEN` for automatic client access. A running desktop advertises its
active loopback listener, including a custom port. Setting `VNOTE_API_URL` pins HTTP even with
`auto`; unset it to permit offline access. If HTTP is disabled while VNote is running, client
commands fail. They never use owner IPC. If another CLI has the profile, retry after it exits.
An unavailable listener, denial, restart, timeout or lost response never switches backends.

```text
vnote-cli --json note read -n Work "Meetings/Today.md"
vnote-cli note append -n Work "Meetings/Today.md" --if-match <contentVersion> --stdin
vnote-cli --backend local note create -n Work "Meetings/Plan.md" --input draft.md
vnote-cli --auth client --json note info --notebook-id <book> --id <note>
vnote-cli --auth client note rename --notebook-id <book> --id <note> --name Final.md --if-match <metadataVersion>
```

Offline `create`, `append`, `edit`, `replace` and `rename` use the [M3 preconditions](#m3-http-writes).
For automation, issue a token granting `notes:read`, `notes:offline`, `notes:write` and
**`notes:offline-write`** for the selected notebooks. Earlier tokens do not gain offline writes.
Exit VNote normally to publish [offline grants](http-api.md#offline-client-grants).

Local writes return a terminal result without an operation ID. Check `committed`, `saved`,
`resource.recoveryRequired` and, for initialized notes, `creation`. A deadline cancels pending
work, not a change already installed. Cleanup can outlast the deadline. After an interrupted or
partial write, read the actual note before deciding what to do; never automatically repeat it.
Resolve unsaved recovery files and notebook repairs in VNote. Resolve conflicting raw comment
sidecars before renaming. Protected notes and read-only notebooks cannot be changed.

After an interrupted create or rename, open the notebook in VNote before retrying. The desktop
checks the files, IDs and any raw comment sidecar before finishing recovery. A conflicting file
is never replaced to force recovery. `recoveryRequired: true` can accompany `committed: false`
if only a recovery record remains. Open VNote to reconcile it even when the note did not change.

Use a notebook's own registration, not a raw ancestor, to access nested notebooks. Keep
writable roots separate. An unresolved alias can block offline discovery; repair the registration
in VNote. Do not register the same files through multiple mounts or network share names.
Ownership coordinates VNote processes, not unrelated filesystem tools. Avoid editing a note
in another program during a write: the final content check and replacement are separate steps.

**Saved is not synchronized.** The CLI does not access sync credentials or run a network sync.
Before a change to a synced notebook, it records pending work for that notebook and destination.
If recording fails, the write is refused. On desktop restart, Git or WebDAV synchronization can
run even if the last sync was recent. With automatic sync off, use **Sync Now**. Failures and
conflicts leave work pending. A crash before the change can cause an extra synchronization check,
never a replay of the command.

## M7: Notebook management

Use personal owner access (no `VNOTE_API_TOKEN` or `VNOTE_API_URL`) with the default automatic
backend, or explicitly select `--backend ipc` or `--backend local`. Registration, folder changes,
moves and tags are **owner-only**. A client token, even one with all scopes, cannot use them.

### Register or close a notebook

```text
vnote-cli notebook create ./Work --name Work
vnote-cli notebook create ./Scratch --name Scratch --type raw
vnote-cli notebook open ./ExistingBundle
vnote-cli notebook open ./ExistingDirectory --type raw
vnote-cli notebook close -n Work --confirm
```

Only `notebook create` and `notebook open` take a filesystem directory. Relative directories
start at the caller's working directory. Create uses a new or empty directory. Open defaults
to an existing bundled notebook; `--type raw` registers an existing directory under its name.
Use separate roots outside the installation and profile. Registration does not grant trust or
extend client token permissions. Local registration preserves unrelated desktop session state.

Close removes the registration, **not the notebook files**. Close open notes first. Resolve
pending sync or recovery work in VNote. Use the desktop to close a synced notebook so its
stored credentials can be retired. Removing a raw registration discards its local index;
registering the directory again gives it new identities.

### Organize notes and folders

```text
vnote-cli folder create -n Work Inbox
vnote-cli folder create -n Work Inbox/Drafts
vnote-cli --json folder list -n Work Inbox
vnote-cli folder rename -n Work Inbox/Drafts --name Ready --if-match <metadataVersion>
vnote-cli folder move -n Work Inbox/Ready --to . --if-match <metadataVersion>
vnote-cli note move -n Work Draft.md --to Ready --if-match <metadataVersion>
vnote-cli note move -n Work Ready/Draft.md --to-notebook-id <other-book> --to-id <folder-id> --if-match <metadataVersion>
```

Create one folder under an existing parent (or use `--parent-id` with a single name).
`--id` replaces the source path; `--notebook-id` replaces `-n`. Get the current `metadataVersion`
from the source's entry in its parent's `folder list --json` or from `note info --json`. Read it
again after a rename or move. For moves specify an existing destination folder with `--to` or
`--to-id`; `--to .` selects the root. Close notes in a subtree before moving it.

Cross-notebook moves require two writable bundled notebooks. A folder move is refused if
it would leave assets behind. A name collision can result in a suffixed destination; look up
the returned `resource.id` in `resource.notebookId`. A transfer
can commit the destination without removing the source. On exit 10, inspect `sourceRetained`
and `recoveryRequired` in `error.operation.resource`. Reconcile or resume in VNote; do not
repeat the move. Until recovery, automated edits to either notebook are blocked. Offline
clients can also be blocked if their grants exclude a notebook with unresolved transfers.
Offline changes to synced notebooks remain pending for desktop sync.

### Recycle an ordinary note

```text
vnote-cli --json note read -n Work Ready/Draft.md
vnote-cli note trash -n Work Ready/Draft.md --if-match <noteStateVersion>
```

Use the saved read's **`noteStateVersion`**, not `contentVersion` or `metadataVersion`.
Resolve any recovery draft first. Trash only moves a supported note to a bundled notebook's
recycle bin. Raw notebooks have no reversible trash and never fall back to deletion.
Restricted clients can use `note trash`
only through the running desktop's HTTP API with `notes:trash` for that notebook. Resolving
names and reading the saved version also require `notes:read`. No token permits offline trash.

### Manage bundled notebook tags

```text
vnote-cli tag list -n Work
vnote-cli tag create -n Work --tag Review
vnote-cli tag add -n Work Ready/Draft.md --tag Review
vnote-cli tag remove -n Work Ready/Draft.md --tag Review
vnote-cli tag delete -n Work --tag Review --confirm
```

`tag list` returns names and parents. Add and remove change a note's manual assignment, not
its text. Delete removes the definition, its descendants and their assignments; it does not
delete notes. Raw notebooks do not support manual tag management.

## M8: RPC and distribution

### Running the packaged CLI

- **Windows ZIP or MSI:** run `.\vnote-cli.exe` from the directory containing `vnote.exe`,
  or use its full path. Keep it with the installed libraries and portable `config` directory.
- **Linux system install:** run `vnote-cli` from the installation's `bin` directory.
- **Linux AppImage:** the normal launcher opens the GUI. Extract the image into a fresh
  directory and run the console executable with its packaged libraries:

  ```sh
  ./VNote-*.AppImage --appimage-extract
  LD_LIBRARY_PATH="$PWD/squashfs-root/usr/lib" "$PWD/squashfs-root/usr/bin/vnote-cli" --help
  ```

- **macOS:** run `/Applications/VNote.app/Contents/MacOS/vnote-cli --help` (adjust the
  application location if needed). No separate installation or GUI launch is required.

### One request per process

Run `vnote-cli rpc` with `VNOTE_API_TOKEN` supplied by the launcher. Write one UTF-8 JSON
object to stdin, **close stdin**, and read one UTF-8 JSON response from stdout. This is the
CLI protocol, not an MCP server or a persistent JSON-RPC session. No notebook lock is held
while waiting for input. The launcher should bound the lifetime of the process, including
its input and output pipes.

```json
{"version":1,"id":"read-42","method":"note.read","params":{"notebookId":"work-id","noteId":"note-id","limit":4096}}
```

RPC always uses restricted client access and JSON output. The launcher may pass `--auth client`,
`--json`, `--timeout` and `--backend auto|http|local`. The default is [automatic handoff](#m6-offline-writes-and-automatic-handoff).
`VNOTE_API_URL` pins HTTP. The same [token grants](http-api.md#offline-client-grants) apply
as for human commands. Never pass a token, URL, profile, arguments, input file or owner options
in a request. There is no RPC method for management, trash or running another command.

All four request fields are required. `version` is the integer `1`. `id` is an opaque request
identifier: 1–128 ASCII letters, digits, `_` or `-`, or an integer from 0 to 9007199254740991.
`method` is case-sensitive. `params` is a flat object. Unknown and duplicate fields, arrays,
nulls, invalid Unicode, NUL characters and non-integer number spellings are rejected. Strings
are literal data, including leading dashes, whitespace and line breaks in note text.

| Method | Required parameters | Optional parameters |
| --- | --- | --- |
| `info`, `doctor`, `notebook.list` | None; send `{}` | — |
| `notebook.info` | `notebookId` | — |
| `folder.list`, `note.list` | `notebookId` | `parentId`, `limit` (1–200, default 200), `cursor` |
| `note.info` | `notebookId`, `noteId` | — |
| `note.read` | `notebookId`, `noteId` | `view` (`saved` or `live`), `limit` (1–131072 bytes, default 65536), `cursor` with `offset` |
| `note.search` | `query` | `notebookId`, `names` (boolean, default false), `limit` (1–50, default 50) |
| `note.create` | `notebookId`, `name` | `parentId`, `format` (`markdown` or `text`), `text` |
| `note.append`, `note.replace` | `notebookId`, `noteId`, `contentVersion`, `text` | — |
| `note.edit` | `notebookId`, `noteId`, `contentVersion`, `oldText`, `newText` | — |
| `note.rename` | `notebookId`, `noteId`, `metadataVersion`, `name` | — |
| `operation.get` | `operationId` | — |

Use strings except for `names` and the integer fields `limit` and `offset`. Use stable resource
IDs, never paths. Omit `parentId` for the root. Listings and reads always return one page;
continue with `nextCursor` and the [UTF-8 offset rules](#m2-read-only-notebook-access).
Saved content is the default. A literal edit requires exactly one match for nonempty `oldText`.
Use a filename with an extension for `name`. Including `text` on create requires read access
as well as write access; omit it to create an empty note with a write-only grant.

The request (including any whitespace) and response (including the final LF) are each limited
to 1 MiB. An oversized message returns `too_large` (exit 8), not a truncated document. The
[usual JSON envelope and exit codes](#command-and-output-contract) apply, with `id` added at
the top level. An invalid or undecodable request may have `id: null`. For example:

```json
{"version":1,"id":"read-42","backend":"http","ok":false,"error":{"code":"not_found","message":"The requested resource was not found."}}
```

The request ID is **not** an idempotency key. The server's operation ID is `data.id` or
`error.operation.id` for a write; `resource.id` is the note. Pass the operation ID unchanged
to `operation.get` with a new request ID. Local writes have no polling ID. On exit 10, inspect
`committed`, `saved`, `resource` and any `creation` record. Follow the [recovery rules](#outcomes-and-recovery);
never retry a mutation just because the process or its output pipe was interrupted.
