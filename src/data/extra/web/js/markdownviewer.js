/* Main script file for MarkdownViewer. */

window.vxTaskListHandlerInstalled = false;

// Install a delegated click handler for task list checkboxes.
// Idempotent: safe to call from either init order.
function installTaskListHandler() {
    if (window.vxTaskListHandlerInstalled) {
        return;
    }
    if (!window.vxMarkdownAdapter || !window.vxMarkdownAdapter.toggleTaskListItem
        || !window.vxcore || !window.vxcore.contentContainer) {
        return;
    }
    window.vxTaskListHandlerInstalled = true;

    window.vxcore.contentContainer.addEventListener('click', handleTaskListClick);
}

// The presentation root uses the same handler while the original nodes are relocated.
function handleTaskListClick(p_event) {
    let target = p_event.target;
    if (!target || target.tagName !== 'INPUT'
        || !target.classList.contains('task-list-item-checkbox')) {
        return;
    }

    let item = target.closest('[data-source-line]');
    if (!item) {
        // No source mapping, revert the optimistic toggle.
        target.checked = !target.checked;
        return;
    }

    let lineNumber = parseInt(item.getAttribute('data-source-line'), 10);
    if (isNaN(lineNumber)) {
        target.checked = !target.checked;
        return;
    }

    window.vxMarkdownAdapter.toggleTaskListItem(window.vxcore.documentGeneration,
                                               lineNumber, target.checked);
}

function revertTaskListItem(p_generation, p_lineNumber) {
    if (p_generation !== window.vxcore.documentGeneration) {
        return;
    }
    let selector = '[data-source-line="' + p_lineNumber + '"] input.task-list-item-checkbox';
    let checkbox = document.querySelector(selector);
    if (checkbox) {
        checkbox.checked = !checkbox.checked;
    }
}

