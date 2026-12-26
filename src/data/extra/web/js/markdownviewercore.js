/*
    Markdown events:
        - renderedHtmlUpdated(p_html, p_generation)
        - markdownContentWillChange(p_node)
        - basicMarkdownRendered()
        - fullMarkdownRendered()
*/
class MarkdownViewerCore extends VXCore {
    constructor() {
        super();

        // name -> worker.
        this.workers = new Map();

        this.numOfOngoingWorkers = 0;
        this.documentGeneration = null;
        this.ongoingWorkers = new Set();
        this.finishingRound = false;
        this.exportInProgress = false;
        this.roundOutcome = null;
        this.on('codeHighlightTerminated', (generation, status, error) => {
            this.setRoundOutcome(generation, status, error);
        });

        this.pendingData = {
            document: null,
            lineNumber: -1,
            anchor: null
        }

        this.numOfMuteScroll = 0;

        this.navigationSnapshot = 0;
        this.navigationTargets = [];
        this.navigationLinkDestinations = new WeakMap();

        // Dict mapping from {id, index} to callback for renderGraph().
        this.renderGraphCallbacks = {}
    }

    canInitialize() {
        return !!window.vxMarkdownAdapter;
    }

    initOnLoad() {
        // Init DOM nodes.
        this.bodyContainer = document.getElementById('body-container');
        this.contentContainer = document.getElementById('vx-content');
        this.inplacePreviewContainer = document.getElementById('vx-inplace-preview');

        const bodyStyle = window.getComputedStyle(document.body);
        this.originalBodyBackgroundColor = bodyStyle.backgroundColor;
        this.originalBodyPadding = bodyStyle.padding;

        this.nodeLineMapper = new NodeLineMapper(this, this.contentContainer);
        // Input can reach Chromium after the native readiness check but before the signal.
        for (const event of ['wheel', 'pointerdown', 'touchstart', 'keydown']) {
            window.addEventListener(event, () => { this.readerInteracted = true; },
                                    {capture: true, passive: true});
        }
        this.setHeadingFoldingEnabled(window.vxOptions.headingFoldingEnabled);

        if (window.vxOptions.strictDocument) {
            this.contentContainer.classList.add('vx-asciidoc');
        } else {
            this.crossCopyer = new CrossCopy(this);
        }

        this.searcher = new MarkJs(this, this.contentContainer);

        this.setContentContainerOption('vx-constrain-image-width',
                                       window.vxOptions.constrainImageWidthEnabled || !window.vxOptions.scrollable);
        this.setContentContainerOption('vx-image-align-center',
                                       window.vxOptions.imageAlignCenterEnabled);
        this.setContentContainerOption('vx-indent-first-line',
                                       window.vxOptions.indentFirstLineEnabled);
        this.setContentContainerOption('line-numbers',
                                       window.vxOptions.codeBlockLineNumberEnabled);
        this.setContentContainerOption('vx-code-wrap',
                                       window.vxOptions.codeBlockLineWrapEnabled);
        this.setBodyOption('vx-transparent-background',
                           window.vxOptions.transparentBackgroundEnabled);
        this.setContentContainerOption('vx-nonscrollable',
                                       !window.vxOptions.scrollable);

        this.setBodySize(window.vxOptions.bodyWidth, window.vxOptions.bodyHeight);
        document.body.style.height = '800';
    }

    setContentContainerOption(p_class, p_enabled) {
        if (p_enabled) {
            this.contentContainer.classList.add(p_class);
        } else {
            this.contentContainer.classList.remove(p_class);
        }
    }

    setBodyOption(p_class, p_enabled) {
        if (p_enabled) {
            document.body.classList.add(p_class);
        } else {
            document.body.classList.remove(p_class);
        }
    }

    setHeadingFoldingEnabled(p_enabled) {
        window.vxOptions.headingFoldingEnabled = p_enabled;
        this.nodeLineMapper.setHeadingFoldingEnabled(p_enabled);
    }

