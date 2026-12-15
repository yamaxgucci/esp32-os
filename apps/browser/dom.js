/*
 * ArgonOS browser - the DOM a page's scripts see, over the natives in js.c
 * (`__dom`).  Compiled into the engine before the page's own scripts.
 *
 * Scope: what scripts that reveal, fetch or build content use - the node
 * tree, events, timers, fetch/XHR (GET), storage, IntersectionObserver.
 * Geometry is the browser's own layout in CSS px (one column, 465 wide), so
 * "is it on screen" is right and exact sizes are approximate.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
(function (G) {
'use strict';
const D = G.__dom;
delete G.__dom;

const LS = Symbol('listeners'), CL = Symbol('classList'), ST = Symbol('style'),
      DS = Symbol('dataset'), VAL = Symbol('value'), CHK = Symbol('checked'),
      AH = Symbol('attrHandlers'), WA = Symbol('writeAnchor'), TPL = Symbol('content');
const T0 = D.now();
const now = () => D.now();
const UA = 'Mozilla/5.0 (Linux; Android 10; ArgonOS) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Mobile Safari/537.36';

function report(err, where) {
    try {
        const m = err && err.stack ? (err.message + ' @ ' + String(err.stack).split('\n')[0]) : String(err);
        D.log('error' + (where ? ' in ' + where : '') + ': ' + m);
    } catch (e) { /* nothing more to say */ }
}

/* ---- events ------------------------------------------------------------- */

class Event {
    constructor(type, init) {
        init = init || {};
        this.type = String(type);
        this.bubbles = !!init.bubbles;
        this.cancelable = !!init.cancelable;
        this.composed = !!init.composed;
        this.defaultPrevented = false;
        this.target = null;
        this.currentTarget = null;
        this.eventPhase = 0;
        this.isTrusted = false;
        this.timeStamp = now() - T0;
        this._stop = false;
        this._stopNow = false;
        this._path = [];
    }
    preventDefault() { if (this.cancelable) this.defaultPrevented = true; }
    stopPropagation() { this._stop = true; }
    stopImmediatePropagation() { this._stop = this._stopNow = true; }
    composedPath() { return this._path.slice(); }
    initEvent(type, bubbles, cancelable) { this.type = String(type); this.bubbles = !!bubbles; this.cancelable = !!cancelable; }
    get returnValue() { return !this.defaultPrevented; }
    set returnValue(v) { if (!v) this.preventDefault(); }
    get srcElement() { return this.target; }
    get cancelBubble() { return this._stop; }
    set cancelBubble(v) { if (v) this._stop = true; }
}
Event.NONE = 0; Event.CAPTURING_PHASE = 1; Event.AT_TARGET = 2; Event.BUBBLING_PHASE = 3;

function eventClass(name, fields) {
    const C = class extends Event {
        constructor(type, init) {
            super(type, init);
            init = init || {};
            for (const k in fields) this[k] = init[k] !== undefined ? init[k] : fields[k];
        }
    };
    Object.defineProperty(C, 'name', {value: name});
    G[name] = C;
    return C;
}
G.Event = Event;
class CustomEvent extends Event {
    constructor(type, init) { super(type, init); this.detail = init && init.detail !== undefined ? init.detail : null; }
    initCustomEvent(t, b, c, d) { this.initEvent(t, b, c); this.detail = d; }
}
G.CustomEvent = CustomEvent;
eventClass('UIEvent', {view: null, detail: 0});
const MouseEvent = eventClass('MouseEvent', {view: null, detail: 1, screenX: 0, screenY: 0, clientX: 0, clientY: 0,
    pageX: 0, pageY: 0, button: 0, buttons: 0, ctrlKey: false, shiftKey: false, altKey: false, metaKey: false, relatedTarget: null});
eventClass('PointerEvent', {pointerId: 1, pointerType: 'mouse', clientX: 0, clientY: 0, button: 0, isPrimary: true});
eventClass('WheelEvent', {deltaX: 0, deltaY: 0, deltaZ: 0, deltaMode: 0});
eventClass('KeyboardEvent', {key: '', code: '', keyCode: 0, which: 0, ctrlKey: false, shiftKey: false, altKey: false, metaKey: false, repeat: false});
eventClass('FocusEvent', {relatedTarget: null});
eventClass('InputEvent', {data: null, inputType: ''});
const MessageEvent = eventClass('MessageEvent', {data: null, origin: '', source: null, ports: [], lastEventId: ''});
eventClass('ProgressEvent', {lengthComputable: false, loaded: 0, total: 0});
eventClass('ErrorEvent', {message: '', filename: '', lineno: 0, colno: 0, error: null});
eventClass('PopStateEvent', {state: null});
eventClass('HashChangeEvent', {oldURL: '', newURL: ''});
eventClass('PageTransitionEvent', {persisted: false});
eventClass('StorageEvent', {key: null, oldValue: null, newValue: null, url: '', storageArea: null});
eventClass('AnimationEvent', {animationName: '', elapsedTime: 0});
eventClass('TransitionEvent', {propertyName: '', elapsedTime: 0});
eventClass('SubmitEvent', {submitter: null});

class EventTarget {
    addEventListener(type, fn, opt) {
        if (!fn) return;
        const capture = typeof opt === 'boolean' ? opt : !!(opt && opt.capture);
        const once = !!(opt && typeof opt === 'object' && opt.once);
        const m = this[LS] || (this[LS] = Object.create(null));
        const l = m[type] || (m[type] = []);
        for (const e of l) if (e.fn === fn && e.capture === capture) return;
        l.push({fn, capture, once});
        if (opt && typeof opt === 'object' && opt.signal) {
            opt.signal.addEventListener('abort', () => this.removeEventListener(type, fn, opt));
        }
    }
    removeEventListener(type, fn, opt) {
        const capture = typeof opt === 'boolean' ? opt : !!(opt && opt.capture);
        const m = this[LS];
        if (!m || !m[type]) return;
        m[type] = m[type].filter(e => !(e.fn === fn && e.capture === capture));
    }
    dispatchEvent(ev) { return dispatch(this, ev); }
}
G.EventTarget = EventTarget;

function attrHandler(node, type) {
    if (node === G || typeof node.getAttribute !== 'function') return null;
    const code = D.getAttr(node, 'on' + type);
    if (code === null) return null;
    const cache = node[AH] || (node[AH] = Object.create(null));
    const c = cache[type];
    if (c && c.code === code) return c.fn;
    let fn = null;
    try { fn = new Function('event', code); } catch (e) { report(e, 'on' + type); }
    cache[type] = {code, fn};
    return fn;
}

function invoke(node, ev, phase) {
    ev.currentTarget = node;
    if (phase !== 1) {
        let h = node['on' + ev.type];
        if (typeof h !== 'function') h = attrHandler(node, ev.type);
        if (typeof h === 'function') {
            try { if (h.call(node, ev) === false) ev.preventDefault(); } catch (e) { report(e, 'on' + ev.type); }
            if (ev._stopNow) return;
        }
    }
    const m = node[LS];
    const l = m && m[ev.type];
    if (!l || !l.length) return;
    for (const e of l.slice()) {
        if (phase === 1 && !e.capture) continue;
        if (phase === 3 && e.capture) continue;
        if (e.once) node.removeEventListener(ev.type, e.fn, e.capture);
        try {
            if (typeof e.fn === 'function') e.fn.call(node, ev);
            else if (e.fn && typeof e.fn.handleEvent === 'function') e.fn.handleEvent(ev);
        } catch (err) { report(err, ev.type + ' listener'); }
        if (ev._stopNow) break;
    }
}

function eventParent(n) {
    if (n === G) return null;
    if (n === document) return G;
    if (n instanceof Node) return D.parent(n);
    return null;
}

function dispatch(target, ev) {
    if (!(ev instanceof Event)) throw new TypeError('dispatchEvent: not an Event');
    ev.target = target;
    ev._stop = ev._stopNow = false;
    const path = [];
    for (let n = target; n; n = eventParent(n)) path.push(n);
    ev._path = path;
    ev.eventPhase = 1;
    for (let i = path.length - 1; i > 0 && !ev._stop; i--) invoke(path[i], ev, 1);
    ev.eventPhase = 2;
    if (!ev._stop) invoke(target, ev, 2);
    if (ev.bubbles) {
        ev.eventPhase = 3;
        for (let i = 1; i < path.length && !ev._stop; i++) invoke(path[i], ev, 3);
    }
    ev.eventPhase = 0;
    ev.currentTarget = null;
    return !ev.defaultPrevented;
}

function fire(target, type, bubbles, Cls, init) {
    const ev = new (Cls || Event)(type, Object.assign({bubbles: !!bubbles, cancelable: true}, init || {}));
    return dispatch(target, ev);
}

class DOMException extends Error {
    constructor(message, name) { super(message); this.name = name || 'Error'; this.code = 0; }
}
G.DOMException = DOMException;

/* ---- collections --------------------------------------------------------- */

const NodeListProto = Object.create(Array.prototype);
NodeListProto.item = function (i) { return this[i] || null; };
const HTMLCollectionProto = Object.create(NodeListProto);
HTMLCollectionProto.namedItem = function (n) {
    for (const e of this) if (D.getAttr(e, 'id') === n || D.getAttr(e, 'name') === n) return e;
    return null;
};
function nodeList(a) { Object.setPrototypeOf(a, NodeListProto); return a; }
function collection(a) { Object.setPrototypeOf(a, HTMLCollectionProto); return a; }
G.NodeList = function NodeList() {}; G.NodeList.prototype = NodeListProto;
G.HTMLCollection = function HTMLCollection() {}; G.HTMLCollection.prototype = HTMLCollectionProto;

class DOMTokenList {
    constructor(el, attr) { this._el = el; this._attr = attr; }
    _get() { const v = D.getAttr(this._el, this._attr); return v ? v.split(/\s+/).filter(Boolean) : []; }
    _set(a) { D.setAttr(this._el, this._attr, a.join(' ')); }
    get length() { return this._get().length; }
    get value() { return D.getAttr(this._el, this._attr) || ''; }
    set value(v) { D.setAttr(this._el, this._attr, String(v)); }
    item(i) { return this._get()[i] || null; }
    contains(t) { return this._get().indexOf(String(t)) >= 0; }
    add(...t) { const a = this._get(); let ch = false; for (const x of t) if (a.indexOf(String(x)) < 0) { a.push(String(x)); ch = true; } if (ch) this._set(a); }
    remove(...t) { const a = this._get(); const b = a.filter(x => t.indexOf(x) < 0); if (b.length !== a.length) this._set(b); }
    toggle(t, force) {
        t = String(t);
        const has = this.contains(t);
        const want = force === undefined ? !has : !!force;
        if (want && !has) this.add(t); else if (!want && has) this.remove(t);
        return want;
    }
    replace(a, b) { const l = this._get(); const i = l.indexOf(a); if (i < 0) return false; l[i] = b; this._set(l); return true; }
    supports() { return true; }
    forEach(f, t) { this._get().forEach(f, t); }
    entries() { return this._get().entries(); }
    keys() { return this._get().keys(); }
    values() { return this._get().values(); }
    [Symbol.iterator]() { return this._get()[Symbol.iterator](); }
    toString() { return this.value; }
}
G.DOMTokenList = DOMTokenList;

/* ---- style --------------------------------------------------------------- */

const hyph = k => k === 'cssFloat' ? 'float' : k.replace(/^(webkit|moz|ms|o)(?=[A-Z])/, '-$1').replace(/[A-Z]/g, c => '-' + c.toLowerCase());

function parseStyle(s) {
    const m = new Map();
    if (!s) return m;
    for (const part of s.split(';')) {
        const i = part.indexOf(':');
        if (i <= 0) continue;
        const k = part.slice(0, i).trim().toLowerCase();
        const v = part.slice(i + 1).trim();
        if (k) m.set(k, v);
    }
    return m;
}
function writeStyle(el, m) {
    const parts = [];
    for (const [k, v] of m) parts.push(k + ': ' + v);
    D.setAttr(el, 'style', parts.join('; '));
}