// Keep the DOM untouched: the same text nodes are used for links, find, copy and export.
// A run is [physical line, start, end, decoded text, optional source boundaries].
class MarkdownCommentMap {
    constructor(p_root, p_runs) {
        this.byNode = new Map();
        this.bySource = [];
        const lines = new Map();
        for (const run of p_runs) {
            if (!lines.has(run[0])) {
                lines.set(run[0], {runs: [], expected: '', text: '', parts: []});
            }
            const line = lines.get(run[0]);
            line.runs.push(run);
            line.expected += run[3];
        }

        const strict = !!(window.vxOptions && window.vxOptions.strictDocument);
        const generated = 'button,script,style,nav,figure,svg,math,eq,eqn,mjx-container,' +
            '.vx-section-number,.vx-header-anchor,.vx-frontmatter,.vx-code-gutter,.toolbar,' +
            '.footnote-ref,.footnote-item,.footnote-backref,.katex,.typst-block-container,' +
            '.vx-mermaid-graph,.vx-flowchartjs-graph,.vx-graphviz-graph,.vx-wavedrom-graph,' +
            '.vx-plantuml-graph,[aria-hidden="true"]' +
            (strict ? ',.admonitionblock>table>tbody>tr>td.icon,.sectnum,.conum,#toc,.toc,' +
                '.footnote,.footnoteref,.image-placeholder' : '');
        const walker = document.createTreeWalker(p_root, NodeFilter.SHOW_TEXT);
        const ambiguous = new Set();
        let owner = null;
        let number = -1;
        let prevParent = null;
        for (let node = walker.nextNode(); node; node = walker.nextNode()) {
            const parent = node.parentElement;
            if (!node.length || parent.closest(generated)) {
                continue;
            }
            const block = parent.closest('.source-line[data-source-line]');
            if (!block) {
                continue;
            }
            let start = 0;
            let nodeEnd = node.length;
            // AsciiDoc wraps paragraphs/list-items/admonitions with formatting newlines
            // outside inline content (e.g. `<div class="paragraph">\n<p>text</p>\n</div>`
            // or `<td class="content">\nImportant note.\n</td>`).
            if (strict && !parent.closest('pre,code')) {
                if (/^[\n\r]+$/.test(node.data) &&
                    parent.matches('div.paragraph,div.admonitionblock,div.content,li,td.content,' +
                        'td.tableblock,th.tableblock,tr,tbody,thead,tfoot,table,ul,ol,dl,blockquote')) {
                    continue;
                }
                if (parent.matches('td.content')) {
                    if (node === parent.firstChild && node.data[start] === '\n') {
                        ++start;
                    }
                    if (node === parent.lastChild && nodeEnd > start && node.data[nodeEnd - 1] === '\n') {
                        --nodeEnd;
                    }
                    if (start >= nodeEnd) {
                        continue;
                    }
                }
            }
            if (block !== owner) {
                owner = block;
                prevParent = null;
                number = Number(block.dataset.sourceLine);
                // Fenced/delimited listing blocks mark <code> at the opening delimiter;
                // indented/delimited literal blocks mark <pre>.
                if (block.matches('pre > code')) {
                    ++number;
                } else if (strict && block.tagName === 'PRE' &&
                    block.closest('.literalblock') && !lines.has(number) && lines.has(number + 1)) {
                    ++number;
                }
                if (!strict && block.firstElementChild &&
                    block.firstElementChild.matches('input.task-list-item-checkbox') &&
                    node.data[0] === ' ') {
                    ++start; // cmark's space following the generated checkbox.
                }
                // AsciiDoc emits a literal space right after `<span class="sectnum">1.</span> `.
                if (strict && /^H[1-6]$/.test(block.tagName) &&
                    block.firstElementChild && block.firstElementChild.classList.contains('sectnum') &&
                    node.previousSibling === block.firstElementChild && node.data[0] === ' ') {
                    ++start;
                }
            }
            if (!strict && block.tagName === 'TABLE') {
                const row = parent.closest('tr');
                if (!row || !parent.closest('td,th')) {
                    continue;
                }
                // The delimiter row is not present in the table DOM.
                number = Number(block.dataset.sourceLine) + row.rowIndex + (row.rowIndex ? 1 : 0);
            }
            const isCell = strict && (block.tagName === 'TD' || block.tagName === 'TH') &&
                block.classList.contains('tableblock');
            while (start < nodeEnd) {
                const newline = node.data.indexOf('\n', start);
                const end = (newline < 0 || newline >= nodeEnd) ? nodeEnd : newline;
                const line = lines.get(number);
                // Multiple AsciiDoc table cells on one source line (`| A | B`) share the
                // same physical line number; aggregate their text in DOM/source order
                // instead of marking the line ambiguous.
                const shareTableLine = isCell && line && line.owner &&
                    (line.owner.tagName === 'TD' || line.owner.tagName === 'TH') &&
                    line.owner.classList.contains('tableblock') &&
                    line.owner.closest('table') === block.closest('table');
                if (end > start && (!line || (line.owner && line.owner !== block && !shareTableLine))) {
                    ambiguous.add(block);
                    if (line && line.owner) {
                        ambiguous.add(line.owner);
                    }
                } else if (end > start) {
                    if (!line.owner) {
                        line.owner = block;
                    }
                    if (shareTableLine) {
                        if (!line.owners) {
                            line.owners = new Set([line.owner]);
                        }
                        line.owners.add(block);
                    }
                    line.parts.push({node, start, end});
                    line.text += node.data.slice(start, end);
                }
                if (newline < 0 || newline >= nodeEnd) {
                    break;
                }
                ++number;
                start = newline + 1;
            }
            prevParent = parent;
        }
        for (const line of lines.values()) {
            // A substring search would silently move a duplicate label when a renderer
            // inserts or omits text. Require the complete ordered line to match instead.
            if (line.owner && line.text !== line.expected) {
                // An unaccounted newline can also shift later, otherwise identical labels.
                ambiguous.add(line.owner);
                if (line.owners) {
                    for (const o of line.owners) {
                        ambiguous.add(o);
                    }
                }
            }
        }
        for (const line of lines.values()) {
            if (!line.owner) {
                continue;
            }
            let bad = ambiguous.has(line.owner);
            if (!bad && line.owners) {
                for (const o of line.owners) {
                    if (ambiguous.has(o)) {
                        bad = true;
                        break;
                    }
                }
            }
            if (!bad) {
                this.mapLine(line);
            }
        }
    }