    registerWorker(p_worker) {
        this.workers.set(p_worker.name, p_worker);

        p_worker.register(this);
    }

    setRoundOutcome(p_generation, p_status, p_error) {
        if (p_generation !== this.documentGeneration || this.numOfOngoingWorkers === 0
            || (p_status !== 'error' && p_status !== 'cancelled')) {
            return;
        }
        // A failure is never downgraded by a subsequent cancellation.
        if (!this.roundOutcome || p_status === 'error') {
            this.roundOutcome = {status: p_status, error: p_error || ''};
        }
    }

    finishWorker(p_name, p_generation) {
        if (p_generation !== this.documentGeneration || !this.ongoingWorkers.delete(p_name)) {
            return;
        }
        this.numOfOngoingWorkers = this.ongoingWorkers.size;
        if (this.numOfOngoingWorkers !== 0) {
            return;
        }
        if (this.asciiDoc) {
            // Native PDF and snapshots must see the settled image dimensions. The
            // math worker separately waits for the faces used by the current page.
            this.finishingRound = true;
            const images = Array.from(this.contentContainer.querySelectorAll('img[src]'));
            Promise.all(images.map(image => image.decode().catch(() => {
                if (this.documentGeneration === p_generation) image.removeAttribute('src');
            }))).then(() => {
                if (this.documentGeneration === p_generation) this.finishRound(p_generation);
            });
        } else {
            this.finishRound(p_generation);
        }
    }

    finishRound(p_generation) {
        // Keep replacement out of this worker's completion stack, including
        // reentrant bridge/event listeners and explicitly empty pending HTML.
        this.finishingRound = true;
        try {
            if (this.roundOutcome?.status === 'error') {
                window.vxMarkdownAdapter.setWorkFailed(p_generation, this.roundOutcome.error);
            } else if (this.roundOutcome?.status === 'cancelled') {
                window.vxMarkdownAdapter.setWorkCancelled(p_generation);
            } else {
                this.emit('fullMarkdownRendered');
                window.vxMarkdownAdapter.setWorkFinished(p_generation);
            }
        } finally {
            Promise.resolve().then(() => {
                if (this.documentGeneration !== p_generation) return;
                this.finishingRound = false;
                this.startPendingDocument();
            });
        }
    }

    startPendingDocument() {
        if (this.numOfOngoingWorkers > 0 || this.finishingRound || this.exportInProgress) {
            return;
        }
        if (this.pendingData.document !== null) {
            const pending = this.pendingData.document;
            this.pendingData.document = null;
            this.setRenderedHtml(pending.html, pending.generation, pending.asciiDoc);
        } else {
            if (this.pendingData.lineNumber > -1) {
                this.scrollToLine(this.pendingData.lineNumber);
            }
            if (this.pendingData.anchor) {
                this.scrollToAnchor(this.pendingData.anchor);
            }
        }
    }

    getWorker(p_name) {
        return this.workers.get(p_name);
    }

