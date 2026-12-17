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
