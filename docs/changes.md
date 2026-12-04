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