    // Flatten whatever the export target cannot render, then tell the C++ side the page is ready.
    //
    // p_options: { rasterizeMath: bool, rasterizeDiagrams: bool }.
    //
    // Every worker MAY implement `prepareForExport(p_options)` and return a Promise (or nothing
    // when it has no work to do). This is the ONLY export entry point the C++ side knows about:
    // it must not name individual workers, so a new renderer can join simply by implementing the
    // hook. onPdfRenderReady() is signalled exactly once, after every hook has settled - a
    // rejected hook is logged and treated as done, so one broken renderer cannot hang the export.
    prepareForExport(p_options) {
        if (window.vxPresentation) {
            window.vxPresentation.setActive(false);
        }
        if (this.exportInProgress || this.numOfOngoingWorkers > 0 || this.roundOutcome
            || this.pendingData.document !== null || this.documentGeneration === null) {
            return;
        }
        const generation = this.documentGeneration;
        this.exportInProgress = true;
        let options = p_options || {};
        let tasks = [];
        this.workers.forEach(function (p_worker) {
            if (!p_worker || typeof p_worker.prepareForExport !== 'function') {
                return;
            }

            try {
                let task = p_worker.prepareForExport(options);
                if (task) {
                    tasks.push(Promise.resolve(task).catch(function (p_err) {
                        console.error('prepareForExport failed', p_worker.name, p_err);
                    }));
                }
            } catch (p_err) {
                console.error('prepareForExport threw', p_worker.name, p_err);
            }
        });

        Promise.all(tasks).then(() => {
            this.exportInProgress = false;
            if (this.documentGeneration === generation && this.pendingData.document === null) {
                window.vxMarkdownAdapter.onPdfRenderReady();
            }
            this.startPendingDocument();
        });
    }

    kickOffMarkdown() {
        if (this.kickedOff || !this.initialized || !window.vxMarkdownAdapter) {
            return;
        }

        console.log('viewer is ready now, kick off Markdown');
        this.kickedOff = true;

        window.vxMarkdownAdapter.setReady(true);
    }

    setBaseUrl(p_baseUrl) {
        if (!document.head || typeof p_baseUrl !== 'string' || !p_baseUrl) {
            return;
        }
        let base = document.head.querySelector('base');
        if (!base) {
            base = document.createElement('base');
            document.head.insertBefore(base, document.head.firstChild);
        }
        base.setAttribute('href', p_baseUrl);
        this.pendingData.lineNumber = -1;
        this.pendingData.anchor = null;
    }

    invalidateDocument(generation) {
        if (!generation || generation !== this.documentGeneration || !this.asciiDoc) return;
        // Revoke the round without blanking the last display. In particular a native
        // callback cancelled by C++ must not keep a replacement waiting forever.
        this.documentGeneration = null;
        this.asciiDoc = null;
        this.pendingData = {document: null, lineNumber: -1, anchor: null};
        this.roundOutcome = {status: 'cancelled'};
        this.finishingRound = false;
        this.ongoingWorkers.clear();
        this.numOfOngoingWorkers = 0;
        this.navigationTargets = [];
        ++this.navigationSnapshot;
        this.navigationLinkDestinations = new WeakMap();
        this.getWorker('document').cancelResources();
        if (this.searcher) this.searcher.clearCache();
        this.emit('markdownContentWillChange', this.contentContainer);
        for (const worker of this.workers.values()) {
            if (typeof GraphRenderer !== 'undefined' && worker instanceof GraphRenderer) {
                worker.passActive = false;
                worker.initPendingForPass = false;
                worker.reset();
            }
        }
    }

    setAsciiDoc(html, generation, css, headings, diagrams) {
        if (!generation || generation === this.documentGeneration) return;
        this.invalidateDocument(this.documentGeneration);
        this.setRenderedHtml(html, generation, {css, headings, diagrams});
    }

    setRenderedHtml(p_html, p_generation, p_asciiDoc = null) {
        // The producer token is opaque. Never derive document identity from a
        // source revision, an editor generation or a JavaScript counter.
        if (window.vxOptions?.strictDocument && !p_asciiDoc) return;
        if (typeof p_generation !== 'string' || !p_generation
            || p_generation === this.documentGeneration) {
            return;
        }
        if (window.vxPresentation) {
            window.vxPresentation.setActive(false);
        }
        ++this.navigationSnapshot;
        this.navigationTargets = [];
        if (this.numOfOngoingWorkers > 0 || this.finishingRound || this.exportInProgress) {
            this.pendingData.document = { html: p_html, generation: p_generation, asciiDoc: p_asciiDoc };
            return;
        }
        this.documentGeneration = p_generation;
        this.asciiDoc = p_asciiDoc;
        this.readerInteracted = false;
        this.roundOutcome = null;
        this.pendingData.document = null;
        this.ongoingWorkers = new Set(this.workers.keys());
        this.numOfOngoingWorkers = this.ongoingWorkers.size;
        for (const worker of this.workers.values()) {
            worker.beginWork(p_generation);
        }
        this.emit('renderedHtmlUpdated', p_html, p_generation);
    }

