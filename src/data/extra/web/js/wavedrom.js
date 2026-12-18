const WAVEDROM_MAX_DEPTH = 128;
const WAVEDROM_MAX_SIGNALS = 512;
const WAVEDROM_MAX_EXPANDED_TICKS = 16384;
const WAVEDROM_TSPAN_TAG_RE = /<\/?(?:o|ins|s|sub|sup|b|i|tt)>/g;
const WAVEDROM_SAFE_TSPAN_ATTRS = new Set([
    'class', 'fill', 'stroke', 'font-size', 'font-family', 'font-weight',
    'font-style', 'dx', 'dy', 'x', 'y', 'text-decoration', 'baseline-shift',
    'text-anchor', 'opacity', 'xml:space'
]);
const WAVEDROM_ASSIGN_OPERATORS = new Set([
    '~', '&', '~&', '|', '~|', '^', '~^', '=', '*', '+'
]);
const WAVEDROM_WAVE_RE = /^[0-9a-zA-Z.=|<> \t]*$/;
const WAVEDROM_EDGE_ARROW_RE = /^[A-Za-z0-9\-~<>+|]+$/;
const WAVEDROM_ID_START_RE = /^[\p{ID_Start}$_]$/u;
const WAVEDROM_ID_PART_RE = /^[\p{ID_Continue}$\u200C\u200D]$/u;

