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