    mapLine(p_line) {
        let partIndex = 0;
        let consumed = 0;
        for (const run of p_line.runs) {
            const pieces = [];
            this.bySource.push({run, pieces});
            for (let offset = 0; offset < run[3].length;) {
                const part = p_line.parts[partIndex];
                const start = part.start + consumed;
                const count = Math.min(part.end - start, run[3].length - offset);
                const piece = {run, node: part.node, start, end: start + count, offset};
                pieces.push(piece);
                if (!this.byNode.has(part.node)) {
                    this.byNode.set(part.node, []);
                }
                this.byNode.get(part.node).push(piece);
                offset += count;
                consumed += count;
                if (piece.end === part.end) {
                    ++partIndex;
                    consumed = 0;
                }
            }
        }
    }

    sourceOffset(p_piece, p_local) {
        const run = p_piece.run;
        const index = p_piece.offset + p_local - p_piece.start;
        if (index < run[3].length && /[\uDC00-\uDFFF]/.test(run[3][index])) {
            return -1;
        }
        return run[4] ? run[4][index] : run[1] + index;
    }

    selection(p_range) {
        const root = p_range.commonAncestorContainer;
        const walker = document.createTreeWalker(root, NodeFilter.SHOW_ELEMENT | NodeFilter.SHOW_TEXT);
        let start = null;
        let end = -1;
        let last = null;
        let node = root.nodeType === Node.TEXT_NODE ? root : walker.nextNode();
        for (; node; node = walker.nextNode()) {
            if (!p_range.intersectsNode(node)) {
                continue;
            }
            if (node.nodeType === Node.ELEMENT_NODE) {
                // Rasterized math and diagrams can have no text children at all.
                if (node.matches('img,svg,math,eq,eqn,mjx-container,.katex,.typst-block-container')) {
                    return null;
                }
                continue;
            }
            let from = node === p_range.startContainer ? p_range.startOffset : 0;
            const to = node === p_range.endContainer ? p_range.endOffset : node.length;
            for (const piece of this.byNode.get(node) || []) {
                if (from >= piece.end || to <= piece.start || from >= to) {
                    continue;
                }
                // Only cmark's structural line separators can fall outside text runs.
                if ((from < piece.start && /[^\n]/.test(node.data.slice(from, piece.start))) ||
                    (last && last !== piece.run && last[2] > piece.run[1])) {
                    return null;
                }
                if (start === null) {
                    start = this.sourceOffset(piece, Math.max(from, piece.start));
                }
                from = Math.min(to, piece.end);
                end = this.sourceOffset(piece, from);
                last = piece.run;
            }
            if (from < to && /[^\n]/.test(node.data.slice(from, to))) {
                return null;
            }
        }
        return start !== null && start >= 0 && end > start ? [start, end] : null;
    }