    // CSS client coordinates, shared by snapshot collection and activation revalidation.
    visibleNavigationRect(p_element) {
        if (!this.contentContainer || !p_element || !p_element.isConnected
            || !this.contentContainer.contains(p_element)) {
            return null;
        }
        const viewport = Utils.viewPortRect();
        let left = 0;
        let top = 0;
        let right = viewport.width;
        let bottom = viewport.height;
        for (let node = p_element; node; node = node.parentElement) {
            const style = window.getComputedStyle(node);
            if (style.display === 'none' || style.visibility !== 'visible'
                || style.contentVisibility === 'hidden' || Number(style.opacity) === 0) {
                return null;
            }
            // Chromium can retain client rects for closed details contents.
            if (node.tagName === 'DETAILS' && !node.open) {
                const summary = node.querySelector(':scope > summary');
                if (!summary || !summary.contains(p_element)) {
                    return null;
                }
            }
            if (node === p_element) {
                continue;
            }
            const clipsX = /^(hidden|clip|scroll|auto)$/.test(style.overflowX);
            const clipsY = /^(hidden|clip|scroll|auto)$/.test(style.overflowY);
            if (clipsX || clipsY) {
                const rect = node.getBoundingClientRect();
                if (clipsX) {
                    left = Math.max(left, rect.left + node.clientLeft);
                    right = Math.min(right, rect.left + node.clientLeft + node.clientWidth);
                }
                if (clipsY) {
                    top = Math.max(top, rect.top + node.clientTop);
                    bottom = Math.min(bottom, rect.top + node.clientTop + node.clientHeight);
                }
            }
        }
        for (const fragment of p_element.getClientRects()) {
            const x = Math.max(left, fragment.left);
            const y = Math.max(top, fragment.top);
            const width = Math.min(right, fragment.right) - x;
            const height = Math.min(bottom, fragment.bottom) - y;
            if ([x, y, width, height].every(Number.isFinite) && width > 0 && height > 0) {
                return { x, y, width, height };
            }
        }
        return null;
    }

    // Context-menu positions use the same CSS client coordinates as navigation hints.
    resolveContextLink(p_x, p_y) {
        if (!this.initialized || !this.contentContainer || this.numOfOngoingWorkers > 0
            || this.finishingRound || this.pendingData.document !== null
            || !Number.isFinite(p_x) || !Number.isFinite(p_y)) {
            return null;
        }
        const hit = document.elementFromPoint(p_x, p_y);
        const element = hit && hit.closest('a[href]');
        if (!element || !this.visibleNavigationRect(element)) {
            return null;
        }
        const href = window.vxOptions.protectedView || window.vxOptions.strictDocument
            ? this.navigationLinkDestinations.get(element) : element.getAttribute('href');
        if (!href || !href.trim() || href === '#') {
            return null;
        }
        try {
            return { href, url: new URL(href, document.baseURI).href };
        } catch (_) {
            return null;
        }
    }