function makeStyle(el) {
    const api = {
        getPropertyValue(n) { const v = parseStyle(D.getAttr(el, 'style')).get(String(n).toLowerCase()); return v === undefined ? '' : v.replace(/\s*!important$/, ''); },
        getPropertyPriority(n) { const v = parseStyle(D.getAttr(el, 'style')).get(String(n).toLowerCase()); return v && /!important$/.test(v) ? 'important' : ''; },
        setProperty(n, v, prio) {
            const m = parseStyle(D.getAttr(el, 'style'));
            n = String(n).toLowerCase();
            if (v === null || v === undefined || v === '') m.delete(n);
            else m.set(n, String(v) + (prio === 'important' ? ' !important' : ''));
            writeStyle(el, m);
        },
        removeProperty(n) {
            const m = parseStyle(D.getAttr(el, 'style'));
            n = String(n).toLowerCase();
            const o = m.get(n) || '';
            if (m.delete(n)) writeStyle(el, m);
            return o;
        },
        item(i) { return Array.from(parseStyle(D.getAttr(el, 'style')).keys())[i] || ''; },
    };
    return new Proxy(api, {
        get(t, k) {
            if (k in t) return t[k];
            if (typeof k !== 'string') return undefined;
            if (k === 'cssText') return D.getAttr(el, 'style') || '';
            if (k === 'length') return parseStyle(D.getAttr(el, 'style')).size;
            if (/^\d+$/.test(k)) return t.item(+k);
            return t.getPropertyValue(k.startsWith('--') ? k : hyph(k));
        },
        set(t, k, v) {
            if (typeof k !== 'string') return true;
            if (k === 'cssText') { D.setAttr(el, 'style', String(v)); return true; }
            t.setProperty(k.startsWith('--') ? k : hyph(k), v === null || v === undefined ? '' : String(v));
            return true;
        },
        has(t, k) { return typeof k === 'string'; },
    });
}

function makeDataset(el) {
    const attrOf = k => 'data-' + String(k).replace(/[A-Z]/g, c => '-' + c.toLowerCase());
    return new Proxy({}, {
        get(t, k) {
            if (typeof k !== 'string') return undefined;
            const v = D.getAttr(el, attrOf(k));
            return v === null ? undefined : v;
        },
        set(t, k, v) { if (typeof k === 'string') D.setAttr(el, attrOf(k), String(v)); return true; },
        has(t, k) { return typeof k === 'string' && D.getAttr(el, attrOf(k)) !== null; },
        deleteProperty(t, k) { if (typeof k === 'string') D.removeAttr(el, attrOf(k)); return true; },
        ownKeys() {
            const a = D.attrs(el), r = [];
            for (let i = 0; i < a.length; i += 2) {
                if (a[i].startsWith('data-')) r.push(a[i].slice(5).replace(/-([a-z])/g, (m, c) => c.toUpperCase()));
            }
            return r;
        },
        getOwnPropertyDescriptor(t, k) {
            const v = typeof k === 'string' ? D.getAttr(el, attrOf(k)) : null;
            return v === null ? undefined : {value: v, writable: true, enumerable: true, configurable: true};
        },
    });
}

/* ---- nodes --------------------------------------------------------------- */

function toNode(x) { return x instanceof Node ? x : D.createText(String(x)); }
function fragOf(nodes) {
    if (nodes.length === 1) return toNode(nodes[0]);
    const f = D.createFrag();
    for (const n of nodes) D.insert(f, toNode(n), null);
    return f;
}

function rectObj(x, y, w, h) {
    return {x, y, width: w, height: h, top: y, left: x, right: x + w, bottom: y + h, toJSON() { return this; }};
}

class Node extends EventTarget {
    get nodeType() { return D.kind(this); }
    get nodeName() {
        const k = D.kind(this);
        return k === 1 ? D.tag(this).toUpperCase() : k === 3 ? '#text' : k === 9 ? '#document' : '#document-fragment';
    }
    get parentNode() { return D.parent(this); }
    get parentElement() { const p = D.parent(this); return p && D.kind(p) === 1 ? p : null; }
    get firstChild() { return D.first(this); }
    get lastChild() { return D.last(this); }
    get nextSibling() { return D.next(this); }
    get previousSibling() { return D.prev(this); }
    get childNodes() { const a = []; for (let c = D.first(this); c; c = D.next(c)) a.push(c); return nodeList(a); }
    hasChildNodes() { return !!D.first(this); }
    get ownerDocument() { return D.kind(this) === 9 ? null : document; }
    get isConnected() { return D.connected(this); }
    get textContent() { const k = D.kind(this); return k === 9 ? null : k === 3 ? D.text(this) : D.textContent(this, false); }
    set textContent(v) { D.setText(this, v === null || v === undefined ? '' : String(v)); }
    get nodeValue() { return D.kind(this) === 3 ? D.text(this) : null; }
    set nodeValue(v) { if (D.kind(this) === 3) D.setText(this, String(v)); }
    appendChild(c) { D.insert(this, c, null); inserted(c); return c; }
    insertBefore(c, ref) { D.insert(this, c, ref || null); inserted(c); return c; }
    removeChild(c) {
        if (!c || D.parent(c) !== this) throw new DOMException('The node to be removed is not a child of this node.', 'NotFoundError');
        D.remove(c);
        return c;
    }
    replaceChild(n, o) { D.insert(this, n, o); D.remove(o); return o; }
    contains(o) { return !!o && D.contains(this, o); }
    cloneNode(deep) { return D.clone(this, !!deep); }
    getRootNode() { let n = this; for (let p; (p = D.parent(n));) n = p; return n; }
    isSameNode(o) { return this === o; }
    isEqualNode(o) { return !!o && D.html(this, true) === D.html(o, true); }
    compareDocumentPosition(o) {
        if (o === this) return 0;
        if (D.contains(this, o)) return 20;
        if (D.contains(o, this)) return 10;
        const order = n => { const a = []; for (; n; n = D.parent(n)) a.unshift(n); return a; };
        const a = order(this), b = order(o);
        if (a[0] !== b[0]) return 1;
        let i = 0;
        while (a[i] === b[i]) i++;
        for (let s = D.next(a[i]); s; s = D.next(s)) if (s === b[i]) return 4;
        return 2;
    }
    normalize() {}
    get baseURI() { return location.href; }
    lookupNamespaceURI() { return null; }
}
Object.assign(Node, {ELEMENT_NODE: 1, ATTRIBUTE_NODE: 2, TEXT_NODE: 3, CDATA_SECTION_NODE: 4, COMMENT_NODE: 8,
    DOCUMENT_NODE: 9, DOCUMENT_TYPE_NODE: 10, DOCUMENT_FRAGMENT_NODE: 11,
    DOCUMENT_POSITION_DISCONNECTED: 1, DOCUMENT_POSITION_PRECEDING: 2, DOCUMENT_POSITION_FOLLOWING: 4,
    DOCUMENT_POSITION_CONTAINS: 8, DOCUMENT_POSITION_CONTAINED_BY: 16});
G.Node = Node;

const parentNodeMixin = {
    get children() { const a = []; for (let c = D.first(this); c; c = D.next(c)) if (D.kind(c) === 1) a.push(c); return collection(a); },
    get firstElementChild() { for (let c = D.first(this); c; c = D.next(c)) if (D.kind(c) === 1) return c; return null; },
    get lastElementChild() { for (let c = D.last(this); c; c = D.prev(c)) if (D.kind(c) === 1) return c; return null; },
    get childElementCount() { let n = 0; for (let c = D.first(this); c; c = D.next(c)) if (D.kind(c) === 1) n++; return n; },
    append(...n) { if (n.length) { const f = fragOf(n); D.insert(this, f, null); for (const x of n) inserted(x); } },
    prepend(...n) { if (n.length) D.insert(this, fragOf(n), D.first(this)); },
    replaceChildren(...n) { while (D.first(this)) D.remove(D.first(this)); if (n.length) D.insert(this, fragOf(n), null); },
    querySelector(s) { return D.query(this, String(s), false); },
    querySelectorAll(s) { return nodeList(D.query(this, String(s), true)); },
    getElementsByTagName(t) { return collection(D.byTagClass(this, String(t), false)); },
    getElementsByTagNameNS(ns, t) { return collection(D.byTagClass(this, String(t), false)); },
    getElementsByClassName(c) { return collection(D.byTagClass(this, String(c), true)); },
};
const childNodeMixin = {
    get nextElementSibling() { for (let c = D.next(this); c; c = D.next(c)) if (D.kind(c) === 1) return c; return null; },
    get previousElementSibling() { for (let c = D.prev(this); c; c = D.prev(c)) if (D.kind(c) === 1) return c; return null; },
    before(...n) { const p = D.parent(this); if (p && n.length) D.insert(p, fragOf(n), this); },
    after(...n) { const p = D.parent(this); if (p && n.length) D.insert(p, fragOf(n), D.next(this)); },
    replaceWith(...n) { const p = D.parent(this); if (!p) return; if (n.length) D.insert(p, fragOf(n), this); D.remove(this); },
    remove() { D.remove(this); },
};
function mixin(C, m) {
    for (const k of Object.getOwnPropertyNames(m)) Object.defineProperty(C.prototype, k, Object.getOwnPropertyDescriptor(m, k));
}

class CharacterData extends Node {
    get data() { return D.text(this); }
    set data(v) { D.setText(this, String(v)); }
    get length() { return D.text(this).length; }
    appendData(s) { D.setText(this, D.text(this) + s); }
    substringData(o, c) { return D.text(this).substr(o, c); }
    insertData(o, s) { const t = D.text(this); D.setText(this, t.slice(0, o) + s + t.slice(o)); }
    deleteData(o, c) { const t = D.text(this); D.setText(this, t.slice(0, o) + t.slice(o + c)); }
    replaceData(o, c, s) { const t = D.text(this); D.setText(this, t.slice(0, o) + s + t.slice(o + c)); }
}
mixin(CharacterData, childNodeMixin);
class Text extends CharacterData {
    get wholeText() { return D.text(this); }
    splitText(o) { const t = D.text(this); D.setText(this, t.slice(0, o)); const n = D.createText(t.slice(o)); const p = D.parent(this); if (p) D.insert(p, n, D.next(this)); return n; }
}
class Comment extends CharacterData {}
G.CharacterData = CharacterData; G.Text = Text; G.Comment = Comment;

function insertAdj(el, pos, node) {
    const p = D.parent(el);
    switch (String(pos).toLowerCase()) {
    case 'beforebegin': if (p) D.insert(p, node, el); break;
    case 'afterbegin': D.insert(el, node, D.first(el)); break;
    case 'beforeend': D.insert(el, node, null); break;
    case 'afterend': if (p) D.insert(p, node, D.next(el)); break;
    default: throw new DOMException('bad position', 'SyntaxError');
    }
}

