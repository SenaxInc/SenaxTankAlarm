// Host test of what three of the server's pages show of a client's power and signal (see README.md).
//
//   node power_pages_test.js [path/to/TankAlarm-112025-Server-BluesOpta.ino]
//
//   Server Settings (SERVER_SETTINGS_HTML): the list "Admin Email Recipients", the contacts who get
//     the emails about a client's power, and how a tick is saved.
//   Dashboard (DASHBOARD_HTML) and client console (CLIENT_CONSOLE_HTML): a client's cellular signal,
//     which the server hands them only while it is especially weak.
//
// The pages are read out of the sketch, so the test runs the scripts that the server serves. Each
// runs in a node `vm` context with a small stand-in for the browser: elements that keep what the
// script writes into them, and a fetch that the test answers. One function is added at the start of
// the page's script, which evaluates a name inside it: the test calls the script's own functions.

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
  check(name, String(text).indexOf(part) >= 0, JSON.stringify(part) + ' not in ' + JSON.stringify(text));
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

// The page's own script (its longest inline one), with __ev(name) added at the start of the function
// that wraps it, where its functions are: one called at once, or when the page has loaded.
function pageScript(name) {
  const scripts = [];
  const re = /<script(?![^>]*\bsrc=)[^>]*>([\s\S]*?)<\/script>/g;
  const page = pageText(name);
  let m;
  while ((m = re.exec(page)) !== null) scripts.push(m[1]);
  if (!scripts.length) throw new Error('no script in ' + name);
  const script = scripts.reduce((a, b) => (b.length > a.length ? b : a));
  const open = new RegExp('^\\s*(?:document\\.addEventListener\\(\'DOMContentLoaded\',\\s*async\\s*\\(\\)\\s*=>\\s*\\{\\s*try\\s*\\{' +
                          '|\\((?:async\\s*)?(?:\\(\\s*\\)\\s*=>|function\\s*\\(\\s*\\))\\s*\\{)').exec(script);
  if (!open) throw new Error(name + "'s script does not begin with a function that wraps it: update this test");
  return script.slice(0, open[0].length) + 'globalThis.__ev=function(s){return eval(s);};' + script.slice(open[0].length);
}

// ---------------------------------------------------------------------------
// A stand-in for the browser
// ---------------------------------------------------------------------------

// An element keeps the markup or the text set into it, the elements added to it and its listeners.
class FakeElement {
  constructor(tag, id) {
    this.tagName = String(tag || 'div').toUpperCase();
    this.id = id || '';
    this.className = '';
    this.children = [];
    this.style = {};
    this.dataset = {};
    this.listeners = {};
    this.value = '';
    this.title = '';
    this.checked = false;
    this.disabled = false;
    this.html = '';
    this.text = '';
  }
  get innerHTML() { return this.html; }
  set innerHTML(v) { this.html = String(v); this.text = ''; this.children = []; }
  get textContent() { return this.text; }
  set textContent(v) { this.text = String(v); this.html = ''; this.children = []; }
  get classList() {
    const names = () => this.className.split(/\s+/).filter(Boolean);
    return {
      add: (...list) => { this.className = names().concat(list.filter(n => names().indexOf(n) < 0)).join(' '); },
      remove: (...list) => { this.className = names().filter(n => list.indexOf(n) < 0).join(' '); },
      toggle() {},
      contains: n => names().indexOf(n) >= 0,
    };
  }
  appendChild(child) { this.children.push(child); return child; }
  append(...added) { this.children.push(...added); }
  insertBefore(child) { return this.appendChild(child); }
  addEventListener(type, fn) { (this.listeners[type] = this.listeners[type] || []).push(fn); }
  removeEventListener() {}
  setAttribute() {}
  getAttribute() { return null; }
  removeAttribute() {}
  querySelector() { return null; }
  querySelectorAll() { return []; }
  closest() { return null; }
  focus() { if (!this.off) FakeElement.focused = this; }
  get disabled() { return this.off; }
  // An element that is disabled loses the focus, as in a browser.
  set disabled(v) {
    this.off = Boolean(v);
    if (this.off && FakeElement.focused === this) FakeElement.focused = null;
  }
}
FakeElement.focused = null;  // the element that has the focus: none, and it is the page's body