    getNavigationTargets() {
        ++this.navigationSnapshot;
        this.navigationTargets = [];
        const result = { snapshot: this.navigationSnapshot, targets: [] };
        if (!this.initialized || !this.contentContainer || this.numOfOngoingWorkers > 0
            || this.pendingData.document !== null) {
            return result;
        }
        for (const element of this.contentContainer.querySelectorAll('a[href]')) {
            const domHref = element.getAttribute('href');
            const href = window.vxOptions.protectedView || window.vxOptions.strictDocument
                ? this.navigationLinkDestinations.get(element) : domHref;
            if (!href || !href.trim() || href === '#') {
                continue;
            }
            let url;
            try { url = new URL(href, document.baseURI).href; } catch (_) { continue; }
            const rect = this.visibleNavigationRect(element);
            if (!rect) {
                continue;
            }
            const index = this.navigationTargets.length;
            this.navigationTargets.push({ element, domHref, href, url, rect });
            result.targets.push({ index, x: rect.x, y: rect.y,
                                  width: rect.width, height: rect.height });
        }
        // Snapshot indices keep DOM identity even when hints are assigned in visual order.
        result.targets.sort((a, b) => a.y - b.y || a.x - b.x || a.index - b.index);
        return result;
    }

    resolveNavigationTarget(p_snapshot, p_index) {
        if (p_snapshot !== this.navigationSnapshot || !Number.isInteger(p_index) || p_index < 0
            || !this.initialized || this.numOfOngoingWorkers > 0 || this.pendingData.document !== null) {
            return null;
        }
        const target = this.navigationTargets[p_index];
        if (!target || target.element.getAttribute('href') !== target.domHref) {
            return null;
        }
        const href = window.vxOptions.protectedView || window.vxOptions.strictDocument
            ? this.navigationLinkDestinations.get(target.element) : target.domHref;
        if (href !== target.href) {
            return null;
        }
        try {
            if (new URL(href, document.baseURI).href !== target.url) {
                return null;
            }
        } catch (_) { return null; }
        const rect = this.visibleNavigationRect(target.element);
        if (!rect || rect.x !== target.rect.x || rect.y !== target.rect.y
            || rect.width !== target.rect.width || rect.height !== target.rect.height) {
            return null;
        }
        return { href: target.href, url: target.url };
    }

    navigateToSourcePosition(p_generation, p_sourcepos, p_lineNumber) {
        if (!this.initialized || !p_generation || p_generation !== this.documentGeneration
            || this.numOfOngoingWorkers > 0 || this.pendingData.document !== null) {
            return false;
        }
        this.pendingData.lineNumber = -1;
        this.pendingData.anchor = null;
        return this.nodeLineMapper.navigateToSourcePosition(p_sourcepos, p_lineNumber);
    }

    restorePersistentLine(p_generation, p_lineNumber) {
        if (!this.initialized || !p_generation || p_generation !== this.documentGeneration
            || this.numOfOngoingWorkers > 0 || this.pendingData.document !== null
            || this.roundOutcome || document.hidden || !this.contentContainer.getClientRects().length
            || !Number.isInteger(p_lineNumber) || p_lineNumber < 0) {
            return;
        }
        if (!this.readerInteracted) {
            // The native request already waited for the final render. Do not leave another
            // deferred scroll behind that could overtake user input or an explicit jump.
            this.nodeLineMapper.scrollToLine(p_lineNumber, false);
        }
        this.nodeLineMapper.updateTopLineNumber();
    }

    replayHistoryLine(p_generation, p_requestId, p_lineNumber) {
        if (!this.initialized || !p_generation || p_generation !== this.documentGeneration
            || !Number.isInteger(p_lineNumber) || p_lineNumber < 0) {
            return;
        }
        this.nodeLineMapper.scrollToLine(p_lineNumber, false);
        const topLine = this.nodeLineMapper.updateTopLineNumber();
        if (window.vxMarkdownAdapter &&
            typeof window.vxMarkdownAdapter.acknowledgeHistoryReplay === 'function') {
            window.vxMarkdownAdapter.acknowledgeHistoryReplay(
                p_generation,
                p_requestId,
                Number.isInteger(topLine) && topLine >= 0 ? topLine : p_lineNumber);
        }
    }