class Element extends Node {
    get tagName() { return D.tag(this).toUpperCase(); }
    get localName() { return D.tag(this); }
    get namespaceURI() { return 'http://www.w3.org/1999/xhtml'; }
    get prefix() { return null; }
    get id() { return D.getAttr(this, 'id') || ''; }
    set id(v) { D.setAttr(this, 'id', String(v)); }
    get className() { return D.getAttr(this, 'class') || ''; }
    set className(v) { D.setAttr(this, 'class', String(v)); }
    get classList() { return this[CL] || (this[CL] = new DOMTokenList(this, 'class')); }
    getAttribute(n) { return D.getAttr(this, String(n)); }
    getAttributeNS(ns, n) { return D.getAttr(this, String(n)); }
    setAttribute(n, v) { D.setAttr(this, String(n), String(v)); }
    setAttributeNS(ns, n, v) { D.setAttr(this, String(n).replace(/^.*:/, ''), String(v)); }
    removeAttribute(n) { D.removeAttr(this, String(n)); }
    removeAttributeNS(ns, n) { D.removeAttr(this, String(n)); }
    hasAttribute(n) { return D.getAttr(this, String(n)) !== null; }
    hasAttributeNS(ns, n) { return D.getAttr(this, String(n)) !== null; }
    hasAttributes() { return D.attrs(this).length > 0; }
    toggleAttribute(n, f) {
        const has = this.hasAttribute(n);
        const want = f === undefined ? !has : !!f;
        if (want && !has) D.setAttr(this, n, ''); else if (!want && has) D.removeAttr(this, n);
        return want;
    }
    getAttributeNames() { const a = D.attrs(this), r = []; for (let i = 0; i < a.length; i += 2) r.push(a[i]); return r; }
    get attributes() {
        const a = D.attrs(this), r = [];
        for (let i = 0; i < a.length; i += 2) {
            const at = {name: a[i], value: a[i + 1], nodeName: a[i], nodeValue: a[i + 1], localName: a[i], specified: true, expando: false};
            r.push(at);
            if (!(a[i] in r)) r[a[i]] = at;
        }
        r.getNamedItem = n => r.find(x => x.name === String(n).toLowerCase()) || null;
        r.item = i => r[i] || null;
        return r;
    }
    get innerHTML() { return D.html(this, false); }
    set innerHTML(v) { D.setHTML(this, v === null || v === undefined ? '' : String(v)); }
    get outerHTML() { return D.html(this, true); }
    set outerHTML(v) { const p = D.parent(this); if (!p) return; D.insert(p, D.parseFrag(String(v), false), this); D.remove(this); }
    get innerText() { return D.textContent(this, true); }
    set innerText(v) { this.textContent = v; }
    get outerText() { return this.innerText; }
    insertAdjacentHTML(pos, html) { insertAdj(this, pos, D.parseFrag(String(html), false)); }
    insertAdjacentElement(pos, el) { insertAdj(this, pos, el); return el; }
    insertAdjacentText(pos, t) { insertAdj(this, pos, D.createText(String(t))); }
    matches(s) { return D.matches(this, String(s)); }
    webkitMatchesSelector(s) { return D.matches(this, String(s)); }
    msMatchesSelector(s) { return D.matches(this, String(s)); }
    closest(s) { s = String(s); for (let n = this; n && D.kind(n) === 1; n = D.parent(n)) if (D.matches(n, s)) return n; return null; }
    getBoundingClientRect() {
        const r = D.rect(this);
        if (!r) return rectObj(0, 0, 0, 0);
        const v = D.view();
        return rectObj(r[0], r[1] - v[0], r[2], r[3]);
    }
    getClientRects() { const r = this.getBoundingClientRect(); return r.width || r.height ? [r] : []; }
    get offsetWidth() { const r = D.rect(this); return r ? r[2] : 0; }
    get offsetHeight() { const r = D.rect(this); return r ? r[3] : 0; }
    get offsetTop() { const r = D.rect(this); return r ? r[1] : 0; }
    get offsetLeft() { const r = D.rect(this); return r ? r[0] : 0; }
    get offsetParent() { return D.rect(this) ? document.body : null; }
    get clientWidth() { const r = D.rect(this); return r ? r[2] : 0; }
    get clientHeight() { const r = D.rect(this); return r ? r[3] : 0; }
    get clientTop() { return 0; }
    get clientLeft() { return 0; }
    get scrollWidth() { return this.clientWidth; }
    get scrollHeight() { return this.clientHeight; }
    get scrollTop() { return 0; }
    set scrollTop(v) {}
    get scrollLeft() { return 0; }
    set scrollLeft(v) {}
    scrollIntoView() { const r = D.rect(this); if (r) D.scrollTo(r[1]); }
    scrollTo() {}
    scrollBy() {}
    scroll() {}
    focus() {}
    blur() {}
    click() { fire(this, 'click', true, MouseEvent); }
    get style() { return this[ST] || (this[ST] = makeStyle(this)); }
    set style(v) { D.setAttr(this, 'style', String(v)); }
    get dataset() { return this[DS] || (this[DS] = makeDataset(this)); }
    get hidden() { return this.hasAttribute('hidden'); }
    set hidden(v) { if (v) D.setAttr(this, 'hidden', ''); else D.removeAttr(this, 'hidden'); }
    animate() { return {finished: Promise.resolve(), ready: Promise.resolve(), cancel() {}, play() {}, pause() {}, finish() {}, reverse() {}, onfinish: null, addEventListener() {}}; }
    getAnimations() { return []; }
    attachShadow() { return this; }
    get shadowRoot() { return null; }
    requestFullscreen() { return Promise.reject(new DOMException('no', 'NotAllowedError')); }
    setPointerCapture() {}
    releasePointerCapture() {}
    hasPointerCapture() { return false; }
    get isContentEditable() { return false; }
}
mixin(Element, parentNodeMixin);
mixin(Element, childNodeMixin);
G.Element = Element;

function reflect(C, prop, attr, kind) {
    attr = attr || prop.toLowerCase();
    let d;
    if (kind === 'bool') {
        d = {get() { return D.getAttr(this, attr) !== null; },
             set(v) { if (v) D.setAttr(this, attr, ''); else D.removeAttr(this, attr); }};
    } else if (kind === 'url') {
        d = {get() { const v = D.getAttr(this, attr); return v === null ? '' : (D.resolve(v) || v); },
             set(v) { D.setAttr(this, attr, String(v)); }};
    } else if (kind === 'int') {
        d = {get() { const v = parseInt(D.getAttr(this, attr), 10); return isNaN(v) ? 0 : v; },
             set(v) { D.setAttr(this, attr, String(v | 0)); }};
    } else {
        d = {get() { const v = D.getAttr(this, attr); return v === null ? '' : v; },
             set(v) { D.setAttr(this, attr, String(v)); }};
    }
    d.configurable = true;
    Object.defineProperty(C.prototype, prop, d);
}

class HTMLElement extends Element {}
reflect(HTMLElement, 'title');
reflect(HTMLElement, 'lang');
reflect(HTMLElement, 'dir');
reflect(HTMLElement, 'slot');
reflect(HTMLElement, 'accessKey', 'accesskey');
reflect(HTMLElement, 'draggable', 'draggable', 'bool');
reflect(HTMLElement, 'translate', 'translate', 'bool');
reflect(HTMLElement, 'inert', 'inert', 'bool');
reflect(HTMLElement, 'contentEditable', 'contenteditable');
Object.defineProperty(HTMLElement.prototype, 'tabIndex', {
    get() { const v = parseInt(D.getAttr(this, 'tabindex'), 10); return isNaN(v) ? -1 : v; },
    set(v) { D.setAttr(this, 'tabindex', String(v)); }, configurable: true});
G.HTMLElement = HTMLElement;

const byTag = Object.create(null);
function htmlClass(name, tags, props, Base) {
    const C = class extends (Base || HTMLElement) {};
    Object.defineProperty(C, 'name', {value: name});
    for (const p of props || []) reflect(C, p[0], p[1], p[2]);
    for (const t of tags) byTag[t] = C.prototype;
    G[name] = C;
    return C;
}

const A = htmlClass('HTMLAnchorElement', ['a'], [['href', 'href', 'url'], ['target'], ['rel'], ['download'], ['hreflang'], ['type'], ['ping'], ['referrerPolicy', 'referrerpolicy']]);
const urlParts = ['protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash', 'origin', 'username', 'password'];
for (const k of urlParts) {
    Object.defineProperty(A.prototype, k, {get() { try { return new URL(this.href)[k]; } catch (e) { return ''; } }, configurable: true});
}
Object.defineProperty(A.prototype, 'text', {get() { return this.textContent; }, set(v) { this.textContent = v; }, configurable: true});
htmlClass('HTMLAreaElement', ['area'], [['href', 'href', 'url'], ['alt'], ['target'], ['shape'], ['coords']]);
const IMG = htmlClass('HTMLImageElement', ['img'], [['alt'], ['srcset'], ['sizes'], ['crossOrigin', 'crossorigin'], ['useMap', 'usemap'],
    ['isMap', 'ismap', 'bool'], ['width', 'width', 'int'], ['height', 'height', 'int'], ['loading'], ['decoding'], ['referrerPolicy', 'referrerpolicy']]);
Object.defineProperty(IMG.prototype, 'src', {
    get() { const v = D.getAttr(this, 'src'); return v === null ? '' : (D.resolve(v) || v); },
    set(v) {
        D.setAttr(this, 'src', String(v));
        /* we never fetch pictures: say it arrived, for whoever waits on it */
        const el = this;
        setTimeout(() => fire(el, 'load', false), 0);
    }, configurable: true});
Object.defineProperties(IMG.prototype, {
    complete: {get() { return true; }, configurable: true},
    naturalWidth: {get() { return this.width || 0; }, configurable: true},
    naturalHeight: {get() { return this.height || 0; }, configurable: true},
    currentSrc: {get() { return this.src; }, configurable: true},
});
IMG.prototype.decode = function () { return Promise.resolve(); };
htmlClass('HTMLPictureElement', ['picture'], []);
htmlClass('HTMLSourceElement', ['source'], [['src', 'src', 'url'], ['srcset'], ['sizes'], ['media'], ['type']]);
const SCRIPT = htmlClass('HTMLScriptElement', ['script'], [['src', 'src', 'url'], ['type'], ['charset'], ['crossOrigin', 'crossorigin'],
    ['integrity'], ['noModule', 'nomodule', 'bool'], ['defer', 'defer', 'bool'], ['referrerPolicy', 'referrerpolicy'], ['nonce']]);
Object.defineProperty(SCRIPT.prototype, 'async', {get() { return this._async !== undefined ? this._async : D.getAttr(this, 'async') !== null; },
    set(v) { this._async = !!v; }, configurable: true});
Object.defineProperty(SCRIPT.prototype, 'text', {get() { return this.textContent; }, set(v) { this.textContent = v; }, configurable: true});
SCRIPT.supports = t => t === 'classic';
htmlClass('HTMLLinkElement', ['link'], [['href', 'href', 'url'], ['rel'], ['as'], ['media'], ['type'], ['crossOrigin', 'crossorigin'], ['hreflang'], ['sizes'], ['integrity']]);
Object.defineProperty(G.HTMLLinkElement.prototype, 'relList', {get() { return new DOMTokenList(this, 'rel'); }, configurable: true});
const STYLE = htmlClass('HTMLStyleElement', ['style'], [['media'], ['type']]);
Object.defineProperty(STYLE.prototype, 'sheet', {get() {
    const el = this;
    return {cssRules: [], rules: [], insertRule(r) { el.appendChild(D.createText(String(r))); return 0; }, deleteRule() {}};
}, configurable: true});
htmlClass('HTMLMetaElement', ['meta'], [['name'], ['content'], ['httpEquiv', 'http-equiv'], ['charset']]);
htmlClass('HTMLBaseElement', ['base'], [['href', 'href', 'url'], ['target']]);
htmlClass('HTMLTitleElement', ['title'], []);
Object.defineProperty(G.HTMLTitleElement.prototype, 'text', {get() { return this.textContent; }, set(v) { this.textContent = v; }, configurable: true});
const IFRAME = htmlClass('HTMLIFrameElement', ['iframe'], [['src', 'src', 'url'], ['name'], ['allow'], ['width'], ['height'], ['loading'], ['srcdoc'], ['sandbox']]);
/* a frame shows nothing here, but scripts talk to its window (resize
 * sensors, postMessage): a quiet stand-in */
const FW = Symbol('frameWindow');
class FrameWindow extends EventTarget {
    constructor(el) { super(); this.frameElement = el; this.document = detachedDocument(); this.onresize = null; this.onload = null; this.parent = G; this.top = G; this.location = {href: 'about:blank'}; }
    get innerWidth() { const r = D.rect(this.frameElement); return r ? r[2] : 0; }
    get innerHeight() { const r = D.rect(this.frameElement); return r ? r[3] : 0; }
    postMessage() {}
    getComputedStyle(e) { return G.getComputedStyle(e); }
}
Object.defineProperty(IFRAME.prototype, 'contentWindow', {get() { return this[FW] || (this[FW] = new FrameWindow(this)); }, configurable: true});
Object.defineProperty(IFRAME.prototype, 'contentDocument', {get() { return this.contentWindow.document; }, configurable: true});
/* window[name] for a named frame put into the page */
function inserted(n) {
    if (!(n instanceof Element) && !(n instanceof DocumentFragment)) return;
    const frames = D.kind(n) === 1 && D.tag(n) === 'iframe' ? [n] : (D.first(n) ? D.query(n, 'iframe[name]', true) : []);
    for (const f of frames) {
        const name = D.getAttr(f, 'name');
        if (name && !(name in G)) G[name] = f.contentWindow;
    }
}
const MEDIA = htmlClass('HTMLMediaElement', [], [['src', 'src', 'url'], ['autoplay', 'autoplay', 'bool'], ['loop', 'loop', 'bool'],
    ['muted', 'muted', 'bool'], ['controls', 'controls', 'bool'], ['preload'], ['poster', 'poster', 'url']]);
Object.assign(MEDIA.prototype, {play() { return Promise.reject(new DOMException('no media', 'NotSupportedError')); }, pause() {}, load() {},
    canPlayType() { return ''; }, paused: true, currentTime: 0, duration: NaN, volume: 1, readyState: 0, ended: false});
