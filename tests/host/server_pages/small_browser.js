// A small browser for the tests of the web pages (see README.md).
//
//   const { open } = require('./small_browser.js');
//   const page = await open(sketch, 'CONTACTS_MANAGER_HTML', { url: '/contacts', now, answer });
//
// It reads a page's constant out of the sketch, builds the page's elements from its markup, runs
// its scripts in a node `vm` context, and answers its requests with the test's answer(). What a
// script writes with innerHTML becomes elements again, so a test looks for what a person would see
// and presses what a person would press. It knows what the server's pages use and no more: no
// layout, no styles, no canvas. The clock stands still until the test calls run(ms).
//
// open()'s options:
//   url      path and query of the page ('/' if left out)
//   now      the clock at the start, in seconds since 1970
//   answer   (request) => { status, json | text } for every request; request = { method, path,
//            query (URLSearchParams), body (parsed JSON, or the text), headers }. Nothing: 404.
//            A promise of the answer is one that is still on its way
//   storage  what localStorage holds beside a login's two entries (null: no login either)
//   confirm  (text) => true | false; without it every question is answered with yes
//
// What it gives: $(selector), $$(selector), click(target), choose(target, value) for a select,
// type(target, text), tick(target, on), run(ms), requests, dialogs, wentTo (addresses the page
// moved to), scrolledTo (elements it brought into view), files (what was offered for saving), errors,
// window.

'use strict';

const fs = require('fs');
const vm = require('vm');

// ---------------------------------------------------------------------------
// A page's text, out of the sketch
// ---------------------------------------------------------------------------

// A page constant's text, its raw-string pieces joined (as check_web_pages.py joins them).
function pageText(sketchText, name) {
  const head = new RegExp('const char ' + name + '\\[\\] PROGMEM\\s*=\\s*R"HTML\\(').exec(sketchText);
  if (!head) throw new Error(name + ' is not in the sketch');
  let pos = head.index + head[0].length;
  let text = '';
  for (;;) {
    const end = sketchText.indexOf(')HTML"', pos);
    if (end < 0) throw new Error(name + ' has no end');
    text += sketchText.slice(pos, end);
    pos = end + ')HTML"'.length;
    const next = /^\s*R"HTML\(/.exec(sketchText.slice(pos, pos + 200));
    if (!next) return text;
    pos += next[0].length;
  }
}

// ---------------------------------------------------------------------------
// Elements
// ---------------------------------------------------------------------------

const VOID_TAGS = new Set(['area', 'base', 'br', 'col', 'hr', 'img', 'input', 'link', 'meta', 'source', 'wbr']);
const RAW_TAGS = new Set(['script', 'style']);
const TEXT_TAGS = new Set(['textarea', 'title']);
// A new one of these ends the one that is open: its end tag may be left out.
const ENDED_BY = { option: ['option'], li: ['li'], tr: ['tr', 'td', 'th'], td: ['td', 'th'], th: ['td', 'th'] };
const ENTITIES = { amp: '&', lt: '<', gt: '>', quot: '"', apos: "'", nbsp: '\u00a0', times: '\u00d7',
                   middot: '\u00b7', bull: '\u2022', mdash: '\u2014', ndash: '\u2013', hellip: '\u2026',
                   deg: '\u00b0', larr: '\u2190', rarr: '\u2192', check: '\u2713', copy: '\u00a9' };

function decode(text) {
  return text.replace(/&(#x[0-9a-f]+|#\d+|\w+);/gi, (whole, name) => {
    if (name[0] === '#') {
      const code = /^#x/i.test(name) ? parseInt(name.slice(2), 16) : parseInt(name.slice(1), 10);
      return String.fromCodePoint(code);
    }
    return name in ENTITIES ? ENTITIES[name] : whole;
  });
}

const EMAIL_ADDRESS = new RegExp('^[a-zA-Z0-9.!#$%&\'*+/=?^_`{|}~-]+@' +
  '[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?(?:\\.[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?)*$');

const encode = (text) => String(text).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
const camel = (name) => name.replace(/-([a-z])/g, (_, c) => c.toUpperCase());
const dashed = (name) => name.replace(/[A-Z]/g, (c) => '-' + c.toLowerCase());