    scrollToLine(p_lineNumber) {
        if (p_lineNumber < 0) {
            return;
        }
        if (this.numOfOngoingWorkers > 0 || (this.asciiDoc && this.finishingRound)) {
            if (this.asciiDoc) this.pendingData.anchor = null;
            this.pendingData.lineNumber = p_lineNumber;
            console.log('wait for render finish before scroll');
        } else {
            this.pendingData.lineNumber = -1;
            this.nodeLineMapper.scrollToLine(p_lineNumber, !this.asciiDoc);
        }
    }

    scrollToAnchor(p_anchor) {
        if (window.vxPresentation && window.vxPresentation.scrollToAnchor(p_anchor)) {
            return;
        }
        if (!p_anchor) {
            return;
        }
        if (this.numOfOngoingWorkers > 0 || (this.asciiDoc && this.finishingRound)) {
            if (this.asciiDoc) this.pendingData.lineNumber = -1;
            this.pendingData.anchor = p_anchor;
            console.log('wait for render finish before scroll');
        } else {
            this.pendingData.anchor = '';
            this.nodeLineMapper.scrollToAnchor(p_anchor);
        }
    }

    setBasicMarkdownRendered(p_generation) {
        if (p_generation === this.documentGeneration && this.ongoingWorkers.has('document')) {
            this.emit('basicMarkdownRendered', p_generation);
        }
    }

    muteScroll() {
        ++this.numOfMuteScroll;
    }

    unmuteScroll() {
        window.setTimeout(() => {
            if (this.numOfMuteScroll > 0) {
                --this.numOfMuteScroll;
                if (this.numOfMuteScroll == 0) {
                    this.nodeLineMapper.updateAfterScrollUnmuted();
                }
            }
        }, 1000);
    }

    isScrollMuted() {
        return this.numOfMuteScroll > 0;
    }

    setTopLineNumber(p_lineNumber) {
        if (this.documentGeneration && !this.roundOutcome && this.numOfOngoingWorkers === 0
            && this.pendingData.document === null && !document.hidden
            && this.contentContainer.getClientRects().length && Number.isInteger(p_lineNumber)
            && p_lineNumber >= 0) {
            window.vxMarkdownAdapter.setTopLineNumber(p_lineNumber, this.documentGeneration);
        }
    }

    setHeadings(p_headings, p_hasSectionNumber) {
        window.vxMarkdownAdapter.setHeadings(p_headings, p_hasSectionNumber);
    }

    setCurrentHeadingAnchor(p_idx, p_anchor) {
        if (window.vxOptions.strictDocument) {
            if (this.documentGeneration && !this.numOfOngoingWorkers && !this.roundOutcome) {
                window.vxMarkdownAdapter.setDocumentHeading(this.documentGeneration, p_anchor);
            }
        } else {
            window.vxMarkdownAdapter.setCurrentHeadingAnchor(p_idx, p_anchor);
        }
    }

    scroll(p_up) {
        if (window.vxPresentation && window.vxPresentation.isActive()) {
            window.vxPresentation.scroll(p_up);
            return;
        }
        EasyAccess.scroll(p_up);
    }

    setKeyPress(p_key, p_ctrl, p_shift, p_meta) {
        window.vxMarkdownAdapter.setKeyPress(p_key, p_ctrl, p_shift, p_meta);
    }

    zoom(p_zoomIn) {
        window.vxMarkdownAdapter.zoom(p_zoomIn);
    }

    setCrossCopyTargets(p_targets) {
        window.vxMarkdownAdapter.setCrossCopyTargets(p_targets);
    }

    crossCopy(p_id, p_timeStamp, p_target, p_baseUrl, p_html) {
        this.crossCopyer.crossCopy(p_id, p_timeStamp, p_target, p_baseUrl, p_html);
    }

    setCrossCopyResult(p_id, p_timeStamp, p_html) {
        window.vxMarkdownAdapter.setCrossCopyResult(p_id, p_timeStamp, p_html);
    }

    findText(p_texts, p_options, p_currentMatchLine) {
        this.searcher.findText(p_texts, p_options, p_currentMatchLine);
    }