htmlClass('HTMLVideoElement', ['video'], [['width', 'width', 'int'], ['height', 'height', 'int'], ['playsInline', 'playsinline', 'bool']], MEDIA);
htmlClass('HTMLAudioElement', ['audio'], [], MEDIA);
const CANVAS = htmlClass('HTMLCanvasElement', ['canvas'], [['width', 'width', 'int'], ['height', 'height', 'int']]);
Object.assign(CANVAS.prototype, {getContext() { return null; }, toDataURL() { return 'data:,'; }, toBlob(cb) { setTimeout(() => cb(null), 0); }});
const TEMPLATE = htmlClass('HTMLTemplateElement', ['template'], []);
Object.defineProperty(TEMPLATE.prototype, 'content', {get() {
    /* the parser keeps a template's insides as text */
    if (!this[TPL]) this[TPL] = D.parseFrag(D.textContent(this, false), false);
    return this[TPL];
}, configurable: true});

function formValue(C, kind) {
    Object.defineProperty(C.prototype, 'value', {
        get() {
            if (this[VAL] !== undefined) return this[VAL];
            if (kind === 'textarea') return D.textContent(this, false);
            const v = D.getAttr(this, 'value');
            return v === null ? (kind === 'checkbox' ? 'on' : '') : v;
        },
        set(v) { this[VAL] = v === null || v === undefined ? '' : String(v); if (kind !== 'textarea') D.setAttr(this, 'value', this[VAL]); },
        configurable: true});
    Object.defineProperty(C.prototype, 'defaultValue', {get() { return D.getAttr(this, 'value') || ''; }, set(v) { D.setAttr(this, 'value', String(v)); }, configurable: true});
}
const formProps = [['name'], ['disabled', 'disabled', 'bool'], ['required', 'required', 'bool'], ['autofocus', 'autofocus', 'bool'], ['form']];
const INPUT = htmlClass('HTMLInputElement', ['input'], formProps.concat([['placeholder'], ['readOnly', 'readonly', 'bool'],
    ['multiple', 'multiple', 'bool'], ['min'], ['max'], ['step'], ['pattern'], ['autocomplete'], ['accept'], ['alt'], ['src', 'src', 'url'],
    ['maxLength', 'maxlength', 'int'], ['size', 'size', 'int'], ['inputMode', 'inputmode']]));
formValue(INPUT, 'input');
Object.defineProperty(INPUT.prototype, 'type', {get() { return (D.getAttr(this, 'type') || 'text').toLowerCase(); }, set(v) { D.setAttr(this, 'type', String(v)); }, configurable: true});
Object.defineProperty(INPUT.prototype, 'checked', {get() { return this[CHK] !== undefined ? this[CHK] : D.getAttr(this, 'checked') !== null; },
    set(v) { this[CHK] = !!v; if (v) D.setAttr(this, 'checked', ''); else D.removeAttr(this, 'checked'); }, configurable: true});
Object.assign(INPUT.prototype, {select() {}, setSelectionRange() {}, checkValidity() { return true; }, reportValidity() { return true; }, setCustomValidity() {}});
Object.defineProperty(INPUT.prototype, 'validity', {get() { return {valid: true}; }, configurable: true});
Object.defineProperty(INPUT.prototype, 'files', {get() { return []; }, configurable: true});
const TEXTAREA = htmlClass('HTMLTextAreaElement', ['textarea'], formProps.concat([['placeholder'], ['readOnly', 'readonly', 'bool'], ['rows', 'rows', 'int'], ['cols', 'cols', 'int']]));
formValue(TEXTAREA, 'textarea');
Object.assign(TEXTAREA.prototype, {select() {}, setSelectionRange() {}});
const BUTTON = htmlClass('HTMLButtonElement', ['button'], formProps.concat([['type']]));
formValue(BUTTON, 'button');
const OPTION = htmlClass('HTMLOptionElement', ['option'], [['disabled', 'disabled', 'bool'], ['label']]);
formValue(OPTION, 'option');
Object.defineProperty(OPTION.prototype, 'value', {get() { const v = D.getAttr(this, 'value'); return v === null ? this.textContent : v; }, set(v) { D.setAttr(this, 'value', String(v)); }, configurable: true});
Object.defineProperty(OPTION.prototype, 'text', {get() { return this.textContent; }, set(v) { this.textContent = v; }, configurable: true});
Object.defineProperty(OPTION.prototype, 'selected', {get() { return D.getAttr(this, 'selected') !== null; }, set(v) { if (v) D.setAttr(this, 'selected', ''); else D.removeAttr(this, 'selected'); }, configurable: true});
const SELECT = htmlClass('HTMLSelectElement', ['select'], formProps.concat([['multiple', 'multiple', 'bool'], ['size', 'size', 'int']]));
Object.defineProperties(SELECT.prototype, {
    options: {get() { return collection(D.query(this, 'option', true)); }, configurable: true},
    selectedIndex: {get() { const o = D.query(this, 'option', true); for (let i = 0; i < o.length; i++) if (o[i].selected) return i; return o.length ? 0 : -1; },
                    set(i) { const o = D.query(this, 'option', true); o.forEach((x, k) => { x.selected = k === i; }); }, configurable: true},
    value: {get() { const o = D.query(this, 'option', true); const i = this.selectedIndex; return i >= 0 ? o[i].value : ''; },
            set(v) { for (const x of D.query(this, 'option', true)) x.selected = x.value === String(v); }, configurable: true},
    length: {get() { return D.query(this, 'option', true).length; }, configurable: true},
});
SELECT.prototype.add = function (o) { this.appendChild(o); };
const FORM = htmlClass('HTMLFormElement', ['form'], [['action', 'action', 'url'], ['method'], ['target'], ['name'], ['enctype'], ['noValidate', 'novalidate', 'bool'], ['autocomplete']]);
Object.defineProperty(FORM.prototype, 'elements', {get() { return collection(D.query(this, 'input,select,textarea,button,fieldset', true)); }, configurable: true});
Object.defineProperty(FORM.prototype, 'length', {get() { return this.elements.length; }, configurable: true});
Object.assign(FORM.prototype, {
    submit() { D.log('form submit is not supported'); },
    requestSubmit() { fire(this, 'submit', true, G.SubmitEvent); },
    reset() {}, checkValidity() { return true; }, reportValidity() { return true; },
});
htmlClass('HTMLLabelElement', ['label'], [['htmlFor', 'for']]);
htmlClass('HTMLFieldSetElement', ['fieldset'], [['disabled', 'disabled', 'bool'], ['name']]);
htmlClass('HTMLDetailsElement', ['details'], [['open', 'open', 'bool']]);
htmlClass('HTMLDialogElement', ['dialog'], [['open', 'open', 'bool']]);
Object.assign(G.HTMLDialogElement.prototype, {show() { this.open = true; }, showModal() { this.open = true; }, close() { this.open = false; fire(this, 'close'); }});
htmlClass('HTMLTableElement', ['table'], []);
htmlClass('HTMLTableRowElement', ['tr'], []);
htmlClass('HTMLTableCellElement', ['td', 'th'], [['colSpan', 'colspan', 'int'], ['rowSpan', 'rowspan', 'int']]);
htmlClass('HTMLTableSectionElement', ['thead', 'tbody', 'tfoot'], []);
htmlClass('HTMLOListElement', ['ol'], [['start', 'start', 'int'], ['reversed', 'reversed', 'bool'], ['type']]);
htmlClass('HTMLLIElement', ['li'], [['value', 'value', 'int']]);
htmlClass('HTMLProgressElement', ['progress'], [['value', 'value', 'int'], ['max', 'max', 'int']]);
htmlClass('HTMLTimeElement', ['time'], [['dateTime', 'datetime']]);
htmlClass('HTMLDataElement', ['data'], [['value']]);
htmlClass('HTMLQuoteElement', ['q', 'blockquote'], [['cite', 'cite', 'url']]);
htmlClass('HTMLModElement', ['ins', 'del'], [['cite', 'cite', 'url'], ['dateTime', 'datetime']]);
htmlClass('HTMLObjectElement', ['object'], [['data', 'data', 'url'], ['type'], ['name']]);
htmlClass('HTMLEmbedElement', ['embed'], [['src', 'src', 'url'], ['type']]);
for (const [n, t] of [['HTMLDivElement', ['div']], ['HTMLSpanElement', ['span']], ['HTMLParagraphElement', ['p']],
                      ['HTMLHeadingElement', ['h1', 'h2', 'h3', 'h4', 'h5', 'h6']], ['HTMLUListElement', ['ul']],
                      ['HTMLBRElement', ['br']], ['HTMLHRElement', ['hr']], ['HTMLPreElement', ['pre']],
                      ['HTMLBodyElement', ['body']], ['HTMLHeadElement', ['head']], ['HTMLHtmlElement', ['html']],
                      ['HTMLDListElement', ['dl']], ['HTMLMenuElement', ['menu']], ['HTMLSlotElement', ['slot']]]) htmlClass(n, t, []);
G.HTMLUnknownElement = HTMLElement;
class SVGElement extends Element {}
G.SVGElement = SVGElement;
G.SVGSVGElement = class extends SVGElement {};
byTag.svg = G.SVGSVGElement.prototype;
for (const t of ['path', 'g', 'use', 'circle', 'rect', 'line', 'polyline', 'polygon', 'symbol', 'defs', 'title', 'text', 'tspan', 'lineargradient', 'stop', 'mask', 'clippath'])
    if (!byTag[t]) byTag[t] = SVGElement.prototype;

class DocumentFragment extends Node {
    getElementById(id) { return D.query(this, '#' + CSS.escape(String(id)), false); }
}
mixin(DocumentFragment, parentNodeMixin);
G.DocumentFragment = DocumentFragment;
G.ShadowRoot = DocumentFragment;

/* ---- the document -------------------------------------------------------- */

let readyState = 'loading';
const cookies = new Map();