class Text {
  constructor(data) { this.data = String(data); this.parentNode = null; }
  get textContent() { return this.data; }
}

class ClassList {
  constructor(el) { this.el = el; }
  names() { return this.el.className.split(/\s+/).filter(Boolean); }
  contains(name) { return this.names().includes(name); }
  add(...names) { this.el.className = [...new Set([...this.names(), ...names])].join(' '); }
  remove(...names) { this.el.className = this.names().filter((n) => !names.includes(n)).join(' '); }
  toggle(name, force) {
    const on = force === undefined ? !this.contains(name) : !!force;
    if (on) this.add(name); else this.remove(name);
    return on;
  }
}

class Element {
  constructor(tag, page) {
    this.tagName = tag.toUpperCase();
    this.page = page;
    this.attributes = new Map();
    this.childNodes = [];
    this.parentNode = null;
    this.listeners = {};
    this.set = {};  // properties a script or a person has set: value, checked, disabled ...
    this.scrollTop = 0;
    this.scrollHeight = 0;
    this.clientHeight = 0;
    this.clientWidth = 0;
    this.offsetWidth = 0;
    this.dataset = new Proxy({}, {
      get: (_, name) => (typeof name === 'string' && this.attributes.has('data-' + dashed(name))
        ? this.attributes.get('data-' + dashed(name)) : undefined),
      set: (_, name, value) => { this.setAttribute('data-' + dashed(name), value); return true; },
      deleteProperty: (_, name) => { this.removeAttribute('data-' + dashed(name)); return true; },
      has: (_, name) => typeof name === 'string' && this.attributes.has('data-' + dashed(name)),
    });
    this.style = { setProperty(name, value) { this[camel(name)] = value; } };
    const style = this.style;
    Object.defineProperty(style, 'cssText', {
      get: () => style.text || '',
      set: (text) => {
        style.text = text;
        text.split(';').forEach((part) => {
          const at = part.indexOf(':');
          if (at > 0) style[camel(part.slice(0, at).trim())] = part.slice(at + 1).trim();
        });
      },
    });
  }

  // --- attributes ---
  getAttribute(name) { return this.attributes.has(name) ? this.attributes.get(name) : null; }
  hasAttribute(name) { return this.attributes.has(name); }
  setAttribute(name, value) {
    this.attributes.set(name, String(value));
    if (name === 'style') this.style.cssText = String(value);
  }
  removeAttribute(name) { this.attributes.delete(name); }
  get id() { return this.getAttribute('id') || ''; }
  set id(v) { this.setAttribute('id', v); }
  get className() { return this.getAttribute('class') || ''; }
  set className(v) { this.setAttribute('class', v); }
  get classList() { return new ClassList(this); }

