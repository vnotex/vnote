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
