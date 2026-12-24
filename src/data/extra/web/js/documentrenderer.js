// Classify code nodes by lang.
class CodeNodeStoreByLang {
    constructor() {
        this.prefix = 'lang-';

        // [class] -> NodeList.
        this.knownNodes = new Map();

        // Nodes without lang specified or unknown langs.
        this.unknownNodes = [];
    }

    // Register @p_langs as known langs.
    registerLangs(p_langs) {
        p_langs.forEach((p_lang) => {
            this.knownNodes.set(this.prefix + p_lang, []);
        });
    }

    // Add one node to store.
    addNode(p_node) {
        if (!p_node || p_node.tagName.toLowerCase() != 'code') {
            return;
        }

        for (let i = 0; i < p_node.classList.length; ++i) {
            let key = p_node.classList[i];
            if (key.startsWith(this.prefix)) {
                if (this.knownNodes.has(key)) {
                    let val = this.knownNodes.get(key);
                    val.push(p_node);
                    this.knownNodes.set(key, val);
                    return;
                }
                // We assume that there is only one lang- class.
                break;
            }
        }

        this.unknownNodes.push(p_node);
    }

    // Clear all nodes.
    clearNodes() {
        for (let key of this.knownNodes.keys()) {
            this.knownNodes.set(key, []);
        }

        this.unknownNodes = [];
    }

    getNodes(p_langs) {
        if (!p_langs || p_langs.length == 0) {
            return this.unknownNodes;
        }

        let nodes = [];
        p_langs.forEach((p_lang) => {
            let c = this.prefix + p_lang;
            if (this.knownNodes.has(c)) {
                if (nodes.length == 0) {
                    nodes = this.knownNodes.get(c);
                } else {
                    nodes = nodes.concat(this.knownNodes.get(c));
                }
            }
        });

        return nodes;
    }
}

// Installs native HTML; Markdown syntax and heading identities belong to cmark.
class DocumentRenderer extends VxWorker {
    constructor() {
        super();
        this.name = 'document';
        this.langsToSkipHighlight = new Set();
        this.preNodes = null;
        this.codeNodesStore = new CodeNodeStoreByLang();
        this.codeNodesCollected = false;
        this.xssFilter = null;
        this.nextResourceId = 0;
        this.resources = new Map();
        this.nextContextId = 0;
    }

    registerInternal() {
        this.vxcore.on('renderedHtmlUpdated', (p_html, p_generation) => {
            this.render(this.vxcore.contentContainer, p_html, p_generation);
        });
    }

    sanitizeFragment(p_html) {
        const urlAttributes = ['href', 'src', 'cite', 'poster'];
        if (!this.xssFilter) {
            const whiteList = Object.assign({}, window.filterXSS.getDefaultWhiteList(), {
                details: ['open'], summary: [], figure: [], figcaption: [],
                input: ['disabled', 'type', 'checked'], span: [], eq: [], eqn: [],
                nav: [], section: [], mark: [], sub: [], sup: []
            });
            // Native decorations and raw HTML share one untrusted fragment. Retain
            // viewer metadata without allowing event attributes or active URLs.
            for (const tag of Object.keys(whiteList)) {
                whiteList[tag] = Array.from(new Set(whiteList[tag].concat([
                    'class', 'id', 'style', 'title', 'role', 'aria-label', 'aria-hidden',
                    'data-source-line', 'data-source-line-end', 'data-sourcepos',
                    'vx-data-anchor-icon'
                ])));
            }
            this.xssFilter = new window.filterXSS.FilterXSS({
                whiteList,
                safeAttrValue: (tag, name, value, cssFilter) => {
                    if (urlAttributes.includes(name)) {
                        // Preserve authored URLs until the inert HTML parser decodes
                        // their attributes. This intermediate HTML is never installed.
                        return window.filterXSS.escapeAttrValue(value);
                    }
                    return window.filterXSS.safeAttrValue(tag, name, value, cssFilter);
                }
            });
        }
        const template = document.createElement('template');
        template.innerHTML = this.xssFilter.process(p_html);
        for (const node of template.content.querySelectorAll('[href], [src], [cite], [poster]')) {
            for (const name of urlAttributes) {
                if (!node.hasAttribute(name)) {
                    continue;
                }
                let url;
                try {
                    // Match browser entity decoding and URL control-character handling,
                    // including java&Tab;script:. Never resolve relative links in place.
                    url = new URL(node.getAttribute(name), document.baseURI);
                } catch (_) {
                    node.removeAttribute(name);
                    continue;
                }
                if (url.protocol === 'javascript:' || url.protocol === 'vbscript:'
                    || (url.protocol === 'data:'
                        && !(node.tagName === 'IMG' && name === 'src'
                            && /^data:image\/(?:gif|png|jpeg|webp|svg\+xml)[;,]/i.test(url.href)))) {
                    node.removeAttribute(name);
                }
            }
        }
        // Connect exactly the nodes checked above; serializing and reparsing could
        // change the interpretation at the security boundary.
        return template.content;
    }

