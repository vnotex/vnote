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
