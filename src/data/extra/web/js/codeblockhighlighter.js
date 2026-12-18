// Native syntax tokens are UTF-16 ranges into the unchanged DOM source.
class CodeBlockHighlighter extends VxWorker {
    constructor() {
        super();
        this.name = 'codehighlight';
        this.sequence = 0;
        this.round = null;
        this.style = document.createElement('style');
        this.style.id = 'vx-syntax-style';
        document.head.appendChild(this.style);
    }

    registerInternal() {
        this.vxcore.on('basicMarkdownRendered', generation => this.render(generation));
    }

    render(generation) {
        if (!this.isCurrentWork(generation) || this.round) {
            return;
        }
        this.round = {generation, nodes: [], next: 0, batch: null, requestId: null,
                      css: new Set(), themeClass: null};
        this.style.textContent = '';
        try {
            if (!window.vxCodeHighlightBridge ||
                typeof window.vxCodeHighlightBridge.highlightCodeBlocks !== 'function') {
                throw new Error('The native code highlighting bridge is unavailable');
            }
            const renderer = this.vxcore.getWorker('document');
            if (!renderer) {
                throw new Error('The document renderer is unavailable');
            }
            // Keep the renderer's diagram/typesetting exclusion policy. Raw HTML
            // language-* classes and classes on pre are also valid input metadata.
            this.round.nodes = Array.from(renderer.getCodeNodes(null)).filter(code => {
                return code.parentElement?.tagName === 'PRE' &&
                    !renderer.langsToSkipHighlight.has(this.language(code).toLowerCase());
            });
            this.requestNextBatch();
        } catch (error) {
            this.settle('error', String(error));
        }
    }

    language(code) {
        for (const node of [code, code.parentElement]) {
            for (const name of node.classList) {
                const match = /^(?:language|lang)-(.+)$/i.exec(name);
                if (match) {
                    return match[1];
                }
            }
        }
        return '';
    }

    requestNextBatch() {
        const round = this.round;
        if (!round || !this.isCurrentWork(round.generation)) {
            return;
        }
        if (round.next === round.nodes.length) {
            this.settle('success');
            return;
        }
        const batch = [];
        let size = 0;
        while (round.next < round.nodes.length && batch.length < 64) {
            const code = round.nodes[round.next];
            // Snapshot only the batch in flight, not a second page-sized source.
            const text = code.textContent;
            if (batch.length && size + text.length > 256 * 1024) {
                break;
            }
            const id = String(round.next++);
            batch.push({id, code, text, language: this.language(code)});
            size += text.length;
        }
        round.batch = batch;
        round.requestId = 'code-' + this.id + '-' + ++this.sequence;
        window.vxCodeHighlightBridge.highlightCodeBlocks(round.requestId, round.generation,
            batch.map(({id, language, text}) => ({id, language, text})));
    }

    handleNativeResult(requestId, generation, result) {
        const round = this.round;
        if (!round || !this.isCurrentWork(generation) || generation !== round.generation ||
            requestId !== round.requestId) {
            return;
        }
        try {
            if (!result || !['success', 'cancelled', 'error'].includes(result.status)) {
                throw new Error('Invalid native code highlighting status');
            }
            if (result.status !== 'success') {
                this.settle(result.status, typeof result.error === 'string' ? result.error : '');
                return;
            }
            const identifier = /^[A-Za-z_][A-Za-z0-9_-]*$/;
            if (typeof result.themeClass !== 'string' || !identifier.test(result.themeClass) ||
                typeof result.css !== 'string' || !Array.isArray(result.blocks) ||
                result.blocks.length !== round.batch.length ||
                (round.themeClass && round.themeClass !== result.themeClass)) {
                throw new Error('Invalid native code highlighting response');
            }
            const pending = new Map(round.batch.map(block => [block.id, block]));
            const installations = [];
            for (const block of result.blocks) {
                const original = pending.get(block.id);
                if (!original || !Array.isArray(block.tokens) || !Array.isArray(block.styles) ||
                    !block.styles.every(style => typeof style === 'string' && identifier.test(style)) ||
                    !this.vxcore.contentContainer.contains(original.code) ||
                    original.code.textContent !== original.text) {
                    throw new Error('Invalid native code highlighting block');
                }
                pending.delete(block.id);
                const fragment = document.createDocumentFragment();
                let offset = 0;
                const splitsSurrogate = position => position > 0 && position < original.text.length &&
                    /[\uD800-\uDBFF]/.test(original.text[position - 1]) &&
                    /[\uDC00-\uDFFF]/.test(original.text[position]);
                for (const token of block.tokens) {
                    if (!Array.isArray(token) || token.length !== 3 || !token.every(Number.isSafeInteger)) {
                        throw new Error('Invalid native code highlighting token');
                    }
                    const [start, length, style] = token;
                    if (start < offset || length <= 0 || start + length > original.text.length ||
                        style < 0 || style >= block.styles.length ||
                        splitsSurrogate(start) || splitsSurrogate(start + length)) {
                        throw new Error('Native code highlighting range is outside its source');
                    }
                    fragment.appendChild(document.createTextNode(original.text.slice(offset, start)));
                    const span = document.createElement('span');
                    span.className = block.styles[style];
                    span.appendChild(document.createTextNode(original.text.slice(start, start + length)));
                    fragment.appendChild(span);
                    offset = start + length;
                }
                fragment.appendChild(document.createTextNode(original.text.slice(offset)));
                installations.push({code: original.code, fragment});
            }
            // Validate the entire reply before installing any of its DOM or CSS.
            round.themeClass = result.themeClass;
            if (!round.css.has(result.css)) {
                round.css.add(result.css);
                this.style.appendChild(document.createTextNode(result.css + '\n'));
            }
            for (const {code, fragment} of installations) {
                code.replaceChildren(fragment);
                code.parentElement.classList.add('vx-codeblock', result.themeClass);
            }
            round.batch = null;
            round.requestId = null;
            this.requestNextBatch();
        } catch (error) {
            this.settle('error', String(error));
        }
    }

    settle(status, error = '') {
        const round = this.round;
        if (!round) {
            return;
        }
        this.round = null;
        // Drop source snapshots before emitting control events that can retire a
        // protected document or synchronously admit another one.
        round.batch = null;
        round.nodes = [];
        try {
            if (status === 'success') {
                this.vxcore.emit('codeTokensInstalled', round.generation);
            } else {
                this.vxcore.emit('codeHighlightTerminated', round.generation, status, error);
            }
        } finally {
            this.finishWork(round.generation);
        }
    }
}

if (!window.vxOptions.strictDocument) {
    window.vxcore.registerWorker(new CodeBlockHighlighter());
}
