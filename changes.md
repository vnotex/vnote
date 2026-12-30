# Changes

## v5.0.0
This major release introduces Momo quick-capture memos, a new calligraphic app icon, the 2026 Year in Review report, and **Add as TODO** / **Promote as Attachment** editor workflows on top of VNote 4.22.0:

* **Momo quick capture**
    * Add the native **Momo** (`.momo`) file type for Markdown-backed quick memos with a centered Capture composer and a Browse mode featuring virtualized memo cards, a tag tree, date and tag filters, search, sorting, inline editing and copy feedback
    * Add the **Momo** quick-capture sticker to the Dashboard (`Ctrl+Enter` to record into an automatic default `My Momos.momo` file or a chosen `.momo` file)
* **Visual identity, Year in Review and themes**
    * Introduce VNote's new calligraphic app icon and README wordmark ([#2802](https://github.com/vnotex/vnote/pull/2802))
    * Open a dynamic **2026 Year in Review** Markdown report automatically on upgrade when 2026 activity data exists (also available from the Help menu), summarizing activity, notebooks and workflow footprint with Mermaid charts while keeping protected notes private
    * Add a **Browse Online Themes** button in Settings, restore `QTabBar` scroll arrow buttons across all themes, refine Aurora code-block line-number styling and font weights, and remove the built-in `latex-light` and `latex-dark` themes
* **TODO and note workflow**
    * Add **Add as TODO** to editor context menus across Markdown, AsciiDoc, Rich Text, Typst and Plain Text notes, creating tasks with a source back-link
    * Add **Promote as Attachment** to editor context menus across Markdown, AsciiDoc, Rich Text, Typst and Plain Text notes, prefilling the current file suffix
    * Prompt to create separate tasks when pasting multi-line text in the TODO editor, add **Remove Due Date** and rename **Copy Task Title** to **Copy Title** in the task context menu, and migrate TODO parsing and mutations to vxcore's semantic backend
* **Editors, previews and Rich Text**
    * Persist **Live Preview** and **In-Place Preview** toggles for Markdown and Typst notes, fix initial `EditPreview` splitter distribution, and align **Copy In-Place Preview** across Markdown, AsciiDoc and Typst
    * Place the editor **Highlight** context action in its own menu group
    * Add **Remove Link** to the Rich Text link context menu, animate GIFs in the Rich Text image preview overlay, and refine Rich Text editing (exiting link format after link text, retaining format when deleting to line start, preserving cursor position on format undo, normalizing code-block copy/paste, and clearing selection after Markdown table inline formatting)
