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
