// Host test of how the server's pages show a client without monitors (see README.md).
//
//   node monitorless_pages_test.js [path/to/TankAlarm-112025-Server-BluesOpta.ino]
//
// The dashboard (DASHBOARD_HTML), the client console (CLIENT_CONSOLE_HTML) and the site page
// (SITE_CONFIG_HTML) are read out of the sketch, so the test runs the scripts the server serves.
// Each runs in a node `vm` context with a small stand-in for the browser: elements that keep what
// the script writes into them, a fetch that answers /api/clients with the test's list, and a clock
// the test sets. A line is added at the start of the page's script (one function that evaluates a
// name inside it), so the test can call the script's own functions after it has loaded.
//
// The list is what sendClientDataJson() gives: a client with readings, and clients known only from
// their configs, which carry "cm" (the monitors their config gives them) and "lh" (when they were
// last heard) since a client without monitors is heard by its check-in note.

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
  // An element that the page wrote as markup is no child here: one that the markup names by its class
  // is given as a stand-in, which takes the listener that the page puts on it.
  querySelector(sel) {
    const found = this.querySelectorAll(sel)[0];
    if (found) return found;
    const inMarkup = /^\.[\w-]+$/.test(sel) && new RegExp('class="[^"]*\\b' + sel.slice(1) + '\\b').test(this.html);
    return inMarkup ? new FakeElement('button') : null;
  }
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

