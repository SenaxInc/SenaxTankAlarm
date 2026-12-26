// Host test of how the server's pages show a sensor's 24 hour change (see README.md).
//
//   node day_change_pages_test.js [path/to/TankAlarm-112025-Server-BluesOpta.ino]
//
// The server leaves a sensor's change ("d") out where it has no figure: on a sensor's first day,
// after a silence, beside a faulted reading, for a float switch (sensorChange24h() in the sketch,
// which day_change_test.cpp tests). This checks what the dashboard's cards and the site page's
// rows then show: the figure with its sign and unit where there is one, and nothing in its place
// where there is none.
//
// The dashboard (DASHBOARD_HTML) and the site page (SITE_CONFIG_HTML) are read out of the sketch,
// so the test runs the scripts the server serves. Each runs in a node `vm` context with a small
// stand-in for the browser, the one of ../monitorless_client/monitorless_pages_test.js: elements
// that keep what the script writes into them, a fetch that answers /api/clients with the test's
// list, and a clock the test sets. A line is added at the start of the page's script (one
// function that evaluates a name inside it), so the test can call the script's own functions
// after it has loaded.

'use strict';

const fs = require('fs');
const path = require('path');
const vm = require('vm');

const SKETCH = path.resolve(process.argv[2] ||
  path.join(__dirname, '../../../TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino'));

let checks = 0;
let failures = 0;

function check(name, ok, detail) {
  checks++;
  if (!ok) {
    failures++;
    console.log('FAIL ' + name + (detail !== undefined ? ': ' + detail : ''));
  }
}

function checkEq(name, actual, expected) {
  check(name, actual === expected, 'got ' + JSON.stringify(actual) + ', expected ' + JSON.stringify(expected));
}

function checkHas(name, text, part) {
  check(name, typeof text === 'string' && text.indexOf(part) >= 0,
        JSON.stringify(part) + ' not in ' + JSON.stringify(text));
}

function checkHasNot(name, text, part) {
  check(name, typeof text === 'string' && text.indexOf(part) < 0, JSON.stringify(part) + ' in ' + JSON.stringify(text));
}

// ---------------------------------------------------------------------------
// The pages, out of the sketch
// ---------------------------------------------------------------------------

const sketchText = fs.readFileSync(SKETCH, 'utf8');

// A page constant's text, its raw-string pieces joined (as check_web_pages.py joins them).
function pageText(name) {
  const head = new RegExp('const char ' + name + '\\[\\] PROGMEM\\s*=\\s*R"HTML\\(');
  const m = head.exec(sketchText);
  if (!m) throw new Error(name + ' not found in ' + SKETCH);
  let pos = m.index + m[0].length;
  let text = '';
  for (;;) {
    const end = sketchText.indexOf(')HTML"', pos);
    if (end < 0) throw new Error(name + ' is not terminated');
    text += sketchText.slice(pos, end);
    pos = end + ')HTML"'.length;
    const next = /^\s*R"HTML\(/.exec(sketchText.slice(pos));
    if (!next) return text;
    pos += next[0].length;
  }
}