class Document extends Node {
    get documentElement() { for (let c = D.first(this); c; c = D.next(c)) if (D.kind(c) === 1) return c; return null; }
    get head() { return D.query(this, 'head', false); }
    get body() { return D.query(this, 'body', false); }
    set body(v) {}
    get title() { const t = D.query(this, 'title', false); return t ? D.textContent(t, false).trim() : ''; }
    set title(v) {
        let t = D.query(this, 'title', false);
        if (!t) { t = D.create('title'); const h = this.head; if (h) D.insert(h, t, null); }
        D.setText(t, String(v));
    }
    get readyState() { return readyState; }
    get location() { return location; }
    set location(v) { location.href = v; }
    get URL() { return location.href; }
    get documentURI() { return location.href; }
    get referrer() { return ''; }
    get domain() { return location.hostname; }
    get origin() { return location.origin; }
    get defaultView() { return G; }
    get visibilityState() { return 'visible'; }
    get hidden() { return false; }
    get characterSet() { return 'UTF-8'; }
    get charset() { return 'UTF-8'; }
    get inputEncoding() { return 'UTF-8'; }
    get compatMode() { return 'CSS1Compat'; }
    get contentType() { return 'text/html'; }
    get doctype() { return {name: 'html', publicId: '', systemId: ''}; }
    get currentScript() { return D.currentScript(); }
    get activeElement() { return this.body; }
    get scrollingElement() { return this.documentElement; }
    get forms() { return collection(D.query(this, 'form', true)); }
    get images() { return collection(D.query(this, 'img', true)); }
    get links() { return collection(D.query(this, 'a[href],area[href]', true)); }
    get scripts() { return collection(D.query(this, 'script', true)); }
    get styleSheets() { return []; }
    get fonts() { return fonts; }
    get cookie() { return Array.from(cookies, ([k, v]) => k + '=' + v).join('; '); }
    set cookie(s) {
        const parts = String(s).split(';');
        const kv = parts[0], i = kv.indexOf('=');
        if (i < 0) return;
        const k = kv.slice(0, i).trim(), v = kv.slice(i + 1).trim();
        let dead = false;
        for (const p of parts.slice(1)) {
            const a = p.trim().toLowerCase();
            if (a.startsWith('max-age=') && parseInt(a.slice(8), 10) <= 0) dead = true;
            if (a.startsWith('expires=')) { const t = Date.parse(p.trim().slice(8)); if (!isNaN(t) && t < Date.now()) dead = true; }
        }
        if (dead) cookies.delete(k); else cookies.set(k, v);
    }
    get implementation() { return implementation; }
    createElement(t) { const e = D.create(String(t)); const ce = customs.get(String(t).toLowerCase()); if (ce) upgrade(e, ce); return e; }
    createElementNS(ns, t) { return D.create(String(t).replace(/^.*:/, '')); }
    createTextNode(s) { return D.createText(String(s)); }
    createComment() { return D.createText(''); }
    createCDATASection(s) { return D.createText(String(s)); }
    createProcessingInstruction() { return D.createText(''); }
    createDocumentFragment() { return D.createFrag(); }
    createAttribute(n) { return {name: n, value: ''}; }
    createEvent(t) {
        t = String(t).toLowerCase();
        const C = /mouse/.test(t) ? MouseEvent : /custom/.test(t) ? CustomEvent : Event;
        return new C('');
    }
    createRange() { return new Range(); }
    createTreeWalker(root, what, filter) { return treeWalker(root, what, filter); }
    createNodeIterator(root, what, filter) { const w = treeWalker(root, what, filter); return {nextNode: () => w.nextNode(), detach() {}}; }
    importNode(n, deep) { return D.clone(n, !!deep); }
    adoptNode(n) { D.remove(n); return n; }
    getElementById(id) { return D.byId(String(id)); }
    getElementsByName(n) { return nodeList(D.query(this, '[name="' + String(n).replace(/"/g, '\\"') + '"]', true)); }
    hasFocus() { return true; }
    execCommand() { return false; }
    queryCommandSupported() { return false; }
    elementFromPoint() { return null; }
    elementsFromPoint() { return []; }
    getSelection() { return G.getSelection(); }
    open() { return this; }
    close() {}
    write(...s) {
        const html = s.join('');
        const cs = D.currentScript();
        const f = D.parseFrag(html, true);
        const p = cs && D.parent(cs);
        if (p) {
            if (cs[WA] === undefined) cs[WA] = D.next(cs);
            D.insert(p, f, cs[WA] && D.parent(cs[WA]) === p ? cs[WA] : null);
        } else if (this.body) {
            D.insert(this.body, f, null);
        }
    }
    writeln(...s) { this.write(s.join('') + '\n'); }
    exitFullscreen() { return Promise.resolve(); }
    get fullscreenElement() { return null; }
    get fullscreenEnabled() { return false; }
    startViewTransition(cb) { try { cb && cb(); } catch (e) { report(e); } return {finished: Promise.resolve(), ready: Promise.resolve(), updateCallbackDone: Promise.resolve()}; }
}
mixin(Document, parentNodeMixin);
G.Document = Document;
G.HTMLDocument = Document;

/* A document of its own, not in the page (jQuery's feature tests write
 * into its body - into the real one, they wiped the page). */
function detachedDocument(title) {
    const html = D.create('html'), head = D.create('head'), body = D.create('body');
    D.insert(html, head, null);
    D.insert(html, body, null);
    if (title !== undefined) { const t = D.create('title'); D.setText(t, String(title)); D.insert(head, t, null); }
    return {
        nodeType: 9, documentElement: html, head, body, implementation,
        get title() { const t = D.query(html, 'title', false); return t ? D.textContent(t, false) : ''; },
        createElement: t => D.create(String(t)),
        createElementNS: (ns, t) => D.create(String(t).replace(/^.*:/, '')),
        createTextNode: s => D.createText(String(s)),
        createComment: () => D.createText(''),
        createDocumentFragment: () => D.createFrag(),
        querySelector: s => D.query(html, String(s), false),
        querySelectorAll: s => nodeList(D.query(html, String(s), true)),
        getElementById: id => D.query(html, '#' + CSS.escape(String(id)), false),
        getElementsByTagName: t => collection(D.byTagClass(html, String(t), false)),
        getElementsByClassName: c => collection(D.byTagClass(html, String(c), true)),
        importNode: (n, deep) => D.clone(n, !!deep),
        adoptNode: n => { D.remove(n); return n; },
        addEventListener() {}, removeEventListener() {},
    };
}
const implementation = {
    hasFeature() { return true; },
    createHTMLDocument(title) { return detachedDocument(title); },
    createDocument() { return detachedDocument(); },
    createDocumentType() { return null; },
};
G.DOMParser = class DOMParser {
    parseFromString(s, type) {
        const d = detachedDocument();
        const f = D.parseFrag(String(s), false);
        /* a whole document: keep what was in its body, and its head */
        const b = D.query(f, 'body', false), h = D.query(f, 'head', false);
        if (h) while (D.first(h)) D.insert(d.head, D.first(h), null);
        const from = b || f;
        while (D.first(from)) D.insert(d.body, D.first(from), null);
        return d;
    }
};
G.XMLSerializer = class XMLSerializer { serializeToString(n) { return D.html(n, true); } };

class Range {
    constructor() { this.startContainer = null; this.collapsed = true; }
    setStart(n) { this.startContainer = n; }
    setEnd() {}
    setStartBefore() {}
    setEndAfter() {}
    selectNode(n) { this.startContainer = n; }
    selectNodeContents(n) { this.startContainer = n; }
    collapse() {}
    createContextualFragment(html) { return D.parseFrag(String(html), true); }
    deleteContents() {}
    insertNode(n) { if (this.startContainer) D.insert(this.startContainer, n, D.first(this.startContainer)); }
    getBoundingClientRect() { return rectObj(0, 0, 0, 0); }
    getClientRects() { return []; }
    cloneRange() { return new Range(); }
    detach() {}
    toString() { return ''; }
}
G.Range = Range;

function treeWalker(root, what, filter) {
    what = what === undefined ? 0xFFFFFFFF : what;
    const ok = n => {
        const k = D.kind(n);
        if (!(what & (1 << (k - 1)))) return false;
        if (!filter) return true;
        const f = typeof filter === 'function' ? filter : filter.acceptNode;
        return f.call(filter, n) === 1;
    };
    let cur = root;
    const nextIn = n => {
        const f = D.first(n);
        if (f) return f;
        for (; n && n !== root; n = D.parent(n)) { const s = D.next(n); if (s) return s; }
        return null;
    };
    return {
        root, whatToShow: what, filter,
        get currentNode() { return cur; },
        set currentNode(n) { cur = n; },
        nextNode() { for (let n = nextIn(cur); n; n = nextIn(n)) if (ok(n)) { cur = n; return n; } return null; },
        parentNode() { for (let n = D.parent(cur); n && n !== root; n = D.parent(n)) if (ok(n)) { cur = n; return n; } return null; },
        firstChild() { for (let n = D.first(cur); n; n = D.next(n)) if (ok(n)) { cur = n; return n; } return null; },
        nextSibling() { for (let n = D.next(cur); n; n = D.next(n)) if (ok(n)) { cur = n; return n; } return null; },
        previousSibling() { for (let n = D.prev(cur); n; n = D.prev(n)) if (ok(n)) { cur = n; return n; } return null; },
    };
}
G.NodeFilter = {FILTER_ACCEPT: 1, FILTER_REJECT: 2, FILTER_SKIP: 3, SHOW_ALL: 0xFFFFFFFF, SHOW_ELEMENT: 1, SHOW_TEXT: 4, SHOW_COMMENT: 128};

/* "onclick" in el, "onsubmit" in window: what feature tests ask */
const HANDLERS = ['abort', 'blur', 'change', 'click', 'contextmenu', 'dblclick', 'error', 'focus', 'focusin', 'focusout',
    'input', 'invalid', 'keydown', 'keypress', 'keyup', 'load', 'mousedown', 'mouseenter', 'mouseleave', 'mousemove',
    'mouseout', 'mouseover', 'mouseup', 'reset', 'resize', 'scroll', 'select', 'submit', 'touchstart', 'touchend',
    'touchmove', 'wheel', 'pointerdown', 'pointerup', 'pointermove', 'animationend', 'transitionend', 'beforeunload',
    'unload', 'hashchange', 'popstate', 'message', 'storage', 'online', 'offline', 'pageshow', 'pagehide',
    'readystatechange', 'visibilitychange', 'DOMContentLoaded'];
for (const h of HANDLERS) {
    const k = 'on' + h.toLowerCase();
    for (const p of [HTMLElement.prototype, Document.prototype, SVGElement.prototype])
        if (!(k in p)) Object.defineProperty(p, k, {value: null, writable: true, configurable: true});
    if (!(k in G)) G[k] = null;
}
delete Document.prototype.ondomcontentloaded;
delete HTMLElement.prototype.ondomcontentloaded;
delete G.ondomcontentloaded;

/* the prototypes the natives give each node */
D.setProtos(Document.prototype, Text.prototype, HTMLElement.prototype, DocumentFragment.prototype, byTag);
const document = D.document();
G.document = document;

/* ---- custom elements ----------------------------------------------------- */

const customs = new Map(), whenDefined = new Map();
function upgrade(el, C) {
    if (Object.getPrototypeOf(el) === C.prototype) return;
    Object.setPrototypeOf(el, C.prototype);
    if (typeof el.connectedCallback === 'function' && D.connected(el)) {
        try { el.connectedCallback(); } catch (e) { report(e, 'connectedCallback'); }
    }
}
G.customElements = {
    define(name, C) {
        name = String(name).toLowerCase();
        if (customs.has(name)) return;
        customs.set(name, C);
        byTag[name] = C.prototype;
        for (const el of D.byTagClass(document, name, false)) upgrade(el, C);
        const w = whenDefined.get(name);
        if (w) { w.resolve(C); whenDefined.delete(name); }
    },
    get(name) { return customs.get(String(name).toLowerCase()); },
    whenDefined(name) {
        name = String(name).toLowerCase();
        if (customs.has(name)) return Promise.resolve(customs.get(name));
        let w = whenDefined.get(name);
        if (!w) { let r; const p = new Promise(res => { r = res; }); w = {p, resolve: r}; whenDefined.set(name, w); }
        return w.p;
    },
    upgrade() {},
};

/* ---- URL ----------------------------------------------------------------- */

class URLSearchParams {
    constructor(init) {
        this._l = [];
        if (init === undefined || init === null) return;
        if (typeof init === 'string') {
            for (const p of init.replace(/^\?/, '').split('&')) {
                if (!p) continue;
                const i = p.indexOf('=');
                const dec = s => { try { return decodeURIComponent(s.replace(/\+/g, ' ')); } catch (e) { return s; } };
                this._l.push(i < 0 ? [dec(p), ''] : [dec(p.slice(0, i)), dec(p.slice(i + 1))]);
            }
        } else if (Array.isArray(init) || (init && typeof init[Symbol.iterator] === 'function')) {
            for (const [k, v] of init) this._l.push([String(k), String(v)]);
        } else if (typeof init === 'object') {
            for (const k of Object.keys(init)) this._l.push([k, String(init[k])]);
        }
    }
    _up() { if (this._url) this._url._setSearch(this.toString()); }
    append(k, v) { this._l.push([String(k), String(v)]); this._up(); }
    delete(k) { this._l = this._l.filter(e => e[0] !== String(k)); this._up(); }
    get(k) { const e = this._l.find(x => x[0] === String(k)); return e ? e[1] : null; }
    getAll(k) { return this._l.filter(x => x[0] === String(k)).map(x => x[1]); }
    has(k) { return this._l.some(x => x[0] === String(k)); }
    set(k, v) {
        k = String(k);
        const i = this._l.findIndex(x => x[0] === k);
        if (i < 0) this._l.push([k, String(v)]);
        else { this._l[i][1] = String(v); this._l = this._l.filter((x, j) => j <= i || x[0] !== k); }
        this._up();
    }
    sort() { this._l.sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0]); this._up(); }
    forEach(f, t) { for (const [k, v] of this._l) f.call(t, v, k, this); }
    keys() { return this._l.map(x => x[0])[Symbol.iterator](); }
    values() { return this._l.map(x => x[1])[Symbol.iterator](); }
    entries() { return this._l.map(x => [x[0], x[1]])[Symbol.iterator](); }
    [Symbol.iterator]() { return this.entries(); }
    get size() { return this._l.length; }
    toString() { return this._l.map(([k, v]) => encodeURIComponent(k) + '=' + encodeURIComponent(v)).join('&').replace(/%20/g, '+'); }
}
G.URLSearchParams = URLSearchParams;

const URL_RE = /^([a-zA-Z][a-zA-Z0-9+.-]*:)(?:\/\/(?:([^\/?#@:]*)(?::([^\/?#@]*))?@)?([^\/?#:]*)(?::(\d*))?)?([^?#]*)(\?[^#]*)?(#.*)?$/;
class URL {
    constructor(u, base) {
        u = String(u);
        let abs = u;
        if (!/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(u)) {
            if (base === undefined) throw new TypeError('Invalid URL: ' + u);
            abs = D.resolve(u, String(base instanceof URL ? base.href : base));
            if (!abs) throw new TypeError('Invalid URL: ' + u);
        }
        const m = URL_RE.exec(abs);
        if (!m) throw new TypeError('Invalid URL: ' + u);
        this.protocol = m[1].toLowerCase();
        this.username = m[2] || '';
        this.password = m[3] || '';
        this.hostname = (m[4] || '').toLowerCase();
        this.port = m[5] || '';
        if ((this.protocol === 'http:' && this.port === '80') || (this.protocol === 'https:' && this.port === '443')) this.port = '';
        this.pathname = m[6] || (m[4] !== undefined ? '/' : '');
        this._search = m[7] && m[7] !== '?' ? m[7] : '';
        this.hash = m[8] && m[8] !== '#' ? m[8] : '';
        this._sp = null;
    }
    get host() { return this.hostname + (this.port ? ':' + this.port : ''); }
    set host(v) { const i = String(v).indexOf(':'); this.hostname = i < 0 ? String(v) : String(v).slice(0, i); this.port = i < 0 ? '' : String(v).slice(i + 1); }
    get origin() { return this.hostname ? this.protocol + '//' + this.host : 'null'; }
    get search() { return this._search; }
    set search(v) { v = String(v); this._search = v && v !== '?' ? (v[0] === '?' ? v : '?' + v) : ''; this._sp = null; }
    _setSearch(s) { this._search = s ? '?' + s : ''; }
    get searchParams() { if (!this._sp) { this._sp = new URLSearchParams(this._search); this._sp._url = this; } return this._sp; }
    get href() {
        const auth = this.username ? this.username + (this.password ? ':' + this.password : '') + '@' : '';
        return this.protocol + (this.hostname || this.protocol === 'file:' ? '//' + auth + this.host : '') + this.pathname + this._search + this.hash;
    }
    set href(v) { const n = new URL(v); Object.assign(this, n); this._search = n._search; }
    toString() { return this.href; }
    toJSON() { return this.href; }
    static createObjectURL() { return 'blob:argon/' + Math.random().toString(36).slice(2); }
    static revokeObjectURL() {}
    static canParse(u, b) { try { new URL(u, b); return true; } catch (e) { return false; } }
}
G.URL = URL;
G.webkitURL = URL;

/* ---- window -------------------------------------------------------------- */

let curUrl = D.pageUrl();
class Location {
    get href() { return curUrl; }
    set href(v) { D.navigate(String(v)); }
    assign(v) { D.navigate(String(v)); }
    replace(v) { D.navigate(String(v)); }
    reload() { D.navigate(curUrl); }
    toString() { return curUrl; }
    get ancestorOrigins() { return []; }
}
for (const k of urlParts) {
    Object.defineProperty(Location.prototype, k, {
        get() { try { return new URL(curUrl)[k]; } catch (e) { return ''; } },
        set(v) {
            if (k === 'hash') { const u = new URL(curUrl); const old = curUrl; u.hash = String(v).replace(/^#?/, '#'); curUrl = u.href; setTimeout(() => fire(G, 'hashchange', false, G.HashChangeEvent, {oldURL: old, newURL: curUrl}), 0); return; }
            const u = new URL(curUrl); u[k] = v; D.navigate(u.href);
        }, configurable: true});
}
const location = new Location();
Object.defineProperty(G, 'location', {get() { return location; }, set(v) { location.href = v; }, configurable: true});

let histState = null;
G.history = {
    get length() { return 1; },
    get state() { return histState; },
    scrollRestoration: 'auto',
    pushState(s, t, u) { histState = s === undefined ? null : s; if (u !== undefined && u !== null) { const r = D.resolve(String(u), curUrl); if (r) curUrl = r; } },
    replaceState(s, t, u) { this.pushState(s, t, u); },
    back() {}, forward() {}, go() {},
};

G.navigator = {
    userAgent: UA, appVersion: UA.slice(8), appName: 'Netscape', appCodeName: 'Mozilla', product: 'Gecko', productSub: '20030107',
    vendor: 'Google Inc.', vendorSub: '', platform: 'Linux armv8l', language: 'ru-RU', languages: ['ru-RU', 'ru', 'en'],
    cookieEnabled: true, onLine: true, doNotTrack: '1', hardwareConcurrency: 2, deviceMemory: 1, maxTouchPoints: 0,
    webdriver: false, pdfViewerEnabled: false, plugins: [], mimeTypes: [],
    connection: {effectiveType: '3g', saveData: true, downlink: 1, rtt: 300, type: 'wifi', addEventListener() {}, removeEventListener() {}},
    permissions: {query() { return Promise.resolve({state: 'denied', addEventListener() {}}); }},
    sendBeacon() { return true; },
    vibrate() { return false; },
    javaEnabled() { return false; },
    getBattery() { return Promise.reject(new DOMException('no', 'NotSupportedError')); },
};

const VW = () => D.view()[1], VH = () => D.view()[2];
G.screen = {get width() { return VW(); }, get height() { return VH(); }, get availWidth() { return VW(); }, get availHeight() { return VH(); },
    colorDepth: 16, pixelDepth: 16, orientation: {type: 'landscape-primary', angle: 0, addEventListener() {}, removeEventListener() {}}};
Object.defineProperties(G, {
    innerWidth: {get: VW, configurable: true}, innerHeight: {get: VH, configurable: true},
    outerWidth: {get: VW, configurable: true}, outerHeight: {get: VH, configurable: true},
    scrollX: {get() { return 0; }, configurable: true}, pageXOffset: {get() { return 0; }, configurable: true},
    scrollY: {get() { return D.view()[0]; }, configurable: true}, pageYOffset: {get() { return D.view()[0]; }, configurable: true},
    screenX: {value: 0, writable: true, configurable: true}, screenY: {value: 0, writable: true, configurable: true},
});
G.devicePixelRatio = 1.375;
class VisualViewport extends EventTarget {
    get width() { return VW(); }
    get height() { return VH(); }
    get offsetLeft() { return 0; }
    get offsetTop() { return 0; }
    get pageLeft() { return 0; }
    get pageTop() { return D.view()[0]; }
    get scale() { return 1; }
}
G.visualViewport = new VisualViewport();
G.visualViewport.onresize = null;
G.visualViewport.onscroll = null;
G.window = G; G.self = G; G.top = G; G.parent = G; G.frames = G; G.frameElement = null; G.opener = null;
G.closed = false; G.name = ''; G.length = 0; G.isSecureContext = true; G.origin = location.origin;
G.scrollTo = function (x, y) { if (x && typeof x === 'object') y = x.top; if (typeof y === 'number') D.scrollTo(y); };
G.scroll = G.scrollTo;
G.scrollBy = function (x, y) { if (x && typeof x === 'object') y = x.top; if (typeof y === 'number') D.scrollTo(D.view()[0] + y); };
for (const k of ['addEventListener', 'removeEventListener', 'dispatchEvent']) G[k] = EventTarget.prototype[k];
G.Window = function Window() {};
G.alert = m => D.log('alert: ' + m);
G.confirm = m => { D.log('confirm: ' + m); return false; };
G.prompt = () => null;
G.print = () => {};
G.focus = () => {};
G.blur = () => {};
G.stop = () => {};
G.open = () => null;
G.close = () => {};
G.getSelection = () => ({rangeCount: 0, isCollapsed: true, type: 'None', removeAllRanges() {}, addRange() {}, getRangeAt() { return new Range(); }, toString() { return ''; }, collapse() {}, empty() {}});
G.postMessage = function (data) {
    setTimeout(() => fire(G, 'message', false, MessageEvent, {data, origin: location.origin, source: G}), 0);
};
class MessagePort extends EventTarget {
    constructor() { super(); this._other = null; this.onmessage = null; }
    postMessage(data) { const o = this._other; setTimeout(() => fire(o, 'message', false, MessageEvent, {data}), 0); }
    start() {}
    close() {}
}
G.MessageChannel = class MessageChannel {
    constructor() { this.port1 = new MessagePort(); this.port2 = new MessagePort(); this.port1._other = this.port2; this.port2._other = this.port1; }
};
G.MessagePort = MessagePort;
G.BroadcastChannel = class BroadcastChannel extends EventTarget { constructor(n) { super(); this.name = n; } postMessage() {} close() {} };

/* matchMedia: the glass is 465 CSS px wide, landscape, no hover, colour */
function mediaMatches(q) {
    q = String(q).toLowerCase().trim();
    if (!q) return true;
    return q.split(',').some(part => {
        let ok = true;
        part = part.trim();
        let neg = false;
        if (part.startsWith('not ')) { neg = true; part = part.slice(4); }
        for (let t of part.split(/\s+and\s+/)) {
            t = t.trim().replace(/^only\s+/, '');
            let m;
            if (t === 'all' || t === 'screen') continue;
            if (t === 'print' || t === 'speech') { ok = false; continue; }
            if ((m = /^\(\s*(min|max)-(width|height)\s*:\s*([\d.]+)(px|em|rem)?\s*\)$/.exec(t))) {
                let v = parseFloat(m[3]) * (m[4] === 'em' || m[4] === 'rem' ? 16 : 1);
                const have = m[2] === 'width' ? VW() : VH();
                if (m[1] === 'min' ? have < v : have > v) ok = false;
                continue;
            }
            if ((m = /^\(\s*([a-z-]+)\s*(?::\s*([^)]*))?\)$/.exec(t))) {
                const f = m[1], v = (m[2] || '').trim();
                const table = {
                    'prefers-color-scheme': 'light', 'prefers-reduced-motion': 'reduce', 'hover': 'none', 'any-hover': 'none',
                    'pointer': 'coarse', 'any-pointer': 'coarse', 'orientation': 'landscape', 'prefers-contrast': 'no-preference',
                    'display-mode': 'browser', 'scripting': 'enabled', 'prefers-reduced-data': 'reduce', 'update': 'slow',
                };
                if (f === 'min-resolution' || f === '-webkit-min-device-pixel-ratio') { ok = ok && parseFloat(v) <= 1.375; continue; }
                if (f === 'max-resolution' || f === '-webkit-max-device-pixel-ratio') { ok = ok && parseFloat(v) >= 1.375; continue; }
                if (f === 'color') continue;
                if (f in table) { if (v && v !== table[f]) ok = false; continue; }
                ok = false;
                continue;
            }
            ok = false;
        }
        return neg ? !ok : ok;
    });
}
G.matchMedia = function (q) {
    return {matches: mediaMatches(q), media: String(q), onchange: null, addListener() {}, removeListener() {},
            addEventListener() {}, removeEventListener() {}, dispatchEvent() { return true; }};
};

G.getComputedStyle = function (el) {
    const c = el instanceof Element ? D.computed(el) : {};
    const inline = el instanceof Element ? parseStyle(D.getAttr(el, 'style')) : new Map();
    const geo = {width: 2, height: 3, top: 1, left: 0};
    const defaults = {opacity: '1', 'transition-duration': '0s', 'animation-duration': '0s', 'transition-delay': '0s',
        'animation-name': 'none', overflow: 'visible', 'overflow-x': 'visible', 'overflow-y': 'visible', 'z-index': 'auto',
        float: 'none', 'box-sizing': 'content-box', direction: 'ltr', 'line-height': 'normal', 'font-weight': '400',
        transform: 'none', 'pointer-events': 'auto', 'margin-top': '0px', 'margin-bottom': '0px', 'margin-left': '0px',
        'margin-right': '0px', 'padding-top': '0px', 'padding-bottom': '0px', 'padding-left': '0px', 'padding-right': '0px',
        'border-top-width': '0px', 'border-bottom-width': '0px', 'border-left-width': '0px', 'border-right-width': '0px',
        'content': 'none', 'color': 'rgb(26, 26, 26)', 'background-color': 'rgba(0, 0, 0, 0)', 'font-family': 'sans-serif'};
    const val = n => {
        n = String(n).toLowerCase();
        if (n === 'display') return c.display || 'block';
        if (n === 'visibility') return c.visibility || 'visible';
        if (n === 'position') return c.position || 'static';
        if (n === 'font-size') return c.fontSize || '16px';
        if (inline.has(n)) return inline.get(n).replace(/\s*!important$/, '');
        if (n in geo && el instanceof Element) { const r = D.rect(el); return (r ? r[geo[n]] : 0) + 'px'; }
        if (n in defaults) return defaults[n];
        if (n.startsWith('--')) return '';
        return '';
    };
    return new Proxy({getPropertyValue: val, getPropertyPriority: () => '', length: 0, item: () => ''}, {
        get(t, k) {
            if (k in t) return t[k];
            if (typeof k !== 'string') return undefined;
            if (k === 'cssText') return '';
            return val(k.startsWith('--') ? k : hyph(k));
        },
    });
};

/* ---- timers -------------------------------------------------------------- */

const timers = new Map();
let timerSeq = 0, rafs = [], rafSeq = 0, lastFrame = 0, idles = [];
let loadDone = false;
function addTimer(fn, ms, args, every) {
    if (typeof fn === 'string') { const code = fn; fn = () => (0, eval)(code); }
    if (typeof fn !== 'function') return 0;
    const id = ++timerSeq;
    ms = Math.max(0, +ms || 0);
    if (every) ms = Math.max(ms, 100);
    timers.set(id, {fn, args, at: now() + ms, every: every ? ms : 0});
    nextDue();
    return id;
}
G.setTimeout = (fn, ms, ...a) => addTimer(fn, ms, a, false);
G.setInterval = (fn, ms, ...a) => addTimer(fn, ms, a, true);
G.clearTimeout = G.clearInterval = id => { timers.delete(id); };
G.setImmediate = (fn, ...a) => addTimer(fn, 0, a, false);
G.clearImmediate = G.clearTimeout;
G.requestAnimationFrame = fn => { const id = ++rafSeq; rafs.push({id, fn}); nextDue(); return id; };
G.cancelAnimationFrame = id => { rafs = rafs.filter(r => r.id !== id); };
G.webkitRequestAnimationFrame = G.requestAnimationFrame;
G.requestIdleCallback = fn => { const id = ++timerSeq; idles.push({id, fn}); nextDue(); return id; };
G.cancelIdleCallback = id => { idles = idles.filter(r => r.id !== id); };

function nextDue() {
    let d = -1;
    for (const t of timers.values()) if (d < 0 || t.at < d) d = t.at;
    if (rafs.length || idles.length) { const f = Math.max(now(), lastFrame + 100); if (d < 0 || f < d) d = f; }
    if (io.pending) { const n = now(); if (d < 0 || n < d) d = n; }
    G.__nextDue = d;
}

function runTimers(t) {
    for (let n = 0; n < 500; n++) {
        let best = null, bestId = 0;
        for (const [id, x] of timers) if (x.at <= t && (!best || x.at < best.at)) { best = x; bestId = id; }
        if (!best) break;
        if (best.every) best.at = t + best.every; else timers.delete(bestId);
        try { best.fn.apply(G, best.args); } catch (e) { report(e, 'timer'); }
    }
}

const performance = {
    now: () => now() - T0, timeOrigin: Date.now() - (now() - T0),
    mark() {}, measure() {}, clearMarks() {}, clearMeasures() {},
    getEntries() { return []; }, getEntriesByType() { return []; }, getEntriesByName() { return []; },
    timing: {navigationStart: Date.now(), domContentLoadedEventEnd: 0, loadEventEnd: 0},
    navigation: {type: 0, redirectCount: 0},
    addEventListener() {}, removeEventListener() {},
};
G.performance = performance;
G.PerformanceObserver = class PerformanceObserver { observe() {} disconnect() {} takeRecords() { return []; } };
G.PerformanceObserver.supportedEntryTypes = [];

/* ---- console ------------------------------------------------------------- */

const fmt = a => a.map(x => {
    if (typeof x === 'string') return x;
    if (x instanceof Error) return x.message;
    try { return JSON.stringify(x); } catch (e) { return String(x); }
}).join(' ');
G.console = {
    log(...a) { D.log(fmt(a)); }, info(...a) { D.log(fmt(a)); }, debug() {}, trace() {},
    warn(...a) { D.log('warn: ' + fmt(a)); }, error(...a) { D.log('error: ' + fmt(a)); },
    dir() {}, dirxml() {}, table() {}, group() {}, groupCollapsed() {}, groupEnd() {}, time() {}, timeEnd() {}, timeLog() {},
    assert(c, ...a) { if (!c) D.log('assert: ' + fmt(a)); }, count() {}, countReset() {}, clear() {},
};

/* ---- storage ------------------------------------------------------------- */

function makeStorage() {
    const m = new Map();
    const api = {
        getItem(k) { k = String(k); return m.has(k) ? m.get(k) : null; },
        setItem(k, v) { m.set(String(k), String(v)); },
        removeItem(k) { m.delete(String(k)); },
        clear() { m.clear(); },
        key(i) { return Array.from(m.keys())[i] || null; },
        get length() { return m.size; },
    };
    return new Proxy(api, {
        get(t, k) { if (k in t) return t[k]; return typeof k === 'string' && m.has(k) ? m.get(k) : undefined; },
        set(t, k, v) { if (typeof k === 'string') m.set(k, String(v)); return true; },
        has(t, k) { return k in t || m.has(k); },
        deleteProperty(t, k) { m.delete(k); return true; },
        ownKeys() { return Array.from(m.keys()); },
        getOwnPropertyDescriptor(t, k) { return m.has(k) ? {value: m.get(k), enumerable: true, configurable: true, writable: true} : undefined; },
    });
}
G.localStorage = makeStorage();
G.sessionStorage = makeStorage();
G.Storage = function Storage() {};

/* ---- the network --------------------------------------------------------- */

const pending = new Map();
function request(url, cb) {
    const id = D.request(String(url));
    if (id < 0) { setTimeout(() => cb(0, null), 0); return; }
    pending.set(id, cb);
}

class Headers {
    constructor(init) {
        this._m = new Map();
        if (init instanceof Headers) init.forEach((v, k) => this._m.set(k, v));
        else if (Array.isArray(init)) for (const [k, v] of init) this._m.set(String(k).toLowerCase(), String(v));
        else if (init) for (const k of Object.keys(init)) this._m.set(k.toLowerCase(), String(init[k]));
    }
    get(k) { const v = this._m.get(String(k).toLowerCase()); return v === undefined ? null : v; }
    set(k, v) { this._m.set(String(k).toLowerCase(), String(v)); }
    append(k, v) { this.set(k, v); }
    has(k) { return this._m.has(String(k).toLowerCase()); }
    delete(k) { this._m.delete(String(k).toLowerCase()); }
    forEach(f, t) { for (const [k, v] of this._m) f.call(t, v, k, this); }
    entries() { return this._m.entries(); }
    keys() { return this._m.keys(); }
    values() { return this._m.values(); }
    [Symbol.iterator]() { return this._m.entries(); }
}
G.Headers = Headers;

function guessType(url, text) {
    const t = (text || '').trimStart();
    if (t[0] === '{' || t[0] === '[') return 'application/json';
    if (t[0] === '<') return 'text/html';
    if (/\.js(\?|$)/.test(url)) return 'application/javascript';
    return 'text/plain';
}

class Response {
    constructor(body, init) {
        init = init || {};
        this._text = body === undefined || body === null ? '' : String(body);
        this.status = init.status === undefined ? 200 : init.status;
        this.statusText = init.statusText || '';
        this.ok = this.status >= 200 && this.status < 300;
        this.url = init.url || '';
        this.redirected = false;
        this.type = 'basic';
        this.headers = init.headers instanceof Headers ? init.headers : new Headers(init.headers);
        this.bodyUsed = false;
    }
    text() { this.bodyUsed = true; return Promise.resolve(this._text); }
    json() { this.bodyUsed = true; try { return Promise.resolve(JSON.parse(this._text)); } catch (e) { return Promise.reject(e); } }
    arrayBuffer() { return Promise.resolve(new TextEncoder().encode(this._text).buffer); }
    blob() { const t = this._text; return Promise.resolve({size: t.length, type: '', text: () => Promise.resolve(t)}); }
    formData() { return Promise.reject(new TypeError('formData is not supported')); }
    clone() { return new Response(this._text, {status: this.status, statusText: this.statusText, url: this.url, headers: this.headers}); }
    get body() { return null; }
    static json(d, init) { return new Response(JSON.stringify(d), init); }
    static error() { return new Response('', {status: 0}); }
}
G.Response = Response;
class Request {
    constructor(input, init) {
        init = init || {};
        this.url = input instanceof Request ? input.url : (D.resolve(String(input)) || String(input));
        this.method = (init.method || (input instanceof Request ? input.method : 'GET')).toUpperCase();
        this.headers = new Headers(init.headers);
        this.signal = init.signal || null;
        this.credentials = init.credentials || 'same-origin';
        this.mode = init.mode || 'cors';
    }
    clone() { return new Request(this); }
}
G.Request = Request;

class AbortSignal extends EventTarget {
    constructor() { super(); this.aborted = false; this.reason = undefined; this.onabort = null; }
    throwIfAborted() { if (this.aborted) throw this.reason; }
    static abort(r) { const c = new AbortController(); c.abort(r); return c.signal; }
    static timeout(ms) { const c = new AbortController(); setTimeout(() => c.abort(new DOMException('timeout', 'TimeoutError')), ms); return c.signal; }
    static any(list) { const c = new AbortController(); for (const s of list) s.addEventListener('abort', () => c.abort(s.reason)); return c.signal; }
}
class AbortController {
    constructor() { this.signal = new AbortSignal(); }
    abort(r) {
        const s = this.signal;
        if (s.aborted) return;
        s.aborted = true;
        s.reason = r === undefined ? new DOMException('The operation was aborted.', 'AbortError') : r;
        fire(s, 'abort', false);
    }
}
G.AbortSignal = AbortSignal;
G.AbortController = AbortController;

G.fetch = function (input, init) {
    const req = new Request(input, init);
    return new Promise((resolve, reject) => {
        if (req.method !== 'GET' && req.method !== 'HEAD') { reject(new TypeError('fetch: only GET here (' + req.method + ')')); return; }
        if (req.signal && req.signal.aborted) { reject(req.signal.reason); return; }
        let done = false;
        if (req.signal) req.signal.addEventListener('abort', () => { if (!done) { done = true; reject(req.signal.reason); } });
        request(req.url, (status, text) => {
            if (done) return;
            done = true;
            if (!status) { reject(new TypeError('Failed to fetch')); return; }
            const h = new Headers({'content-type': guessType(req.url, text)});
            resolve(new Response(text, {status, url: req.url, headers: h}));
        });
    });
};

class XMLHttpRequest extends EventTarget {
    constructor() {
        super();
        this.readyState = 0; this.status = 0; this.statusText = ''; this.responseText = ''; this.responseXML = null;
        this.responseType = ''; this.responseURL = ''; this.timeout = 0; this.withCredentials = false;
        this.upload = new EventTarget();
        this._method = 'GET'; this._url = ''; this._aborted = false;
    }
    open(method, url) { this._method = String(method).toUpperCase(); this._url = D.resolve(String(url)) || String(url); this._aborted = false; this._state(1); }
    setRequestHeader() {}
    overrideMimeType() {}
    getResponseHeader(h) { return String(h).toLowerCase() === 'content-type' && this.readyState === 4 ? guessType(this._url, this.responseText) : null; }
    getAllResponseHeaders() { return this.readyState === 4 ? 'content-type: ' + guessType(this._url, this.responseText) + '\r\n' : ''; }
    abort() { this._aborted = true; this.readyState = 0; fire(this, 'abort', false, G.ProgressEvent); }
    _state(s) { this.readyState = s; fire(this, 'readystatechange', false); }
    get response() {
        if (this.responseType === 'json') { try { return JSON.parse(this.responseText); } catch (e) { return null; } }
        if (this.responseType === 'arraybuffer') return new TextEncoder().encode(this.responseText).buffer;
        return this.responseText;
    }
    send() {
        fire(this, 'loadstart', false, G.ProgressEvent);
        if (this._method !== 'GET' && this._method !== 'HEAD') {
            setTimeout(() => { this.status = 0; this._state(4); fire(this, 'error', false, G.ProgressEvent); fire(this, 'loadend', false, G.ProgressEvent); }, 0);
            return;
        }
        request(this._url, (status, text) => {
            if (this._aborted) return;
            this.status = status;
            this.statusText = status === 200 ? 'OK' : '';
            this.responseText = text || '';
            this.responseURL = this._url;
            this._state(2);
            this._state(3);
            this._state(4);
            fire(this, status ? 'load' : 'error', false, G.ProgressEvent, {loaded: this.responseText.length, total: this.responseText.length});
            fire(this, 'loadend', false, G.ProgressEvent);
        });
    }
}
Object.assign(XMLHttpRequest, {UNSENT: 0, OPENED: 1, HEADERS_RECEIVED: 2, LOADING: 3, DONE: 4});
G.XMLHttpRequest = XMLHttpRequest;
G.EventSource = undefined;
G.WebSocket = undefined;
G.FormData = class FormData {
    constructor() { this._l = []; }
    append(k, v) { this._l.push([String(k), String(v)]); }
    set(k, v) { this.delete(k); this.append(k, v); }
    get(k) { const e = this._l.find(x => x[0] === k); return e ? e[1] : null; }
    getAll(k) { return this._l.filter(x => x[0] === k).map(x => x[1]); }
    has(k) { return this._l.some(x => x[0] === k); }
    delete(k) { this._l = this._l.filter(x => x[0] !== k); }
    entries() { return this._l[Symbol.iterator](); }
    [Symbol.iterator]() { return this._l[Symbol.iterator](); }
};
G.Blob = class Blob { constructor(parts, o) { this._t = (parts || []).join(''); this.size = this._t.length; this.type = (o && o.type) || ''; } text() { return Promise.resolve(this._t); } slice() { return this; } };
G.File = class File extends G.Blob { constructor(p, n, o) { super(p, o); this.name = n; } };
G.FileReader = class FileReader extends EventTarget { readAsText(b) { setTimeout(() => { this.result = b && b._t || ''; fire(this, 'load', false); }, 0); } readAsDataURL() { setTimeout(() => { this.result = 'data:,'; fire(this, 'load', false); }, 0); } };

/* ---- text, encoding, misc ------------------------------------------------ */

const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
G.btoa = function (s) {
    s = String(s);
    let o = '';
    for (let i = 0; i < s.length; i += 3) {
        const a = s.charCodeAt(i), b = s.charCodeAt(i + 1), c = s.charCodeAt(i + 2);
        if (a > 255 || b > 255 || c > 255) throw new DOMException('btoa: not Latin-1', 'InvalidCharacterError');
        const n = (a << 16) | ((b || 0) << 8) | (c || 0);
        o += B64[n >> 18] + B64[(n >> 12) & 63] + (i + 1 < s.length ? B64[(n >> 6) & 63] : '=') + (i + 2 < s.length ? B64[n & 63] : '=');
    }
    return o;
};
G.atob = function (s) {
    s = String(s).replace(/[\s=]/g, '');
    let o = '', buf = 0, bits = 0;
    for (const ch of s) {
        const v = B64.indexOf(ch === '-' ? '+' : ch === '_' ? '/' : ch);
        if (v < 0) throw new DOMException('atob: bad character', 'InvalidCharacterError');
        buf = (buf << 6) | v;
        bits += 6;
        if (bits >= 8) { bits -= 8; o += String.fromCharCode((buf >> bits) & 255); }
    }
    return o;
};
G.TextEncoder = class TextEncoder {
    get encoding() { return 'utf-8'; }
    encode(s) {
        s = String(s === undefined ? '' : s);
        const out = [];
        for (const ch of s) {
            const c = ch.codePointAt(0);
            if (c < 0x80) out.push(c);
            else if (c < 0x800) out.push(0xC0 | (c >> 6), 0x80 | (c & 63));
            else if (c < 0x10000) out.push(0xE0 | (c >> 12), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
            else out.push(0xF0 | (c >> 18), 0x80 | ((c >> 12) & 63), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
        }
        return new Uint8Array(out);
    }
};
G.TextDecoder = class TextDecoder {
    get encoding() { return 'utf-8'; }
    decode(b) {
        if (!b) return '';
        const u = b instanceof Uint8Array ? b : new Uint8Array(b.buffer || b);
        let s = '';
        for (let i = 0; i < u.length;) {
            const c = u[i++];
            let cp = c;
            if (c >= 0xF0) cp = ((c & 7) << 18) | ((u[i++] & 63) << 12) | ((u[i++] & 63) << 6) | (u[i++] & 63);
            else if (c >= 0xE0) cp = ((c & 15) << 12) | ((u[i++] & 63) << 6) | (u[i++] & 63);
            else if (c >= 0xC0) cp = ((c & 31) << 6) | (u[i++] & 63);
            s += String.fromCodePoint(cp);
        }
        return s;
    }
};
G.structuredClone = v => v === undefined ? undefined : JSON.parse(JSON.stringify(v));
G.crypto = {
    getRandomValues(a) { for (let i = 0; i < a.length; i++) a[i] = Math.floor(Math.random() * 4294967296); return a; },
    randomUUID() { const h = () => Math.floor(Math.random() * 65536).toString(16).padStart(4, '0'); return h() + h() + '-' + h() + '-4' + h().slice(1) + '-a' + h().slice(1) + '-' + h() + h() + h(); },
    subtle: undefined,
};
G.CSS = {
    supports() { return false; },
    escape(s) { return String(s).replace(/([^\w-])/g, '\\$1').replace(/^(\d)/, '\\3$1 '); },
};
G.Image = function Image(w, h) { const e = document.createElement('img'); if (w) e.width = w; if (h) e.height = h; return e; };
G.Audio = function Audio() { return document.createElement('audio'); };
G.Option = function Option(t, v) { const o = document.createElement('option'); if (t !== undefined) o.textContent = t; if (v !== undefined) o.value = v; return o; };
G.reportError = e => report(e);
G.trustedTypes = undefined;
G.fonts = undefined;
const fonts = {ready: Promise.resolve(), status: 'loaded', load() { return Promise.resolve([]); }, check() { return true; }, add() {}, delete() {}, forEach() {}, addEventListener() {}, removeEventListener() {}};
G.FontFace = class FontFace { constructor(f) { this.family = f; this.status = 'loaded'; } load() { return Promise.resolve(this); } };

/* ---- observers ----------------------------------------------------------- */

G.MutationObserver = class MutationObserver {
    /* asked for, never called: nothing here watches the tree for scripts */
    constructor(cb) { this._cb = cb; }
    observe() {}
    disconnect() {}
    takeRecords() { return []; }
};
G.WebKitMutationObserver = G.MutationObserver;

const resizers = new Set();
G.ResizeObserver = class ResizeObserver {
    constructor(cb) { this._cb = cb; this._t = new Set(); this._new = new Set(); }
    observe(t) { this._t.add(t); this._new.add(t); resizers.add(this); io.pending = true; nextDue(); }
    unobserve(t) { this._t.delete(t); this._new.delete(t); }
    disconnect() { this._t.clear(); this._new.clear(); resizers.delete(this); }
};

const io = {list: new Set(), pending: false};
function marginPx(s, side) {
    const p = String(s || '0px').trim().split(/\s+/);
    const v = [p[0], p[1] || p[0], p[2] || p[0], p[3] || p[1] || p[0]][side];
    const n = parseFloat(v) || 0;
    return /%$/.test(v) ? n * VH() / 100 : n;
}
class IntersectionObserver {
    constructor(cb, opt) {
        opt = opt || {};
        this._cb = cb;
        this.root = opt.root || null;
        this.rootMargin = opt.rootMargin || '0px';
        const t = opt.threshold;
        this.thresholds = Array.isArray(t) ? t.slice() : [t === undefined ? 0 : +t];
        this._t = new Map();
    }
    observe(el) { if (!(el instanceof Element) || this._t.has(el)) return; this._t.set(el, null); io.list.add(this); io.pending = true; nextDue(); }
    unobserve(el) { this._t.delete(el); }
    disconnect() { this._t.clear(); io.list.delete(this); }
    takeRecords() { return []; }
    _check(v) {
        const top = v[0] - marginPx(this.rootMargin, 0), bottom = v[0] + v[2] + marginPx(this.rootMargin, 2);
        const entries = [];
        for (const [el, last] of this._t) {
            const r = D.rect(el);
            let ratio = 0, inter = false;
            if (r && D.connected(el)) {
                const a = Math.max(r[1], top), b = Math.min(r[1] + r[3], bottom);
                inter = r[3] === 0 ? (r[1] >= top && r[1] <= bottom) : b >= a && b > top && a < bottom;
                ratio = inter ? (r[3] ? Math.min(1, (b - a) / r[3]) : 1) : 0;
            }
            let level = -1;
            for (let i = 0; i < this.thresholds.length; i++) if (inter && ratio >= this.thresholds[i]) level = i;
            const state = inter ? level : -1;
            if (last !== null && last === state) continue;
            this._t.set(el, state);
            const br = r ? rectObj(r[0], r[1] - v[0], r[2], r[3]) : rectObj(0, 0, 0, 0);
            entries.push({target: el, isIntersecting: inter && level >= 0, intersectionRatio: ratio, boundingClientRect: br,
                intersectionRect: inter ? br : rectObj(0, 0, 0, 0), rootBounds: rectObj(0, 0, v[1], v[2]), time: now() - T0});
        }
        if (entries.length) { try { this._cb(entries, this); } catch (e) { report(e, 'IntersectionObserver'); } }
    }
}
G.IntersectionObserver = IntersectionObserver;
G.IntersectionObserverEntry = function IntersectionObserverEntry() {};
G.IntersectionObserverEntry.prototype.isIntersecting = false;

function checkObservers() {
    io.pending = false;
    const v = D.view();
    for (const o of Array.from(io.list)) o._check(v);
    for (const o of Array.from(resizers)) {
        if (!o._new.size) continue;
        const entries = [];
        for (const el of o._new) {
            const r = D.rect(el) || [0, 0, 0, 0];
            const cr = rectObj(0, 0, r[2], r[3]);
            entries.push({target: el, contentRect: cr, borderBoxSize: [{inlineSize: r[2], blockSize: r[3]}], contentBoxSize: [{inlineSize: r[2], blockSize: r[3]}]});
        }
        o._new.clear();
        try { o._cb(entries, o); } catch (e) { report(e, 'ResizeObserver'); }
    }
}

/* ---- what js.c calls ----------------------------------------------------- */

function tick(t, laidOut, scrolled) {
    if (scrolled) {
        fire(document, 'scroll', true);
    }
    if (laidOut || scrolled || io.pending) checkObservers();
    if ((rafs.length || idles.length) && t - lastFrame >= 100) {
        lastFrame = t;
        const l = rafs;
        rafs = [];
        for (const r of l) { try { r.fn(t); } catch (e) { report(e, 'requestAnimationFrame'); } }
        const il = idles;
        idles = [];
        for (const r of il) { try { r.fn({didTimeout: false, timeRemaining: () => 10}); } catch (e) { report(e, 'requestIdleCallback'); } }
    }
    runTimers(t);
    nextDue();
}

function deliver(id, status, text) {
    const cb = pending.get(id);
    if (!cb) return;
    pending.delete(id);
    try { cb(status, text); } catch (e) { report(e, 'network callback'); }
}

function loaded() {
    readyState = 'interactive';
    fire(document, 'readystatechange', false);
    fire(document, 'DOMContentLoaded', true);
    setTimeout(() => {
        readyState = 'complete';
        loadDone = true;
        fire(document, 'readystatechange', false);
        fire(G, 'load', false);
        fire(G, 'pageshow', false, G.PageTransitionEvent);
    }, 0);
}

function scriptDone(el, ok) {
    fire(el, ok ? 'load' : 'error', false);
}

function click(el) {
    const ev = new MouseEvent('click', {bubbles: true, cancelable: true, view: G, detail: 1});
    dispatch(el, ev);
    if (ev.defaultPrevented) return true;
    const a = el.closest ? el.closest('a[href]') : null;
    if (a) {
        const h = D.getAttr(a, 'href').trim();
        if (/^javascript:/i.test(h)) {
            try { (0, eval)(decodeURIComponent(h.slice(11))); } catch (e) { report(e, 'javascript: link'); }
            return true;
        }
        if (h === '#' || h === '') return true;
        return false;
    }
    /* a button or anything else with a handler: nothing to follow */
    return true;
}

D.setHooks(tick, deliver, loaded, scriptDone, click);
nextDue();
})(globalThis);
