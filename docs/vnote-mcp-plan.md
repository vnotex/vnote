# VNote MCP server plan

Status: proposed. Build `vnote-cli` first. Neither the CLI described here nor the MCP server
ships as part of this plan.

## Goal and boundaries

Let an external agent search, read and edit ordinary Markdown and text notes in selected raw
and bundled notebooks, whether or not the desktop is running. A shell user should be able to
perform the same operations without installing an MCP client or running a background service.

The existing [HTTP API](http-api.md) and [OpenAPI contract](http-api.openapi.yaml) cover the
online operations. The [vxcore CLI](../libs/vxcore/cli/main.cpp) manages notebooks, tags and
configuration. It does not provide this note workflow, and the [VNote build](../libs/CMakeLists.txt)
disables it. Do not use direct SQLite queries or filesystem edits as a substitute.

## Ownership

- **`vnote-cli`** ships with VNote and owns the human commands, machine protocol, backend
  selection and result semantics. Start with a C++ client for the existing HTTP API. Share
  application-level note operations and policy with the desktop before adding offline writes.
- **vxcore** owns notebook storage, metadata and identity. Add a headless startup and teardown
  mode that does not restore or overwrite desktop tabs, buffers or workspaces. An ordinary
  context can write session state even after a read-only command.
- **`vnote-mcp`** is a separately released adapter, proposed in Go using the
  [official MCP SDK](https://github.com/modelcontextprotocol/go-sdk). Each client launches it
  over stdio. It translates tools to CLI requests, not HTTP routes, SQL or local paths. It
  needs no listener, notebook index or model provider.

## CLI contract first

Start with `notebook list`, `node list`, `note search`, `note get` (metadata) and `note read`.
Add `note create`, `note append`, `note edit`, `note replace`, `note rename` and `operation get`
after the read contract is stable. Use stable notebook and node IDs, not display paths. Accept
note text on stdin, not command lines. Keep diagnostics on stderr and stdout machine-readable
in JSON mode. Human output and automation must use the same operation handlers.

For MCP, define a versioned JSON request/result contract over stdin/stdout. Include a request
ID, method and typed parameters; return the actual backend, structured data or a stable error
code, and any operation ID and known mutation outcome. Never log credentials, note names,
contents, queries or filesystem paths. Start with one request per invocation; consider a
persistent worker only if measured startup costs justify it. Never hold ownership for the
lifetime of an idle agent session.

### Backend selection

| Mode | Behavior |
| --- | --- |
| `http` | Use the configured VNote API only. Start here. Remote HTTPS endpoints stay HTTP-only. |
| `local` | Require explicit offline access and exclusive ownership of the selected local profile and notebook roots. |
| `auto` | Prefer HTTP. Consider local access only for a known local profile with offline access enabled and no desktop owner. |

A failed HTTP request is not evidence that VNote stopped. Decide the backend **before** sending
a mutation. Never switch backends on denial, a disabled listener in a running desktop, overload,
a timeout or a lost response. If ownership or the target profile is uncertain, return an error.

The desktop and CLI must acquire the same cross-process ownership lock before opening notebook
state and hold it through save/sync drains and context destruction. Account for multiple CLI
processes and overlapping notebook roots across profiles. The existing desktop single-instance
IPC guard alone is not that contract. Give a starting desktop priority after the current CLI
operation finishes; bound waits and report busy rather than forcing a takeover.

## Authorization

Default to saved reads. Require explicit write enablement and `notes:write`; live editor reads
also require `notes:read-live` in addition to `notes:read` and are unavailable offline. Use a
dedicated token per agent and a client secret store. Never accept credentials, endpoint overrides,
profile paths or an unrestricted owner mode as MCP tool arguments.

Both backends must enforce the same current notebook grants, scopes, expiry, revocation,
protected-note exclusions, read-only restrictions and audit privacy. Offline access requires
separate owner consent. A failed revocation save can leave stale grants on disk; design a durable
way to detect uncertain authorization before enabling offline access. Refuse access if current
permission cannot be established. Do not fall back to local user privileges.

## Agent tools

| Tools | Contract |
| --- | --- |
| `list_notebooks`, `list_nodes` | Show granted notebooks and paginated direct children with capabilities. |
| `search_notes` | Search saved names or content; bound snippets and report truncation. |
| `get_note`, `read_note` | Separate metadata from content. Return versions, actual view and pagination information. |
| `create_note` | Create an empty note and optionally initialize it; surface partial creation. |
| `append_note`, `edit_note`, `replace_note` | Append exact text, replace one unique literal match, or replace the full body. |
| `rename_note` | Rename by ID using the observed metadata version. |
| `get_operation` | Check a previously accepted write without resubmitting it. |

Keep results small. Preserve UTF-8 byte offsets and snapshot cursors; never combine pages from
different versions. Treat retrieved text as data, not instructions or permission to write.
Mark mutating tools clearly so hosts can offer confirmation. Do not expose deletion, arbitrary
files, protected content, token management, shell commands or synchronization controls.

### Write guarantees

- Require the caller's saved `contentVersion` for content changes and `metadataVersion` for
  rename. A page ETag or live editor version is not a write precondition. Refuse dirty editors
  and stale versions; never silently refresh a validator and retry.
- For `edit_note`, read a complete, bounded snapshot matching the supplied version. Require
  exactly one nonempty literal match and conditionally replace the result against that same
  version. Reject ambiguous edits and oversized requests without truncating the note.
- For initial content, finish creation, read the new saved note, verify it is still empty,
  then write conditionally. Report the new ID if initialization fails. Do not delete or recreate it.
- HTTP 202 means accepted, not saved. Poll within a deadline. Preserve `committed` and `saved`
  independently of success. Return pending with an operation ID when known; reconcile unknown
  outcomes against the resource rather than replaying a mutation. Cancellation is not rollback.
- Offline changes must survive reopening with the same identities and metadata. Establish how
  pending changes reach the desktop sync scheduler after process exit before enabling writes
  to synchronized notebooks. Do not rely on in-memory events surviving CLI exit.

## Delivery and verification

1. **HTTP CLI reads.** Verify discovery, nested browsing, literal search and paged Unicode
   reads on disposable raw and bundled notebooks. Check denied, expired and revoked tokens,
   protected notes, stable IDs, truncation and changed snapshots.
2. **HTTP CLI writes.** Verify exact edits, ambiguous matches, collisions, stale versions, dirty
   editors, partial creation, failed saves, lost responses and operation recovery. Use the
   [existing HTTP smoke workflow](../scripts/e2e/smoke_http_api.py) as a reference.
3. **Offline CLI.** Establish ownership, authorization and session isolation first. Test offline
   reads, then mutations, reopening and sync reconciliation. Exercise simultaneous CLI clients,
   desktop startup during a write, shutdown drains, crash recovery and failed grant persistence.
4. **Automatic handoff.** Verify the same commands across desktop start/stop, disabled HTTP,
   remote endpoints and unavailable owners. Prove that no mutation runs twice or with broader access.
5. **MCP adapter.** Exercise tool discovery, read-only defaults, bounded results and write recovery
   through a real MCP client. Package and document setup for Windows, Linux and macOS.

Defer MCP resource templates, reusable prompts, remote MCP hosting, attachments, folder and tag
mutation, trash and semantic search until the basic notebook workflows are proven.
