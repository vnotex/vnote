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