    render(p_node, p_html, p_generation) {
        this.vxcore.emit('markdownContentWillChange', p_node);
        this.codeNodesStore.clearNodes();
        this.codeNodesCollected = false;
        this.preNodes = null;
        if (window.vxOptions.protectedView || window.vxOptions.strictDocument) {
            this.vxcore.navigationLinkDestinations = new WeakMap();
            return this.renderRestricted(p_node, p_html, p_generation);
        }
        if (window.vxOptions.protectFromXss) {
            p_node.replaceChildren(this.sanitizeFragment(p_html));
        } else {
            p_node.innerHTML = p_html;
        }
        // Rejected browser navigation still emits loadStarted and retires the bridge.
        // Keep the current document alive when a link opens through native policy.
        for (const link of p_node.querySelectorAll('a[href]')) {
            const href = link.getAttribute('href');
            // Script actions and browser-owned document loads keep their existing behavior.
            if (!href || ['javascript:', 'vbscript:', 'data:', 'devtools:', 'chrome-devtools:']
                .includes(link.protocol)) {
                continue;
            }
            link.addEventListener('click', (event) => {
                event.preventDefault();
                event.stopPropagation();
                if (!event.isTrusted || p_generation !== this.vxcore.documentGeneration) {
                    return;
                }
                if (href.startsWith('#')) {
                    let anchor = href.substring(1);
                    try { anchor = decodeURIComponent(anchor); } catch (_) {}
                    this.vxcore.scrollToAnchor(anchor);
                } else {
                    window.vxMarkdownAdapter.activateLink(p_generation, href);
                }
            }, true);
        }
        this.documentInstalled(p_node, p_generation);
    }

    documentInstalled(p_node, p_generation) {
        if (!this.isCurrentWork(p_generation)) {
            return;
        }
        this.preNodes = p_node.getElementsByTagName('pre');
        const finish = () => {
            if (!this.isCurrentWork(p_generation)) {
                return;
            }
            window.vxImageViewer.setupForAllImages(p_node);
            this.vxcore.setBasicMarkdownRendered(p_generation);
            this.finishWork(p_generation);
        };
        // For ordinary prose, let heading folding move nodes before the first layout.
        // Otherwise thousands of paragraphs are laid out twice. Diagrams, math and
        // embedded media still need a measured containing block before their workers run.
        if (!window.vxOptions.protectedView && !window.vxOptions.strictDocument &&
            !this.preNodes.length && !p_node.querySelector('eq, eqn, img, svg, video, iframe')) {
            Promise.resolve().then(finish);
        } else {
            // A hidden helper/export page cannot rely on animation frames.
            setTimeout(() => {
                if (!this.isCurrentWork(p_generation)) return;
                p_node.getBoundingClientRect();
                finish();
            }, 0);
        }
    }