function waveDromEscapeXml(p_str) {
    return String(p_str)
        .replace(/&/g, '&amp;')
        .replace(/</g, '&lt;')
        .replace(/>/g, '&gt;')
        .replace(/"/g, '&quot;')
        .replace(/'/g, '&#39;');
}

// Preserve only WaveDrom's 8 literal module-38 tspan formatting tags (no attributes).
function waveDromEscapeTspanText(p_str) {
    const str = String(p_str);
    let out = '';
    let last = 0;
    WAVEDROM_TSPAN_TAG_RE.lastIndex = 0;
    let match;
    while ((match = WAVEDROM_TSPAN_TAG_RE.exec(str)) !== null) {
        out += waveDromEscapeXml(str.slice(last, match.index));
        out += match[0];
        last = match.index + match[0].length;
    }
    out += waveDromEscapeXml(str.slice(last));
    return out;
}

function waveDromIsPlainObject(p_val) {
    return typeof p_val === 'object' && p_val !== null && !Array.isArray(p_val);
}

function waveDromDefineProp(p_obj, p_key, p_val) {
    Object.defineProperty(p_obj, p_key, {
        value: p_val,
        writable: true,
        enumerable: true,
        configurable: true
    });
}

// Strict, zero-dependency JSON5 parser (recursive descent, no eval).
function parseJson5(p_text) {
    if (typeof p_text !== 'string') {
        throw new SyntaxError('WaveDrom input must be a string');
    }
    const src = p_text;
    const len = src.length;
    let pos = 0;

    function isWhitespace(ch) {
        return ch === ' ' || ch === '\t' || ch === '\n' || ch === '\r'
            || ch === '\v' || ch === '\f' || ch === '\u00A0' || ch === '\uFEFF'
            || ch === '\u2028' || ch === '\u2029'
            || (ch >= '\u2000' && ch <= '\u200A') || ch === '\u1680'
            || ch === '\u202F' || ch === '\u205F' || ch === '\u3000';
    }

    function isLineTerminator(ch) {
        return ch === '\n' || ch === '\r' || ch === '\u2028' || ch === '\u2029';
    }

    function isHexDigit(ch) {
        return (ch >= '0' && ch <= '9')
            || (ch >= 'a' && ch <= 'f')
            || (ch >= 'A' && ch <= 'F');
    }

    function skipSpaceAndComments() {
        while (pos < len) {
            const ch = src[pos];
            if (isWhitespace(ch)) {
                pos++;
                continue;
            }
            if (ch === '/' && pos + 1 < len) {
                const next = src[pos + 1];
                if (next === '/') {
                    pos += 2;
                    while (pos < len && !isLineTerminator(src[pos])) {
                        pos++;
                    }
                    continue;
                }
                if (next === '*') {
                    pos += 2;
                    let closed = false;
                    while (pos + 1 < len) {
                        if (src[pos] === '*' && src[pos + 1] === '/') {
                            pos += 2;
                            closed = true;
                            break;
                        }
                        pos++;
                    }
                    if (!closed) {
                        throw new SyntaxError('Unterminated block comment in WaveDrom JSON5');
                    }
                    continue;
                }
            }
            break;
        }
    }

    function readHexEscape(p_count) {
        if (pos + p_count > len) {
            throw new SyntaxError('Incomplete hex escape in WaveDrom JSON5');
        }
        let hex = '';
        for (let i = 0; i < p_count; ++i) {
            const ch = src[pos++];
            if (!isHexDigit(ch)) {
                throw new SyntaxError('Invalid hex escape in WaveDrom JSON5');
            }
            hex += ch;
        }
        return String.fromCharCode(parseInt(hex, 16));
    }

    function parseString() {
        const quote = src[pos++];
        let result = '';
        while (pos < len) {
            const ch = src[pos++];
            if (ch === quote) {
                return result;
            }
            if (ch === '\\') {
                if (pos >= len) {
                    throw new SyntaxError('Unterminated escape sequence in WaveDrom JSON5');
                }
                const esc = src[pos++];
                switch (esc) {
                    case "'": result += "'"; break;
                    case '"': result += '"'; break;
                    case '\\': result += '\\'; break;
                    case 'b': result += '\b'; break;
                    case 'f': result += '\f'; break;
                    case 'n': result += '\n'; break;
                    case 'r': result += '\r'; break;
                    case 't': result += '\t'; break;
                    case 'v': result += '\v'; break;
                    case '0':
                        if (pos < len && src[pos] >= '0' && src[pos] <= '9') {
                            throw new SyntaxError('Invalid octal escape in WaveDrom JSON5');
                        }
                        result += '\0';
                        break;
                    case 'x': result += readHexEscape(2); break;
                    case 'u': result += readHexEscape(4); break;
                    case '\r':
                        if (pos < len && src[pos] === '\n') {
                            pos++;
                        }
                        break;
                    case '\n':
                    case '\u2028':
                    case '\u2029':
                        break;
                    default:
                        if (esc >= '1' && esc <= '9') {
                            throw new SyntaxError('Invalid numeric escape in WaveDrom JSON5');
                        }
                        result += esc;
                        break;
                }
                continue;
            }
            if (ch === '\n' || ch === '\r') {
                throw new SyntaxError('Unescaped line terminator in WaveDrom JSON5 string');
            }
            result += ch;
        }
        throw new SyntaxError('Unterminated string in WaveDrom JSON5');
    }

    function parseIdentifier() {
        let result = '';
        let first = true;
        while (pos < len) {
            let ch;
            if (src[pos] === '\\' && pos + 1 < len && src[pos + 1] === 'u') {
                pos += 2;
                ch = readHexEscape(4);
            } else {
                const cp = src.codePointAt(pos);
                ch = String.fromCodePoint(cp);
                const valid = first ? WAVEDROM_ID_START_RE.test(ch) : WAVEDROM_ID_PART_RE.test(ch);
                if (!valid) {
                    break;
                }
                pos += ch.length;
            }
            if (first && !WAVEDROM_ID_START_RE.test(ch)) {
                throw new SyntaxError('Invalid identifier start in WaveDrom JSON5');
            }
            if (!first && !WAVEDROM_ID_PART_RE.test(ch)) {
                throw new SyntaxError('Invalid identifier character in WaveDrom JSON5');
            }
            result += ch;
            first = false;
        }
        if (!result) {
            throw new SyntaxError('Expected identifier in WaveDrom JSON5 at position ' + pos);
        }
        return result;
    }

    function parseNumber() {
        const start = pos;
        let sign = 1;
        if (src[pos] === '+') {
            pos++;
        } else if (src[pos] === '-') {
            sign = -1;
            pos++;
        }
        if (src.startsWith('Infinity', pos)) {
            pos += 8;
            return sign * Infinity;
        }
        if (src.startsWith('NaN', pos)) {
            pos += 3;
            return NaN;
        }
        if (src[pos] === '0' && pos + 1 < len && (src[pos + 1] === 'x' || src[pos + 1] === 'X')) {
            pos += 2;
            const hexStart = pos;
            while (pos < len && isHexDigit(src[pos])) {
                pos++;
            }
            if (pos === hexStart) {
                throw new SyntaxError('Invalid hex number in WaveDrom JSON5');
            }
            return sign * parseInt(src.slice(hexStart, pos), 16);
        }
        let hasDigits = false;
        while (pos < len && src[pos] >= '0' && src[pos] <= '9') {
            hasDigits = true;
            pos++;
        }
        if (pos < len && src[pos] === '.') {
            pos++;
            while (pos < len && src[pos] >= '0' && src[pos] <= '9') {
                hasDigits = true;
                pos++;
            }
        }
        if (!hasDigits) {
            throw new SyntaxError('Invalid number in WaveDrom JSON5 at position ' + start);
        }
        if (pos < len && (src[pos] === 'e' || src[pos] === 'E')) {
            pos++;
            if (pos < len && (src[pos] === '+' || src[pos] === '-')) {
                pos++;
            }
            const expStart = pos;
            while (pos < len && src[pos] >= '0' && src[pos] <= '9') {
                pos++;
            }
            if (pos === expStart) {
                throw new SyntaxError('Invalid exponent in WaveDrom JSON5');
            }
        }
        const num = Number(src.slice(start, pos));
        if (Number.isNaN(num)) {
            throw new SyntaxError('Invalid number in WaveDrom JSON5');
        }
        return num;
    }

    function parseObject(p_depth) {
        if (p_depth > WAVEDROM_MAX_DEPTH) {
            throw new RangeError('WaveDrom JSON5 nesting depth exceeded');
        }
        pos++; // '{'
        const obj = {};
        skipSpaceAndComments();
        while (pos < len && src[pos] !== '}') {
            let key;
            if (src[pos] === '"' || src[pos] === "'") {
                key = parseString();
            } else {
                key = parseIdentifier();
            }
            skipSpaceAndComments();
            if (pos >= len || src[pos] !== ':') {
                throw new SyntaxError('Expected ":" after property key in WaveDrom JSON5');
            }
            pos++;
            const val = parseValue(p_depth + 1);
            waveDromDefineProp(obj, key, val);
            skipSpaceAndComments();
            if (pos < len && src[pos] === ',') {
                pos++;
                skipSpaceAndComments();
            } else if (pos < len && src[pos] === '}') {
                break;
            } else {
                throw new SyntaxError('Expected "," or "}" in WaveDrom JSON5 object');
            }
        }
        if (pos >= len || src[pos] !== '}') {
            throw new SyntaxError('Unterminated object in WaveDrom JSON5');
        }
        pos++; // '}'
        return obj;
    }

    function parseArray(p_depth) {
        if (p_depth > WAVEDROM_MAX_DEPTH) {
            throw new RangeError('WaveDrom JSON5 nesting depth exceeded');
        }
        pos++; // '['
        const arr = [];
        skipSpaceAndComments();
        while (pos < len && src[pos] !== ']') {
            arr.push(parseValue(p_depth + 1));
            skipSpaceAndComments();
            if (pos < len && src[pos] === ',') {
                pos++;
                skipSpaceAndComments();
            } else if (pos < len && src[pos] === ']') {
                break;
            } else {
                throw new SyntaxError('Expected "," or "]" in WaveDrom JSON5 array');
            }
        }
        if (pos >= len || src[pos] !== ']') {
            throw new SyntaxError('Unterminated array in WaveDrom JSON5');
        }
        pos++; // ']'
        return arr;
    }

    function parseValue(p_depth) {
        skipSpaceAndComments();
        if (pos >= len) {
            throw new SyntaxError('Unexpected end of WaveDrom JSON5 input');
        }
        const ch = src[pos];
        if (ch === '{') {
            return parseObject(p_depth);
        }
        if (ch === '[') {
            return parseArray(p_depth);
        }
        if (ch === '"' || ch === "'") {
            return parseString();
        }
        if (ch === '-' || ch === '+' || ch === '.' || (ch >= '0' && ch <= '9')) {
            return parseNumber();
        }
        if (src.startsWith('true', pos)
            && (pos + 4 >= len || !WAVEDROM_ID_PART_RE.test(src[pos + 4]))) {
            pos += 4;
            return true;
        }
        if (src.startsWith('false', pos)
            && (pos + 5 >= len || !WAVEDROM_ID_PART_RE.test(src[pos + 5]))) {
            pos += 5;
            return false;
        }
        if (src.startsWith('null', pos)
            && (pos + 4 >= len || !WAVEDROM_ID_PART_RE.test(src[pos + 4]))) {
            pos += 4;
            return null;
        }
        if (src.startsWith('Infinity', pos)
            && (pos + 8 >= len || !WAVEDROM_ID_PART_RE.test(src[pos + 8]))) {
            pos += 8;
            return Infinity;
        }
        if (src.startsWith('NaN', pos)
            && (pos + 3 >= len || !WAVEDROM_ID_PART_RE.test(src[pos + 3]))) {
            pos += 3;
            return NaN;
        }
        throw new SyntaxError('Unexpected token in WaveDrom JSON5 at position ' + pos);
    }

    const value = parseValue(0);
    skipSpaceAndComments();
    if (pos !== len) {
        throw new SyntaxError('Unexpected trailing content in WaveDrom JSON5 at position ' + pos);
    }
    return value;
}

function waveDromRequireFiniteNumber(p_val, p_min, p_max, p_name) {
    if (typeof p_val !== 'number' || !Number.isFinite(p_val) || p_val < p_min || p_val > p_max) {
        throw new RangeError('Invalid WaveDrom ' + p_name);
    }
    return p_val;
}

function waveDromRequireInt(p_val, p_min, p_max, p_name) {
    const num = waveDromRequireFiniteNumber(p_val, p_min, p_max, p_name);
    const intVal = Math.trunc(num);
    if (intVal < p_min || intVal > p_max) {
        throw new RangeError('Invalid WaveDrom ' + p_name);
    }
    return intVal;
}

function sanitizeTspanJsonMl(p_node, p_depth = 0) {
    if (p_depth > 32) {
        throw new RangeError('WaveDrom tspan nesting depth exceeded');
    }
    if (typeof p_node === 'string') {
        return waveDromEscapeXml(p_node);
    }
    if (typeof p_node === 'number' && Number.isFinite(p_node)) {
        return String(p_node);
    }
    if (!Array.isArray(p_node) || p_node.length === 0 || p_node[0] !== 'tspan') {
        return '';
    }
    const out = ['tspan'];
    let startIdx = 1;
    if (p_node.length > 1 && waveDromIsPlainObject(p_node[1])) {
        const safeAttrs = {};
        for (const [k, v] of Object.entries(p_node[1])) {
            if (!WAVEDROM_SAFE_TSPAN_ATTRS.has(k)) {
                continue;
            }
            if (typeof v !== 'string' && !(typeof v === 'number' && Number.isFinite(v))) {
                continue;
            }
            const strVal = String(v);
            if (/url\s*\(/i.test(strVal)) {
                continue;
            }
            waveDromDefineProp(safeAttrs, k, waveDromEscapeXml(strVal));
        }
        out.push(safeAttrs);
        startIdx = 2;
    }
    for (let i = startIdx; i < p_node.length; ++i) {
        out.push(sanitizeTspanJsonMl(p_node[i], p_depth + 1));
    }
    return out;
}

function sanitizeWaveTextSlot(p_val) {
    if (typeof p_val === 'string') {
        return waveDromEscapeTspanText(p_val);
    }
    if (typeof p_val === 'number' && Number.isFinite(p_val)) {
        return String(p_val);
    }
    if (Array.isArray(p_val)) {
        return sanitizeTspanJsonMl(p_val, 0);
    }
    return '';
}

function sanitizeRegTextSlot(p_val) {
    if (typeof p_val === 'number' && Number.isFinite(p_val)) {
        return p_val;
    }
    return sanitizeWaveTextSlot(p_val);
}

function sanitizeWaveConfig(p_cfg) {
    if (!waveDromIsPlainObject(p_cfg)) {
        throw new TypeError('WaveDrom config must be an object');
    }
    const out = {};
    if (p_cfg.hscale !== undefined) {
        waveDromDefineProp(out, 'hscale', waveDromRequireFiniteNumber(p_cfg.hscale, 0.1, 16, 'config.hscale'));
    }
    if (p_cfg.bits !== undefined) {
        waveDromDefineProp(out, 'bits', waveDromRequireInt(p_cfg.bits, 1, 1024, 'config.bits'));
    }
    if (p_cfg.lanes !== undefined) {
        waveDromDefineProp(out, 'lanes', waveDromRequireInt(p_cfg.lanes, 1, 256, 'config.lanes'));
    }
    if (p_cfg.hspace !== undefined) {
        waveDromDefineProp(out, 'hspace', waveDromRequireFiniteNumber(p_cfg.hspace, 1, 10000, 'config.hspace'));
    }
    if (p_cfg.vspace !== undefined) {
        waveDromDefineProp(out, 'vspace', waveDromRequireFiniteNumber(p_cfg.vspace, 1, 10000, 'config.vspace'));
    }
    if (p_cfg.fontsize !== undefined) {
        waveDromDefineProp(out, 'fontsize', waveDromRequireFiniteNumber(p_cfg.fontsize, 1, 200, 'config.fontsize'));
    }
    for (const boolKey of ['compact', 'flip', 'uneven', 'bigendian', 'marks']) {
        if (p_cfg[boolKey] !== undefined) {
            waveDromDefineProp(out, boolKey, Boolean(p_cfg[boolKey]));
        }
    }
    if (p_cfg.hbounds !== undefined) {
        if (!Array.isArray(p_cfg.hbounds) || p_cfg.hbounds.length !== 2) {
            throw new TypeError('WaveDrom config.hbounds must be a 2-element array');
        }
        const lo = waveDromRequireFiniteNumber(p_cfg.hbounds[0], -10000, 10000, 'config.hbounds[0]');
        const hi = waveDromRequireFiniteNumber(p_cfg.hbounds[1], -10000, 10000, 'config.hbounds[1]');
        if (lo > hi || (hi - lo) > 4096) {
            throw new RangeError('Invalid WaveDrom config.hbounds range');
        }
        waveDromDefineProp(out, 'hbounds', [lo, hi]);
    }
    for (const strKey of ['skin', 'fontfamily', 'fontweight']) {
        if (typeof p_cfg[strKey] === 'string') {
            waveDromDefineProp(out, strKey, waveDromEscapeXml(p_cfg[strKey]));
        }
    }
    if (waveDromIsPlainObject(p_cfg.label)) {
        const safeLabel = {};
        for (const key of ['left', 'right']) {
            if (typeof p_cfg.label[key] === 'string'
                || (typeof p_cfg.label[key] === 'number' && Number.isFinite(p_cfg.label[key]))) {
                waveDromDefineProp(safeLabel, key, waveDromEscapeXml(p_cfg.label[key]));
            }
        }
        waveDromDefineProp(out, 'label', safeLabel);
    }
    return out;
}

function sanitizeHeadOrFoot(p_hf, p_name) {
    if (!waveDromIsPlainObject(p_hf)) {
        throw new TypeError('WaveDrom ' + p_name + ' must be an object');
    }
    const out = {};
    if (p_hf.text !== undefined) {
        waveDromDefineProp(out, 'text', sanitizeWaveTextSlot(p_hf.text));
    }
    for (const key of ['tick', 'tock']) {
        if (p_hf[key] !== undefined) {
            if (typeof p_hf[key] === 'number') {
                waveDromDefineProp(out, key, waveDromRequireFiniteNumber(p_hf[key], -1e6, 1e6, p_name + '.' + key));
            } else if (typeof p_hf[key] === 'string') {
                waveDromDefineProp(out, key, waveDromEscapeXml(p_hf[key]));
            } else {
                throw new TypeError('Invalid WaveDrom ' + p_name + '.' + key);
            }
        }
    }
    if (p_hf.every !== undefined) {
        waveDromDefineProp(out, 'every', waveDromRequireInt(p_hf.every, 1, 1024, p_name + '.every'));
    }
    return out;
}

function sanitizeWaveSignalList(p_list, p_hscale, p_budget, p_depth = 0) {
    if (p_depth > 32) {
        throw new RangeError('WaveDrom signal nesting depth exceeded');
    }
    if (!Array.isArray(p_list)) {
        throw new TypeError('WaveDrom signal must be an array');
    }
    const out = [];
    for (const entry of p_list) {
        if (Array.isArray(entry)) {
            if (entry.length === 0) {
                continue;
            }
            const group = [sanitizeWaveTextSlot(entry[0])];
            const children = sanitizeWaveSignalList(entry.slice(1), p_hscale, p_budget, p_depth + 1);
            for (const child of children) {
                group.push(child);
            }
            out.push(group);
            continue;
        }
        if (!waveDromIsPlainObject(entry)) {
            continue;
        }
        p_budget.signals += 1;
        if (p_budget.signals > WAVEDROM_MAX_SIGNALS) {
            throw new RangeError('WaveDrom signal count limit exceeded');
        }
        const sig = {};
        if (entry.name !== undefined) {
            waveDromDefineProp(sig, 'name', sanitizeWaveTextSlot(entry.name));
        }
        let period = 1;
        if (entry.period !== undefined) {
            period = waveDromRequireFiniteNumber(entry.period, 0.05, 16, 'signal.period');
            waveDromDefineProp(sig, 'period', period);
        }
        if (entry.phase !== undefined) {
            waveDromDefineProp(sig, 'phase', waveDromRequireFiniteNumber(entry.phase, -64, 64, 'signal.phase'));
        }
        if (entry.wave !== undefined) {
            if (typeof entry.wave !== 'string' || !WAVEDROM_WAVE_RE.test(entry.wave)) {
                throw new TypeError('Invalid WaveDrom signal.wave');
            }
            const expanded = Math.ceil(entry.wave.length * Math.max(1, period) * Math.max(1, p_hscale));
            p_budget.expandedTicks += expanded;
            if (p_budget.expandedTicks > WAVEDROM_MAX_EXPANDED_TICKS) {
                throw new RangeError('WaveDrom expanded diagram size limit exceeded');
            }
            waveDromDefineProp(sig, 'wave', entry.wave);
        }
        if (entry.data !== undefined) {
            if (typeof entry.data === 'string') {
                waveDromDefineProp(sig, 'data', waveDromEscapeTspanText(entry.data));
            } else if (Array.isArray(entry.data)) {
                waveDromDefineProp(sig, 'data', entry.data.map((d) => sanitizeWaveTextSlot(d)));
            }
        }
        if (entry.node !== undefined) {
            if (typeof entry.node !== 'string') {
                throw new TypeError('Invalid WaveDrom signal.node');
            }
            waveDromDefineProp(sig, 'node', waveDromEscapeXml(entry.node));
        }
        if (entry.async !== undefined) {
            if (typeof entry.async === 'number' && Number.isFinite(entry.async)) {
                waveDromDefineProp(sig, 'async', entry.async);
            } else if (Array.isArray(entry.async)) {
                waveDromDefineProp(sig, 'async', entry.async.map(
                    (n) => waveDromRequireFiniteNumber(n, -1e6, 1e6, 'signal.async')));
            }
        }
        out.push(sig);
    }
    return out;
}

function sanitizeAssignExpr(p_expr, p_depth = 0) {
    if (p_depth > 32) {
        throw new RangeError('WaveDrom assign nesting depth exceeded');
    }
    if (typeof p_expr === 'string') {
        return waveDromEscapeXml(p_expr);
    }
    if (typeof p_expr === 'number' && Number.isFinite(p_expr)) {
        return String(p_expr);
    }
    if (!Array.isArray(p_expr) || p_expr.length === 0 || typeof p_expr[0] !== 'string') {
        throw new TypeError('Invalid WaveDrom assign expression');
    }
    const op = WAVEDROM_ASSIGN_OPERATORS.has(p_expr[0]) ? p_expr[0] : waveDromEscapeXml(p_expr[0]);
    const out = [op];
    for (let i = 1; i < p_expr.length; ++i) {
        out.push(sanitizeAssignExpr(p_expr[i], p_depth + 1));
    }
    return out;
}

function sanitizeAssignList(p_list) {
    if (!Array.isArray(p_list)) {
        throw new TypeError('WaveDrom assign must be an array');
    }
    const out = [];
    for (const item of p_list) {
        if (!Array.isArray(item) || item.length < 2 || typeof item[0] !== 'string') {
            throw new TypeError('Invalid WaveDrom assign entry');
        }
        const entry = [waveDromEscapeXml(item[0])];
        for (let i = 1; i < item.length; ++i) {
            entry.push(sanitizeAssignExpr(item[i], 0));
        }
        out.push(entry);
    }
    return out;
}

function sanitizeRegList(p_list, p_cfg) {
    if (!Array.isArray(p_list)) {
        throw new TypeError('WaveDrom reg must be an array');
    }
    const out = [];
    let totalBits = 0;
    for (const item of p_list) {
        if (!waveDromIsPlainObject(item)) {
            throw new TypeError('WaveDrom reg entry must be an object');
        }
        const reg = {};
        const bits = waveDromRequireInt(item.bits, 1, 1024, 'reg.bits');
        totalBits += bits;
        if (totalBits > 1024) {
            throw new RangeError('WaveDrom reg total bits limit exceeded');
        }
        waveDromDefineProp(reg, 'bits', bits);
        if (item.name !== undefined) {
            waveDromDefineProp(reg, 'name', sanitizeRegTextSlot(item.name));
        }
        if (item.attr !== undefined) {
            if (Array.isArray(item.attr)) {
                waveDromDefineProp(reg, 'attr', item.attr.map((a) => sanitizeRegTextSlot(a)));
            } else {
                waveDromDefineProp(reg, 'attr', sanitizeRegTextSlot(item.attr));
            }
        }
        if (item.type !== undefined) {
            if (typeof item.type === 'number') {
                waveDromDefineProp(reg, 'type', waveDromRequireFiniteNumber(item.type, 0, 15, 'reg.type'));
            } else if (typeof item.type === 'string') {
                waveDromDefineProp(reg, 'type', waveDromEscapeXml(item.type));
            }
        }
        if (item.rotate !== undefined) {
            waveDromDefineProp(reg, 'rotate', waveDromRequireFiniteNumber(item.rotate, -360, 360, 'reg.rotate'));
        }
        out.push(reg);
    }
    // Module 35 defaults bits to 32 when omitted or <= 4, then computes mod = 0 | (bits / lanes)
    // and loops with --i; mod === 0 never terminates.
    const rawBits = (p_cfg && p_cfg.bits !== undefined) ? p_cfg.bits : 32;
    const effectiveBits = rawBits > 4 ? Math.trunc(rawBits) : 32;
    const effectiveLanes = (p_cfg && p_cfg.lanes !== undefined) ? p_cfg.lanes : 1;
    if (effectiveBits < 1 || Math.trunc(effectiveBits / effectiveLanes) < 1) {
        throw new RangeError('WaveDrom reg lanes exceeds effective bits');
    }
    return out;
}

function sanitizeEdgeList(p_list) {
    if (!Array.isArray(p_list)) {
        throw new TypeError('WaveDrom edge must be an array');
    }
    const out = [];
    for (const item of p_list) {
        if (typeof item !== 'string') {
            throw new TypeError('WaveDrom edge entry must be a string');
        }
        const trimmed = item.trim();
        if (!trimmed) {
            continue;
        }
        const spaceIdx = trimmed.search(/\s/);
        const arrow = spaceIdx === -1 ? trimmed : trimmed.slice(0, spaceIdx);
        if (!WAVEDROM_EDGE_ARROW_RE.test(arrow)) {
            throw new TypeError('Invalid WaveDrom edge arrow');
        }
        if (spaceIdx === -1) {
            out.push(arrow);
        } else {
            const label = trimmed.slice(spaceIdx + 1);
            out.push(arrow + ' ' + waveDromEscapeTspanText(label));
        }
    }
    return out;
}

class WaveDromRenderer extends GraphRenderer {
    constructor() {
        super();

        this.name = 'wavedrom';

        this.graphDivClass = 'vx-wavedrom-graph';

        this.extraScripts = [this.scriptFolderPath + '/wavedrom/theme-default.js',
                             this.scriptFolderPath + '/wavedrom/wavedrom.min.js'];

        this.langs = ['wavedrom', 'wave'];

        // Fully synchronous and in-page. See GraphRenderer.concurrencyLimit.
        this.concurrencyLimit = 8;
    }

    static parseWaveJson(p_text) {
        const parsed = parseJson5(p_text);
        if (!waveDromIsPlainObject(parsed)) {
            throw new TypeError('WaveDrom root must be an object');
        }
        return parsed;
    }

    static sanitizeWaveJson(p_obj) {
        if (!waveDromIsPlainObject(p_obj)) {
            throw new TypeError('WaveDrom root must be an object');
        }
        const out = {};
        let cfg = null;
        if (p_obj.config !== undefined) {
            cfg = sanitizeWaveConfig(p_obj.config);
            waveDromDefineProp(out, 'config', cfg);
        }
        const hscale = (cfg && cfg.hscale !== undefined) ? cfg.hscale : 1;
        if (p_obj.signal !== undefined) {
            const budget = { signals: 0, expandedTicks: 0 };
            waveDromDefineProp(out, 'signal', sanitizeWaveSignalList(p_obj.signal, hscale, budget, 0));
        }
        if (p_obj.assign !== undefined) {
            waveDromDefineProp(out, 'assign', sanitizeAssignList(p_obj.assign));
        }
        if (p_obj.reg !== undefined) {
            waveDromDefineProp(out, 'reg', sanitizeRegList(p_obj.reg, cfg));
        }
        if (p_obj.head !== undefined) {
            waveDromDefineProp(out, 'head', sanitizeHeadOrFoot(p_obj.head, 'head'));
        }
        if (p_obj.foot !== undefined) {
            waveDromDefineProp(out, 'foot', sanitizeHeadOrFoot(p_obj.foot, 'foot'));
        }
        if (p_obj.edge !== undefined) {
            waveDromDefineProp(out, 'edge', sanitizeEdgeList(p_obj.edge));
        }
        return out;
    }

    static parseAndSanitize(p_text) {
        return WaveDromRenderer.sanitizeWaveJson(WaveDromRenderer.parseWaveJson(p_text));
    }

    static sanitizeRenderedSvg(p_svg) {
        if (!p_svg) {
            return;
        }
        if (window.vxOptions.protectedView || window.vxOptions.strictDocument) {
            DocumentRenderer.sanitizeProtectedSvg(p_svg);
        } else if (window.vxOptions.protectFromXss) {
            DocumentRenderer.sanitizeDiagramSvg(p_svg);
        }
    }

    initializeRenderer() {
        if (typeof WaveDrom === 'undefined'
            || typeof WaveDrom.RenderWaveForm !== 'function'
            || typeof WaveSkin === 'undefined'
            || !Array.isArray(WaveSkin.default)) {
            throw new Error('WaveDrom library is not available');
        }
    }

    // Render @p_node as WaveDrom graph.
    // Return true on success.
    renderOne(p_node, p_idx) {
        const generation = this.passGeneration;
        // Create a div container.
        let graphDiv = document.createElement('div');
        graphDiv.id = 'vx-wavedrom-graph-' + p_idx + '-0';
        graphDiv.classList.add(this.graphDivClass);

        Utils.checkSourceLine(p_node, graphDiv);

        Utils.replaceNodeWithPreCheck(p_node, graphDiv);

        try {
            const source = WaveDromRenderer.parseAndSanitize(p_node.textContent);
            // Render each diagram with index 0 so WaveDrom emits its skin <style> before
            // sanitization captures computed styles, then renamespace IDs to keep defs unique.
            WaveDrom.RenderWaveForm(0, source, 'vx-wavedrom-graph-' + p_idx + '-');
            WaveDromRenderer.sanitizeRenderedSvg(graphDiv.firstElementChild);
            Utils.renamespaceSvgIds(graphDiv, '-vx' + p_idx);
            window.vxImageViewer.setupSVGToView(graphDiv.children[0], true);
        } catch (p_err) {
            console.error('failed to RenderWaveForm() for WaveDrom', p_err);
            this.finishRenderingOne(generation, p_idx);
            return false;
        }

        this.finishRenderingOne(generation, p_idx);
        return true;
    }

    // p_callback(graphDiv).
    renderText(p_container, p_text, p_idx, p_callback) {
        if (!this.initialize(() => {
                let graphDiv = this.renderTextInternal(p_container, p_text, p_idx);
                p_callback(graphDiv);
            }, () => p_callback(null))) {
            return;
        }

        let graphDiv = this.renderTextInternal(p_container, p_text, p_idx);
        p_callback(graphDiv);
    }

    // Render a graph from @p_text.
    // Will append a div to @p_container and return the div.
    renderTextInternal(p_container, p_text, p_idx) {
        // Create a div container.
        let graphDiv = document.createElement('div');
        graphDiv.id = 'vx-wavedrom-graph-stand-alone-' + p_idx + '0';

        p_container.appendChild(graphDiv);

        try {
            const source = WaveDromRenderer.parseAndSanitize(p_text);
            // Always use 0 as the index.
            WaveDrom.RenderWaveForm(0, source, 'vx-wavedrom-graph-stand-alone-' + p_idx);
        } catch (p_err) {
            console.error('failed to RenderWaveForm() for WaveDrom', p_err);
            p_container.removeChild(graphDiv);
            return null;
        }

        const svg = graphDiv.firstElementChild;
        WaveDromRenderer.sanitizeRenderedSvg(svg);
        if (svg && (window.vxOptions.strictDocument || window.vxOptions.protectedView)) {
            // WaveDrom skin IDs such as 000 and 0m1 are valid in Chromium, but
            // native passive SVG requires fragment names to start with a letter or _.
            const ids = new Map();
            for (const node of svg.querySelectorAll('defs [id]')) {
                if (/^\d/.test(node.id)) {
                    const id = 'vx-wave-' + node.id;
                    ids.set('#' + node.id, '#' + id);
                    node.id = id;
                }
            }
            // Change only references to renamed definitions, never paint colors like #000.
            for (const use of svg.querySelectorAll('use')) {
                for (const attr of use.attributes) {
                    if (attr.localName === 'href' && ids.has(attr.value)) {
                        attr.value = ids.get(attr.value);
                    }
                }
            }
        }
        return graphDiv;
    }
}

window.vxcore.registerWorker(new WaveDromRenderer());