// This element and every one under it that `wanted` picks.
function pick(root, wanted) {
  const found = wanted(root) ? [root] : [];
  root.children.forEach(c => found.push(...pick(c, wanted)));
  return found;
}

const withClass = (root, name) => pick(root, el => el.classList.contains(name));

// Loads a page's script in a fresh context. Every address that it fetches while it loads is left
// without an answer; after that page.answer(url, options) gives the answers.
function loadPage(name, now) {
  const byId = {};
  const store = { tankalarm_token: 'test-token', tankalarm_session: 'test-session' };
  const page = { answer: null, errors: [], fetched: [] };
  let timers = 0;
  const onLoad = [];
  const element = id => byId[id] || (byId[id] = new FakeElement('div', id));
  const sandbox = {
    console: { log() {}, info() {}, warn() {}, error: (...args) => { page.errors.push(args.map(String).join(' ')); } },
    setTimeout: () => ++timers,
    setInterval: () => ++timers,
    clearTimeout() {},
    clearInterval() {},
    requestAnimationFrame: () => ++timers,
    AbortController,
    URLSearchParams,
    URL,
    Headers: class Headers { set() {} },
    localStorage: { getItem: k => (k in store ? store[k] : null), setItem: (k, v) => { store[k] = String(v); }, removeItem() {} },
    navigator: {},
    location: { search: '', pathname: '/', href: '', reload() {} },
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
      getElementById: element,
      createElement: tag => new FakeElement(tag),
      querySelector: () => null,
      get activeElement() { return FakeElement.focused || this.body; },
      // The one that the settings page asks for: the ticks in the list of the admin emails.
      querySelectorAll: sel => (sel === '#adminEmailList input'
        ? pick(element('adminEmailList'), el => el.tagName === 'INPUT') : []),
      addEventListener(type, fn) { if (type === 'DOMContentLoaded') onLoad.push(fn); },
      removeEventListener() {},
    },
    fetch(url, options) {
      if (!page.answer) return new Promise(() => {});
      page.fetched.push({ url: String(url), options: options || {} });
      return Promise.resolve().then(() => page.answer(String(url), options || {}));
    },
  };
  sandbox.window = sandbox;
  sandbox.self = sandbox;
  const context = vm.createContext(sandbox);
  vm.runInContext('Date.now=function(){return ' + now * 1000 + ';};', context);
  vm.runInContext(pageScript(name), context, { filename: name + '.js' });
  onLoad.forEach(fn => fn());
  if (typeof sandbox.__ev !== 'function') throw new Error(name + ': the hook did not run');
  page.ev = sandbox.__ev;
  page.byId = element;
  return page;
}

// An answer of the server: its status and its JSON body.
function reply(status, body) {
  return { ok: status >= 200 && status < 300, status, json: async () => JSON.parse(JSON.stringify(body)),
           text: async () => JSON.stringify(body), headers: { get: () => null } };
}

// Until the promises that the page waits for have run.
const settle = async () => { for (let i = 0; i < 20; ++i) await Promise.resolve(); };

const NOW = 1780000000;

// ---------------------------------------------------------------------------
// Server Settings: the admin email recipients
// ---------------------------------------------------------------------------

const PEOPLE = [
  { id: 'c1', name: 'Ann', email: 'ann@example.com', phone: '+15550100' },
  { id: 'c2', name: 'Bob', phone: '+15550101' },                   // no email address: cannot be ticked
  { id: 'c3', name: '<b>Cy</b> & Co', email: 'cy@example.com' },
  { name: 'Dee', email: 'dee@example.com' },                       // no id: nothing to save
  { id: 'c5', name: 'Eve', email: '' },
  { id: 'c6', name: 'Flo', email: 'flo@example.com' },
];