    // Parse into inert template contents. Nothing from a note enters the live DOM
    // (including data images) until its element, attributes and bytes are accepted.
    renderRestricted(p_node, p_html, p_generation) {
        const doc = this.vxcore.asciiDoc;
        const template = document.createElement('template');
        template.innerHTML = p_html;
        const tags = new Set(['A', 'ABBR', 'B', 'BLOCKQUOTE', 'BR', 'CAPTION', 'CODE',
            'COL', 'COLGROUP', 'DD', 'DEL', 'DETAILS', 'DIV', 'DL', 'DT', 'EM', 'EQ',
            'EQN', 'FIGCAPTION', 'FIGURE', 'H1', 'H2', 'H3', 'H4', 'H5', 'H6', 'HR',
            'I', 'IMG', 'INPUT', 'KBD', 'LI', 'MARK', 'NAV', 'OL', 'P', 'PRE', 'S', 'SAMP',
            'SECTION', 'SMALL', 'SPAN', 'STRONG', 'SUB', 'SUMMARY', 'SUP', 'TABLE',
            'TBODY', 'TD', 'TH', 'THEAD', 'TR', 'UL']);
        const attrs = new Set(['alt', 'title', 'class', 'id', 'width', 'height',
            'colspan', 'rowspan', 'align', 'start', 'reversed', 'open', 'role',
            'aria-label', 'aria-hidden', 'data-source-line', 'data-source-line-end',
            'data-sourcepos', 'vx-data-anchor-icon']);
        if (doc) {
            tags.add('TFOOT');
            tags.add('U');
            doc.anchors = new Map();
            doc.headingNodes = new Map();
            doc.listings = new WeakSet();
            doc.imageSources = new WeakMap();
        }
        const headings = doc && new Map(doc.headings.map(h => [h.id, h]));
        const diagrams = doc && new Map(doc.diagrams.map(d => [d.line, d]));
        const origin = location.protocol + '//' + location.host;
        const pending = [];
        const blockedImage = (image) => {
            const label = document.createElement('span');
            if (doc) {
                label.className = 'image-placeholder';
                label.textContent = image.alt || '\uFFFC';
                image.replaceWith(label);
                return;
            }
            label.className = 'vx-protected-blocked';
            label.textContent = '[Image blocked — use Insert as Base64 to embed it]';
            image.replaceWith(label);
        };
        for (const node of Array.from(template.content.querySelectorAll('*'))) {
            if (node.namespaceURI !== 'http://www.w3.org/1999/xhtml' || !tags.has(node.tagName)) {
                Element.prototype.remove.call(node);
                continue;
            }
            if (!template.content.contains(node)) {
                continue;
            }
            const src = node.getAttribute('src') || '';
            const href = node.getAttribute('href') || '';
            const checkbox = node.tagName === 'INPUT' && node.getAttribute('type') === 'checkbox'
                && node.classList.contains('task-list-item-checkbox');
            const checked = checkbox && node.hasAttribute('checked');
            for (const attr of Array.from(node.attributes)) {
                if (!attrs.has(attr.name) || (!doc && attr.name === 'id' && /^vx-/i.test(attr.value))) {
                    node.removeAttribute(attr.name);
                }
            }
            if (doc) {
                this.filterDocumentNode(node, doc, headings, diagrams);
                if (node.tagName === 'INPUT') {
                    node.remove();
                    continue;
                }
                if (node.tagName === 'IMG') {
                    if (!src) {
                        blockedImage(node);
                    } else {
                        pending.push(this.requestResource(p_generation, src).then(url => {
                            if (!this.isCurrentWork(p_generation)) return;
                            if (url) {
                                if (!/^data:/i.test(src)) doc.imageSources.set(node, src);
                                node.src = url;
                            } else blockedImage(node);
                        }));
                    }
                    continue;
                }
                if (node.tagName === 'A') {
                    this.bindDocumentLink(node, href, p_generation);
                    continue;
                }
            }
            if (node.tagName === 'INPUT') {
                if (!checkbox) {
                    node.remove();
                    continue;
                }
                node.type = 'checkbox';
                node.checked = checked;
            } else if (node.tagName === 'IMG') {
                if (/^data:image\//i.test(src)) {
                    pending.push(new Promise((resolve) => {
                        window.vxMarkdownAdapter.protectedImageUrl(src, (url) => {
                            if (!this.isCurrentWork(p_generation)) {
                                resolve();
                                return;
                            }
                            if (url) {
                                node.src = url;
                            } else {
                                blockedImage(node);
                            }
                            resolve();
                        });
                    }));
                } else if (src && !/^[a-z][a-z0-9+.-]*:/i.test(src)
                           && src[0] !== '/' && !src.includes(String.fromCharCode(92))
                           && !src.includes('?') && !src.includes('#')
                           && Array.from(src).every(ch => ch.charCodeAt(0) >= 32)) {
                    const bytes = new TextEncoder().encode(src);
                    let raw = '';
                    for (const byte of bytes) raw += String.fromCharCode(byte);
                    const token = btoa(raw).split('+').join('-').split('/').join('_').replace(/=+$/, '');
                    node.src = origin + '/files/' + token;
                } else {
                    blockedImage(node);
                }
            } else if (node.tagName === 'A') {
                if (href.startsWith('#')) {
                    this.vxcore.navigationLinkDestinations.set(node, href);
                    node.href = href;
                    node.addEventListener('click', (event) => {
                        event.preventDefault();
                        event.stopPropagation();
                        if (event.isTrusted) {
                            let anchor = href.substring(1);
                            try { anchor = decodeURIComponent(anchor); } catch (_) {}
                            this.vxcore.scrollToAnchor(anchor);
                        }
                    }, true);
                } else if (/^https?:\/\//i.test(href)) {
                    this.vxcore.navigationLinkDestinations.set(node, href);
                    node.href = href;
                    node.rel = 'noreferrer noopener';
                } else if (href && !/^[a-z][a-z0-9+.-]*:/i.test(href)
                           && !/^[\\/]/.test(href) && !/[\u0000-\u001f]/.test(href)) {
                    // Retain the source spelling for notebook navigation, not a
                    // token-prefixed filesystem-looking URL. Never save it back.
                    this.vxcore.navigationLinkDestinations.set(node, href);
                    node.href = '#';
                    node.addEventListener('click', (event) => {
                        event.preventDefault();
                        event.stopPropagation();
                        if (event.isTrusted) {
                            window.vxMarkdownAdapter.activateLink(p_generation, href);
                        }
                    }, true);
                }
            }
        }
        return Promise.all(pending).then(() => {
            if (!this.isCurrentWork(p_generation)) {
                return;
            }
            if (doc) {
                document.getElementById('vx-syntax-style').textContent = doc.css;
            }
            p_node.textContent = '';
            p_node.appendChild(template.content);
            this.documentInstalled(p_node, p_generation);
        });
    }