// The page's own script (its longest inline one), with the hook added at the start of the function
// that wraps it: __ev(name) evaluates name inside that function, where its functions are.
function pageScript(name) {
  const scripts = [];
  const re = /<script(?![^>]*\bsrc=)[^>]*>([\s\S]*?)<\/script>/g;
  const page = pageText(name);
  let m;
  while ((m = re.exec(page)) !== null) scripts.push(m[1]);
  if (!scripts.length) throw new Error('no script in ' + name);
  const script = scripts.reduce((a, b) => (b.length > a.length ? b : a));
  const open = /^\s*\((?:async\s*)?(?:\(\s*\)\s*=>|function\s*\(\s*\))\s*\{/.exec(script);
  if (!open) throw new Error(name + "'s script does not begin with a function called at once: update this test");
  return script.slice(0, open[0].length) + 'globalThis.__ev=function(s){return eval(s);};' +
         script.slice(open[0].length);
}

// ---------------------------------------------------------------------------
// A stand-in for the browser
// ---------------------------------------------------------------------------

class FakeClassList {
  constructor(el) { this.el = el; }
  names() { return String(this.el.className).split(/\s+/).filter(Boolean); }
  add(...names) {
    const list = this.names();
    names.forEach(n => { if (list.indexOf(n) < 0) list.push(n); });
    this.el.className = list.join(' ');
  }
  remove(...names) { this.el.className = this.names().filter(n => names.indexOf(n) < 0).join(' '); }
  toggle(n, force) {
    const want = force === undefined ? !this.contains(n) : !!force;
    if (want) this.add(n); else this.remove(n);
    return want;
  }
  contains(n) { return this.names().indexOf(n) >= 0; }
}

// An element keeps the markup set into it and the elements added to it (the pages here do one or
// the other with an element, never both), and the listeners added to it.
class FakeElement {
  constructor(tag, id) {
    this.tagName = String(tag || 'div').toUpperCase();
    this.id = id || '';
    this.className = '';
    this.children = [];
    this.parentNode = null;
    this.style = {};
    this.dataset = {};
    this.attributes = {};
    this.listeners = {};
    this.textContent = '';
    this.value = '';
    this.title = '';
    this.href = '';
    this.disabled = false;
    this.checked = false;
    this.html = '';
  }
  get innerHTML() { return this.html; }
  set innerHTML(v) { this.html = String(v); this.children = []; }
  get classList() { return new FakeClassList(this); }
  appendChild(child) { this.children.push(child); child.parentNode = this; return child; }
  insertBefore(child) { return this.appendChild(child); }
  removeChild(child) { this.children = this.children.filter(c => c !== child); return child; }
  remove() { if (this.parentNode) this.parentNode.removeChild(this); }
  addEventListener(type, fn) { (this.listeners[type] = this.listeners[type] || []).push(fn); }
  removeEventListener() {}
  dispatch(type) {
    (this.listeners[type] || []).forEach(fn => fn({ type, target: this, preventDefault() {}, stopPropagation() {} }));
  }
  click() { this.dispatch('click'); }
  setAttribute(n, v) { this.attributes[n] = String(v); }
  getAttribute(n) { return Object.prototype.hasOwnProperty.call(this.attributes, n) ? this.attributes[n] : null; }
  removeAttribute(n) { delete this.attributes[n]; }
  // Only '.class' is asked for here.
  querySelectorAll(sel) {
    const m = /^\.([\w-]+)$/.exec(sel);
    const found = [];
    const walk = el => el.children.forEach(c => { if (m && c.classList.contains(m[1])) found.push(c); walk(c); });
    walk(this);
    return found;
  }
  querySelector(sel) { return this.querySelectorAll(sel)[0] || null; }
  closest() { return null; }
  focus() {}
  blur() {}
  scrollIntoView() {}
  insertAdjacentHTML(where, html) { this.html += html; }
  getBoundingClientRect() { return { top: 0, left: 0, right: 0, bottom: 0, width: 0, height: 0 }; }
}

// Every element under root (root included) that has the class.
function withClass(root, cls) {
  const found = root.classList.contains(cls) ? [root] : [];
  return found.concat(root.querySelectorAll('.' + cls));
}

// Loads a page's script in a fresh context. The clock reads `now` (seconds); fetch answers
// /api/clients with what page.api holds when it is asked (and nothing, for good, while it holds
// null, as it does while the page loads), and every other address with nothing.
function loadPage(name, now, search) {
  const byId = {};
  const store = { tankalarm_token: 'test-token', tankalarm_session: 'test-session' };
  const page = { api: null, errors: [], fetched: [] };
  const never = () => new Promise(() => {});
  let timers = 0;
  const sandbox = {
    console: {
      log() {},
      info() {},
      warn() {},
      error(...args) { page.errors.push(args.map(String).join(' ')); },
    },
    setTimeout: () => ++timers,
    setInterval: () => ++timers,
    clearTimeout() {},
    clearInterval() {},
    requestAnimationFrame: () => ++timers,
    AbortController,
    URLSearchParams,
    URL,
    Headers: class Headers { set() {} },
    localStorage: {
      getItem: k => (Object.prototype.hasOwnProperty.call(store, k) ? store[k] : null),
      setItem: (k, v) => { store[k] = String(v); },
      removeItem: k => { delete store[k]; },
    },
    navigator: { clipboard: { writeText: () => Promise.resolve() } },
    location: { search: search || '', pathname: '/', href: '', reload() {} },
    confirm: () => false,
    alert() {},
    matchMedia: () => ({ matches: false, addEventListener() {}, addListener() {} }),
    getComputedStyle: () => ({ getPropertyValue: () => '' }),
    addEventListener() {},
    removeEventListener() {},
    innerWidth: 1280,
    document: {
      hidden: false,
      title: '',
      body: new FakeElement('body'),
      documentElement: new FakeElement('html'),
      getElementById(id) { return byId[id] || (byId[id] = new FakeElement('div', id)); },
      createElement: tag => new FakeElement(tag),
      querySelector: () => null,
      querySelectorAll: () => [],
      addEventListener() {},
      removeEventListener() {},
    },
    fetch(url) {
      page.fetched.push(String(url));
      if (String(url).indexOf('/api/clients') === 0 && page.api) {
        const body = JSON.stringify(page.api);
        return Promise.resolve({ ok: true, status: 200, json: () => Promise.resolve(JSON.parse(body)),
                                 text: () => Promise.resolve(body) });
      }
      return never();
    },
  };
  sandbox.window = sandbox;
  sandbox.self = sandbox;
  const context = vm.createContext(sandbox);
  vm.runInContext('Date.now=function(){return ' + now * 1000 + ';};', context);
  vm.runInContext(pageScript(name), context, { filename: name + '.js' });
  if (typeof sandbox.__ev !== 'function') throw new Error(name + ': the hook did not run');
  page.ev = sandbox.__ev;
  page.byId = id => sandbox.document.getElementById(id);
  return page;
}

// ---------------------------------------------------------------------------
// The list the pages are given
// ---------------------------------------------------------------------------

const NOW = 1797500000;
const SITE = 'Wellsite';
const UID = 'dev:860000000000001';

// What /api/clients?summary=1 gives (sendClientDataJson()) for one client with eight sensors. Each
// reading is 10 minutes old; two sensors have given none yet.
function sensor(fields) {
  return Object.assign({ a: false, at: '', u: NOW - 600, ot: 'tank', mu: 'inches' }, fields);
}

function clientList() {
  return {
    srv: { n: 'Test server' },
    si: 'dev:server',
    cs: [
      { c: UID, s: SITE, a: false, u: NOW - 600, n: 'Wellhead', k: 1, l: 33.3, fv: '2.3.0', ot: 'gas', mu: 'psi', tc: 6,
        ts: [
          // A pressure that rose over the day, as a float of the server's (0.4 is not one)
          sensor({ n: 'Wellhead', k: 1, l: 33.3, ot: 'gas', mu: 'psi', st: 'currentLoop', ma: 14.66, d: 0.4000015 }),
          // A level that fell,
          sensor({ n: 'Tank A', k: 2, l: 41.0, d: -2.04 }),
          // one that is where it was a day earlier: a figure of 0 is a figure,
          sensor({ n: 'Tank B', k: 3, l: 20.0, d: 0 }),
          // and one with no figure: its first day, or its first day after a silence.
          sensor({ n: 'Tank C', k: 4, l: 55.5 }),
          // A faulted reading and a float switch have none either.
          sensor({ n: 'Tank D', k: 5, l: 0, st: 'currentLoop', flt: 'read_fail' }),
          sensor({ n: 'High Float', k: 6, l: 1, st: 'digital' }),
          // Two that the server knows from the daily report's list of alarms alone: their level is
          // null (a record's NaN), which is not an empty tank, and not a float that is OFF.
          sensor({ n: 'New Tank', k: 7, l: null, a: true, at: 'high' }),
          sensor({ n: 'New Float', k: 8, l: null, st: 'digital', a: true, at: 'triggered' }),
        ] },
    ],
  };
}

const WITH_FIGURE = [
  ['Wellhead', 'pos', '+0.4 psi/24h'],
  ['Tank A', 'neg', '-2.0 in/24h'],
  ['Tank B', 'pos', '+0.0 in/24h'],
];
// Each with what the dashboard and the site page show in place of nothing: a tank's level stands on
// the dashboard in feet and inches
const WITHOUT_FIGURE = [
  ['Tank C', '4\' 7.5"', '55.5'],
  ['Tank D', 'FAULT', 'FAULT'],
  ['High Float', 'ON', 'ON'],
  ['New Tank', '--', '--'],
  ['New Float', '--', '--'],
];

// ---------------------------------------------------------------------------
// Dashboard
// ---------------------------------------------------------------------------

function testDashboard() {
  const page = loadPage('DASHBOARD_HTML', NOW, '');
  page.ev('applyServerData')(clientList());
  const cards = withClass(page.byId('siteContainer'), 'data-card');
  checkEq('dashboard: a card for each sensor', cards.length, 8);
  const card = name => {
    const found = cards.filter(c => c.innerHTML.indexOf('<div class="dc-name">' + name + '</div>') >= 0);
    check('dashboard: one card for ' + name, found.length === 1, found.length + ' cards');
    return found.length ? found[0].innerHTML : '';
  };

  WITH_FIGURE.forEach(([name, cls, text]) => {
    const html = card(name);
    checkHas('dashboard: ' + name + ' shows its change', html, '<span class="dc-change ' + cls + '">' + text + '</span>');
    checkEq('dashboard: ' + name + ' shows it once', html.split('/24h').length - 1, 1);
  });
  WITHOUT_FIGURE.forEach(([name, shown]) => {
    const html = card(name);
    checkHas('dashboard: ' + name + ' shows its reading', html, shown);
    if (shown === '--') ['0.0', 'OFF'].forEach(word => checkHasNot('dashboard: ' + name + ' shows none', html, word));
    checkHasNot('dashboard: ' + name + ' shows no change', html, '/24h');
    checkHasNot('dashboard: ' + name + ' has no place for one', html, 'dc-change');
    // Nothing stands in for the figure that is not there
    ['undefined', 'NaN', 'null'].forEach(word => checkHasNot('dashboard: ' + name + ': no "' + word + '"', html, word));
  });

  checkEq('dashboard: no error', page.errors.join(' | '), '');
}

// ---------------------------------------------------------------------------
// Site page
// ---------------------------------------------------------------------------

async function testSitePage() {
  const page = loadPage('SITE_CONFIG_HTML', NOW, '?site=' + encodeURIComponent(SITE));
  page.api = clientList();
  await page.ev('loadSiteData')();
  const cards = withClass(page.byId('clientGrid'), 'client-card');
  checkEq('site page: one card for the client', cards.length, 1);
  const rows = (cards.length ? cards[0].innerHTML : '').split(/<div class="sensor-row(?: alarm)?">/).slice(1);
  checkEq('site page: a row for each sensor', rows.length, 8);
  const row = name => {
    const found = rows.filter(r => r.indexOf('<strong>' + name + '</strong>') >= 0);
    check('site page: one row for ' + name, found.length === 1, found.length + ' rows');
    return found.length ? found[0] : '';
  };

  WITH_FIGURE.forEach(([name, , text]) => {
    const html = row(name);
    checkHas('site page: ' + name + ' shows its change', html, '>' + text + '</span>');
    checkEq('site page: ' + name + ' shows it once', html.split('/24h').length - 1, 1);
  });
  WITHOUT_FIGURE.forEach(([name, , shown]) => {
    const html = row(name);
    checkHas('site page: ' + name + ' shows its reading', html, '>' + shown + '</span>');
    if (shown === '--') ['0.0', 'OFF'].forEach(word => checkHasNot('site page: ' + name + ' shows none', html, word));
    checkHasNot('site page: ' + name + ' shows no change', html, '/24h');
    ['undefined', 'NaN', 'null'].forEach(word => checkHasNot('site page: ' + name + ': no "' + word + '"', html, word));
  });

  checkEq('site page: no error', page.errors.join(' | '), '');
}

(async () => {
  for (const test of [testDashboard, testSitePage]) {
    try {
      await test();
    } catch (err) {
      check(test.name + ' ran', false, err && err.stack ? err.stack : String(err));
    }
  }
  console.log('day_change_pages: ' + checks + ' checks, ' + failures + ' failures');
  process.exit(failures === 0 ? 0 : 1);
})();