async function testAdminEmails() {
  // The page has the list, and says what it needs.
  const html = pageText('SERVER_SETTINGS_HTML');
  checkEq('settings: one list of the admin emails', html.split('id="adminEmailList"').length - 1, 1);
  checkHas('settings: it names the route', html, 'PowerToServerRelay');

  const page = loadPage('SERVER_SETTINGS_HTML', NOW);
  const list = page.byId('adminEmailList');
  const toast = page.byId('toast');
  const ticks = () => pick(list, el => el.tagName === 'INPUT');
  const set = () => ticks().filter(t => t.checked).map(t => t.value).join();
  // A person sets or clears the tick of a contact. One that is disabled does not take it.
  const boxOf = id => {
    const box = ticks().filter(t => t.value === id)[0];
    if (!box) throw new Error('no tick for ' + id);
    return box;
  };
  const tick = async (id, on) => {
    const box = boxOf(id);
    if (box.disabled) return false;
    box.focus();
    box.checked = on;
    (box.listeners.change || []).forEach(fn => fn({ type: 'change', target: box }));
    await settle();
    return true;
  };
  const enabled = () => ticks().filter(t => !t.disabled).length;
  let contacts = { contacts: PEOPLE, adminEmailRecipients: ['c3'], serverSmsRecipients: ['c2'], dailyReportRecipients: ['c1'] };
  let post = () => reply(200, { success: true, saved: true });
  page.answer = (url, options) => {
    if (url !== '/api/contacts') return new Promise(() => {});
    return options.method === 'POST' ? post() : reply(200, contacts);
  };
  const posts = () => page.fetched.filter(f => f.options.method === 'POST');
  const load = async () => { page.ev('loadContactsData')(); await settle(); };

  // Everybody with an email address, and ticked who is on the server's list.
  await load();
  checkEq('settings: who can be ticked', ticks().map(t => t.value).join(), 'c1,c3,c6');
  checkEq('settings: who is ticked', set(), 'c3');
  checkEq('settings: each is a checkbox', ticks().every(t => t.type === 'checkbox'), true);
  const names = pick(list, el => el.tagName === 'SPAN');
  checkEq('settings: names and addresses', names.map(n => n.textContent).join('; '),
          'Ann - ann@example.com; <b>Cy</b> & Co - cy@example.com; Flo - flo@example.com');
  checkEq('settings: a name is not taken as markup', names.map(n => n.innerHTML).join(''), '');
  // The tick stands in its contact's label, so that a click on the name sets it.
  checkEq('settings: a label each', list.children.every(l => l.tagName === 'LABEL' && l.children.length === 2), true);

  // A tick is saved at once, and nothing but this list goes to the server.
  await tick('c1', true);
  checkEq('settings: one save', posts().length, 1);
  checkEq('settings: what is saved', posts()[0].options.body, '{"adminEmailRecipients":["c1","c3"]}');
  checkEq('settings: saved: the message', toast.textContent, 'Recipients updated');
  checkEq('settings: saved: still ticked', set(), 'c1,c3');
  await tick('c1', false);
  await tick('c3', false);
  checkEq('settings: nobody is a list too', posts()[2].options.body, '{"adminEmailRecipients":[]}');

  // The other lists of this page are saved without this one.
  await tick('c6', true);
  page.ev('saveContactsData')();
  await settle();
  checkEq('settings: the other lists', Object.keys(JSON.parse(posts()[4].options.body)).sort().join(),
          'contacts,dailyReportRecipients,serverSmsRecipients');

  // A save that the server refuses, or that does not reach it: the ticks are as they were.
  post = () => reply(503, { error: 'The contacts could not be read' });
  await tick('c1', true);
  checkEq('settings: refused: as before', set(), 'c6');
  checkEq('settings: refused: why', toast.textContent, 'Failed to save: The contacts could not be read');
  post = () => ({ ok: false, status: 500, json: () => Promise.reject(new Error('no JSON')) });
  await tick('c6', false);
  checkEq('settings: refused with no reason: as before', set(), 'c6');
  checkEq('settings: refused with no reason', toast.textContent, 'Failed to save: Server returned 500');
  post = () => Promise.reject(new Error('Failed to fetch'));
  await tick('c3', true);
  checkEq('settings: not reached: as before', set(), 'c6');
  checkEq('settings: not reached: why', toast.textContent, 'Failed to save: Failed to fetch');
  // The next save goes by the ticks that are shown.
  post = () => reply(200, { success: true, saved: true });
  await tick('c3', true);
  checkEq('settings: the save after a refused one', posts()[posts().length - 1].options.body,
          '{"adminEmailRecipients":["c3","c6"]}');

  // One save at a time: while the server has not answered, no tick can be set, so that the answer to
  // an older save cannot undo a newer choice. Then all can again, whatever the answer was, and the
  // keyboard is where it was, unless it went on to something else meanwhile.
  for (const fails of [true, false]) {
    const name = 'settings: ' + (fails ? 'refused' : 'taken') + ' late: ';
    const before = set();
    const count = posts().length;
    let answer = null;
    post = () => new Promise(done => { answer = done; });
    checkEq(name + 'the first is taken', await tick('c1', true), true);
    checkEq(name + 'none can be set meanwhile', enabled(), 0);
    checkEq(name + 'a second is not taken', await tick('c6', false), false);
    checkEq(name + 'one save', posts().length - count, 1);
    if (!fails) page.byId('ftpHost').focus();
    answer(fails ? reply(503, { error: 'busy' }) : reply(200, { success: true, saved: true }));
    await settle();
    checkEq(name + 'who is ticked', set(), fails ? before : 'c1,c3,c6');
    checkEq(name + 'all can be set again', enabled(), 3);
    checkEq(name + 'the keyboard', FakeElement.focused === (fails ? boxOf('c1') : page.byId('ftpHost')), true);
    post = () => reply(200, { success: true, saved: true });
    await tick('c1', false);
    checkEq(name + 'the next save', posts()[posts().length - 1].options.body, '{"adminEmailRecipients":["c3","c6"]}');
  }

  // Taken, but not written to flash.
  post = () => reply(200, { success: true, saved: false });
  await tick('c3', false);
  checkHas('settings: not on flash', toast.textContent, 'in memory only');
  checkEq('settings: not on flash: taken', set(), 'c6');

  // Read again: what the server says counts, and a server's answer without the list is nobody.
  await load();
  checkEq('settings: read again', set(), 'c3');
  contacts = { contacts: PEOPLE };
  await load();
  checkEq('settings: no list in the answer', set(), '');
  checkEq('settings: no list in the answer: who can be ticked', ticks().length, 3);
  // Nobody has an address.
  contacts = { contacts: [PEOPLE[1], PEOPLE[3], PEOPLE[4]], adminEmailRecipients: ['c3'] };
  await load();
  checkEq('settings: no address: nothing to tick', ticks().length, 0);
  checkHas('settings: no address: it says so', list.innerHTML, 'No contact has an email address yet');
  contacts = { contacts: PEOPLE, adminEmailRecipients: ['c1'] };
  await load();
  checkEq('settings: and an address again', set(), 'c1');
  checkEq('settings: ... without the words', list.innerHTML, '');

  checkEq('settings: no error', page.errors.join(' | '), '');
}