    // Neither a note-supplied URL nor a language class grants access to native
    // services. The adapter checks the binding and independently authorizes bytes.
    requestResource(generation, source, language = '') {
        const adapter = window.vxMarkdownAdapter;
        if (!generation || generation !== this.vxcore.documentGeneration ||
            (language && !adapter.requestDocumentPlantUml)) return Promise.resolve('');
        const id = String(++this.nextResourceId);
        return new Promise(resolve => {
            this.resources.set(id, {generation, resolve});
            if (language) adapter.requestDocumentPlantUml(generation, id, language, source);
            else adapter.requestDocumentImage(generation, id, source);
        });
    }

    resourceReady(generation, id, url) {
        const request = this.resources.get(id);
        if (!request || request.generation !== generation || generation !== this.vxcore.documentGeneration) return;
        this.resources.delete(id);
        request.resolve(DocumentRenderer.passiveImage(url) ? url : '');
    }

    cancelResources() {
        for (const request of this.resources.values()) request.resolve('');
        this.resources.clear();
    }

    static passiveImage(url) {
        return /^data:image\/(?:png|jpeg|gif|webp|bmp);base64,[A-Za-z0-9+/]+=*$/.test(url);
    }

    bindDocumentLink(node, href, generation) {
        if (!href || href !== href.trim() || /[\u0000-\u001f\u007f\\]/.test(href)
            || href.startsWith('/') || (/^[a-z][a-z0-9+.-]*:/i.test(href)
                && !/^(?:https?:\/\/|mailto:)/i.test(href))) return;
        // Keep even HTTPS links inert in Chromium. The native navigation policy
        // receives the original spelling, including fragments and relative paths.
        this.vxcore.navigationLinkDestinations.set(node, href);
        node.setAttribute('href', '#');
        node.addEventListener('click', event => {
            event.preventDefault();
            event.stopPropagation();
            if (event.isTrusted && this.vxcore.documentGeneration === generation) {
                window.vxMarkdownAdapter.activateLink(generation, href);
            }
        }, true);
    }

