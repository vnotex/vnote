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
