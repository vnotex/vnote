// Shared code-block toolbar for the live viewer and standalone HTML exports.
(function() {
  'use strict';

  class CodeBlockActions {
    constructor() {
      this.collapsedLineCount = 3;
      this.records = [];
      this.layoutTimer = null;
      this.resizeObserver = new ResizeObserver(() => this.scheduleLayout());
      this.mutationObserver = new MutationObserver(changes => {
        if (changes.some(change => this.records.some(({pre, code, wrapper}) =>
            change.target === code || code.contains(change.target) ||
            (change.target === pre && change.attributeName === 'class') ||
            (change.target !== pre && change.target !== wrapper && change.target.contains(pre))))) {
          this.scheduleLayout();
        }
      });
      this.mutationObserver.observe(document.documentElement,
        {attributes: true, subtree: true, attributeFilter: ['class', 'style']});
      window.addEventListener('resize', () => this.scheduleLayout());
      window.visualViewport?.addEventListener('resize', () => this.scheduleLayout());
      document.fonts?.addEventListener('loadingdone', () => this.scheduleLayout());
      document.fonts?.ready.then(() => this.scheduleLayout());
      window.addEventListener('beforeprint', () => this.layout());
      window.matchMedia('print').addEventListener('change', () => this.layout());
      window.addEventListener('afterprint', () => this.scheduleLayout());
    }

    reset() {
      clearTimeout(this.layoutTimer);
      this.layoutTimer = null;
      this.resizeObserver.disconnect();
      this.records = [];
    }

    bind(container, options = {}, skip = new Set()) {
      this.reset();
      for (const code of container.querySelectorAll('pre > code')) {
        const pre = code.parentElement;
        const language = [...code.classList, ...pre.classList]
          .map(name => /^(?:lang|language)-(.+)$/i.exec(name)).find(Boolean);
        if (language && skip.has(language[1].toLowerCase())) {
          continue;
        }
        pre.classList.add('vx-codeblock');
        let wrapper = pre.parentElement;
        if (!wrapper.classList.contains('code-toolbar')) {
          wrapper = document.createElement('div');
          wrapper.className = 'code-toolbar';
          pre.before(wrapper);
          wrapper.appendChild(pre);
        }
        const toolbarEnabled = options.removeCodeToolBarEnabled === undefined
          ? wrapper.dataset.vxToolbar !== 'off' : !options.removeCodeToolBarEnabled;
        wrapper.dataset.vxToolbar = toolbarEnabled ? 'on' : 'off';
        const numbered = options.codeBlockLineNumberEnabled === undefined
          ? !!pre.closest('.line-numbers') || wrapper.dataset.vxLineNumbers === 'on'
          : options.codeBlockLineNumberEnabled;
        const wrapped = options.codeBlockLineWrapEnabled === undefined
          ? !!pre.closest('.vx-code-wrap') : options.codeBlockLineWrapEnabled;
        wrapper.dataset.vxLineNumbers = numbered ? 'on' : 'off';
        pre.classList.toggle('vx-code-numbered', numbered);
        pre.classList.toggle('vx-code-wrap', wrapped);
        // Gutters never enter code.textContent, the authoritative copy source.
        pre.querySelectorAll(':scope > .vx-code-gutter').forEach(node => node.remove());
        const lines = this.lineRanges(code.textContent);
        let gutter = null;
        if (numbered) {
          gutter = document.createElement('span');
          gutter.className = 'vx-code-gutter';
          gutter.setAttribute('aria-hidden', 'true');
          for (let i = 0; i < lines.length; ++i) {
            const row = document.createElement('span');
            row.dataset.line = String(i + 1);
            gutter.appendChild(row);
          }
          pre.appendChild(gutter);
          pre.style.setProperty('--vx-code-gutter-width', (String(lines.length).length + 2) + 'ch');
        } else {
          pre.style.removeProperty('--vx-code-gutter-width');
        }
        let toolbar = wrapper.querySelector(':scope > .toolbar');
        if (toolbarEnabled) {
          if (!toolbar) {
            toolbar = document.createElement('div');
            toolbar.className = 'toolbar';
            wrapper.appendChild(toolbar);
          }
          // Serialized controls need fresh listeners in standalone exports.
          toolbar.replaceChildren(this.createCopyButton(code));
          if (lines.length > this.collapsedLineCount) {
            toolbar.appendChild(this.createCollapseButton(wrapper, pre, code));
          } else {
            wrapper.classList.remove('vx-collapsed');
            pre.style.maxHeight = '';
          }
        } else {
          toolbar?.remove();
          wrapper.classList.remove('vx-collapsed');
          pre.style.maxHeight = '';
        }
        this.records.push({pre, code, wrapper, gutter, lines});
        this.resizeObserver.observe(code);
        this.resizeObserver.observe(pre);
      }
      this.layout();
    }

    lineRanges(text) {
      const lines = [];
      const newline = /\r\n|\r|\n/g;
      let start = 0;
      let match;
      while ((match = newline.exec(text))) {
        lines.push([start, match.index, newline.lastIndex]);
        start = newline.lastIndex;
      }
      if (start < text.length || lines.length === 0) {
        lines.push([start, text.length, text.length]);
      }
      return lines;
    }

    scheduleLayout() {
      if (this.layoutTimer === null) {
        this.layoutTimer = setTimeout(() => {
          this.layoutTimer = null;
          this.layout();
        }, 0);
      }
    }

    layout() {
      for (const {pre, code, wrapper, gutter, lines} of this.records) {
        if (!pre.isConnected || code.getClientRects().length === 0) {
          continue;
        }
        const style = getComputedStyle(code);
        const preStyle = getComputedStyle(pre);
        const lineHeight = parseFloat(style.lineHeight) || parseFloat(style.fontSize) * 1.5;
        wrapper.style.setProperty('--vx-code-bg', preStyle.backgroundColor);
        if (wrapper.classList.contains('vx-collapsed')) {
          this.updateCollapsedHeight(pre, code);
        }
        if (!gutter) {
          continue;
        }
        gutter.style.font = style.font;
        gutter.style.lineHeight = lineHeight + 'px';
        // Resolve ch in the code font, not pre's possibly different font.
        gutter.style.width = (String(lines.length).length + 2) + 'ch';
        pre.style.setProperty('--vx-code-gutter-width', getComputedStyle(gutter).width);
        // Measure the actual token DOM, including tabs, ligatures, Unicode and
        // style-dependent glyph widths. No approximate character-width mirror.
        const walker = document.createTreeWalker(code, NodeFilter.SHOW_TEXT);
        const texts = [];
        let length = 0;
        for (let node = walker.nextNode(); node; node = walker.nextNode()) {
          texts.push({node, start: length, end: length + node.length});
          length += node.length;
        }
        let index = 0;
        const point = (offset, startPoint = false) => {
          // A start at a text-node boundary belongs to the following node.
          // Otherwise Chromium's print layout can report the previous line's
          // zero-width trailing rect before the selected line's actual glyphs.
          while (index + 1 < texts.length &&
              (texts[index].end < offset || (startPoint && texts[index].end === offset))) {
            ++index;
          }
          return [texts[index].node, offset - texts[index].start];
        };
        const preRect = pre.getBoundingClientRect();
        const scaleY = pre.offsetHeight ? preRect.height / pre.offsetHeight : 1;
        const range = document.createRange();
        for (let i = 0; i < lines.length; ++i) {
          const [start, end, next] = lines[i];
          let top = parseFloat(preStyle.paddingTop) + parseFloat(style.paddingTop) + i * lineHeight;
          if (texts.length && next > start && scaleY > 0) {
            const [startNode, startOffset] = point(start, true);
            const [endNode, endOffset] = point(end > start ? end : next);
            range.setStart(startNode, startOffset);
            range.setEnd(endNode, endOffset);
            const rect = range.getClientRects()[0];
            if (rect && rect.height) {
              top = (rect.top - preRect.top) / scaleY + pre.scrollTop - pre.clientTop -
                (lineHeight - rect.height / scaleY) / 2;
            }
          }
          gutter.children[i].style.top = top + 'px';
        }
      }
    }

    updateCollapsedHeight(pre, code) {
      const style = getComputedStyle(code);
      const preStyle = getComputedStyle(pre);
      const lineHeight = parseFloat(style.lineHeight) || parseFloat(style.fontSize) * 1.5;
      pre.style.maxHeight = (lineHeight * this.collapsedLineCount +
        parseFloat(preStyle.paddingTop) + parseFloat(preStyle.paddingBottom) +
        parseFloat(style.paddingTop) + parseFloat(style.paddingBottom)) + 'px';
    }

    createCopyButton(codeEl) {
      let btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'vx-codeblock-action-btn vx-copy-btn';
      btn.title = window.vxI18n.tr('code.copy');
      btn.setAttribute('aria-label', btn.title);
      btn.innerHTML =
        '<svg class="vx-icon-copy" xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="9" y="9" width="13" height="13" rx="2" ry="2"></rect><path d="M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1"></path></svg>' +
        '<svg class="vx-icon-check" xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="#4caf50" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="20 6 9 17 4 12"></polyline></svg>';
      btn.addEventListener('click', (e) => {
        e.preventDefault();
        this.copyToClipboard(codeEl.textContent, btn);
      });
      let wrapper = document.createElement('div');
      wrapper.className = 'toolbar-item';
      wrapper.appendChild(btn);
      return wrapper;
    }

    copyToClipboard(text, btn) {
      // Keep the file://-compatible clipboard path used by read mode.
      let textarea = document.createElement('textarea');
      textarea.value = text;
      textarea.style.cssText = 'position:fixed;left:-9999px;';
      document.body.appendChild(textarea);
      textarea.select();
      // Textarea.value normalizes CR/LF. Supply the original DOM text to the
      // clipboard event instead of copying that normalized editing value.
      const copy = event => {
        if (event.clipboardData) {
          event.clipboardData.setData('text/plain', text);
          event.preventDefault();
        }
      };
      document.addEventListener('copy', copy, true);
      try {
        document.execCommand('copy');
      } finally {
        document.removeEventListener('copy', copy, true);
        document.body.removeChild(textarea);
      }
      btn.classList.add('vx-copied');
      setTimeout(() => {
        btn.classList.remove('vx-copied');
      }, 1500);
    }

    createCollapseButton(codeToolbar, preEl, codeEl) {
      let btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'vx-codeblock-action-btn vx-collapse-btn';
      this.setCollapsed(codeToolbar, preEl, codeEl, btn,
                        codeToolbar.classList.contains('vx-collapsed'));
      btn.addEventListener('click', () => {
        this.setCollapsed(codeToolbar, preEl, codeEl, btn,
                          !codeToolbar.classList.contains('vx-collapsed'));
      });
      let wrapper = document.createElement('div');
      wrapper.className = 'toolbar-item';
      wrapper.appendChild(btn);
      return wrapper;
    }

    setCollapsed(codeToolbar, preEl, codeEl, btn, collapsed) {
      if (collapsed) {
        this.updateCollapsedHeight(preEl, codeEl);
      } else {
        preEl.style.maxHeight = '';
      }
      codeToolbar.classList.toggle('vx-collapsed', collapsed);
      btn.title = window.vxI18n.tr(collapsed ? 'code.expand' : 'code.collapse');
      btn.setAttribute('aria-label', btn.title);
      btn.setAttribute('aria-expanded', String(!collapsed));
      btn.innerHTML = collapsed
        ? '<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="18 15 12 9 6 15"></polyline></svg>'
        : '<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="6 9 12 15 18 9"></polyline></svg>';
    }
  }

  const actions = new CodeBlockActions();
  if (typeof VxWorker !== 'undefined' && window.vxcore) {
    class CodeBlockActionsWorker extends VxWorker {
      constructor() {
        super();
        this.name = 'codeblockactions';
        this.contextActionId = 0;
        this.contextAction = null;
      }

      resolveContextAction(x, y) {
        this.contextAction = null;
        const codeToolbar = document.elementFromPoint(x, y)?.closest('div.code-toolbar');
        if (!codeToolbar || !this.vxcore.contentContainer.contains(codeToolbar)) {
          return null;
        }
        const button = codeToolbar.querySelector('.vx-collapse-btn');
        if (!button) {
          return null;
        }
        const id = ++this.contextActionId;
        const collapsed = codeToolbar.classList.contains('vx-collapsed');
        this.contextAction = {id, button, codeToolbar, collapsed};
        return {id, collapsed};
      }

      activateContextAction(id) {
        const target = this.contextAction;
        if (!target || target.id !== id) {
          return;
        }
        this.contextAction = null;
        if (target.button.isConnected && this.vxcore.contentContainer.contains(target.codeToolbar) &&
            target.codeToolbar.querySelector('.vx-collapse-btn') === target.button &&
            target.codeToolbar.classList.contains('vx-collapsed') === target.collapsed) {
          target.button.click();
        }
      }

      registerInternal() {
        this.vxcore.on('markdownContentWillChange', () => {
          this.contextAction = null;
          actions.reset();
        });
        // Register before rendering: a zero-block highlight pass can complete
        // synchronously inside an earlier basicMarkdownRendered listener.
        this.vxcore.on('codeTokensInstalled', generation => this.bindActions(generation));
        this.vxcore.on('codeHighlightTerminated', generation => {
          if (this.isCurrentWork(generation)) {
            this.contextAction = null;
            actions.reset();
            this.finishWork(generation);
          }
        });
        this.vxcore.on('basicMarkdownRendered', generation => {
          if (!this.vxcore.getWorker('codehighlight')) {
            this.bindActions(generation);
          }
        });
      }

      bindActions(generation) {
        if (!this.isCurrentWork(generation)) {
          return;
        }
        this.contextAction = null;
        try {
          const renderer = this.vxcore.getWorker('document');
          actions.bind(this.vxcore.contentContainer, window.vxOptions,
            renderer ? renderer.langsToSkipHighlight : new Set());
        } catch (error) {
          this.vxcore.setRoundOutcome(generation, 'error', String(error));
        } finally {
          this.finishWork(generation);
        }
      }

      prepareForExport() {
        actions.layout();
      }
    }
    window.vxcore.registerWorker(new CodeBlockActionsWorker());
  } else {
    const bind = () => actions.bind(document);
    if (document.readyState === 'loading') {
      document.addEventListener('DOMContentLoaded', bind);
    } else {
      bind();
    }
  }
})();