// ---------------------------------------------------------------------------
// Dashboard and client console: a weak signal
// ---------------------------------------------------------------------------

const SITE = 'North Pad';
const WEAK = { bars: 1, rsrp: -112 };

function sensor(label, k) {
  return { n: label, k, l: 42.5, a: false, at: '', u: NOW - 600, ot: 'tank', mu: 'inches' };
}

// What /api/clients?summary=1 gives: clients whose signal is weak, and others.
function clientList() {
  return {
    srv: { n: 'Test server' },
    si: 'dev:server',
    cs: [
      { c: 'dev:weak', s: SITE, a: false, u: NOW - 600, n: 'Weak A', k: 1, l: 42.5, ot: 'tank', mu: 'inches', sig: WEAK,
        ts: [sensor('Weak A', 1), sensor('Weak B', 2)], tc: 2 },
      { c: 'dev:bars', s: SITE, a: false, u: NOW - 600, n: 'Bars', k: 1, l: 42.5, ot: 'tank', mu: 'inches',
        sig: { bars: 1 }, ts: [sensor('Bars', 1)], tc: 1 },
      { c: 'dev:good', s: SITE, a: false, u: NOW - 600, n: 'Good', k: 1, l: 42.5, ot: 'tank', mu: 'inches',
        ts: [sensor('Good', 1)], tc: 1 },
      // Without monitors, heard 2 hours ago.
      { c: 'dev:nomon-weak', s: SITE, a: false, u: 0, cm: 0, lh: NOW - 7200, tc: 0, sig: WEAK },
      { c: 'dev:nomon-good', s: SITE, a: false, u: 0, cm: 0, lh: NOW - 7200, tc: 0 },
      // Not heard yet.
      { c: 'dev:new', s: SITE, a: false, u: 0, cm: 2, tc: 0 },
    ],
  };
}

