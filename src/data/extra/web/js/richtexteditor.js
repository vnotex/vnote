(function () {
  'use strict';

  const SYNC_DEBOUNCE_MS = 250;
  const SYNC_MAX_WAIT_MS = 2000;
  const SELECTION_THROTTLE_MS = 50;

  let adapter = null;
  let editor = null;
  let mountEl = null;
  let suppressUpdate = false;
  let loadGeneration = 0;
  let dirtyRev = 0;
  let syncedRev = 0;
  let debounceTimer = null;
  let maxWaitTimer = null;
  let selectionTimer = null;

  function clearSyncTimers() {
    clearTimeout(debounceTimer);
    debounceTimer = null;
    clearTimeout(maxWaitTimer);
    maxWaitTimer = null;
  }

  function flushHtmlNow() {
    clearSyncTimers();
    if (!adapter || !editor) {
      return;
    }
    if (dirtyRev > syncedRev) {
      const gen = loadGeneration;
      const rev = dirtyRev;
      const html = editor.getHTML();
      syncedRev = rev;
      adapter.syncHtml(gen, rev, html);
    }
  }

  function scheduleHtmlSync() {
    clearTimeout(debounceTimer);
    debounceTimer = setTimeout(flushHtmlNow, SYNC_DEBOUNCE_MS);
    if (maxWaitTimer === null) {
      maxWaitTimer = setTimeout(flushHtmlNow, SYNC_MAX_WAIT_MS);
    }
  }

  function collectSelectionState() {
    if (!editor) {
      return {};
    }
    let headingLevel = 0;
    for (let level = 1; level <= 6; ++level) {
      if (editor.isActive('heading', { level: level })) {
        headingLevel = level;
        break;
      }
    }
    const linkAttrs = editor.getAttributes('link') || {};
    const { from, to } = editor.state.selection;
    const selectedText = from < to ? editor.state.doc.textBetween(from, to, ' ') : '';
    const inTable = editor.isActive('table');
    const cellAttrs = inTable
      ? (editor.isActive('tableHeader')
          ? editor.getAttributes('tableHeader')
          : editor.getAttributes('tableCell')) || {}
      : {};

    return {
      editable: editor.isEditable,
      headingLevel: headingLevel,
      bold: editor.isActive('bold'),
      italic: editor.isActive('italic'),
      underline: editor.isActive('underline'),
      strike: editor.isActive('strike'),
      highlight: editor.isActive('highlight'),
      code: editor.isActive('code'),
      codeBlock: editor.isActive('codeBlock'),
      blockquote: editor.isActive('blockquote'),
      bulletList: editor.isActive('bulletList'),
      orderedList: editor.isActive('orderedList'),
      taskList: editor.isActive('taskList'),
      link: editor.isActive('link'),
      linkHref: linkAttrs.href || '',
      selectedText: selectedText,
      inTable: inTable,
      canMergeCells: inTable && editor.can().mergeCells(),
      canSplitCell: inTable && editor.can().splitCell(),
      canAddRowBefore: inTable && editor.can().addRowBefore(),
      canAddRowAfter: inTable && editor.can().addRowAfter(),
      canDeleteRow: inTable && editor.can().deleteRow(),
      canAddColumnBefore: inTable && editor.can().addColumnBefore(),
      canAddColumnAfter: inTable && editor.can().addColumnAfter(),
      canDeleteColumn: inTable && editor.can().deleteColumn(),
      canDeleteTable: inTable && editor.can().deleteTable(),
      tableCellAlign: cellAttrs.textAlign || '',
      canUndo: editor.can().undo(),
      canRedo: editor.can().redo(),
    };
  }

  function pushSelectionStateNow() {
    clearTimeout(selectionTimer);
    selectionTimer = null;
    if (!adapter || !editor) {
      return;
    }
    adapter.setSelectionState(collectSelectionState());
  }

  function scheduleSelectionState() {
    if (selectionTimer !== null) {
      return;
    }
    selectionTimer = setTimeout(pushSelectionStateNow, SELECTION_THROTTLE_MS);
  }

  function applyThemeCss(cssText) {
    let styleEl = document.getElementById('vx-theme-style');
    if (!styleEl) {
      styleEl = document.createElement('style');
      styleEl.id = 'vx-theme-style';
      styleEl.type = 'text/css';
      document.head.insertBefore(styleEl, document.head.firstChild);
    }
    styleEl.textContent = cssText || '';
  }

  function execCommand(cmd, args) {
    if (!editor) {
      return;
    }
    const opts = args || {};
    const chain = editor.chain().focus();
    switch (cmd) {
      case 'toggleBold':
        chain.toggleBold().run();
        break;
      case 'toggleItalic':
        chain.toggleItalic().run();
        break;
      case 'toggleUnderline':
        chain.toggleUnderline().run();
        break;
      case 'toggleStrike':
        chain.toggleStrike().run();
        break;
      case 'toggleHighlight':
        chain.toggleHighlight().run();
        break;
      case 'toggleCode':
        chain.toggleCode().run();
        break;
      case 'toggleCodeBlock':
        chain.toggleCodeBlock().run();
        break;
      case 'toggleBlockquote':
        chain.toggleBlockquote().run();
        break;
      case 'toggleBulletList':
        chain.toggleBulletList().run();
        break;
      case 'toggleOrderedList':
        chain.toggleOrderedList().run();
        break;
      case 'toggleTaskList':
        chain.toggleTaskList().run();
        break;
      case 'setHeading': {
        const level = Number(opts.level || 0);
        if (level >= 1 && level <= 6) {
          chain.toggleHeading({ level: level }).run();
        } else {
          chain.setParagraph().run();
        }
        break;
      }
      case 'setLink': {
        const href = String(opts.href || '').trim();
        const text = String(opts.text || '');
        if (!href) {
          chain.extendMarkRange('link').unsetLink().run();
        } else if (editor.state.selection.empty && text) {
          chain
            .insertContent({
              type: 'text',
              text: text,
              marks: [{ type: 'link', attrs: { href: href } }],
            })
            .run();
        } else {
          chain.extendMarkRange('link').setLink({ href: href }).run();
        }
        break;
      }
      case 'unsetLink':
        chain.extendMarkRange('link').unsetLink().run();
        break;
      case 'insertTable': {
        const rows = Math.max(1, Number(opts.rows || 3));
        const cols = Math.max(1, Number(opts.cols || 3));
        const withHeaderRow = opts.withHeaderRow !== false;
        chain.insertTable({ rows: rows, cols: cols, withHeaderRow: withHeaderRow }).run();
        break;
      }
      case 'setHorizontalRule':
        chain.setHorizontalRule().run();
        break;
      case 'mergeCells':
        chain.mergeCells().run();
        break;
      case 'splitCell':
        chain.splitCell().run();
        break;
      case 'addRowBefore':
        chain.addRowBefore().run();
        break;
      case 'addRowAfter':
        chain.addRowAfter().run();
        break;
      case 'deleteRow':
        chain.deleteRow().run();
        break;
      case 'addColumnBefore':
        chain.addColumnBefore().run();
        break;
      case 'addColumnAfter':
        chain.addColumnAfter().run();
        break;
      case 'deleteColumn':
        chain.deleteColumn().run();
        break;
      case 'deleteTable':
        chain.deleteTable().run();
        break;
      case 'setTableCellAlign': {
        const align = String(opts.align || '');
        const value = (align === 'left' || align === 'center' || align === 'right') ? align : null;
        chain.setCellAttribute('textAlign', value).run();
        break;
      }
      case 'copyTableHtml': {
        const domSel = window.getSelection();
        let node = domSel && domSel.anchorNode ? domSel.anchorNode : null;
        if (node && node.nodeType === 3) {
          node = node.parentElement;
        }
        const tableEl = node && node.closest ? node.closest('table') : null;
        if (tableEl && adapter) {
          adapter.copyHtml(tableEl.outerHTML);
        }
        return;
      }
      case 'undo':
        chain.undo().run();
        break;
      case 'redo':
        chain.redo().run();
        break;
      case 'flush':
        flushHtmlNow();
        return;
      default:
        break;
    }
    pushSelectionStateNow();
  }

  function extendTableCellWithAlign(ext) {
    return ext.extend({
      addAttributes: function () {
        const parentAttrs = this.parent ? this.parent() : {};
        return Object.assign({}, parentAttrs, {
          textAlign: {
            default: null,
            parseHTML: function (element) {
              return element.style.textAlign || element.getAttribute('align') || null;
            },
            renderHTML: function (attributes) {
              if (!attributes.textAlign) {
                return {};
              }
              return { style: 'text-align: ' + attributes.textAlign };
            },
          },
        });
      },
    });
  }

  function createEditor(targetEl, initialHtml, editable) {
    const T = window.VNoteTiptap;
    if (!T || !T.Editor) {
      console.error('VNoteTiptap bundle is not loaded');
      return null;
    }

    return new T.Editor({
      element: targetEl,
      extensions: [
        T.StarterKit.configure({
          heading: { levels: [1, 2, 3, 4, 5, 6] },
        }),
        T.Underline,
        T.Highlight,
        T.Link.configure({
          openOnClick: false,
          autolink: true,
          protocols: ['http', 'https', 'mailto', 'file'],
          isAllowedUri: function (url, ctx) {
            if (!url) {
              return false;
            }
            const trimmed = String(url).trim();
            if (trimmed.startsWith('#') || trimmed.startsWith('/') ||
                trimmed.startsWith('./') || trimmed.startsWith('../')) {
              return true;
            }
            return ctx.defaultValidate(trimmed);
          },
        }),
        T.TaskList,
        T.TaskItem.configure({
          nested: true,
        }),
        T.Table.configure({
          resizable: true,
        }),
        T.TableRow,
        extendTableCellWithAlign(T.TableHeader),
        extendTableCellWithAlign(T.TableCell),
      ],
      content: initialHtml || '',
      editable: !!editable,
      onUpdate: function () {
        if (suppressUpdate || !adapter) {
          return;
        }
        dirtyRev += 1;
        adapter.notifyDirty(loadGeneration, dirtyRev);
        scheduleHtmlSync();
        scheduleSelectionState();
      },
      onSelectionUpdate: function () {
        scheduleSelectionState();
      },
      onTransaction: function () {
        scheduleSelectionState();
      },
      onBlur: function () {
        flushHtmlNow();
      },
    });
  }

  function resetEditor(html, editable) {
    if (editor) {
      editor.destroy();
      editor = null;
    }
    if (mountEl) {
      mountEl.innerHTML = '';
      editor = createEditor(mountEl, html, editable);
    }
  }

  function attachMountListeners(targetEl) {
    targetEl.addEventListener('keydown', function (ev) {
      if ((ev.ctrlKey || ev.metaKey) && !ev.altKey && (ev.key === 's' || ev.key === 'S')) {
        ev.preventDefault();
        flushHtmlNow();
        if (adapter) {
          adapter.requestSave();
        }
      }
    });

    targetEl.addEventListener('click', function (ev) {
      const anchor = ev.target && ev.target.closest ? ev.target.closest('a[href]') : null;
      if (!anchor) {
        return;
      }
      if (ev.ctrlKey || ev.metaKey || (editor && !editor.isEditable)) {
        ev.preventDefault();
        const href = anchor.getAttribute('href');
        if (href && adapter) {
          adapter.openLink(href);
        }
      }
    });
  }

  function init() {
    mountEl = document.getElementById('vx-richtext-editor');
    if (!mountEl) {
      return;
    }
    attachMountListeners(mountEl);
    editor = createEditor(mountEl, '', false);
    if (!editor) {
      return;
    }

    if (typeof QWebChannel === 'undefined' || !window.qt || !window.qt.webChannelTransport) {
      return;
    }

    new QWebChannel(window.qt.webChannelTransport, function (channel) {
      adapter = channel.objects.vxAdapter;
      if (!adapter) {
        return;
      }

      adapter.loadContentRequested.connect(function (generation, html, editable) {
        clearSyncTimers();
        suppressUpdate = true;
        try {
          loadGeneration = Number(generation || 0);
          dirtyRev = 0;
          syncedRev = 0;
          // Recreating the editor resets ProseMirror history so loaded content
          // is a clean baseline and cannot be undone to an empty or previous doc.
          resetEditor(html, editable);
        } finally {
          suppressUpdate = false;
        }
        pushSelectionStateNow();
      });

      adapter.setEditableRequested.connect(function (editable) {
        if (!editor) {
          return;
        }
        suppressUpdate = true;
        try {
          editor.setEditable(!!editable, false);
        } finally {
          suppressUpdate = false;
        }
        pushSelectionStateNow();
      });

      adapter.commandRequested.connect(function (cmd, args) {
        execCommand(cmd, args);
      });

      adapter.themeCssRequested.connect(function (cssText) {
        applyThemeCss(cssText);
      });

      adapter.scrollRequested.connect(function (up) {
        window.scrollBy(0, up ? -120 : 120);
      });

      adapter.setReady(true);
      pushSelectionStateNow();
    });
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', init);
  } else {
    init();
  }
})();