// The elements among them that show the client: its id as an element's text or in an attribute.
function ofClient(elements, uid) {
  return elements.filter(el => el.innerHTML.indexOf('>' + uid + '<') >= 0 || el.innerHTML.indexOf('"' + uid + '"') >= 0);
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

const NOW = 1780000000;
const SITE = 'North Pad';
const HOURS_2 = NOW - 2 * 3600;
const DAYS_3 = NOW - 3 * 86400;  // past the pages' 49 hours (STALE_MIN)

// What /api/clients?summary=1 gives.
function clientList() {
  return {
    srv: { n: 'Test server' },
    si: 'dev:server',
    cs: [
      // A client whose monitor reported 10 minutes ago.
      { c: 'dev:tank1', s: SITE, a: false, u: NOW - 600, n: 'Tank 1', k: 1, l: 42.5, fv: '2.3.1', ot: 'tank',
        mu: 'inches', ts: [{ n: 'Tank 1', k: 1, l: 42.5, a: false, at: '', u: NOW - 600, ot: 'tank', mu: 'inches' }],
        tc: 1 },
      // Clients known only from their configs: no monitors, heard 2 hours ago;
      { c: 'dev:solar1', s: SITE, a: false, u: 0, fv: '2.3.1', cm: 0, lh: HOURS_2, tc: 0 },
      // no monitors, last heard 3 days ago;
      { c: 'dev:solar2', s: SITE, a: false, u: 0, cm: 0, lh: DAYS_3, tc: 0 },
      // no monitors, not heard since the server started and no config ACK;
      { c: 'dev:solar3', s: SITE, a: false, u: 0, cm: 0, tc: 0 },
      // two monitors, heard (by its config ACK) but with no reading yet;
      { c: 'dev:tank2', s: SITE, a: false, u: 0, cm: 2, lh: NOW - 3600, tc: 0 },
      // as an older server lists one, with neither cm nor lh.
      { c: 'dev:old1', s: SITE, a: false, u: 0, tc: 0 },
      // An entry with a reading but no "ts" list (none of this server's own is so): the pages still
      // make its sensor from the entry's own fields.
      { c: 'dev:legacy', s: SITE, a: false, u: NOW - 300, n: 'Legacy', k: 1, l: 5.0 },
    ],
  };
}

const AWAITING = ['dev:solar3', 'dev:tank2', 'dev:old1'];

// ---------------------------------------------------------------------------
// Dashboard
// ---------------------------------------------------------------------------

function testDashboard() {
  const page = loadPage('DASHBOARD_HTML', NOW, '');
  const fmt = page.ev('formatEpoch');
  page.ev('applyServerData')(clientList());
  const container = page.byId('siteContainer');

  // A dot per client: green once heard within the last 49 hours, by a reading or a check-in.
  const dots = {};
  withClass(container, 'cdot').forEach(d => { dots[d.dataset.uid] = d; });
  const color = uid => (dots[uid] ? dots[uid].className : 'no dot');
  checkEq('dashboard: dot of a client with a reading', color('dev:tank1'), 'cdot green');
  checkEq('dashboard: dot of a client without monitors heard 2 h ago', color('dev:solar1'), 'cdot green');
  checkEq('dashboard: dot of a client without monitors heard 3 days ago', color('dev:solar2'), 'cdot yellow');
  AWAITING.forEach(uid => checkEq('dashboard: dot of ' + uid + ' (awaiting)', color(uid), 'cdot yellow'));
  checkEq('dashboard: dot of an entry with a reading and no list', color('dev:legacy'), 'cdot green');

  // A card per sensor, and one for a client that has none.
  const cards = withClass(container, 'data-card');
  const card = uid => {
    const found = ofClient(cards, uid);
    check('dashboard: one card for ' + uid, found.length === 1, found.length + ' cards');
    return found[0] || new FakeElement('div');
  };
  const solar1 = card('dev:solar1');
  checkHas('dashboard: no monitors, heard: its card says so', solar1.innerHTML, 'NO MONITORS');
  checkHas('dashboard: no monitors, heard: when', solar1.innerHTML, 'Last heard 2h ago');
  checkHasNot('dashboard: no monitors, heard: not awaiting', solar1.innerHTML, 'Awaiting first report');
  checkHasNot('dashboard: no monitors, heard: not stale', solar1.innerHTML, 'Stale');
  checkEq('dashboard: no monitors, heard: not faded', solar1.style.opacity, undefined);
  const solar2 = card('dev:solar2');
  checkHas('dashboard: no monitors, heard 3 days ago', solar2.innerHTML, 'NO MONITORS');
  checkHas('dashboard: no monitors, heard 3 days ago: stale', solar2.innerHTML, 'status-pill stale">Stale');
  checkHas('dashboard: no monitors, heard 3 days ago: when', solar2.innerHTML, 'Last heard 72h ago');
  AWAITING.forEach(uid => {
    const c = card(uid);
    checkHas('dashboard: ' + uid + ' awaits its first report', c.innerHTML, 'Awaiting first report');
    checkHasNot('dashboard: ' + uid + ' is not shown without monitors', c.innerHTML, 'NO MONITORS');
    checkEq('dashboard: ' + uid + ' is faded', c.style.opacity, '0.6');
  });
  checkHas('dashboard: a reading is shown as before', card('dev:tank1').innerHTML, 'Updated 10m ago');
  checkHas('dashboard: an entry with no list keeps its sensor', card('dev:legacy').innerHTML, 'Updated 5m ago');

  // The counts above the sites: a client without monitors adds no sensor.
  checkEq('dashboard: clients counted', String(page.byId('statClients').textContent), '7');
  checkEq('dashboard: sensors counted', String(page.byId('statTanks').textContent), '2');
  checkEq('dashboard: stale sensors counted', String(page.byId('statStale').textContent), '0');

  // A dot's details, opened by a click.
  const slot = withClass(container, 'cdot-info-slot')[0] || new FakeElement('div');
  const details = uid => {
    if (dots[uid]) dots[uid].click();
    return slot.innerHTML;
  };
  let text = details('dev:solar1');
  checkHas('dashboard: details of no monitors, heard: online', text, '>Online<');
  checkHas('dashboard: details of no monitors, heard: when', text, 'No monitors &middot; Last heard: ' + fmt(HOURS_2));
  checkHasNot('dashboard: details of no monitors, heard: no sensor count', text, '0 sensors');
  text = details('dev:solar2');
  checkHas('dashboard: details of no monitors, heard 3 days ago: stale', text, '>Stale / No Data<');
  checkHas('dashboard: details of no monitors, heard 3 days ago: when', text,
           'No monitors &middot; Last heard: ' + fmt(DAYS_3));
  text = details('dev:tank2');
  checkHas('dashboard: details of a client awaiting its report', text, '0 sensors &middot; Last update: --');
  checkHas('dashboard: details of a client awaiting its report: stale', text, '>Stale / No Data<');
  text = details('dev:tank1');
  checkHas('dashboard: details of a client with a reading', text, '1 sensor &middot; Last update: ' + fmt(NOW - 600));
  checkHas('dashboard: details of a client with a reading: online', text, '>Online<');

  checkEq('dashboard: no error', page.errors.join(' | '), '');
}

// ---------------------------------------------------------------------------
// Client console
// ---------------------------------------------------------------------------

function testConsole() {
  const page = loadPage('CLIENT_CONSOLE_HTML', NOW, '');
  const fmt = page.ev('formatEpoch');
  page.ev('applyServerData')(clientList());
  const container = page.byId('telemetryContainer');
  checkHasNot('console: rendered', container.innerHTML, 'Render error');

  const tiles = withClass(container, 'site-tank');
  const tile = uid => {
    const found = ofClient(tiles, uid);
    check('console: one tile for ' + uid, found.length === 1, found.length + ' tiles');
    return found[0] || new FakeElement('div');
  };
  const solar1 = tile('dev:solar1');
  checkHas('console: no monitors, heard: says so', solar1.innerHTML, '>No monitors<');
  checkHas('console: no monitors, heard: when', solar1.innerHTML, 'Last heard ' + fmt(HOURS_2));
  checkHasNot('console: no monitors, heard: not awaiting', solar1.innerHTML, 'Awaiting first report');
  checkEq('console: no monitors, heard: not faded', solar1.style.opacity, undefined);
  const solar2 = tile('dev:solar2');
  checkHas('console: no monitors, heard 3 days ago', solar2.innerHTML, '>No monitors<');
  checkHas('console: no monitors, heard 3 days ago: when', solar2.innerHTML, 'Last heard ' + fmt(DAYS_3));
  AWAITING.forEach(uid => {
    const t = tile(uid);
    checkHas('console: ' + uid + ' awaits its first report', t.innerHTML, 'Awaiting first report');
    checkHasNot('console: ' + uid + ' has no time heard', t.innerHTML, 'Last heard');
    checkEq('console: ' + uid + ' is faded', t.style.opacity, '0.7');
  });
  const tank1 = tiles.filter(t => t.innerHTML.indexOf('<strong>Tank 1') >= 0);
  check('console: one tile for the reading', tank1.length === 1, tank1.length + ' tiles');
  if (tank1.length) checkHas('console: a reading is shown as before', tank1[0].innerHTML, '42.5');

  checkEq('console: no error', page.errors.join(' | '), '');
}

// Which clients the console lists as new. One straight from the factory reports the firmware's own
// names ("Opta Tank Site", "Primary Tank"); the server puts the configured site in their place as
// soon as a configuration is saved. A sensor's name says nothing: "Tank A" is a name people give.
function testNewSites() {
  const one = (uid, site, name, more) => ({ c: uid, s: site, a: false, u: NOW - 600, n: name, k: 1, l: 0, ot: 'tank',
    mu: 'inches', fv: '2.3.1', tc: 1, ts: [{ n: name, k: 1, l: 0, a: false, at: '', u: NOW - 600, ot: 'tank', mu: 'inches' }],
    ...more });
  const page = loadPage('CLIENT_CONSOLE_HTML', NOW, '');
  page.ev('applyServerData')({
    srv: { n: 'Test server' }, si: 'dev:server',
    cs: [
      one('dev:factory', 'Opta Tank Site', 'Primary Tank'),
      one('dev:nameless', '', 'Tank'),
      one('dev:tankA', 'East Lease', 'Tank A'),
      one('dev:noname', 'West Lease', ''),
      one('dev:two', 'North Lease', 'Water', { a: true, at: 'high', l: 50, ts: [
        { n: 'Water', k: 1, l: 50, a: false, at: '', u: NOW - 600, ot: 'tank', mu: 'inches' },
        { n: 'Oil', k: 2, l: 120, a: true, at: 'high', u: NOW - 900, ot: 'tank', mu: 'inches' }] }),
      one('dev:float', 'South Lease', 'Sump', { l: 1, mu: undefined, ts: [
        { n: 'Sump', k: 1, l: 1, a: true, at: 'triggered', u: NOW - 600, ot: 'tank', st: 'digital' }], a: true, at: 'triggered' }),
    ],
  });
  const fresh = withClass(page.byId('newSitesContainer'), 'site-card').map(c => c.innerHTML).join('');
  const active = withClass(page.byId('telemetryContainer'), 'site-card').map(c =>
    withClass(c, 'site-header').concat(withClass(c, 'site-tank')).map(e => e.innerHTML).join('')).join('');
  ['dev:factory', 'dev:nameless'].forEach(uid => checkHas('console: ' + uid + ' is a new site', fresh, uid));
  ['dev:tankA', 'dev:noname', 'dev:two', 'dev:float'].forEach(uid => checkHasNot('console: ' + uid + ' is none', fresh, uid));
  checkHasNot('console: a new site is no active one', active, 'Opta Tank Site');
  ['East Lease', 'West Lease', 'North Lease', 'South Lease'].forEach(site =>
    checkHas('console: ' + site + ' is active', active, site));
  // The card shows the sensor that reported last, and names the one that is in alarm.
  checkHas('console: the alarm of another sensor is named', active, 'ALARM: high (Oil)');
  checkHas('console: the only sensor needs no name', active, 'ALARM: triggered<');
  checkHas('console: a float switch is on or off', active, 'ON <small');
  page.ev('updateClientDetails')('dev:two');
  checkHas('console: a reading and its unit', page.byId('clientDetails').innerHTML, 'at 50.0 in');
  checkEq('console, new sites: no error', page.errors.join(' | '), '');
}

// ---------------------------------------------------------------------------
// Site page
// ---------------------------------------------------------------------------

async function testSitePage() {
  const page = loadPage('SITE_CONFIG_HTML', NOW, '?site=' + encodeURIComponent(SITE));
  const fmt = page.ev('formatEpoch');
  page.api = clientList();
  await page.ev('loadSiteData')();
  checkEq('site page: clients counted', page.byId('siteSubtitle').textContent, '7 client devices at this site');

  const cards = withClass(page.byId('clientGrid'), 'client-card');
  const card = uid => {
    const found = ofClient(cards, uid);
    check('site page: one card for ' + uid, found.length === 1, found.length + ' cards');
    return found[0] || new FakeElement('div');
  };
  const solar1 = card('dev:solar1');
  checkHas('site page: no monitors, heard: says so', solar1.innerHTML, '<strong>No monitors</strong>');
  checkHas('site page: no monitors, heard: when', solar1.innerHTML, 'Last heard ' + fmt(HOURS_2));
  checkHasNot('site page: no monitors, heard: no sensor made up', solar1.innerHTML, 'sensor-level');
  checkHasNot('site page: no monitors, heard: not awaiting', solar1.innerHTML, 'Awaiting first report');
  const solar2 = card('dev:solar2');
  checkHas('site page: no monitors, heard 3 days ago', solar2.innerHTML, '<strong>No monitors</strong>');
  checkHas('site page: no monitors, heard 3 days ago: when', solar2.innerHTML, 'Last heard ' + fmt(DAYS_3));
  AWAITING.forEach(uid => {
    const c = card(uid);
    checkHas('site page: ' + uid + ' awaits its first report', c.innerHTML, 'Awaiting first report');
    checkHasNot('site page: ' + uid + ': no sensor made up', c.innerHTML, 'sensor-level');
    checkHasNot('site page: ' + uid + ' is not shown without monitors', c.innerHTML, 'No monitors');
  });
  checkHas('site page: a reading is shown as before', card('dev:tank1').innerHTML,
           '<strong>Tank 1</strong> </div><div style="text-align:right;"><span class="sensor-level">42.5</span>');
  checkHas('site page: an entry with no list keeps its sensor', card('dev:legacy').innerHTML,
           '<strong>Legacy</strong> </div><div style="text-align:right;"><span class="sensor-level">5.0</span>');

  // The table of ids: the number of sensors and the status.
  const rows = page.byId('uidTableBody').children;
  const row = uid => {
    const found = ofClient(rows, uid);
    check('site page: one row for ' + uid, found.length === 1, found.length + ' rows');
    return found[0] ? found[0].innerHTML : '';
  };
  const sensors = (uid, n) => checkHas('site page: row of ' + uid + ': ' + n + ' sensors', row(uid),
                                       '</code></td><td>' + n + '</td>');
  sensors('dev:solar1', 0);
  checkHas('site page: row of no monitors, heard', row('dev:solar1'), '>No monitors</span>');
  sensors('dev:solar2', 0);
  checkHas('site page: row of no monitors, heard 3 days ago', row('dev:solar2'), '>No monitors</span>');
  AWAITING.forEach(uid => {
    sensors(uid, 0);
    checkHas('site page: row of ' + uid, row(uid), '>Awaiting first report</span>');
  });
  sensors('dev:tank1', 1);
  checkHas('site page: row of a client with a reading', row('dev:tank1'), 'status-ok">Normal');
  sensors('dev:legacy', 1);

  checkEq('site page: no error', page.errors.join(' | '), '');
}

(async () => {
  for (const test of [testDashboard, testConsole, testNewSites, testSitePage]) {
    try {
      await test();
    } catch (err) {
      check(test.name + ' ran', false, err && err.stack ? err.stack : String(err));
    }
  }
  console.log('monitorless_pages: ' + checks + ' checks, ' + failures + ' failures');
  process.exit(failures === 0 ? 0 : 1);
})();