// What an element says of the signal: the words in the element that has them, and its title.
function signalIn(html) {
  const m = /<(?:div|span)([^>]*)>(Weak signal[^<]*)</.exec(html);
  if (!m) return /signal|bars|dBm/i.test(html) ? 'something else: ' + html : 'nothing';
  const title = /title="([^"]*)"/.exec(m[1]);
  return m[2] + ' / ' + (title ? title[1] : 'no title');
}

function testDashboard() {
  const page = loadPage('DASHBOARD_HTML', NOW);
  page.ev('applyServerData')(clientList());
  const cards = withClass(page.byId('siteContainer'), 'data-card').map(c => c.innerHTML);
  checkEq('dashboard: cards', cards.length, 7);
  const card = part => {
    const found = cards.filter(h => h.indexOf('>' + part + '<') >= 0);
    checkEq('dashboard: one card for ' + part, found.length, 1);
    return found[0] || '';
  };
  // On every card of the client, since any of them may be the one that is looked at.
  checkEq('dashboard: a weak signal', signalIn(card('Weak A')), 'Weak signal (-112 dBm) / 1 of 4 bars');
  checkEq('dashboard: ... on the second card', signalIn(card('Weak B')), 'Weak signal (-112 dBm) / 1 of 4 bars');
  checkEq('dashboard: without its strength', signalIn(card('Bars')), 'Weak signal / 1 of 4 bars');
  checkEq('dashboard: a signal that is not weak', signalIn(card('Good')), 'nothing');
  checkEq('dashboard: weak, no monitors', signalIn(card('dev:nomon-weak')), 'Weak signal (-112 dBm) / 1 of 4 bars');
  checkEq('dashboard: not weak, no monitors', signalIn(card('dev:nomon-good')), 'nothing');
  checkEq('dashboard: not heard yet', signalIn(card('dev:new')), 'nothing');
  checkEq('dashboard: no error', page.errors.join(' | '), '');
}

function testConsole() {
  const page = loadPage('CLIENT_CONSOLE_HTML', NOW);
  page.ev('applyServerData')(clientList());
  const tiles = withClass(page.byId('telemetryContainer'), 'site-tank').map(t => t.innerHTML);
  checkEq('console: a tile for each client', tiles.length, 6);
  const tile = part => {
    const found = tiles.filter(h => h.indexOf('>' + part + '<') >= 0);
    checkEq('console: one tile for ' + part, found.length, 1);
    return found[0] || '';
  };
  const words = 'Weak signal (-112 dBm) / 1 of 4 bars, RSRP -112 dBm';
  checkEq('console: a weak signal', signalIn(tile('Weak A')), words);
  checkEq('console: without its strength', signalIn(tile('Bars')), 'Weak signal / 1 of 4 bars');
  checkEq('console: a signal that is not weak', signalIn(tile('Good')), 'nothing');
  checkEq('console: weak, no monitors', signalIn(tile('dev:nomon-weak')), words);
  checkEq('console: not weak, no monitors', signalIn(tile('dev:nomon-good')), 'nothing');
  checkEq('console: not heard yet', signalIn(tile('dev:new')), 'nothing');
  checkEq('console: no error', page.errors.join(' | '), '');
}

(async () => {
  for (const test of [testAdminEmails, testDashboard, testConsole]) {
    try {
      await test();
    } catch (e) {
      checks++;
      failures++;
      console.log('FAIL ' + test.name + ' stopped: ' + (e && e.stack ? e.stack.split('\n').slice(0, 4).join(' ') : e));
    }
  }
  console.log('power_pages: ' + checks + ' checks, ' + failures + ' failed');
  process.exit(failures ? 1 : 0);
})();