    filterDocumentNode(node, doc, headings, diagrams) {
        const tag = node.tagName;
        const line = node.getAttribute('data-source-line');
        const end = node.getAttribute('data-source-line-end');
        const mapped = /^\d+$/.test(line) && /^\d+$/.test(end) && +line <= +end && +end <= 2147483647;
        if (!mapped) {
            node.removeAttribute('data-source-line');
            node.removeAttribute('data-source-line-end');
        }
        node.removeAttribute('data-sourcepos');
        for (const name of Array.from(node.classList)) {
            // Presentation classes cannot opt into folding, comments, tasks or other UI.
            if (/^(?:sect[0-5]|sectionbody|sectnum|title|content|paragraph|toc)$/.test(name)
                || /^(?:listing|literal|example|admonition|sidebar|open|quote|verse|image|stem|table)block$/.test(name)
                || /^(?:ulist|olist|dlist|colist|checklist|icon|note|warning|caution|tip|important)$/.test(name)
                || /^(?:attribution|conum|footnote|footnoteref|image|halign-(?:left|center|right)|valign-(?:top|middle|bottom))$/.test(name)
                || (name === 'source-line' && mapped)
                || (tag === 'PRE' && /^(?:vx-codeblock|vx-theme-[a-f0-9]+)$/.test(name))
                || (tag === 'SPAN' && /^vx-syntax-[a-f0-9]+$/.test(name))
                || (tag === 'CODE' && /^lang-[\w.+#-]+$/.test(name))
                || (tag === 'A' && name === 'vx-header-anchor')
                || ((tag === 'EQ' || tag === 'EQN') && /^(tex|asciimath)-to-render$/.test(name))) continue;
            node.classList.remove(name);
        }
        const id = node.id;
        if (id) {
            const heading = headings.get(id);
            if (heading && mapped && heading.line === +line && tag === 'H' + heading.level
                && !doc.headingNodes.has(id)) {
                doc.headingNodes.set(id, node);
            } else if (heading || doc.anchors.has(id)) {
                node.removeAttribute('id');
                return;
            }
            doc.anchors.set(id, node);
            // Avoid clobbering the shell and globals used by optional/lazy workers.
            if (/^(?:vx|body-container$|katex$|mermaid$|flowchart$|Raphael$|WaveDrom$|Mark$|Viz$|htmlToImage$)/i.test(id)) {
                node.id = 'vx-adoc-' + id;
            }
        }
        if (mapped && tag === 'CODE' && node.parentElement?.tagName === 'PRE') {
            const listing = diagrams.get(+line);
            if (listing && !node.childElementCount && node.textContent === listing.body
                && node.classList.contains('lang-' + listing.language)) {
                // Workers that choose an engine from classList must see only the matched one.
                node.className = 'source-line lang-' + listing.language;
                doc.listings.add(node);
                diagrams.delete(+line);
                // Graph workers replace the pre/code pair. Keep the inclusive range on
                // the native listing container so navigation still works after rendering.
                const wrapper = node.closest('.listingblock');
                if (wrapper) {
                    wrapper.classList.add('source-line');
                    wrapper.dataset.sourceLine = line;
                    wrapper.dataset.sourceLineEnd = end;
                }
            }
        }
    }

    // Hold the actual DOM target for this document; a reflow must not retarget an action.
    resolveReaderContext(x, y, selection) {
        const doc = this.vxcore.asciiDoc;
        const root = this.vxcore.contentContainer;
        if (!doc || !root || this.vxcore.numOfOngoingWorkers || this.vxcore.roundOutcome) return null;
        doc.context = null;
        const id = ++this.nextContextId;
        if (selection) {
            const selected = window.getSelection();
            if (!selected || selected.isCollapsed || selected.rangeCount !== 1) return null;
            const range = selected.getRangeAt(0);
            if (!root.contains(range.commonAncestorContainer)) return null;
            const copy = new CrossCopy(this.vxcore);
            doc.context = {id, range: range.cloneRange(), copy};
            return {id, targets: Object.keys(copy.targets)};
        }
        const hit = document.elementFromPoint(x, y);
        if (!hit || !root.contains(hit)) return null;
        if (hit.tagName === 'IMG' && hit.naturalWidth && DocumentRenderer.passiveImage(hit.src)) {
            doc.context = {id, image: hit};
            return {id, image: true, address: doc.imageSources.get(hit) || ''};
        }
        const pre = hit.closest('.listingblock pre');
        const code = pre?.querySelector(':scope > code.source-line');
        if (!code || doc.listings.has(code) || !/^(?:[^\n]*\n){3}[\s\S]+/.test(code.textContent)) return null;
        const collapsed = pre.hasAttribute('data-vx-collapsed');
        doc.context = {id, pre, collapsed};
        return {id, collapsed};
    }

    activateReaderContext(id) {
        const doc = this.vxcore.asciiDoc;
        const action = doc?.context;
        if (!action || action.id !== id) return;
        doc.context = null;
        const root = this.vxcore.contentContainer;
        if (action.image && root.contains(action.image) && DocumentRenderer.passiveImage(action.image.src)) {
            window.vxImageViewer.viewIMG(action.image);
        } else if (action.pre && root.contains(action.pre)
                   && action.pre.hasAttribute('data-vx-collapsed') === action.collapsed) {
            action.pre.toggleAttribute('data-vx-collapsed', !action.collapsed);
        }
    }

    async crossCopySelection({generation, id, target}) {
        const doc = this.vxcore.asciiDoc;
        const action = doc?.context;
        if (!action || action.id !== id || generation !== this.vxcore.documentGeneration
            || !action.range || !Object.hasOwn(action.copy.targets, target)) return null;
        doc.context = null;
        const {range, copy} = action;
        const ancestor = range.commonAncestorContainer;
        if (range.collapsed || !this.vxcore.contentContainer.contains(ancestor)) return null;
        const clone = document.createElement('div');
        // cloneContents omits the common ancestor. Keep a selection inside one link
        // linked, without copying any unselected text or the shell's inert href.
        const element = ancestor.nodeType === Node.ELEMENT_NODE ? ancestor : ancestor.parentElement;
        const enclosingLink = element.closest('a');
        const links = enclosingLink ? [enclosingLink] : [...element.querySelectorAll('a')]
            .filter(link => range.intersectsNode(link));
        const container = enclosingLink ? clone.appendChild(document.createElement('a')) : clone;
        container.appendChild(range.cloneContents());
        // Never pair a boundary fragment with another link's destination.
        if (clone.querySelectorAll('a').length !== links.length) return null;
        this.sanitizeClone(clone, links, true);
        const html = await copy.executeRules(copy.targets[target].rules,
            {inst: copy, baseUrl: 'about:blank'}, clone.innerHTML);
        return doc === this.vxcore.asciiDoc && !html.includes(location.host) ? html : null;
    }

    sanitizeClone(clone, links, forCopy = false) {
        clone.querySelectorAll('a').forEach((node, i) => {
            const href = this.vxcore.navigationLinkDestinations.get(links[i]);
            if (href && href.startsWith('#')) {
                let id = href.slice(1);
                try { id = decodeURIComponent(id); } catch (_) {}
                const target = this.vxcore.asciiDoc.anchors.get(id);
                node.setAttribute('href', target ? '#' + encodeURIComponent(target.id) : href);
            } else if (href) node.setAttribute('href', href);
            else node.removeAttribute('href');
        });
        for (const node of clone.querySelectorAll('script,style,button,input,iframe,object,embed,link,base')) node.remove();
        for (const svg of clone.querySelectorAll('svg')) DocumentRenderer.sanitizeProtectedSvg(svg, false);
        for (const node of clone.querySelectorAll('*')) {
            for (const attr of Array.from(node.attributes)) {
                // Needed for matching the live formula during rasterization, then removed.
                if (forCopy && attr.name === 'data-vx-katex-id') continue;
                if (/^(?:on|data-|srcset$|ping$)/i.test(attr.name)
                    || (attr.name === 'src' && (node.tagName !== 'IMG' || !DocumentRenderer.passiveImage(attr.value)))
                    || (attr.name === 'style' && /url\s*\(|@import|\\/i.test(attr.value))) {
                    node.removeAttribute(attr.name);
                }
            }
        }
    }

    snapshot() {
        // Clone only filtered content, never the private shell or its helper surfaces.
        const root = this.vxcore.contentContainer;
        const clone = root.cloneNode(true);
        this.sanitizeClone(clone, root.querySelectorAll('a'));
        const css = [];
        for (const sheet of document.styleSheets) {
            if (!sheet.ownerNode || (sheet.ownerNode.id !== 'vx-syntax-style' && !(sheet.href
                && sheet.ownerNode.parentNode === document.head && new URL(sheet.href).pathname.startsWith('/app/')))) continue;
            if (sheet.href?.endsWith('/katex.min.css') && !root.querySelector('.katex')) continue;
            for (const rule of sheet.cssRules) {
                const text = rule.cssText;
                if (!/<\/style|@import|vxnote:|url\((?!["']?data:font\/woff2;base64,)/i.test(text)) css.push(text);
            }
        }
        return {html: clone.outerHTML, css: css.join('\n')};
    }

    static sanitizeProtectedSvg(p_root, p_preserveComputedStyle = true) {
        DocumentRenderer._sanitizeSvg(p_root, p_preserveComputedStyle, false);
    }

    static sanitizeDiagramSvg(p_root, p_preserveComputedStyle = true) {
        DocumentRenderer._sanitizeSvg(p_root, p_preserveComputedStyle, true);
    }

    static _isSafeDiagramHref(p_value) {
        if (typeof p_value !== 'string') {
            return false;
        }
        const trimmed = p_value.trim();
        if (!trimmed || /[\u0000-\u001f\u007f\\<>]/.test(trimmed)) {
            return false;
        }
        if (/^#[\w:.-]+$/.test(trimmed)) {
            return true;
        }
        try {
            const parsed = new URL(trimmed);
            return parsed.protocol === 'http:'
                || parsed.protocol === 'https:'
                || parsed.protocol === 'mailto:';
        } catch (_) {
            return false;
        }
    }

    static _normalizeSafeSvgPropValue(p_value, p_allowSameDocUrl = false) {
        if (typeof p_value !== 'string') {
            return null;
        }
        const trimmed = p_value.trim();
        if (!trimmed || /[\\<>]/.test(trimmed)) {
            return null;
        }
        if (!/url\s*\(/i.test(trimmed)) {
            return trimmed;
        }
        const fragMatch = /^url\(\s*['"]?(#[\w:.-]+)['"]?\s*\)$/i.exec(trimmed);
        if (fragMatch) {
            return 'url(' + fragMatch[1] + ')';
        }
        if (p_allowSameDocUrl && typeof window !== 'undefined' && window.location) {
            const urlMatch = /^url\(\s*['"]?([^'")]+)['"]?\s*\)$/i.exec(trimmed);
            if (urlMatch) {
                try {
                    const resolved = new URL(urlMatch[1], window.location.href);
                    if (resolved.hash && /^#[\w:.-]+$/.test(resolved.hash)
                        && resolved.origin === window.location.origin
                        && resolved.pathname === window.location.pathname) {
                        return 'url(' + resolved.hash + ')';
                    }
                } catch (_) {
                    return null;
                }
            }
        }
        return null;
    }

    static _copySafeInlineStyle(p_node, p_props) {
        const styleAttr = p_node.getAttribute('style');
        if (!styleAttr) {
            return;
        }
        for (const decl of styleAttr.split(';')) {
            const colon = decl.indexOf(':');
            if (colon <= 0) {
                continue;
            }
            const prop = decl.slice(0, colon).trim().toLowerCase();
            if (!p_props.has(prop) || p_node.hasAttribute(prop)) {
                continue;
            }
            const rawVal = decl.slice(colon + 1).replace(/!important\s*$/i, '').trim();
            const safeVal = DocumentRenderer._normalizeSafeSvgPropValue(rawVal, false);
            if (safeVal !== null) {
                p_node.setAttribute(prop, safeVal);
            }
        }
    }

    static _sanitizeSvg(p_root, p_preserveComputedStyle = true, p_ordinaryMode = false) {
        if (!p_root) {
            return;
        }
        const tags = new Set(['svg', 'g', 'defs', 'path', 'rect', 'circle', 'ellipse',
            'line', 'polyline', 'polygon', 'text', 'tspan', 'textPath', 'title', 'desc',
            'marker', 'pattern', 'clipPath', 'mask', 'linearGradient', 'radialGradient',
            'stop', 'symbol', 'use']);
        const attrs = new Set(['id', 'class', 'viewBox', 'width', 'height', 'x', 'y',
            'x1', 'y1', 'x2', 'y2', 'cx', 'cy', 'r', 'rx', 'ry', 'dx', 'dy', 'd',
            'points', 'transform', 'preserveAspectRatio', 'fill', 'fill-opacity',
            'fill-rule', 'stroke', 'stroke-width', 'stroke-opacity', 'stroke-linecap',
            'stroke-linejoin', 'stroke-dasharray', 'stroke-dashoffset', 'opacity',
            'font-size', 'font-family', 'font-weight', 'font-style', 'text-anchor',
            'dominant-baseline', 'clip-path', 'clip-rule', 'mask', 'marker-start',
            'marker-mid', 'marker-end', 'markerWidth', 'markerHeight', 'markerUnits',
            'orient', 'refX', 'refY', 'gradientUnits', 'gradientTransform', 'offset',
            'stop-color', 'stop-opacity', 'patternUnits', 'patternContentUnits',
            'patternTransform', 'textLength', 'lengthAdjust', 'href', 'xlink:href',
            'xmlns', 'xmlns:xlink']);
        if (p_ordinaryMode) {
            attrs.add('text-decoration');
            attrs.add('baseline-shift');
            attrs.add('xml:space');
        }
        const preservedProps = ['fill', 'fill-opacity', 'stroke', 'stroke-width', 'stroke-opacity',
            'stroke-dasharray', 'stroke-linecap', 'stroke-linejoin', 'opacity', 'marker-start',
            'marker-mid', 'marker-end', 'font-size', 'font-family', 'font-weight', 'font-style',
            'text-anchor', 'dominant-baseline'];
        const preservedPropSet = new Set(preservedProps);
        if (p_ordinaryMode) {
            preservedPropSet.add('text-decoration');
            preservedPropSet.add('baseline-shift');
        }

        const nodes = [p_root, ...Array.from(p_root.querySelectorAll('*'))];

        // Pass 1: preserve presentation attributes BEFORE removing <style> or inline style.
        // Computed style is live. Interleaving reads with writes invalidates the whole
        // SVG reference tree for every property of every WaveDrom skin definition.
        const presentation = [];
        for (const node of nodes) {
            if (node.namespaceURI !== 'http://www.w3.org/2000/svg') {
                continue;
            }
            const isOrdinaryAnchor = p_ordinaryMode && node.localName === 'a';
            if (!tags.has(node.localName) && !isOrdinaryAnchor) {
                continue;
            }
            if (p_preserveComputedStyle) {
                const style = window.getComputedStyle(node);
                for (const property of preservedProps) {
                    const value = style.getPropertyValue(property);
                    const safeVal = DocumentRenderer._normalizeSafeSvgPropValue(value, true);
                    if (safeVal !== null) {
                        presentation.push(node, property, safeVal);
                    }
                }
            } else if (p_ordinaryMode) {
                DocumentRenderer._copySafeInlineStyle(node, preservedPropSet);
            }
        }
        for (let i = 0; i < presentation.length; i += 3) {
            presentation[i].setAttribute(presentation[i + 1], presentation[i + 2]);
        }

        // Pass 2: remove disallowed elements, unwrap unsafe anchors, and strip disallowed attrs.
        for (const node of nodes) {
            if (node !== p_root && !p_root.contains(node)) {
                continue;
            }
            if (node.namespaceURI !== 'http://www.w3.org/2000/svg') {
                node.remove();
                continue;
            }
            const isOrdinaryAnchor = p_ordinaryMode && node.localName === 'a';
            if (!tags.has(node.localName) && !isOrdinaryAnchor) {
                node.remove();
                continue;
            }
            if (isOrdinaryAnchor) {
                const hrefAttr = node.getAttribute('href');
                const xlinkHrefAttr = node.getAttribute('xlink:href');
                const hasHref = hrefAttr !== null || xlinkHrefAttr !== null;
                const hrefSafe = (hrefAttr === null || DocumentRenderer._isSafeDiagramHref(hrefAttr))
                    && (xlinkHrefAttr === null || DocumentRenderer._isSafeDiagramHref(xlinkHrefAttr));
                if (!hasHref || !hrefSafe) {
                    if (node.parentNode) {
                        while (node.firstChild) {
                            node.parentNode.insertBefore(node.firstChild, node);
                        }
                    }
                    node.remove();
                    continue;
                }
            }
            for (const attr of Array.from(node.attributes)) {
                const value = attr.value;
                if (isOrdinaryAnchor && attr.name === 'target') {
                    if (value !== '_blank' && value !== '_self') {
                        node.removeAttribute(attr.name);
                    }
                    continue;
                }
                const isHref = attr.name === 'href' || attr.name === 'xlink:href';
                const invalidHref = isHref && (isOrdinaryAnchor
                    ? !DocumentRenderer._isSafeDiagramHref(value)
                    : !/^#[\w:.-]+$/.test(value));
                if (!attrs.has(attr.name) || /[\\<>]/.test(value) || invalidHref
                    || (/url\s*\(/i.test(value) && !/^url\(#[\w:.-]+\)$/.test(value))) {
                    node.removeAttribute(attr.name);
                }
            }
        }
    }

    addLangsToSkipHighlight(p_langs) {
        p_langs.forEach((p_lang) => {
            this.langsToSkipHighlight.add(p_lang);
        });

        this.codeNodesStore.registerLangs(p_langs);
    }

    getCodeNodes(p_langs) {
        if (!this.preNodes) {
            return [];
        }

        if (!this.codeNodesCollected) {
            // Collect code nodes.
            this.codeNodesCollected = true;
            for (let i = 0; i < this.preNodes.length; ++i) {
                const code = this.preNodes[i].firstElementChild;
                if (!this.vxcore.asciiDoc || this.vxcore.asciiDoc.listings.has(code)) {
                    this.codeNodesStore.addNode(code);
                }
            }
        }

        return this.codeNodesStore.getNodes(p_langs);
    }

}

window.vxcore.registerWorker(new DocumentRenderer());
if (window.vxOptions?.strictDocument && window.vxWebJobs) {
    window.vxWebJobs.registerHandler('asciidoc.crossCopy', args =>
        window.vxcore.getWorker('document').crossCopySelection(args));
}
