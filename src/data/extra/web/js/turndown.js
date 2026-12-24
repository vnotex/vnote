// Convert HTML to Markdown.
class TurndownConverter {
    constructor(p_adapter) {
        this.adapter = p_adapter;

        turndownPluginGfm.options.autoHead = true;

        this.ts = new TurndownService({headingStyle: 'atx',
                                       bulletListMarker: '*',
                                       emDelimiter: '*',
                                       hr: '***',
                                       codeBlockStyle: 'fenced',
                                       blankReplacement: (content, node) => {
                                           if (node.nodeName === 'PRE') {
                                               return this.codeBlockMarkdown(node);
                                           }

                                           if (node.nodeName == 'SPAN') {
                                               return content;
                                           }

                                           return node.isBlock ? '\n\n' : ''
                                       }});
        // Code blocks use the shared classifier below, not GFM's narrower DIV rule.
        this.ts.use([turndownPluginGfm.strikethrough,
                     turndownPluginGfm.tables,
                     turndownPluginGfm.taskListItems]);
        this.fixCodeBlock();
        this.fixMath();

        // TODO: verify and copy several rules from VNote 2.0.
        // No <head> and <style> parse.
        this.ts.remove(['head', 'style']);

        this.fixMark();

        this.fixHeading();

        this.fixParagraph();

        this.fixTable();

        // MUST be called: without it the bundled default image rule wins and
        // every declared size is dropped.
        this.fixImage();
    }

    turndown(p_html) {
        // Normalize before Turndown collapses whitespace in non-PRE elements.
        // This detached document never installs clipboard markup in the live page.
        const root = document.implementation.createHTMLDocument('').body;
        root.innerHTML = p_html;
        this.normalizeCodeBlocks(root);
        this.normalizeWordMath(root);
        this.normalizeMath(root);
        this.normalizeInlineFormatting(root);
        return this.ts.turndown(root);
    }

    normalizeInlineFormatting(p_root) {
        // Word splits a single bold/italic run into directly adjacent <b>/<i>
        // elements whenever font or script changes (e.g. Latin vs CJK), which
        // would otherwise emit broken `****` boundaries in Markdown.
        const groupOf = node => {
            if (!node || node.nodeType !== 1 || node.hasAttribute('data-vnote-math')) {
                return null;
            }
            switch (node.nodeName) {
            case 'B':
            case 'STRONG':
                return 'strong';
            case 'I':
            case 'EM':
                return 'em';
            case 'DEL':
            case 'S':
            case 'STRIKE':
                return 'del';
            default:
                return null;
            }
        };
        const nextMeaningfulSibling = node => {
            let cursor = node.nextSibling;
            while (cursor) {
                if (cursor.nodeType === 8 || (cursor.nodeType === 3 && cursor.data === '')) {
                    cursor = cursor.nextSibling;
                    continue;
                }
                return cursor;
            }
            return null;
        };
        const walk = container => {
            let child = container.firstChild;
            while (child) {
                if (child.nodeType !== 1 || child.nodeName === 'PRE' ||
                    child.nodeName === 'CODE' || child.hasAttribute('data-vnote-math')) {
                    child = child.nextSibling;
                    continue;
                }
                const group = groupOf(child);
                if (group) {
                    let next = nextMeaningfulSibling(child);
                    while (next && groupOf(next) === group) {
                        while (next.firstChild) {
                            child.appendChild(next.firstChild);
                        }
                        const toRemove = next;
                        next = nextMeaningfulSibling(toRemove);
                        toRemove.remove();
                    }
                }
                walk(child);
                child = child.nextSibling;
            }
        };
        walk(p_root);
    }