  // --- the tree ---
  get children() { return this.childNodes.filter((n) => n instanceof Element); }
  get firstElementChild() { return this.children[0] || null; }
  get lastElementChild() { return this.children[this.children.length - 1] || null; }
  get firstChild() { return this.childNodes[0] || null; }
  get parentElement() { return this.parentNode; }
  sibling(step) {
    const all = this.parentNode ? this.parentNode.children : [];
    return all[all.indexOf(this) + step] || null;
  }
  get nextElementSibling() { return this.sibling(1); }
  get previousElementSibling() { return this.sibling(-1); }
  appendChild(node) { return this.insertBefore(node, null); }
  append(...nodes) { nodes.forEach((n) => this.appendChild(typeof n === 'string' ? new Text(n) : n)); }
  insertBefore(node, before) {
    if (node.parentNode) node.parentNode.removeChild(node);
    const at = before ? this.childNodes.indexOf(before) : this.childNodes.length;
    this.childNodes.splice(at < 0 ? this.childNodes.length : at, 0, node);
    node.parentNode = this;
    if (this.tagName === 'SELECT') delete this.set.none;  // it chooses its first option again
    return node;
  }
  removeChild(node) {
    this.childNodes = this.childNodes.filter((n) => n !== node);
    node.parentNode = null;
    return node;
  }
  remove() { if (this.parentNode) this.parentNode.removeChild(this); }
  contains(node) {
    for (let n = node; n; n = n.parentNode) if (n === this) return true;
    return false;
  }
  cloneNode(deep) {
    const copy = new Element(this.tagName.toLowerCase(), this.page);
    this.attributes.forEach((v, k) => copy.setAttribute(k, v));
    if (deep) this.childNodes.forEach((n) => copy.appendChild(n instanceof Text ? new Text(n.data) : n.cloneNode(true)));
    return copy;
  }
  get textContent() { return this.childNodes.map((n) => n.textContent).join(''); }
  set textContent(v) {
    this.childNodes.forEach((n) => { n.parentNode = null; });
    this.childNodes = [];
    if (v !== null && v !== undefined && String(v) !== '') this.appendChild(new Text(v));
  }
  get innerText() { return this.textContent; }
  set innerText(v) { this.textContent = v; }
  get innerHTML() {
    return this.childNodes.map((n) => (n instanceof Text ? encode(n.data) : n.outerHTML)).join('');
  }
  set innerHTML(v) {
    this.textContent = '';
    parseInto(this, String(v), this.page);
  }
  insertAdjacentElement(where, node) {
    if (where === 'beforebegin') return this.parentNode.insertBefore(node, this);
    if (where === 'afterbegin') return this.insertBefore(node, this.firstChild);
    if (where === 'beforeend') return this.appendChild(node);
    const all = this.parentNode.childNodes;
    return this.parentNode.insertBefore(node, all[all.indexOf(this) + 1] || null);
  }
  get outerHTML() {
    const tag = this.tagName.toLowerCase();
    const attributes = [...this.attributes].map(([k, v]) => ' ' + k + '="' + encode(v).replace(/"/g, '&quot;') + '"');
    return '<' + tag + attributes.join('') + '>' + (VOID_TAGS.has(tag) ? '' : this.innerHTML + '</' + tag + '>');
  }
  everyElement() { return this.children.flatMap((c) => [c, ...c.everyElement()]); }
  matches(selector) { return parseSelector(selector).some((chain) => matchesChain(this, chain)); }
  closest(selector) {
    for (let n = this; n instanceof Element; n = n.parentNode) if (n.matches(selector)) return n;
    return null;
  }
  querySelectorAll(selector) {
    const chains = parseSelector(selector);
    return this.everyElement().filter((el) => chains.some((chain) => matchesChain(el, chain)));
  }
  querySelector(selector) { return this.querySelectorAll(selector)[0] || null; }

  // --- form fields ---
  get type() { return this.getAttribute('type') || (this.tagName === 'BUTTON' ? 'submit' : this.tagName === 'INPUT' ? 'text' : ''); }
  set type(v) { this.setAttribute('type', v); }
  get options() { return this.everyElement().filter((e) => e.tagName === 'OPTION'); }
  get chosen() {
    const all = this.options;
    if (this.set.none) return null;
    return all.filter((o) => o.selected).pop() || all.find((o) => !o.disabled) || null;
  }
  get selectedIndex() { return this.options.indexOf(this.chosen); }
  set selectedIndex(i) { this.choose(this.options[i]); }
  choose(option) {
    this.options.forEach((o) => { o.set.selected = o === option; });
    this.set.none = !option;
  }
  get selected() { return 'selected' in this.set ? this.set.selected : this.hasAttribute('selected'); }
  set selected(v) {
    const select = this.closest('select');
    if (v && select) select.choose(this); else this.set.selected = !!v;
  }
  get text() { return this.textContent.trim(); }
  get value() {
    if (this.tagName === 'SELECT') return this.chosen ? this.chosen.value : '';
    if (this.tagName === 'OPTION') return this.hasAttribute('value') ? this.getAttribute('value') : this.text;
    if ('value' in this.set) return this.set.value;
    if (this.tagName === 'TEXTAREA') return this.textContent;
    if (this.type === 'checkbox' || this.type === 'radio') return this.getAttribute('value') || 'on';
    return this.getAttribute('value') || '';
  }
  set value(v) {
    if (this.tagName === 'SELECT') { this.choose(this.options.find((o) => o.value === String(v))); return; }
    if (this.tagName === 'OPTION') { this.setAttribute('value', v); return; }
    const text = v === null || v === undefined ? '' : String(v);
    this.set.value = this.type === 'number' && !/^-?(\d+\.?\d*|\.\d+)(e[+-]?\d+)?$/i.test(text) ? '' : text;
  }
  get checked() { return 'checked' in this.set ? this.set.checked : this.hasAttribute('checked'); }
  set checked(v) {
    if (v && this.type === 'radio') {
      this.page.root.querySelectorAll('input[name="' + this.getAttribute('name') + '"]').forEach((r) => { r.set.checked = false; });
    }
    this.set.checked = !!v;
  }
  get files() { return this.set.files || []; }
  get form() { return this.closest('form'); }
  reset() {
    this.everyElement().forEach((e) => { ['value', 'checked', 'none'].forEach((k) => delete e.set[k]); if (e.tagName === 'OPTION') delete e.set.selected; });
  }
  // As far as the pages ask: a required field, and an email address by the HTML standard's rule.
  checkValidity() {
    if (this.value === '') return !this.required;
    return this.type !== 'email' || EMAIL_ADDRESS.test(this.value);
  }
  focus() { this.page.document.activeElement = this; }
  blur() {}
  select() {}
  scrollIntoView() { this.page.scrolledTo.push(this); }
  getBoundingClientRect() { return { left: 0, top: 0, right: 0, bottom: 0, width: 0, height: 0 }; }
  // A drawing that takes every call and shows nothing.
  getContext() {
    const nothing = () => ({ addColorStop() {}, width: 0 });
    return new Proxy({ canvas: this }, {
      get: (kept, name) => (name in kept ? kept[name] : nothing),
      set: (kept, name, value) => { kept[name] = value; return true; },
    });
  }

  // --- events ---
  addEventListener(type, fn) { (this.listeners[type] = this.listeners[type] || []).push(fn); }
  removeEventListener(type, fn) { this.listeners[type] = (this.listeners[type] || []).filter((f) => f !== fn); }
  // Runs the listeners of this element and of those around it; true if none said preventDefault().
  dispatch(type, more) {
    const event = Object.assign({
      type, target: this, defaultPrevented: false, stopped: false,
      preventDefault() { this.defaultPrevented = true; }, stopPropagation() { this.stopped = true; },
    }, more);
    for (let at = this; at && !event.stopped; at = at.parentNode || (at === this.page.document ? null : this.page.document)) {
      event.currentTarget = at;
      (at.listeners[type] || []).slice().forEach((fn) => fn.call(at, event));
      const inline = at['on' + type] || (at instanceof Element && at.hasAttribute('on' + type) &&
        vm.runInContext('(function(event){' + at.getAttribute('on' + type) + '})', this.page.window));
      if (inline) inline.call(at, event);
    }
    return !event.defaultPrevented;
  }
  click() {
    if (this.disabled) return;
    const box = this.tagName === 'INPUT' && this.type === 'checkbox';
    if (box) this.set.checked = !this.checked;
    if (this.tagName === 'INPUT' && this.type === 'radio') this.checked = true;
    const go = this.dispatch('click');
    if (box || this.type === 'radio') this.dispatch('change');
    if (go && this.tagName === 'BUTTON' && this.type === 'submit' && this.form) this.form.dispatch('submit');
    if (this.tagName === 'A' && go && this.hasAttribute('download')) this.page.files.push({ name: this.getAttribute('download'), href: this.getAttribute('href') });
    else if (this.tagName === 'A' && go && this.hasAttribute('href')) this.page.goTo(this.getAttribute('href'));
  }
}

// Properties that stand for an attribute of the same name.
['title', 'href', 'src', 'name', 'placeholder', 'download', 'target', 'label', 'min', 'max', 'step'].forEach((name) => {
  Object.defineProperty(Element.prototype, name, {
    get() { return this.getAttribute(name) || ''; }, set(v) { this.setAttribute(name, v); },
  });
});
['disabled', 'hidden', 'readOnly', 'required', 'open'].forEach((name) => {
  Object.defineProperty(Element.prototype, name, {
    get() { return this.hasAttribute(name.toLowerCase()); },
    set(v) { if (v) this.setAttribute(name.toLowerCase(), ''); else this.removeAttribute(name.toLowerCase()); },
  });
});

function parseInto(parent, html, page) {
  let at = parent;
  const tag = /<!--[\s\S]*?-->|<![^>]*>|<\/([a-z][\w-]*)\s*>|<([a-z][\w-]*)((?:\s+[^\s=>\/"']+(?:\s*=\s*(?:"[^"]*"|'[^']*'|[^\s"'>]+))?|\s*\/(?=>)|\s+)*)>/gi;
  let last = 0;
  let m;
  const text = (end) => { if (end > last) at.appendChild(new Text(decode(html.slice(last, end)))); };
  while ((m = tag.exec(html)) !== null) {
    text(m.index);
    last = tag.lastIndex;
    if (m[1]) {
      const name = m[1].toUpperCase();
      for (let n = at; n && n !== parent; n = n.parentNode) if (n.tagName === name) { at = n.parentNode; break; }
    } else if (m[2]) {
      const name = m[2].toLowerCase();
      while (at !== parent && (ENDED_BY[name] || []).includes(at.tagName.toLowerCase())) at = at.parentNode;
      const el = new Element(name, page);
      for (const a of m[3].matchAll(/([^\s=>\/"']+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>]+)))?/g)) {
        el.setAttribute(a[1].toLowerCase(), decode(a[2] !== undefined ? a[2] : a[3] !== undefined ? a[3] : a[4] || ''));
      }
      at.appendChild(el);
      if (RAW_TAGS.has(name) || TEXT_TAGS.has(name)) {
        const close = new RegExp('</' + name + '\\s*>', 'ig');
        close.lastIndex = last;
        const end = close.exec(html);
        const inside = html.slice(last, end ? end.index : html.length);
        if (inside) el.appendChild(new Text(RAW_TAGS.has(name) ? inside : decode(inside)));
        last = tag.lastIndex = end ? close.lastIndex : html.length;
      } else if (!VOID_TAGS.has(name)) {
        at = el;
      }
    }
  }
  text(html.length);
}

// 'a.b[c="d"] > e, f' as a list of chains, the last part first: [{ test, link }, ...]
const selectors = new Map();
function parseSelector(selector) {
  if (selectors.has(selector)) return selectors.get(selector);
  const chains = [];
  let rest = selector.trim();
  let chain = [];
  let link = null;
  while (rest) {
    const m = /^(\s*[>,]\s*|\s+)?((?:\*|[\w-]+|#[\w-]+|\.[\w-]+|\[[\w-]+(?:\s*[~^$*]?=\s*(?:"[^"]*"|'[^']*'|[\w-]+))?\]|:not\([^)]*\)|:[\w-]+)+)/.exec(rest);
    if (!m) throw new Error('selector not known here: ' + selector);
    const between = (m[1] || '').trim();
    if (between === ',') { chains.push(chain); chain = []; link = null; } else if (m[1]) link = between || ' ';
    const tests = [];
    m[2].replace(/\*|#[\w-]+|\.[\w-]+|\[([\w-]+)(?:\s*(\^|\*)?=\s*(?:"([^"]*)"|'([^']*)'|([\w-]+)))?\]|:not\(([^)]*)\)|:[\w-]+|[\w-]+/g, (part, name, kind, a, b, c, not) => {
      const value = a !== undefined ? a : b !== undefined ? b : c;
      if (part === '*') return '';
      if (part[0] === '#') tests.push((e) => e.id === part.slice(1));
      else if (part[0] === '.') tests.push((e) => e.classList.contains(part.slice(1)));
      else if (part[0] === '[') {
        tests.push((e) => (name in { checked: 1, disabled: 1 } ? e[name] : e.hasAttribute(name)) && (value === undefined ||
          (kind === '^' ? e.getAttribute(name).startsWith(value) : kind === '*' ? e.getAttribute(name).includes(value) : e.getAttribute(name) === value)));
      } else if (part.startsWith(':not(')) tests.push((e) => !e.matches(not));
      else if (part === ':checked') tests.push((e) => (e.tagName === 'OPTION' ? e.selected : e.checked));
      else if (part === ':disabled') tests.push((e) => e.disabled);
      else if (part[0] === ':') throw new Error('selector not known here: ' + part);
      else tests.push((e) => e.tagName === part.toUpperCase());
      return '';
    });
    chain.unshift({ test: (e) => tests.every((t) => t(e)), link: chain.length ? link : null });
    rest = rest.slice(m[0].length);
  }
  chains.push(chain);
  selectors.set(selector, chains);
  return chains;
}

function matchesChain(el, chain, i = 0) {
  if (!chain[i].test(el)) return false;
  if (i + 1 === chain.length) return true;
  for (let n = el.parentNode; n instanceof Element; n = n.parentNode) {
    if (matchesChain(n, chain, i + 1)) return true;
    if (chain[i].link === '>') return false;
  }
  return false;
}

// ---------------------------------------------------------------------------
// The browser
// ---------------------------------------------------------------------------

const PAGES = new Map();  // sketch file -> its text

async function open(sketch, name, options = {}) {
  if (!PAGES.has(sketch)) PAGES.set(sketch, fs.readFileSync(sketch, 'utf8'));
  const origin = 'http://server';
  const start = new URL(options.url || '/', origin);
  const page = { requests: [], dialogs: [], wentTo: [], scrolledTo: [], files: [], errors: [], now: (options.now || 1766300000) * 1000 };

  // --- time: stands still until run() ---
  let timers = [];
  let lastTimer = 0;
  const addTimer = (fn, ms, every) => {
    timers.push({ id: ++lastTimer, at: page.now + Math.max(0, Number(ms) || 0), every: every ? Math.max(1, Number(ms)) : 0, fn });
    return lastTimer;
  };
  const dropTimer = (id) => { timers = timers.filter((t) => t.id !== id); };
  const settle = async () => { for (let i = 0; i < 12; i++) await new Promise((r) => setImmediate(r)); };
  page.run = async (ms) => {
    const end = page.now + ms;
    for (;;) {
      await settle();
      const next = timers.filter((t) => t.at <= end).sort((a, b) => a.at - b.at || a.id - b.id)[0];
      if (!next) break;
      page.now = Math.max(page.now, next.at);
      if (next.every) next.at += next.every; else dropTimer(next.id);
      next.fn();
    }
    page.now = end;
    await settle();
  };

  // --- the window ---
  const store = new Map(options.storage === null ? [] : [['tankalarm_token', 'x'], ['tankalarm_session', 'session'], ...Object.entries(options.storage || {})]);
  page.goTo = (to) => { page.wentTo.push(String(to)); };
  const location = {
    get href() { return start.href; }, set href(to) { page.goTo(to); },
    origin, host: start.host, hostname: start.hostname, protocol: 'http:',
    pathname: start.pathname, search: start.search, hash: start.hash,
    assign: page.goTo, replace: page.goTo, reload: () => page.goTo('reload'),
  };
  const blobs = [];
  class PageURL extends URL {
    static createObjectURL(blob) { blobs.push(blob); return 'blob:' + (blobs.length - 1); }
    static revokeObjectURL() {}
  }
  class PageDate extends Date {
    constructor(...args) { if (args.length) super(...args); else super(page.now); }
    static now() { return page.now; }
  }
  const body = (sent) => { try { return JSON.parse(sent); } catch (e) { return sent; } };
  const window = {
    console: { log() {}, info() {}, warn() {}, debug() {}, error() {} },
    location, PageDate, Date: PageDate, URL: PageURL, URLSearchParams, Headers, AbortController, Blob, TextEncoder, TextDecoder,
    navigator: { language: 'en-US', userAgent: 'small browser' },
    localStorage: { getItem: (k) => (store.has(k) ? store.get(k) : null), setItem: (k, v) => { store.set(k, String(v)); }, removeItem: (k) => { store.delete(k); } },
    setTimeout: (fn, ms) => addTimer(fn, ms, false), setInterval: (fn, ms) => addTimer(fn, ms, true),
    clearTimeout: dropTimer, clearInterval: dropTimer, requestAnimationFrame: (fn) => addTimer(fn, 16, false),
    matchMedia: () => ({ matches: false, addEventListener() {}, addListener() {} }),
    getComputedStyle: () => ({ getPropertyValue: () => '' }),
    confirm: (text) => { page.dialogs.push(text); return options.confirm ? options.confirm(text) : true; },
    alert: (text) => { page.dialogs.push(text); },
    prompt: (text) => { page.dialogs.push(text); return null; },
    scrollTo() {},
    fetch: async (address, init = {}) => {
      const url = new URL(address, origin);
      const headers = {};
      new Headers(init.headers || {}).forEach((v, k) => { headers[k] = v; });
      const request = { method: init.method || 'GET', path: url.pathname, query: url.searchParams, body: body(init.body), headers };
      page.requests.push(request);
      const answer = (options.answer && await options.answer(request)) || { status: 404, text: 'Not Found' };
      if (answer.lost) throw new TypeError('Failed to fetch');
      const text = answer.json !== undefined ? JSON.stringify(answer.json) : answer.text || '';
      return new Response(text, { status: answer.status || 200 });
    },
  };
  window.window = window.self = window;
  page.window = vm.createContext(window);

  // --- the document ---
  page.root = new Element('#root', page);
  parseInto(page.root, pageText(PAGES.get(sketch), name), page);
  const document = {
    page, listeners: {}, hidden: false, visibilityState: 'visible', readyState: 'complete', activeElement: null, cookie: '',
    documentElement: page.root.querySelector('html'), body: page.root.querySelector('body'), head: page.root.querySelector('head'),
    getElementById: (id) => page.root.everyElement().find((e) => e.id === id) || null,
    querySelector: (s) => page.root.querySelector(s), querySelectorAll: (s) => page.root.querySelectorAll(s),
    createElement: (tag) => new Element(tag, page), createTextNode: (text) => new Text(text),
    addEventListener: Element.prototype.addEventListener, removeEventListener: Element.prototype.removeEventListener,
    dispatch: Element.prototype.dispatch, execCommand: () => true,
  };
  page.document = window.document = document;
  window.addEventListener = (type, fn) => document.addEventListener(type, fn);
  window.removeEventListener = (type, fn) => document.removeEventListener(type, fn);

  // --- what a test does ---
  page.$$ = (selector) => page.root.querySelectorAll(selector);
  page.$ = (selector) => {
    const found = page.root.querySelector(selector);
    if (!found) throw new Error('nothing on the page matches ' + selector);
    return found;
  };
  const one = (target) => (typeof target === 'string' ? page.$(target) : target);
  page.click = async (target) => { one(target).click(); await settle(); };
  page.choose = async (target, value) => {
    const select = one(target);
    if (!select.options.some((o) => o.value === String(value))) throw new Error('no option ' + value + ' in ' + target);
    select.value = value; select.dispatch('input'); select.dispatch('change'); await settle();
  };
  // As a browser does it: what is typed or pasted stops at the field's maxlength, without a word.
  page.type = async (target, text) => {
    const field = one(target);
    const max = field.getAttribute('maxlength');
    field.value = max === null || max === '' ? text : String(text).slice(0, Number(max));
    field.dispatch('input'); field.dispatch('change'); await settle();
  };
  page.tick = async (target, on) => { if (one(target).checked !== !!on) await page.click(target); };
  page.sent = (method, path) => page.requests.filter((r) => r.method === method && r.path === path);
  page.savedText = async (i) => { const file = page.files[i]; return blobs[Number(file.href.slice(5))].text(); };

  // --- run it ---
  const unhandled = (e) => { page.errors.push(String((e && e.stack) || e)); };
  process.on('unhandledRejection', unhandled);
  page.close = () => { process.removeListener('unhandledRejection', unhandled); timers = []; };
  for (const script of page.root.querySelectorAll('script')) {
    if (script.hasAttribute('src')) continue;
    try { vm.runInContext(script.textContent, page.window, { filename: name }); } catch (e) { unhandled(e); }
    await settle();
  }
  document.dispatch('DOMContentLoaded');
  document.dispatch('load');
  await settle();
  return page;
}

module.exports = { open };
