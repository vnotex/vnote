# Widgets Module

Widgets are UI components that receive `ServiceLocator&` via constructor injection. This is the largest `src/` module, containing the main window, editor windows, dialogs, and the split-pane view area framework.

## `2` Suffix Convention

Many existing files here carry a `2` suffix (e.g., `MainWindow2`, `NotebookExplorer2`). This is a historical artifact of the now-complete migration off the legacy singleton architecture — the pre-migration counterparts have been removed, and the suffix is simply the retained name for those existing classes (renaming them would be needless churn). **New code does NOT get a suffix unless the name genuinely conflicts with an existing type.** Since the migration is finished, a brand-new widget with no `1`/legacy counterpart should use the plain name (e.g. `EncodingButton`, not `EncodingButton2`). Never introduce a `3` suffix. See [Widget Construction Pattern](#widget-construction-pattern) below for the constructor-injection pattern all widgets follow.

## AsciiDoc window

`AsciiDocViewWindow` uses the same Buffer2 writer and editor status machinery as Text.
Direct Read parses without a widget. Live Preview consumes the retained VTextEdit document,
not the editor generation as a buffer revision. Publish `renderHtml(options)` output with
its native CSS and effective heading IDs; a null fragment fails, an empty fragment clears.
Use the native LF / UTF-16 source ranges. Never pass AsciiDoc through Markdown conversion,
heading numbering, task-list rewriting, image cleanup or automatic link repair.

The source context menu extends native editing and spelling. With no selection, Read uses the
toolbar's save policy; link, heading and image actions use the current native source ranges.
Use effective heading IDs, the context-menu open policy, and `AsciiDocResourceController` for
image pixels. Copy In-Place Preview uses the current raster from either the preview or its
source. Use VTextEdit's exact preview extent, not the destination (which may repeat) or the
nearest caret. Resize only unambiguous pixel fields in the macro; never convert to HTML.
Paste as Plain Text bypasses resource import. Markdown conversions and comments do not apply.

Read mode offers Edit and Export on unselected text, Collapse/Expand on long listings and
View Image on authorized rasters. Copy Image Address uses the original approved destination,
not the shell URL or embedded bytes. Cross Copy transforms a filtered selection through the
document's job session; never expose a clipboard slot or enable file/blob reads in that shell.

The shared `RenderedDocumentViewer` is the HTML presentation boundary. AsciiDoc always uses
its restricted, per-binding shell and inert DOM policy, independent of Markdown preferences.
The ordinary Markdown pool, a file base URL and the protected-note lease are not substitutes.
In-place callbacks may only return cached pixels or enqueue work. Use `refreshPendingPreviews()`
on completion; `setConfig()` invalidates successful previews. Validate image destinations
through `AsciiDocResourceController` even when emitted as passthrough HTML. Revoke grants on
retarget or replacement. HTML and native PDF export use the same restricted rendering path.

AsciiDoc follows Markdown's PlantUML web mode and service override automatically, including
in-place previews, reading and export. A blank override selects the public HTTPS service.
Only native parser-authorized diagram bodies are sent to the HTTPS PNG endpoint using
Markdown's reversible compressed URL format. Never log these URLs or follow redirects.
Local mode or an invalid override leaves the source visible. Interactive notes ask before loading
HTTPS images from each new origin. Decisions last only for that document binding; non-interactive
export never fetches remote images.
WaveDrom runs locally. Standalone strict/protected previews rename numeric skin IDs and their
`use` references before native rasterization; do not relax passive SVG validation.

## Note graph and source repair

File-backed viewers (including TODO) expose **Graph** (`graph_star_editor.svg`, Lucide graph-star),
immediately before **Mind Map** where present. Image and locked-note placeholders use the same
shared launcher. Unindexed external/raw files cannot open a graph; memory views do not show the
launcher. `GraphViewWindow` replaces the former
Links dock and is a source-bound preview, never an ordinary tab or a persisted document. Its
memory buffer is read-only and has no loader, saver or active writer. Closing/replacing the
source retires its preview.

`GraphViewEditor` uses native balanced placement with hierarchy strokes disabled. There is one
unlabeled arrow per ordered note pair, regardless of reference count; reciprocal directions
remain separate. Topics show only note filenames, while UUIDs identify same-named notes.
The m3 incident-link policy highlights a singular selected note's incoming arrows with
`base#info#fg`, outgoing arrows with `base#success#fg`, and self-links with `base#warning#fg`.
Colors follow theme changes; group, link and empty selections clear the incident feedback.
This is native view state, not occurrence query direction, JSON, history or exported styling.
Selecting an untraversed note adds its immediate incoming/outgoing neighbors in place. There is
no recursive traversal: new neighbors remain hollow (`○`), and a successfully queried note
is filled (`●`), even if it has no links. These palette-aware native icon markers are generated
view state, not filename prefixes or saved note data. Existing revealed nodes remain in the map.
One precise double-click-interval timer defers reflow; double-click/Enter still opens notes.
Selection changes, hiding, disabling and projection replacement cancel stale requests; restoring
selection after a projection does not trigger a retry. Keyboard and Find selection can expand too.
Selecting a node never shows a reference popup; the graph does not override `createNodeWidget()`.
Selecting an arrow shows its LinkWidget with every reference for that direction in an interactive
tooltip bubble anchored outside scene content, listing `Line N: reference text`, without
duplicate direction, endpoints or a standalone URL. Only actionable stale/target warnings add
lines. The bubble reserves at least three reference rows and grows for wrapped text, staying
at normal UI size during zoom and pan without enlarging nodes or rearranging the graph.
It flips/clamps within the viewport and temporarily hides when its anchor is offscreen.
There is no fixed bottom panel. Passive popup appearance never focuses. List single-click only
selects an occurrence; double-click/Enter opens it. Node, group and empty selection retire the
link bubble and clear occurrence/recovery state. Same-link refresh retains a surviving selected
row and scroll position; aggregate edge IDs are never treated as occurrence IDs.
Node double-click/Enter opens the note itself, without choosing a reference, anchor or passage.
The central topic focuses its source window; related notes use fresh UUID resolution and ordinary
open policy, never the graph's preview/read-only settings. Exact occurrence navigation belongs
to LinkWidget rows. Stale/unavailable relationships remain statuses, not invented passages or
destinations. Source snippet reads must not reenter rebuilding.
Only `createLinkWidget()` supplies graph popup content. Its UI/geometry never enters map JSON,
history, scene bounds or exports. Library-level NodeWidget support remains unchanged.
Popup scroll surfaces and the locations list viewport are themed explicitly across the canvas stylesheet boundary.

The graph toolbar retains **Refresh Link Metadata** and **Resume Note Move**. Refresh explicitly
confirms the currently selected explorer notebook, independent of the pinned root note.
The dialog uses OK/Cancel with Cancel as default; selection and service state are revalidated afterward.
Resume requires one selected pending relationship and its durable transfer ID. Locked-note
graphs read visible metadata only, never decrypt or inspect protected bodies. No settings or
shortcut migration is needed: graph state and its keyboard bindings are runtime-only.
Refresh completion uses the shared `NotificationToast` via `NotificationRouter`, once per attempt,
not an inline result banner per graph window. Other local graph messages keep their existing surfaces.

The graph uses the standard ViewWindow toolbar factory: themed icon-only Refresh and Resume
actions on the left, then Find And Replace, the shared `ZoomToolBar`, and Menu on the right.
Readable Width lives in Menu. Fit modes and percentages live in the zoom combo; native camera
changes update it without persisting a graph zoom preference. Labels remain available as
tooltips/overflow entries. Read-only status stays on the tab. Find searches note topics with
case, next/previous and incremental options; replacement, whole-word and regex are
disabled. Match feedback uses the shared status widget; unopened/failed projections are not searched.
There is no instructional summary label above the graph; empty graphs retain the central note.

Backlink activation carries a canonical `SourcePosition` through file-open settings, not a
search string. Its half-open UTF-16 offsets refer to source with one leading BOM removed and
CRLF/lone CR normalized to LF. `ViewWindow2::navigateToSourcePosition()` is unsupported by
default; Markdown, Text, TODO and Typst translate it into their own source projection without
changing mode or read-only state. Editor navigation rejects invalid/split-surrogate ranges.
Markdown reader navigation uses source coordinates emitted on the actual rendered link, tied
to the current native HTML generation; never locate an occurrence by label or destination URL.
Pending source navigation must not survive source changes or buffer replacement, or be
overridden by saved reader scroll restoration. These are transient requests, not config fields.

`MarkdownViewWindow2` hosts the batched repair dialog only for an active foreground binding.
Reader acceptance creates the editor, revalidates the unchanged source, then changes destination
spans in one native undo block. Track real document undo/redo states and new-command serials;
queue admission must obtain the current active history provider without requiring an optional
snapshot-writer token. Preserve labels, link titles and reference definitions. Shared-definition
image effects are disclosed in the confirmation. Keep unchanged/closing the dialog writes neither
the Markdown nor the source's `vx.json` bindings.

## Toolbar Buttons With a Popup Menu

Put the menu on the **QAction**, and let the toolbar create the button:

```cpp
auto *act = p_toolBar->addAction(icon, tr("More"));
act->setMenu(menu);                                     // <- on the ACTION
auto *btn = qobject_cast<QToolButton *>(p_toolBar->widgetForAction(act));
btn->setPopupMode(QToolButton::InstantPopup);
```

**Do NOT build a `QToolButton` yourself and add it with `QToolBar::addWidget()`.**
That produces a `QWidgetAction`, and when the toolbar runs out of horizontal room
it hides the trailing items and re-offers them through its own extension (`»`)
popup — which it builds by adding the hidden **actions** to a `QMenu`. A
`QWidgetAction` cannot render there, so the button silently **disappears** and
every verb behind it becomes unreachable, while the plain actions beside it keep
working. This shipped once in `PdfViewerToolBar`: at narrow widths the whole
overflow menu (rotate, cursor, scroll mode, spread mode, presentation, document
properties) was simply gone.

With the menu on the action both surfaces work from one declaration:
the tool button's popup uses `defaultAction()->menu()`, and `QMenu` renders an
action-with-a-menu as a **submenu** inside the extension popup. Query `action->menu()`
when connecting menu signals: `QToolButton::menu()` only returns a menu explicitly
installed on the button. Keep `MenuButtonPopup` for a primary click plus dropdown,
as with Markdown headings. Action ownership also makes the icon reachable by
`ViewWindowToolBarHelper2::refreshToolBarIcons()`, which recursively visits the
toolbar actions and their action-owned menus. Gate:
`theOverflowMenuSurvivesANarrowToolBar` in `tests/widgets/test_pdfviewertoolbar.cpp`,
which resizes a real toolbar until it overflows.

`addWidget()` remains correct for something that genuinely **is** a widget — a
spin box, a combo, a slider. Those degrade by vanishing at narrow widths, which
is accepted; make sure a plain-action route to the same operation exists (the
PDF page spin box is flanked by prev/next page actions for exactly this reason).

Custom editor-toolbar menus derive from `ButtonPopup` and opt into
`ButtonPopup::Alignment::Right` in their constructor. The base anchors to the
button's global right edge and clamps horizontally to its screen's available
geometry; Qt retains vertical placement. Never shift from the menu's existing
position in a subclass `showEvent()` — Qt may already have moved it at a screen
edge. Outline, Tags, Attachments, Word Count and Insert Table share this policy.
Hidden overflow buttons keep Qt placement, as do non-editor popups using the
`Native` default (including Notifications). Ordinary `QMenu`s remain Qt-managed.
Gate: `tests/widgets/test_buttonpopup.cpp`.

On Windows and macOS, `ButtonPopup` uses a frameless, non-modal Tool panel so native
IME composition targets its focused input rather than the editor behind it. Keep
ordinary menus and Linux popup policy unchanged. Do not replace native focus with
key/input-method forwarding or application modality. Deferred activation and focus
restoration belong to one guarded opening; capture the origin before subclass
`aboutToShow` callbacks and retain it across an overflow handoff. Tool panels set
`Qt::WA_ShowWithoutActivating`: implicit native keying during show can dismiss the
causing overflow menu before Qt finishes its submenu bookkeeping. Post handoff/activation
only after base `setVisible()` returns, not from `showEvent()`. Explicit `requestActivate()`
then establishes the input-method target.

Opening a Tool panel consumes its originating button gesture: clear the button's
down state at opening and again before its mouse release, since a held-pointer move
can re-arm it. Without a popup grab, that release otherwise triggers the default
action as well (Insert Table opens both the grid and dialog). Do not disconnect the
action: explicit dialog requests and keyboard shortcuts must still work. Regression
clicks must deliver the release inside `QToolButton::showMenu()`'s nested loop;
`showMenu()` alone does not exercise a pressed button.
Tests of Linux's native menu must deliver opening button presses/releases through the
top-level `QWindow` so Qt routes them to the active popup; direct QWidget delivery bypasses
that routing and can falsely trigger the button's default action.

An overflow submenu must release its ancestor popup grabs after Qt's opening stack
unwinds, then reopen at the same anchor without changing QObject ownership. Accept
no input during that handoff; cancellation must not strand an input-gated panel.
Keep `aboutToHide` as the existing save boundary. Outside presses and their releases
are consumed, including native content windows without QWidget peers. Owned menus
and dialogs remain interactive; window focus loss alone never dismisses a panel.
Observe composition events, not virtual-keyboard visibility, when deferring
application-deactivation dismissal. An owned dialog's completed `finished` signal restores
panel activation through a single-shot queued, opening-generation-guarded callback. Reopened
or reparented dialogs and newer modal/popup windows veto it; a hidden finished dialog is not
a foreign active window. Do not restore synchronously inside native dialog hiding or reopen
the panel just to recover focus.

Use `ButtonPopup::activePopupWidget()` for application popup guards: native Qt
popups take precedence, followed by a visible focused/active ButtonPopup panel.
An owned active panel also keeps its presentation toolbar logically active. Native
regressions cover IME target/content isolation, overflow, cancellation, dismissal,
fullscreen Escape and toolbar opacity; physical IME candidate selection still
requires native platform verification.

## Hiding the QToolButton Menu Indicator
Status-bar / toolbar `QToolButton`s that open an `InstantPopup` menu
(e.g. the status bar "Spelling" menu, the `EncodingButton`, the main toolbar
"View" and "Settings" menus) must NOT show the built-in dropdown-arrow menu indicator. Use the
single shared mechanism — the dynamic property:

```cpp
btn->setProperty("NoMenuIndicator", true);
```

Every bundled theme's `src/data/extra/themes/<theme>/interface.qss` styles this
away with `QToolButton[NoMenuIndicator="true"]::menu-indicator { image: none; }`,
so all such buttons share one look. Do NOT hand-roll a per-button inline
stylesheet (`setStyleSheet("QToolButton::menu-indicator { image: none; }")`) —
that bypasses theming and drifts from the shared style. When adding a new theme,
carry the `NoMenuIndicator` rule forward. Pair the property with
`setToolButtonStyle(Qt::ToolButtonTextOnly)` + `setAutoRaise(true)` for the flat,
text-only status-bar look.

## Widget Families

### Input-mode settings

`dialogs/settings/inputmodepage.{h,cpp}` implements `InputModePage` under Editor, with
slug `inputmode`. Its first section selects the shared Normal/Vi/VSCode mode through
`ConfigMgr2::getEditorConfig()`; the Vi-specific Ctrl+C/X options remain below it.
`TextEditorPage` has no input-mode selector. Changes apply through the existing
`EditorPage::notifyEditorConfigChange()` hook; unsaved selections do not mutate config.
There is no compatibility alias for the former `vi` settings slug.

### Plain text input

Use `PlainTextEdit` for editable multiline fields; `WidgetsFactory::createPlainTextEdit()`
returns it through the existing `QPlainTextEdit *` interface. Direct construction preserves
ordinary Qt styling; the factory retains its `ConsoleTextEdit` styling property.

- `Ctrl+W` deletes the previous Qt word; `Ctrl+U` deletes back to the logical line's start,
  not the start of a wrapped visual row. At the logical line's start, `Ctrl+U` does nothing.
- Either shortcut deletes an existing selection first, including a multiline selection.
- Each deletion is one undo step. Only an unmodified physical Control chord is accepted
  (Qt's Meta modifier on macOS); Shift/Alt combinations and other keys retain Qt behavior.
- Editable fields claim these shortcuts before parent actions. Read-only fields neither
  claim them nor change text. Read-only consoles continue to use `QPlainTextEdit` directly.

Boundary, selection, undo, wrapping, and parent-shortcut coverage: `test_plaintextedit`.

`MindMapEditor::createNoteEditor()` returns `PlainTextEdit` for m3's node-properties Note
field, in both embedded and separated panels. Inline topic editors remain unchanged.
`test_mindmapeditor::noteEditorShortcuts` covers deferred initialization, policy and persistence.

### Rich text fonts and colors

**Fonts** applies only changed font attributes to the selection in one undo step, or to
subsequent typing at the caret. Use `VRichTextEditor::setFontPointSize()` for authored sizes
so they remain distinct from the editor's zoomed default when saved.

`RichTextViewWindow` uses `m3::qt::createColorMenu()` for Text Color and Background Color.
The menus show the current character brush, including theme colors. Choose a swatch or type
its row and column; Auto (`11`) clears only that brush. With no selection, the choice applies
to subsequent typing. Background Color follows Mark's inline-code restriction.

Rich text and mind map toolbar palettes share `editor.core.shortcuts.TypeTextColor`
(`Ctrl+Shift+C`) and `TypeBackgroundColor` (`Ctrl+Shift+B`). These view shortcuts do not
replace m3's `C` and `F` properties-panel commands. No migration is needed: the defaults
merge supplies missing keys, preserving custom sequences and explicit empty bindings.

### Embedded Markdown source

Use `SimpleMarkdownEditor` (`editors/simplemarkdowneditor.{h,cpp}`) to display or edit
in-memory Markdown without a `Buffer2`, notebook, controller or `ViewWindow2`:

```cpp
auto *editor = new SimpleMarkdownEditor(services, this);
editor->setPlainText(markdown);
editor->setReadOnly(true); // Omit for editable content.
layout->addWidget(editor);
```

Register `ThemeService` and an initialized `ConfigMgr2`; the locator and both services must
outlive the widget.
The widget derives from `vte::VMarkdownEditor`, not `QTextEdit`. `setPlainText()` and
inherited `setText()` both load literal Markdown source, never auto-detected HTML.
`toPlainText()` returns that source and `textChanged()` forwards the underlying editor's
notification (which can also report formatting changes). `getTextEdit()` exposes the
underlying `vte::VTextEdit` for cursor, selection and other advanced text operations.

It uses the active theme's resolved Markdown editor styles and native code-highlight
theme, updating on theme switch/refresh without reloading source or discarding undo.
`setFontPointSize(int)` overrides only that instance's body size in whole points (minimum 2);
nonpositive values restore the active theme's size. The override survives theme changes and
keeps Markdown heading size offsets, font families, colors, source, cursor and undo history.
Other instances retain their theme defaults; the override is transient, not a saved preference.
The per-instance `SourcePolicy` defaults to `Concealed`, which follows
`MarkdownEditorConfig::getConcealmentMode()` (matching the main Markdown editor's `None`,
`Passive`, `Moderate` and `Aggressive` presets) and updates live on
`HookNames::ConfigEditorChanged` when `HookManager` is registered. `Literal` keeps source markers
unconcealed regardless of configuration; choose it at construction, not through an immediate second
`setConfig()`. Both policies survive theme and config refreshes without changing source, cursor,
undo history or `setFontPointSize()` overrides. Normal input, no line
numbers/folding, and no previews by default keep embedding independent of resource paths and
WebEngine. This is a source editor, not the HTML reading view.

Editable instances show a compact formatting toolbar; read-only instances hide it, including
when read-only is changed through the base editor or `getTextEdit()`. It offers local undo/redo,
headings, inline formatting, lists, code, quotes, links and tables. Ordinary file-backed notes
also offer Image. Both math buttons are omitted; existing math source remains intact.
Heading choices remain reachable through the narrow-width overflow.
The overflow button uses the main Markdown toolbar's zero-margin, zero-padding, borderless
styling so its themed icon fits the narrow native extension; theme colors remain inherited.
Link, image and table actions reuse the insertion dialogs, kept outside the host widget hierarchy so
Todo's document-wide shortcuts cannot intercept dialog input. Insertion rechecks editability
after the dialog closes. Formatting buttons and shortcut bindings share
`ViewWindowToolBarHelper2::addFormattingAction()` with the main Markdown editor. Keys come
from `ConfigMgr2::getEditorConfig()` at construction, preserving custom bindings and explicit
unbound keys. They use the individual editor's `WidgetWithChildrenShortcut` context and are
disabled when read-only; hidden source engines and unfocused sibling fields do not intercept
them. The Image shortcut follows the action's availability. Native/host undo and redo routing is unchanged;
the toolbar history buttons stay disabled when the host owns history and disables the local
document's undo stack. Toolbar icons follow live themes. No configuration migration is needed:
existing shortcut preferences are consumed without changing defaults or stored values.

### Attachment scans

**Attachments → Scan** registers loose files in a bundled note's asset folder, including unused
images and ordinary link targets. It skips images used by Markdown, TODO, Rich Text, Mind Map
and Typst. Existing attachments stay registered even if also displayed as images. If the current
document cannot be inspected reliably (for example, dynamic Typst image references), Scan
leaves the attachment list unchanged. Use **Add** to attach a specific file explicitly.

### Unused Markdown images

Markdown notes and TODO files share the same image cleanup rules. Closing or replacing the
last view checks images present at opening and images inserted in any split. Saving, switching
between tasks, undo and redo never remove files. Attachment scans exclude tracked images.
Only unused, unindexed image files in the note's own assets folder are eligible. A reference
elsewhere in the document, including another task, or in a sibling TODO archive keeps the image.
Discard protects the saved document. Unreadable source, pending saves and uncertain references
favor keeping files. When **confirmBeforeClearObsoleteImages** is enabled, **No** keeps the
files without cancelling close; forced closes never bypass confirmation. Image-host removal
remains a separate Markdown-only opt-in. No settings or document migration is needed.

`UpdateDialog` uses a read-only instance for nonempty `UpdateInfo::releaseNotes` when
an update is available. It receives the locator from `UpdateController`; `UpdateService`
provides source-specific notes after HEAD discovery. Up-to-date results instead show the
bundled `changes.md` through `DocsUtils`, using the active UI language with an English
fallback (repository sources: `docs/changes.md` and `docs/changes_zh_CN.md`). The dialog
fetches nothing and expands to fit nonempty notes. Empty or unavailable notes allocate no
editor and use a compact layout. The release-page action stays available when notes are
missing. On Windows x64, an available update also offers `Update Now`, with visible disclosure
that it downloads the update, then closes and reopens VNote. This button is neither default
nor auto-default; opening the dialog or pressing Return must not authorize an update.
The view emits `updateRequested()` only; `UpdateController` owns the shared external updater
launch. An existing attempt keeps the dialog open with visible in-progress feedback;
otherwise the controller closes it before launch so warning notifications are accessible.
Up-to-date results and all other builds, including Windows ARM64, omit the updater action.

`test_simplemarkdowneditor` covers concealed source preservation, live theme changes with
editing state intact, shortcut focus/read-only transitions, chords, custom bindings and opt-outs.

Link handling matches `MarkdownEditor` in both editable and read-only modes: `Ctrl+Click` on a
parsed link (excluding drags and active selections) and the context-menu `Open Link` action both
emit `linkActivated(url, LinkActivationType)` with the raw parser-cleaned destination and
`LinkActivationType::CtrlClick` or `LinkActivationType::ContextMenu` so wrappers own navigation
policy. The context menu prepends `Open Link` and `Copy Link` when right-clicking a link without
a selection while preserving spell-check actions; `Copy Link` resolves local links against the
active document context (preserving fragments on `file:` URLs) and falls back to copying raw text
for relative links when no base directory is set.

### MainWindow

- `MainWindow2` — new main window shell with ServiceLocator DI; owns the top-level layout, toolbar, sidebar, and view area

The main toolbar ends with icon-only **View** and **Settings** menus, then the
notification button. View starts with **Expand Content Area**; Settings starts
with the **Settings** action and a **Themes** submenu. Those primary actions
are also registered on the main window so their shortcuts work with menus closed.
View uses Lucide `view.svg`; Settings uses `settings.svg`. Both retain translated action labels.

Comments and Tools remember their separate docked sizes across editor switches,
content-area expansion and restarts, including when saved while hidden. `DockSizeMemory`
restores after the dock is shown and laid out; same-row/column peers share the remaining
space and Qt still enforces size constraints. Parent-window hide/show does not replay
an old size. Floating and tabbed geometry remains owned by Qt's main-window state.
`SessionConfig::MainWindowStateGeometry` stores `commentDockSize` and `toolsDockSize`
as optional `[width, height]` values. **Reset Main Window Layout** clears both preferences.
Fresh layouts use Qt's size hints; there is no fixed Outline/Comments ratio.

### Notebook Explorer

- `NotebookExplorer2` — sidebar explorer for notebook nodes; wires together the MVC triad (model, view, controller)
- `NotebookSelector2` — notebook dropdown selector

`NotebookExplorer2` owns both its `NotebookAfterClose` and `FileBeforeSave` hook handles
and removes them in its destructor. `HookManager` callbacks are not QObject connections;
widget destruction does not disconnect them automatically.

Windows directory watches on expanded descendants can block a parent folder rename.
`NotebookExplorer2` pauses its watches at `NotebookCoreService::folderRenameStarted`
and restores them at `folderRenameFinished`, rebasing descendants only on success.
These signals bracket the synchronous backend call after cancellable hooks; do not
pause for the inline-edit session or restore through the success-only rename hook.

### Tags Explorer

`TagExplorer2` starts with tag loading disabled. `MainWindow2::setupDocks()` connects
its `setPanelVisible()` to the Tags dock's `visibilityChanged` before restoring window
state; QWidget visibility alone does not distinguish an inactive tabified dock.
Notebook selection updates context immediately but hidden list/count/selection queries
are deferred. Hidden mutations mark the model dirty; activation consumes one coalesced
refresh, and an unchanged hide/show reuses cached rows and matching files.

Each tag badge is its directly associated note count, not a child-tag or descendant
sum. `TagModel` loads one tag list and one batched `countFilesByTag()` result, keeps
unknown counts on query failure, and updates count/metadata roles in place when the
hierarchy is unchanged. Structural resets snapshot selection and the current keyboard
row before proxy reset, restoring both without querying until the model is ready;
notebook switches clear both.
`TagController` derives compatible tags from the complete tag sets of already-matching
notes, preserving AND semantics without one query per other tag.

Invalidations come from `TagService::tagsChanged`, queued `EventBridge` membership,
save/reload and folder/notebook-config events, and `SyncService::workingTreeChanged` after
metadata publication. The explorer yields between Markdown indexing batches; only configured
tags can be moved or deleted here. Edit `#tags` and front matter in the note. Do not query from vxcore's
synchronous event callback: config publication can precede its SQLite update.
No user configuration migration is needed. Coverage:
`tests/widgets/test_tagexplorer2.cpp` and `tests/gui/test_treechildcountdelegate.cpp`.

### ViewArea Framework

The split-pane editor area, designed around vxcore workspaces:

- `ViewArea2` — QSplitter tree managing split panes (pure view, no business logic)
- `ViewSplit2` — QTabWidget-based split pane; each instance maps 1:1 to a vxcore workspace
- `ViewWindow2` — abstract base for document viewer windows; receives an initial `Buffer2` and owns guarded same-type rebinding

Full Text, Markdown, Typst, TODO, MindMap, PDF and Image windows also accept memory documents.
Use `Buffer2::displayName()`, explicit memory `editorType()`, and `canSave()` / `canReload()`;
`resolvedPath()` is empty without a backing file. File menus, external programs, attachments
and sidecar comments require file capabilities, not a suffix in a `vx://` identity. PDF memory
documents register owned bytes with the existing revocable `vxpdf://` token registry.
Relative resources require an explicit validated base; empty never means the current directory.
Rootless Typst compiles its overlay in memory-only project mode, using a normalized project-relative
`displayName` as its source identity or `main.typ` for an arbitrary title. Rootless Markdown keeps a
local renderer-shell origin for bundled scripts but an `about:blank` document base, so content
cannot resolve relative images against the template directory. See the
[memory-buffer service contract](../core/services/AGENTS.md#memory-document-buffers).

#### Persistent document positions

`ViewWindow2` subclasses capture only loaded surfaces as `{surface: payload}` and validate
their own payloads on restore. Text positions use zero-based blocks and UTF-16 offsets;
Markdown reading and Typst output have separate keys from their source editors. Use stable
task anchors, visible map node IDs and document-relative camera coordinates, not widget IDs,
selected text, or rendered content. Keep existing global zoom choices in `SessionConfig`.

`ViewArea2` wraps each payload with its own version. An explicit navigation target wins over
workspace metadata (including legacy cursor lines), then the last active view in local
`activity.db`. Each workspace keeps its own snapshot even when another split owns the same
buffer. Capture before switching surfaces, rebinding, hiding a workspace, closing and quitting;
`ActivityService` also samples changed visible positions before its periodic flush. Never
persist protected, memory, virtual or transient preview documents. Deferred restores must
check input cancellation, document identity and renderer readiness, without taking focus or
creating edits. The additive database migration does not change application preferences.

Markdown Edit-to-Read transitions must adopt the revision from their successful `syncNow()`
before exposing/focusing the reader. A delayed native focus gain otherwise misclassifies that
own write as an external edit and cancels a pending presentation. Real foreign revisions still
refresh through `onFocusGained()`. `presentationCreatesReader` covers the delayed-focus ordering.
First-reader creation can rebuild a native ancestor and transiently hide the view. Ignore those
Hide notifications only while preparing presentation, then validate the settled visibility and
enabled state before sending a request. A genuinely hidden view must not start presentation when
shown later; Close, Escape and disabling still cancel immediately. Preparation may pump events,
so its state restoration must be guarded by the view's lifetime.

Warm Markdown tab activation restores the ready reader page's visibility before QWidget
show recursion reaches its rendering children. `QWebEngineView::showEvent()` is too late:
Qt Quick can otherwise paint the still-hidden WebEngine item first. Only an intended-visible,
ready reader under a visible parent is eligible; showing a child under a hidden ancestor must
not wake its page. Keep ordinary hide and inactivity-unload behavior unchanged, and guard
window lifetime across the synchronous page visibility notification.

`ViewWindow2` mounts both `StatusBar` and shared `StatusWidget` through `StatusOverlay`.
Permanent controls reserve the first row of the bottom layout: content, status, other bottom
widgets, then Find. Temporary-only messages float over the bottom edge of the content instead.
Replacing permanent controls with a message keeps the reserved row; showing, clearing or
expiring a message must not resize the editor/WebEngine viewport. Explicitly hiding fixed
status releases its row. Ancestor visibility does not change its attachment mode.

Fixed geometry belongs to the bottom layout, with an ignored horizontal size policy to avoid
column/URL width pressure and fixed vertical policy using the styled stacked size hint. Do not
set a fixed height or reset maximum height in the attachment: Typst owns its Read-mode cap.
`StatusWidget::hasPermanentStatus()` depends on installed editor/corner controls, never the
current message page; `permanentStatusChanged` updates attachment before showing new controls.
Geometry follows layout, resize and theme/font changes, including detached and fullscreen
hosts; shared widgets reparented away are no longer positioned or reclaimed by old attachments.

Message-only surfaces pass mouse input through; editor and corner controls remain interactive.
Windows overlays need native stacking above late-created WebEngine children and input
transparency on both QWidget and its native window, preserved across hide/show. Set
`WA_DontCreateNativeAncestors` before `WA_NativeWindow` on the overlay: making the tab
containers native exposes stale tab backing surfaces during rapid reader switches. The
overlay must stay inside its content bounds and must not intercept sibling panes. Keep the
background theme-painted and URLs plain text. Every bundled `interface.qss` gives both
status surfaces a 6px radius, palette-based border/fill, and padded messages; internal stack
pages stay transparent without overriding the nested editor chips or corner controls.
Windows derives the native mask from the QSS-painted surface, cached until size/style changes,
so changing the QSS radius does not require a matching C++ value. Activate the owning layout
before sampling content geometry; an invalidated layout can temporarily report an empty rectangle.
Markdown and Typst Read release the fixed row and only overlay messages; Edit reserves the
status row. Attachment changes only at mode transitions, not in message-visibility callbacks.
Plain text always reserves its controls; message-only MindMap status remains an overlay.
Regression coverage: `test_statusbar`, `test_statuswidget`, `test_markdownviewwindow_lazy`,
and `test_typstviewwindow_insertion`.

Editor status chips (`StatusBarCol` 1/3/4/5) use each non-Native theme's
`widgets.statusbarcolumn` roles, backed by its existing base palette rather than a shared
rainbow palette. Cursor, spelling and syntax use the content surface; mode uses the selected
surface. The selected foreground keeps text readable across those fills, including Moonlight.
Spelling keeps themed hover/pressed fills and the normal button keyboard-focus edge. Encoding
and Vi widget mounts retain their own inherited theme rules; Native retains system styling.
Keep these styles in the theme resources so already-open editors follow theme switches.
Bundled style-only changes need no app/session configuration migration and follow the normal
versioned theme-resource refresh described under Inline Notification Banners below.

`LinkPreviewOverlay` uses the same native-child-only ancestry policy, but keeps normal hit
testing. Its QWidget parent remains the source view; its native parent may be the containing
main or detached window. Rebinding a preview must not promote the source/tab stack or steal
focus from the remaining preview. `test_viewarea_tab_reuse` covers warm reader switching and
preview promotion/rollback with native geometry, hit testing and keyboard ownership.

Preview splits omit both **Open Windows** and **Menu**, regardless of tab count. Their
editor toolbar and overlay header actions remain available. Ordinary splits retain their
auto-hiding window-list/menu buttons; detached splits retain their pin/attach controls.
`test_viewarea_tab_reuse::previewHostRoutingAndGeometry` covers single- and multi-tab previews.

#### Link preview dismissal

`LinkPreviewOverlay` requests the existing cancellable workspace close on a primary click in
its originating view's exposed content or toolbar. Save/Discard/Cancel remains authoritative;
Cancel preserves the remaining preview tabs and their keyboard focus; accepted dismissal
returns focus to the source content area. Consume the dismissal press/release and double-click
continuation so source links and toolbar actions do not fire.
Clicks inside the preview, other views, popups and modal dialogs retain their normal routing.
Dragging, focus loss and source hide/show do not dismiss drafts. The application mouse filter
is installed only while the overlay is visible; a short source-owned guard handles a trailing
double-click after the closed overlay retires, without delaying closure or owning tabs.

Content focus restoration belongs to `ViewArea2`'s common preview-host retirement, covering
Close Preview, the last preview tab, and outside dismissal. Clear focus from an accepted
closing preview tab before removal and from the retiring overlay before hide, so Qt cannot
walk the top-level focus chain into dock/toolbar controls. Queue restoration after overlay
destruction so native children cannot reclaim focus. Revalidate the source identity/generation, current
owner tab, active top-level window and absence of a newer preview or popup before using the
source's content focus proxy. Background closure, replacement and promotion must not steal
focus from another pane, a new preview or the promoted editor. Reacquire focus after synchronous
FocusOut redirects. A reentrant completed close is success, not cancellation; a surviving
accepted view uses its current owner, while a replacement retains its writer and needs new consent.

Native-rendered Markdown links handled by the application intercept trusted clicks before
browser navigation and bind activation to the current document generation. Browser-owned
script/data actions retain their behavior. Local file URLs are converted to paths before
entering the existing link policy; same-document anchors scroll in place. Chromium emits
`loadStarted` even for rejected link navigation, so allowing that navigation would retire the
still-visible source bridge and break subsequent links. Genuine reload invalidation is unchanged.

#### Outline section reordering

Editable Markdown, ordinary mind maps and safely mapped Typst sources share the Outline
panel/popup move contract. Above/Below changes sibling order; OnItem reparents a whole
section/subtree. Confirmation is mandatory, filtering disables dragging, and publication,
permission or provider changes cancel pending moves. The model never moves rows optimistically.

`OutlineMove` carries source, insertion anchor, target level and explicit parent indices in one
published snapshot. `Outline::planMove()` supplies both drag feedback and confirmed placement.
Markdown retains its six-level limit; native maps and Typst accept deeper trees. A map's main
root accepts children but cannot move; viewport drops detach to the orphan-root list. The map
adapter resolves current native IDs and calls guarded `MindMapEditor::reorderOutlineNode()` once.
Pending topic/note drafts are rejected, not committed as a second undo operation. Read-only,
protected-locking and generated preview policies remain authoritative.

Typst consumes `VTypstEditor::getSourceHeadings()`, never a regex scan or evaluated outline alone.
The complete AST-backed source list includes hidden headings. Ambiguous source mappings
(generated, nested, imported, repeated or level-transformed headings) remain navigation-only.
Moves that disagree with hidden section boundaries/parents are rejected. Both text formats use
`OutlineSectionEditor` for one undoable source edit and mapped cursor/selection restoration.
Retire native Typst callbacks in the host destructor before member destruction: the child editor
emits resource invalidation when QWidget later deletes it.

Coverage: `test_pdfvieweradapter_outline`, `test_markdown_heading_link`,
`test_mindmapviewwindow_print`, `test_typstviewwindow_insertion` and native `test_typsteditor`.

#### Outline mind-map snapshots

Markdown, PDF and Typst expose **Mind Map** (Lucide Brain, `brain_editor.svg`) immediately
before **Outline**. The clicked
window's published `OutlineProvider` supplies a native map, without saving,
reparsing or changing source mode. Each activation captures a fresh source-bound projection.
The native editor exposes overridable single-click, double-click and keyboard-activation hooks.
The ordinary VNote adapter forwards single/double clicks to heading navigation for these previews;
regular map double-click and F2 editing remain native. Graph binds the separate read-only-safe
`activateNode` command to Return/Enter; ordinary and source-outline editing shortcuts are unchanged.
When the first real outline heading is the only H1, its literal
name becomes the central topic without a duplicate heading node; its children become root
branches. Otherwise the document name remains central. This uses outline order, not the
position of preceding prose. A title-only outline produces a single central node. Other
heading IDs and the document-based preview tab name remain unchanged. Synthetic placeholders
are omitted; real empty/numbered/Unicode names remain literal. Missing/invalid outlines never
open blank maps.

The snapshot also captures `Outline::m_hasSectionNumber`. When true, the native editor must
not add automatic section numbers to its already-numbered topics, even after editor settings
change. Later source metadata cannot change that captured policy. Unnumbered snapshots and
ordinary maps continue to follow the mind-map numbering preference. Rendered-label coverage:
`test_viewarea_tab_reuse::outlineMindMapPreview`.

Opening captures the clicked provider's current heading index with the outline, before open
hooks can change selection. A valid real index selects its `h<original-index>` node, or `root`
for the promoted title; missing/out-of-range/placeholder selections retain the central node.
Providers that report no current item (currently PDF) use that fallback rather than inferring
one from page position. `FileOpenSettings::m_anchor` carries the target node ID for both
generated outline previews and ordinary mind-map opens/links.

`MindMapViewWindow2::applyFileOpenSettings()` retains `m_pendingAnchor` until the window,
editor and `QGraphicsView` viewport are visible, enabled and laid out (>4px), then applies
the current zoom/fit policy and native `focusNode()`. It reveals collapsed ancestors,
centers the node and focuses the canvas; centering survives subsequent host/Tools-dock resizing.
Generation, reload/rebind/retarget and protected-locking guards cancel stale pending work.
Initial focus does not emit `nodeClicked`, close the preview, change source position or mutate
snapshot JSON. Later source selection changes do not retarget the open snapshot.

The generated buffer remains memory-backed with no separate save/reload destination. Capture
source mode, current parser eligibility, document revision and text generation before open hooks.
Only a writable Edit source with a current validated Markdown/Typst source mapping is editable;
Read/read-only sources, PDF and unsupported/unready mappings are navigation-only. Captured
read-only never upgrades later; current source restrictions can revoke edit authorization.
Invalid or overlapping parser ranges must fail closed, not be repaired by guessed source mapping.

Generated maps install m3's source-outline handler in addition to basic mode. Allow literal topic
changes, one child/sibling addition and moves; reject deletion, duplicate/subtree paste, orphan
creation/detach, all cross-links and rich metadata. A filename-only root has no editable heading;
a promoted title can be renamed and receive children but cannot move. Add creates an empty source
heading before inline editing; Escape retains it. Native sibling intent includes its clicked
anchor so Enter/Shift+Enter preserve source level even across omitted placeholder levels.
Copy, folding, selection, navigation and camera remain available. Config/theme refresh must
preserve the handler, input, caret and local draft undo; handler rebinding resets native history.
Ordinary mind-map files retain their existing features and save policy.

The Outline Dock and mind-map source moves share `Outline::planMove()` and
`OutlineSectionEditor::reorderHeadingBlock()`. Markdown and Typst expose one guarded
`applyOutlineSourceEdit()` adapter: ordinary Outline moves use focus=true, preview commands use
false. A live active writer must exist, capture successfully and match the clicked editor;
validate the buffer revision/content before registering that source's writer without focusing it.
Moves use the same Yes/No, default-No confirmation, in a separate native approval phase before
candidate construction. Apply/history callbacks never show dialogs or pump events. Native
candidate/scene/history and host receipt allocations precede source mutation; paired Undo/Redo
replays exactly one current QTextDocument group, never an inverse edit or whole-document reload.

Install the source receipt and controller in-flight state before writing. Native publication
finishes the atomic interval; another content operation waits for authoritative source settlement.
Tracked heading cursors and levels validate the published roster, including hidden Typst boundaries.
Markdown waits for `sourceEditState()==Settled` after the post-publication generation barrier;
only joined normalization while its receipt is pending is authorized. Typst waits for the current
post-write compilation epoch/generation's headings publication, not Ready alone or synchronous empty
invalidation. A completed unsupported/empty projection or compiler error freezes edits but may leave
exact paired Undo available. Receipt content generation prevents deferred close reconciliation from
adopting a later independent body edit. Source-originated changes stale other previews; reopening
is recovery. Reconcile only topics/current native history, never colors, folds, camera or `loadJson()`.

An explicit inline topic acceptance during that settlement retains its input and completes once
publication finishes, rather than rejecting a freshly added heading's title. The controller's
pending signal gates native acceptance until the new binding is published or definitively stale;
the queued acceptance still runs the ordinary source guards. Direct source commands and changed
draft captures remain rejected while pending. Escape, retirement and handler replacement cancel
the deferred intent. Before close consent, cancel that intent and hold all draft acceptance through
the modal decision (including focus-triggered captures); Cancel retains the draft and Discard leaves
only the already-created empty heading. Coverage: `outlineMindMapNewHeading`.

Accepted operations already changed the source before native `documentChanged`. Existing
`pendingEditChanged` dirty marking and BufferService's 3000 ms capture accept unfinished inline
text with `commitActiveEdit(true)`, retaining its widget/caret. Reuse source Auto Save / Backup File /
None policy: no second timer, sidecar or fake save callback. Source disk/backup persistence may need
the next tick after a draft capture; dirty-set iteration order is not a durability guarantee.
The map JSON is only a derived cache. Its revision may advance during modal approval; never reload
that cache into the native projection or clear the source's dirty/failure state because it synced.

Generated-view `isModified()` reports only an unapplied native draft. The source tab owns actual
unsaved/saving/failure state. Close attempts draft capture first; accepted changes need no scratch
consent. Rejection retains the draft and offers Discard/Cancel. Cancel also vetoes source retirement;
Discard calls `discardActiveEdit()` and cancels only unapplied input. Forced close still attempts
capture and fails without prompting on rejection. Retire callbacks/history and detach the generated
writer/resource policy before deferred destruction; a retired widget must not become a scratch map.
Live hidden sibling sources may be captured during close checking, but new admission into a closing
host stays forbidden. Promotion and session persistence remain forbidden.

At `ViewArea2` destruction, disconnect registered windows and their outline providers from the
area before its registry members die. `QWidget` deletes child editors later, while a `QPointer`
to the area is still live; protected-editor teardown publishes outline changes. Those callbacks
must not query the destroyed registry. Retire only the area receiver, preserving protected cleanup.
`restoreUnlockedProtectedEditors` covers direct area teardown and restored content/identity.
Register every view through `registerViewWindow()`: direct hidden-owner deletion removes only the
entry still pointing to that QObject. Destruction of an old conversion view must not erase the new
view at the same ID. The area destructor disconnects this cleanup too before the registry dies.

Coverage: `outlineMindMapSourceEditing`, `outlineMindMapSourceGuards`,
`outlineMindMapSourceHistory`, `outlineMindMapSourceSavePolicy`, `outlineMindMapSourceClose`,
protected/nested lifetime cases, and direct Markdown/Typst adapter tests in the existing widget suites.

Real document-root children receive automatic colors from m3's public branch palette before
loading the snapshot. Colors are distinct until the palette is exhausted; descendants
inherit their branch's color and the document root stays neutral. The snapshot retains these
colors through navigation and theme switches. Ordinary map files and their preferences are unchanged.

A completed plain primary click on a node body/topic navigates to its mapped current source heading.
The promoted title maps to its original H1; a document-name-only root has no destination.
Ctrl/Shift selection, keyboard/API selection, folding, dragging and other controls do not navigate.
Navigation calls `ViewWindow2::activateOutlineHeading(index)`, which moves to the heading without
activating the source window or changing keyboard focus. The preview remains the current tab and
keeps its canvas focus and Tools panel, including when its source is a hidden sibling preview tab.
Repeated navigation needs no tab reselection, and unrelated tabs keep their unsaved content without
save/discard consent. Explicit preview dismissal and source close, replacement, conversion and
protected-note locking retain their existing cleanup.

Markdown uses its current mode; PDF follows the bookmark destination without pdf.js's delayed
text-layer focus; Typst reveals the source heading (Read enters Edit) without focusing it. Imported
Typst headings open or reposition a background source tab without replacing the original source.
Ordinary Outline clicks keep their existing focus behavior. The base activation API dispatches
non-focusing provider handlers; PDF and Typst override it for their focus-aware navigation paths.

Markdown reader scroll requests supersede earlier deferred line restoration. `NodeLineMapper`
owns one pending scroll timer shared by its Y-position and source-node paths; an explicit heading
anchor cancels it rather than letting the old 300 ms callback scroll away again. Keep the existing
defer duration and smooth-scroll/folding behavior. Coverage:
`test_viewarea_tab_reuse::markdownReaderNavigationSupersedesRestoration` exercises both paths
and checks heading visibility after the old callback deadline, not just immediately after navigation.

The roster stores stable node-to-current-heading mappings, ordered real IDs, immutable original
promotion identity, source revision/text generation and a navigation fingerprint, never source text
or another Outline. Original `hN` IDs are only admission identities; never decode them after edits.
New native UUID nodes navigate normally after verified publication. The fingerprint covers names,
levels and placeholders, not permissions; body-only external edits can retain navigation but not
mutation authorization. Recheck source/preview identity, generations, host and protection across
callbacks. Hold no source outline or protected lease in history. Ordinary file maps do not navigate
other source windows.
Coverage includes real PDF/Typst destinations, protected/nested sources, repeated clicks, keyboard
focus retention, imported Typst tabs, dirty siblings and stale outlines in `test_viewarea_tab_reuse`.

`ViewAreaController` admits generated `vx://outline-mind-map/` buffers only with their exact
source window/generation. Its metadata-only provenance roster survives until native view
destruction and membership release. Every full document view closes its generated dependents
through normal consent before close, replacement or conversion, including sources nested in an
existing preview. A live nested source remains current when selecting its map hides that tab;
hidden ordinary sources and unavailable preview hosts still reject admission.

Generated snapshots use existing source-bound preview workspaces, never detached/main tabs or
session persistence. Any generated entry, including pending admission or retirement, disables
**Open in New Tab** for the entire mixed preview. The existing per-tab node-note promotion
policy remains an additional gate; closing the last generated map restores ordinary promotion.

Unlocked encrypted sources require a current lease during admission. Derived memory is not
classified as an encrypted file: `ViewWindow2::isContentProtected()` covers its Print/Export
policy and deferred destruction. Lock All rejects reentrant protected admission, closes
protected dependencies before consent and again after locking seals admission, then drains
native destruction before locking keys. Close vetoes keep sources available. Clipboard policy
is unchanged. Coverage: `test_viewarea_tab_reuse::outlineMindMap*`.

#### Note tab reuse

Settings → Note Management → **Always open notes in new tabs** persists
`core.alwaysOpenNotesInNewTabs`, default `true` (also for missing/non-boolean values).
Apply affects the next open. With it off, ordinary focused opens replace the current
file tab; `FileOpenSettings::m_alwaysNewWindow` and Ctrl on existing explorer activation
gestures bypass replacement. Ctrl does not turn selection-only clicks into activation.
Multi-note opens, restore, reopen-last-closed, split clones and detached/background opens
retain separate-tab behavior. An already-open target still deduplicates within its workspace.
Settings and other virtual content are never replacement candidates; lone-Home retirement
remains owned by the existing successful-open path.

`ViewWindowFactory` stamps the normalized creator key. Reuse requires that exact key and
`supportsBufferReplacement()`. `Others` has no built-in viewer and does not participate
in tab replacement; explicit opens use the system application instead.
The controller owns add-before-remove workspace membership, exact-ID reentrancy guards,
rollback, closed-tab history and consistent current-buffer publication. Unowned candidates
must be closed through BufferService after checking all visible, hidden and detached owners.
A retained window ID does not imply an unchanged buffer: explicitly refresh current providers.

`ViewWindow2::replaceBuffer()` calls `prepareBufferReplacement()` before comment flushing or
Save/Discard/Cancel can pump events. Typst revokes pending insertion/image actions and closes its
image overlay here, even if replacement is later cancelled; the outgoing draft/history remain intact.
It then obtains a durable CommentService checkpoint and uses qualified base confirmation before
releasing outgoing resources. Refusal leaves the
old document/history attached and never falls through to another open strategy. Different-type
opens create successfully before closing the old tab; cancellation then leaves both tabs.
Never reload or clear a shared outgoing buffer merely to discard this view.

Release runs against the old buffer; bind runs after assigning the new handle into the stable
base member and advancing its generation. Reset document history (including load-time formatting
commands), selection, find and caret even for equal text/revision. Preserve native editors,
ordinary readers, tool/status widgets and user zoom/layout preferences. Late navigation, preview,
image and print callbacks must validate document generation, not just the retained QObject.
Incoming load failure hides/blanks unavailable content and rejects snapshots; it must never save
the outgoing document under the new identity.

Protected Markdown reader pages/profiles are authorization-bound: retire page before profile
when either identity is protected, without terminally destroying the retained native editor.
Web adapter reset clears pending actions/callbacks even while already not-ready. PDF replacement
flushes JS-debounced comment drafts before the durable gate, uses `setActiveFile()` for comments,
and clears document replay through `resetForNewDocument()` both on release and after the inert
navigation succeeds, immediately before re-registering the adapter. The second reset discards
outgoing WebChannel calls that recaptured replay during retirement; theme reload still replays
that PDF's own camera. Typst uses native `resetForNewDocument()` and calls `finishDocumentReset()` only
after installing the validated incoming project and source; its native compiler session survives.

Coverage: `test_viewarea_tab_reuse` uses production services, windows, real explorer gestures,
dialogs and separate test-mode session contexts; `test_configmgr2` covers preference persistence
and `test_pdfvieweradapter_viewer` covers new-document versus same-document replay.

#### Markdown-backed TODO planner

`TodoViewWindow` handles newable/searchable `TODO` files (`.todo`) and memory buffers with
`editorType="todo"`. Ordinary opens and same-tab replacements follow the configured default
open mode; explicit modes and an existing tab's mode remain authoritative. Tasks is the sole
visible surface; there is no raw Source mode or Tasks/Source switch. Printing and encrypted-note
support are not advertised or extended.
The view window has a minimal toolbar exposing only **Attachments** (hidden when unsupported) and
**Graph** (shared launcher; toolbar hidden on memory buffers where neither action is visible) and
uses a local FullWidth override regardless of the global Readable Width preference or maximum
width. The override survives resize, theme/config changes and same-tab replacement; task controls
and keyboard undo/redo remain available.
Every bound TODO buffer opts into `BufferService::forceAutoSave()`, overriding global None
and BackupFile policies for timer and focus-loss synchronization. The transient override
belongs to the buffer, survives split/focus changes, is applied again on tab replacement,
and is cleared when the buffer closes. File writes use the existing save queue; save-capable
memory buffers use their save callback. Read-only and unsavable buffers retain their guards.
Other editors and saved settings are unchanged; no configuration migration is needed.

One hidden, enabled, non-focusable `SimpleMarkdownEditor` constructed with
`SourcePolicy::Literal` owns the LF-normalized `QTextDocument` and its undo history. It is an
internal document engine, never a visible fallback. Its initial and refreshed configuration
already has the final literal policy; the window must not apply a second configuration pass.
`TodoEditor` renders `TodoListModel` / `TodoTaskModel`; `TodoViewWindowController` validates
and applies source commands without widgets or direct storage writes. Projected task notes use a
separate `SimpleMarkdownEditor` input with local undo disabled and source-history routing.
For ordinary file-backed TODOs, choose **Image** in the task-note toolbar or paste an image
or a single local image file. Confirming the dialog saves a copy in the TODO file's assets
folder and inserts a relative image link. Images share the folder with attachments but are not
added to the attachment list. Undo removes the link, not the file, so redo still works.
With Markdown image previews enabled, relative images inside the note directory preview in
place, including in Read mode. Remote images are never fetched automatically. Memory-only
and encrypted notes do not offer this file import or preview.
Its body font size follows the resolved `todoCreatedDate` details-label font (rounded to whole
points), including font changes and theme refreshes, through `setFontPointSize()`. The hidden
source engine is unaffected. No configuration migration is needed: no saved values change.
Task-note links forward `SimpleMarkdownEditor::linkActivated()` through `TodoEditor` to
`TodoViewWindow`, which opens registered/notebook targets via `getLinkOpenSettings()` (preview
window on `Ctrl+Click`, regular tab on context-menu **Open Link**) and guards external URL/file
confirmations against buffer replacement and invalidation. `TodoEditor::showTextMenu()` prepends
the note editor's **Open Link** / **Copy Link** actions while retaining TODO's source-history
Undo/Redo and stale-gesture guards; `TodoViewWindow::ownsWidget()` excludes `LinkPreviewOverlay`
chrome from host shortcut interception.
Typing coalesces by field until focus, selection, mode or another command ends the group.
The details panel has a right-aligned close icon, then completion/title/My Day/star, inline
steps, Add a step, due date and Markdown note, in that order. The note placeholder is
"Add note (markdown supported)". Task and step completion share the central list's circular
outline/checkmark drawing, but retain independent, reversible checkbox interaction and
accessibility. The circle stays unfilled when checked; the tick uses the same theme-resolved
foreground as its outline (including selected/disabled states), never the palette's highlight
fill/text pair. The theme accent supplies a visible keyboard focus ring. My Day is an icon-only
sun immediately left of the importance star in task rows and the details header, including RTL.
Its center is filled only for the displayed day's membership. Clicking retains the displayed
add/remove intent, but an addition uses the local date at execution, even before the minute timer.
The details mark is checkable, theme-aware and disabled in Read; its tooltip and
accessible name describe Add/Remove. There is no full-width My Day button.
Details use 12px outer margins and section gaps, padded title/step inputs and icon actions,
and a full-width due-date row with 12px padding. Quick-add uses a matching padded input;
control heights are minimums, not fixed text-clipping heights. The Markdown
long notes scroll inside the editor and long detail content scrolls in the existing outer pane.
The dynamic step layout enforces its minimum content size. `SessionConfig` owns the shared
`stateGeometry.todoEditor` preferred `listsWidth` and `detailsWidth` (260px and 320px by default).
Splitter drags persist through the normal session debounce; Tasks takes the remaining space.
Hidden Details retain their last width, including when Lists is resized while Details are closed.
Restore after visibility/reparenting changes and window resizes. Narrow layouts and temporary
minimum-size constraints must not overwrite preferences; closing an untouched editor must not
replace another editor's last saved drag. Existing editors keep their own layout; new editors
load the latest session values. Missing or nonpositive values use defaults, so no migration is needed.
Sidebar emoji retain the row clip but not the icon em-square clip, allowing fallback-font descenders.
Step rows have a 16px leading inset (mirrored in RTL);
the empty list hides that inset too, while Add a step stays at the panel margin.
Completed step titles use strikethrough, including on initial load and in Read mode. Completion
changes and undo/redo keep it in sync; only strikeout is overridden so theme fonts still inherit.
Step rows retain their input widgets through typing echoes;
structural changes retire old row callbacks. Each three-dot step menu offers completion toggle,
Delete, and Promote to Task only for incomplete steps. Promotion appends a fresh task to the same
list, transfers only the nonblank step title, and removes the step in one source/undo transaction;
parent selection, unrelated source and existing metadata survive. Blank titles reject unchanged.
Due-date menus use projection today for Today, Tomorrow (+1 day) and Next Week (+7 days), plus
Pick A Date and, when set, Remove Due Date. The calendar commits only on OK; menu actions and
picker acceptance reject stale source, selection, binding and read-only state. Task tags have no
native editing/filter controls or row badges; existing tag metadata remains lossless. The due
button uses the themed calendar icon and keeps icon/text together at the physical left edge,
including in RTL. The footer displays the immutable creation timestamp as a locale-formatted
local date; legacy tasks show "Creation date unknown" without backfilling metadata. Its trash
icon reuses task deletion's default-No confirmation and stale-gesture guards. The date wraps
rather than pushing the icon offscreen; no separator is drawn above the footer.
Task context menus group My Day, importance and completion toggles; Due Today, Due Tomorrow,
Due Next Week and Pick a Date; Go to List (search results only), Move Task to...; then Delete Task. Toggle labels
reflect the current task, with My Day membership determined by the projection's today. An offered
My Day add/remove keeps that intent across a date rollover; adding resolves the local date when triggered, not
when the menu opens. Date actions share the existing picker and source-history commands.
Lucide icons follow the theme; the trash icon uses the
error foreground rather than a literal color.
Go to List clears search/tag filters, reveals the owning list (including collapsed groups and
completed tasks), and selects the same task with its details open. It is also available in Read mode.
Move Task to and quick-add's Select List follow explorer order: Tasks, grouped lists (even
in collapsed groups), then root lists. Both use escaped, group-qualified names and stable
destination keys. Move omits the task's current list and is disabled without another destination
or in Read mode. There is no move dialog or move footer button; drag and Alt+Up/Down still
reorder in eligible list views, but Move Up/Down are no longer context-menu entries.
Ctrl+T toggles My Day, Ctrl+D toggles completion, and Delete uses the existing confirmation.
These keys are scoped to the task list and its context menu (including the move submenu), not
text inputs, the sidebar or modal dialogs. The task list consumes unavailable commands on empty
selection, the Completed header and Read mode. Popup actions retain real widget-scoped shortcuts;
a local popup handler dispatches them without registering editor/window-wide shortcuts or
allowing a competing parent binding to run. Menus close before shortcut-triggered dialogs.
Captured source/binding/selection/group guards apply to every menu action; mutations also require
writability. Formatting-only revisions remain admissible; no extra document-revision guard replaces
the source token.
The central list/smart-view heading uses 1.35 times the editor's current font size, with
24px leading/options icons and extra vertical spacing. Theme refresh derives that size
from the editor font rather than repeatedly enlarging the heading; task rows keep their existing
typography. The TODO editor has no zoom support: host zoom shortcuts and Ctrl-wheel do not resize
the planner or task-note text, and no zoom notification is shown. Fonts still follow theme/editor
configuration; ordinary scrolling is unchanged. Removed zoom state was transient, so no migration
is needed. The list-name field keeps typing local until Enter or focus loss, then applies one
source-history rename. Empty or whitespace-only input restores the last committed name without
changing source or undo history. Keyboard and text-menu Undo/Redo stay local while the name has
an uncommitted edit, then return to source history after completion. Text menus belong to their
input so opening one does not finish a name edit. The TODO host defers native-field history
shortcuts to the editor. Task titles, notes and steps retain their live-edit behavior.
Nonempty list descriptions appear as wrapped plain-text labels, capped at 104px so long text
cannot displace the tasks. Empty descriptions and non-list/filtered views hide the label.
**Edit Description** opens a `PlainTextEdit` dialog with local undo and OK/Cancel; only acceptance
applies one source-history command to the captured list. The dialog stays outside the TODO
widget ancestry so source shortcuts cannot intercept its input, and rejects stale source,
selection, read-only or destroyed-owner results. Existing description blocks are unchanged;
no document or configuration migration is needed.

`core/tododocument` uses public cmark AST/source APIs, never vtextedit private headers. Each
document-child H1 is a group and each H2 is a list; direct unordered checkbox items under an
H2 are tasks. ATX and Setext headings are accepted at both levels. One blockquote owns a list
description or task Markdown note; direct nested checkbox items are steps. Checklists,
headings and fences inside notes are not planner structure. Ordinary comments stay opaque;
unsupported root/body blocks and malformed owned metadata produce line-numbered diagnostics,
disable Tasks mutation and keep Tasks visible. Invalid source remains saveable unchanged;
repair it at its source and reload rather than silently rewriting or exposing a raw editor.

Ctrl+F and Find route to native current-file task search. Raw Replace/ReplaceAll is rejected
without source changes, and the raw Find-and-Replace toolbar action is not advertised.
File-open navigation uses an absolute UTF-16 cursor offset first, otherwise a zero-based search
match line, otherwise a zero-based explicit line. Lines are converted through the LF document's
block positions. A task range includes its steps, note and comments; other owned positions
select the containing list. Navigation switches to that real list, clears search/tag filters,
expands its group and Completed when needed, and selects/focuses the native row, including in Read.
Custom-group heading/comment hits select the organizational group control without changing the
task view, filters or collapse state, and clear task selection rather than invent a task hit.
Internal Default heading/comment hits focus its first root list, or the current view row when
empty, without exposing a group header. Organizational focus survives projection refreshes.
Invalid/unavailable source or positions with no owner leave the native selection unchanged.

Whole-line adjacent `todo`, `todo-group`, `todo-list` and `todo-item` comments contain per-owner
JSON. This unreleased format remains version 1, with no legacy H1-list grammar or conversion.
The version header is optional on input; structured changes add it. Group/list/task IDs share
one unique namespace. Owners without IDs get UUIDs on their first mutation, not on open/filter/save.
Runtime `id:` / `source:` / implicit `default:` keys are never serialized. Metadata writes preserve
unknown keys and escape `<`, `>` and `-` only
inside JSON string tokens; numeric signs/exponents remain JSON numbers. Source edits retain
untouched blocks, validate expected UTF-16 ranges and the live document revision, and reparse
the tentative result before one undo transaction. Formatting-only revisions do not replace
published task rows; source changes and foreign loads invalidate pending owner gestures.

`default:true` in group metadata identifies Default independently of its translated/edited title.
Default is an internal global owner, never a visible group. Its lists appear as unindented,
always-expanded root rows immediately after smart views, before all custom groups, regardless
of Default's physical source position or latent collapse state. An empty Default adds no row.
It has no group menu or drag handle; custom groups literally titled "Default" remain ordinary
groups. Task/list labels and accessibility omit the internal owner name, and that name does not
contribute to group-title search or counts. Group choices use **No group** with the existing
empty destination key. Projection does not rewrite or materialize source; no migration is needed.
Leading H2 lists without H1 belong to one implicit Default, excluding the file preamble. When a
command materializes that parent, insert its H1/metadata at the first leading H2, never EOF.
An absent Default is created at EOF when New List has no chosen group; empty-file quick-add
creates Default / Tasks / task atomically. Multiple default owners, including implicit plus
explicit, diagnose instead of merging. Header insertion precedes the group; parent identity
precedes a renamed list title, but list metadata follows that title even at unterminated EOF.

Groups own contiguous spans of the flat list snapshot; list `m_groupIndex` is snapshot-local.
Group ranges end at the next H1; list ranges end at the next H1/H2. Group/list moves preserve
owned blocks and remap synthetic child selections. Parent-group edits stay outside moved list
payloads. Keyboard List Up/Down stays inside its group; grouping commands change ownership.
Custom-group keyboard and drag reordering skip Default when choosing neighbors or detecting
boundary/adjacent no-ops, matching the visible custom-group order.
Group menus contain Rename, New List and Ungroup Lists. Ungroup Lists dissolves a custom group
into Default without deleting its lists/tasks; Default itself cannot be ungrouped. Group comments
move to Default's pre-list region, not into another list. Without Default, the dissolved group's
heading becomes a fresh Default in place. The command is one source transaction/undo step.
List menus contain Rename, Edit Description, Sort by, either Remove from Group (custom-group
lists) or Move List To Group (Default lists, submenu of all custom groups), Duplicate, Delete,
and (after a separator) Copy, Copy as Markdown, Copy as HTML, Export to Markdown and Export to HTML.
Copy puts plain text on the clipboard, with completion marks, indented notes and steps, and
completed tasks even when the Completed section is collapsed.
The move submenu is disabled when no custom group exists. The icon-only **More** button
uses the themed three-dot `menu.svg`, retains a More tooltip/accessibility label, and
opens the same menu. In smart or filtered views it offers Sort by plus the Copy/Export actions;
in the **Report** smart view (placed under Tasks, listing completed tasks for Today, Yesterday,
and Last 7 Days) it offers only the Copy/Export actions, whose Markdown/HTML headings include
`yyyy/M/d` date ranges (`# Report (start - end)`, `## Today (date)`, `## Yesterday (date)`,
`## Last 7 Days (start - end)` covering `[today-6, today-2]`, omitted when `today` is invalid;
`exportViewTitle()` and non-Report exports stay undated). Sorting and Copy/Export remain available
in Read mode while list mutations stay disabled.
**Sort by** offers an exclusive radio group: Manual, Importance, Due Date, Added to My Day,
Name and Creation Date, followed by a separator and an independent checkable **Sort by Completion
Date** option (checked by default). Exactly one radio choice is checked; reselecting it leaves the
order unchanged. Manual restores source order and permits dragging in an unfiltered editable list
(completed tasks cannot be drag/keyboard-reordered while **Sort by Completion Date** is checked).
Importance puts marked tasks first; Due Date is earliest-first; Added to My Day, Creation Date and
Completion Date are newest-first; Name compares raw titles case-insensitively. Missing dates sort
last and ties retain source order, separately within active/completed tasks. When **Sort by
Completion Date** is checked, the completed section sorts exclusively by `completedAt` newest-first
and ignores the selected **Sort by** order; when unchecked, completed tasks follow **Sort by**.
`EditorConfig::getTodoEditorConfig()` owns both global preferences in `vnotex.json` at
`editor.todoEditor.sortOrder` and `editor.todoEditor.sortCompletedByCompletionDate` (default
`true`), shared by all TODO lists and smart/filtered views. Stable `sortOrder` values are `manual`,
`importance`, `dueDate`, `title`, `addedToMyDay` and `creationDate`. Missing or invalid values use
Manual / `true`. These optional preferences need no migration; there were no previously saved sort
settings to override. Explicit Manual and unchecked `false` survive restart.
Menu choices persist through the normal main-config debounce/shutdown flush, including in Read
mode, without changing TODO source, modified state or undo history. `mainConfigChanged` applies
the preferences immediately to open TODO editors; binding and source refresh restore them after
controller resets. A sidebar list-menu choice still targets that list and clears filters; the
three-dot menu preserves smart/filtered views.

Tasks may carry immutable `todo-item.createdAt` metadata and optional `todo-item.completedAt`
metadata: ISO timestamps with `T`, seconds, optional 1–3 fractional digits, and an explicit `Z` or
numeric offset. New tasks write `createdAt` (and `completedAt` if created checked) in UTC with
milliseconds; checking a task writes `completedAt` and unchecking removes it. Legacy tasks without
them remain unknown; opening, sorting, editing or moving them does not backfill guessed timestamps.
Existing timestamp strings survive unrelated edits. These optional version-1 fields require no
document/config migration.
Duplicate inserts a copy beside its source, retaining descriptions, notes, steps, completion,
due/My Day/tag fields, comments and unknown metadata, but assigning fresh list/task IDs and one
new creation timestamp to all copied tasks. It expands/selects the copy and is one undo step.
Nonempty list deletion still asks confirmation; there is no destructive group-delete action.

The unassigned **Add list icon** state uses Lucide's `face_slightly_smiling_plus.svg`,
recolored through `IconUtils` for normal and disabled states. Assigned emoji replace this glyph.
The title-leading **Add list icon** / **Change list icon** button embeds m3's public
`EmojiLineEdit` (`<m3/qt/emoji_line_edit.h>`), sharing the mind-map emoji catalog, categories,
search and keyboard navigation. Only a confirmed catalog choice changes the list; search text
and cancellation never do. **Remove icon** clears the assignment. The optional version-1
`todo-list` metadata `icon` is a string; empty/absent is unassigned, and clearing removes the key.
`setListIcon()` preserves unknown metadata and assigns missing owner IDs in one source/undo
transaction; no-op changes do not materialize IDs. `IconRole` exposes the glyph only for real
lists. Assigned glyphs replace the generic sidebar list icon and lead the content title, remaining
visible in Read mode with the title button disabled. Picker results must pass the existing
source/generation/writability gesture check and still target the selected real list. Duplicate,
move, save and reload retain the metadata. This optional document field needs no config or
existing-document migration; unassigned lists keep their previous sidebar rendering.

The sidebar accepts same-model Move drags for real groups/lists, never smart views, in both
wide and overlay modes. Lists drop on a custom group to append, on/before a list to insert in
that list's owner, or on empty viewport space to become root lists (creating Default if needed).
The gap before the first custom group also returns a list to the trailing root-list block;
a gap before a later custom group appends to the preceding visible custom group, never a hidden
source neighbor. The model admits group reordering at gaps before custom headers, before the
first root list, or at the viewport end; groups never nest among root lists or children. The view
also accepts group drags over entire custom headers: the upper half maps to the gap before that group, the lower half to the gap after all
its children, before any trailing root lists. A themed insertion line marks that whole-group
boundary, including when collapsed; list-on-header drops still append to the group. A gap before a hidden custom child still refers
to that actual child. Successful moves reveal the destination group. Sidebar dragging is independent
of task search/sort/smart-view projection. Model UUID, snapshot epoch, revision and writable-source
admission reject foreign/stale/read-only drags; unchanged source after formatting retains published
intents. No-op drops add no identities or undo history. Controllers own all source mutations.
`TodoListView` uses model-admitted DragDrop and `QAbstractItemView::dropEvent`, bypassing
`QListView`'s adjacent/end-row move shortcut: the last row dropped on the viewport may still change
its group. Its drag lifecycle never asks Qt to remove source rows after the controller's move.

Organizational group selection and collapsed keys live only in `TodoProjection`, not config.
The model retains all list and custom-group rows; the sidebar hides only collapsed custom
children. The same sidebar at every width places search above icon-leading smart views,
a separator, custom groups and their indented lists, then root lists; nonzero incomplete counts
occupy trailing badges on list and smart-view rows. This ordering is projection-only, preserving
source order and requiring no document or configuration migration. Custom groups use the notebook
explorer's `TreeChildCountDelegate` renderer for their child-list count beside the chevron, with title
clearance mirrored in RTL. Zero counts are hidden; expansion and task filters do not change
the cached list count. `groupAt()` still resolves a root list's internal Default owner, while
its presentation `GroupIdRole` / `GroupTitleRole` are empty and `rowForGroup(Default)` is absent.
New List and the accessible icon-only New Group control stay below the scrolling list. New Group
uses `new_group.svg`: the group-row outline with an upper-right plus, recolored by `IconUtils`
for normal and disabled states. Single click selects and toggles a group row, including its
chevron; a double click toggles only once. Group rows use a pointing-hand cursor; list rows,
smart views, empty space and leaving the viewport restore the inherited cursor. Layout changes
and scrolling refresh stationary hover. Child-list double clicks never toggle their parent.
Keyboard Enter/Space and Left/Right expansion remain available, including in Read mode;
expansion and reordering are no longer separate context-menu actions.
Group actions use the row context menu at every width, including for empty groups. Collapse and
group selection do not change task projection/history or invalidate task drags; group-title
search ignores collapse state. New Group/New List use post-commit output keys, never a guessed
last list. Sidebar presentation is transient; the new commands reuse the existing source schema.
No document or config migration is needed.

**Archive Completed Tasks** is the icon-only `file_archive.svg` control immediately after
New Group (Lucide file-archive, recolored by `IconUtils`). A default-No confirmation applies to
all completed root tasks in the file, independent of filters, selection or collapsed rows.
Completed steps alone do not qualify; moved tasks retain their notes, steps, IDs and opaque
metadata. The sibling `name.archived.todo` receives a nonconflicting suffix when needed and
copies only the containing groups/lists, including their descriptions and metadata. Referenced
attachments and images are copied to the new file's own assets folder and the archived links
point there. Shared files stay with both notes. The original copies remain available for Undo
until the last view closes. Only unchanged, unreferenced originals with intact archive copies
are then removed. Older archives that link back to the original folder still protect those files.
Source edits remove only the completed task spans: every group/list remains, even if empty.
The control requires a writable file-backed document with completed tasks; memory-only TODOs
have no sibling location. Bundled/raw notebooks and standalone files are supported.
The controller admits only its active writer, saves/drains the original, then holds a sync
maintenance lease while the service writes the archive before removing/saving source tasks.
The window supplies codec-only encoding with its detected line ending; source removal offsets
always refer to the LF editor snapshot, never encoded bytes. Creation/hook/stale-owner failure
leaves source tasks intact. A failed final source save retains the archive and reports an
incomplete move. There is no cross-file atomicity claim; undo restores tasks in the source but
does not delete the archive. No document/config migration or global preference change is needed.

My Day is explicit `myDay == today`, independent of due dates. Important and Planned are
current-file projections; search and exact-tag filters compose across this file and ignore
owned comment JSON. Normal notebook content search still reads raw `.todo` source, including
metadata. Sort/filter/Completed expansion never reorder or dirty source. The visible window
refreshes today's date on activation and each minute, without reminders or persisted UI state.
Passive rollover never rewrites historical My Day dates or changes task completion. Editor
marks, Ctrl+T and context menus use `TodoViewWindowController::setTaskInMyDay()` and refresh
the projection after committing the captured intent. Unfiltered My Day quick-add captures its
draft and destination, then refreshes to its execution date before insertion so the new task
remains visible and selected. Explicit date fields in `addTask()` / `updateTask()` stay literal.
Quick-add places icon-only Select List and Add Due Date buttons after the task input (no Add button;
Enter submits), with the effective list/date in their tooltips. Their menus change only the draft; the calendar
requires OK. A chosen date applies in every view; unfiltered Planned defaults to today (without leaking that default into other views, and refreshes to the execution date on submit).
All Tasks, Report and search/tag results hide the entire quick-add row and reject submission.
An explicit destination applies only in the view where it was chosen. Switching lists or smart
views resets the target to the open real list or, for smart views, the default Tasks list.
Draft text and due date survive view changes. Filtering within a view and failed adds preserve
the entire draft; a successful add or buffer replacement clears it.
The built-in Tasks entry shows only that list and its
incomplete count; its backing list is omitted from ordinary sidebar rows. My Day, Important,
Planned and search remain cross-list, as does the sticker's calendar date projection.
Adding or moving a task to Tasks creates its backing list if needed, in the same undo step. Its optional
`todo-list.default:true` marker survives rename/move but not duplication. Only that marker identifies
default storage: an ordinary user-created list named Tasks is never adopted or hidden by its title.
Source navigation to default storage selects the built-in Tasks entry. Group badges, collapse and
list reordering follow visible children rather than the hidden backing list. Opening a file never
rewrites it.
No saved configuration changes or migration are needed. The My Day mark's tooltip and accessible
description retain the stored date even when it is not today, before a user replaces it. Step
rows fit the 320px details pane without outer horizontal scrolling.
Below 840 logical pixels, a top-leading icon-only Lists toggle uses Lucide's `list_tree.svg`
and opens the existing sidebar over the task area without resizing it. Its tooltip and accessible
name remain "Show lists and search"; the icon follows theme changes and the checked/open state.
Search, smart views, groups, lists and creation controls stay together;
there are no separate compact-navigation combos. List selection, Escape, another Lists click,
or a click/focus outside the panel dismisses it; owned menus/dialogs remain interactive.
Ctrl+F first leaves narrow details, then opens and focuses sidebar search; Enter exposes the
filtered tasks. Escape leaves active search IME composition to the input. Hiding/rebinding the
editor clears the overlay, and widening docks the same sidebar again. The overlay follows the
splitter's leading edge in RTL. Sidebar and list backgrounds use normal widget/theme styling,
without a sidebar-specific palette or background stylesheet. Auto-fill keeps the Native overlay
opaque without selecting a custom color.
Task details use a stacked page at narrow widths; the same close icon returns to tasks.
Clicking the body of the task whose details are already open closes them while retaining selection
and any search query, including in Search results. Clicking another task switches details, and
clicking a closed task reopens them. Return/Enter always opens and focuses details. Row controls
do not toggle details. This is transient editor state;
no document or configuration migration is needed.
Task rows omit the redundant group/list location in a specific unfiltered list, including sorted
and Read views. Smart, search and tag-filter views retain it because they can span lists. Due dates,
steps and note indicators remain in the secondary line. My Day dates appear there only for the
projection's current-day membership, matching the sun; expired dates remain stored and available in
tooltips and details. Without any remaining details the title is vertically centered.
The task pane uses 16px side/top insets and 12px section gaps.
Rows have a 56px minimum height (growing for two font-height lines), 16px icon insets and a
14px icon-to-text gap; the title/metadata block is vertically centered with a 4px line gap.
Painting and hit testing share completion/star rectangles. Rounded selection/hover fills have
4px vertical separation; the Completed header keeps its separate mirrored geometry and a
44px minimum height. Rows fit the viewport and elide text rather than forcing horizontal scrolling.
The Completed section shows its count in a trailing `TreeChildCountDelegate` badge instead of
parenthesized title text. Its chevron, title and badge mirror in RTL; accessible text and tooltips
retain the count. Single click, Enter and Space toggle only the completed row range, leaving Qt's
current/selected separator and task-view focus intact. The controller does not rebuild the sidebar
or restore a remembered task on this toggle. Explicit Back/source navigation can still reveal and
select its requested task. The separator alone uses `Qt::PointingHandCursor`; task rows, empty space
and leaving the viewport restore the inherited cursor, including after scrolling or filtering.
`TodoTaskModel` retains sorted completed descriptors while collapsed, but index/item/key/drop lookup
exposes only visible rows. Insert/remove notifications keep active/separator persistent indexes;
removed completed indexes stay invalid. A separate drag generation rejects MIME captured before a
toggle without invalidating the surviving indexes. No document or configuration migration is needed.
Custom task painting retains the theme's active list selection fill when focus leaves
the window; Native's inactive alternate-base can backfill to black. Keep the theme's
foreground when its WCAG contrast against the opaque fill is at least 4.5; otherwise
use the higher-contrast black/white foreground. Cache this pair on theme changes and
share it between active and inactive rows.
Secondary text uses the existing muted palette token, not the OS `HighlightedText` color.
Like the sidebar, task hover uses a translucent foreground tint and keyboard focus has an inset
outline. The Completed header retains native style painting. No fixed background color is added.
The sidebar paints its own rounded selection with the theme's active list-item foreground and
background pair, retaining it when focus moves to tasks. Hover uses a translucent foreground
tint; do not use Native's inactive/hover alternate-base tokens here, since an alpha-zero system
color can resolve to opaque black through palette backfill. Cached colors/icons refresh on
theme changes; title elision reserves room for badges/chevrons and mirrors geometry in RTL.

Source saves use BufferService and the existing save queue. Foreign buffer revisions
reject the captured gesture before reloading; autosave notifications alone do not establish
that an inactive view loaded the new source. The window registers a binding-scoped opaque writer
token and uses BufferService's actual publication/queue-owner facts, never text-equality or
observational snapshot history, to recognize its own writes. Own pending saves retain newer local
edits/undo; a foreign pending writer blocks capture/mutation until a generation-guarded completion
wake can load the final source. An already-active stale Save rejects and schedules that refresh,
without needing a new focus-gain event. See the
[service publication contract](../core/services/AGENTS.md#snapshot-provenance-and-ordinary-manual-saves).

A matching core revision alone is insufficient for memory buffers: also retain the last
accepted publication token. Own zero-delta writes update that token without clearing newer
edits; a foreign token change (including token zero) requires a real source load and history
reset, even when the bytes did not change.

Snapshots return original decoded text only when
the current normalized text still equals it; otherwise serialize to the detected file ending,
independently of the modified flag. Uniform LF/CRLF and EOF survive edits; mixed endings follow
the text editor's normalization convention. Actual loads/rebinding clear undo, not mode switches.

Coverage: `test_tododocument`, `test_todoviewwindowcontroller` and native `test_todoviewwindow`.

#### Native Typst editor

`TypstViewWindow` hosts one `vte::VTypstEditor` and borrows its `VTextEditor` for source
helpers. `.typst` is a newable/searchable plaintext registry type; `.typ` is not claimed.
Legacy nonempty registries gain Typst without stealing suffixes or changing saved rows.
Registry-local `schemaVersion` preserves deliberate deletions after migration; the Qt
wrapper and encryption allowlists remain unchanged.

Ordinary opens and same-tab replacements follow the configured default open mode. In Edit,
both Live Preview and In-Place Preview start enabled.
Explicit Quick Access Read/Edit and restored/last-closed modes remain authoritative;
ordinary activation preserves the tab's presentation. Use the common Markdown-style
Read/Edit toolbar action, including Save-and-Read and Discard behavior. Its Edit-only
Menu actions independently toggle Live Preview and In-Place Preview; either, both, or
neither can be enabled. The native editor owns these runtime preferences and retains
them across Read; only the existing host Read/Edit mode is persisted. Read always shows
PDF-only, regardless of the stored Edit preferences, without replacing the buffer's
writer/save lifecycle. The AlternateViewMode shortcut toggles Live Preview via the common
action helper. Find uses source in Edit and native PDF search in Read; source-only options
are saved/restored locally with `FindAndReplaceWidget2::setFindOptions()`.

Session restoration uses the shared source-line cursor metadata and `FileOpenSettings`, like
Markdown. Native preview layout must keep that restored caret visible; fresh opens start at
the top, not at an anchor retained from the empty document. Do not add host scroll timers.
`test_viewarea_tab_reuse::typstSessionPosition` covers a new session context with either tab policy.

Like Markdown, the editor status bar collapses in Read and returns in Edit. Transient
messages temporarily expand it in Read, then collapse it again on timeout.

Compiler diagnostics stay in the native bottom panel, without a duplicate compile-message
column in the host status bar. With Live Preview enabled, source caret movement reveals the
mapped PDF location automatically; VNote exposes no separate manual navigation action.
The main Menu has no manual compilation or publication commands. Source edits drive native
compilation; pending PDF updates held by a selection publish when that selection is cleared.

The canonical containing directory is the project boundary and the actual basename is
the main/active file. Imports use saved files under that tree; only the current source is
an unsaved overlay. Set `TypstEditorConfig::m_runtime` from the application-owned
`vte::TypstRuntime` in ServiceLocator before constructing the native widget. The runtime
outlives the windows and drains after accepted-close image scans. No executable lookup or
fallback remains; the shared library is a required loader dependency. Downloads stay disabled.
Missing/stopped runtime still permits source editing and saving; failed source reads instead
disable mutations and reject save snapshots.

Use inherited focus/save/reload/close and BufferService, never per-keystroke buffer writes
or QFile saves. Retarget project/active identity and remove the obsolete overlay without
reloading text. Theme changes go through the composite `setConfig()`, preserving source
history and PDF zoom. The right-side toolbar Menu's **Theme Style in Preview** action is
checkable in both Edit and Read. It defaults on per view, retains its choice through mode,
theme and editor-config changes, and is not persisted or exposed in Settings. Other Typst
views are independent. Pass the action's checked state to
`TypstEditorConfig::m_enableThemeStyleInPreview` on every config refresh, and set
`m_previewForeground` from `base#content#fg`. The native compiler applies page/text color
defaults only for previews; explicit document styles win and export colors remain unchanged.
Set `TypstEditorConfig::m_pdfBackground` from `ThemeService::getBaseBackground()`, matching
the PDF view's outer canvas in Edit and Read. The default preview page fill instead follows
`text-editor.theme`'s `typst-editor-styles.Text.background-color`, inheriting
`editor-styles.Text.background-color` when omitted, just like the source editor.
Turning the option off restores native Typst page/text colors without changing the canvas.
The native pane paints the canvas color directly:
QSS can override widget palettes, so a `QPalette::Dark` override is not sufficient.

The resolved `text-editor.theme` also supports `typst-editor-styles.Text`. Native code merges
it over the source editor's base Text style without mutating shared themes. Its explicit
`font-family` list and positive integer `font-size` (points) also supply default typography
for PDF/in-place previews and native compiler exports; authored document styles win.
Omitted font properties preserve native Typst output defaults. Source zoom and **Theme Style
in Preview** affect neither these font defaults nor exported typography. See
[`vtextedit`'s font contract](../../libs/vtextedit/AGENTS.md#typst-text-theme-defaults).
Bundled VNote themes set these two font properties to match their own
`markdown-editor-styles.Text`; keep the defaults aligned when updating a bundled theme.
These are initial values, not a live reference: custom Typst font overrides remain independent.

Publish compiled heading metadata in order, including repeated/generated/imported/deep
headings, with no producer-side gap fillers or Markdown parsing. The shared outline model
may display its own gap rows while preserving producer indices. Disable reorder and
automatic section numbering. `TypstViewWindowController` owns canonical source containment
and one-shot generation-bound external-link consent; the view owns guarded modal UI.
Destroy the compiler widget only after close is accepted. Printing is not exposed.

The Typst Edit toolbar follows Markdown's grouping: Undo/Redo, headings and emphasis,
lists, code, math, quote, Link, Image and Table. Markdown task lists and comments are not
available in Typst. Table dimensions count body rows in addition to the header;
the picker and dialog both target the source that opened them. Link and Image insertion
stay on the toolbar, not in the source context menu. Preview local-file
links use `BufferService::openBuffer()` for both indexed notes and unindexed/standalone files,
preserving the decoded fragment. `ViewAreaController` owns editor selection, configured external
program associations and unsupported-type fallback; the Typst controller must not launch local
files directly or fall back to the desktop after a cancelled/failed buffer open. HTTP(S), FTP and
mailto links retain generation-bound external-link confirmation.

With no source selection, **Read** saves first when supported, and the hit target supplies
resource, heading or rendered-preview actions. Writable source offers **Insert Snippet**
with or without a selection and **Paste as Plain Text** beside Paste for clipboard text.
On plain PDF background or text in Read, **Edit** returns to source and **Export** targets
the current file. Neither command displaces a selection, link or image menu. **Copy In-Place
Preview** copies rendered output, not the original image.

Source, in-place cards, and the PDF preview augment their native menus with **View Image**,
**Copy Image**, project-backed **Copy Image Address**, and safe writable-source **Resize Image**.
Links offer **Open Link** and URI **Copy Link**; internal page destinations have no fabricated
URI. The native compiler owns resource identity, evaluated ranges and resize plans; never
parse Typst with host regexes or use a page crop as the original image. Resize preserves other
arguments/comments and commits one native Undo step. Viewing/copying also works in Read and
read-only notes, without source edits, asset writes, or network acquisition.

**Open Link** is queued on the owning `TypstViewWindow`, not on the temporary menu.
Let the context menu unwind before external-link consent enters a native modal loop;
otherwise Cocoa can lose the menu's exit interruption while starting its alert. Recheck
the captured resource generation and context at dispatch. Menu deletion must not cancel
an admitted link, but edit, retarget, close and owner destruction must revoke it. Other
resource actions retain direct admission; controller confirmation remains synchronous.

The shared `ImageViewer::Mode::Overlay` covers the composite editor and supports fit, zoom,
pan, Escape, Close, and backdrop dismissal. Plain preview-image double-click opens it; linked
images retain link navigation. Restore focus only on explicit dismissal, preserve the source
and PDF camera, and disable insertion while viewing. Decode bounded retained image bytes
through the controller. A GIF clipboard file reference is allowed only if its current bytes
still match the captured image; otherwise retain encoded GIF MIME alongside decoded pixels.

Source/lifecycle changes revoke menus, pending image replies and overlays. Captured native
contexts plus host generation and buffer identity must remain valid through modal/asynchronous
callbacks. `NativeInteraction` is the sole owner of deferred composite retirement, shared by
insertion and resource menus/actions: never delete the borrowed source editor independently.
Keep menus parented to the native editor for logical focus, and defer retired-composite deletion
until owned menus/modals and callbacks have unwound. Native GUI coverage lives in
`test_typstviewwindow_insertion` (`resource*`) and `test_typsteditor`.

#### Detached-window presentation

`ViewArea2::hostWorkspaceInDetachedWindow()` creates a hidden host. Show it only after
`moveViewWindowToDetached()` has attached and selected the existing view, or after
`openBuffer()` has admitted its first live view. Showing the empty host can paint a
blank native frame before the themed content. Keep failed creation hidden, preserve
background selection, and leave focused activation on the existing paths. The first-show
content contract is covered by `test_viewarea_tab_reuse::detachedWindowFirstShow`.

The detached corner places **Attach to Main Window** (Lucide `picture-in-picture`)
to the right of **Stay on Top**, using the same active/inactive icon palette. Its
`ViewSplit2::attachToMainWindowRequested` signal routes through `ViewArea2`'s existing
reattachment operation: append every live view in tab order to the selected ordinary
main split, preserving unsaved edits and undo, then retire the detached host. Clear
the active preview command target before resolving the main split; a preview overlay
must never receive these tabs. Hide the retiring pinned host before revealing and
activating the main window, clearing only its minimized state.

#### Detached-window close

Closing a detached title bar (including Alt+F4) closes its hosted tabs in tab order
through `ViewAreaController::closeViewWindow(id, false)`, not by reattaching them.
Save/Discard/Cancel, close hooks and buffer cleanup follow normal tab closure. The
first cancellation stops the sequence: earlier tabs stay closed, while the cancelled
and unprocessed tabs remain visible in the same detached window.

`DetachedWindow` ignores the native close event and emits an owner-mediated
`closeRequested`; its transient reentrancy guard resets after cancellation. Keep
`QPointer` lifetime guards across modal prompts and snapshot IDs, not raw view pointers.
Final-tab cleanup belongs to `ViewArea2::closeViewWindow`, including deferred encrypted
view destruction; an empty host-close snapshot must not eagerly delete its workspace.
Application quit remains separate: reattach all detached tabs before session save and
the quit-specific buffer-close path.

#### Image viewers

`ImageViewWindow` is a read-only `ViewWindow2`: it decodes the first oriented frame directly
from the protected-validated borrowed buffer bytes, never from text or a separately opened
file. Image MIME inference applies only after the saved suffix registry returns `Others`;
explicit mappings (including standalone SVG as Text) and external programs keep precedence.
Decoder failure clears the previous image and disables all camera controls until a good reload.

`FileTypeCoreService` exposes an application-level **Image** built-in when the saved registry
has none. Installed Qt decoder aliases supply its suffixes, excluding existing assignments.
List/name/suffix lookups agree and never write configuration; Settings → File Associations
persists the row only on Apply. A saved Image row, including empty/custom suffixes and display
metadata, remains authoritative. Image is never newable or searchable. Unassociated image MIME
files still use the viewer even when their decoder is unavailable, producing its explicit error.

`ImageViewer` owns the native camera shared by `ImageViewWindow` and the mind-map image overlay.
Mind-map plain left double-click activates only decoded images, including in read-only maps;
placeholders, resize handles and modified/group gestures never open the overlay. The m3 activation
signal carries an implicitly shared pixel snapshot, not a resource URL: the host must not fetch
or decode again. The overlay is a child covering the editor, never a separate window. It follows
editor resizes and uses a 90%-opaque theme backdrop. Camera controls sit at the top right,
immediately left of Close. Escape, Close or a backdrop click dismiss it; image clicks and
pans do not. Explicit dismissal restores the previous focus. Tab stays within the controls;
editing shortcuts and Ctrl+wheel never reach the covered map. Claim native QWindow keys as well
as widget keys so the first Escape closes the image, not Presentation Mode.

Tab hide, disable, reload, buffer replacement and protected locking destroy the overlay.
Viewing never changes map history, content or zoom; protected revocation destroys the decoded
pixels synchronously before cache refresh. Overlay transparency overrides only its own surfaces,
not toolbars or native image tabs, and follows live theme changes.

Mind-map image right-clicks use m3's borrowed `nodeImageContextMenuRequested` menu, not
canvas event filters. **View Image** and **Copy Image** consume `cachedImage()` pixels without
refetching; **Copy Image Address** copies the exact authored source, including relative paths
and data URIs. Pending/unavailable images disable pixel actions but retain address copying
and writable size editing. **Resize Image** uses the shared `ImageSizeDialog` and one native
undoable image-metadata update; empty dimensions restore automatic sizing. Read-only maps
retain view/copy actions. Bind actions to the clicked node and generation, never later selection.
Menus and resize dialogs revoke on content/read-only changes and overlay lifecycle teardown;
callbacks must not retain decoded protected images or use the editor after clipboard helpers
that can pump events. Coverage: `test_mindmapeditor` and m3's `images` case.

Native tabs and the mind-map/Markdown popups share centered, non-upscaling Fit/Reset,
1.25× zoom steps, manual bounds `[min(0.05, fit), 16]`, and bounded left-button panning.
Only fit mode refits on resize; manual mode preserves scale and the image-space center.
Camera changes never dirty the buffer and are not persisted. Overlay controls stay outside
image transforms. Qt's optimized viewport scrolling also moves child widgets: the native
view explicitly restores the toolbar position after scrolling. Keep its 32×32 hit targets,
4px spacing (including the gap before Close), and explicit theme-icon refresh. Native overlays
anchor Close 12px from the top/right; embedded image tabs retain the 12px bottom/right inset.

The Markdown popup uses intrinsic dimensions and generation-scoped image handlers; close, replacement,
and protected-SVG authorization callbacks cannot revive an obsolete image. Keep the existing
`protectedImageUrl()` path and safe no-op setup when exported HTML lacks modal markup.
Web labels come from `WebUtils::translationScript()`, not note HTML or inline event attributes.

Markdown **View Image** context actions in Read and Edit use this same web popup, never the
system application. Read uses the already-authorized media URL; protected Edit reads through
`readProtectedImage()` and retains the validated passive MIME/bytes, including animation.
Ordinary relative/local, remote and data image URLs retain their normal resource policy.

Image requests do not rerender the note just to display a resolved URL. Pending live-preview
updates are deferred until normal popup close or a still-live tab is shown/re-enabled; teardown
must not restart the preview timer. EditPreview keeps its current split and draft/undo history.

Native-requested overlays stay invisible until the image/error is ready. Visible pages await
image decoding; hidden Qt WebEngine pages cannot settle `decode()` until shown, so a loaded
image with valid intrinsic dimensions uses synchronous first-paint decoding instead. EditOnly
supplies a final CSS viewport hint (including page zoom) and fits before revealing the existing
preview. Pre-open resizes retain that hint; the native-open acknowledgement permits correction
against the actual viewport. Never expose an unfitted image when both viewport sizes are zero.
Hide the editor before showing the preview to avoid an intermediate half-width split; restore
its exact visibility, sizes and focus afterward, without reparenting or changing editing mode.

Adapter request IDs survive resets; deferred requests wait for channel readiness and queued
rendering. Bind through both channel-first and ready-first initialization paths. Close, Escape,
tab hide, theme/config reload and protected locking cancel stale requests before restoring or
replacing the view. Render image rebinding must not discard an unopened request, and stale
decode/acknowledgement callbacks must not publish it.

#### Native Markdown HTML handoff

Reader, EditPreview and WebEngine export use native cmark HTML, not a JavaScript Markdown
parser. Read captures buffer source without constructing an editor. EditPreview uses the live
draft's canonical UTF-8 snapshot and exact-current immutable editor tree when available; join
an already scheduled full parse, otherwise parse directly without editor projections.

`MarkdownViewerAdapter::setRenderedHtml()` publishes a fragment plus an opaque producer token
into the existing page shell. `DocumentRenderer` sanitizes and installs it, discovers code nodes,
and starts the native `codehighlight` worker alongside math/diagram workers. Code tokens use
generated KSyntax CSS, never a bundled `highlight.css`. Keep ordinary XSS policy and protected
inert-DOM/resource restrictions: native HTML is not trusted HTML. Emoji shortcodes stay literal;
existing cmark syntax, including wikilinks, is enabled in reader and export.
Protected notes retain the established fixed profile: HTML/linkify on, soft newlines unless the
source requests a hard break. Ordinary HTML/linkify/auto-break preferences do not override it;
the protected editor snapshot and reader use the same effective grammar.

With ordinary XSS protection enabled, js-xss filters tags, attributes and CSS before
`DocumentRenderer::sanitizeFragment()` parses its output into an inert template. Validate
browser-decoded `href`, `src`, `cite` and `poster` with the browser URL parser; remove invalid
or active URLs before connecting the fragment. Only `img[src]` accepts the existing passive
image data types. Keep allowed relative/file/custom URLs as authored, not resolved absolute
URLs. Install the checked nodes directly: never validate raw entity spellings or serialize
and reparse between validation and installation. The intermediate js-xss string is not safe
for live insertion. This is XSS protection, not a ban on ordinary remote images or CSS URLs.
Qt WebEngine URL/activation regressions live in `tests/widgets/test_markdownviewer_js.cpp`.

Enhancement rounds are serialized; only the latest pending fragment survives, including empty
HTML. Completion, task clicks, protected image replies and DOM extraction are generation-scoped.
Task writes additionally verify the authoritative source revision. Superseded or unready DOM
extraction returns unavailable, never a successful empty document. Eviction drops retained
native snapshots and cancels admission without changing source, undo or save state.

Retained buffer replacement keeps the same bounded native controller and its reference to the
stable base buffer member. Suspend/invalidate before releasing the old document; install the
incoming source/profile/mode, clear rebinding, then resume admission and explicitly render
Read/EditPreview. EditOnly does not request HTML. Native source/results and delayed actions also
check the base buffer generation, including identical-text replacements. Adapter resets always
retire pending HTML actions; reset epochs suppress stale side effects without stranding the
latest reentrant fragment. Guard external signal delivery with object lifetime checks.
Use loadingChanged status to distinguish failed navigation from an intentionally stopped old
load: an outgoing stop must not clear incoming page state or force it into EditOnly.

Source fenced-code highlighting uses native KSyntax, not the web code-highlighter backend;
web math highlighting and graph/math previews remain separate assistance jobs. After accepted
close, config/theme/mode notifications must not access deleted helpers or reopen admission.
The export page must inject the mandatory job bridge before configured scripts and its providers
after the workers, matching the reader even when persisted resource lists omit those scripts.

AST reuse removes render-side parsing, not DOM/layout or enhancement work. HTML bridge payloads
can exceed the Markdown input. Measure first paint and full completion separately; conversion
microbenchmarks are not end-to-end speedups. Existing image-maintenance scans and synchronous
editor layout/projection work are outside the native HTML job and can still dominate latency.

`MarkdownViewerAdapter` admits isolated Typst math and markup through the application-owned VTextEdit
runtime, never a per-view compiler process. `reader:<documentGeneration>` requests require
the current reader token; `preview:<editorScope>` requests are independent of reader content.
One native facade flight plus 32 waiting requests and 2 MiB queued UTF-8 bound admission.
Duplicate IDs cannot replace another completion owner. Scope cancellation retires ownership
before signals; the cancelled facade flight drains before another queue entry starts.
Document replacement retires readers only; reset, protected transition and destruction retire
all work. Missing/revoked authorization and unavailable runtimes fail explicitly. Canonical web
`#RRGGBBAA` is parsed by channel, not QColor's ARGB parser. Gate: `test_markdownwebjobs::typstAdapterBoundary`.

The Math renderer setting selects KaTeX (default), MathJax or Typst globally. Typst uses
Typst math within the existing dollar delimiters and mathjax fences; failures keep source
and diagnostics without LaTeX fallback. Protected notes honor Typst; other preferences use
bundled KaTeX, never external MathJax. Reader SVGs use
intrinsic em geometry and a top-relative baseline; previews pin pixels before the existing
SVG-to-PNG path. Ordinary HTML keeps self-contained SVG; raster exports and cross-copy retain
alignment. Existing protected export and clipboard restrictions are unchanged.

Fenced `typst` blocks always compile full Typst markup, independently of the Math renderer
preference. Each fence is self-contained, with compact transparent page defaults; authored page
settings and all pages are preserved in one merged SVG. The native `TypstFragmentRenderer` shares
one queue/lifecycle across math and markup. Files/packages/images remain unavailable; link
annotations become inert without dropping visible text. Failed blocks retain code and diagnostics.

The mandatory `typst.js` worker owns native transport/SVG normalization and a sequential block
pass; MathRenderer looks it up lazily for native math. Load it after configured dependencies and
before job providers in readers and exporters, including old resource lists. Protected templates
bundle it under the existing nonce/resource policy. `PreviewHelper::Typst` belongs to code-block
previews, not the math toggle. Scope release cancels both native kinds regardless of math setting.
Block export flattens its SVG when math or diagram rasterization is requested; block accessibility
metadata never embeds the complete source program. HTML and generic SVG cross-copy remain portable.

Protected Typst admission, dispatch and delivery require the profile's weak authorization
capability and original lease generation. Checks acquire/drop a current lease; no lease follows
native work. Bind before loading either the reader or per-note EditOnly host. Profile revocation
closes state before signalling adapters; profile/service destruction also retires Typst work. Protected
jobs never use the ordinary shared page. Sensitive native calls purge current shared memoization
on actual return, not logical cancellation; this is not a heap-erasure guarantee.

Protected in-place Typst (math, mathjax fences and markup) uses the existing native passive SVG-to-PNG
validator, without widening CSP or loading SVG data/blob images in Chromium. Preserve Typst paint
attributes, normalize 8-digit colors into separate fill/stroke/stop opacities for QtSvg, and drop
source-only title/description/accessibility metadata before rasterization. Other graph policy
is unchanged. Real encrypted/profile coverage: `test_webengineprofileservice::protectedTypstMath`.

Native SVG is parsed in detached XML before insertion. Normalize viewport-free glyph symbols
to groups (dropping symbol overflow otherwise clips glyphs), then use the unchanged protected
SVG filter with computed-style copying disabled. Prefix IDs/local references per request;
only then import into the page and add accessibility text. No unchecked live SVG staging.

Shared endpoint invalidation listens to published `themeChanged`, connected before view
subscriptions. Cancellation callbacks may recreate the shared endpoint immediately. Its
bootstrap must force a current-theme template snapshot (the cache key is editor revision
only) and sample the published palette, not MainWindow's later-updated base background.
This keeps EditOnly in-place math legible even when no reader exists to refresh templates.

#### Lazy Markdown reader and editor assistance

Initial EditOnly creates no tab reader or full-note read render. `MarkdownWebJobHost` supplies
an application-lifetime bootstrap for the shared ordinary runtime and owns only per-view
protected fallback widgets. `MarkdownWebJobController` owns routing; PreviewHelper and the editor
consume its typed results, never the document adapter's former assistance signals.

Treat `m_viewer == nullptr` as normal in EditOnly and in inactive/unavailable Read/EditPreview.
Visible reader demand resumes suspended resources before preparing the reader; an image-only
request loads an empty page rather than rerendering the note.
Print follows the window mode: Read prints the rendered web document asynchronously; EditOnly
and EditPreview print the editor document synchronously, without creating a reader. The print
dialog's Selection option follows the same target. Editor printing includes unsaved Markdown
source, not widget chrome or interactive preview overlays; encrypted notes remain unprintable.
A retained reader can assist an EditOnly editor until hidden-window inactivity suspends its jobs.
Mode changes and theme refresh must preserve drafts, cursor and undo history. Replay preview
caches when the effective renderer changes.
Snapshot editor zoom/DPR/reference width for jobs; math rasters keep intrinsic formula geometry,
including when an inactive tab has only provisional layout dimensions.

Renderer readiness can invalidate previews synchronously inside a preview request. Both math
and diagram dispatch loops must stop immediately when their generation changes, before using
cleared block data or clearing a replacement batch queued by the readiness callback. Coverage:
`test_markdownvieweradapter_anchor::previewDispatchSurvivesInvalidation` and
`test_markdownviewwindow_lazy::mathNoteWithReadyRuntime`.
Display-math highlighting must retain its formula string before initializing external styles:
style initialization can synchronously refresh the highlighter and replace the borrowed math
block. `mathNoteWithReadyRuntime` covers both inline previews and display-math source styles,
with request observation installed before window construction can process events.

`editor.markdown_editor.inactiveReaderTimeoutMinutes` defaults to 5; 0 means Never and values
normalize to 0..1440. The searchable Read setting applies live. A single-shot `inactiveReaderTimer`
counts whole-window hidden time, not focus loss or preview-pane visibility. A changed timeout
restarts the full interval; visible split/detached panes remain loaded. Printing/mode switches
postpone eviction. Disabled or successfully closing windows stop their timer.

With unloading enabled, keep at most the two most recently hidden ordinary Markdown readers
warm across all windows. Older readers can unload before the timeout. Never disables both limits.
Visible panes, protected readers (timeout only), editor-only views without a reader and the
unbound spare do not count. Trim after tab switches settle; wait for printing, mode changes,
explicit paste conversions and native heading requests rather than cancelling user actions.

Eviction suspends job admission before cancelling work, drops preview rasters/DevTools and deletes
the reader, its adapter/channel/session, and any per-view protected profile/fallback. Shared ordinary
WebEngine resources and the native editor/document/undo remain. Never retain HTML, plaintext or
pixels as a new snapshot, save the buffer, or change native revision bookkeeping just to unload.

Resume only while visible, enabled, authorized and not closing. Rebuild Read/EditPreview from current
Markdown; EditOnly resumes assistance without a reader. Hidden theme/config/source/mode changes
must not recreate web resources. Preserve source line, zoom and splitter ratio; restore panes after
adapter readiness and source position after document rendering. Buffer the latest explicit open
request during reconstruction and replay it before passive position restoration, including the
production show-then-apply order. Missing-reader Find/word-count actions report unavailability;
passive highlight clearing does nothing. Guard retired-page callbacks by suspension and identity.

Protected fallback profiles are per-view immutable generations, never transferred into readers.
Beginning protected locking revokes jobs/resources immediately but keeps the native draft through
the save barrier; successful close then destroys editor/cache state even without a reader.
Coverage: `test_markdownwebjobs`, `test_markdownviewwindow_lazy` and protected-profile tests.

#### Read-only session recovery

`ViewArea2` saves each buffer's read-only state in workspace `bufferMetadata.readOnly`,
including before hiding a workspace. Preserve other metadata keys when updating hidden
workspaces. `ViewAreaController::openRestoredBuffer()` passes the saved flag to
`BufferService::getBufferHandle()` before constructing any editor. Adoption ORs it with
the notebook flag and never downgrades an already-read-only shared buffer. Missing keys
in older sessions default to false; `ViewWindowMode::Read` is not a read-only buffer flag.

#### Search replacement projection

SearchPanel2 keeps its form and status inside a frameless, resizable QScrollArea above the
results, so expanding replacement or filters cannot impose the form's full height on the dock.
Keyword, mode and scope stay visible. Filters indicate active options even when collapsed.
The sidebar result tree and the optional wide Location List dock share one model and one
selection model. Search does not open the bottom dock; the sidebar's Location List button or
the existing dock action opens it explicitly. Only the sidebar opens results on a single plain
click. The sidebar elides leading context around the first match without changing the original
text or match coordinates.

SearchPanel2 owns confirmation/progress/error dialogs; SearchController owns completed-result
eligibility, immutable selected/all targets, sequential replacement, cancellation and refresh.
LocationList2 emits value selections from `selectedRows(0)`; empty selection never means All.
Content keywords preserve whitespace, and replacement text is literal (empty text deletes).
Confirmation discloses saving existing unsaved edits and no cross-file Undo guarantee.

ViewWindow2 uses `m_contentReplacementFrozen`, separate from encryption conversion. Freeze
focus sync/close/external prompts without changing permanent read-only state. On changed content,
refresh each split's editor and Markdown preview before BufferService restores the active writer;
failed writes display the transformed text as unsaved rather than restoring stale editor text.

The replacement progress dialog stays application-modal until terminal completion, including
Cancel/Escape/window close while a write is pending. Disconnect QProgressDialog's built-in
`canceled()` -> `cancel()` connection with matching SIGNAL/SLOT syntax: the typed disconnect does
not remove Qt's legacy connection, and would hide the dialog before the write settles. Preserve
the replacement outcome while the captured original search refreshes.

#### Right-hand toolbar slots

`addRightCommonToolBarActions()` keeps primary controls on the toolbar and puts
secondary actions in a three-dot **Menu** (`menu.svg`):

| Position | What |
|---|---|
| spacer | |
| `addAdditionalRightToolBarActions()` | Markdown and Typst: Mind Map, Outline; PDF: sidebar, Mind Map, Outline, Find And Replace, Presentation Mode, page and zoom controls |
| Find And Replace | Default position; PDF opts out because Find is beside Outline |
| `addAdditionalViewToolBarActions()` | Text and Markdown: Presentation Mode; Typst: Presentation Mode, page and zoom controls; Mind Map: Presentation Mode, Layout, then zoom controls |
| Menu | Readable Width and Print, when `isPrintSupported()` |

`addAdditionalToolBarMenuAction()` lets PDF reuse its existing menu action; the
base creates one otherwise. Readable Width is first, followed by a separator and
PDF's existing rotate/cursor/scroll/spread/properties entries. Only viewer-owned entries are
readiness-gated: Menu and Readable Width remain available during loading/reloading.

The shared Readable Width toolbar description belongs in **Settings > Editor**, alongside
the shared Content layout and Readable width controls. Editor-specific pages keep only
their own toolbar descriptions; Mind Map Editor documents Layout.

`addAdditionalMenuActions()` appends Markdown's Image Host, Live Preview, In-Place Preview,
the Markers Concealment submenu, Allow Auto Section Number and Debug after a separator.
Edit-only/Read-only visibility and encrypted-note restrictions still apply.
Use the `addAction(QMenu *, ...)` overload for menu actions: it preserves
window-scoped shortcuts without creating temporary toolbar buttons. The toolbar
overload owns the remaining direct controls. Theme refresh reaches both.

Text, Markdown and Typst add Lucide Undo and Redo after the left common actions, matching Mind Map.
They use the native text document history without adding shortcuts; unavailable history and
read-only editors disable the buttons. Markdown and Typst hide them in Read mode and bind them once
their editor is created. History signals, mode changes and status changes refresh availability;
protected editors disconnect on teardown. Typst binds history to the window because its
native editor may outlive the toolbar while a command unwinds.

Text keeps **Find And Replace → Presentation Mode → Menu**. Markdown keeps
**Mind Map → Outline → Find And Replace → Presentation Mode → Menu**. PDF keeps
**Mind Map → Outline → Find And Replace → Presentation Mode** together before page/zoom controls.
Mind Map adds Lucide Undo and Redo after the left common actions and keeps
Outline → Find And Replace → Presentation Mode → Layout → Zoom Out → percentage combo → Zoom In → Menu.
Typst keeps Mind Map → Outline → Find And Replace → Presentation Mode → page navigation →
Zoom Out → percentage combo → Zoom In → Menu on the right of the common spacer, matching PDF.

`ZoomToolBar` owns the shared Typst/mind-map controls: Fit Width, Fit Page, 100%, 125%,
150% and 200%, plus fractional input such as `137.5` or `137.5%`. Localized fit labels
also work. The native editors retain geometry and limits (manual mind-map zoom is
10%–400%; Typst is 1%–6400%). Fit Width may overflow vertically; Fit Page fits the
whole map or the current PDF page. Custom values never add preset rows.
`ViewWindowToolBarHelper2::addZoomToolBar()` supplies themed icons; the pure control
retains their `iconName` properties for runtime theme refresh.

`ZoomToolBar` and `PdfViewerToolBar` (after `install()`) expose
`setShortcutTips(zoomIn, zoomOut)` with `QKeySequence` arguments. Tips use native key names;
empty sequences remove them. This API only changes button tooltips, never action labels,
zoom state or shortcut registration. Mind Map, Typst and PDF supply Ctrl+= / Ctrl+-.
Typst uses the same unqualified hints in Read and Edit with Live Preview; disabling Live
Preview in Edit still hides the controls. Existing keyboard behavior is unchanged: Typst
Edit-mode shortcuts change the source font, while Read-mode shortcuts change the PDF zoom.
Zoom dropdowns show only **Zoom**, with no Ctrl+0 hint because they are not reset buttons.
`ImageViewer` retains `setShortcutTips(zoomIn, zoomOut, reset)` for its three actual buttons.
Image tabs do not install zoom shortcuts, and image overlays suppress them, so both leave
shortcut tips unset by default.

Enter is consumed once before QComboBox can deliver it twice. An unchanged field never
reapplies its truncated display. Focus loss discards drafts before Qt can activate a
matching preset. Display synchronization uses cached camera state, including during
editor teardown. Manual display truncates fractional percentages, correcting floating-point
noise at whole percentages; the native factor and session value keep full precision.
Gate: `zoomToolbarPreservesFractionalInputAndDiscardsDrafts` in
`tests/widgets/test_mindmapeditor.cpp`, using the real native camera and session config.

The views observe native camera notifications, including context menus and Ctrl+wheel.
`session.json` stores `editor.mindMapZoomFactor` and `editor.typstZoomFactor`: positive
values are manual factors, zero is Fit Page, and -1 is Fit Width. Missing keys default
to 100%; existing mind-map zero values retain their whole-map fit. Restore before
accepting constructor/load notifications so defaults cannot overwrite remembered choices.
Typst preview zoom is separate from the existing source-font zoom preference.

Mind-map fits remain one-shot, including deferred hidden-window fits; manual zoom cancels
pending placement and later resizes preserve scale. Its empty-canvas menu orders Focus
Main Node → Fit Width → Fit Page → 100% → Zoom In → Zoom Out. Typst retains active fit
through resize, publication and Read/Edit transitions. Its page/zoom controls are visible
in Read or Live Preview and disabled before PDF publication. Invalid mind maps disable
zoom; read-only maps remain zoomable. The native ViewWindow toolbar
borrows the editor's editing command actions; the editor retains shortcuts,
inline-edit commits and history availability. Invalid content gates native mutations through read-only mode until
a successful reload restores the buffer policy. Widget-hosted Settings and Dashboard
retain their content-owned toolbars; locked-note placeholders have none.

The mind-map **Layout** action owns a menu with m3's **Balanced**, **Right**, **Left** and
**Outline** modes (Outline is the indented tree view). Keep it immediately after Presentation
Mode, before zoom controls, and reachable through toolbar overflow. Its exclusive checks follow `layoutDirectionChanged`
and the actual editor state after a rejected command; do not block QAction `changed` signals,
which maintain QActionGroup's current member. Accept an active inline draft before switching,
and reject application to a replacement buffer. Layout changes alone do not dirty the document,
consume undo history or reset zoom/selection. An actual change centers the first selected node,
or the main node when the selection is empty or link-only; group/link selection is retained.
Successful menu choices return keyboard focus to the native canvas. Native API calls retain
caller-owned focus and inline drafts; unchanged or rejected layouts do not recenter.
Read-only maps remain switchable; unloaded or
invalid content disables both the button and its menu actions. The button uses Lucide's
`layout_dashboard_editor.svg`. An explicit successful menu choice also updates
`editor.mindMapEditor.defaultLayoutDirection` in `vnotex.json`, not `session.json`, even when
that choice is already active. New/reopened editors use this default; existing maps retain
their local mode. Startup, API changes and rejected switches never overwrite the preference.
The stable tokens and fallback are documented in [core preferences](../core/AGENTS.md#mind-map-editor-preferences).

#### Mind-map printing

Print is available in the toolbar Menu, not in the empty-canvas context menu.
`MindMapViewWindow2` owns the print dialog/printer; m3's public `renderMap()` paints a detached,
unselected scene. Fit the current visible map, including orphan trees and links, centered on one
printable page without changing zoom, pan or folds. Printing uses the current palette and cached
images (pending/unavailable resources retain their visible placeholders), not a viewport screenshot
or the HTML export's node articles. Do not offer selection-only printing.

Accept the current inline draft before painting, but do not save or reset history. Reject failed
commits, cancelled printers, unloaded/invalid/disabled views and encrypted notes; read-only maps
remain printable. Revalidate window lifetime and buffer generation across the dialog, draft commit
and printer activation. Page ranges excluding page 1 produce no output; copies remain printer-owned.
Coverage: `test_mindmapviewwindow_print` checks vector PDF text, images, layout/fold/camera invariants,
drafts, replacement rejection and protected-note restrictions.

#### Mind-map resource insertion

`MindMapEditor` uses m3's MIME hooks, not canvas event filters. A single source updates
its captured selected/drop-hit node; a URL batch prepares complete child records and
calls native `addNodes()` once. URL lists take precedence over clipboard thumbnails.
`SelectDialog` owns quick choices; shared `ImageInsertDialog::setMindMapMode()` and
`LinkInsertDialog::setUrlOnly()` own acquisition. Hyperlinks never rename a topic.

Insertion captures buffer generation, operation serial, target ID and complete target
record after accepting the initiating draft. Revalidate after modal UI and IO/hooks;
selection changes never retarget an open operation. Locking, read-only, disabling,
reload and buffer replacement reject the active dialog. Roll back only resources made
by an uncommitted operation through its captured `Buffer2`; committed resources survive
Undo/Redo. The controller validates passive images up to 32 MiB and owns acquisition,
local asset/attachment preparation and encoded relative URLs. Protected display and
link-opening restrictions remain independent from explicit user-authorized acquisition.

Insert Link/Image toolbar actions use the adapter's `canInsert()` and
`insertionAvailabilityChanged()`, not m3's cross-link `addLink` command. Keep these
QActions in the toolbar so narrow-width overflow and theme refresh retain them.

#### Whole-view fullscreen

`ViewWindow2::setViewFullScreen(bool)` promotes the **existing ViewWindow** to
frameless fullscreen in place. `ContentFullScreenHost` changes its window flags,
not its parent or tab registration. Toolbar, content, Find, banners and scoped
shortcuts keep their normal layout; no container, placeholder or floating exit
button is created. Readable-width margins are zero during presentation.
PDF entry defers its adapter commands until native layout settles, activates the
layout, then sets page-scroll before Page Fit. The webview's remaining height
already excludes toolbar/Find rows; never subtract a fixed toolbar height.
A single-shot timer also coalesces native PDF viewport resizes while presenting
with Page Fit selected, including Find/banner changes. Explicit zoom selections
are preserved; every confirmed exit cancels the pending fit before restoring
normal zoom/scroll state.

The existing parent layout is disabled before promotion so QStackedLayout cannot
resize the fullscreen page during a background layout pass. Exit restores the
exact saved flags/state, QuitOnClose attribute and layout enabled state. An
originally disabled layout stays disabled. Normal exits restore visibility/focus;
external tab hides do not reopen or focus the hidden page. Ownership transfers
restore under the current parent rather than moving the view back.

- **Escape is filtered at application level**, including ShortcutOverride, to
  reach Chromium's deeply nested render widget. Only the promoted window's
  widgets/native target qualify, not separate child dialogs. An owned popup
  consumes the first Escape; the next Escape requests presentation exit.
- **Exit is an intent:** Escape, native Close, external hide and removal of native
  fullscreen emit `exitRequested` / `viewFullScreenExitRequested`. Native Close
  exits presentation instead of hiding/deleting a registered document tab.
  `viewFullScreenChanged` reports only confirmed transitions so every exit path
  restores the PDF zoom/scroll snapshot and toolbar state.
- **Restore before structural changes:** conversion/replacement freeze,
  `setCentralWidget()`, `aboutToClose()` and teardown leave fullscreen first.
  Text/PDF/Mind Map teardown exits while derived state and any adapter still exist. Guarded
  pointers and destruction handling restore surviving parent layouts without
  touching a dying widget.

Markdown, Text, PDF and Mind Map have a checkable **Presentation Mode** action: checked while presenting,
click again to exit. Its view-scoped shortcut defaults to **F9**, configured through
`editor.core.shortcuts.PresentationMode`; an empty string disables the shortcut.
PDF's action remains usable even if the viewer reloads. Mind Map presents the existing
editor without reloading content, changing read-only policy or resetting zoom.
Each confirmed mind map presentation entry collapses the embedded node-properties card through
`MindMapEditor::collapseNodeProperties()`, including with no selected node. Users may
expand it again while presenting; exit leaves their current card preference unchanged.
Separated node properties stay expanded in the Tools dock; presentation does not collapse them.
Only the QToolBar gets an opacity effect: **10% inactive, 100% active**. Active
means the presentation window is active and the toolbar is hovered, contains
keyboard focus, or owns an open popup (including submenus, zoom and extension
menus). The effect includes the toolbar's styled background, not only its buttons.
`PresentationToolBarEffect` shares this policy between Markdown, text, PDF and Mind Map. During presentation,
the views paint the parent backdrop with the theme's `base#content#bg`, so a matching
toolbar-colored parent cannot mask the fade.
Theme changes refresh that color; normal mode restores normal frame painting.
PDF, Find and popup windows remain opaque. Exit removes the effect,
application filter and focus tracking. Gates: `test_contentfullscreenhost` and
`test_pdfviewertoolbar`, including tab identity and rendered-alpha regressions.

#### Markdown slides

Markdown Presentation Mode switches Edit to Read through normal buffer synchronization, then
waits for the current native-render generation's document completion before requesting the deck.
Bridge readiness alone is insufficient: initial HTML delivery cancels an earlier deck request.
Both page readiness and validated document completion wake a pending request; reveal.js readiness
then confirms native fullscreen. F9 toggles; Escape exits. Rendering, page reload, mode/theme
changes and export tear the deck down first.
`presentation.js` moves rendered nodes reversibly; it never reparses or rewrites note source.
A sole leading H1 opens a title slide with its introductory content. H2 and H3 start slides;
H3 slides repeat their nearest preceding H2 in a fixed header above the scrollable body.
Preamble is retained, H4–H6 stay in-flow, and additional H1s reset the H2 association without
splitting. Headings inside atomic lists, tables and blockquotes are not slide boundaries.

Viewer fold wrappers are traversed without losing their state. Every remaining nested SECTION
(including display math) becomes a temporary DIV: reveal.js treats all descendant SECTIONs as
slides. Exit restores original node objects, wrappers, folding, styles and scroll positions.
The local core and shared black-theme fonts/layout are viewer-only, media-gated styles;
exported reader CSS excludes them. Each entry selects the black or white reveal.js palette from
the current VNote content background (`base#content#bg`, backed by system Base for Native,
with `getBaseBackground()` as fallback for custom themes); Qt `qGray < 128` selects dark.
The adapter passes that mode explicitly, including for protected previews. The white palette is
a small scoped CSS override, not a duplicate font bundle. Code surfaces and scrollbar color-scheme follow it;
the light class is restored with the reader's other classes on exit. Theme changes still end
presentation; the next entry picks the new palette. Protected previews retain their explicit
bundled-resource allowlist and unchanged CSP. JavaScript must never request HTML5 fullscreen.

Protected Markdown reading/live previews use the selected theme from the shipped RCC, with
its bundled palette resolved before CSS is served. Never load the editable installed theme,
custom CSS or palette. Custom themes use bundled `vscode-dark`/`pure` according to the same
content-background darkness rule; Native dark uses `vscode-dark`, while Native light keeps
its literal bundled reader CSS. Theme changes replace only the viewer with a fresh token,
nonce and off-the-record profile. Publish the replacement before revoking the old profile,
destroy old pages before their profile, and retain the editor, draft and undo history.
Restore saved splitter sizes after viewer readiness, which otherwise redistributes live-preview panes.
Discard pending sizes on read/edit or edit-view-mode changes so hidden-pane sizes cannot collapse a new layout.
Source code and LaTeX/Typst display-math coloring use `vte::SyntaxHighlighting` directly; they
do not start WebEngine or parse a stylesheet. Reader/export code batches use the same native
theme snapshot and generated token CSS in the application-owned style slot. Protected batches
require the native profile authorization and buffer-operation lease; the browser cannot select
theme files or syntax search paths, and its bundled-resource/CSP restrictions remain unchanged.
Theme changes retire stale browser work and invalidate source-token/applied-format caches,
rehighlighting unchanged text without replacing selection or undo history. There is no
installed/custom Prism stylesheet load or external CSS palette callback.

**HTML5 fullscreen remains disabled.** Enabling
`QWebEngineSettings::FullScreenSupportEnabled` advertises it to every web view
without implementing their transitions, and Chromium requires transient renderer
user activation that a Qt QAction relayed over QWebChannel does not carry.
`PdfViewWindow2::setPresentationMode()` drives the native view transition instead.

**The same announce-only trap applies to printing**, and there it is worse:
`window.print()` in a page only reaches `QWebEngineView::printRequested`, and for
a pdf.js viewer `QWebEngineView::print()` prints only the pages Chromium has
rendered. `ViewWindow2::isPrintSupported()` (default **true**) is the opt-out
hook that keeps a window from inheriting a Print button its `handlePrint()`
cannot honour; `PdfViewWindow2` is the current opt-out. See
[pdf.js AGENTS.md § Printing and presentation mode](../data/extra/web/pdf.js/AGENTS.md)
for why neither print route works there.

- `ViewWindowFactory` (in `../gui/services/`) — registry mapping file types to `ViewWindow2` creators

### Concrete ViewWindows

- `MarkdownViewWindow2` — Markdown editor with preview
- `TextViewWindow2` — plain text editor
- `PdfViewWindow2` — PDF viewer. Like `MarkdownViewWindow2`, it overrides
  `getOutlineProvider()` and feeds the Outline dock + toolbar popup. The JS↔C++
  outline contract is **index-based**: JS owns the pdf.js `dest` objects and
  publishes `{ name, level, index }` per entry, where `index` addresses a private
  destination array on the web side and is `-1` when the entry is not jumpable.
  It must be carried explicitly — `OutlineProvider::makePerfectHeadings` inserts
  filler headings, so a heading's position is NOT its destination index. See
  `src/data/extra/web/pdf.js/pdfviewercore.js` and
  `tests/widgets/test_pdfviewercore_js.cpp`.
  pdf.js's own toolbar strip is hidden; its controls are reproduced by
  `PdfViewerToolBar` (`pdfviewertoolbar.{h,cpp}`) on the view-window toolbar.
  **`PdfViewerAdapter` is the single source of truth** — the toolbar repaints
  from `viewerStateChanged`, never optimistically from its own clicks, because
  the page changes page/zoom/rotation/modes by itself. See
  [pdf.js AGENTS.md § The viewer-control bridge](../data/extra/web/pdf.js/AGENTS.md).
- `MindMapViewWindow2` — mind map viewer
- `WidgetViewWindow2` — generic widget-hosting window

`MindMapEditor::loadContent()` delegates blank-input initialization to m3's `loadJson()`.
Empty or JSON-whitespace-only files open with the selected **Central topic** root, not a
blank canvas. Loading leaves the buffer clean and file bytes unchanged; edits/save persist
the initialized map normally. Invalid nonblank input still fails closed.

`SettingsWidget` adds a right-aligned, text-only **Edit JSON** toolbar action. Resolve
`vnotex.json` through `ConfigMgr2::getFileFromConfigFolder()` and open it with `BufferService`
in forced edit mode; do not launch an external editor or depend on a `MainWindow2` pointer.
Configuration persistence remains owned by `ConfigMgr2`; this action only opens the file.

### United Entry settings

Settings → **United Entry** owns the searchable **Expand All** checkbox, using the existing
`widget.unitedEntryExpandAll` preference and normal Apply/Reset behavior. The input has no
options menu; its clear button and busy indicator remain. `UnitedEntry::processInput()` reads
the saved preference before each entry runs, so Apply affects subsequent result population
without a restart. Keep the manager's expansion getter independent of configuration services.

### Mind map editor settings

**Separate node properties panel** defaults on in Settings → Editor → Mind Map Editor.
Each editor owns exactly one properties widget: either hosted by Tools with no canvas toggle,
or embedded as an initially collapsed card with its expand/collapse toggle. Settings Apply
relocates that same widget live through the coalesced editor-config hook, including hidden
main-area maps. Detached maps always use the embedded card, regardless of this preference.
Returning embedded restores the card's expansion preference; documents and inline drafts are
not reloaded or committed. `MindMapViewWindow2` bridges m3's placement handoff to
`ViewWindow2::toolsPanelAboutToChange()` / `toolsPanelChanged()`. Only the current view is
subscribed by `MainWindow2`: release `ToolsPanelHost` synchronously before native reparenting,
then refresh the dock after the new accessor is ready. Background maps must not release or
steal the current dock. Never duplicate the panel. m3 gates external edits by editor enabled/read-only
policy and destroys the surviving panel before its controller/view, regardless of visual parent.
For focus transitions outside the ViewWindow subtree, Mind Map reuses the base writer/revision
hooks so editing Tools before focusing the canvas still saves correctly. Canvas transitions keep
the existing base handling; logical writer activation never moves keyboard focus from the dock.

Settings → Editor → **Mind Map Editor** exposes default fallback font families, point size,
undo limit, deletion confirmation, automatic colors for new main branches and automatic section
numbering (enabled by default). Numbering reuses Editor's **Section Number Pattern**, excludes
main/orphan roots and restarts below each root; it changes labels, not saved topics. Apply saves
`editor.mindMapEditor` and uses `EditorPage::notifyEditorConfigChange()`'s existing one-second
coalesced hook; editing controls alone changes nothing, and Reset reloads saved values.
The hook reaches all registered maps, including hidden/detached windows. The wrapper's
`applyConfig()` updates live policy and style without reloading documents or shortcut overrides;
the view passes `!isDetached()` to gate separate placement. `ViewSplit2::addViewWindow()` sets
the explicit detached state before showing or publishing the tab. Detaching and direct detached
opens embed the panel without changing global config; reattaching follows the current preference.
Parentless workspace parking and presentation do not change that hosting state.
Preserve inline drafts, selection, zoom, dirty state and per-node pixel-size overrides.
Theme changes still supply the host font/palette; explicit map defaults survive them.
Settings → Shortcuts and the adapter share `editors/mindmapshortcuts.h`. Restore Default removes
the override; Clear stores an empty array. Changes take effect on restart. Zoom remains ViewWindow-owned, and resource bases
and relative-URL resolution remain buffer/encryption-owned, never user preferences.


### Automatic section numbers

Markdown windows expose **Allow Auto Section Number** in **Menu**, immediately after the
concealment controls.
The default-on permission lives only in the window's `OutlineProvider`, never in configuration or
outline snapshots. OFF vetoes read decoration, edit-mode source numbering, and dock/popup outline
numbering; ON respects each existing global preference. Settings changes, mode changes and new
outline snapshots must not reset it. Explicitly switching this menu permission OFF also restores
only source prefixes changed by VNote in the current editor session, as one standalone undo step.
Overwritten manual prefixes are restored; already-matching/manual prefixes remain untouched.
Ownership is not inferred on reopen, or transferred through replacement/cut-paste/reorder of
tracked spans. Exact undo checkpoints can restore their previous lineage. Global preference
changes, provider clearing and temporary mode suspension remain nondestructive.

Restoration requires a writable, stable, current editor and must not overwrite another split's
unsaved content. Without an existing editor it does nothing. Unchanged restoration creates no
source edit, dirty state or revision/cache update; unavailable restoration shows guidance and
leaves the permission OFF so the user can re-toggle to retry. Read mode uses the same hidden
document, commits its encoded content and updates the viewer text in place, preserving undo
history and the top line rather than resetting the page.

Rich Text Editor → **Auto Section Number** writes editable numbers into nonempty headings.
It follows the shared pattern and leading-title preference, replacing existing numbers in one
undo step. Turning it off leaves the saved text alone. It is off by default, including for
existing profiles without this preference. **Copy Link** on a heading copies a file URL with
a heading anchor; right-clicking a hyperlink in the heading still copies that hyperlink.

Markdown read-mode numbering lives in `src/data/extra/web/js/sectionnumber.js`, not the parser.
`MarkdownViewerAdapter::sectionNumberOptions` retains per-view enablement and the shared
`EditorConfig::sectionNumberPattern` across page resets. Edit previews disable decoration;
mode and settings changes update the property even when the content revision is unchanged.
The worker runs before heading extraction and defers completion until the mapper has published.
It owns only its prefix spans, preserving source text, inline nodes and heading anchors.
The required script is appended after configured viewer dependencies by `HtmlTemplateService`;
older custom resource arrays must not omit it. Export resources do not include it.

The outline's independent Auto Section Number toggle uses `SectionNumberUtils` with the same
policy: exempt a sole leading H1, inspect up to five remaining actual headings for numeric
prefixes, and otherwise number from the minimum eligible level. `Outline::m_hasSectionNumber`
is an authoritative producer guarantee, not a preference; true bypasses panel detection and
numbering. `Heading::m_isPlaceholder` marks only synthesized level gaps: never infer it from
`[EMPTY]`, an empty anchor, or a missing PDF destination. Preserve both flags across snapshots.
The outline controller refreshes the shared pattern on `ConfigEditorChanged`, including open
popup outlines, without mutating producer names.

### Markdown concealment

Markdown's top-right **Menu** exposes an Edit-only **Markers Concealment** submenu immediately below
**In-Place Preview**, with four exclusive radio actions in this order:

- **None** shows all Markdown source without concealment.
- **Passive** shortens long link, image and reference URLs while leaving syntax visible.
- **Moderate** hides supported formatting markers and link syntax away from the caret, reveals
  them on entry (including group boundaries), and shortens image and reference URLs. Inline link
  URLs hide and reveal with their syntax rather than shortening separately.
- **Aggressive** hides supported formatting markers and link syntax, and shortens image and
  reference URLs. Link syntax reveals on caret entry; inline link URLs are not separately shortened.

The global portable preference is `editor.markdown_editor.concealmentMode` in `vnotex.json`,
stored as `none`, `passive`, `moderate` or `aggressive`. The default remains Aggressive, as do
missing or unknown values. Existing saved choices remain authoritative; adding `moderate` needs
no preset migration.
The old `concealment` and `concealMarkdownMarkers` booleans are ignored and no longer written;
there is deliberately no compatibility migration. Explicit choices in the new setting persist.
**Settings > Markdown Editor** provides a searchable, read-only description of the presets.

The first displayed Markdown view (Read or Edit) opens **Choose Markdown Editing Experience**.
Its three columns map **Conceal Markdown markers** (left) to Aggressive,
**Both the left and the right look correct** (middle) to Moderate, and **Show Markdown markers**
(right) to Passive. Aggressive preselects Conceal, Moderate preselects the middle choice, and
None/Passive preselect Show. None remains menu-only.
`SessionConfig::m_hasConfirmedMarkdownEditorConcealment` stores
`editor.hasConfirmedMarkdownEditorConcealment` in `session.json`, default `false`. The controller
marks it `true` before showing the nonblocking application-modal dialog, so restored tabs cannot
duplicate it. Hidden/background tabs and minimized hosts defer it. OK applies the choice through
the same controller as the toolbar; Escape/window-close retains the mode but consumes the prompt.
The [version-specific session migration](../core/AGENTS.md#configuration-migration-contract)
resets confirmation for known versions below `4.14.4` so existing users see the expanded choices
on their next version change. It preserves their selected preset and the normal once-only behavior.

Menu actions call `MarkdownEditorController::setConcealmentMode()`. An effective change emits
`ConfigEditorChanged` to refresh open editors; selecting the current mode is a no-op. Both the
parent menu and submenu refresh the exclusive check from current configuration before opening,
without triggering another update. `applyMarkdownConfigFields()` supplies both editor-config
builders, clearing rules for None or applying the corresponding upstream preset directly.

Concealment is visual only: never rewrite Markdown or change dirty state, cursor or undo history.
Moderate formatting markers reveal on caret entry and hide again on exit. Aggressive formatting
markers stay hidden during editing and character movement skips them; link syntax still reveals
on entry. Setext underlines, multiline math-block delimiters, list markers and code fences remain
unchanged. Shortened destinations keep five prefix graphemes, three middle dots and twelve suffix
graphemes; hover exposes the full destination.

Every bundled `text-editor.theme` defines `markdown-editor-styles.ConcealedText` with foreground
and background colors. `ThemeService` resolves palette tokens before vtextedit loads the theme.

### PlantUML pagination

`src/data/extra/web/js/plantuml.js` owns page enumeration for both read mode and editor previews.
Read mode keeps separate, individually viewable images; previews stack PNG pages vertically into
one image, preserving page titles and pixels. Do not inject `ignore newpage`: it is invalid for
non-sequence diagrams. The note source is never rewritten.

Web sequence diagrams use indexed SVG/PNG requests. Other identified diagram types retain
single-image web rendering because some servers ignore their index. HTTP 400 without an image
marks the end; the legacy HTTP 509 sequence-title index exception is matched narrowly, not as a
generic server-error fallback. Local rendering uses `-pipeimageindex N` and successful empty
stdout as the end marker; custom PlantUML commands must accept the appended index argument.
`GraphHelper` carries success separately from image data and includes the image index in its
cache key, including cached empty end markers.

SVG responses are parsed as inert XML and validated before joining the page list; the SVG list
contains SVG elements, while PNG lists contain base64 strings. Never parse renderer responses as
HTML: a failed HTML response can execute image handlers even in a detached fragment. Raster-only
backends such as Ditaa may label PNG bytes as SVG; reject that mismatch locally and recommend PNG.
On failure without valid pages, preserve the original code subtree and annotate it with an error
tooltip. Do not rewrite its text or discard its highlighting. Failure to display partial results
must also remain local and settle the node exactly once.

Enumeration is bounded to 256 pages. Failures or the cap retain available read-mode pages with
an incomplete-render warning; editor previews do not silently publish partial results. Protected
notes remain blocked. `test_graphrenderer_js.cpp` covers web termination, error retention, the cap,
and preview pixels in QtWebEngine, since QJSEngine does not support async/await.

### Math font readiness

`MathRenderer.waitForMathFonts()` first measures the math node so its used web fonts begin loading,
then waits only for loading `KaTeX_*` faces through their `FontFace.loaded` promises. The raster
path measures again after those fonts settle. Read rendering, in-place rasterization and raster
export all use this boundary; they must not await `document.fonts.ready`. That document-wide
promise includes unrelated fonts and post-layout work, which can remain pending indefinitely in
the hidden Edit Only viewer. Do not replace this with a delay, a visibility toggle, or a blanket
prefetch of unused fonts. The native hidden-page regression in `test_markdownviewer_js.cpp` holds
global readiness and an unrelated font pending while requiring math to wait for its own font and
then finish reading, PNG preview and export.

The template clips `#vx-inplace-preview` in a fixed zero-sized box, outside reader flow and
scroll geometry. Keep it laid out: `display:none`, inherited visibility or opacity can break
measurement or raster output. Each job supplies its own definite pixel width; percentage widths
against the staging root resolve to zero. Temporary math/diagram DOM must never paint in Read,
including during reader recreation. `test_markdownwebjobs` observes attached staging geometry
and scroll isolation using the production template, without test-only hiding styles.

### Markdown renderer lifetime

`DocumentRenderer.render()` emits `markdownContentWillChange(container)` before replacing content,
including plain-text, empty and protected renders. MathJax cleanup belongs at this boundary,
not at `fullMarkdownRendered`: current formulas must retain their menus and accessibility state.
`MathRenderer` clears the reader's MathItems while their old ancestors are still attached, then
releases its last target/output references and local SVG font cache. It never initializes math
just to clear content, touches editor preview scopes, or resets the reader's TeX declarations.
KaTeX has no corresponding retained document; its rendering and font-readiness paths are unchanged.

MathJax 3's context menu must be unposted only when posted. Clearing bindings alone retains its
selection, anchor, store focus and bound-handler table; retire those references too. The small
version-specific cleanup is isolated in `MathRenderer.clearReadingMath()` and covered with the
real pinned MathJax engine in `test_markdownwebjobs`, including menu use before replacement.
Cleanup failures are logged without stranding the Markdown worker's completion count.

`Graphviz.pendingRender` is an ordering/recovery barrier, not a result cache. Its settled value
must not retain an SVG/IMG or the detached section containing it; callers receive the separate
result promise. Keep recovery before the next queued render. `test_graphrenderer_js` covers
read/preview results and SVG/PNG failure recovery. Do not add unconditional post-render GC.

### Toolbar

- `ToolbarHelper2` — main window toolbar construction
- `ViewWindowToolbarHelper2` — per-view-window toolbar construction

Theme changes must retire `PreviewHelper`'s cached math/diagram rasters before applying editor
styles and reloading the viewer. Re-request previews through `MarkdownEditor::refreshPreviewHighlight()`
when the new viewer reports ready, as for renderer-setting changes. `PreviewMgr::refreshPreview()`
alone does not invalidate `PreviewHelper`'s renderer-dependent cache.

### Dialogs (`dialogs/`)

- `NewNoteDialog2`, `NewFolderDialog2`, `NewNotebookDialog2`
- `ManageNotebooksDialog2`, `ImportFolderDialog2`

Each dialog is driven by a corresponding controller in `../controllers/`.

`NewNotebookDialog2` and `ManageNotebooksDialog2` share `NotebookInfoWidget`. The form owns
field layout and editability; dialogs/controllers retain creation, sync, validation and persistence.
Root and type are immutable after creation. Sync method sits below Type, editable only during
creation; management shows selectable read-only text and hides Configure. Unsupported fields stay
visible but non-editable; read-only text remains selectable. `setNotebookInfo()` populates or resets
fields without emitting `inputEdited()`, so loading a notebook never dirties the management dialog.
Creation evaluates name snippets; editing an existing notebook preserves its literal name.
New-notebook sync failures display both `SyncErrorPresenter` guidance and nonempty backend
details in the existing plain-text information area; details must not be confined to debug logs.

### Search / Snippet / Tag

- `SearchPanel2`, `SnippetPanel2`
- `TagExplorer2`, `TagViewer2`, `TagPopup2`

### Dashboard (`dashboard/`)

The home dashboard shown at `vx://home`. Pure **view** layer — all layout logic
and persistence live in `DashboardController` (`../controllers/`).

- `DashboardContent` — `IViewWindowContent` host at `vx://home`; owns the board
- `DashboardBoard` — fixed-column `QGridLayout` of stickers; creates/owns its
  `DashboardController`, forwards user gestures as intents, and reacts to
  controller signals to build/move/remove sticker frames
- `Sticker` — abstract sticker content widget; `CalendarSticker` is the concrete built-in
- `StickerFactory` (in `../gui/services/`) — registry mapping sticker type-ids to creators

#### TODOs sticker

`TodoSticker` is the `todos` built-in. Fresh and reset dashboards place it below Calendar;
nonempty saved layouts, including an explicit empty sticker array, remain user-owned. There is
no layout migration. The combo offers My Day, Important and Planned before the real lists
(with group-qualified names, including collisions with smart labels). Both sticker and editor
use `TodoDocument::parse()` and the same `TodoTaskModel` predicates: today's My Day date,
importance, or any valid due date (including overdue). Completed tasks remain visible, and
completion, My Day and importance changes preserve the chosen smart view rather than switching
to the task's source list.
A visible-only minute timer updates My Day's stored projection date without polling storage;
showing the sticker refreshes that date. View selection is transient, so no migration is needed.
The editor and sticker share `TodoTaskView`: circular completion controls, summary text,
My Day suns, importance stars, struck-through completed titles, and an expandable Completed
header/count.
The view owns hit geometry and gestures; model/controller intents own changes. Only a matching
press/release on a live control commits; resets cancel pending control gestures. Controls select
their row without activating it, and read-only tasks refuse completion/My Day/importance changes.
The Completed header remains expandable with click or Space/Return/Enter.

Single-click selects a task in the sticker; only double-click or Return/Enter opens the internal
TODO view at its containing list and task, even under single-click-activation Qt styles.
Completion circles/Space toggle completion, suns toggle My Day, and stars toggle importance without
opening the editor. My Day marks use the model's displayed-day membership rather than merely testing
for a stored date. Date changes refresh marks in every view without rewriting historical dates;
sticker edits capture the displayed day before reserving a save, even if the day changes while busy.
Completed expansion is transient and survives refresh/filter/mutations until the backing file
changes; no configuration migration is needed. The editor owns click-to-toggle details and its
existing keyboard/drag policy; hosts choose navigation, not the shared renderer.
Edit forces Edit mode without replacing another note; an already-open backing note follows normal tab deduplication. Edit and Settings
are icon-only, grouped at the top right, using the bundled `edit_editor.svg` and `settings.svg`.
Their normal/disabled icon colors follow live theme changes; accessible names and tooltips remain.

The expanding Add Task input sits before those icons. Enter adds to the current real list;
smart views ask for a destination only when several lists exist. Planned always asks for an
explicit due date, even with zero or one list. My Day stamps the displayed day, Important sets
importance, and the calendar-date view uses its selected due date. Other views never inherit
that stored due date. An empty document uses the editor controller's native initial-list creation.
Add, completion, My Day and importance commands share the same reserved edit lifecycle. The input
becomes read-only while busy and clears only for its matching confirmed new task, without replacing
newer input.
Cancelled, stale or precommit-rejected additions retain the draft. Installed-but-unsaved tasks
consume the submitted title to avoid duplicate retry while preserving the normal save error.

`TodoSticker::setDueDate(QDate)` selects one `Due Date on …` entry, updating it on later dates.
It applies `TodoViewKind::All` plus `TodoProjection::m_dueDate` through the shared task model;
completed tasks remain visible, and choosing another view leaves the dated entry available but
inactive. Invalid dates are ignored. The selected date survives lazy initialization and backing
changes, and a date change during saving cannot retarget the captured task operation.
The widget subscribes to both `DashboardCalendarDateChanged` and `DashboardCalendarDateClicked`.
The latter covers clicking the already-selected date; the controller is idempotent for the same
active date. Calendar restoration emits neither, and only an actual selection change emits
`settingsChanged` and the Changed hook, preserving History's existing refresh behavior.

`TodoStickerController` owns the global backing path in `SessionConfig::core.todoStickerFilePath`.
Settings selects an existing `.todo` file; cancellation leaves the path unchanged. Session change
notifications refresh other stickers. The absent-key default is empty, so no config migration
is needed. An unset path prefers the opened default notebook, then the current open notebook
(first open notebook if the current ID is stale), then tries opening the default notebook when
none is open. The sticker never creates a notebook itself.

The selected notebook's root `My TODOs.todo` is reused or created with an initial Tasks list.
The bundled default notebook includes the same file and index entry. Missing saved backing files
are also created at their exact path, never under a suffixed name; parent folders must already
exist and remain writable. Existing blank/malformed files are not overwritten. Missing indexed
bodies retain their identity; raw bodies are restored before reconciliation. A live editor's
missing file is saved from its current draft, never replaced with the initial template.

The controller keeps only a parsed projection, not a persistent background buffer or writer.
Snapshots and native edits use `BufferService`'s reserved transaction; stale rows reject rather
than overwriting newer editor text. Read-only tasks remain navigable but not checkable, and errors
leave Settings available. Source line navigation reuses `TodoViewWindow::applyFileOpenSettings`.
Regression coverage is in `test_todoviewwindow` and `test_buffer`.

#### Edit mode (unlocked): drag-move / drag-resize

Locked is the default and is unchanged: no overlay widget exists at all. **Unlocked
means edit mode**, and that has four normative consequences:

- Each realized sticker gets a `StickerDragOverlay` child of its chrome frame,
  covering everything **below the header band** (`ViewItem::m_header`, handed
  back by `buildFrame`). It **swallows every mouse event over the sticker
  content** — clicking a calendar date or a history row while unlocked does
  nothing — while the header stays live. The header holds **only Remove**: the
  Move menu (Move Up/Down/Left/Right + `Resize...`) and `ResizeStickerDialog`
  were deleted, because direct manipulation plus the overlay's keyboard route
  replaces both. `moveSticker()` on the controller is still the commit path for
  a keyboard move.
  The overlay is created on unlock and `hide()` + `deleteLater()`d on lock, in
  that order (a queued deletion would otherwise leave a swallowing overlay alive
  across a fast lock/unlock).
- **The controller is the single source of truth for normalization.**
  `DashboardController::previewStickerGeometry` applies the same `qBound` clamps
  `setStickerGeometry` applies (the setter now calls it), so the ghost
  (`StickerDropIndicator`) always shows exactly what a commit would produce.
  Out-of-bounds drops are **clamped**; drops onto an occupied region are
  **rejected** (ghost renders invalid, release is a no-op — the existing
  reject-and-noop collision policy). `stickerDragTarget()` in
  `stickerdraggeometry.{h,cpp}` is pure math and deliberately does **not** clamp
  to board bounds; do not add board knowledge there.
- Geometry is committed **once, on release** — exactly one `setStickerGeometry`
  (and therefore one persist) per gesture. `DashboardBoard::cancelDragSession()`
  is the single synchronous, idempotent teardown; it must be called from lock,
  sticker removal, layout reload / `clearAllViews`, `dragCancelled` (Esc or a
  right-click mid-drag) and the destructor.
- **The overlay is also the keyboard route, and must stay one.** It is
  focusable, so Tab reaches every unlocked sticker; arrow keys emit
  `moveRequested` and Shift+arrows `resizeRequested`, which the board commits
  through `moveSticker` / `setStickerGeometry` — the same clamp and collision
  policy as a drag, no ghost. A focused overlay paints a solid border instead of
  a dashed one, and carries an accessible name (the sticker title) plus a
  description of the keys. Direct manipulation removed the header Move menu and
  the resize dialog, which were the only keyboard-operable affordances; do not
  remove this replacement without providing another one. Keyboard input is inert
  while a mouse session owns the geometry.

`StickerDragOverlay` and `StickerDropIndicator` are leaf presentational widgets:
**no `ServiceLocator`** (precedent `InlineBanner`). The board resolves the accent
(`base#info#fg`) and invalid (`base#error#fg`) colors from `ThemeService` with a
`QPalette` fallback and injects them; both widgets paint with `QPainter` and
never touch a stylesheet, so nothing here can trip (or need to dodge) the
hardcoded-color gate. The centre move affordance is the themed `move.svg` icon,
tinted with the accent and injected the same way (`setMoveIcon`) — the overlay
cannot resolve a theme icon itself. `DashboardBoard::refreshEditModeColors()`
re-injects both on a theme change; without it live overlays keep the old accent.

While a drag targets rows below the occupied extent, the board reserves them via
`m_dragRowReservation` and re-runs `applyRowSizing()`, otherwise the container
has no height there and the ghost is clipped. The reservation only extends
`maxRow`; per-row height stays `kRowUnitHeight` so frames keep matching their
cells exactly.

### Other

- `LocationList2` — results list (search hits, backlinks, etc.)
- `FindAndReplaceWidget2` — in-editor find/replace bar
- `AttachmentPopup2` — attachment management popup
- `WordCountPopup2` — word/character count display
- `NotificationButton2` / `NotificationPopup2` — toolbar notification button + popup (see below)

## Notification System

The in-app notification UI is the **View** layer over `NotificationService` (data/signals only, `src/core/services/notificationservice.{h,cpp}` — Qt-Widgets-free). Producers are wired in `NotificationRouter` (`src/controllers/notificationrouter.{h,cpp}`) and `UpdateController`; deciding which subsystems emit is out of scope of the widgets.

Three surfaces, one rule each:

- `NotificationToast` (`notificationtoast.{h,cpp}`) is the **transient** surface for `Attention::Interrupt`. It is a plain **child `QFrame` of `MainWindow2`**, anchored bottom-right of the central widget — NOT a `QMenu` and NOT a `Qt::Tool` top-level. A child widget cannot take window activation, so an arriving toast can never eat the user's keystrokes; being a child (rather than a `Qt::Tool` window) also avoids the Windows native-unmap-on-deactivate quirk, multi-monitor clamping and taskbar overlap.
- `NotificationButton2` (`QToolButton`) lives on the settings toolbar immediately after the Settings menu. It paints a red badge with `NotificationService::activeCount()` and refreshes its bell icon on `ThemeService::themeChanged`. It **does not auto-show the popup** — `showPopup()` is called on click, or by `MainWindow2` forwarding `NotificationToast::popupRequested`.
- `NotificationPopup2` (extends `ButtonPopup`) is the click-to-open **notification centre**: messages newest-first with severity icon + title + text + optional collapsible "Details" + optional progress bar + per-message action buttons + Dismiss, in a height-capped `QScrollArea`, under the shared `TitleBar` holding "Notifications" and Clear All. Do NOT hand-roll a titlebar.

Popup and toast action buttons form a full-width vertical stack in producer order, with 4px
spacing. The popup's generic Dismiss, when needed, stays last. Do not add a leading stretch
to the action layouts; narrow notifications must not squeeze several buttons into one row.

Toast sizing chooses the width within the anchor first, then uses the polished layout's
`totalHeightForWidth()` so wrapped text and styled action buttons keep their full height.
Visible toasts remeasure after `LayoutRequest` (including font/theme changes); retired actions
are hidden before deferred deletion. Keep this independent of startup delays. Regression:
`test_notificationtoast::test_wrappedOfferFitsAfterLayoutChanges`.

The popup list has a minimum height of 12 font line spacings, clamped to its screen-height cap.
Keep this floor on the scroll area so the `QWidgetAction` size hint reserves usable list space.

### Attention → surface routing (owned by `NotificationToast`)

The routing table lives INSIDE the toast rather than in `MainWindow2`, so it is unit-testable against the real widget instead of a duplicated copy. `MainWindow2` injects the two window-policy inputs:

- `setCanShowInWindow(...)` — must be `isVisible() && !(windowState() & Qt::WindowMinimized)`. **`isVisible()` alone is not enough**: a minimized top-level window is still logically visible, so an in-window child would be "shown" where the user cannot see it.
- `setFallbackSink(...)` — where an `Interrupt` goes when the above is false. `MainWindow2` routes it to `QSystemTrayIcon::showMessage()` (title + text only; a balloon carries no actions and cannot be retracted).

| Signal | Condition | Toast action |
|---|---|---|
| `messageAdded` | `Interrupt` | show (or fall back to the sink) |
| `messageAdded` | `Passive` | nothing |
| `messageUpdated` | shown id, `Interrupt` | refresh content, **do not** restart the timer |
| `messageUpdated` | shown id, `Passive` | **hide** (the producer downgraded it; leaving stale interrupting content up would show a stale action button) |
| `messageUpdated` | any other id | nothing |
| `messageDismissed` / `messageRemoved` | shown id | hide |
| `messagesCleared` | always | hide |

**A `messageAdded` carrying `Interrupt` is the ONLY thing that raises the toast.** A producer that must re-interrupt an ongoing incident calls `NotificationService::renotify()`, which removes the old generation and posts a new one. See `src/core/services/AGENTS.md` § NotificationService for why there is no escalation signal.

`renotify()` always changes the id, so it necessarily runs `messageRemoved(old)` → hide, then `messageAdded(new)` → show. Under the current GUI-thread-only producer contract both deliveries are direct and synchronous, so the pair completes before a repaint and no blank frame is rendered. **Keep these plain `hide()`/`show()` calls** — adding a fade, animation or deferred teardown would turn that into a visible flicker. The accepted cost of this two-signal protocol is that a *visible* popup rebuilds twice and the badge recomputes twice per `renotify()`.

### Progress and in-place updates

A message renders a `QProgressBar` when `NotificationMessage::m_progressIndeterminate` is
set (range `0..0`, busy indicator, wins over the permille) or `m_progressPermille >= 0`
(range `0..1000`, clamped). Permille rather than percent, so a long-running producer with a
byte count still moves the bar smoothly.

The popup rebuilds on `messageAdded` / `messageUpdated` / `messageDismissed` /
`messageRemoved` / `messagesCleared` / `themeChanged`, but **only when it is already
visible**. `messageAdded` is in that list deliberately: nothing auto-pops any more, so
without it an open popup would go stale.

`NotificationAction::m_dismissOnTrigger` (default `true`) controls whether triggering the
action dismisses the message. Producers that keep updating one message in place set it
`false`.

`m_details` is rendered as a collapsible disclosure in the **popup list only** — never in
the toast or the tray balloon, both of which must stay small. It is the home for the error
blobs that used to be a `QMessageBox::setDetailedText` (or were lost to `qWarning`).

### Per-severity accent

Rows and the toast set `PropertyDefs::c_state` (`info` / `warning` / `error` / `success`),
driven by the shared `*[State="..."]` rules every theme defines, and tint their severity
icon with `@base#<state>#fg`. When adding a theme, carry all four states plus a
`vnotex--NotificationToast` block forward; `tests/core/test_theme.cpp`
(`testInterfaceQssFullyResolved`) is the gate.

### Lifetime-safety rules (MUST FOLLOW)

`NotificationAction::m_callback` is arbitrary application code. Neither the popup nor the toast keeps a copy of it across a rebuild:

- Rows are rebuilt from `service.messages()` on every show and on the signals above, so a stale row's callback can never fire after `clearAll()`.
- Action buttons capture only the message id + action index and re-resolve the callback from the **current** service state at click time (a cleared/dismissed/removed message becomes an inert no-op).
- The callback AND its `m_dismissOnTrigger` flag are snapshotted in that **same** lookup, before the callback runs. Do NOT re-resolve the action index afterwards: a callback may synchronously replace the action vector, so a second lookup would read a different action's flag.
- Because a callback may synchronously destroy the widget, every post-callback access to `this`/`m_services` is guarded with a `QPointer`. The callback may also have already triggered a rebuild via `messageUpdated`, so nothing after it may touch the row widgets that existed when the lambda started.

`Duration` controls only auto-hide (`Short` 3 s, `Medium` 10 s, `Long` 60 s, `Persist` = capped at 30 s **on the toast only**, so a toast is never permanently stuck); it does NOT affect memory retention. Messages stay in the in-memory list until dismissed, cleared, or evicted by the retention cap.



## Inline Notification Banners

Use `InlineBanner` (`src/widgets/inlinebanner.{h,cpp}`) for any inline
notification strip — an in-editor prompt above the content, a "results
truncated" warning above a list, a dialog-level notice. Do NOT hand-roll a
`QLabel` with an inline stylesheet; that is exactly the drift this class
replaces (it previously existed twice, in `LocationList2` and the legacy-image
bar, with copy-pasted `#FFF3CD` / `#856404` hex that looked wrong in all six
dark themes).

`InlineBanner` is a **pure view**: a wrapping message plus zero or more trailing
action buttons. It takes no `ServiceLocator` — it has no service needs, matching
the other leaf presentational widgets (`EncodingButton`, `StatusBar`). Consumers
own all policy.

```cpp
auto *banner = new InlineBanner(InlineBanner::Severity::Warning, tr("..."), this);
connect(banner->addActionButton(tr("Fix It")), &QPushButton::clicked, this, &X::onFix);
addTopWidget(banner);   // ViewWindow2 host; or any QLayout elsewhere
```

`addActionButton()` returns the `QPushButton` it created (the
`QDialogButtonBox::addButton` convention) so the caller connects it directly —
there is no index bookkeeping and no signal the banner has to re-emit.

For a feature-specific banner, subclass it and keep the copy plus the named
intents in the subclass (see `LegacyImageMigrationBar`). Never put the strings
in the hosting view window.

### Theming (do not bypass)

Severity is published as the `BannerSeverity` dynamic property
(`PropertyDefs::c_bannerSeverity`, values `info` / `warning` / `error`), set via
`WidgetUtils::setPropertyDynamically` so the style engine repolishes. Every
bundled theme styles it:

```qss
vnotex--InlineBanner { background-color: @base#normal#bg; ... }
vnotex--InlineBanner[BannerSeverity="warning"] { border-left: 3px solid @base#warning#fg; }
```

The block uses **only** `@base#` tokens, because those are the only ones every
theme defines — `native` has no `widgets.qwidget` section, and only `danger`
has a background role, so info/warning/error are carried by the left rule
rather than a tinted fill.

**When adding a theme, carry the `vnotex--InlineBanner` rules forward.** A
missing palette key does not fail loudly: `Theme::translateStyleByPalette` logs
a `qWarning` and leaves the literal `@base#...` in the stylesheet, after which
Qt's CSS parser silently drops the declaration. Two data-driven gates in
`tests/gui/test_themeservice.cpp` cover this for all 12 themes —
`interfaceQssFullyResolved` (no unresolved token survives) and
`interfaceQssStylesInlineBanner` (the selector and both severity rules exist).

`InlineBanner` sets `Qt::WA_StyledBackground`; without it a bare `QFrame`
subclass ignores `background-color` from the global stylesheet.

Note that the primary instance copies themes into `<appData>/themes` after
acquiring `SingleInstanceGuard`; rejected secondary launches never mutate the
resource tree. Themes are refreshed only when the per-folder stamp
`<appData>/themes/.vnote-extra-version` does not match
`ConfigMgr2::c_version`, so QSS edits reach an existing installation only at the
next version bump (`scripts/update_version.py` handles that). The stamp is
written by `FileUtils2::installVersionedDir` **only after the folder copied
completely**, which is what makes a partial copy retry on the next launch
instead of being remembered as done; deleting the stamp (or the folder) forces a
re-copy at the next start. For local work, run with `--watch-themes` and edit
the deployed copy.

## No Hardcoded Colors in C++

**Never put a literal color in a `setStyleSheet()` call.** VNote ships 12
themes, 6 of them dark, and the global stylesheet is applied on `QApplication`
(`main.cpp:725`) and re-applied on every theme change. A hardcoded
`background-color: #FFF3CD` is correct only in whichever theme its author
happened to be running, and it cannot follow a theme switch.

This is enforced: `tests/utils/test_hardcoded_color_drift.cpp` parses every
`.cpp`/`.h` under `src/`, extracts the string literals (comment-aware, raw-string
aware, and **coalescing adjacent literals** the way the compiler does), and fails
when one contains **both** a CSS color property and a literal color value — a
`#hex`, a numeric `rgb()/rgba()/hsl()/hsla()/hsv()/hsva()`, or any name in
`QColor::colorNames()` except `transparent`.

Use, in order of preference:

| Need | Do this |
|---|---|
| A notification strip | `InlineBanner` (see above) — already themed |
| Severity-colored **text** | Set the `SeverityText` property (`PropertyDefs::c_severityText`, values `info`/`warning`/`error`) via `WidgetUtils::setPropertyDynamically`; every `interface.qss` maps it to `@base#{info,warning,error}#fg`. An unset/empty value falls back to the normal color. |
| Muted / secondary / hint text | Set the `MutedText` property (`PropertyDefs::c_mutedText`, value `true`). Add italics with `QFont::setItalic`, not QSS. |
| Anything else static | Add the rule to each theme's `interface.qss`, selecting on the class name (`vnotex--YourWidget`) or a dynamic property. This is the only option that re-themes for free. |
| A color computed at runtime | `ThemeService::paletteColor("widgets#foo#bg")` interpolated with `.arg()`, as in `NavigationMode::generateNavigationLabelStyle`. A style string whose color comes from a `%N` placeholder is not flagged. |

**Do NOT use `setEnabled(false)` to mute text.** It advertises
`QAccessible::State::unavailable` for what is ordinary informative text, and it
does not even work here: every theme styles `QLabel { color: ... }`
unconditionally with no `:disabled` variant, so the palette's disabled role
never reaches the label. An attribute selector such as `*[MutedText="true"]`
outranks the plain type rule, which is why the property works where the disabled
state does not.

`MutedText` resolves to each theme's dedicated `base.muted.fg`, **not** to
`base.disabled.fg`. The disabled role is tuned for disabled *controls* and is
far too faint for enabled text — on `solarized-light` it is `#DAD3C2` over
`#FDF6E3`, about **1.38:1**. The `base.muted.fg` values are derived by blending
the theme's normal foreground toward its background until the WCAG contrast
floor is hit, and `TestThemeService::mutedTextIsReadable` asserts the resolved
ratio per theme: at least `min(4.5, contrast(normal.fg, normal.bg))`, and never
*more* contrast than normal text. (`native` is skipped — it takes the OS's own
muted color from the system palette at runtime.) When adding a theme, add
`base.muted.fg` and let that test tell you whether the value is legible.

What is **not** an offender, and is not flagged:

- A color literal used as **data** rather than chrome — the mark-node swatch
  palette (`../controllers/notebooknodecontroller.cpp`), the notebook avatar colors
  (`notebookselector2.cpp`), and `CommentColorSwatch`
  ([`../gui/AGENTS.md § CommentColorSwatch`](../gui/AGENTS.md#commentcolorswatch)),
  which paints the comment-colour chip with `QPainter` and offers colors *to*
  the user.
- A colorless style string, e.g. `"QLabel { font-style: italic; }"`. (Prefer
  `QFont` anyway; and for the menu indicator use the `NoMenuIndicator` property
  documented above, not an inline stylesheet.)

Known scope limits, so nobody mistakes a green build for a proof: the gate
covers **stylesheet strings only**. A `QColor` painted directly in a
`paintEvent` or a `QStyledItemDelegate` is out of scope, and a color assembled
at runtime from a non-literal constant is indistinguishable from the legitimate
`paletteColor()` pattern without real type analysis. Those still need review.

If you genuinely need a literal, append `// hardcoded-color-allow: <reason>` to
any line the literal spans. Use it sparingly — every existing case was
removable.

## Every Palette Token Must Exist in Every Theme

`ThemeService::paletteColor()` returns an **empty string** for a token no theme
defines — it only `qWarning`s. Interpolated into a stylesheet, Qt then drops the
declaration; handed to `QColor`, the color is invalid.

`tests/core/test_theme.cpp::testCppPaletteTokensDefined` scans `src/` for every
string literal shaped like a palette path (`base#…`, `widgets#…`, `palette#…`)
and fails the build if any bundled theme does not resolve it. It is shape-based,
so bare `"..."` literals, `QStringLiteral(...)` and file-scope `c_*` constants
are all covered. Its sibling `testInterfaceQssFullyResolved` does the same for
tokens named in `interface.qss`; both share one resolver so they cannot drift.

Adding a token means adding it to **all** themes under
`src/data/extra/themes/`. Prefer an existing role — `base#normal#border`, not a
new `base#border`. `native` is the smallest palette (no `base.content`, no
`base.hover`); a copy-paste from `pure` will produce dangling refs the gate
catches. Themes that declare `"backfill-system-palette": true` may leave
`@palette#active#<role>` / `@palette#disabled#<role>` leaves to
`ThemeUtils::backfillSystemPalette`, but only for the roles that function
actually creates — `@palette#inactive#…` and a misspelled role both fail.

If the token is a deliberate **probe** with its own fallback, call
`ThemeService::optionalPaletteColor()` (no warning) and append
`// palette-token-optional: <reason>` to any line the literal spans.
`DockWidgetHelper::getDockIcon` is the reference case.

## MVC Rule for Widgets

See [MVC Rules](../../AGENTS.md#mvc-rules-must-follow) — Key rule for widgets: **All layers receive `ServiceLocator&`** via constructor injection (enables DI and testing).

Widgets are the **View** layer. They display data and emit signals but **MUST NOT** modify data directly. Business logic belongs in controllers; data access belongs in services.

## ViewArea2 Framework

For ViewArea2 framework design decisions (splitter orientation, session layout persistence, etc.), see [Key Design Decisions (ViewArea2 Framework)](../AGENTS.md#key-design-decisions-viewarea2-framework).

The orchestrator for all open/close/split/move operations is `ViewAreaController` in `../controllers/`.

## NotebookExplorer2: Sync Button State

`NotebookExplorer2::updateSyncButtonState` (`src/widgets/notebookexplorer2.cpp:1512-1665`) paints the per-notebook sync button and Sync Info menu. It classifies the current notebook into one of the 8 sync states (see [Sync State Model](../core/services/AGENTS.md#sync-state-model)) and sets the `partialSyncConfig` QWidget property, which downstream QSS reacts to.

### Classifier

`partialSyncConfig` is set to `true` for any non-ready state inside the `syncEnabled && syncReady` branch (`notebookexplorer2.cpp:1614-1628`):

| State | Detected by | Reason |
|---|---|---|
| S1 (no URL/backend) | `syncEnabled && (backend.isEmpty() || remoteUrl.isEmpty())` | Incomplete disk config |
| S2 (PAT missing) | `syncEnabled && syncReady && !credStore->hasCredentials(id)` | Disk-complete but no keychain entry |
| S4 (not registered) | `syncEnabled && syncReady && !syncSvc->isSyncRegistered(id)` | Disk-complete, PAT present, but vxcore runtime never registered |
| S5 (ready) | `syncEnabled && syncReady && hasCredentials && isRegistered` | partialSyncConfig=false; tooltip "Sync Now" |

Use `SyncCredentialsStore::hasCredentials(id)` (cached, paint-safe per W2.T0) instead of `retrieveCredentials`. Keychain access on every paint event is too expensive. Use `SyncService::isSyncRegistered(id)` (synchronous runtime query) for S4 detection.

Do not rename or remove the `partialSyncConfig` property: downstream QSS depends on it.

### Tooltip Variants

The button tooltip changes per state to give the user actionable guidance:

| State | Tooltip | Action on click |
|---|---|---|
| S5 | "Sync Now" | Triggers sync |
| S1/S2/S4 (partial) | Includes "credentials" or "initializ" hint | Opens `NotebookSyncInfoDialog2` in dialog's auto-detected mode |
| S0 | "Enable Sync" | Opens `NotebookSyncInfoDialog2` with `setBootstrapMode(true)` and empty fields |
| Reconcile error | Existing tooltip + `"Last sync init failed: error code %1"` appended | Same as the underlying partial/ready state |

The reconcile error code is stored in `m_lastReconcileError` (in-memory `QHash<QString, int>`, `notebookexplorer2.h:201`) populated by `SyncService::reconcileFinished` (`notebookexplorer2.cpp:130-140`) and cleared on `syncFinished` success or notebook switch. No persistence to disk; no toast/modal.

### Re-enable UI Affordance for S0

Without this affordance, users who disable sync can never re-enable without recreating the notebook. The Sync button and Sync Info menu remain visible AND clickable for S0 notebooks (`notebookexplorer2.cpp:1602-1635`):

- Button enabled regardless of `syncEnabled`; label changes to "Enable Sync" when `syncEnabled == false`.
- `onSyncButtonClicked` branches on `!syncEnabled` → opens `NotebookSyncInfoDialog2` with `setBootstrapMode(true)` (dialog hides the Disable button in this mode).
- Sync Info menu action enabled regardless of `syncEnabled` (was previously `setEnabled(syncEnabled)`).

The dialog's bootstrap-mode dispatch (`notebooksyncinfodialog2.cpp` accept/apply handlers) routes the user's inputs through `NotebookSyncInfoController::bootstrapApply` rather than `applyChanges`, performing the atomic enable that takes a clean S0 to S5 in one shot.

## Widget Construction Pattern

The migration off the legacy singleton architecture (`VNoteX::getInst()`, `ConfigMgr::getInst()`, the legacy `MainWindow`/`Buffer`) is complete; those types have been removed. All widgets, controllers, models, and views take their dependencies via constructor injection with `ServiceLocator&`. Follow this pattern for new code:

```cpp
// Receives dependencies via constructor
class MyWidget : public QWidget {
  Q_OBJECT
public:
  explicit MyWidget(ServiceLocator &p_services, QWidget *p_parent = nullptr);

private:
  ServiceLocator &m_services;

  void doSomething() {
    auto &config = m_services.get<ConfigCoreService>();
    auto &notebooks = m_services.get<NotebookCoreService>();
  }
};
```

### Checklist for a new widget

- [ ] Add `ServiceLocator &p_services` as the first constructor parameter
- [ ] Store reference: `ServiceLocator &m_services`
- [ ] Resolve dependencies via `m_services.get<XxxCoreService>()` — never global state
- [ ] Have the parent widget pass its `ServiceLocator&` down
- [ ] Register the file in the relevant `CMakeLists.txt`
- [ ] Write a unit test with mock services

## Related Modules

- [`../core/AGENTS.md`](../core/AGENTS.md) — ServiceLocator, services injected into widgets
- [`../controllers/AGENTS.md`](../controllers/AGENTS.md) — Controllers that handle widget-initiated actions
- [`../views/AGENTS.md`](../views/AGENTS.md) — Views embedded in widgets
- [`../gui/AGENTS.md`](../gui/AGENTS.md) — GUI services and utilities used by widgets
- [`../../AGENTS.md`](../../AGENTS.md) — Architecture overview, MVC rules, ViewArea2 design decisions

## Comment dock (`CommentPanel` + `CommentProvider`)

The comment dock is a deliberate clone of the Outline dock's shape, so that adding comments to a
second file type needs no dock work at all.

- `ViewWindow2::isCommentsSupported()` defaults to false. PDF and file-backed, unencrypted
  Markdown views opt in. Markdown highlights are sidecar data, not `==` markup.
  `getCommentProvider()` returns null by default. `MainWindow2` switches providers before updating
  visibility on `currentViewWindowChanged`, so pending edits flush to the original provider.
  Unsupported views (including no current view) hide Comments and disable its dock/menu toggle.
  Supported views with empty comments keep the dock/menu toggle enabled but do not auto-show
  Comments (and hide it if the last comment is removed). Switching to a supported note with
  comments, or adding the first comment, shows Comments, except while Expand Content Area hides
  non-floating, non-kept docks. Startup restoration and expand/collapse apply the same gate.
  Remembered Comments dimensions are applied only after its dock is shown and laid out;
  unsupported views must not replace them with hidden or pre-layout geometry.
- `CommentProvider` is a pure DATA + SIGNALS object. It holds a `CommentSet` and a selection, and
  carries the view's intents (`activateRequested`, `textEditRequested`, `colorChangeRequested`,
  `deleteRequested`) outward. **It never writes the store and holds no service** — every mutation
  belongs to `CommentController` (`src/controllers/`), per the "views never modify data" rule.
- `CommentPanel` is a pure view over whatever provider it currently holds. Two details are
  load-bearing: it guards every programmatic repaint with `m_updating` so a `setPlainText` /
  `setCurrentIndex` cannot echo an intent straight back, and it **flushes a pending keystroke
  before switching providers**, or the edit would be applied to a different file's comment.
- A comment whose `anchor.type` this build does not implement is listed (with an explanatory
  tooltip) but not rendered on the page. It is still carried through `comments.json` untouched.
- **The dock is a destination, not an entry point.** In Markdown, select text in Edit, Read or
  the split preview and choose **Highlight** on the toolbar. The arrow chooses
  the color. With no selection, click **Highlight** to highlight successive selections until
  you click it again or press Esc. Use the dock to add a note, change color, delete or navigate.
  If all the text was deleted or cannot be
  located reliably, select new text and use **Reattach to Selection** on the detached comment.
  Comments on a PDF are created on the page:
  select text, right-click, **Highlight ▸ <color>** (`PdfViewer::contextMenuEvent` emits
  `highlightSelectionRequested`, which `PdfViewWindow2` routes to the adapter). Alt+drag is a
  shortcut only. A `pdf-freetext` box is additionally edited **on the page** — its body is
  `Comment::m_text`, so the dock editor and the box's inline editor are the same operation
  (see [pdf.js AGENTS.md § The Text tool types ON THE PAGE](../data/extra/web/pdf.js/AGENTS.md)).
  If you add comments to another file type, give it a discoverable affordance too —
  an empty dock with no visible way to fill it reads as a broken feature.

Adding a dock is four edits — `DockType` enum (order must match `m_docks`), `MainWindow2::setup*`,
`MainWindow2::getDockWidget()`, `DockWidgetHelper::setupDocks()` + `iconFileName()` + an icon in
`src/data/core/icons/` registered in `core.qrc`.

Store contract: [`../core/services/AGENTS.md` § Comment store](../core/services/AGENTS.md#comment-store-commentsjson).