    normalizeWordMath(p_root) {
        // Word clipboard HTML wraps OMML in <!--[if gte msEquation 12]>...<![endif]-->
        // followed by a downlevel fallback <![if !msEquation]><span><img ...></span><![endif]>.
        // Expand self-closing m:/w: XML tags before HTML5 parsing so empty elements
        // like <m:deg/> or <m:scr m:val="roman"/> do not swallow following siblings.
        const expandOmmlSelfClosing = markup => markup.replace(
            /<((?:m|w):[A-Za-z][A-Za-z0-9_-]*)(\s(?:[^>"']|"[^"]*"|'[^']*')*)?\s*\/>/gi,
            '<$1$2></$1>');
        const isWhitespaceText = node => node.nodeType === 3 && !node.data.trim();
        // Only standalone downlevel-revealed opening markers (`<![if ...]>`) increase
        // nesting depth; self-contained hidden comments (`<!--[if ...]>...<![endif]-->`)
        // are already balanced and must not increment depth.
        const isOpenIfComment = node => node.nodeType === 8 &&
            /^\s*\[if\b/i.test(node.data) && !/<!\[endif\]\s*$/i.test(node.data);
        const isEndifComment = node => node.nodeType === 8 &&
            /^\s*\[endif\]\s*$/i.test(node.data);
        const isNotMsEquationComment = node => node.nodeType === 8 &&
            /^\s*\[if\s+!msEquation\s*\]\s*$/i.test(node.data);
        const findFallbackRange = comment => {
            let cursor = comment.nextSibling;
            const skipped = [];
            while (cursor && isWhitespaceText(cursor)) {
                skipped.push(cursor);
                cursor = cursor.nextSibling;
            }
            if (!cursor || !isNotMsEquationComment(cursor)) {
                return { valid: true, nodes: [] };
            }
            const nodes = skipped.concat(cursor);
            let depth = 1;
            cursor = cursor.nextSibling;
            while (cursor) {
                nodes.push(cursor);
                if (isOpenIfComment(cursor)) {
                    depth++;
                } else if (isEndifComment(cursor)) {
                    depth--;
                    if (depth === 0) {
                        return { valid: true, nodes };
                    }
                }
                cursor = cursor.nextSibling;
            }
            return { valid: false, nodes: [] };
        };
        const convertPayload = payload => {
            const holder = p_root.ownerDocument.implementation.createHTMLDocument('').body;
            holder.innerHTML = expandOmmlSelfClosing(payload);
            const roots = [];
            const collectRoots = parent => {
                for (const child of parent.childNodes) {
                    if (child.nodeType === 3) {
                        if (child.data.trim()) {
                            return false;
                        }
                        continue;
                    }
                    if (child.nodeType !== 1) {
                        continue;
                    }
                    const tag = child.tagName.toLowerCase();
                    if (tag === 'm:omathpara' || tag === 'm:omath') {
                        roots.push(child);
                        continue;
                    }
                    if (tag.startsWith('m:') || tag.startsWith('w:')) {
                        return false;
                    }
                    if (!collectRoots(child)) {
                        return false;
                    }
                }
                return true;
            };
            if (!collectRoots(holder) || roots.length !== 1) {
                return null;
            }
            const omml = roots[0];
            const tex = this.ommlToTex(omml);
            if (!tex) {
                return null;
            }
            const display = omml.tagName.toLowerCase() === 'm:omathpara' || /[\r\n]/.test(tex);
            return { tex, display };
        };
        const comments = [];
        const walker = p_root.ownerDocument.createTreeWalker(p_root, NodeFilter.SHOW_COMMENT);
        let node;
        while ((node = walker.nextNode())) {
            comments.push(node);
        }
        const equationRe = /^\s*\[if\s+gte\s+msEquation\s+\d+\]>([\s\S]*?)<!\[endif\]\s*$/i;
        for (const comment of comments) {
            if (!p_root.contains(comment)) {
                continue;
            }
            if (comment.parentElement && comment.parentElement.closest('pre, code')) {
                continue;
            }
            const match = equationRe.exec(comment.data);
            if (!match) {
                continue;
            }
            const fallback = findFallbackRange(comment);
            if (!fallback.valid) {
                continue;
            }
            const parsed = convertPayload(match[1]);
            if (!parsed) {
                continue;
            }
            const replacement = p_root.ownerDocument.createElement(parsed.display ? 'div' : 'span');
            replacement.setAttribute('data-vnote-math', parsed.tex);
            replacement.textContent = 'math';
            for (const fbNode of fallback.nodes) {
                fbNode.remove();
            }
            comment.replaceWith(replacement);
        }
    }

    ommlToTex(p_omml) {
        // Conservative OMML -> TeX converter. Any unsupported element, malformed
        // structure, or raw TeX syntax character returns null so Word's fallback
        // image remains intact rather than producing a broken formula.
        const operators = new Map([
            ['−', '-'], ['⋅', '\\cdot '], ['·', '\\cdot '], ['×', '\\times '],
            ['÷', '\\div '], ['⋯', '\\cdots '], ['…', '\\ldots '], ['±', '\\pm '],
            ['∓', '\\mp '], ['≤', '\\le '], ['≥', '\\ge '], ['≠', '\\ne '],
            ['≈', '\\approx '], ['≡', '\\equiv '], ['∞', '\\infty '],
            ['→', '\\to '], ['←', '\\leftarrow '], ['↔', '\\leftrightarrow '],
            ['⇒', '\\Rightarrow '], ['⇐', '\\Leftarrow '], ['⇔', '\\Leftrightarrow '],
            ['∈', '\\in '], ['∉', '\\notin '], ['⊂', '\\subset '], ['⊆', '\\subseteq '],
            ['∪', '\\cup '], ['∩', '\\cap '], ['∀', '\\forall '], ['∃', '\\exists '],
            ['∂', '\\partial '], ['∇', '\\nabla '], ['∠', '\\angle '],
            ['⊥', '\\perp '], ['∥', '\\parallel '], ['°', '{}^{\\circ}'],
            ['{', '\\{'], ['}', '\\}']
        ]);
        const naryOps = new Map([
            ['∫', '\\int'], ['∬', '\\iint'], ['∭', '\\iiint'], ['∮', '\\oint'],
            ['∑', '\\sum'], ['∏', '\\prod'], ['∐', '\\coprod'],
            ['⋃', '\\bigcup'], ['⋂', '\\bigcap'], ['⋁', '\\bigvee'], ['⋀', '\\bigwedge'],
            ['⨁', '\\bigoplus'], ['⨂', '\\bigotimes']
        ]);
        const accents = new Map([
            ['\u0302', '\\hat'], ['^', '\\hat'], ['ˆ', '\\hat'],
            ['\u0303', '\\tilde'], ['~', '\\tilde'], ['˜', '\\tilde'],
            ['\u0304', '\\bar'], ['¯', '\\bar'],
            ['\u0305', '\\overline'],
            ['\u0307', '\\dot'], ['˙', '\\dot'],
            ['\u0308', '\\ddot'], ['¨', '\\ddot'],
            ['\u0306', '\\breve'], ['˘', '\\breve'],
            ['\u030C', '\\check'], ['ˇ', '\\check'],
            ['\u0301', '\\acute'], ['\u0300', '\\grave'],
            ['\u20D7', '\\vec'], ['→', '\\vec'], ['\u20D6', '\\overleftarrow'],
            ['\u20E1', '\\overleftrightarrow']
        ]);
        const functions = new Set([
            'arcsin', 'arccos', 'arctan', 'arctg', 'arcctg', 'arg', 'ch', 'cos', 'cosec',
            'cosh', 'cot', 'cotg', 'coth', 'csc', 'ctg', 'cth', 'deg', 'dim', 'exp', 'hom',
            'ker', 'lg', 'ln', 'log', 'sec', 'sin', 'sinh', 'sh', 'tan', 'tanh', 'tg', 'th',
            'det', 'gcd', 'inf', 'lim', 'max', 'min', 'Pr', 'sup'
        ]);
        const tagOf = node => node.tagName.toLowerCase();
        const escapeText = value => value.replace(/\r\n|[\r\n\t\u00a0]/g, ' ')
            .replace(/[\\{}$%&#_^~]/g, ch => {
                if (ch === '\\') return '\\textbackslash{}';
                if (ch === '^') return '\\textasciicircum{}';
                if (ch === '~') return '\\textasciitilde{}';
                return '\\' + ch;
            });
        const ommlVal = node => {
            if (!node) {
                return null;
            }
            return node.getAttribute('m:val') ?? node.getAttribute('val');
        };
        const ommlBool = (node, defaultVal = false) => {
            if (!node) {
                return defaultVal;
            }
            const v = ommlVal(node);
            if (v === null) {
                return true;
            }
            const lower = v.trim().toLowerCase();
            return lower === '1' || lower === 'true' || lower === 'on';
        };
        // Non-semantic WordprocessingML property/marker elements that may appear inside OMML.
        const isIgnorableWordTag = tag => tag === 'w:rpr' || tag === 'w:ppr' ||
            tag === 'w:prooferr' || tag === 'w:bookmarkstart' || tag === 'w:bookmarkend';
        // Find direct OMML child elements, transparently unwrapping Word HTML wrappers
        // (<span>, <b>, <i>, etc.) without descending into nested OMML elements.
        const ommlChildren = parent => {
            const result = [];
            const walk = container => {
                for (const child of container.children) {
                    const tag = tagOf(child);
                    if (tag.startsWith('m:')) {
                        result.push(child);
                    } else if (!tag.startsWith('w:')) {
                        walk(child);
                    }
                }
            };
            walk(parent);
            return result;
        };
        // Reject any unsupported WordprocessingML element anywhere in the OMML subtree
        // (except inside known non-semantic property/marker elements) so tracked changes
        // or other w:* wrappers can never be silently skipped on any conversion path.
        const hasUnsupportedWordElement = root => {
            const walk = container => {
                for (const child of container.children) {
                    const tag = tagOf(child);
                    if (tag.startsWith('w:') && !isIgnorableWordTag(tag)) {
                        return true;
                    }
                    if (walk(child)) {
                        return true;
                    }
                }
                return false;
            };
            return walk(root);
        };
        if (hasUnsupportedWordElement(p_omml)) {
            return null;
        }
        const findProp = (parent, name) => ommlChildren(parent).find(c => tagOf(c) === name) || null;
        // Validate direct OMML children: reject unexpected semantic elements, unknown w:*
        // wrappers, duplicate single-cardinality elements, or stray non-whitespace text.
        const validateChildren = (parent, allowedOnce, allowedMany = []) => {
            const onceSet = new Set(allowedOnce);
            const manySet = new Set(allowedMany);
            const seenOnce = new Set();
            const walk = container => {
                for (const child of container.childNodes) {
                    if (child.nodeType === 3) {
                        if (child.data.trim()) {
                            return false;
                        }
                        continue;
                    }
                    if (child.nodeType !== 1) {
                        continue;
                    }
                    const tag = tagOf(child);
                    if (tag.startsWith('m:')) {
                        if (onceSet.has(tag)) {
                            if (seenOnce.has(tag)) {
                                return false;
                            }
                            seenOnce.add(tag);
                        } else if (!manySet.has(tag)) {
                            return false;
                        }
                    } else if (tag.startsWith('w:')) {
                        if (!isIgnorableWordTag(tag)) {
                            return false;
                        }
                    } else if (!walk(child)) {
                        return false;
                    }
                }
                return true;
            };
            return walk(parent);
        };
        const convertMathChar = ch => {
            if (operators.has(ch)) {
                return operators.get(ch);
            }
            if (ch === '\u2061' || ch === '\u2062' || ch === '\u200b' || ch === '\ufeff') {
                return '';
            }
            if (/^[A-Za-z0-9]$/.test(ch)) {
                return ch;
            }
            if (/^\s$/.test(ch)) {
                return ' ';
            }
            if (ch === '\\' || ch === '$' || ch === '%' || ch === '#' || ch === '&' ||
                ch === '_' || ch === '^' || ch === '~') {
                return null;
            }
            if (/^(?:[+\-=<>(),.;:!/\[\]|'"?]|\p{L}|\p{Sm})$/u.test(ch)) {
                return ch;
            }
            return null;
        };
        const convertMathString = str => {
            let out = '';
            for (const ch of str) {
                const piece = convertMathChar(ch);
                if (piece === null) {
                    return null;
                }
                out += piece;
            }
            return out;
        };
        const mapDelim = ch => {
            if (ch === '') {
                return '.';
            }
            const map = {
                '(': '(', ')': ')', '[': '[', ']': ']',
                '{': '\\{', '}': '\\}', '|': '|', '‖': '\\|',
                '⟨': '\\langle ', '⟩': '\\rangle ', '⌊': '\\lfloor ', '⌋': '\\rfloor ',
                '⌈': '\\lceil ', '⌉': '\\rceil ', '/': '/', '\\': '\\backslash '
            };
            if (Object.prototype.hasOwnProperty.call(map, ch)) {
                return map[ch];
            }
            return null;
        };
        const extractRunText = run => {
            // Collect text from <m:t> descendants if present; otherwise direct text
            // outside <m:rPr> / <w:rPr> (Word HTML clipboard omits <m:t>).
            const collectText = el => {
                let text = '';
                for (const child of el.childNodes) {
                    if (child.nodeType === 3) {
                        text += child.data;
                    } else if (child.nodeType === 1) {
                        const tag = tagOf(child);
                        if (tag === 'm:rpr' || tag === 'm:ctrlpr' || isIgnorableWordTag(tag)) {
                            continue;
                        }
                        if (tag === 'm:t') {
                            const sub = collectText(child);
                            if (sub === null) {
                                return null;
                            }
                            text += sub;
                        } else if (tag.startsWith('m:') || tag.startsWith('w:')) {
                            return null;
                        } else {
                            const sub = collectText(child);
                            if (sub === null) {
                                return null;
                            }
                            text += sub;
                        }
                    }
                }
                return text;
            };
            return collectText(run);
        };
        const convertRun = run => {
            const raw = extractRunText(run);
            if (raw === null) {
                return null;
            }
            if (!raw) {
                return '';
            }
            const rPr = findProp(run, 'm:rpr');
            const nor = rPr ? ommlBool(findProp(rPr, 'm:nor'), false) : false;
            if (nor) {
                return '\\text{' + escapeText(raw) + '}';
            }
            const scr = rPr ? (ommlVal(findProp(rPr, 'm:scr')) || '').trim().toLowerCase() : '';
            const sty = rPr ? (ommlVal(findProp(rPr, 'm:sty')) || '').trim().toLowerCase() : '';
            const converted = convertMathString(raw);
            if (converted === null) {
                return null;
            }
            const trimmed = raw.trim();
            if (!trimmed) {
                return converted;
            }
            if (scr && scr !== 'roman') {
                const scrMap = new Map([
                    ['script', 'mathcal'], ['fraktur', 'mathfrak'],
                    ['double-struck', 'mathbb'], ['sans-serif', 'mathsf'],
                    ['monospace', 'mathtt']
                ]);
                const cmd = scrMap.get(scr);
                if (!cmd || !/^[A-Za-z]+$/.test(trimmed) ||
                    (['mathcal', 'mathbb'].includes(cmd) && !/^[A-Z]+$/.test(trimmed))) {
                    return null;
                }
                return '\\' + cmd + '{' + trimmed + '}';
            }
            if (sty === 'p') {
                return /^[A-Za-z]+$/.test(trimmed) ? '\\mathrm{' + trimmed + '}' : converted;
            }
            if (sty === 'b') {
                return /^[A-Za-z0-9]+$/.test(trimmed) ? '\\mathbf{' + trimmed + '}' : converted;
            }
            if (sty === 'bi') {
                // Word clipboard frequently stamps sty="bi" on numeric runs inside
                // bold/italic paragraphs (e.g. bold prose around a fraction). Apply
                // \boldsymbol to letters; keep plain digits clean or bold.
                if (/^[A-Za-z]+$/.test(trimmed)) {
                    return '\\boldsymbol{' + trimmed + '}';
                }
                return converted;
            }
            return converted;
        };
        let convert;
        const convertSequence = container => {
            const parts = [];
            const walk = el => {
                for (const child of el.childNodes) {
                    if (child.nodeType === 3) {
                        if (child.data.trim()) {
                            return false;
                        }
                        continue;
                    }
                    if (child.nodeType !== 1) {
                        continue;
                    }
                    const tag = tagOf(child);
                    if ((tag.startsWith('m:') && tag.endsWith('pr')) || isIgnorableWordTag(tag)) {
                        continue;
                    }
                    if (tag.startsWith('m:')) {
                        const piece = convert(child);
                        if (piece === null) {
                            return false;
                        }
                        parts.push(piece);
                    } else if (tag.startsWith('w:')) {
                        return false;
                    } else if (!walk(child)) {
                        return false;
                    }
                }
                return true;
            };
            return walk(container) ? parts.join('') : null;
        };
        const wrapScriptBase = (baseEl, baseTex) => {
            const kids = ommlChildren(baseEl).filter(c => !tagOf(c).endsWith('pr'));
            if (kids.length === 1 && tagOf(kids[0]) === 'm:r' && /^[A-Za-z0-9]$/.test(baseTex)) {
                return baseTex;
            }
            return '{' + baseTex + '}';
        };
        convert = node => {
            const tag = tagOf(node);
            switch (tag) {
            case 'm:omathpara': {
                if (!validateChildren(node, ['m:omathparapr'], ['m:omath'])) {
                    return null;
                }
                const maths = ommlChildren(node).filter(c => tagOf(c) === 'm:omath');
                if (!maths.length) {
                    return null;
                }
                const lines = maths.map(convert);
                if (lines.some(l => l === null || !l.trim())) {
                    return null;
                }
                return lines.length === 1 ? lines[0] : lines.join(' \\\\\n');
            }
            case 'm:omath':
            case 'm:e':
            case 'm:num':
            case 'm:den':
            case 'm:sub':
            case 'm:sup':
            case 'm:deg':
            case 'm:lim':
            case 'm:fname':
                return convertSequence(node);
            case 'm:r':
                return convertRun(node);
            case 'm:f': {
                if (!validateChildren(node, ['m:fpr', 'm:num', 'm:den'])) {
                    return null;
                }
                const numEl = findProp(node, 'm:num');
                const denEl = findProp(node, 'm:den');
                if (!numEl || !denEl) {
                    return null;
                }
                const num = convert(numEl);
                const den = convert(denEl);
                if (num === null || den === null || !num.trim() || !den.trim()) {
                    return null;
                }
                const fPr = findProp(node, 'm:fpr');
                const type = fPr ? (ommlVal(findProp(fPr, 'm:type')) || 'bar').trim().toLowerCase() : 'bar';
                if (type === 'nobar') {
                    return '\\genfrac{}{}{0pt}{}{' + num + '}{' + den + '}';
                }
                return '\\frac{' + num + '}{' + den + '}';
            }
            case 'm:rad': {
                if (!validateChildren(node, ['m:radpr', 'm:deg', 'm:e'])) {
                    return null;
                }
                const eEl = findProp(node, 'm:e');
                if (!eEl) {
                    return null;
                }
                const body = convert(eEl);
                if (body === null || !body.trim()) {
                    return null;
                }
                const radPr = findProp(node, 'm:radpr');
                const degHide = radPr ? ommlBool(findProp(radPr, 'm:deghide'), false) : false;
                const degEl = findProp(node, 'm:deg');
                if (degHide || !degEl) {
                    return '\\sqrt{' + body + '}';
                }
                const deg = convert(degEl);
                if (deg === null) {
                    return null;
                }
                return deg.trim() ? '\\sqrt[{' + deg.trim() + '}]{' + body + '}' : '\\sqrt{' + body + '}';
            }
            case 'm:ssup':
            case 'm:ssub': {
                const scriptTag = tag === 'm:ssup' ? 'm:sup' : 'm:sub';
                const prTag = tag === 'm:ssup' ? 'm:ssuppr' : 'm:ssubpr';
                if (!validateChildren(node, [prTag, 'm:e', scriptTag])) {
                    return null;
                }
                const eEl = findProp(node, 'm:e');
                const sEl = findProp(node, scriptTag);
                if (!eEl || !sEl) {
                    return null;
                }
                const base = convert(eEl);
                const script = convert(sEl);
                if (base === null || script === null || !base.trim() || !script.trim()) {
                    return null;
                }
                return wrapScriptBase(eEl, base) + (tag === 'm:ssup' ? '^{' : '_{') + script + '}';
            }
            case 'm:ssubsup': {
                if (!validateChildren(node, ['m:ssubsuppr', 'm:e', 'm:sub', 'm:sup'])) {
                    return null;
                }
                const eEl = findProp(node, 'm:e');
                const subEl = findProp(node, 'm:sub');
                const supEl = findProp(node, 'm:sup');
                if (!eEl || !subEl || !supEl) {
                    return null;
                }
                const base = convert(eEl);
                const sub = convert(subEl);
                const sup = convert(supEl);
                if (base === null || sub === null || sup === null ||
                    !base.trim() || !sub.trim() || !sup.trim()) {
                    return null;
                }
                return wrapScriptBase(eEl, base) + '_{' + sub + '}^{' + sup + '}';
            }
            case 'm:spre': {
                if (!validateChildren(node, ['m:sprepr', 'm:e', 'm:sub', 'm:sup'])) {
                    return null;
                }
                const eEl = findProp(node, 'm:e');
                const subEl = findProp(node, 'm:sub');
                const supEl = findProp(node, 'm:sup');
                if (!eEl || (!subEl && !supEl)) {
                    return null;
                }
                const base = convert(eEl);
                const sub = subEl ? convert(subEl) : '';
                const sup = supEl ? convert(supEl) : '';
                if (base === null || sub === null || sup === null || !base.trim()) {
                    return null;
                }
                let prefix = '{}';
                if (sub.trim()) {
                    prefix += '_{' + sub + '}';
                }
                if (sup.trim()) {
                    prefix += '^{' + sup + '}';
                }
                return prefix + wrapScriptBase(eEl, base);
            }
            case 'm:nary': {
                if (!validateChildren(node, ['m:narypr', 'm:sub', 'm:sup', 'm:e'])) {
                    return null;
                }
                const eEl = findProp(node, 'm:e');
                if (!eEl) {
                    return null;
                }
                const body = convert(eEl);
                if (body === null) {
                    return null;
                }
                const naryPr = findProp(node, 'm:narypr');
                const chr = naryPr ? (ommlVal(findProp(naryPr, 'm:chr')) || '∫') : '∫';
                const op = naryOps.get(chr);
                if (!op) {
                    return null;
                }
                const subHide = naryPr ? ommlBool(findProp(naryPr, 'm:subhide'), false) : false;
                const supHide = naryPr ? ommlBool(findProp(naryPr, 'm:suphide'), false) : false;
                const subEl = findProp(node, 'm:sub');
                const supEl = findProp(node, 'm:sup');
                let out = op;
                if (!subHide && subEl) {
                    const sub = convert(subEl);
                    if (sub === null) {
                        return null;
                    }
                    if (sub.trim()) {
                        out += '_{' + sub + '}';
                    }
                }
                if (!supHide && supEl) {
                    const sup = convert(supEl);
                    if (sup === null) {
                        return null;
                    }
                    if (sup.trim()) {
                        out += '^{' + sup + '}';
                    }
                }
                return body.trim() ? out + ' ' + body : out + ' ';
            }
            case 'm:d': {
                if (!validateChildren(node, ['m:dpr'], ['m:e'])) {
                    return null;
                }
                const eEls = ommlChildren(node).filter(c => tagOf(c) === 'm:e');
                if (!eEls.length) {
                    return null;
                }
                const parts = eEls.map(convert);
                if (parts.some(p => p === null)) {
                    return null;
                }
                const dPr = findProp(node, 'm:dpr');
                const begChr = dPr && findProp(dPr, 'm:begchr') ? (ommlVal(findProp(dPr, 'm:begchr')) ?? '') : '(';
                const endChr = dPr && findProp(dPr, 'm:endchr') ? (ommlVal(findProp(dPr, 'm:endchr')) ?? '') : ')';
                const sepChr = dPr && findProp(dPr, 'm:sepchr') ? (ommlVal(findProp(dPr, 'm:sepchr')) ?? '|') : '|';
                const left = mapDelim(begChr);
                const right = mapDelim(endChr);
                if (left === null || right === null) {
                    return null;
                }
                const sep = parts.length > 1 ? convertMathString(sepChr) : '';
                if (sep === null) {
                    return null;
                }
                return '\\left' + left + parts.join(sep) + '\\right' + right;
            }
            case 'm:func': {
                if (!validateChildren(node, ['m:funcpr', 'm:fname', 'm:e'])) {
                    return null;
                }
                const fNameEl = findProp(node, 'm:fname');
                const eEl = findProp(node, 'm:e');
                if (!fNameEl || !eEl) {
                    return null;
                }
                const arg = convert(eEl);
                if (arg === null) {
                    return null;
                }
                // Use the named-operator shortcut only when fName validates as plain runs
                // only (no stray text, unsupported w:* wrappers, or nested scripts like \log_b).
                const fNameKids = ommlChildren(fNameEl).filter(c => !tagOf(c).endsWith('pr'));
                const plainRunsOnly = fNameKids.length > 0 &&
                    validateChildren(fNameEl, ['m:ctrlpr'], ['m:r']);
                let fnTex = null;
                if (plainRunsOnly) {
                    const runTexts = fNameKids.map(extractRunText);
                    if (runTexts.some(t => t === null)) {
                        return null;
                    }
                    const fnRaw = runTexts.join('').trim();
                    if (functions.has(fnRaw)) {
                        fnTex = '\\' + fnRaw + ' ';
                    } else if (/^[A-Za-z]+$/.test(fnRaw)) {
                        fnTex = '\\operatorname{' + fnRaw + '} ';
                    }
                }
                if (fnTex === null) {
                    fnTex = convert(fNameEl);
                    if (fnTex === null || !fnTex.trim()) {
                        return null;
                    }
                    fnTex += ' ';
                }
                return fnTex + arg;
            }
            case 'm:limlow':
            case 'm:limupp': {
                const prTag = tag === 'm:limlow' ? 'm:limlowpr' : 'm:limupppr';
                if (!validateChildren(node, [prTag, 'm:e', 'm:lim'])) {
                    return null;
                }
                const eEl = findProp(node, 'm:e');
                const limEl = findProp(node, 'm:lim');
                if (!eEl || !limEl) {
                    return null;
                }
                const base = convert(eEl);
                const lim = convert(limEl);
                if (base === null || lim === null || !base.trim() || !lim.trim()) {
                    return null;
                }
                return (tag === 'm:limlow' ? '\\underset{' : '\\overset{') + lim + '}{' + base + '}';
            }
            case 'm:acc': {
                if (!validateChildren(node, ['m:accpr', 'm:e'])) {
                    return null;
                }
                const eEl = findProp(node, 'm:e');
                if (!eEl) {
                    return null;
                }
                const body = convert(eEl);
                if (body === null || !body.trim()) {
                    return null;
                }
                const accPr = findProp(node, 'm:accpr');
                const chr = accPr ? (ommlVal(findProp(accPr, 'm:chr')) || '\u0302') : '\u0302';
                const cmd = accents.get(chr);
                if (!cmd) {
                    return null;
                }
                return cmd + '{' + body + '}';
            }
            case 'm:bar': {
                if (!validateChildren(node, ['m:barpr', 'm:e'])) {
                    return null;
                }
                const eEl = findProp(node, 'm:e');
                if (!eEl) {
                    return null;
                }
                const body = convert(eEl);
                if (body === null || !body.trim()) {
                    return null;
                }
                const barPr = findProp(node, 'm:barpr');
                const pos = barPr ? (ommlVal(findProp(barPr, 'm:pos')) || 'top').trim().toLowerCase() : 'top';
                return (pos === 'bot' ? '\\underline{' : '\\overline{') + body + '}';
            }
            case 'm:groupchr': {
                if (!validateChildren(node, ['m:groupchrpr', 'm:e'])) {
                    return null;
                }
                const eEl = findProp(node, 'm:e');
                if (!eEl) {
                    return null;
                }
                const body = convert(eEl);
                if (body === null || !body.trim()) {
                    return null;
                }
                const pr = findProp(node, 'm:groupchrpr');
                const chr = pr ? (ommlVal(findProp(pr, 'm:chr')) || '⏟') : '⏟';
                const pos = pr ? (ommlVal(findProp(pr, 'm:pos')) || 'bot').trim().toLowerCase() : 'bot';
                if (chr === '⏟' || (chr === '{' && pos === 'bot')) {
                    return '\\underbrace{' + body + '}';
                }
                if (chr === '⏞' || (chr === '{' && pos === 'top')) {
                    return '\\overbrace{' + body + '}';
                }
                return null;
            }
            case 'm:m': {
                if (!validateChildren(node, ['m:mpr'], ['m:mr'])) {
                    return null;
                }
                const rows = ommlChildren(node).filter(c => tagOf(c) === 'm:mr');
                if (!rows.length) {
                    return null;
                }
                const rowTex = [];
                for (const row of rows) {
                    if (!validateChildren(row, [], ['m:e'])) {
                        return null;
                    }
                    const cells = ommlChildren(row).filter(c => tagOf(c) === 'm:e');
                    if (!cells.length) {
                        return null;
                    }
                    const converted = cells.map(convert);
                    if (converted.some(c => c === null)) {
                        return null;
                    }
                    rowTex.push(converted.join(' & '));
                }
                return '\\begin{matrix}' + rowTex.join(' \\\\ ') + '\\end{matrix}';
            }
            case 'm:eqarr': {
                if (!validateChildren(node, ['m:eqarrpr'], ['m:e'])) {
                    return null;
                }
                const eEls = ommlChildren(node).filter(c => tagOf(c) === 'm:e');
                if (!eEls.length) {
                    return null;
                }
                const lines = eEls.map(convert);
                if (lines.some(l => l === null)) {
                    return null;
                }
                return '\\begin{aligned}' + lines.join(' \\\\ ') + '\\end{aligned}';
            }
            case 'm:box': {
                if (!validateChildren(node, ['m:boxpr', 'm:e'])) {
                    return null;
                }
                const eEl = findProp(node, 'm:e');
                return eEl ? convert(eEl) : null;
            }
            case 'm:borderbox': {
                if (!validateChildren(node, ['m:borderboxpr', 'm:e'])) {
                    return null;
                }
                const eEl = findProp(node, 'm:e');
                if (!eEl) {
                    return null;
                }
                const body = convert(eEl);
                return body !== null && body.trim() ? '\\boxed{' + body + '}' : null;
            }
            default:
                return null;
            }
        };
        const result = convert(p_omml);
        return result ? result.trim() : null;
    }

    normalizeMath(p_root) {
        // Accept only the formula shell, never a caption or surrounding prose.
        const isShell = (node, math) => {
            if (node === math) {
                return true;
            }
            if (node.nodeType === 3) {
                return !node.data.trim();
            }
            if (node.nodeType !== 1) {
                return true;
            }
            if (node.matches('.katex-html')) {
                return true;
            }
            return node.matches('.katex, .katex-display, .katex-mathml') &&
                Array.from(node.childNodes).every(child => isShell(child, math));
        };
        for (const math of p_root.querySelectorAll('math')) {
            if (!p_root.contains(math) || math.closest('pre, code')) {
                continue;
            }
            const annotation = Array.from(math.querySelectorAll('semantics > annotation')).find(node =>
                node.closest('math') === math &&
                (node.getAttribute('encoding') || '').trim().toLowerCase() === 'application/x-tex');
            const tex = (annotation ? annotation.textContent.trim() : '') || this.mathmlToTex(math);
            if (!tex) {
                continue;
            }
            const display = (math.getAttribute('display') || '').trim().toLowerCase() === 'block' ||
                !!math.closest('.katex-display') || /[\r\n]/.test(tex);
            let target = math;
            while (target.parentElement !== p_root &&
                   target.parentElement.querySelectorAll('math').length === 1 &&
                   isShell(target.parentElement, math)) {
                target = target.parentElement;
            }
            // Attributes survive Turndown's clone/whitespace collapse. A nonblank
            // placeholder keeps its blank rule from bypassing the math rule.
            const replacement = math.ownerDocument.createElement(display ? 'div' : 'span');
            replacement.setAttribute('data-vnote-math', tex);
            replacement.textContent = 'math';
            target.replaceWith(replacement);
        }
    }

    mathmlToTex(p_math) {
        // Browser selection copying can omit hidden TeX annotations. Recover only
        // understood presentation nodes; never turn a partial formula into TeX.
        const operators = new Map([
            ['−', '-'], ['⋅', '\\cdot '], ['×', '\\times '], ['÷', '\\div '],
            ['⋯', '\\cdots '], ['…', '\\ldots '], ['±', '\\pm '],
            ['≤', '\\le '], ['≥', '\\ge '], ['≠', '\\ne '], ['∞', '\\infty '],
            ['→', '\\to '], ['{', '\\{'], ['}', '\\}']
        ]);
        // MathML token roles do not restrict their contents to letters: KaTeX puts
        // bars, slashes and infinity in mi. Preserve Unicode math symbols without
        // growing a per-symbol TeX table, but never interpret TeX syntax as a glyph.
        const symbol = value => operators.get(value) ??
            (value !== '~' && /^(?:[+\-=<>(),.;:!/\[\]|]|\p{Sm})$/u.test(value) ? value : null);
        const fonts = new Map([
            ['italic', 'mathit'], ['bold', 'mathbf'], ['bold-italic', 'boldsymbol'],
            ['script', 'mathcal'], ['fraktur', 'mathfrak'], ['double-struck', 'mathbb'],
            ['sans-serif', 'mathsf'], ['monospace', 'mathtt']
        ]);
        // Keep named operators as operators (not upright identifiers), including
        // limit placement. Terminate control words before adjoining identifiers.
        const functions = new Set([
            'arcsin', 'arccos', 'arctan', 'arctg', 'arcctg', 'arg', 'ch', 'cos', 'cosec',
            'cosh', 'cot', 'cotg', 'coth', 'csc', 'ctg', 'cth', 'deg', 'dim', 'exp', 'hom',
            'ker', 'lg', 'ln', 'log', 'sec', 'sin', 'sinh', 'sh', 'tan', 'tanh', 'tg', 'th',
            'det', 'gcd', 'inf', 'lim', 'max', 'min', 'Pr', 'sup'
        ]);
        const normalVariant = node => !node.hasAttribute('mathvariant') ||
            node.getAttribute('mathvariant') === 'normal';
        const identifier = node => node?.localName === 'mi' && !node.children.length &&
            normalVariant(node) && /^\p{L}+$/u.test(node.textContent.trim());
        const application = node => node?.localName === 'mo' && !node.children.length &&
            normalVariant(node) && node.textContent.trim() === '\u2061';
        const brace = node => {
            if (!node || !['munder', 'mover'].includes(node.localName) || node.children.length !== 2) {
                return false;
            }
            const marker = node.children[1];
            return marker.localName === 'mo' && !marker.children.length &&
                marker.textContent.trim() === (node.localName === 'munder' ? '⏟' : '⏞');
        };
        const convert = node => {
            if (node.namespaceURI !== 'http://www.w3.org/1998/Math/MathML') {
                return null;
            }
            const name = node.localName;
            const children = Array.from(node.children);
            if (['mi', 'mn', 'mo', 'mtext'].includes(name)) {
                if (children.length || (name !== 'mi' && !normalVariant(node))) {
                    return null;
                }
                const value = node.textContent.trim();
                if (name === 'mi') {
                    if (!/^\p{L}+$/u.test(value)) {
                        const tex = symbol(value);
                        // An identifier bar is ordinary, not the relation atom of raw ∣.
                        return normalVariant(node) && tex !== null ? '\\mathord{' + tex.trim() + '}' : null;
                    }
                    if (application(node.nextElementSibling)) {
                        if (!normalVariant(node)) {
                            return null;
                        }
                        return functions.has(value) ? '\\' + value + ' ' : '\\operatorname{' + value + '}';
                    }
                    if (!normalVariant(node)) {
                        const font = fonts.get(node.getAttribute('mathvariant'));
                        // Bound styled alphabets to bundled glyphs; script/blackboard
                        // lowercase can silently fall back to an unstyled letter.
                        if (!font || !/^[A-Za-z]+$/.test(value) ||
                            (['mathcal', 'mathbb'].includes(font) && !/^[A-Z]+$/.test(value))) {
                            return null;
                        }
                        return '\\' + font + '{' + value + '}';
                    }
                    // Multi-letter identifiers default to upright in MathML.
                    return Array.from(value).length === 1 && !node.hasAttribute('mathvariant') ?
                        value : '\\mathrm{' + value + '}';
                }
                if (name === 'mn') {
                    return /^(?:\d+(?:\.\d*)?|\.\d+)$/.test(value) ? value : null;
                }
                if (name === 'mo') {
                    if (application(node)) {
                        return identifier(node.previousElementSibling) ? '' : null;
                    }
                    return symbol(value);
                }
                const text = node.textContent.replace(/\r\n|[\r\n\t\u00a0]/g, ' ')
                    .replace(/[\\{}$%&#_^~]/g, ch => {
                        if (ch === '\\') return '\\textbackslash{}';
                        if (ch === '^') return '\\textasciicircum{}';
                        if (ch === '~') return '\\textasciitilde{}';
                        return '\\' + ch;
                    });
                return '\\text{' + text + '}';
            }
            if (Array.from(node.childNodes).some(child => child.nodeType === 3 && child.data.trim())) {
                return null;
            }
            if (name === 'semantics') {
                const presentation = children.filter(child =>
                    !['annotation', 'annotation-xml'].includes(child.localName));
                return presentation.length === 1 ? convert(presentation[0]) : null;
            }
            if (brace(node)) {
                const base = convert(children[0]);
                return base === null ? null :
                    (name === 'munder' ? '\\underbrace{' : '\\overbrace{') + base + '}';
            }
            const parts = children.map(convert);
            if (parts.some(part => part === null)) {
                return null;
            }
            const baseName = children[0]?.localName;
            const functionBase = baseName === 'mrow' && children[0].children.length === 2 &&
                identifier(children[0].children[0]) && application(children[0].children[1]);
            const atomicBase = functionBase || ['mi', 'mo'].includes(baseName) ||
                (baseName === 'mn' && parts[0].length === 1);
            const scriptBase = atomicBase ? parts[0] : '{' + parts[0] + '}';
            switch (name) {
            case 'math':
            case 'mrow':
                return parts.join('');
            case 'mspace': {
                const width = node.getAttribute('width') || '';
                return !parts.length && /^(?:\d+(?:\.\d*)?|\.\d+)em$/.test(width) &&
                    !['height', 'depth', 'linebreak'].some(attr => node.hasAttribute(attr)) ?
                    '\\hspace{' + width + '}' : null;
            }
            case 'msqrt':
                return parts.length ? '\\sqrt{' + parts.join('') + '}' : null;
            case 'mfrac':
                return parts.length === 2 ? '\\frac{' + parts[0] + '}{' + parts[1] + '}' : null;
            case 'mroot':
                return parts.length === 2 ? '\\sqrt[{' + parts[1] + '}]{' + parts[0] + '}' : null;
            case 'msub':
            case 'msup':
                return parts.length === 2 ? scriptBase + (name === 'msub' ? '_{' : '^{') + parts[1] + '}' : null;
            case 'msubsup':
                return parts.length === 3 ? scriptBase + '_{' + parts[1] + '}^{' + parts[2] + '}' : null;
            case 'munderover':
                return parts.length === 3 ?
                    '\\overset{' + parts[2] + '}{\\underset{' + parts[1] + '}{' + parts[0] + '}}' : null;
            case 'munder':
            case 'mover':
                if (parts.length !== 2) {
                    return null;
                }
                if (children[0].localName === name && brace(children[0])) {
                    return parts[0] + (name === 'munder' ? '_{' : '^{') + parts[1] + '}';
                }
                return (name === 'munder' ? '\\underset{' : '\\overset{') + parts[1] + '}{' + parts[0] + '}';
            default:
                return null;
            }
        };
        // Keep internal TeX command separators, but not whitespace next to $ delimiters.
        return convert(p_math)?.trim() ?? null;
    }

    fixMath() {
        this.ts.addRule('math', {
            filter: node => node.hasAttribute('data-vnote-math'),
            replacement: (content, node) => {
                const tex = node.getAttribute('data-vnote-math');
                return node.nodeName === 'DIV' ? '\n\n$$\n' + tex + '\n$$\n\n' : '$' + tex + '$';
            }
        });
    }

    getCodeBlockLanguage(p_node) {
        if (!p_node) {
            return '';
        }
        const valid = value => /^[a-z0-9][a-z0-9_+#.-]*$/i.test(value);
        for (const name of ['data-language', 'data-lang']) {
            const value = (p_node.getAttribute(name) || '').trim();
            if (valid(value)) {
                return value.toLowerCase();
            }
        }
        for (const name of p_node.classList) {
            const match = /^(?:language-|lang-|highlight-(?:source|text)-)(.+)$/i.exec(name);
            if (match && valid(match[1])) {
                return match[1].toLowerCase();
            }
        }
        return '';
    }

    isCodeBlockChrome(p_node) {
        if (p_node.nodeType !== 1) {
            return false;
        }
        const name = p_node.nodeName.toLowerCase();
        const role = p_node.getAttribute('role');
        if (name === 'button' || name === 'svg' || role === 'button' || role === 'toolbar') {
            return true;
        }
        if (name === 'input' && /^(?:button|submit|reset)$/i.test(p_node.type)) {
            return true;
        }
        const classes = Array.from(p_node.classList);
        // Syntax tokens such as "token header" are source, not a banner.
        return !classes.some(value => value === 'token' || /^hljs-/.test(value)) &&
            classes.some(value => /(?:^|[-_])(?:banner|header|toolbar|gutter|line[-_]?numbers?)(?:$|[-_])/i.test(value));
    }

    isCodeBlockContent(p_node, p_body) {
        if (p_node === p_body || this.isCodeBlockChrome(p_node)) {
            return true;
        }
        if (p_node.nodeType === 3) {
            // Outside a dedicated code body, only layout whitespace is expendable.
            return !p_body || !p_node.data.trim();
        }
        if (p_node.nodeType !== 1) {
            return true;
        }
        if (!/^(?:DIV|SPAN|CODE|BR|B|I|EM|STRONG|MARK|SAMP|KBD|A|SUB|SUP)$/.test(p_node.nodeName)) {
            return false;
        }
        return Array.from(p_node.childNodes).every(node => this.isCodeBlockContent(node, p_body));
    }

    getCodeBlock(p_node) {
        let body = p_node;
        if (p_node.nodeName !== 'PRE') {
            if (p_node.nodeName !== 'DIV' || this.isCodeBlockChrome(p_node)) {
                return null;
            }
            const classes = Array.from(p_node.classList);
            // Bounded tokens, not arbitrary substrings such as "decode" or "code-description".
            const strongHint = classes.some(value =>
                /(?:^|[-_])(?:code[-_]?block|source[-_]?code)$/i.test(value) ||
                /^(?:hljs|prettyprint)$/.test(value));
            const weakHint = this.getCodeBlockLanguage(p_node) ||
                classes.some(value => /^(?:highlight|code)$/.test(value));
            if (!strongHint && !weakHint) {
                return null;
            }
            let bodies = p_node.querySelectorAll('pre');
            if (bodies.length === 0) {
                bodies = p_node.querySelectorAll('code');
            }
            if (bodies.length > 1) {
                return null;
            }
            body = bodies[0] || null;
            if (!body && !strongHint) {
                const tokens = Array.from(p_node.querySelectorAll('span[class]'));
                if (!tokens.some(node => Array.from(node.classList).some(value =>
                    value === 'token' || /^hljs-/.test(value)))) {
                    return null;
                }
            }
            if (!this.isCodeBlockContent(p_node, body)) {
                return null;
            }
            body = body || p_node;
        }
        let language = this.getCodeBlockLanguage(body.querySelector('code'));
        for (let node = body; !language && node; node = node === p_node ? null : node.parentElement) {
            language = this.getCodeBlockLanguage(node);
        }
        if (!language && p_node.nodeName === 'DIV') {
            // A marked banner may supply a language, but controls never supply its text.
            for (const node of p_node.querySelectorAll('[class], [role]')) {
                const isBanner = node.getAttribute('role') === 'toolbar' ||
                    Array.from(node.classList).some(value =>
                        /(?:^|[-_])(?:banner|header|toolbar)(?:$|[-_])/i.test(value));
                if (!isBanner || (body !== p_node && body.contains(node)) ||
                    !this.isCodeBlockChrome(node) || node.matches('button, input, svg, [role="button"]')) {
                    continue;
                }
                const banner = node.cloneNode(true);
                for (const control of banner.querySelectorAll('button, input, svg, [role="button"]')) {
                    control.remove();
                }
                const label = banner.textContent.trim();
                if (/^[a-z0-9][a-z0-9_+#.-]*$/i.test(label)) {
                    language = label.toLowerCase();
                    break;
                }
            }
        }
        return { body: body, language: language, stripChrome: body === p_node && p_node.nodeName === 'DIV' };
    }

    getCodeBlockText(p_node, p_stripChrome) {
        if (p_node.nodeType === 3) {
            return p_node.data;
        }
        if (p_node.nodeType !== 1 || (p_stripChrome && this.isCodeBlockChrome(p_node))) {
            return '';
        }
        if (p_node.nodeName === 'BR') {
            return '\n';
        }
        const children = Array.from(p_node.childNodes).filter(node =>
            !p_stripChrome || !this.isCodeBlockChrome(node));
        const hasLines = children.some(node => node.nodeName === 'DIV');
        let text = '';
        for (const node of children) {
            // Whitespace between explicit DIV lines is HTML layout, not another code line.
            if (hasLines && node.nodeType === 3 && !node.data.trim()) {
                continue;
            }
            const content = this.getCodeBlockText(node, p_stripChrome);
            if (node.nodeName === 'DIV' && text && !text.endsWith('\n')) {
                text += '\n';
            }
            text += content;
            if (node.nodeName === 'DIV' && (!content || !text.endsWith('\n'))) {
                text += '\n';
            }
        }
        return text;
    }

    normalizeCodeBlocks(p_root) {
        for (const node of p_root.querySelectorAll('pre, div')) {
            if (!p_root.contains(node)) {
                continue; // An accepted outer wrapper already consumed this subtree.
            }
            const block = this.getCodeBlock(node);
            if (!block) {
                continue;
            }
            const pre = node.ownerDocument.createElement('pre');
            pre.textContent = this.getCodeBlockText(block.body, block.stripChrome);
            pre.setAttribute('data-language', block.language);
            node.replaceWith(pre);
        }
    }

    codeBlockMarkdown(p_node) {
        const code = p_node.textContent;
        let fenceSize = 3;
        for (const match of code.matchAll(/`+/g)) {
            fenceSize = Math.max(fenceSize, match[0].length + 1);
        }
        const fence = '`'.repeat(fenceSize);
        return '\n\n' + fence + this.getCodeBlockLanguage(p_node) + '\n' +
            code.replace(/\n$/, '') + '\n' + fence + '\n\n';
    }

    fixCodeBlock() {
        this.ts.addRule('codeBlock', {
            filter: 'pre',
            replacement: (content, node) => this.codeBlockMarkdown(node)
        });
    }

    // Trim a string into 3 parts: leading spaces, content, trailing spaces.
    trimString(p_str) {
        let result = { leadingSpaces: '',
                       content: '',
                       trailingSpaces: ''
                     };
        if (!p_str) {
            return result;
        }

        let lRe = /^\s+/;
        let ret = lRe.exec(p_str);
        if (ret) {
            result.leadingSpaces = ret[0];
            if (result.leadingSpaces.length == p_str.length) {
                return result;
            }
        }

        let tRe = /\s+$/;
        ret = tRe.exec(p_str);
        if (ret) {
            result.trailingSpaces = ret[0];
        }

        result.content = p_str.slice(result.leadingSpaces.length, p_str.length - result.trailingSpaces.length);
        return result;
    };

    fixMark() {
        this.ts.addRule('mark', {
            filter: 'mark',
            replacement: function(content, node, options) {
                if (!content) {
                    return '';
                }

                return '<mark>' + content + '</mark>';
            }
        });
    }

    fixHeading() {
        this.ts.addRule('heading', {
            filter: ['h1', 'h2', 'h3', 'h4', 'h5', 'h6'],
            replacement: function(content, node) {
                // The ATX prefix prevents list parsing. Literal backslashes are
                // doubled by Turndown, so undo only its single leading list escape.
                const heading = content.replace(/^(\d+)\\\. /, '$1. ');
                return '\n\n' + '#'.repeat(Number(node.nodeName[1])) + ' ' + heading + '\n\n';
            }
        });
    }

    fixParagraph() {
        this.ts.addRule('paragraph', {
            filter: 'p',
            replacement: function(content) {
                // Replace leading spaces with &nbsp; to avoid being parsed as code block.
                let lRe = /^\s+/;
                let ret = lRe.exec(content);
                if (ret) {
                    let leadingSpaces = ret[0];
                    if (leadingSpaces.length > 3) {
                        content = '&nbsp;'.repeat(leadingSpaces.length) + content.slice(leadingSpaces.length);
                    }
                }

                return '\n\n' + content + '\n\n'
            }
        });
    }

    escapeHtmlAttr(p_value, p_encodeNewlines = false) {
        const escaped = String(p_value)
            .replace(/&/g, '&amp;')
            .replace(/</g, '&lt;')
            .replace(/>/g, '&gt;')
            .replace(/"/g, '&quot;')
            .replace(/'/g, '&#39;');
        return p_encodeNewlines
            ? escaped.replace(/\r/g, '&#13;').replace(/\n/g, '&#10;')
            : escaped;
    }

    escapeHtmlText(p_value) {
        return String(p_value)
            .replace(/&/g, '&amp;')
            .replace(/</g, '&lt;')
            .replace(/>/g, '&gt;');
    }

    // Strict positive-integer parser matching C++ MarkdownUtils and HTML span rules:
    // rejects percentages, floats, trailing garbage, zero and negatives.
    parsePositiveInt(p_value) {
        if (typeof p_value !== 'string' || !/^[0-9]+$/.test(p_value.trim())) {
            return 0;
        }
        const n = parseInt(p_value.trim(), 10);
        return Number.isSafeInteger(n) && n > 0 ? n : 0;
    }

    isSafeHtmlUrl(p_url, p_isImgSrc) {
        if (typeof p_url !== 'string') {
            return false;
        }
        const trimmed = p_url.trim();
        if (!trimmed) {
            return false;
        }
        let parsed;
        try {
            const base = (typeof document !== 'undefined' && document.baseURI)
                ? document.baseURI
                : 'https://vnote.local/';
            parsed = new URL(trimmed, base);
        } catch (_) {
            return false;
        }
        if (parsed.protocol === 'javascript:' || parsed.protocol === 'vbscript:') {
            return false;
        }
        if (parsed.protocol === 'data:') {
            return !!p_isImgSrc
                && /^data:image\/(?:gif|png|jpeg|webp|svg\+xml)[;,]/i.test(parsed.href);
        }
        return true;
    }

    buildCanonicalImageTag(p_node, p_requireSize, p_encodeNewlines = false) {
        const src = p_node.getAttribute('src') || '';
        if (!src) {
            return '';
        }
        const alt = p_node.alt || '';
        const title = p_node.title || '';
        const width = this.parsePositiveInt(p_node.getAttribute('width'));
        const height = this.parsePositiveInt(p_node.getAttribute('height'));
        if (p_requireSize && width === 0 && height === 0) {
            return null;
        }
        let tag = '<img src="' + this.escapeHtmlAttr(src, p_encodeNewlines) + '"';
        if (alt) {
            tag += ' alt="' + this.escapeHtmlAttr(alt, p_encodeNewlines) + '"';
        }
        if (title) {
            tag += ' title="' + this.escapeHtmlAttr(title, p_encodeNewlines) + '"';
        }
        if (width > 0) {
            tag += ' width="' + width + '"';
        }
        if (height > 0) {
            tag += ' height="' + height + '"';
        }
        return tag + ' />';
    }

    tableHasMergedCells(p_table) {
        // Check any descendant th/td (including nested tables): if an inner table has
        // merged cells, the enclosing table must also stay HTML so GFM tableCell does
        // not flatten it into a pipe-table cell.
        const cells = p_table.querySelectorAll('th, td');
        for (const cell of cells) {
            const rowspan = this.parsePositiveInt(cell.getAttribute('rowspan'));
            const colspan = this.parsePositiveInt(cell.getAttribute('colspan'));
            if (rowspan > 1 || colspan > 1) {
                return true;
            }
        }
        return false;
    }

    serializeHtmlTableCellInline(p_node, p_indent) {
        if (p_node.nodeType === 3) {
            const collapsed = p_node.data.replace(/[\r\n\t ]+/g, ' ');
            return this.escapeHtmlText(collapsed);
        }
        if (p_node.nodeType !== 1) {
            return '';
        }
        const tag = p_node.nodeName.toLowerCase();
        if (tag === 'script' || tag === 'style' || tag === 'noscript' ||
            tag === 'template' || tag === 'iframe' || tag === 'object' || tag === 'embed') {
            return '';
        }
        if (p_node.hasAttribute('data-vnote-math')) {
            const tex = p_node.getAttribute('data-vnote-math') || '';
            const singleLine = tex.replace(/\r\n?|\n/g, ' ');
            return this.escapeHtmlText(p_node.nodeName === 'DIV' ? '$$' + singleLine + '$$' : '$' + singleLine + '$');
        }
        if (tag === 'br') {
            return '<br>';
        }
        if (tag === 'table') {
            return this.serializeHtmlTable(p_node, p_indent);
        }
        if (tag === 'img') {
            const src = p_node.getAttribute('src') || '';
            if (!this.isSafeHtmlUrl(src, true)) {
                return '';
            }
            return this.buildCanonicalImageTag(p_node, false, true);
        }
        if (tag === 'pre') {
            const raw = (p_node.textContent || '').replace(/\r\n?/g, '\n');
            // Encode newlines as &#10; so blank lines never terminate the CommonMark
            // type-6 HTML block while preserving indentation and code.textContent newlines.
            const html = this.escapeHtmlText(raw).replace(/\n/g, '&#10;');
            return html ? '<pre><code>' + html + '</code></pre>' : '';
        }
        const childrenHtml = this.serializeHtmlTableCellChildren(p_node, p_indent, false);
        if (tag === 'a') {
            const href = p_node.getAttribute('href') || '';
            if (!this.isSafeHtmlUrl(href, false)) {
                return childrenHtml;
            }
            let attrs = ' href="' + this.escapeHtmlAttr(href, true) + '"';
            const title = p_node.getAttribute('title');
            if (title) {
                attrs += ' title="' + this.escapeHtmlAttr(title, true) + '"';
            }
            return '<a' + attrs + '>' + childrenHtml + '</a>';
        }
        const inlineMap = {
            strong: 'strong', b: 'strong',
            em: 'em', i: 'em',
            code: 'code',
            del: 'del', s: 'del', strike: 'del',
            sub: 'sub', sup: 'sup',
            mark: 'mark',
            u: 'u'
        };
        if (Object.prototype.hasOwnProperty.call(inlineMap, tag)) {
            const mapped = inlineMap[tag];
            return childrenHtml ? '<' + mapped + '>' + childrenHtml + '</' + mapped + '>' : '';
        }
        return childrenHtml;
    }

    serializeHtmlTableCellChildren(p_parent, p_indent, p_trimEdges = true) {
        const blockTags = new Set(['p', 'div', 'li', 'h1', 'h2', 'h3', 'h4', 'h5', 'h6', 'blockquote']);
        let out = '';
        let pendingBreak = false;
        for (const child of p_parent.childNodes) {
            if (child.nodeType === 3 && !child.data.trim()) {
                if (!pendingBreak && !out.endsWith('<br>') && !out.endsWith(' ')) {
                    if (out || !p_trimEdges) {
                        out += ' ';
                    }
                }
                continue;
            }
            const isBlock = child.nodeType === 1 && blockTags.has(child.nodeName.toLowerCase());
            const piece = this.serializeHtmlTableCellInline(child, p_indent);
            if (!piece) {
                continue;
            }
            if (isBlock) {
                const trimmedBlock = piece.replace(/^ +| +$/g, '');
                if (!trimmedBlock) {
                    continue;
                }
                if (out && !out.endsWith('<br>')) {
                    out = out.replace(/ +$/, '') + '<br>';
                }
                out += trimmedBlock;
                pendingBreak = true;
            } else {
                if (pendingBreak && piece.trim()) {
                    if (out && !out.endsWith('<br>')) {
                        out = out.replace(/ +$/, '') + '<br>';
                    }
                    pendingBreak = false;
                    out += piece.replace(/^ +/, '');
                } else {
                    out += piece;
                }
            }
        }
        // Clean up spaces adjacent to <br> (e.g. Excel's `gg<br />\n    return` -> `gg<br>return`).
        out = out.replace(/ *<br> */g, '<br>');
        return p_trimEdges ? out.replace(/^ +| +$/g, '') : out;
    }

    serializeHtmlTableRow(p_tr, p_indent) {
        const cellIndent = p_indent + '  ';
        const lines = [p_indent + '<tr>'];
        for (const child of p_tr.children) {
            const tag = child.nodeName.toLowerCase();
            if (tag !== 'th' && tag !== 'td') {
                continue;
            }
            let attrs = '';
            const rowspan = this.parsePositiveInt(child.getAttribute('rowspan'));
            if (rowspan > 1) {
                attrs += ' rowspan="' + rowspan + '"';
            }
            const colspan = this.parsePositiveInt(child.getAttribute('colspan'));
            if (colspan > 1) {
                attrs += ' colspan="' + colspan + '"';
            }
            const align = (child.getAttribute('align') || '').trim().toLowerCase();
            if (align === 'left' || align === 'center' || align === 'right') {
                attrs += ' align="' + align + '"';
            }
            const body = this.serializeHtmlTableCellChildren(child, cellIndent);
            lines.push(cellIndent + '<' + tag + attrs + '>' + body + '</' + tag + '>');
        }
        lines.push(p_indent + '</tr>');
        return lines.join('\n');
    }

    serializeHtmlTable(p_table, p_indent = '') {
        let captionHtml = '';
        const sections = [];
        for (const child of p_table.children) {
            const tag = child.nodeName.toLowerCase();
            if (tag === 'caption' && !captionHtml) {
                captionHtml = this.serializeHtmlTableCellChildren(child, p_indent + '  ', true);
            } else if (tag === 'thead' || tag === 'tbody' || tag === 'tfoot') {
                const rows = Array.from(child.children).filter(el => el.nodeName.toLowerCase() === 'tr');
                if (rows.length > 0) {
                    sections.push({ tag, rows });
                }
            } else if (tag === 'tr') {
                sections.push({ tag: 'tr', rows: [child] });
            }
        }
        const useSectionWrappers = sections.some(s => s.tag === 'thead' || s.tag === 'tfoot') ||
            sections.filter(s => s.tag === 'tbody').length > 1;
        const lines = [p_indent + '<table>'];
        if (captionHtml) {
            lines.push(p_indent + '  <caption>' + captionHtml + '</caption>');
        }
        for (const section of sections) {
            if (useSectionWrappers && section.tag !== 'tr') {
                lines.push(p_indent + '  <' + section.tag + '>');
                for (const tr of section.rows) {
                    lines.push(this.serializeHtmlTableRow(tr, p_indent + '    '));
                }
                lines.push(p_indent + '  </' + section.tag + '>');
            } else {
                for (const tr of section.rows) {
                    lines.push(this.serializeHtmlTableRow(tr, p_indent + '  '));
                }
            }
        }
        lines.push(p_indent + '</table>');
        return lines.join('\n');
    }

    fixTable() {
        // Keep tables with merged cells (rowspan/colspan > 1) as clean HTML tables
        // because GFM pipe tables cannot represent merged cells.
        this.ts.addRule('table_merged', {
            filter: (node) => node.nodeName === 'TABLE' && this.tableHasMergedCells(node),
            replacement: (content, node) => '\n\n' + this.serializeHtmlTable(node) + '\n\n'
        });
    }

    fixImage() {
        // Preserve a declared size on HTML -> Markdown conversion.
        //
        // Markdown has no portable way to express one, so a sized image is
        // emitted as the canonical HTML tag instead -- the SAME spelling
        // vte::MarkdownUtils::generateImageTag() produces (self-closing,
        // double-quoted, attribute order src alt title width height), so both
        // generators round trip through the one C++ scanner. Without this rule
        // the bundled default image rule emits plain Markdown and "Parse to
        // Markdown and Paste" silently strips every size.
        this.ts.addRule('img_fix', {
            filter: 'img',
            replacement: (content, node) => {
                const src = node.getAttribute('src') || '';
                if (!src) {
                    return '';
                }

                const sizedTag = this.buildCanonicalImageTag(node, true);
                if (sizedTag) {
                    return sizedTag;
                }

                let alt = node.alt || '';
                let title = node.title || '';

                if (/[\r\n\[\]]/g.test(alt)) {
                    alt = '';
                }
                if (/[\r\n\)"]/g.test(title)) {
                    title = '';
                }

                const titlePart = title ? ' "' + title + '"' : '';
                return '![' + alt + ']' + '(' + src + titlePart + ')';
            }
        });
    }
}
