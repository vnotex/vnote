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