    showFindResult(p_texts, p_totalMatches, p_currentMatchIndex) {
        window.vxMarkdownAdapter.setFindText(p_texts, p_totalMatches, p_currentMatchIndex);
    }

    saveContent(p_generation) {
        if (p_generation !== this.documentGeneration || !this.initialized
            || this.numOfOngoingWorkers > 0 || this.pendingData.document !== null
            || this.exportInProgress || this.roundOutcome) {
            return;
        }
        if (this.asciiDoc) {
            const snapshot = this.getWorker('document').snapshot();
            window.vxMarkdownAdapter.setSavedContent(p_generation, '', snapshot.css,
                                                     snapshot.html, 'vx-asciidoc-page');
            return;
        }
        if (window.vxPresentation) {
            window.vxPresentation.setActive(false);
        }
        // fetchStyleContent() serializes even media="not all" stylesheets. Keep presentation
        // assets out of reader exports, then synchronously put their links back in place.
        const styles = Array.from(document.querySelectorAll('[data-vx-presentation-style]'))
            .map(link => [link, document.createComment('vx-presentation-style')]);
        for (const [link, placeholder] of styles) {
            link.replaceWith(placeholder);
        }
        try {
            window.vxMarkdownAdapter.setSavedContent(p_generation, "",
                                                     Utils.fetchStyleContent(),
                                                     this.contentContainer.outerHTML,
                                                     document.body.classList.value);
        } finally {
            for (const [link, placeholder] of styles) {
                placeholder.replaceWith(link);
            }
        }
    }

    setBodySize(p_width, p_height) {
        if (p_width > 0) {
            document.body.style.width = p_width + 'px';
        }

        if (p_height > 0) {
            document.body.style.height = p_height + 'px';
        }
    }

    setContentMaxWidth(p_maxWidth) {
        if (p_maxWidth > 0) {
            this.bodyContainer.style.maxWidth = p_maxWidth + 'px';
            this.bodyContainer.style.marginLeft = 'auto';
            this.bodyContainer.style.marginRight = 'auto';
            this.bodyContainer.style.backgroundColor = this.originalBodyBackgroundColor;
            this.bodyContainer.style.padding = this.originalBodyPadding;

            this.contentContainer.style.maxWidth = 'none';
            this.contentContainer.style.marginLeft = '';
            this.contentContainer.style.marginRight = '';

            document.body.style.padding = '0';

            document.body.style.backgroundColor = '';
        } else {
            document.body.style.backgroundColor = '';
            document.body.style.padding = '';

            this.bodyContainer.style.backgroundColor = '';
            this.bodyContainer.style.padding = '';
            this.bodyContainer.style.maxWidth = '';
            this.bodyContainer.style.marginLeft = '';
            this.bodyContainer.style.marginRight = '';

            this.contentContainer.style.maxWidth = '';
            this.contentContainer.style.marginLeft = '';
            this.contentContainer.style.marginRight = '';
        }
    }

    renderGraph(p_id, p_index, p_format, p_lang, p_text, p_callback, p_imageIndex = 0) {
        this.renderGraphCallbacks[p_id + '_' + p_index] = p_callback;
        window.vxMarkdownAdapter.renderGraph(p_id, p_index, p_format, p_lang, p_text, p_imageIndex);
    }

    graphRenderDataReady(p_id, p_index, p_format, p_data, p_success) {
        let key = p_id + '_' + p_index;
        let found = key in this.renderGraphCallbacks;
        console.log('markdownviewercore graphRenderDataReady: key=', key, 'format=', p_format,
                    'dataLen=', p_data ? p_data.length : 0, 'callbackFound=', found);
        if (found) {
            this.renderGraphCallbacks[key](p_id, p_index, p_format, p_data, p_success);
            delete this.renderGraphCallbacks[key];
        }
    }
}

window.vxcore = new MarkdownViewerCore();