* **Export, sync, updater and fixes**
    * Prevent argument injection in custom export commands and preserve code-block backgrounds in `wkhtmltopdf` exports ([#2819](https://github.com/vnotex/vnote/pull/2819))
    * Resume interrupted on-disk Git sync rebases cleanly on conflict resolution after restart, and preserve `SystemDefault` TLS with retries for transient Windows updater download failures
    * Reopen external files properly and parse shortcuts as `PortableText` ([#2820](https://github.com/vnotex/vnote/pull/2820)), hide the floating United Entry popup when minimizing or deactivating the window, and enlarge the prewarmed Markdown viewer surface
* **Translations**: Updated the Simplified Chinese (zh_CN), Japanese (ja) and Korean (ko) catalogs for VNote and VTextEdit. The bundled m3 catalogs are unchanged

## v4.22.0
This release introduces the Aurora themes as the new default, faster and leaner Markdown reading, unified image viewing with animated GIF support, and smoother navigation across editors on top of VNote 4.21.0:

* **Themes and appearance**
    * Introduce **Aurora Light** and **Aurora Dark** themes with refined typography, indicator icons, pill-styled outlines and dock headers, and set **Aurora Light** as the new default theme (existing profiles using `pure` are migrated automatically)
    * Improve WCAG contrast, focus rings and reader CSS for the `pure` and `moonlight` themes
    * Refresh toolbar button sizes and layouts cleanly on live theme switches, and skip redundant remote theme downloads when the installed commit is already up to date
* **Markdown reading and pasting**
    * Keep Markdown content visible across Edit/Read mode switches, reuse settled readers, keep the two most recent hidden readers warm, release Qt Quick scene graphs when hidden, and eliminate the initial scrollbar flash
    * Convert Microsoft Word OMML formulas to TeX, merge adjacent inline formatting runs, and show a status bar indicator during **Parse to Markdown and Paste**
    * Enable native VB.NET and VBA syntax highlighting for fenced code blocks
* **Image viewing and context menus**
    * Unify Markdown and AsciiDoc image previews onto the native `ImageViewer` overlay, add animated GIF playback in image viewers, and fix the Markdown editor getting stuck blank when switching tabs during **View Image**
    * Align link and image context menus and `Ctrl+Click` image viewing across Markdown, AsciiDoc, Rich Text and Typst editors, including image actions inside Markdown table cells
* **Rich Text and navigation**
    * Support `#` heading search in the **Insert Link** dialog for Rich Text notes, and strip section numbers from generated self-file heading link titles
    * Normalize pasted HTML font sizes so pasted tables zoom properly, keep multiline pasted text inside code blocks, disallow custom text styling inside code blocks, and fix selection formatting state and text-color selection collapse
    * Add per-window position history navigation (`Alt+Left` / `Alt+Right`), support `Ctrl+Up` / `Ctrl+Down` scrolling across all views, and add a **Collapse All** button to the Notebook Explorer title bar
* **Translations**: Updated the Simplified Chinese (zh_CN), Japanese (ja) and Korean (ko) catalogs for VNote and VTextEdit. The bundled m3 catalogs are unchanged

## v4.21.0
This release adds Markdown tag suggestions, a command-line client and custom theme installation on top of VNote 4.20.0:

* **Markdown tags**
    * Inline `#tags` stand out in Edit and Read modes. Find notes by inline tags, nested `#project/topic` paths or YAML `tags` in the Tags explorer and tag search
    * See where each tag comes from in the toolbar and batch tag pickers. Edit inline and YAML tags in the note, or apply tags from other notes as manual tags
    * Type `#` to see matching notebook tags in the `Ctrl+N` popup. Press Enter or Tab to insert a tag, or Esc to keep typing. Turn off **Suggest tags when typing #** in Markdown Editor settings to keep only manual completion
* **Command line**
    * Use `vnote-cli` to browse, search and edit notes, manage notebooks, folders and tags, and move notes to or from the recycle bin
    * Work with the running desktop or access saved notes while VNote is closed. API clients need separate permissions for offline reads and writes, and VNote must exit normally before offline access
* **Themes**
    * Install themes from a local folder or a GitHub or Gitee repository. Update the selected remote theme or delete custom themes in Settings
* **Tables and editing**
    * Move, copy, cut and paste rows and columns, or resize the whole table in Markdown and AsciiDoc previews and the Rich Text editor
    * Insert a line break with `Alt+Enter` in a table preview. Editing a tall table now keeps your scroll position
    * Keep merged cells as HTML when pasting into Markdown, and paste as plain text in Rich Text notes
    * See matching text highlighted across the editor and previews when you select text in either one
* **Highlights, Vi and tasks**
    * Add highlight comments to AsciiDoc notes. Right-click selected text in Markdown or AsciiDoc to highlight it in Edit or Read mode
    * Replace text with `:s` in Vi mode, jump back with double backticks or `''`, and select paragraphs and sentences more reliably in Visual mode
    * Tasks added with Quick Add in the Planned view now default to today
* **Translations**: Updated the Simplified Chinese (zh_CN), Japanese (ja) and Korean (ko) catalogs for VNote and VTextEdit. The bundled m3 catalogs are unchanged

## v4.20.0
This release adds native AsciiDoc notes, Markdown highlight comments and images in TODO tasks on top of VNote 4.19.0:

* **AsciiDoc notes**
    * Write AsciiDoc with syntax highlighting, in-place previews and a dedicated reading view. Choose how much markup to hide with four presets independent of Markdown
    * Navigate headings in the outline, explore note links in the graph and choose whether to load remote images
    * Export to HTML or PDF, or save the AsciiDoc source with its local images
* **Markdown highlights and tables**
    * Highlight text and add comments in Edit, Read or split preview. Highlights follow edits without changing the Markdown source or exported documents
    * Reattach a detached comment by selecting the corresponding text in the note
    * Edit Markdown and AsciiDoc tables directly in the preview. Paste or drop images into cells, insert links and follow them with `Ctrl+Click`
* **TODO tasks and attachments**
    * Paste or insert images in task notes, preview them in place and clean up unused images
    * Archive completed tasks with their attachments and images. Shared files stay in the original note. Undo restores the tasks without deleting the archive
* **Rich Text, Typst and Vi**
    * Automatically number Rich Text headings, copy heading links and clear formatting without removing embedded objects
    * Insert tables and format Typst text from the toolbar, and copy rendered previews from the context menu
    * Keep Vi search matches highlighted, see the match count and read status messages without losing the search prompt
* **Navigation and fixes**
    * Assign a shortcut to Links Graph and open newly created link targets in an editable preview
    * Fix image paths in Markdown Cross Copy and preserve unsaved edits when saving or closing notes open in multiple views
    * Show more detail when explorer operations fail and fix renaming files and folders on Windows when only the letter case changes
* **Translations**: Updated the Simplified Chinese (zh_CN), Japanese (ja) and Korean (ko) catalogs for VNote and VTextEdit

## v4.19.0
A feature release with native Rich Text notes, customizable shortcuts, pinned tabs, restored reading positions and a Windows ARM64 package on top of VNote 4.18.0:

* **Rich Text notes**
    * Create and edit `.vhtml` notes with fonts, text and background colors, task lists, tables, resizable images and code blocks
    * Adjust line spacing, image width and code wrapping in Settings, and switch themes without saving theme colors into the note
    * Insert images and links by pasting or dragging, edit links in place, and use `Ctrl+Click` to preview a link
    * Navigate headings in the outline or outline mind map, explore connections in the links graph, and export to Markdown, HTML, PDF or custom formats
* **Shortcuts and navigation**
    * Search Settings → Shortcuts to record, clear or restore bindings and check for conflicts. Apply changes and restart VNote to use them
    * Open the text color palette with `Ctrl+Shift+C` and the background or fill palette with `Ctrl+Shift+B` in Rich Text notes and mind maps
    * Pin tabs to keep them together and protect them from bulk closing or reuse. VNote remembers pinned tabs per workspace and resumes file positions across editors and splits
    * Open notes with `Shift+Enter` without moving focus out of the explorer or file list
    * List current-folder candidates before typing a query with the `f` alias in United Entry, and enable `list_all` for other search aliases
* **TODO and mind maps**
    * Duplicate tasks, copy task titles and copy entire lists as plain text
    * Match task destinations to the lists explorer, reset the quick-add destination when navigating and hide quick add in All Tasks
    * Keep generated list and group headings consistent across UI languages
    * Copy a mind map subtree as Markdown and choose from existing tags when tagging nodes
* **Editing and rendering fixes**
    * Preserve literal text when copying tables, mind maps and TODO content as Markdown, and use GitHub-style numbering for repeated footnote references
    * Improve selection around hidden Markdown markers, fix Vi editing and command replay, and prevent clipping of multi-digit list numbers in presentations
    * Keep pending heading jumps when the Typst compiler restarts and fix formatting and insertion shortcuts reaching the wrong editor action
* **Security**: Parse WaveDrom diagrams as JSON5 instead of executing them as code, and strengthen diagram rendering safeguards (GHSA-7c6h-3qw2-4m6w)
* **Windows ARM64**: Add a native ZIP package for manual installation and updates ([#2812](https://github.com/vnotex/vnote/pull/2812)). Update Now remains available only on Windows x64
* **Translations**: Simplified Chinese (zh_CN) and Japanese (ja) catalogs updated

## v4.18.0
A feature release with heading-anchor link search and navigation across Markdown, Typst and Mind Map notes, WebDAV collection takeover and TLS opt-out, notebook path variable expansion, Windows export-tool downloads, and editor and TODO refinements on top of VNote 4.17.1:

* **Link insertion and anchor navigation**
    * Support heading search (`#` for the current note and `<file>#` for a selected file) in the Insert Link dialog
    * Support `#slug` heading anchor navigation and Copy Link in Typst notes, and navigate the compiled PDF preview in Read mode when clicking Typst outline items
    * Match Markdown `#nodeid` anchor navigation and Copy Link in Mind Map notes
    * Defer Markdown edit-mode anchor jumps until headings are published so navigation lands reliably on freshly opened notes
* **Markdown editing and reading**
    * Add virtual bottom space to Markdown read mode
    * Support line-number click and drag selection, tagless PHP fenced code block highlighting, moderate concealment end-insertion fixes, and updated table menu translations via vtextedit
    * Respect concealment presets in `SimpleMarkdownEditor` and restore Prism-like code block padding and margin in Markdown reading view
* **TODO planner and dashboard**
    * Word-wrap long task titles in `TodoTaskView`
    * Align bottom control bar heights across TODO editor columns and align the TODO sticker add-task input with the list combobox
    * Notify when the TODOs dashboard sticker locates its default backing file
* **Sync and notebooks**
    * Add explicit opt-in WebDAV takeover for unmanaged remote collections and a WebDAV-only ignore-TLS-errors option with safety confirmation and clone support ([#2809](https://github.com/vnotex/vnote/pull/2809))
    * Expand leading `~` and environment variables (`%VAR%`, `$VAR`, `${VAR}`) in typed notebook root folder paths while keeping OS folder-picker paths literal ([#626](https://github.com/vnotex/vnote/issues/626))
    * Use cancellable read-only file search and vxcore search optimizations for raw notebooks
* **Export, external programs and build**
    * Add Windows Download buttons and helper script to download and extract `wkhtmltopdf` and Pandoc next to VNote, hiding the `wkhtmltopdf` Download button when a path is already set
    * Pass current line (`%2`) and column (`%3`) alongside file path (`%1`) to external programs and tasks ([#414](https://github.com/vnotex/vnote/issues/414))
    * Replace deprecated `ld.gold` with automatic `mold`/`lld` linker detection on Linux (`VNOTE_USE_FAST_LINKER`) ([#2811](https://github.com/vnotex/vnote/issues/2811))
* **Translations**: Simplified Chinese (zh_CN) and Japanese (ja) catalogs updated

## v4.17.1
A maintenance release with Markdown folded-preview and inline-formatting improvements, fenced code block highlight bounds fixes, explorer reload fixes, and Windows packaging compatibility on top of VNote 4.17.0:

* **Markdown editing**
    * Collapse folded previewed block headers in folding layout and render them as three middle dots (`···`)
    * Unwrap surrounding inline markers (such as `**bold**`) when typing a formatting marker over an inner selection, preserving cell selection in table previews
    * Isolate fenced code block parsing and bounds-check syntax highlights to prevent out-of-bounds highlight glitches
* **Explorer**
    * Fix nested folders failing to update or losing expansion state correctly when reloading the explorer
* **Packaging**
    * Stop bundling Windows inbox ICU stub DLLs (`icuuc.dll`, `icuin.dll`, `icu.dll`) after `windeployqt` so Windows 10 versions earlier than 1903 (such as LTSC 2019) start cleanly
* **Translations**: Simplified Chinese (zh_CN) and Japanese (ja) catalogs verified up to date

## v4.17.0
A feature release with smart link insertion, broader note-link tracking across Mind Map, Typst and TODO notes, TODO reporting and export, and Mind Map and macOS improvements on top of VNote 4.16.1:

* **Link insertion and note links**
    * Upgrade the Insert Link dialog with URL focus by default, inline candidate search (`@` for notebooks, `!` for searching or creating attachments, and keyword search or creation for notes), Tab auto-completion, folder-children listing, combined file/folder browsing and synchronized link text
    * Extend metadata-backed note-link tracking and Links Graph support to Mind Map, Typst and TODO files alongside Markdown
    * Add Details and Close actions to the Graph View unavailable-targets banner, and ignore format-only revisions during note-link repair review
* **TODO planner**
    * Add the All Tasks smart view and Report view with dated headings, plus More actions to copy or export tasks as Markdown or HTML
    * Add Sort by Completion Date and Due Next Week in task menus, replace newlines with spaces when pasting into single-line inputs, remove the redundant Add button from the quick-add row and disable the list panel context menu when no list is selected
    * Add a minimal toolbar with Attachments and Links Graph buttons, pass document context to the task-note link dialog and open task-note links (with a preview window on `Ctrl+Click`)
    * Drop the hidden source editor and lazy-initialize the task-note editor for faster TODO opening
* **Mind Map and Markdown editing**
    * Display Mind Map node notes directly inside node widgets without spurious scrollbars, add an Insert Link button to the node properties URL row and show shortcut hints on insert link/image tooltips
    * Add a Delete Table context-menu action and table Copy as HTML borders, fix a conceal crash on document reload, align editor placeholder text and viewport styling, and cache parsed editor themes by resolved content
    * Add Open Link and Copy Link handling to `SimpleMarkdownEditor`
    * Polish live-preview styles (task checkboxes and Pure theme) ([#2804](https://github.com/vnotex/vnote/pull/2804)) and restore read-mode code-block backgrounds via `--vx-code-block-bg`
* **Navigation, dashboard and interface**
    * Support snippet variables (such as `%yyyy%`, `%MM%`, `%da%`) in Quick Access paths
    * Add a Today button to the dashboard Calendar sticker navigation bar
    * Show inline search results and polish macOS UI styling
    * Preserve explorer tree expansion state across model node reloads and apply single-click activation to folder nodes
* **macOS and reliability**
    * Open files sent by macOS Finder and `open -a` ([#2807](https://github.com/vnotex/vnote/issues/2807))
    * Handle externally synced `vx.json` removals without false prompts or overwrites
* **Translations**: Simplified Chinese (zh_CN), Japanese (ja) and Korean (ko) catalogs updated

## v4.16.1
A maintenance release with faster Markdown viewer opening, lighter Graph View and autosave behavior, and more responsive search on top of VNote 4.16.0:

* **Markdown viewer performance**
    * Lazy-load optional Markdown viewer libraries (presentation reveal.js and its stylesheets, flowchart.js/Raphael, Turndown and mark.js) on first use, prune shipped lazy library entries from saved viewer resources and switch viewer initialization from `window.load` to `DOMContentLoaded`
    * Inline core Markdown viewer scripts with a strict percent-encoding budget and add a 1-slot warm viewer pool for ordinary notes while excluding encrypted notes
* **Note links, Graph View and autosave**
    * Decouple ordinary saves and autosaves from note-link snapshotting, cap autosave retries at 3 and sync note links on buffer close or replacement and when opening Graph View; surface a rebuild-database prompt on link database errors
    * Defer Graph View source snippet loading until a link arrow is selected and rename the "View links graph" tooltip to "Links Graph"
* **Search and United Entry**
    * Bound incremental search previews to `maxResults`, forward alias `stop()` to cancel ongoing searches and freeze Find result-tree updates during population
    * Avoid redundant per-line UTF-8 decoding in search results and linearize UTF-16 column scanning with mid-scan cancellation in vxcore
* **Translations**: Simplified Chinese (zh_CN) and Japanese (ja) catalogs updated

## v4.16.0
A feature release with metadata-backed note links, interactive note graph previews, unified native syntax highlighting and smoother TODO planning on top of VNote 4.15.2:

* **Note links and graph**
    * Add metadata-backed note link tracking with lazy repair when moved notes are opened, preserving user review and one-step undo
    * Add interactive read-only note graph previews replacing the Links dock, revealing direct links one hop at a time with link occurrence popups, explicit metadata refresh and pending-move recovery
    * Navigate backlinks and link occurrences by exact source positions across Markdown, text, TODO and Typst editors without text searching
    * Remove Open Windows controls from preview split corners while keeping ordinary and detached split controls unchanged
* **Syntax highlighting and Markdown**
    * Unify Markdown source, reading view and HTML/PDF export on KSyntaxHighlighting with shared native language and theme resolution
    * Highlight LaTeX and Typst display-math source without starting a browser helper
    * Remove Prism, per-theme `highlight.css` and duplicate deployed syntax/theme files in favor of the built-in indexed syntax catalog, retaining code-block copying, collapse/expand, line numbers, wrapping, generated standalone export CSS and cached catalog reuse across ordinary theme switches
    * Retain formula text during highlight initialization and stop invalidated Markdown preview batches from dispatching stale math or diagram renders
* **TODO planner**
    * Add navigation mode hints for lists, smart views, groups and tasks, including narrow-pane and read-only planners
    * Add Go to List in search result task menus, hide quick-add controls while searching and restore drafts when filters are cleared
    * Show only default tasks in the built-in Tasks entry and replace the quick-add destination combo with icon-only list and due-date popup controls
    * Support per-instance Markdown font sizing for TODO task details, initialize the hidden TODO source editor in a single pass and remove the graph toolbar from the TODO editor
* **Explorer, export and interface**
    * Import multiple selected external files and folders into the notebook index with one context-menu action
    * Share one custom style control row across HTML, HTML-backed PDF and Custom HTML exports while preserving saved choices
    * Respect the configured default open mode across ordinary note-opening paths, including links, search, history, dropped files, TODO and Typst notes
    * Keep the active note and Outline synchronized when switching to a previously hidden workspace or closing the last tab
    * Translate default United Entry alias descriptions at display time and fill missing built-in descriptions when upgrading older configurations
* **Packaging, diagnostics and reliability**
    * Build native ARM64 Linux AppImages alongside x64 with bundled minizip runtime support
    * Add opt-in note-opening performance diagnostics via `vnote.perf.noteopen.info` logging
    * Restore raw-notebook HTTP API writes with stale-write protection and keep selected task titles readable on native palettes
* **Translations**: Simplified Chinese (zh_CN) and Japanese (ja) catalogs updated

## v4.15.2
A maintenance release with steadier TODO planning, improved Markdown editing and clearer file navigation on top of VNote 4.15.1:

* **TODO planner**
    * Keep My Day actions and task-row labels correct across midnight, including expired My Day membership
    * Toggle task details by clicking the selected task again
    * Fix sidebar group drag-and-drop reordering and keep groups before ungrouped lists
    * Remember the task sort order across TODO files and restarts, with Manual available to restore document order
    * Disable document zoom in the TODO editor to keep its task layout stable
* **Markdown and images**
    * Offer Open Link and Copy Link for bare URLs in Markdown edit mode, using parsed link destinations and excluding code
    * Prevent cursor jumps at folded document tails
    * Stop the mouse release that opens the Insert Table popup from also triggering its dialog
    * Default clipboard image files to lossless PNG for new profiles and missing or invalid format settings; profiles already storing JPEG keep JPEG, now encoded at quality 100 ([#2791](https://github.com/vnotex/vnote/issues/2791))
* **Navigation and interface**
    * Add built-in file-type icons to node explorers using upstream Tabler artwork
    * Restore tree branch connector lines in the Pure theme, retaining its expand/collapse arrows
* **Translations**: Simplified Chinese (zh_CN) and Japanese (ja) catalogs updated

## v4.15.1
A refinement release with smoother TODO planning, unified editor settings and faster notebook searches on top of VNote 4.15.0:

* **TODO planner and dashboard**
    * Commit list names when editing finishes, preserving pending names when switching lists or saving
    * Expand and collapse TODO groups with a single click, and let task notes fill the available details pane
    * Add My Day icon marks beside importance stars in the TODO editor and dashboard sticker for direct membership changes
    * Remember Lists and Task details panel widths across list switches, narrow layouts and restarts, and fix cropped list emoji icons
* **Editing and interface**
    * Default note opening to Edit; upgrading from versions below `4.15.1` resets the previous opening mode to Edit, while later saved Read preferences remain respected
    * Centralize Normal, Vi and VSCode modes in shared Input Mode settings, preserving existing selections across text and Markdown editors
    * Keep empty concealed Markdown elements visible and use a sticky-note icon for mind-map node notes
    * Display Created and Modified timestamps in note and folder properties using the application locale, preserving local time and seconds
* **Search and reliability**
    * Use typed vxcore results for folder listings, search and tags to avoid in-process JSON round trips while preserving metadata, ordering and existing JSON APIs
    * Remove the ripgrep backend and use built-in search for consistent Unicode replacement and cooperative cancellation
    * Batch raw-notebook search metadata checks in the HTTP API ([#2789](https://github.com/vnotex/vnote/pull/2789))
    * Fix deleting notebook folders whose ordinary descendants have missing index metadata, while retaining protected-file and unsafe-path checks
* **Translations**: Simplified Chinese (zh_CN) and Japanese (ja) catalogs updated

## v4.15.0
A feature release with a native TODO planner, dashboard task management and refined editing and updates on top of VNote 4.14.4:

* **TODO planner**
    * Add a native, Markdown-backed `.todo` editor with a Tasks-only interface, full-width layout and automatic saving independent of the global save policy
    * Organize lists under heading-based groups, keep Default-owned lists at the top level, and support list and group dragging, duplication, descriptions and per-list emoji icons
    * Plan tasks with My Day, Important and Planned views, search and tag filters, due dates, Markdown notes and nested checklist steps
    * Edit completion, importance and My Day membership inline; use task context menus and keyboard shortcuts for common actions, dates and moving tasks between lists
    * Sort lists by importance, due date, My Day, name or creation date through list menus, with an option to return to manual order
    * Refine task details, circular checkmarks, completed-step strikethrough, count badges and collapsible Completed sections; keep sidebar navigation accessible in narrow windows
    * Archive completed tasks into sibling `.archived.todo` files while retaining notes, steps and metadata; preserve source groups and lists, and report incomplete moves without discarding the archive
* **Dashboard**
    * Add a TODOs sticker to fresh and reset dashboards, preserving existing layouts; select real lists or My Day, Important and Planned views
    * Add quick task entry, calendar-selected due-date filtering, completion and importance controls, and a collapsible Completed section shared with the TODO editor
    * Open a sticker task on double-click or Enter without navigating away when selecting it or toggling its controls; provide icon-only Edit and Settings actions
    * Remember the sticker's backing file in session configuration and create missing TODO files without overwriting existing contents
* **Editing and Markdown**
    * Add the shared formatting toolbar and configurable editing shortcuts to editable embedded Markdown editors, including TODO task notes, and fix toolbar overflow styling
    * Insert native Markdown markers with InsertMark and recover MathML formulas with simultaneous lower and upper bounds
    * Exit block quotes after two consecutive empty quote lines and insert new lines after entire collapsed blocks, including VSCode and Vi input modes
    * Default Markdown Auto Section Numbering to off for new or missing settings while preserving saved preferences and the Outline panel default
    * Hide code-block Collapse and Expand context actions while text is selected
* **Interface**
    * Scroll overflowing view tabs with mouse-wheel input without switching the active document
    * Keep shared count badges visible at the right edge of explorer trees; load directly tagged note counts lazily while preserving selection
    * Match web scrollbar colors and thumb widths to native widgets, and use active theme colors for editor status chips
* **Windows updates and reliability**
    * Offer the explicit Windows Update Now action in the manual-check dialog while keeping ordinary update checks check-only
    * Display source-appropriate release notes and show bundled notes when VNote is already up to date
    * Offer cleanup of retained Windows update backups after the user confirms the new installation works
    * Fix false image asset publication errors on Windows shared folders without file identity support, retaining no-overwrite and reparse-point checks
* **Translations**: Simplified Chinese (zh_CN) and Japanese (ja) catalogs updated

## v4.14.4
A refinement release with smoother tree navigation, more flexible Markdown editing and improved formula paste on top of VNote 4.14.2, including the changes from the aborted 4.14.3 release:

* **Navigation and tasks**
    * Add `Ctrl+G, F` for the View Window Mind Map action, configurable through `editor.core.shortcuts.MindMap`; existing profiles inherit it unless explicitly customized or disabled
    * Create a Quick Note directly when only one scheme is available, without opening the scheme picker
    * Expand or collapse task containers such as Git on double-click or Enter, including when filtering hides their children; keep leaf-task execution unchanged
* **Interface**
    * Scroll overflowing view-area tabs with vertical or horizontal mouse-wheel input, including macOS and high-resolution mice, without switching the active document
    * Show shared circular count badges at the visible right edge of Notebook, Tags, Outline and Tasks trees, keeping counts visible during horizontal scrolling and widening badges for larger counts
    * Show directly tagged note counts in Tags badges; defer tag queries while the panel is hidden or behind another dock tab, reuse unchanged results on reopening, and preserve selection during count refreshes
    * Animate expanding and collapsing Tasks, search results, Settings and United Entry trees consistently with Notebooks, Tags and Outline
    * Make tree views in every bundled theme except Native more compact with smaller indentation and horizontal spacing while preserving row height; keep inline renaming within the row and restore each tree's original spacing when returning to Native
    * Align notebook, search and task tree content with standard tree text by including theme borders and native text margins; preserve row heights and icon/count gaps
* **Editing and Markdown**
    * Default Auto Section Numbering to off in Markdown read and edit modes for new profiles and missing settings, while keeping the Outline panel default on; preserve all saved numbering preferences
    * Press Enter at the end of the second consecutive empty quote line to replace both quote lines with two plain empty lines and continue outside the block quote
    * Insert a new line after the entire collapsed block when pressing Enter at its header's end in text and Markdown editors, including VSCode and Vi input modes; Vi `o` also opens below the fold
    * Update vtextedit to keep concealed-marker cursor boundaries consistent across keyboard and Vi navigation, and skip unnecessary cursor processing when persistent concealment is disabled
    * Rename the concealment control to Markers Concealment and clarify the None, Passive, Moderate and Aggressive settings descriptions
    * Add Moderate concealment: hide supported Markdown markers and link syntax, reveal them on cursor entry, and shorten long image and reference URLs
    * Offer three Markdown editing experiences and show the choice again when upgrading from versions below `4.14.4`, preserving the saved concealment preset until a new choice is accepted
    * Fix pasted MathML formulas ending in TeX commands, recover symbols according to their token role, and preserve identifier font variants
    * Move the readable-width toolbar hint into shared Editor settings instead of Mind Map Editor settings
    * Show Collapse and Expand in Markdown code-block context menus only when no text is selected
* **Translations**: Simplified Chinese (zh_CN) and Japanese (ja) catalogs updated

## v4.14.2
A refinement release with safer notebook tasks, Windows integration and smoother editing on top of VNote 4.14.1:

* **Notebook tasks and security**
    * Require local notebook trust before running notebook tasks or evaluating their variables; remember approval across restarts, forget it on explicit close, and automatically trust only newly created local notebooks
* **Editing and Markdown**
    * Replace the two Markdown concealment toggles with None, Passive and Aggressive presets; default to Aggressive without migrating the old settings, map the editing-experience choices to Aggressive/Passive, and use Aggressive in embedded Markdown editors
    * Update vtextedit to support longer compact URL destinations and keep insertion carets inside concealed closing markers while typing
    * Recover named functions, limits, upright identifiers and supported spacing when pasting browser MathML without TeX annotations, including sinc formulas
* **Windows integration and updates**
    * Add per-user Read in VNote and Edit in VNote context-menu actions for applied built-in file suffixes through Settings → File Associations; open reading in a detached window and editing in the main window, preserving explicit modes through startup and single-instance forwarding
    * Reconcile changed context-menu suffixes and remove legacy all-files entries without requiring administrator privileges
    * Check GitHub and Gitee releases without REST APIs; fetch explicitly requested GitHub update assets directly to avoid release-metadata API rate limits
    * Support authenticated Windows delta updates when eligible, reconstruct and verify the complete target payload before requesting shutdown, and use the signed full package only when safe fallback rules permit
    * Display update release notes in a lightweight themed Markdown editor and migrate the last-update-check timestamp to machine-local session configuration
* **Interface and configuration**
    * Auto-hide view-split corner buttons until the tab strip is hovered, keeping tabs stationary, open menus usable and detached-window shortcuts active
    * Add Attach to Main Window beside the detached window's Stay on Top pin to move all tabs into the selected main split without losing unsaved edits or undo history; keep the pin color consistent with the active Open Windows button across theme changes
    * Show labels beside the Home and United Entry toolbar icons, matching Export
    * Restore the default Quick Note scheme for empty saved lists when upgrading from below `4.14.2`, including `4.14.1`; preserve custom schemes and later empty-list opt-outs
    * Add missing default United Entry aliases when upgrading from below `4.14.1` with a nonempty saved list, preserving custom definitions and explicit empty-list opt-outs
    * Refresh the English and Chinese welcome guides, README screenshots and development documentation
* **Reliability**
    * Fix CI recovery-archive, folded math-preview geometry, heading-navigation and production-view linkage fixtures; disable the repeatedly timing-out Linux view-area suite in CTest while retaining its build and Windows coverage
* **Translations**: Simplified Chinese (zh_CN), Japanese (ja) and Korean (ko) catalogs updated

## v4.14.1
A refinement release with source-linked outline editing, steadier Markdown previews and smoother navigation on top of VNote 4.14.0:

* **Outlines and mind maps**
    * Edit Markdown and safely mapped Typst source headings through toolbar mind-map previews: rename topics, add children or siblings, and move sections with confirmation and paired Undo/Redo
    * Apply accepted edits directly to the source and reuse its Auto Save, Backup File or None policy; closing a rejected topic draft offers Discard or Cancel without discarding changes already applied to the source
    * Keep read-only sources, PDF outlines and unsupported mappings navigation-only; restrict generated maps to basic topic and structure editing, and require reopening after independent source changes
    * Extend Outline panel and popup reordering to ordinary mind maps and safely mapped Typst sections, preserving hierarchy, section content and undo history
    * Keep outline mind-map previews open and focused when navigating to source headings, avoid duplicate section numbers, and preserve newly added topics while source updates settle
* **Editing and Markdown**
    * Keep concealed Markdown formatting markers hidden while editing, with marker-skipping cursor movement; preserve link reveal-on-entry and the existing concealment toggles
    * Ask once when opening a Markdown view whether to conceal or show Markdown markers, remember the choice, and point to the toolbar menu for later changes
    * Update vtextedit to improve folded source headers and preview placement, preserve the viewport during passive layout and unfolding, and stabilize Markdown concealment during IME composition
    * Prevent in-place preview staging flashes in the Markdown reader and fix reader navigation restoration and view teardown lifetime
* **Interface and reliability**
    * Move United Entry's Expand All preference into its own Settings page while retaining the saved choice
    * Select VNote Tips using the resolved application language rather than the regional locale
    * Keep the existing theme overflow indicators readable on narrow view-window toolbars instead of clipping them to a gray square
    * Attach document views before showing detached windows to avoid an empty first frame
    * Update vxcore with desktop-validated mobile-branch integration, including trusted-root alias handling and private long-path fixture fixes
    * Fix widget CI linkage by testing production view-window implementations
* **Translations**: Simplified Chinese (zh_CN) and Japanese (ja) catalogs updated

## v4.14.0
A feature release with scoped HTTP automation, richer Markdown paste and smoother navigation on top of VNote 4.13.0:

* **HTTP automation and security**
    * Add an opt-in, loopback-only HTTP API for local agents and administrator-managed HTTPS reverse proxies, with notebook-scoped tokens and separate read, live-read, write and trash permissions
    * List notes, read saved or live content, search, and conditionally create, edit, append, rename or trash notes without overwriting dirty editors or exposing protected notes
    * Require reversible trash without falling back to permanent deletion, preserve save/sync coordination, and drain pending operations during shutdown
    * Manage tokens in Settings with a dedicated issuance dialog, notebook and permission selection, expiry presets or Never, a 90-day default, one-time Copy and immediate revocation
    * Store listener settings in local session configuration and Windows token verifiers in the local profile, preserving portable isolation and owner-only access, including elevated accounts
    * Audit requests, rejected connections and asynchronous mutation outcomes with privacy-safe structured records and shared request IDs; omit note paths and raw exception details from create/rename diagnostics
* **Editing and Markdown**
    * Preserve KaTeX and MathML formulas when parsing HTML to Markdown and pasting: prefer annotated TeX, recover supported MathML when annotations are stripped, and retain inline/display math and labeled underbraces without duplicate rendered text
    * Avoid unnecessary escapes in leading numbered headings while preserving literal backslashes and paragraph list protection
    * Prevent concealed Markdown markers from blinking during unrelated typing by retaining and remapping the last parsed concealment until fresh results arrive
    * Add Collapse and Expand below Export in read-mode code-block context menus
    * Restore warm Markdown page visibility before rendering when switching tabs, avoiding blank WebEngine frames without keeping inactive pages active
* **Navigation and mind maps**
    * Search file names across notebooks with ordinary United Entry input; require the explicit `>` prefix for commands, show command discovery for empty input, and enable Expand All by default while retaining saved preferences
    * Restore focus to the source content after closing previews, including the mind-map canvas
    * Refine mind-map field menus, shortcut editors and node-anchored popups, improve node icons, and place the nonempty note indicator before the hyperlink indicator
    * Open files classified as Others with the system application instead of the plaintext editor, retain inferred text/image viewers, and skip unsupported restored tabs without launching external applications
* **Interface and reliability**
    * Enlarge Sort Folders and Sort Notes to 800 × 600 by default and select the triggering folder or note when present
    * Reserve persistent editor status rows below the content and prevent Windows status/link-preview overlays from promoting entire tab containers to native windows
    * Stack notification action buttons vertically, unify Settings card surfaces and action alignment, restore complete theme button borders, and clarify editor toolbar option hints
    * Select bundled release-note language from the loaded UI translation rather than the regional locale
    * Improve native CI credential, popup and notification-layout checks, preserve first-failure diagnostics, and recover transient macOS package-mount and WebEngine-shutdown failures
* **Translations**: Simplified Chinese (zh_CN), Japanese (ja) and Korean (ko) catalogs updated

## v4.13.0
A feature release with outline mind maps, editable node-note previews, source-aware exports and refined editing on top of VNote 4.12.0:

* **Mind maps and navigation**
    * Open source-bound mind-map previews of document outlines, use a sole leading H1 as the central topic, and apply automatic branch colors
    * Focus outline previews on the current heading and click nodes to navigate to their original source headings; reopen the preview after the outline changes
    * Edit mind-map node notes in source-bound plain-text previews with normal autosave; keep these previews attached to their source rather than promoting them to independent tabs
    * Compact node icon rows and fix the clipped Tags label when keyboard shortcut underlines are visible
    * Add Open Link above Copy Link in mind-map URL context menus, including read-only maps
    * Always open context-menu links in a new tab across Markdown, Typst and mind maps, regardless of the new-tab preference
    * Allow Never Ask for local-file and custom-protocol link warnings and share the saved opt-out across warning paths
* **Editing and Markdown**
    * Add Collapse and Expand to read-mode code-block context menus below Export, using the existing toolbar controls
    * Enable Markdown marker concealment by default and move long-link concealment into the editor menu, with independent persisted preferences and existing opt-outs preserved
    * Fix closing Markdown heading-marker highlighting and preserve syntax backgrounds on the cursor line; update vtextedit and both vendored cmark copies
    * Preserve preformatted and class-hinted HTML code blocks when pasting Markdown, including indentation, language hints and embedded fences, without copying controls or swallowing surrounding prose
    * Update bundled Turndown to 7.2.4 for improved link escaping and ordered-list indentation while retaining VNote's custom paste rules
    * Add Ctrl+W and Ctrl+U editing shortcuts to plain-text fields; assign the default Ctrl+8 and Ctrl+9 shortcuts to unchecked and checked task lists instead of unordered and ordered lists
    * Rename Toggle In-Place Preview to In-Place Preview
* **Export**
    * Make export targets and options follow the selected source types, including native Typst and MindMap source output; reject incompatible selections before creating output
    * Export Typst through its native compiler to HTML and PDF, preserving authored page layouts; copy internal relative images for native source exports and report unbundled imports or dynamic references
    * Add a shared, editable `web/css/export.css` stylesheet for HTML and HTML-based PDF/Custom exports; preserve user styles across upgrades and leave native Typst PDF unchanged
    * Simplify option labels and explain when custom commands use original disk files rather than the current buffer snapshot
* **Notebooks and interface**
    * Restore complete button borders in Moonlight and nine other themes while preserving button sizes and checked-state accents
    * Align the keyboard-shortcuts hint with the other entries in Mind Map Editor settings
    * Support drag-and-drop changes to tag parent hierarchies
    * Replace the node Mark dialog with separate Text and Background color menus using the existing 12 colors and PDF-style swatches; Auto clears only the selected override
    * Keep Chinese IME input in toolbar popup fields on Windows and macOS, with frameless dismissal, overflow access, fullscreen focus and focus restoration after owned dialogs
    * Move the raw-notebook action to the explorer title bar, inset editor status controls within their frame, and throttle tree-column remeasurement during resizing
    * Use `Documents/vnote_notebook` for new first-run notebooks and manually added quick-note schemes without migrating existing folders or saved paths
    * Reopen an existing default notebook during first-run setup without replacing its contents on failure; add `all-in-one.md` and pin it to Quick Access when the list is empty
    * Add the default Quick Note in Current Notebook scheme using `Quick Notes/quick_note_%da%.md`; existing installations are not migrated, and the bundled Chinese welcome note is named `Welcome_zh_CN.md`
    * Expand localized VNote Tips from 12 to 64 with Markdown, navigation, image, PDF, mind-map, export and customization guidance ([source](https://github.com/vnotex/vnote-documentations))
    * Open localized release notes in a new read-only tab after an upgrade, with Simplified Chinese notes and English fallback
* **Document infrastructure and reliability**
    * Support application-owned memory documents in full Text, Markdown, Typst, MindMap, PDF and Image windows with explicit editor types and load/save callbacks
    * Share persistence providers across ordinary, encrypted and memory documents; save memory snapshots asynchronously without clearing newer edits, keep them session-only, and gate file-only actions by capabilities
    * Render rootless Typst and byte-backed PDF documents without temporary document files
    * Improve native CI focus, fixture readiness and consent handling, fix plain-text test linking, and partition Typst coverage without dropping cases or extending test deadlines
    * Make bundled editor tests follow `VNOTE_BUILD_TESTS`, keep the retained-GIF snapshot test opt-in locally and enabled in CI, and allow more time for macOS package WebEngine shutdown
* **Translations**: Simplified Chinese (zh_CN), Japanese (ja) and Korean (ko) catalogs updated

## v4.12.0
A feature release with editable link previews, native Markdown rendering, Typst math and stronger security on top of VNote 4.11.0:

* **Link previews and navigation**
    * Preview supported file links in editable overlays without leaving the current note; use Open Link to open normally and dismiss previews from the source backdrop
    * Open preview tabs in their source workspace without reopening editors or losing drafts and Undo history; replacing duplicate tabs honors Save, Discard and Cancel
    * Require Ctrl+click to open links in the Markdown editor so ordinary clicks only position the cursor
    * Put Open Link before Copy Link in Markdown reader link menus and hide unrelated Edit and Export actions on links and images
    * Allow file-open settings to target an existing main or detached split, preserving background selection and reporting unavailable destinations without rerouting
* **Markdown and Typst**
    * Render Markdown natively with cmark in Read mode, live previews and WebEngine exports, reusing current editor parse trees while preserving wikilinks, tasks, alerts and the table of contents
    * Remove emoji shortcode and emoticon expansion; authored Unicode emoji remain unchanged
    * Add Typst as an optional Markdown math renderer, including authorized encrypted notes, in-place previews, self-contained HTML/PDF exports and cross-copy; KaTeX remains the default, and selecting Typst uses Typst syntax inside the existing dollar delimiters
    * Render fenced `typst` blocks as self-contained markup independently of the math setting, preserving authored page layouts and multi-page output in previews, exports and cross-copy
    * Align Markdown Typst blocks with surrounding content by removing their default page margin; explicit margins and standalone document layouts remain unchanged
    * Replace the Typst helper process with a bundled shared runtime and bounded background workers, retaining previews and exports with orderly shutdown
    * Discover installed system fonts to fix missing Chinese glyphs in Typst previews and exports, while retaining configured-font precedence
    * Match Typst editor fonts and preview backgrounds to the active theme, including Typst-specific overrides; authored document styles take precedence and theme preview colors do not alter exports
    * Remove informational overlays from the Typst PDF preview while retaining errors and compiler diagnostics; clean obsolete Typst images when document closure is accepted
    * Keep presentation requests alive across delayed reader focus and native window reconstruction, and prevent stale PDF state or WebChannel rebinding from disrupting replacement notes
    * Restrict editor section numbering to ATX headings rather than numbering Setext headings
* **Security and tasks**
    * Fix Markdown raw-HTML URL sanitizer bypasses by validating browser-decoded URLs before installing content in readers, live previews and exports
    * Add a searchable Protect Markdown from XSS setting under Markdown Editor → Read; filtering remains mandatory for encrypted notes
    * Prevent task command injection through filenames, selected text and other variables: shell commands and options must be static, variable values belong in literal `args`, and values are no longer recursively expanded
    * Migrate the bundled Git commit task and provide guidance for custom tasks; shell tasks with arguments require Bash or PowerShell, otherwise use `type: process`
    * Share external-link warnings and the Never Ask preference across Markdown, Typst and mind maps while preserving authorization, cancellation, stale-view checks and independent local-file warnings
* **Mind maps and interface**
    * Add image context actions to view, copy, copy the source address and resize with Undo support; hide image tooltips that exposed URLs or base64 data
    * Apply mind-map node-properties placement immediately without reopening the editor or losing edits; keep properties embedded in detached windows without changing the main-window preference
    * Activate detached windows and focus their editors after moving a tab
    * Make the search panel scrollable, fix wrapped notification layouts and correct Mermaid label wrapping at fractional display scaling
    * Remove native title bars from toolbar popups on macOS and dismiss them with an outside click or Escape, matching Windows
    * Theme in-editor table borders and link-preview buttons consistently, refreshing them on theme changes; use the shared pilcrow heading-link symbol in Lucius
* **Synchronization and compatibility**
    * Allow HTTP Git notebook synchronization alongside HTTPS and file URLs; HTTPS is recommended because HTTP sends credentials and data in plaintext
    * Refresh bundled KSyntaxHighlighting 6.30.0 resources with 464 syntax definitions and 31 highlighting themes; use Catppuccin Latte as the default light syntax theme while retaining UI theme-specific overrides
    * Keep shared Markdown preview themes current across light/dark switches, including edit-only tabs, so math retains the correct foreground
    * Trim unused macOS package dependencies and verify signed packages on native Apple Silicon and Intel runners before publication; retain both macOS package variants
    * Verify Linux AppImages with their shipped xcb platform, fix Windows package staging and standalone mind-map test linking, and improve native test input and diagnostic-report preservation
* **Translations**: Simplified Chinese (zh_CN), Japanese (ja) and Korean (ko) catalogs updated

## v4.11.0
A feature release with native Typst editing, reusable note tabs and refined mind-map tools on top of VNote 4.10.0:

* **Typst**
    * Create and edit `.typst` notes with a bundled native compiler, live PDF preview, in-place previews and compiler diagnostics; switch to PDF-only Read mode without losing the source editing session
    * Toggle Live Preview and In-Place Preview independently, search source in Edit mode and PDF text in Read mode, and use page navigation, presentation and shared zoom controls
    * Follow the active theme in the preview, with a per-view Theme Style in Preview toggle; explicit document styles take precedence and exports retain their original styling
    * Insert images, links, attachments and file contents from dialogs, the clipboard and drag-and-drop, keeping local image resources inside the note's Typst project
    * View, copy and safely resize images from source, in-place previews and PDF context menus; open image overlays with zoom and pan, and route local-file links through VNote
    * Navigate compiled headings from Outline without selecting their text, use consistent preview menus in Edit and Read modes, and restore the session cursor without jumping to the end
    * Add a default `title.typst` template using the filename without its extension, while preserving existing template choices
* **Tabs and performance**
    * Add an Always open notes in new tabs setting; disable it to reuse the current tab, or hold Ctrl when activating a note to open a new tab
    * Retain compatible editors, preview resources and zoom/layout preferences across note replacement, with save/comment confirmation and isolation of document history and pending operations
    * Release hidden Markdown web views after a configurable timeout, defaulting to five minutes; returning reloads the current preview without losing unsaved text or Undo history
    * Delay Markdown readers in edit-only mode, share editor JavaScript work across tabs with protected-note isolation, and release obsolete MathJax, menu and Graphviz content when readers change
* **Mind maps**
    * Refine balanced layouts with clockwise ordering, add Ctrl+H/J/K/L navigation, show branch-facing expand/collapse controls on hover, and restore canvas keyboard focus after layout changes
    * Use softer theme-derived connectors, outlines and tag borders in the editor and exports; match properties controls and separators to the active theme
    * Exclude neutral colors and Mint from automatic branch colors while preserving existing branch colors and manual choices
    * Add a default `title.mmm` template using the note title as the central topic, while preserving existing template choices
    * Add Alt+M for the Image property while keeping Alt+I for Icons, align property heading styles, and remove the redundant add-link shortcut and dialog
* **Printing and export**
    * Print mind maps from the toolbar menu, fitting the current layout onto one page with vector text, images, links and inline drafts; open Export directly from the empty-canvas context menu
    * Print the rendered Markdown document in Read mode and current source in Edit mode, including selections and live-preview split layouts
    * Produce readable document-style mind-map Markdown exports and align node links with their HTML articles
    * Fix clipped KaTeX fractions in PDF/custom exports and inline math alignment in exports and cross-copy (#2776)
    * Initialize export rendering and syntax styles from the current theme on the first dialog show of each session, retain later choices, and show the notebook name in Current notebook exports
* **Search, themes and interface**
    * Add United Entry aliases `t`/`T` for tag searches in the current/all notebooks, and `N`/`G` for filename/content searches across all notebooks; group aliases by scope
    * Add Undo and Redo toolbar buttons to text and Markdown editors, show MARKDOWN in the editor status widget, and give document-tab close icons more space (#2775)
    * Float and round editor status surfaces, move image overlay controls beside Close, and shorten tip notifications to ten seconds
    * Fix note drag-and-drop reordering with external files visible and preserve expanded folders
    * Match PDF margins and native context-menu icons to the active theme; restore Native palette behavior and use Everforest red for headings and green for inline code
    * Preserve safe custom Markdown anchor IDs without requiring a prefix, and remember Never Ask for external-link warnings while retaining local-file and protected-note safeguards (#2773)
* **Compatibility and builds**
    * Require Qt 6.9+ and remove Qt 5.15 and Windows 7 support; bundle the native Typst runtime and its license notices, and trim unused Windows NMEA dependencies while rejecting obsolete application-local UCRT files
    * Update syntax highlighting to KSyntaxHighlighting 6.30 with native Markdown code-block highlighting by default, including Typst syntax support and theme/preview fixes; remove unused editor-color sections without changing token styles
    * Require CMake 3.21+, Python 3 and a C++20-capable compiler for the syntax indexer; VNote remains C++17 and normal syntax builds no longer require Perl
* **Translations**: Simplified Chinese (zh_CN), Japanese (ja) and Korean (ko) catalogs updated, including Typst, tab reuse, mind-map Paste and emoji categories; refine Chinese and Korean interface wording

## v4.10.0
A feature release with richer mind-map editing and exports, image viewing and self-contained encrypted notes on top of VNote 4.9.1:

* **Mind maps**
    * Add independent trees, full-branch duplication, and native node Copy/Paste with fresh IDs, preserved properties and internal links, visible selection and one-step undo
    * Add recursive Expand All and Collapse All to node context menus, including in read-only maps; put Copy/Paste directly below node creation
    * Add a layout menu and remember the default layout; support automatic section numbering with the shared editor numbering pattern
    * Insert images and hyperlinks from the clipboard, drag-and-drop, toolbar and context menu through shared dialogs; preserve existing topics for links and insert multi-item batches as one undoable command
    * Add icon and tag inputs to node context menus and Copy Link for node URLs; hide the unused Title field in mind-map image insertion dialogs
    * Open inline editing by double-clicking a topic label or blank node space, including empty topics, without interfering with images or expand/collapse controls
    * Honor rapid repeated expand/collapse clicks and keep hover feedback under a stationary pointer, including in read-only maps
    * Prioritize 173 curated productivity, project, diary, office and engineering emoji, including numbered keycaps 0-10, while retaining the full Unicode catalog and category order; add search keywords and theme-aware selection, hover and keyboard-target highlights
    * Make Shortcuts Help available from node and empty-space context menus, show its configured shortcut, and clarify the overlay instructions with bold key bindings
* **Export**
    * Export mind maps as readable Markdown, native HTML with selectable node text and inline SVG connectors, or PDF; include independent trees and preserve peer-root heading structure
    * HTML presents the full-width map at its natural size with topic links to continuous articles containing notes, images, icons, tags and links; PDF fits the map on the first page and keeps articles readable on subsequent pages
    * Use the live editor snapshot for Current Buffer exports and disk contents for Current Note and batch exports; wait for PDF images and fonts before printing and report rendering, timeout and output failures
* **Images and Markdown**
    * Open images in read-only tabs and expose image file associations in Settings
    * View Markdown and mind-map images in overlays with zoom, pan and reset-to-fit controls; support read-only maps and close protected image previews when notes are locked
    * Embed local images in WeChat and Evernote cross-copy, rasterize SVG graphs and MathJax, and render complete KaTeX formulas with embedded fonts and clear high-DPI output
    * Preserve the edit cursor and selection when returning from Markdown read mode if the mapped position is already visible (#2768); add Select All to the read-mode context menu
* **Encrypted notes**
    * Make newly encrypted notes and backups self-contained: each v2 `.vne` carries its wrapped keys instead of depending on a shared notebook vault
    * Migrate legacy notes and backups on writable open without rewriting encrypted payloads; read-only opens leave files unchanged, shared master-password unlocking remains available, and old vaults are retained for unmigrated notes and historical copies
    * **Older VNote versions cannot read v2 encrypted notes**
    * Fix encrypted-note opens silently failing during notebook maintenance; self-contained notes no longer need a migration lease, and protected-open errors reach the unlock UI
* **Interface and reliability**
    * Remember Markdown read zoom, shared text-editor zoom and mind-map fixed or Fit zoom in session state; remove redundant Settings zoom controls and show whole percentages without reducing actual mind-map zoom precision
    * Remember Comments and Tools dock sizes across editor switches and restarts, and use icon-only View and Settings menus in the main toolbar
    * Closing a detached window closes its tabs instead of reattaching them to the main window
    * Show note sizes in Properties using human-friendly units
    * Remove obsolete attachment entries during Scan after external renames or deletions, even when no new files are found (#2771), and restore the Scan tooltip
    * Keep Lucius tree selections distinct from hover highlights when unfocused and preserve text-selection visibility while hovering inputs and spin boxes
    * Add testing-only `--no-single-instance` to bypass the instance lock and IPC; use a separate disposable portable profile and test data because configuration and notebooks are not isolated
    * Fix libgit2 runtime consistency and encrypted-note, sync-dialog and mind-map integration regression fixtures
* **Translations**: Simplified Chinese (zh_CN), Japanese (ja) and Korean (ko) catalogs updated

## v4.9.1
A maintenance release with more flexible mind-map tools, theme fixes and attachment improvements on top of VNote 4.9.0:

* **Mind maps**
    * Show node properties in a Tools dock by default, with a setting to keep them embedded in the editor; dock titles follow the active view and property edits remain synchronized when focus moves to the dock
    * Keep folding local to each editor and preserve node positions when folding and expanding branches
    * Standardize English mind map wording in settings and documentation
* **Markdown and themes**
    * Refresh cached code-block and math syntax colors when switching themes without reopening notes or losing drafts, selection or Undo/Redo history
    * Restore code-block syntax highlighting in encrypted Markdown edit mode and apply bundled reader and syntax styles to encrypted previews on opening and theme changes, including dark themes
* **Attachments and encrypted notes**
    * Fix Chinese input when renaming attachments on Windows; after a successful rename, reopen the attachment list with the renamed file selected and focused (#2755)
    * Fix encryption and decryption of open notes incorrectly treating their temporary editing freeze as a read-only change
    * Add privacy-safe note-conversion diagnostics identifying failed checkpoints and backend phases
* **Translations**: Simplified Chinese (zh_CN), Japanese (ja) and Korean (ko) catalogs updated; restore missing translations in Sort/Properties dialogs, locked notes, counts, settings, command-line help and exported HTML link prompts

## v4.9.0
A feature release with WebDAV synchronization, a native mind-map editor and opt-in Windows updates on top of VNote 4.8.0:

* **Notebook synchronization**
    * Sync notebooks through WebDAV with ordinary editable remote files, secure per-device credentials, remote open, conflict choices, cancellation and journaled recovery
    * Generic WebDAV and Nextcloud use dedicated existing collections with conditional writes; HTTPS is recommended because HTTP exposes credentials and notebook data, and empty remote folders are retained rather than recursively deleted
    * Add Jianguoyun sync with VNote-managed versioned remote storage, remote clone, whole-version conflicts and resumable recovery; retained remote history and deleted data are not automatically removed
    * Preserve encrypted key/file cohorts and open editor/comment drafts during sync, retain separate provider recovery archives, and refresh clean editors, previews and notebook trees after incoming changes
    * Show underlying setup failures in New Notebook, including failed WebDAV checks, HTTP status and missing or weak ETags; display the sync method below notebook type and keep it selectable in Manage Notebooks
* **Mind maps**
    * Replace the web-based mind-map view with the native m3 editor, including theme-aware formatting controls, Undo and Redo, links, images, search and an outline
    * Use `.mmm` as the preferred built-in suffix while retaining `.emind` support and existing custom suffix settings
    * Add persistent settings for default fonts, text size, undo history, subtree-deletion confirmation and automatic branch colors; applying settings updates open maps without reloading them
    * Open and reload maps at 100% zoom; toolbar zoom controls stay synchronized with shortcuts and Ctrl+wheel, offer Fit and percentage presets, and accept custom percentages with Enter
    * Present mind maps fullscreen with F9 and exit with Escape; node properties start collapsed and the toolbar fades like text-note presentations
    * Empty mind-map files open with a Central topic ready to edit, and saving no longer closes an active inline edit
* **Markdown and images**
    * Preview and format tables immediately after paragraph or list-item text without requiring a blank line (#2763)
    * Skip empty headings when generating editor section numbers; turning Allow Auto Section Number off restores only source prefixes changed in the current editor session, preserving manual numbering
    * Put image actions directly in the context menu, align View Image (V) and Copy Image (G) access keys in read and edit modes, and add proportional percentage resizing to Set Image Size
    * Support Shift+wheel horizontal scrolling in the text editor
* **Themes and interface**
    * Restyle Dreamy with a Phycat Mauve-inspired light palette, plum accents, rounded gradient headings, coordinated editor and reader syntax, and matching control icons
    * Use system text colors for Native theme content, including mind maps, and remove the Lucius Markdown read-mode width cap while preserving responsive padding
    * Localized theme names follow UI-language preferences for Default language, including Chinese script tags; add Simplified Chinese names for Dreamy, Jadeite and Pink Shock
    * Use text-only View and Settings menus on the main toolbar, move Themes under Settings, and rename the window submenu to Windows List
    * Hide Comments for unsupported views, collapse empty editor status rows, and size notification popups to their content
    * Copy filesystem paths with native separators in notebook, attachment, tag and tab actions (#2762)
* **Encrypted notes and reliability**
    * Record notebook encryption initialization explicitly instead of scanning all folder metadata; legacy notebooks with unknown encryption history require confirmation before first setup
    * Note conversion no longer audits unrelated folder metadata; missing known keys still require recovery, and cancelling legacy confirmation leaves notes and configuration unchanged
    * Fix a use-after-free when a notebook closes after its explorer widget is destroyed, and improve delivery of files opened through a secondary VNote instance
* **Updates and packaging**
    * Add an explicit Windows Update Now notification action using an external updater; it verifies signed full packages before requesting shutdown, preserves portable configuration and unowned files, and retains a recovery backup
    * Ordinary update checks remain check-only, with Check Release available; protected installations receive manual-update guidance rather than elevation, and reopening follows an accepted shutdown
    * Add a separate universal macOS package targeting 12.1 alongside the macOS 13+ package; use Schannel for Git sync in Windows 7 builds
* **Translations**: Simplified Chinese (zh_CN) and Japanese (ja) catalogs updated, including the native mind-map editor; add Korean interface translations for VNote, text and mind-map editors, startup tips, Git tasks and bundled Qt dialogs

## v4.8.0
A feature release with Markdown presentations, search-and-replace across notes, new light themes and more flexible encrypted notes on top of VNote 4.7.0:

* **Presentations and Markdown**
    * Present rendered Markdown as offline reveal.js slides with F9; H2/H3 headings split slides, H3 slides retain their parent H2, and oversized content scrolls
    * Presentation palettes follow the active VNote theme, including Native; PDF presentations retain their controls in whole-view fullscreen and refit when the viewport changes
    * A default-on, per-window Allow Auto Section Number toggle temporarily disables numbering in Markdown read mode, edit mode and the outline without changing saved settings
    * Choose whether a sole leading level-1 heading is excluded from automatic section numbering or numbering starts at the first heading
    * Select JPEG (default) or PNG with transparency for clipboard images saved as files; original file/URL formats and lossless Base64 insertion remain unchanged
    * Inline and display math previews are dispatched in document order, and CSS heading-fold arrows no longer paste as oversized SVGs into rich-text editors
* **Search and replace**
    * Replace selected or all reviewed Simple content-search matches with literal text; confirmation saves affected notes, including existing unsaved edits, with cancellation and failed-write recovery
    * Content-search results navigate to the correct editor line
    * Vi-mode search updates incrementally and uses correct source positions in folded documents and table cells
* **Encrypted notes**
    * Decrypt selected encrypted notes in place to return them to normal notes
    * Shared-folder bundle import accepts encrypted mind-map notes while preserving authenticated transfer and destination-key protection
    * Bundled KaTeX works offline in encrypted Markdown reading and live previews; in-place math previews remain blocked
    * Note encryption works when the notebook has an empty Git sync directory; preflight failures include notebook locations and localized guidance for unreadable sync metadata or conflicting key files
* **Export**
    * A compact palette-icon Follow Theme button selects the active theme's rendering and syntax styles
    * HTML exports resolve the selected theme palette like read mode, preserving table borders and other themed colors
    * The exported outline opens and closes smoothly, with refreshed controls, active-section styling, keyboard support and reduced-motion support
    * HTML code blocks retain read mode's Copy and Collapse/Expand toolbar; copying a collapsed block still copies all of its code
    * Exported outline and code-block labels, tooltips and accessibility text follow the application language, including Simplified Chinese and Japanese
* **Themes and interface**
    * Added three light themes: Lucius, based on Jonathan Filip's Lucius Light normal-contrast palette; Dreamy, with light lavender colors; and Jadeite, with linen and teal colors
    * Light-theme graph canvases blend into the page, including PlantUML, Mermaid, Flowchart, WaveDrom and Graphviz SVGs; PlantUML PNG previews are transparent while preserving explicit diagram backgrounds and node fills
    * PDF viewer backgrounds and scrollbars follow the active theme without recoloring PDF pages, and annotation icons refresh on theme changes
    * Outline and Find And Replace stay on view-window toolbars while secondary actions move into a three-dot Menu; PDF Find sits beside Outline and Readable Width is available in the Menu
    * Editor-toolbar Outline, Tags, Attachments, Word Count and Insert Table popups stay anchored to their buttons and on-screen, including in presentation mode
    * Read-only note tabs and notebook badges use a pen-off icon, and History sticker tooltips show full filesystem paths
    * Refined Pink Shock syntax colors, restored the Lucius button border and Dreamy/Jadeite Close hover contrast, and made the United Entry icon follow toolbar colors
    * The startup splash appears only for the primary instance; a 256x256 anniversary splash is shown during October 2026 according to the local date
* **Help and settings**
    * Restored read-only Markdown Guide and Shortcuts Help from the Settings menu in English and Simplified Chinese, with English fallback and an updated keyboard reference
    * The greeting sticker shows hourly tips, and localized tips follow the preferred UI language rather than the system regional format
    * A default-on General setting allows Ctrl+Alt shortcuts; disable it and restart to avoid AltGr conflicts without losing custom bindings
    * A text-only Edit JSON button on the Settings toolbar opens vnotex.json in VNote
* **Reliability and diagnostics**
    * Read-only buffers, including View Logs, survive visible and hidden workspace recovery after restart
    * Freshly installed bundled tasks load on first request without requiring a restart
    * Removed buffer-reload log feedback at normal log levels and added Git sync phase timings, queue outcomes and bounded credential diagnostics, plus Windows Git/WinHTTP diagnostic tooling
    * Fixed sync credential callback lifetimes and shutdown crashes with native keychain operations in flight; repaired Qt 5 presentation builds and cross-platform CI fixtures, keychain event loops and sync IO-gate checks
* **Translations**: Simplified Chinese and Japanese catalogs updated for the new strings

## v4.7.0
A feature release with encrypted notes, richer Markdown editing, offline math rendering and faster keyboard navigation on top of VNote 4.6.1:

* **Encrypted notes**
    * Protect the contents of individual Markdown, plain-text and mind-map notes in bundled notebooks with a password-protected portable key hierarchy
    * Unlock on demand; Lock All in the Settings menu saves protected edits and closes protected views while leaving ordinary tabs open
    * Protected note previews use memory-only profiles; exporting and printing encrypted note bodies are not supported
    * Filenames, folders and tags remain visible; conversion does not erase plaintext in existing Git history, backups, shared resources or external source files
    * Images, attachments and comments stored as separate files remain unencrypted; conversion warns about this and never scans or changes assets
    * Insert as Base64 embeds images through reference links and is the default insertion method for encrypted Markdown notes
* **Editor and Markdown**
    * Automatically number unnumbered headings in read mode and the outline; an independent edit-mode option writes and maintains heading numbers in the source, using the shared section number pattern
    * Navigation mode reaches Markdown content across visible splits, in both edit and read modes
    * The editor includes upstream AST-aware list editing and Vi open-line continuation; themed list-item guides and active-item backgrounds accompany automatic ordered-list renumbering, which can be disabled in Markdown Editor settings
    * Long image, link and reference destinations are visually shortened by default in edit mode; concealment can be disabled without changing the source
    * Markdown pipe-table preview cells display inline images and math; Insert Image targets the selected cell, including embedded images and image-host uploads
    * Single-line `$$...$$` formulas preview in table cells, paragraphs and lists with inline placement and display-style typesetting
    * Editor find supports multiline matches, and the replacement tooltip explains capture references, newline, tab and literal-backslash escapes
    * Bundled notebooks can override the global editor line-ending setting, and saves respect Git line-ending rules
    * Clipboard images inserted as files use JPEG with a white background for transparency; original file/URL formats and lossless Base64 insertion are unchanged
* **Math and diagrams**
    * KaTeX, its fonts and the preview rasterizer are bundled for offline reading, editor previews and exports; standalone HTML embeds the math fonts, while protected-note math restrictions remain unchanged
    * PlantUML sequence diagrams show each `newpage` page in read mode and stack all pages into one editor-preview image, without changing the note source
    * Choose SVG or PNG for PlantUML graphs in read mode and exports; editor previews use PNG, and PNG-only renderers no longer loop through duplicate pages
    * Graphviz accepts engine-named Markdown fences as well as the existing graph syntax
    * Math rendering, in-place previews and raster exports wait for KaTeX fonts rather than document-wide font/layout readiness, avoiding hidden-viewer stalls
    * Invalid PlantUML SVG responses fail locally without replacing the failed block's source, and valid partial pages remain usable
    * Headings containing math formulas retain formula text in their anchors, fixing navigation to math-only headings and keeping TOC links consistent
* **Quick notes and notebooks**
    * Quick Note is available through a global shortcut and the system tray; each scheme can open its notes in a detached window from any quick-note entry point
    * New quick-note schemes default to the same `my_notebook` folder under Documents used for the first-run notebook; existing scheme folders remain unchanged
    * Quick notes outside notebooks open at their actual path; the picker and parentless error dialogs activate even when the main window is hidden or minimized
    * File import from the toolbar uses the correct source and destination folder, selects imported files and reports batch results
    * Folder rename releases Windows directory watches and preserves descendant metadata, loaded child rows, expansion and selection without requiring Reload
    * Sorting from a folder in the notebook explorer reorders its parent's children, matching notes
    * Gitee notebook sync accepts the token owner's Git username; Configure Sync and Open Notebook expose the field, and username-only changes preserve local Git history
* **Interface and packaging**
    * Added the Pink Shock light theme
    * Daily localized usage tips include acknowledgement and a persistent opt-out, and the default notebook includes Markdown guides
    * Save All is available directly above Close Tab in the tab context menu, and notebook context-menu actions have been reordered
    * The Outline dock receives more default space than Comments; search status text no longer widens its dock
    * The notification popup has a taller, font-scaled minimum height; long toasts stay visible for 60 seconds and persistent toasts auto-hide after 30 seconds, above native WebEngine content
    * Git task icons and the Image Host toolbar icon follow live theme switches, and existing math and diagram previews regenerate with the new theme
    * Application views no longer use alternating row backgrounds; selected Location List results remain readable in the VX Idea theme and retain their selection background with the native Windows 11 style
    * Heading hover no longer changes the layout in read mode or exports, and the Markdown read-mode WebEngine inspector is available again
    * Linux AppImages are built on Ubuntu 22.04 for broader distribution compatibility
* **Translations**: Simplified Chinese and Japanese catalogs updated for the new strings

## v4.6.1
A maintenance release with cross-notebook transfers, more flexible Markdown editing and preview fixes on top of VNote 4.6.0:

* **Notebooks and attachments**
    * Copy and move notes and folders between bundled notebooks, with progress and per-item results; pending note edits and comments are saved before copying, while moves require the affected notes to be closed
    * Attachments remain usable after cross-notebook transfers, including notebooks with existing attachment metadata
    * The attachment popup can scan for unlisted attachments and register them in place, and opening an attachment now follows the standard file viewer flow
    * Bundled notebooks can use a custom recycle bin folder, specified as an absolute path or relative to the notebook root
    * Optional automatic recycle bin cleanup permanently removes entries older than a configurable retention period
* **Editor and Markdown**
    * Headings can be folded in read mode and HTML exports, with fold controls shown beside the heading on hover
    * Drag headings in the outline to reorder whole sections, adjusting heading levels to preserve the hierarchy, including moves under an adjacent heading
    * A table-size picker was added to the Markdown toolbar
    * Table-source alignment also formats directly edited Markdown tables; interactive table previews support Markdown type actions, highlight edited cells and write changes back after one second
    * Choose KaTeX or MathJax for formulas in read mode and previews, with room reserved for numbered KaTeX equations
    * KaTeX, MathJax and SVG-based graph previews retain higher-resolution pixels without enlarging their display size; KaTeX raster exports retain the same extra detail
    * Inline and display math previews resize immediately with editor zoom while sharper rasters refresh asynchronously, preserving unrounded layout geometry
    * Folding ranges track surviving source anchors after edits; bulk deletion no longer retains deleted block handles, preventing folding crashes, misplaced fold markers and hidden unrelated text
    * The `%folder%` magic word expands to the current note's notebook-relative folder in snippets and note templates
* **Export and interface**
    * Export is available directly from the main file toolbar
    * Exported HTML offers the corresponding HTML target when following a relative Markdown link
    * The Save shortcut applies changes in Settings
    * The United Entry toolbar input has a bounded width, and its `n` alias searches files by name
    * No-match find feedback, panel close buttons and notification close icons follow the active theme
* **Fixes**
    * PDF highlights, drawings and text boxes use the page content origin, eliminating the page-border offset when capturing annotations
    * PDF highlights join adjacent text fragments into one region per continuous line, removing internal frames and overlapping fills, including for existing highlights
    * Qt 6.9+ builds no longer create an empty WebEngine directory under Roaming AppData/VNoteX on Windows
    * Cloning notebooks and enabling Git sync no longer crash on Linux due to unintended libgit2 Iconv configuration
    * Hovering Markdown links no longer resizes the editor, and creating a Markdown style file no longer produces a spurious warning
* **Translations**: Simplified Chinese and Japanese catalogs updated for the new strings

## v4.6.0
A feature release that adds PDF comments, batch tag editing and substantial Markdown preview improvements on top of VNote 4.5.0:

* **PDF viewer and comments**
    * The bundled pdf.js viewer was upgraded to v6 and now supports per-file PDF comments: draw, highlight and place movable text boxes, with per-tool colour, size and opacity settings
    * The built-in web toolbar was replaced by native Qt controls, including an overflow menu and a dedicated comments panel
    * The built-in PDF viewer is disabled on the Qt 5 / Windows 7 build because pdf.js v6 requires a newer web engine; PDFs continue to open with the configured external application
* **Editor and Markdown**
    * Task-list checkboxes in the read-mode preview are clickable
    * The edit-mode outline shows rendered heading titles, and image sizes can be authored from the image context menu
    * New settings align Markdown table source and automatically fold previewed blocks
    * Interactive table previews are built on demand, preserving space for off-screen tables while substantially reducing opening, editing and scrolling costs; syntax highlighting is capped at 5000 cells in extreme documents
    * Read-mode diagrams appear progressively, duplicate Mermaid renders share one result, and repeated PlantUML diagrams reuse their encoded server URL
    * In-place previews publish results in batches, prioritize visible graph previews and recover cleanly when a render pass stalls, is hidden or is replaced
    * Notes with more than 100 math blocks are no longer silently truncated, image-host images are not downloaded again for each preview, and multiline inline highlights render correctly
    * Prism was upgraded to 1.30.0 with every bundled language
* **Tags**: tags can be added to or removed from multiple selected files in one operation
* **Interface**
    * The right dock tabs now use the same compact sidebar treatment as the left dock, with consistent indentation and theme-owned row spacing
    * The sort dialog shows Name, Created and Modified columns and compares wide digit runs as fields
    * VNote can start automatically when signing in to Windows
    * The application display name used in window titles, the system tray and About can be customized
    * Windows spanning screens expand on the correct display, notification popups no longer truncate horizontally, and the notebook context menu places **Close** at the end
* **Fixes**
    * Opening a file through Windows **Open with** no longer crashes when the WebEngine process inherits an incompatible command line
    * Read-only state is resolved when a buffer opens, preventing stale permissions from leaking into later operations
    * Context menus use the correct Qt API on each supported major version
* **Translations**: Simplified Chinese and Japanese catalogs updated for the new strings

## v4.5.0
A feature release that adds shared-folder import, two paper themes, movable dashboard stickers and a batch of export fixes on top of VNote 4.4.3:

* **Import a shared folder** (Notebook explorer › Import Folder): the other half of 4.4.3's **Share Folder**
    * A bundle produced by Share Folder is imported with its notes' ids, dates, tags and attachments intact, so a folder can travel between notebooks without losing its history; importing an ordinary folder from disk still generates fresh ids and timestamps
    * The bundle is validated before anything is copied, the copy is verified before it is published, and a cancelled or failed import leaves the notebook exactly as it was
    * Refuses symbolic links, junctions and reparse points, detects duplicate node ids and names that would collide on a case-insensitive filesystem, and declines to re-import a folder that is already in the notebook rather than overwriting it
* **Two new themes: LaTeX Light and LaTeX Dark.** A paper-and-ink look for the Markdown viewer, editor and export — serif body text with a capped line measure, weight-led headings, booktabs-style tables (no vertical rules, no zebra stripes) and a boxed blockquote. No fonts are bundled: the stylesheets fall back to Times/Georgia and Consolas, and installing Latin Modern (plus Noto Serif CJK for Chinese) gives the intended look. Inspired by [typora-latex-theme](https://github.com/Keldos-Li/typora-latex-theme); independently authored, with nothing copied from it.
* **Editor**
    * The cursor position is now restored when a buffer is reloaded from disk
    * In-place previews (images, diagrams, formulas) zoom together with the editor
    * The source of a previewed fenced-code, display-math or table block is folded automatically when its preview appears; unfolding it by hand is respected
    * The interactive table in-place preview is enabled by default: tables can be edited in place as a real rich-text sheet, with syntax-highlighted cells, row/column/alignment operations from its Table menu, and Enter in the last cell appending a row; its preview sheet no longer draws a stray frame and background
    * Block quotes continue automatically on Enter, including nested and lazily-continued ones
    * The default input mode for the text editor is now **VSCode**, where `Ctrl+Shift+[` and `Ctrl+Shift+]` fold and unfold at the cursor
    * The drag-and-drop cursor is shown at the drop target instead of at the pointer (#2249)
    * Snippet date placeholders `%MMM%`, `%MMMM%`, `%ddd%` and `%dddd%` follow VNote's language instead of the system locale
* **Notes & templates**
    * **New Note** proposes an available default name, and remembers a default template per file type
    * A built-in `title.md` template ships out of the box
    * **Open as Detached** was added to the notebook explorer context menu
    * **Open V3 Notebook** moved into the Open Notebook dialog
* **Export**
    * Mermaid diagrams are rasterized at the printed size and 384 dpi, so they are no longer blurry in PDFs
    * CJK text and Mermaid labels render correctly in wkhtmltopdf PDFs, with a clear warning when no CJK-capable font can be loaded
    * A file opened from outside any notebook can be exported
    * wkhtmltopdf process failures are reported instead of failing silently, wkhtmltopdf-only PDF options are disabled when it is not used, and the **Complete page** option has an explanatory tooltip
    * **Export** was added to the Markdown read-mode context menu
* **Dashboard**: stickers can be moved and resized by direct manipulation — drag the centre to move or an edge to resize, with arrow keys (and Shift with arrow keys) as the keyboard equivalent
* **Interface**
    * The notebook tree scrolls horizontally when labels overflow
    * The dock separator is more visible across themes
    * The Home tab closes automatically when a file is opened
    * The main window's fixed 800x600 minimum size was removed, and the PDF navigation pane is hidden by default
    * Dialog form labels dropped their trailing colons
* **Fixes**
    * Image hosts are persisted when the settings are saved, and remote images that are still referenced elsewhere are no longer deleted
    * A cleared quick access list is persisted, Reset no longer leaves a stale selection on the Appearance page, reloading File Associations no longer keeps a stale Add Program button pointer, and reloading image-host settings while a test is pending no longer risks a crash
    * Note move failures report the underlying vxcore error detail (#2729)
* **Windows 7 build (`win64-windows7`) fixes**
    * **Search now works.** Content, file and tag searches silently returned nothing on this build: every search result was discarded before it could reach the UI. The same defect also stopped image-host uploads from ever starting.
    * **Network/HTTPS now works.** Checking for updates and uploading to an image host failed with "TLS initialization failed" because the bundled OpenSSL could not be loaded. VNote now ships an OpenSSL that actually loads (1.1.1w, built from source), together with its licence notice, and logs a clear message if TLS is ever unavailable.
* **Build**: Qt was bumped to 6.10.3 on all platforms, tests are no longer built by default (`VNOTE_BUILD_TESTS`), and a regression gate catches drift between the two vendored cmark pins
* **Translations**: Simplified Chinese and Japanese catalogs updated for the new strings

## v4.4.3
A maintenance release that drops the built-in updater, adds folder sharing and a window pin on top of VNote 4.4.2:

* **Share Folder** (Notebook explorer context menu): export a folder as a self-contained, movable bundle you can hand to someone else or drop into another notebook
    * Notes you currently have open are saved first, so the bundle always carries their latest content
    * The copy is verified before it is published, and a failed export leaves nothing half-written behind
    * Refuses to follow symbolic links, junctions and reparse points, and warns up front when two names would collide on a case-insensitive destination filesystem
* **Stay on Top**: detached view windows now have a pin so a window can be kept above the others
* **The built-in updater has been removed.** VNote no longer downloads or installs anything, and never modifies its own installation directory. It simply checks for a newer release and, when one exists, tells you and offers to open the **release page**, where you download and install the new version yourself.
    * Fixes VNote failing to start from a read-only or non-writable installation directory (`/usr/bin`, `Program Files` for a standard user, a read-only DMG), where the old updater's startup lease could not be created (issue #2728). Per-machine MSI installs were affected on Windows too.
    * The **Update source** setting (Settings › General) still selects GitHub or Gitee. **New installations now default to Gitee**; an existing installation keeps whatever it already had, and no setting is migrated.
    * If you used the in-app updater before, you can safely delete the leftover `.vnote-old` and `.vnote-update` folders next to `vnote.exe`. VNote no longer creates or reads them.
* **Translations**: Simplified Chinese and Japanese catalogs updated for the new strings

## v4.4.2
A feature release that adds a built-in updater, a reworked PDF viewer, detachable view windows, and a Gitee release mirror on top of VNote 4.3.0:

* **In-app updates** (new, Windows x64, Qt 6 build): VNote can now update itself
    * Downloads only what changed — a release publishes a signed file manifest plus an optional delta package, and the client resolves a delta chain before falling back to the full package
    * Every manifest is verified against a compiled-in Ed25519 key; an unsigned or unverifiable release is refused (fail-closed), and hosts are allow-listed per release source
    * Files are staged inside the install directory and swapped in under a durable write-ahead journal **at exit**, with automatic rollback and crash recovery on the next launch
    * A machine-wide lease serializes updates across sessions; Microsoft Store and Program Files installs are detected and directed to their own update channel
    * Surfaces as an **Update** dialog (Update / Skip This Version / Later / Restart Now) and a startup notification with inline progress
    * **Update source** setting (Settings › General) to fetch updates from either GitHub or Gitee
    * The Windows 7 (Qt 5.15) build publishes no update packages; there the check simply points at the release page
* **PDF viewer**
    * Upgraded the bundled pdf.js from 3.1.81 to **3.11.174** (the last v3 release; v4+ requires Chrome 125+, which the Qt 5.15 / Windows 7 build cannot provide), and vendored the previously-missing `web/standard_fonts/` so PDFs relying on non-embedded Helvetica/Times/Courier render correctly
    * The PDF's embedded outline (bookmarks) now populates the **Outline** dock and a new per-window Outline toolbar popup, with click-to-jump
    * Fix the external file path not resolving for drag-and-dropped PDFs
* **Views & windows**
    * **Detach** a view window into a separate top-level window from the tab context menu
    * New `--detached-view` CLI option to open files directly in a detached split
    * `Ctrl+G, X` closes the focused dock or, when the editor has focus, the current tab
    * The Console dock activation shortcut is now configurable
* **Notifications**: attention routing, incident de-duplication, and a toast surface, so repeated failures (image upload, auto-save, sync) collapse into one actionable entry with a **Details** view
* **Editor & Markdown**
    * Offer to migrate a note's legacy `vx_images` pictures into its assets folder, with an inline banner and a **Don't Ask Again** choice
    * Edit-mode **Copy Link** action for headings
* **United Entry**: new `task` entry to find and run tasks, a popup sized from the UI font and clamped to the screen, and a readable selected task row
* **Settings**: a Quick Note scheme can now use a note template
* **macOS**: capture selected text from any app as a note through a system Service
* **Tags**: `Esc` clears the selection in the Tags explorer
* **Fixes**
    * Recover from a partially-installed bundled resource set instead of leaving stale data behind
    * Keep the frameless title bar out of Qt's menu-bar slot eviction
    * Fix the export dialog not remembering the last-used theme (#2389)
    * Fix enable-sync failing on macOS when opening a remote notebook (#2718)
    * Stop duplicating legacy attachments during VNote3 migration
    * UTF-8-safe `.vswp` backup path (#2721)
    * Bundle the MSVC CRT for toolsets newer than CMake's redistributable list
    * Use Git Bash explicitly in `init.cmd` instead of relying on WSL bash
    * Remove the version-specific config override logic
* **Internals**
    * `core_services` no longer links VTextEdit or Qt Widgets
    * Inline chrome is themed through the stylesheet instead of hardcoded colors, with a test gate that fails the build on literal colors in `setStyleSheet()`
* **Infrastructure**: code and releases are mirrored to Gitee, keeping the two most recent releases
* **Packaging (Windows)**: the release ZIP is now flat — `VNote-<ver>-win64/vnote.exe` instead of `VNote-<ver>-win64/bin/vnote.exe`. The `bin/` level was unintended (`src/CMakeLists.txt` asked for a flat install, but a submodule's `include(GNUInstallDirs)` seeded the CMake cache first) and it is incompatible with the incremental updater, which strips exactly one level from a full package
* **Translations**: updated Simplified Chinese and Japanese translations

## v4.3.0
A feature release that adds an in-app notification system, a Tasks dock, a reworked export experience, and a column-based editor status bar on top of VNote 4.2.0:

* **Notifications** (new): an in-app notification system with a toolbar button and popup, plus **Clear All** / **Dismiss** actions
* **Tasks**
    * New **Tasks** dock and **Console** log viewer, with in-app editing of task files
    * The task subsystem was migrated to the ServiceLocator/DI architecture (the legacy task-output console was removed)
    * Snippets and Tasks docks gained a title-bar search filter
* **Status bar**: Text and Markdown view windows now use a column-based status bar with Material-style chip theming and a **Spelling** control (enable spell check / auto-detect language)
* **Export**
    * Built-in export schemes with a **New / Duplicate / Delete** split button
    * Split-pane workspaces can now be selected as export sources
    * Configurable **PDF header/footer** for wkhtmltopdf export (supports `[page]`, `[title]`, `[date]` placeholders)
    * MathJax equations are rasterized to PNG for docx/custom export, and exported syntax colors resolve the real `highlight.css`
* **Editor & Markdown**
    * **Code block line wrap** option for read mode
    * **Customize global styles** button to open `user.css` for styles applied under every theme
    * Syntax highlighting for display math (`$$`) source in the editor
    * `Ctrl+Left-Click` opens a Markdown link in edit mode; external links now prompt before opening
    * Snippet expansion and the `@@` cursor mark are honored in note templates and Quick Note folder paths
    * Manual **file-encoding override** to fix non-UTF-8 mojibake
* **Workspaces & views**
    * **Remove Other Workspaces** corner-menu action
    * Double-clicking the empty tab-bar area triggers Quick Note
    * A **View** action was added to the read-mode image context menu
* **United Entry**: collapses to an accent toolbar icon and expands to an input, with trigger on list-row activation
* **General**: a global wake-up hotkey to show the main window, a `--quiet` startup flag, `--remote-debugging-port` for QtWebEngine, and updated bundled Mermaid (v11.16.0)
* **Security**
    * Fix stored XSS via YAML frontmatter (GHSA-vfhj-c636-h59x)
    * Prevent external-program argument injection (CWE-88)
* **Fixes**
    * Fix the search keyword combobox growing unshrinkably wide
    * Fix a missing home dashboard after removing a hidden workspace
    * Fix `\label` equations rendering as black boxes, Graphviz render errors cascading, SVG data-URI images not displaying, and graph popup preview for nodes with line breaks
    * Make Cancel on the external-change dialog a sticky ignore
* **Translations**: updated Simplified Chinese and Japanese translations

## v4.2.0
A feature release that adds a Personal Knowledge Management **home dashboard**, cross-notebook history, activity tracking, and a dedicated Sync settings page on top of VNote 4.1.1:

* **Dashboard** (new): a customizable PKM home tab built from movable, resizable **stickers**
    * Built-in **Calendar**, **Greeting**, and **History** stickers
    * **History** sticker with recent-files and calendar-day modes, plus a one-click clear-date-filter
    * **Lock/Unlock** mode to prevent accidental layout changes, an **Add Sticker** menu, a per-sticker **Resize** dialog, and **Reset Dashboard** to restore the default layout
    * Toolbar and calendar icons follow the active theme
* **History**: reworked into a cross-notebook `HistoryService`, so recent files are aggregated across all notebooks (the legacy per-notebook history panel and option were removed)
* **Activity tracking**: focus time and note activity are now tracked via vxcore
* **Settings**: new **Sync** page; the auto-sync interval moved there and now defaults to 120s
* **Editor**
    * Re-added the **In-Place Preview** toggle to the Markdown toolbar
    * The image-host button now appears only in edit mode
    * Removed the markdown editor **Override Font** option and its settings UI
* **Windows switcher**: a new **Windows** entry lists open view windows across workspaces, with prefix-matching and focus-restore fixes
* **Title bar**: the current note name is now shown in the system title bar
* **Fixes**
    * Fix opening files from the command line / "Open with VNote", and absolutize forwarded open-file paths at the IPC boundary
    * Preserve heading anchors in **Insert As Relative Link**
    * Avoid a pre-`QApplication` event-loop warning by lazily starting the search/image-host worker threads
* **Translations**: updated Simplified Chinese and Japanese translations

## v4.1.1
A maintenance release with search improvements, PDF export fixes, and editor polish on top of VNote 4.1.0:

* **Search**
    * Content-search results now stream in incrementally, so matches appear as they are found instead of after the whole search completes
    * The maximum number of search results is now configurable
    * Content matches are grouped by line, removing duplicate result rows
* **Export**: fix squeezed or mis-sized MathJax equations in PDF export, and stop exports from hanging on documents that mix equations with Mermaid/Graphviz/Flowchart/WaveDrom diagrams
* **Editor**
    * Fix emoji next to styled text (such as headings) rendering as tofu boxes
    * Refresh the editor style immediately when switching themes
* **Notebooks (raw)**: enable image paste, and preserve note timestamps and metadata across rename
* **Startup**: merge instead of overwrite `QTWEBENGINE_CHROMIUM_FLAGS`, so user-set Chromium workaround flags (e.g. `--single-process`, `--disable-gpu`) are respected
* **macOS**: always use the system title bar

## v4.1.0
VNote 4 is a major release built on a brand-new native core (**vxcore**) that powers notebook management, search, configuration, and synchronization. The whole application has been re-architected (clean MVC + dependency injection) for reliability and future extensibility. Highlights versus VNote 3:

* **Notebook Sync** (flagship): keep notebooks in sync across devices through any Git remote (GitHub, GitLab, self-hosted) over HTTPS or local `file://` repositories
    * Enable per notebook from the new **Sync** button and **Sync Info** panel in the notebook explorer
    * Authenticate with a Personal Access Token, stored securely in your system keychain (Windows Credential Manager, macOS Keychain, or Linux Secret Service) — never written to config or logs
    * Changes sync automatically in the background, with a configurable **Auto-sync interval** in Settings > General (or sync on demand with **Sync Now**)
    * Built-in conflict resolution when the same note is edited on two devices
    * Live status (last sync time, idle/syncing/conflict/error) plus actionable messages for authentication failures
* **Open & clone notebooks**: the redesigned **Open Notebook** dialog supports a **Local folder** mode and a **Remote URL** mode that clones a notebook straight from a Git URL (with optional token and mid-clone cancel)
* **Read-only notebooks**: open a remote notebook without a token to browse it read-only; a lock badge marks read-only notebooks and tabs, and editing actions are safely disabled. Add a token later to enable editing
* **VNote 3 migration**: import and convert existing VNote 3 notebooks via **Open VNote3 Notebook**
* **Filesystem-aware notebooks**
    * Detects notes whose files were deleted on disk, renders them dimmed, and offers a batch "remove missing items from the notebook" prompt
    * Show/import external (unindexed) files, per-notebook ignore list, and **Rebuild Database** for index maintenance
    * "Remove from Notebook" to drop a note from the index while keeping the file on disk
    * Raw vs Bundled notebook types
* **Notebook explorer**: drag-and-drop reordering and a manual **Sort** dialog (Top/Up/Down/Bottom), per-node **Mark** (custom text/background color), **Pin to Quick Access**, and multiple view orders (configuration, name, created/modified time)
* **Editor & views**
    * Split panes (vertical/horizontal), move tabs across splits, maximize and evenly distribute splits, with full session layout persistence
    * Per-tab **Reload** and **Auto Reload** with scroll-position preservation, and external-change detection
    * **Reopen last closed tab** (`Ctrl+Shift+T`)
    * Markdown editor with live preview, side-by-side edit/preview, in-place code/math block preview, MathJax, Mermaid, flowchart.js, WaveDrom, PlantUML and Graphviz diagrams, syntax highlighting, image paste and image-host upload
    * Plain-text, PDF, and mind-map view windows
* **Responsiveness**: note saving now runs off the UI thread, so large files, network drives, or antivirus scans no longer freeze the editor; saves and Git operations on the same notebook are serialized for safety
* **Tags & search**: hierarchical tag tree with per-note tagging; search by File Name / Content / Tag across Buffers / Folder / Notebook / All Notebooks, with case-sensitivity, regex and file-pattern options
* **Docks**: Notebook explorer, Outline, Tag, Search, Snippet, History, Quick Access / Location List, and Console panels
* **Themes**: 10 built-in themes spanning light and dark (Everforest, Moonlight, Pure, Native, Solarized Light/Dark, VSCode Dark, Vue Light/Dark, VX-Idea) with one-click switching
* **Platforms**: Windows, Linux, and macOS (universal Intel + Apple Silicon); built with Qt 6, with a Qt 5.15.2 build still provided for Windows 7 compatibility

## v3.20.0
* Mind Map: add outline and linking support
* Refine themes
* Support searching tags
* Enhanced QuickAccess with unique id
* NoteExplorer: support customizing node's color/background/outline
* MarkdownEditor: support copying local GIF
* Fix attachment and tag popup
* InputMode: add VSCode input mode and keep the default Normal input mode simple

## v3.19.2
* Codesign MacOS Bundle
* Fix toolbar expansion button style
* Support hot-reloading of theme via --watch-themes option

## v3.19.1
* Fix toolbar button in Qt 6.8

## v3.19.0
* Add VSCode-sytle editor shortcuts

## v3.18.1
* Fix crash caused by Qt6 change
* Fix XSS protection exemption
* Check link before open

## v3.18.0
* Upgrade to Qt6
* Support MacOS universal build
* Upgrade Mermaid, Flowchart.js, and markdown-it
* Markdown-it
    * Fix XSS protection and turn it on by default
    * Support mark by `==xx==`

## v3.17.0
* Quick note: create note in given scheme (@feloxx)
* MarkdownEditor: support inserting multiple images (@feloxx)
* Mermaid: upgrade and fix preview issue (@ygcaicn)
* Flowchart.js: upgrade

## v3.16.0
* Support reading PDF format
* Support Ming Map editor in suffix `*.emind`
* Support "View By" for notebooks selector
* ViewWindow: add shortcut Ctrl+G,V to alternate among view modes
* Bug fixes

## v3.15.1
* Add two themes
* Bug fixes

## v3.15.0
* Editor supports Word Count
* Add Open Windows panel
* Theme: add Vue-light theme
* Support default open mode
* NotebookSelector: support dynamic icons for notebooks

## v3.14.0
* Theme: support custom icons
* Theme: refine icons
* NavigationMode: fix issue for input method

## v3.13.1
* Shortcuts for Copy/Paste/Properties in node explorer
* Global shortcut to call out main window
* UnitedEntry: bug fix for macOS

## v3.13.0
* United Entry: migration of Universal Entry

## v3.12.888
* Fix shortcuts in key sequence with input method (like `Ctrl+G, E`)
* Add line ending settings for config files
* FindAndReplace: fix zero-length search
* QuickAccess: support folders
* Upgrade to Qt 5.15.2
* Support file associations
* NewNoteDialog: remember default file type

## v3.12.0
* NotebookExplorer: support separate node explorer
* Theme: add user-provided VSCode-Dark theme
* MarkdownEditor: use web to highlight code blocks
* MarkdownViewWindow
    * Add switch for code block line number
    * Fix ParseToMarkdown `<style>` issue
    * Add config for overridding MathJax script
* SortDialog: fix sorting issue of date
* FramelessMainWindow: fix StayOnTop issue

## v3.11.0
* Task: support a simple task system (@tootal)
* Theme: add user-provided Solarized-Dark and Solarized-Light themes
* Export: fix wkhtmltopdf table-of-contents translation
* Support equation begin in MathJax
* MainWindow: decide DPI on the screen vnote starts
* Settings: support searching
* Fix crash caused by Youdao Dict

## v3.10.1
* MarkdownEditor: fix view mode issue
* Support print
* Refine icons

## v3.10.0
* MarkdownEditor
    * Support side-by-side edit with preview
    * Support config for highlighting whitespace
* Tag: fix input method issue on macOS

## v3.9.0
* Remove recycle bin node (now recycle bin is just a simple folder)
* Quick Access: support removing items directly
* MarkdownEditor
    * Support centering images in read mode
    * Add user.css for user styles in read mode
    * Add debugger by F12
    * Support context-sensitive context menu for images and links

## v3.8.0
* Support tags
* Introduce notebook database using SQLITE
* A perfect frameless main window on Windows
* Add switch to control whether store history in notebook
* Refine dock widgets of main window
* NotebookExplorer: support scan notebook and import external files

## v3.7.0
* PlantUml/Graphviz: support relative path executable
* macOS: support opening file with VNote in Finder
* Sort notes by name case-insensitively
* Export
    * Support All-in-One in PDF format
    * Support Custom export format (like Pandoc)
    * Allow minimizing the export dialog and doing export at background
* MainWindow: use icon-only bar for docks
* Support update check
* Add shortcuts for CloseOtherTabs and CloseTabsToTheRight
* Search: highlight matched items in opened files
* Editor: support specifying line ending

## v3.6.0
* Support **Image Host**: GitHub and Gitee
* Add config page for Vi

## v3.5.1
* LocationList: fix recently introduced regression when highlighting segments of text

## v3.5.0
* Support History
* ViewArea
    * `Ctrl+G, H/J/K/L` to navigate through ViewSplits
    * `Ctrl+G, Shift+H/J/K/L` to move ViewWindow across ViewSplits
* MarkdownEditor
    * Add configs for in-place preview sources
    * Add a tool button to disable in-place preview
* Vi: support align and indent commands `=` and `>`
* LocationList: highlight matched text segments
* SelectDialog: support shortcuts (such as Rich Paste)

## v3.4.0
* Support Snippet
    * `Ctrl+G S` to insert a snippet
    * `%snippet_name%` to insert a snippet (the legacy Magic Word)
        * Snippet is supported in some dialogs (such as creating a new note)
* Support note template (snippet is supported)
* Remove `'` and `"` from auot-brackets

## v3.3.0
* Editor: support auto indent, auto list
* Support opening notes with external programs
* Add a delay after code/math blocks update before preview

## v3.2.0
* Support local PlantUml and Graphviz rendering
* Add shortcuts to tab navigation in ViewSplit
* Editor: support auto bracket and overridding font family

## v3.1.0
* Support Japanese translation (Thanks @miurahr)
* MarkdownEditor: guess image suffix when fetching to local
* Refine read mode styles (Thanks @heartnn)
* Support recovering edit session on start
* Support recovering notebook explorer session on start
* Support Flash Page
* Support Quick Access
* Allow to keep docks (like Outline) when expanding content area

## v3.0.1
* Support spell check via Hunspell
* `Ctrl+Alt+F` to trigger full-text search
* Auto focus to the input widget when activating full-text search
* Fix Expand Content Area with panels

## v3.0.0-beta.11
* Full-text search

## v3.0.0-beta.10
* Show more tips
* Add exclude patterns for external nodes
* Add command line parser and support opening files from command line
* Update Mermaid.js to 8.9.1
* Support exporting current note
* Add ExpandAll to node explorer

## v3.0.0-beta.9
* Fix crash when exporting external files
* Support manual sorting folders and notes
* Support showing external files in notebook

## v3.0.0-beta.8
* Note explorer supports different view orders
* Fix `Ctrl+V` paste in editor
* Fix Linux HTTPS crash bug
* Add button to show/hide recycle bin node
* Other small fixes

## v3.0.0-beta.7
* Support export to Markdown/HTML/PDF
* Support base level 1/2/3 for section number in read mode
* Support opening link to folder in read mode

## v3.0.0-beta.6
* Add theme **pure** for light mode
* Small fixes

## v3.0.0-beta.5
* Refine themes
* Add section number style "1.1" and "1.1.", and use the later as default
* Support indentation of first line of paragraph in read mode
* Add file type combo box in NewNoteDialog
* Add "Insert Mark" in tool bar
* Support **Smart Table**
* Support `*.rmd` as Markdown suffix
* Turn on system title bar by default
* Enable AutoBreak by default

## v3.0.0-beta.4
* Add theme **moonlight** for dark mode
* Add shortcuts for split and workspace
* Bug fix
* More configs in Settings dialog for Markdown viewer
* Support section number in edit mode (without the dot suffix)
* Support link jump in Markdown viewer
* Use socket for single instance guard

## v3.0.0-beta.3
* Support `[TOC]`
* Fix MathJax
* Add shortcut for StayOnTop
* Add Markdown guide and shortcuts guide
* Show hovered link in read mode
* Smart Input Method in Vi mode
* Bug fix in Markdown editor when finding current heading index
* Add custom Info.plist on macOS
* Support minimizing to system tray
* Support restart
* Add read and edit in Markdown ViewWindow
* Add Chinese translations

## v3.0.0-beta.2
* Fix Import Legacy Notebook
* Refine toolbar
* Fix Outline viewer
