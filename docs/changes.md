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