    project(p_start, p_end, p_visit) {
        let lo = 0;
        let hi = this.bySource.length;
        while (lo < hi) {
            const mid = (lo + hi) >>> 1;
            if (this.bySource[mid].run[2] <= p_start) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        for (; lo < this.bySource.length; ++lo) {
            const {run, pieces} = this.bySource[lo];
            if (run[1] >= p_end) {
                break;
            }
            const index = pos => run[4] ? run[4].indexOf(pos) : pos - run[1];
            const start = index(Math.max(p_start, run[1]));
            const end = index(Math.min(p_end, run[2]));
            if (start < 0 || end <= start || /[\uDC00-\uDFFF]/.test(run[3].charAt(start))
                || /[\uDC00-\uDFFF]/.test(run[3].charAt(end))) {
                continue;
            }
            for (const piece of pieces) {
                const from = Math.max(piece.start, piece.start + start - piece.offset);
                const to = Math.min(piece.end, piece.start + end - piece.offset);
                if (from < to) {
                    const range = document.createRange();
                    range.setStart(piece.node, from);
                    range.setEnd(piece.node, to);
                    p_visit(range);
                }
            }
        }
    }
}

function bindMarkdownComments(p_adapter) {
    const core = window.vxcore;
    let generation = null;
    let runs = [];
    let comments = [];
    let map = null;
    let sheet = null;
    const hits = new Map();
    const names = [];
    const observer = new MutationObserver(() => {
        // Find can split/normalize text nodes; numbering and folding can move them.
        map = null;
        paint();
    });

    function current(p_generation) {
        return p_generation && p_generation === core.documentGeneration && !core.roundOutcome
            && !core.numOfOngoingWorkers && core.pendingData.document === null
            && !window.vxOptions.protectedView;
    }

    function clear() {
        hits.clear();
        for (const name of names) {
            CSS.highlights.delete(name);
        }
        names.length = 0;
        if (sheet) {
            sheet.replaceSync('');
        }
    }

    function scrollTo(p_range) {
        const element = p_range.startContainer.parentElement;
        for (let parent = element; parent && parent !== core.contentContainer; parent = parent.parentElement) {
            if (parent.tagName === 'DETAILS') {
                parent.open = true;
            } else if (parent.matches('.code-toolbar.vx-collapsed')) {
                const button = parent.querySelector('.vx-collapse-btn');
                if (button) {
                    button.click();
                }
            }
        }
        core.readerInteracted = true;
        core.nodeLineMapper.scrollToNode(element, false, false);
        // An entire paragraph or code block can be taller than the viewport.
        const rect = p_range.getClientRects()[0];
        if (rect) {
            window.scrollBy(0, rect.top - window.innerHeight / 2);
            const pre = element.closest('pre');
            if (pre && pre.scrollWidth > pre.clientWidth) {
                pre.scrollLeft += rect.left - pre.getBoundingClientRect().left - pre.clientWidth / 2;
            }
        }
    }

    function paint(p_scrollId) {
        clear();
        if (!comments.length || !current(generation)) {
            return;
        }
        if (observer.takeRecords().length || !map) {
            map = new MarkdownCommentMap(core.contentContainer, runs);
        }
        // Constructed stylesheets are absent from document.styleSheets (HTML export).
        // Print/PDF likewise must not include private annotations.
        if (!sheet) {
            sheet = new CSSStyleSheet({media: 'screen'});
            document.adoptedStyleSheets = document.adoptedStyleSheets.concat(sheet);
        }
        const groups = new Map();
        let target = null;
        for (const comment of comments) {
            const key = comment.color + ':' + comment.selected;
            map.project(comment.start, comment.end, range => {
                if (!groups.has(key)) {
                    const name = 'vx-comment-' + names.length;
                    const highlight = new Highlight();
                    const rule = sheet.insertRule('::highlight(' + name + ') {}');
                    const style = sheet.cssRules[rule].style;
                    style.backgroundColor = comment.color;
                    if (comment.selected) {
                        highlight.priority = 1;
                        style.textDecoration = 'underline';
                    }
                    CSS.highlights.set(name, highlight);
                    names.push(name);
                    groups.set(key, highlight);
                }
                groups.get(key).add(range);
                if (!hits.has(range.startContainer)) {
                    hits.set(range.startContainer, []);
                }
                hits.get(range.startContainer).push({range, comment});
                if (!target && p_scrollId === comment.id) {
                    target = range;
                }
            });
        }
        if (target) {
            scrollTo(target);
        }
    }

    function click(p_event) {
        if (!comments.length || !current(generation) || p_event.button !== 0 || p_event.shiftKey || p_event.ctrlKey
            || p_event.altKey || p_event.metaKey || !window.getSelection().isCollapsed) {
            return;
        }
        if (observer.takeRecords().length) {
            map = null;
            paint();
        }
        const x = p_event.clientX;
        const y = p_event.clientY;
        const caret = document.caretRangeFromPoint(x, y);
        if (!caret || !p_event.target.contains(caret.startContainer)) {
            return;
        }
        let hit = null;
        for (const {range, comment} of hits.get(caret.startContainer) || []) {
            for (const rect of range.getClientRects()) {
                if (rect.left <= x && x < rect.right && rect.top <= y && y < rect.bottom
                    && (!hit || !hit.selected)) {
                    hit = comment;
                }
            }
        }
        if (hit) {
            p_event.preventDefault();
            p_event.stopPropagation();
            p_adapter.activateComment(generation, hit.id);
        }
    }

    core.on('markdownContentWillChange', root => {
        observer.disconnect();
        document.removeEventListener('mouseup', capture);
        root.removeEventListener('click', click, true);
        clear();
        map = null;
        generation = null;
        runs = [];
        comments = [];
    });
    p_adapter.commentRunsUpdated.connect((token, data) => {
        if (!current(token) || generation === token) {
            return;
        }
        generation = token;
        runs = data;
        observer.observe(core.contentContainer, {subtree: true, characterData: true, childList: true,
            attributeFilter: ['class', 'data-source-line', 'aria-hidden']});
        core.contentContainer.addEventListener('click', click, true);
    });
    p_adapter.commentHighlightsUpdated.connect((token, ranges, scrollId) => {
        if (generation === token && current(token)) {
            comments = ranges;
            paint(scrollId);
        }
    });
    function selectedRange() {
        const selection = window.getSelection();
        let result = null;
        if (selection.rangeCount === 1 && !selection.isCollapsed) {
            const range = selection.getRangeAt(0);
            if (core.contentContainer.contains(range.commonAncestorContainer)) {
                if (observer.takeRecords().length) {
                    map = null;
                    paint();
                }
                if (!map) {
                    map = new MarkdownCommentMap(core.contentContainer, runs);
                }
                result = map.selection(range);
            }
        }
        return result;
    }
    function capture(event) {
        if (event.button !== 0 || !current(generation)) {
            return;
        }
        const result = selectedRange();
        if (result) {
            p_adapter.reportCommentGesture(generation, result[0], result[1]);
            window.getSelection().removeAllRanges();
        }
    }
    if (p_adapter.commentCaptureChanged) {
        p_adapter.commentCaptureChanged.connect((token, enabled) => {
            if (generation !== token) {
                return;
            }
            if (enabled) {
                document.addEventListener('mouseup', capture);
            } else {
                document.removeEventListener('mouseup', capture);
            }
        });
    }
    p_adapter.commentSelectionRequested.connect((token, requestId) => {
        if (generation !== token || !current(token)) {
            return;
        }
        const result = selectedRange();
        p_adapter.reportCommentSelection(token, requestId, result ? result[0] : -1, result ? result[1] : -1);
    });
}

window.vxcore.on('ready', function() {
    installImageViewHandler();
    if (window.vxMarkdownAdapter) {
        window.vxcore.kickOffMarkdown();
        installTaskListHandler();
    }
});

new QWebChannel(qt.webChannelTransport,
    function(p_channel) {
        let adapter = p_channel.objects.vxAdapter;
        // Bind native Typst before either reader kickoff or the jobs-ready handshake.
        // The channel can arrive before workers register; resolve the worker on reply.
        if (adapter.typstReady && typeof adapter.typstReady.connect === 'function'
            && ((window.vxOptions && window.vxOptions.strictDocument)
                || typeof adapter.renderTypstMath === 'function')
            && typeof adapter.renderTypstBlock === 'function'
            && typeof adapter.cancelTypst === 'function') {
            adapter.typstReady.connect(function(p_id, p_result) {
                const typst = window.vxcore.getWorker('typst');
                if (typst) {
                    typst.handleNativeResult(p_id, p_result);
                }
            });
            window.vxTypstBridge = adapter;
        }
        // Resolve on reply: the channel may precede worker registration, but must
        // be connected before setReady() can publish the first document.
        if (adapter.codeBlocksHighlighted &&
            typeof adapter.codeBlocksHighlighted.connect === 'function' &&
            typeof adapter.highlightCodeBlocks === 'function') {
            adapter.codeBlocksHighlighted.connect(function(p_id, p_generation, p_result) {
                const worker = window.vxcore.getWorker('codehighlight');
                if (worker) {
                    worker.handleNativeResult(p_id, p_generation, p_result);
                }
            });
            window.vxCodeHighlightBridge = adapter;
        }
        window.vxWebJobs.bind(p_channel.objects.vxJobs);

        // Connect signals from CPP side.
        const connect = (signal, callback) => {
            if (signal) signal.connect(callback);
        };
        if (window.vxOptions && window.vxOptions.strictDocument) {
            const core = window.vxcore;
            adapter.asciiDocUpdated.connect((html, generation, css, headings, diagrams) => {
                core.setAsciiDoc(html, generation, css, headings, diagrams);
            });
            adapter.documentInvalidated.connect(generation => core.invalidateDocument(generation));
            adapter.documentImageReady.connect((generation, id, url) => {
                core.getWorker('document').resourceReady(generation, id, url);
            });
            connect(adapter.documentPlantUmlReady, (generation, id, url) => {
                core.getWorker('document').resourceReady(generation, id, url);
            });
            adapter.documentScrollRequested.connect((generation, line, anchor) => {
                if (!generation || generation !== core.documentGeneration) return;
                if (line >= 0) core.scrollToLine(line);
                else if (anchor) core.scrollToAnchor(anchor);
            });
        }
        connect(adapter.presentationModeRequested, function(p_active, p_darkTheme) {
            if (window.vxPresentation) {
                window.vxPresentation.setActive(p_active, p_darkTheme);
            } else if (p_active) {
                adapter.setPresentationState(false, 'The presentation runtime is unavailable');
            }
        });

        connect(adapter.htmlUpdated, function(p_html, p_generation) {
            window.vxcore.setRenderedHtml(p_html, p_generation);
        });

        if (adapter.commentRunsUpdated) {
            bindMarkdownComments(adapter);
        }

        if (adapter.baseUrlUpdated) {
            adapter.baseUrlUpdated.connect(function(p_baseUrl) {
                window.vxcore.setBaseUrl(p_baseUrl);
            });
        }

        if (adapter.sectionNumberOptionsPushed) {
            adapter.sectionNumberOptionsPushed.connect(function(p_options) {
                const worker = window.vxcore.getWorker('sectionnumber');
                if (worker && typeof worker.setPushedOptions === 'function') {
                    worker.setPushedOptions(p_options);
                }
            });
        }

        connect(adapter.editLineNumberUpdated, function(p_lineNumber) {
            window.vxcore.scrollToLine(p_lineNumber);
        });

        if (adapter.persistentLineRequested) {
            adapter.persistentLineRequested.connect(function(p_generation, p_lineNumber) {
                window.vxcore.restorePersistentLine(p_generation, p_lineNumber);
            });
        }
        if (adapter.historyReplayRequested) {
            adapter.historyReplayRequested.connect(function(p_generation, p_requestId, p_lineNumber) {
                window.vxcore.replayHistoryLine(p_generation, p_requestId, p_lineNumber);
            });
        }


        connect(adapter.anchorScrollRequested, function(p_anchor) {
            window.vxcore.scrollToAnchor(p_anchor);
        });

        connect(adapter.sourcePositionRequested, function(p_generation, p_sourcepos, p_lineNumber) {
            window.vxcore.navigateToSourcePosition(p_generation, p_sourcepos, p_lineNumber);
        });

        adapter.scrollRequested.connect(function(p_up) {
            window.vxcore.scroll(p_up);
        });

        connect(adapter.crossCopyRequested, function(p_id, p_timeStamp, p_target, p_baseUrl, p_html) {
            window.vxcore.crossCopy(p_id, p_timeStamp, p_target, p_baseUrl, p_html);
        });

        adapter.findTextRequested.connect(function(p_texts, p_options, p_currentMatchLine) {
            window.vxcore.findText(p_texts, p_options, p_currentMatchLine);
        });

        adapter.contentRequested.connect(function(p_generation) {
            window.vxcore.saveContent(p_generation);
        });

        connect(adapter.graphRenderDataReady, function(p_id, p_index, p_format, p_data, p_success) {
            window.vxcore.graphRenderDataReady(p_id, p_index, p_format, p_data, p_success);
        });

        connect(adapter.taskListToggleRejected, function(p_generation, p_lineNumber) {
            revertTaskListItem(p_generation, p_lineNumber);
        });
        // Publish the channel prerequisite only after every native signal is
        // connected. Helper constructors may publish headings/copy targets,
        // and ready can synchronously deliver the first document.
        window.vxMarkdownAdapter = adapter;

        installImageViewHandler();
        console.log('QWebChannel has been set up');
        window.vxcore.tryInitialize();
        if (window.vxcore.initialized) {
            window.vxcore.kickOffMarkdown();
            installTaskListHandler();
        }
    });

function installImageViewHandler() {
    if (window.vxImageViewer) {
        window.vxImageViewer.bindAdapter(window.vxMarkdownAdapter);
    }
}

