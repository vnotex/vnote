# Tiptap Bundle Builder

Builds the single-file browser IIFE bundle vendored at
`src/data/extra/web/tiptap/tiptap.bundle.js` for `RichTextViewWindow`.

## Rebuild

```bash
cd scripts/tiptap-bundle
npm ci
npm run build
```

CMake does not invoke Node or npm; commit the regenerated
`src/data/extra/web/tiptap/tiptap.bundle.js` when updating Tiptap versions.
