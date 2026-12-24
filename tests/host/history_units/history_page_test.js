// Host test of the units on the server's History page (see README.md).
//
//   node history_page_test.js [path/to/TankAlarm-112025-Server-BluesOpta.ino]
//
// The page (HISTORICAL_DATA_HTML) is read out of the sketch, so the test runs the script the
// server serves. It runs whole, as a browser runs it, in a node `vm` context with a small stand-in
// for the browser: the elements the page's markup has by id, which keep what the script writes
// into them; a fetch that answers /api/history and /api/history/archived with the test's data; a
// Chart that keeps what it is asked to draw; a Blob that keeps the CSV; a clock the test sets.
// Nothing is added to the script: the test reads what the page shows (the cards' markup, the
// charts' titles and labels, the exported file) and works it as a visitor does (the filters'
// change events, the Export CSV button's function, an archive's Load Data button).
//
// The data is what sendHistoryJson() gives for each sensor, with "objectType" and
// "measurementUnit" where the server knows them (addHistorySensorDisplay(), which
// history_units_test.cpp tests), and what archiveClientToFtp() writes for a removed client.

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

// Lists and objects of plain values, compared by what they hold.
function checkSame(name, actual, expected) {
  const got = JSON.stringify(actual);
  const want = JSON.stringify(expected);
  check(name, got === want, 'got ' + got + ', expected ' + want);
}

// ---------------------------------------------------------------------------
// The page, out of the sketch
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

// A page's own script: its longest inline one.
function pageScript(page, name) {
  const scripts = [];
  const re = /<script(?![^>]*\bsrc=)[^>]*>([\s\S]*?)<\/script>/g;
  let m;
  while ((m = re.exec(page)) !== null) scripts.push(m[1]);
  if (!scripts.length) throw new Error('no script in ' + name);
  return scripts.reduce((a, b) => (b.length > a.length ? b : a));
}

// The text of one of a page script's functions, from "function" to its closing brace. (The
// functions asked for here have no brace inside a string.)
function scriptFunction(script, fn, where) {
  const start = script.indexOf('function ' + fn + '(');
  if (start < 0) throw new Error(where + ' has no function ' + fn + '(): update this test');
  let depth = 0;
  for (let i = script.indexOf('{', start); i >= 0 && i < script.length; i++) {
    if (script[i] === '{') depth++;
    else if (script[i] === '}' && --depth === 0) return script.slice(start, i + 1);
  }
  throw new Error(where + ': ' + fn + '() is not terminated');
}

const HISTORY_PAGE = pageText('HISTORICAL_DATA_HTML');
const HISTORY_SCRIPT = pageScript(HISTORY_PAGE, 'HISTORICAL_DATA_HTML');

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

// An element keeps the markup set into it, the elements added to it and the listeners added to
// it. A select holds its options as a browser's does: it shows the first one until another is
// chosen, and it is back at the first one when its options are written anew.
class FakeElement {
  constructor(tag, id) {
    this.tagName = String(tag || 'div').toUpperCase();
    this.id = id || '';
    this.className = '';
    this.children = [];
    this.parentNode = null;
    this.style = {};
    this.listeners = {};
    this.textContent = '';
    this.title = '';
    this.href = '';
    this.download = '';
    this.html = '';
    this.inMarkup = {};   // the stand-ins handed out for elements of the markup set into this one
    this.held = '';       // what an input or an option holds
    this.chosen = -1;     // a select: which of its options (its children) is chosen
    this.drawn = [];      // a canvas: what its context was asked to draw
    this.context = null;
  }
  get classList() { return new FakeClassList(this); }
  get innerHTML() { return this.html; }
  set innerHTML(v) {
    this.html = String(v);
    this.children = [];
    this.inMarkup = {};
    this.chosen = -1;
    if (this.tagName !== 'SELECT') return;
    const re = /<option\b([^>]*)>([^<]*)<\/option>/g;
    let m;
    while ((m = re.exec(this.html)) !== null) {
      const opt = new FakeElement('option');
      const value = /\bvalue="([^"]*)"/.exec(m[1]);
      opt.value = value ? value[1] : m[2];
      opt.textContent = m[2];
      this.appendChild(opt);
      if (/\sselected\b/.test(m[1])) this.chosen = this.children.length - 1;
    }
  }
  get value() {
    if (this.tagName !== 'SELECT') return this.held;
    return this.children[this.chosen] ? this.children[this.chosen].value : '';
  }
  set value(v) {
    if (this.tagName !== 'SELECT') { this.held = String(v); return; }
    this.chosen = this.children.findIndex(o => o.value === String(v));
  }
  get options() { return this.children.filter(c => c.tagName === 'OPTION'); }
  appendChild(child) {
    this.children.push(child);
    child.parentNode = this;
    if (this.tagName === 'SELECT' && this.chosen < 0) this.chosen = 0;
    return child;
  }
  addEventListener(type, fn) { (this.listeners[type] = this.listeners[type] || []).push(fn); }
  removeEventListener() {}
  dispatch(type) {
    const event = { type, target: this, preventDefault() {}, stopPropagation() {} };
    (this.listeners[type] || []).forEach(fn => fn.call(this, event));
  }
  click() { this.dispatch('click'); }
  // An element added to this one, or one of the markup set into it, by '.class' or by tag: for
  // the markup's a stand-in, the same one each time it is asked for, and none when the markup has
  // no such element.
  querySelector(sel) {
    if (this.inMarkup[sel]) return this.inMarkup[sel];
    const cls = /^\.([\w-]+)$/.exec(sel);
    const added = this.children.find(c => (cls ? c.classList.contains(cls[1]) : c.tagName === sel.toUpperCase()));
    if (added) return added;
    let tag = null;
    if (cls) {
      const m = new RegExp('<(\\w+)\\b[^>]*\\bclass="(?:[^"]*\\s)?' + cls[1] + '(?:\\s[^"]*)?"').exec(this.html);
      if (m) tag = m[1];
    } else if (/^\w+$/.test(sel)) {
      if (new RegExp('<' + sel + '\\b').test(this.html)) tag = sel;
    } else {
      throw new Error('querySelector(' + JSON.stringify(sel) + '): this test knows ".class" and "tag" only');
    }
    if (!tag) return null;
    return (this.inMarkup[sel] = new FakeElement(tag));
  }
  getContext() {
    if (!this.context) {
      const drawn = this.drawn;
      this.context = {
        canvas: this,
        beginPath() { drawn.push(['begin']); },
        moveTo(x, y) { drawn.push(['move', x, y]); },
        lineTo(x, y) { drawn.push(['line', x, y]); },
        stroke() { drawn.push(['stroke']); },
      };
    }
    return this.context;
  }
}

// The elements the page's markup has by id (a select with its options), as the script finds them
// when it starts.
function elementsById() {
  const markup = HISTORY_PAGE.replace(/<script[\s\S]*?<\/script>/g, '').replace(/<style[\s\S]*?<\/style>/g, '');
  const byId = {};
  // An opening tag, whose attributes' values (in double quotes) may hold a '>'.
  const re = /<(\w+)((?:\s+[\w-]+(?:="[^"]*")?)*)\s*\/?>/g;
  let m;
  while ((m = re.exec(markup)) !== null) {
    const id = /\sid="([^"]+)"/.exec(m[2]);
    if (!id) continue;
    const el = new FakeElement(m[1], id[1]);
    if (el.tagName === 'SELECT') {
      const end = markup.indexOf('</select>', re.lastIndex);
      if (end < 0) throw new Error('the select ' + id[1] + ' is not closed');
      el.innerHTML = markup.slice(re.lastIndex, end);
    }
    // A chart's canvas stands alone in a box of its own.
    if (el.tagName === 'CANVAS') new FakeElement('div').appendChild(el);
    byId[id[1]] = el;
  }
  return byId;
}

const tick = () => new Promise(resolve => setImmediate(resolve));

// What a fetch answers.
function answer(status, body) {
  const text = JSON.stringify(body);
  return Promise.resolve({
    ok: status >= 200 && status < 300,
    status,
    json: () => Promise.resolve(JSON.parse(text)),
    text: () => Promise.resolve(text),
  });
}

// Loads the page in a fresh context and waits until it has drawn what the server gave it.
//   data.sensors    the "sensors" of /api/history (the rest of the answer is as the server's)
//   data.archives   the list of /api/history/archived
//   data.files      what /api/history/archived?file=<name> answers, by name
//   data.noLibrary  true: the browser could not load the chart library; 'adapter': it could not
//                   load the library's part for dates
//   data.dataInfo   fields that take the place of the answer's own
// page.errors keeps what went wrong: an error or a warning the page logged (it logs a warning and
// shows no data when drawing the data fails), an address this test has no answer for, a redirect.
async function loadPage(data) {
  const byId = elementsById();
  const page = { errors: [], fetched: [], charts: [], blobs: [], created: [], timers: [], sensors: data.sensors || [],
                 archives: data.archives || [], files: data.files || {} };
  const store = { tankalarm_token: 'test-token', tankalarm_session: 'test-session' };
  const location = { pathname: '/historical', search: '' };
  Object.defineProperty(location, 'href', {
    get: () => 'http://server.test/historical',
    set: v => { page.errors.push('the page went to ' + v); },
  });
  const sandbox = {
    console: {
      log() {},
      info() {},
      warn(...args) { page.errors.push('warning: ' + args.map(String).join(' ')); },
      error(...args) { page.errors.push('error: ' + args.map(String).join(' ')); },
    },
    setTimeout: fn => page.timers.push(fn),
    setInterval: () => 0,
    clearTimeout() {},
    clearInterval() {},
    Headers: class Headers { set() {} },
    Blob: class Blob {
      constructor(parts, options) { this.text = parts.join(''); this.type = options && options.type; }
    },
    URL: { createObjectURL(blob) { page.blobs.push(blob); return 'blob:test'; }, revokeObjectURL() {} },
    Chart: data.noLibrary === true ? undefined : class Chart {
      constructor(ctx, config) {
        if (data.noLibrary) throw new Error('a complete date adapter is needed');
        this.canvasId = ctx && ctx.canvas ? ctx.canvas.id : '';
        this.config = config;
        this.destroyed = false;
        page.charts.push(this);
      }
      destroy() { this.destroyed = true; }
    },
    localStorage: {
      getItem: k => (Object.prototype.hasOwnProperty.call(store, k) ? store[k] : null),
      setItem: (k, v) => { store[k] = String(v); },
      removeItem: k => { delete store[k]; },
    },
    location,
    getComputedStyle: el => ({
      getPropertyValue: name => (el === sandbox.document.body && name === '--chart-grid' ? GRID_COLOR : ''),
    }),
    document: {
      hidden: false,
      body: new FakeElement('body'),
      getElementById: id => byId[id] || null,
      createElement(tag) { const el = new FakeElement(tag); page.created.push(el); return el; },
      addEventListener() {},
      removeEventListener() {},
    },
    fetch(address) {
      page.fetched.push(String(address));
      const url = new URL(String(address), 'http://server.test');
      if (url.pathname === '/api/clients') return answer(200, { srv: { ps: false } });
      if (url.pathname === '/api/session/check') return answer(200, { valid: true });
      if (url.pathname === '/api/history') {
        return answer(200, {
          sensors: page.sensors,
          alarms: [],
          voltage: [],
          settings: { hotTierDays: 7, warmTierMonths: 3, ftpArchiveEnabled: false, lastFtpSync: 0, lastPrune: 0,
                      totalPruned: 0 },
          dataInfo: Object.assign({ source: 'hot', hotTierSnapshots: page.sensors.length > 0, ftpConfigured: false,
                                    warmTierAvailable: false, coldTierAvailable: false, readingsPerSensor: 90 },
                                  data.dataInfo),
        });
      }
      if (url.pathname === '/api/history/archived') {
        const file = url.searchParams.get('file');
        if (file === null) return answer(200, { archives: page.archives });
        if (Object.prototype.hasOwnProperty.call(page.files, file)) return answer(200, page.files[file]);
        return answer(404, { error: 'no such archive' });
      }
      page.errors.push('the page asked for ' + address + ', which this test does not answer');
      return answer(404, {});
    },
  };
  sandbox.window = sandbox;
  sandbox.self = sandbox;
  const context = vm.createContext(sandbox);
  vm.runInContext('Date.now=function(){return ' + NOW * 1000 + ';};', context);
  vm.runInContext(HISTORY_SCRIPT, context, { filename: 'HISTORICAL_DATA_HTML.js' });

  page.byId = id => {
    if (!byId[id]) throw new Error('the page has no element ' + id + ': update this test');
    return byId[id];
  };
  // Lets the page's waits end (its fetches answer at once) and runs the timers it set (the
  // sparklines are drawn by one each).
  page.settle = async () => {
    for (let round = 0; round < 6; round++) {
      for (let i = 0; i < 6; i++) await tick();
      page.timers.splice(0).forEach(fn => fn());
    }
  };
  // Chooses an option of one of the page's selects, as a visitor does.
  page.choose = async (id, value) => {
    const select = page.byId(id);
    select.value = value;
    if (select.value !== String(value)) throw new Error(id + ' has no option ' + JSON.stringify(value));
    select.dispatch('change');
    await page.settle();
  };
  // The chart now drawn on a canvas: its datasets' labels and readings, and its y axis' title.
  page.chart = id => {
    const live = page.charts.filter(c => c.canvasId === id && !c.destroyed);
    check(id + ': one chart is drawn', live.length === 1, live.length + ' charts');
    if (!live.length) return { labels: [], yTitle: undefined, points: [] };
    const config = live[live.length - 1].config;
    return {
      labels: config.data.datasets.map(d => d.label),
      yTitle: config.options.scales.y.title.text,
      grids: ['x', 'y'].map(axis => config.options.scales[axis].grid.color),
      points: config.data.datasets.map(d => d.data.map(p => [p.x.getTime() / 1000, p.y])),
    };
  };
  // The cards of "Sites & Sensors", site by site: what each sensor's card says.
  page.cards = () => page.byId('sitesContainer').children.map(siteCard => {
    const grid = siteCard.inMarkup['.sensor-grid'];
    return {
      site: (/<h3>([^<]*)<\/h3>/.exec(siteCard.innerHTML) || [])[1],
      sensors: (grid ? grid.children : []).map(card => {
        const change = /class="tank-change (\w+)">([^<]*)</.exec(card.innerHTML) || [];
        return {
          name: (/class="tank-name">([^<]*)</.exec(card.innerHTML) || [])[1],
          level: (/class="sensor-level">([^<]*)</.exec(card.innerHTML) || [])[1],
          change: change[2],
          changeClass: change[1],
        };
      }),
    };
  });
  // What the Export CSV button makes: the file's text and its name.
  page.exportCsv = () => {
    const before = page.blobs.length;
    sandbox.exportData();
    const link = page.created.filter(el => el.tagName === 'A').pop();
    checkEq('export: one file is made', page.blobs.length, before + 1);
    return { text: page.blobs.length > before ? page.blobs[page.blobs.length - 1].text : '',
             name: link ? link.download : undefined };
  };
  // Presses the Load Data button of the n-th archived client.
  page.loadArchive = async n => {
    const row = page.byId('archivedList').children[n];
    if (!row || !row.inMarkup.button) throw new Error('the page lists no archive ' + n);
    row.inMarkup.button.dispatch('click');
    await page.settle();
  };

  await page.settle();
  return page;
}

// ---------------------------------------------------------------------------
// The data the page is given
// ---------------------------------------------------------------------------

const NOW = 1797650000;  // the page's clock, in seconds
const GRID_COLOR = '#e5e5e5';  // the style sheet's --chart-grid

// A sensor's entry of /api/history: readings an hour apart, the last one 10 minutes old (or as
// old as lastAge says, in seconds).
function sensor(fields, levels, change24h, lastAge) {
  const last = NOW - (lastAge === undefined ? 600 : lastAge);
  const readings = levels.map((level, i) => ({ timestamp: last - (levels.length - 1 - i) * 3600, level }));
  const entry = Object.assign({ client: 'dev:test', site: 'Yard', sensorIndex: 1, label: 'Sensor' }, fields,
                              { heightInches: 120, currentLevel: levels[levels.length - 1], readings });
  if (change24h !== undefined) entry.change24h = change24h;
  return entry;
}

// The wellhead the fault was seen on: a pressure in psi, which the page showed as 2' 8.9".
const wellhead = () => sensor({ client: 'dev:wellsite', site: 'Wellsite', label: 'Wellhead', objectType: 'gas',
                                measurementUnit: 'psi' }, [34.5, 33.8, 32.9], -1.6);
// A tank whose client says so, and one the server knows nothing of (as every sensor was sent
// before the server gave types and units).
const diesel = () => sensor({ client: 'dev:yard', label: 'Diesel Tank', objectType: 'tank', measurementUnit: 'inches' },
                            [60.4, 61.3, 63], 2.5);
const water = () => sensor({ client: 'dev:yard', sensorIndex: 2, label: 'Water Tank' }, [18, 18, 18], 0);
// The wellhead when its client has been silent: its last reading is as old as lastAge says.
const silentWellhead = lastAge => sensor({ client: 'dev:wellsite', site: 'Wellsite', label: 'Wellhead',
                                           objectType: 'gas', measurementUnit: 'psi' }, [34.5, 33.8, 32.9], 0, lastAge);

const iso = t => new Date(t * 1000).toISOString();
const points = s => s.readings.map(r => [r.timestamp, r.level]);

// The CSV as it was before units, and still is for sensors that are all in inches.
function csvInches(sensors) {
  return 'Site,Tank,Timestamp,Level (inches)\n' +
         sensors.map(s => s.readings.map(
           r => `"${s.site}","${s.label}",${iso(r.timestamp)},${r.level.toFixed(2)}\n`).join('')).join('');
}

// The CSV with a unit for each reading; units are in the order of the sensors.
function csvUnits(sensors, units) {
  return 'Site,Sensor,Timestamp,Value,Unit\n' +
         sensors.map((s, k) => s.readings.map(
           r => `"${s.site}","${s.label}",${iso(r.timestamp)},${r.level.toFixed(2)},"${units[k]}"\n`).join(''))
           .join('');
}

// ---------------------------------------------------------------------------
// Sites & Sensors: each card in its sensor's unit
// ---------------------------------------------------------------------------

async function testCards() {
  // The fault as it was reported: a wellhead beside tanks.
  let page = await loadPage({ sensors: [wellhead(), diesel(), water()] });
  checkSame('cards: a wellhead in psi, tanks in feet and inches', page.cards(), [
    { site: 'Wellsite',
      sensors: [{ name: 'Wellhead', level: '32.9 psi', change: '-1.6 psi 24h', changeClass: 'negative' }] },
    { site: 'Yard',
      sensors: [{ name: 'Diesel Tank', level: '5\' 3.0"', change: '+2.5" 24h', changeClass: 'positive' },
                { name: 'Water Tank', level: '1\' 6.0"', change: '+0.0" 24h', changeClass: 'positive' }] },
  ]);
  checkEq('cards: no error', page.errors.join(' | '), '');
  // Each card's sparkline is still drawn from its readings.
  const sparklines = page.byId('sitesContainer').children.map(
    siteCard => siteCard.inMarkup['.sensor-grid'].children.map(card => {
      const holder = card.inMarkup['.sparkline'];
      const canvas = holder && holder.children[0];
      return canvas ? canvas.drawn.filter(step => step[0] === 'move' || step[0] === 'line').length : -1;
    }));
  checkSame('cards: a sparkline for each sensor, a point for each reading', sparklines, [[3], [3, 3]]);

  // One sensor of each kind, in one site: [what the server says of it, its latest reading, its
  // change in 24 hours, the card's reading, the card's change].
  const quote = '&lt;i&gt;&amp;&quot;&#039;';  // <i>&"' as the page must write it into its markup
  const kinds = [
    // Inches: feet and inches, and the change with an inch mark, as before.
    [{}, 63, 2.5, '5\' 3.0"', '+2.5" 24h'],
    [{ objectType: 'tank', measurementUnit: 'inches' }, 7.5, -0.5, '7.5"', '-0.5" 24h'],
    [{ objectType: 'tank' }, 24, 0, '2\' 0.0"', '+0.0" 24h'],
    [{ measurementUnit: 'Inches' }, 18, 0, '1\' 6.0"', '+0.0" 24h'],
    [{ objectType: 'tank', measurementUnit: '' }, 12, 1, '1\' 0.0"', '+1.0" 24h'],
    // The unit says, not the type: a gas sensor read in inches.
    [{ objectType: 'gas', measurementUnit: 'inches' }, 30, 0, '2\' 6.0"', '+0.0" 24h'],
    // Other units: the reading and the change with the unit.
    [{ objectType: 'gas', measurementUnit: 'psi' }, 32.9, -1.6, '32.9 psi', '-1.6 psi 24h'],
    [{ measurementUnit: 'PSI' }, 100, 1, '100.0 psi', '+1.0 psi 24h'],
    [{ objectType: 'rpm', measurementUnit: 'rpm' }, 1780, -20, '1780.0 rpm', '-20.0 rpm 24h'],
    [{ objectType: 'flow', measurementUnit: 'gpm' }, 12.3, 0, '12.3 gpm', '+0.0 gpm 24h'],
    // A unit the page has no short name for is shown as it was configured.
    [{ objectType: 'gas', measurementUnit: 'bar' }, 2.1, 0.1, '2.1 bar', '+0.1 bar 24h'],
    [{ objectType: 'gas', measurementUnit: 'kPa' }, 250, -3, '250.0 kPa', '-3.0 kPa 24h'],
    // No unit: the type's own, as on the dashboard.
    [{ objectType: 'gas' }, 14.2, 0.3, '14.2 psi', '+0.3 psi 24h'],
    [{ objectType: 'rpm' }, 900, 0, '900.0 rpm', '+0.0 rpm 24h'],
    [{ objectType: 'flow' }, 4.4, 0, '4.4 gpm', '+0.0 gpm 24h'],
    [{ objectType: 'gas', measurementUnit: '' }, 50, 0, '50.0 psi', '+0.0 psi 24h'],
    // A unit is text the operator typed: it is written into the page's markup escaped.
    [{ measurementUnit: '<i>&"\'' }, 5, 1, '5.0 ' + quote, '+1.0 ' + quote + ' 24h'],
    // No change given: the card has no figure. The server leaves `change24h` out where the
    // history cannot say what the level was a day earlier, and the page printed "+0.0" for
    // that, as for a sensor that had not moved. A change of 0 is a figure (above).
    [{ objectType: 'gas', measurementUnit: 'psi' }, 20, undefined, '20.0 psi', undefined],
    [{}, 30, undefined, '2\' 6.0"', undefined],
    // What is no number is no figure either (the server sends a number or nothing).
    [{ objectType: 'gas', measurementUnit: 'psi' }, 21, null, '21.0 psi', undefined],
    [{ objectType: 'gas', measurementUnit: 'psi' }, 22, '1.5', '22.0 psi', undefined],
    // A reading that is no number.
    [{ objectType: 'gas', measurementUnit: 'psi' }, null, 0, '--', '+0.0 psi 24h'],
    [{}, null, 0, '--', '+0.0" 24h'],
    // A unit that is no text (the server sends none such) is taken as no unit.
    [{ objectType: 'gas', measurementUnit: 5 }, 10, 0, '10.0 psi', '+0.0 psi 24h'],
    [{ measurementUnit: 5 }, 36, 0, '3\' 0.0"', '+0.0" 24h'],
  ];
  page = await loadPage({
    sensors: kinds.map((kind, n) => {
      const entry = sensor(Object.assign({ sensorIndex: n + 1, label: 'Kind ' + n }, kind[0]), [1, 2, 3], kind[2]);
      entry.currentLevel = kind[1];
      return entry;
    }),
  });
  const shown = (page.cards()[0] || { sensors: [] }).sensors;
  checkEq('cards: one for each kind of sensor', shown.length, kinds.length);
  kinds.forEach((kind, n) => {
    const card = shown[n] || {};
    const of = 'cards: ' + JSON.stringify(kind[0]) + ' at ' + kind[1];
    checkEq(of + ': the reading', card.level, kind[3]);
    checkEq(of + ': the change', card.change, kind[4]);
    const figure = typeof kind[2] === 'number' && isFinite(kind[2]);
    checkEq(of + ': the change\'s colour', card.changeClass,
            figure ? (kind[2] >= 0 ? 'positive' : 'negative') : undefined);
  });
  // A card without a figure has no place for one: nothing of the change's markup is written.
  const firstSite = page.byId('sitesContainer').children[0];
  const grid = firstSite ? firstSite.inMarkup['.sensor-grid'] : null;
  kinds.forEach((kind, n) => {
    const markup = grid && grid.children[n] ? grid.children[n].innerHTML : '';
    const figure = typeof kind[2] === 'number' && isFinite(kind[2]);
    checkEq('cards: ' + JSON.stringify(kind[0]) + ' at ' + kind[1] + ': the change is written ' +
            (figure ? 'once' : 'nowhere'), markup.split('tank-change').length - 1, figure ? 1 : 0);
    checkEq('cards: ' + JSON.stringify(kind[0]) + ' at ' + kind[1] + ': "24h" is written ' +
            (figure ? 'once' : 'nowhere'), markup.split('24h').length - 1, figure ? 1 : 0);
  });
  checkEq('cards, each kind: no error', page.errors.join(' | '), '');
  checkEq('cards, each kind: the summary counts them', page.byId('statTotalTanks').textContent, kinds.length);
}

// ---------------------------------------------------------------------------
// Level Trends: the chart's axis and its lines say the unit
// ---------------------------------------------------------------------------

async function testLevelChart() {
  // Tanks alone: as before.
  let fleet = [diesel(), water()];
  let page = await loadPage({ sensors: fleet });
  let chart = page.chart('levelChart');
  checkSame('chart, tanks: the lines\' names', chart.labels, ['Yard - Diesel Tank', 'Yard - Water Tank']);
  checkEq('chart, tanks: the axis', chart.yTitle, 'Level (inches)');
  checkSame('chart, tanks: the readings', chart.points, fleet.map(points));
  checkEq('chart, tanks: no error', page.errors.join(' | '), '');

  // A wellhead alone: the axis says psi, and the one line needs no unit.
  fleet = [wellhead()];
  page = await loadPage({ sensors: fleet });
  chart = page.chart('levelChart');
  checkSame('chart, a wellhead: the line\'s name', chart.labels, ['Wellsite - Wellhead']);
  checkEq('chart, a wellhead: the axis', chart.yTitle, 'Reading (psi)');
  checkSame('chart, a wellhead: the readings', chart.points, fleet.map(points));
  checkEq('chart, a wellhead: no error', page.errors.join(' | '), '');

  // Both: one axis holds two units, so the axis says so and each line says its own.
  fleet = [wellhead(), diesel(), water()];
  page = await loadPage({ sensors: fleet });
  const mixed = ['Wellsite - Wellhead (psi)', 'Yard - Diesel Tank (in)', 'Yard - Water Tank (in)'];
  chart = page.chart('levelChart');
  checkSame('chart, mixed: the lines\' names', chart.labels, mixed);
  checkEq('chart, mixed: the axis', chart.yTitle, 'Reading (mixed units)');
  checkSame('chart, mixed: the readings', chart.points, fleet.map(points));
  checkSame('chart, mixed: the sites to choose from',
            page.byId('siteFilter').options.map(o => o.value), ['all', 'Wellsite', 'Yard']);
  checkSame('chart, mixed: the sensors to choose from', page.byId('sensorFilter').options.map(o => o.textContent),
            ['All Sensors', 'Wellsite - Wellhead', 'Yard - Diesel Tank', 'Yard - Water Tank']);
  // A canvas does not know the style sheet's names: "var(--chart-grid)" drew black lines.
  checkSame('chart, mixed: the lines of the grid', chart.grids, [GRID_COLOR, GRID_COLOR]);

  // The chart goes by the sensors it shows: one site's at a time.
  await page.choose('siteFilter', 'Wellsite');
  chart = page.chart('levelChart');
  checkSame('chart, mixed, the wellhead\'s site: the line\'s name', chart.labels, ['Wellsite - Wellhead']);
  checkEq('chart, mixed, the wellhead\'s site: the axis', chart.yTitle, 'Reading (psi)');
  await page.choose('siteFilter', 'Yard');
  chart = page.chart('levelChart');
  checkSame('chart, mixed, the tanks\' site: the lines\' names', chart.labels,
            ['Yard - Diesel Tank', 'Yard - Water Tank']);
  checkEq('chart, mixed, the tanks\' site: the axis', chart.yTitle, 'Level (inches)');
  await page.choose('siteFilter', 'all');
  chart = page.chart('levelChart');
  checkSame('chart, mixed, all sites again: the lines\' names', chart.labels, mixed);
  checkEq('chart, mixed, all sites again: the axis', chart.yTitle, 'Reading (mixed units)');

  // A shorter range loads the data anew and leaves the units as they are.
  await page.choose('rangeSelect', '24h');
  chart = page.chart('levelChart');
  checkSame('chart, mixed, 24 hours: the lines\' names', chart.labels, mixed);
  checkEq('chart, mixed, 24 hours: the axis', chart.yTitle, 'Reading (mixed units)');
  checkEq('chart, mixed, 24 hours: the data is asked for again',
          page.fetched.filter(a => a.indexOf('/api/history?days=') === 0).length, 2);

  // One sensor chosen: the page asks for its data and draws it alone. The filters are written anew
  // with the data, and keep what was chosen (they used to fall back to "All" at each load, so
  // choosing a sensor never did anything).
  await page.choose('sensorFilter', 'dev:wellsite:1');
  chart = page.chart('levelChart');
  checkSame('chart, mixed, a sensor chosen: the lines\' names', chart.labels, ['Wellsite - Wellhead']);
  checkEq('chart, mixed, a sensor chosen: the axis', chart.yTitle, 'Reading (psi)');
  checkEq('chart, mixed, a sensor chosen: the data is asked for', page.fetched.filter(a => a === '/api/history').length, 1);
  checkEq('chart, mixed: no error', page.errors.join(' | '), '');

  // Two units, neither of them inches.
  page = await loadPage({
    sensors: [wellhead(), sensor({ site: 'Plant', label: 'Compressor', objectType: 'rpm', measurementUnit: 'rpm' },
                                 [1800, 1790, 1780], -20)],
  });
  chart = page.chart('levelChart');
  checkSame('chart, psi and rpm: the lines\' names', chart.labels,
            ['Wellsite - Wellhead (psi)', 'Plant - Compressor (rpm)']);
  checkEq('chart, psi and rpm: the axis', chart.yTitle, 'Reading (mixed units)');

  // One unit said three ways (as configured, in capitals, by the type alone) is one unit.
  page = await loadPage({
    sensors: [wellhead(), sensor({ label: 'Separator', measurementUnit: 'PSI' }, [100, 101], 1),
              sensor({ label: 'Flowline', sensorIndex: 2, objectType: 'gas' }, [14, 14.2], 0.2)],
  });
  chart = page.chart('levelChart');
  checkSame('chart, psi three ways: the lines\' names', chart.labels,
            ['Wellsite - Wellhead', 'Yard - Separator', 'Yard - Flowline']);
  checkEq('chart, psi three ways: the axis', chart.yTitle, 'Reading (psi)');

  // A unit the page has no short name for is on the axis as it was configured.
  page = await loadPage({
    sensors: [sensor({ label: 'Header', objectType: 'gas', measurementUnit: 'bar' }, [2, 2.1], 0.1)],
  });
  checkEq('chart, bar: the axis', page.chart('levelChart').yTitle, 'Reading (bar)');

  // The chart draws the first eight sensors, and its units are theirs alone.
  const tanks = [];
  for (let n = 1; n <= 8; n++) tanks.push(sensor({ sensorIndex: n, label: 'Tank ' + n }, [10 + n, 11 + n], 1));
  page = await loadPage({ sensors: tanks.concat([wellhead()]) });
  chart = page.chart('levelChart');
  checkSame('chart, eight tanks then a wellhead: the lines\' names', chart.labels, tanks.map(t => 'Yard - ' + t.label));
  checkEq('chart, eight tanks then a wellhead: the axis', chart.yTitle, 'Level (inches)');
  page = await loadPage({ sensors: [wellhead()].concat(tanks) });
  chart = page.chart('levelChart');
  checkSame('chart, a wellhead then eight tanks: the lines\' names', chart.labels,
            ['Wellsite - Wellhead (psi)'].concat(tanks.slice(0, 7).map(t => 'Yard - ' + t.label + ' (in)')));
  checkEq('chart, a wellhead then eight tanks: the axis', chart.yTitle, 'Reading (mixed units)');
  checkEq('chart, nine sensors: no error', page.errors.join(' | '), '');

  // A sensor with no reading in the range still has its line's name in the legend, so the chart
  // goes by it too: a wellhead silent for three days, in the chart of the last 24 hours.
  fleet = [silentWellhead(3 * 86400), diesel(), water()];
  page = await loadPage({ sensors: fleet });
  await page.choose('rangeSelect', '24h');
  chart = page.chart('levelChart');
  checkSame('chart, a silent wellhead, 24 hours: the lines\' names', chart.labels, mixed);
  checkEq('chart, a silent wellhead, 24 hours: the axis', chart.yTitle, 'Reading (mixed units)');
  checkSame('chart, a silent wellhead, 24 hours: the readings', chart.points, [[], points(fleet[1]), points(fleet[2])]);
  checkEq('chart, a silent wellhead: no error', page.errors.join(' | '), '');

  // No history at all: an empty chart with the axis it had.
  page = await loadPage({ sensors: [] });
  chart = page.chart('levelChart');
  checkSame('chart, no history: no line', chart.labels, []);
  checkEq('chart, no history: the axis', chart.yTitle, 'Level (inches)');
  checkSame('chart, no history: no card', page.cards(), []);
  checkEq('chart, no history: no error', page.errors.join(' | '), '');
}

// The filters keep their choice while there is something to it, and a site's list has its own
// sensors only.
async function testFilters() {
  const chosen = page => [page.byId('siteFilter').value, page.byId('sensorFilter').value];
  const listed = page => page.byId('sensorFilter').options.map(o => o.value);
  const page = await loadPage({ sensors: [wellhead(), diesel(), water()] });
  checkSame('filters: all at the start', chosen(page), ['all', 'all']);
  await page.choose('siteFilter', 'Yard');
  checkSame('filters: a site\'s own sensors', listed(page), ['all', 'dev:yard:1', 'dev:yard:2']);
  await page.choose('sensorFilter', 'dev:yard:2');
  await page.choose('rangeSelect', '7d');
  checkSame('filters: another range keeps site and sensor', chosen(page), ['Yard', 'dev:yard:2']);
  checkSame('filters: the chart shows that sensor', page.chart('levelChart').labels, ['Yard - Water Tank']);
  checkEq('filters: and so does the file', page.exportCsv().text, csvInches([water()]));

  // The data comes with another sensor before it: the choice is the sensor, not its place.
  page.sensors = [sensor({ client: 'dev:new', site: 'Annex', label: 'New Tank' }, [1, 2], 0), wellhead(), diesel(), water()];
  await page.choose('rangeSelect', '30d');
  checkSame('filters: a new sensor in front of it', chosen(page), ['Yard', 'dev:yard:2']);
  checkSame('filters: the chart shows the same sensor', page.chart('levelChart').labels, ['Yard - Water Tank']);

  // Another site: that sensor is none of its own.
  await page.choose('siteFilter', 'Wellsite');
  checkSame('filters: another site', chosen(page), ['Wellsite', 'all']);
  checkSame('filters: another site\'s chart', page.chart('levelChart').labels, ['Wellsite - Wellhead']);

  // The site's client was removed: everything is shown again.
  page.sensors = [diesel(), water()];
  await page.choose('rangeSelect', '7d');
  checkSame('filters: a site that is gone', chosen(page), ['all', 'all']);
  checkSame('filters: its chart', page.chart('levelChart').labels, ['Yard - Diesel Tank', 'Yard - Water Tank']);
  checkEq('filters: no error', page.errors.join(' | '), '');
}

// ---------------------------------------------------------------------------
// Without the internet: no chart library, and the page works all the same
// ---------------------------------------------------------------------------

async function testNoLibrary() {
  const fleet = [wellhead(), diesel(), water()];
  for (const missing of [true, 'adapter']) {
    const of = missing === true ? 'no library: ' : 'no date adapter: ';
    const page = await loadPage({ sensors: fleet, noLibrary: missing });
    checkEq(of + 'the sensors are counted', page.byId('statTotalTanks').textContent, 3);
    checkSame(of + 'each site has its card', page.cards().map(c => c.sensors.length), [1, 2]);
    checkEq(of + 'the file has every reading', page.exportCsv().text, csvUnits(fleet, ['psi', 'inches', 'inches']));
    const box = id => page.byId(id).parentNode.children.filter(c => c.className === 'empty-state').map(c => c.textContent);
    ['levelChart', 'alarmChart'].forEach(id => {
      checkEq(of + id + ': the place is not left empty', page.byId(id).style.display, 'none');
      checkEq(of + id + ': it says why', box(id).length === 1 &&
              box(id)[0].indexOf(missing === true ? 'could not load the chart library' : 'date adapter') > 0, true);
    });
    await page.choose('siteFilter', 'Yard');
    await page.choose('rangeSelect', '7d');
    checkEq(of + 'said once, however often it is drawn', box('levelChart').length, 1);
    checkSame(of + 'the filters work', [page.byId('siteFilter').value, page.cards().length], ['Yard', 2]);
    checkEq(of + 'no error', page.errors.join(' | '), '');
  }
}

// ---------------------------------------------------------------------------
// The line under the summary: what the page shows, and what the server keeps besides
// ---------------------------------------------------------------------------

async function testDataLine() {
  const said = async dataInfo => {
    const page = await loadPage({ sensors: [diesel()], dataInfo });
    checkEq('data line: no error', page.errors.join(' | '), '');
    return page.byId('dataSourceBanner').textContent;
  };
  const shown = 'Shown here: the last 90 readings of each sensor, up to 7 days back.';
  checkEq('data line: without FTP', await said({}), shown + ' With FTP set up, monthly summaries can be kept there.');
  checkEq('data line: summaries on the flash', await said({ warmTierAvailable: true, ftpConfigured: true }),
          shown + ' The server also keeps daily summaries for 3 months. Monthly summaries on the FTP server are off ' +
          '(Server Settings).');
  checkEq('data line: summaries on the FTP server', await said({ warmTierAvailable: true, ftpConfigured: true,
                                                                coldTierAvailable: true }),
          shown + ' The server also keeps daily summaries for 3 months. Monthly summaries go to the FTP server ' +
          '(none sent yet).');
}

// ---------------------------------------------------------------------------
// Export CSV: a unit for each reading, where one is needed
// ---------------------------------------------------------------------------

async function testExport() {
  // Tanks alone: the file as it was, column for column.
  let fleet = [diesel(), water()];
  let page = await loadPage({ sensors: fleet });
  let file = page.exportCsv();
  checkEq('export, tanks: the file', file.text, csvInches(fleet));
  checkEq('export, tanks: the file\'s name', file.name, 'tank_history.csv');

  // A wellhead among them: a column says each reading's unit.
  fleet = [wellhead(), diesel(), water()];
  page = await loadPage({ sensors: fleet });
  file = page.exportCsv();
  checkEq('export, mixed: the file', file.text, csvUnits(fleet, ['psi', 'inches', 'inches']));
  checkEq('export, mixed: the file\'s name', file.name, 'tank_history.csv');
  checkEq('export, mixed: the wellhead\'s first line', file.text.split('\n')[1],
          '"Wellsite","Wellhead",' + iso(NOW - 600 - 7200) + ',34.50,"psi"');

  // The file holds the sensors the filter shows, and goes by their units.
  await page.choose('siteFilter', 'Wellsite');
  checkEq('export, mixed, the wellhead\'s site: the file', page.exportCsv().text, csvUnits([fleet[0]], ['psi']));
  await page.choose('siteFilter', 'Yard');
  checkEq('export, mixed, the tanks\' site: the file', page.exportCsv().text, csvInches([fleet[1], fleet[2]]));
  checkEq('export, mixed: no error', page.errors.join(' | '), '');

  // A sensor with no reading in the range has no line in the file, and no say in its layout: a
  // wellhead silent for three days leaves the file of the last 24 hours as tanks alone make it.
  fleet = [silentWellhead(3 * 86400), diesel(), water()];
  page = await loadPage({ sensors: fleet });
  checkEq('export, a silent wellhead, 30 days: the file', page.exportCsv().text,
          csvUnits(fleet, ['psi', 'inches', 'inches']));
  await page.choose('rangeSelect', '24h');
  checkEq('export, a silent wellhead, 24 hours: the file', page.exportCsv().text, csvInches([fleet[1], fleet[2]]));
  await page.choose('rangeSelect', '7d');
  checkEq('export, a silent wellhead, 7 days: the file', page.exportCsv().text,
          csvUnits(fleet, ['psi', 'inches', 'inches']));
  checkEq('export, a silent wellhead: no error', page.errors.join(' | '), '');
  // The layout and the lines go by one test of the range: a reading at the very start of the
  // range is in the file, and its unit with it.
  fleet = [silentWellhead(86400), diesel()];
  page = await loadPage({ sensors: fleet });
  await page.choose('rangeSelect', '24h');
  checkEq('export, a wellhead\'s last reading at the start of the range: the file', page.exportCsv().text,
          'Site,Sensor,Timestamp,Value,Unit\n"Wellsite","Wellhead",' + iso(NOW - 86400) + ',32.90,"psi"\n' +
          csvUnits([fleet[1]], ['inches']).split('\n').slice(1).join('\n'));
  fleet = [silentWellhead(86401), diesel()];
  page = await loadPage({ sensors: fleet });
  await page.choose('rangeSelect', '24h');
  checkEq('export, a wellhead\'s last reading a second before the range: the file', page.exportCsv().text,
          csvInches([fleet[1]]));
  // The range's end counts as its start does. A range of dates (days away from every reading
  // here, so that the PC's time zone changes nothing): a tank read 13 days ago is in it, a
  // wellhead read today is past its end; and the other way round.
  const custom = async fleetOf => {
    const made = await loadPage({ sensors: fleetOf });
    made.byId('startDate').value = '2026-12-01';
    made.byId('endDate').value = '2026-12-10';
    await made.choose('rangeSelect', 'custom');
    return made;
  };
  const oldTank = sensor({ client: 'dev:yard', label: 'Diesel Tank', objectType: 'tank', measurementUnit: 'inches' },
                         [60.4, 61.3, 63], 0, 13 * 86400);
  page = await custom([wellhead(), oldTank]);
  checkEq('export, dates, a wellhead read after them: the file', page.exportCsv().text, csvInches([oldTank]));
  const oldWellhead = silentWellhead(13 * 86400);
  page = await custom([oldWellhead, diesel()]);
  checkEq('export, dates, a tank read after them: the file', page.exportCsv().text, csvUnits([oldWellhead], ['psi']));
  checkEq('export, dates: no error', page.errors.join(' | '), '');
  // Nothing in the range at all: the old heading alone, as for no history.
  page = await loadPage({ sensors: [silentWellhead(3 * 86400)] });
  await page.choose('rangeSelect', '24h');
  checkEq('export, nothing in the range: the file', page.exportCsv().text, 'Site,Tank,Timestamp,Level (inches)\n');
  checkEq('export, nothing in the range: no error', page.errors.join(' | '), '');

  // Units as the file names them: the page's short name, the unit as configured where it has
  // none, and a quote in a unit doubled, as in a site's or a sensor's name.
  fleet = [sensor({ label: 'A', objectType: 'gas' }, [1.5], 0),
           sensor({ label: 'B', measurementUnit: 'PSI' }, [2], 0),
           sensor({ label: 'C', measurementUnit: 'Inches' }, [3], 0),
           sensor({ label: 'D', measurementUnit: 'bar' }, [4], 0),
           sensor({ label: 'E', measurementUnit: 'in"Hg' }, [5], 0),
           sensor({ label: 'F', objectType: 'flow' }, [6], 0),
           sensor({ label: 'G', objectType: 'rpm', measurementUnit: 'rpm' }, [7], 0)];
  page = await loadPage({ sensors: fleet });
  checkEq('export, each unit: the file', page.exportCsv().text,
          csvUnits(fleet, ['psi', 'psi', 'inches', 'bar', 'in""Hg', 'gpm', 'rpm']));
  checkEq('export, each unit: no error', page.errors.join(' | '), '');

  // Nothing to export: the old heading alone.
  page = await loadPage({ sensors: [] });
  checkEq('export, no history: the file', page.exportCsv().text, 'Site,Tank,Timestamp,Level (inches)\n');
}

// ---------------------------------------------------------------------------
// Archived clients: the chart of a removed client, by the units its archive names
// ---------------------------------------------------------------------------

// An archive as archiveClientToFtp() writes it: the client's sensors, and each one's readings as
// [time, reading] pairs.
function archive(sensors, history) {
  return { clientUid: 'dev:old', site: 'Old Pad', archivedAt: NOW - 86400, sensors, history };
}
const archived = (sensorIndex, objectType, measurementUnit) =>
  ({ sensorIndex, label: 'Sensor ' + sensorIndex, objectType, sensorType: 'analog', measurementUnit });
const readingsOf = (sensorIndex, levels) =>
  ({ sensorIndex, readings: levels.map((level, i) => [NOW - 90 * 86400 + i * 3600, level]) });

async function testArchived() {
  const files = {
    // A wellhead; two tanks; a wellhead and a tank.
    'psi.json': archive([archived(1, 'gas', 'psi')], [readingsOf(1, [30, 31, 32])]),
    'tanks.json': archive([archived(1, 'tank', 'inches'), archived(2, 'tank', 'inches')],
                          [readingsOf(1, [40, 41]), readingsOf(2, [50, 51])]),
    'mixed.json': archive([archived(1, 'gas', 'psi'), archived(2, 'tank', 'inches')],
                          [readingsOf(1, [30, 31]), readingsOf(2, [50, 51])]),
    // A sensor with no reading is not drawn and takes no part in the units, wherever it is listed.
    'quiet-tank.json': archive([archived(1, 'gas', 'psi'), archived(2, 'tank', 'inches')],
                               [readingsOf(1, [30, 31]), readingsOf(2, [])]),
    'quiet-first.json': archive(
      [archived(1, 'tank', 'inches'), archived(2, 'gas', 'psi'), archived(3, 'tank', 'inches')],
      [readingsOf(1, []), readingsOf(2, [30, 31]), readingsOf(3, [50, 51])]),
    // The sensors are matched by their numbers, not by their places in the lists.
    'other-order.json': archive([archived(2, 'tank', 'inches'), archived(1, 'gas', 'psi')],
                                [readingsOf(1, [30, 31]), readingsOf(2, [50, 51])]),
    // An archive that says nothing of its sensors, or nothing that can be read, is drawn as
    // before: in inches.
    'no-sensors.json': { clientUid: 'dev:old', site: 'Old Pad', history: [readingsOf(1, [30, 31])] },
    'odd-sensors.json': archive('none', [readingsOf(1, [30, 31])]),
    'null-sensor.json': archive([null, { sensorIndex: 1, measurementUnit: 7 }], [readingsOf(1, [30, 31])]),
    'unlisted.json': archive([archived(2, 'gas', 'psi')], [readingsOf(1, [30, 31])]),
  };
  const names = Object.keys(files);
  const page = await loadPage({
    sensors: [diesel()],
    archives: names.map(name => ({ clientUid: 'dev:old', site: 'Old Pad', displayLabel: 'Old Pad', sensorCount: 2,
                                   firstSeenEpoch: NOW - 200 * 86400, lastUpdateEpoch: NOW - 90 * 86400,
                                   ftpFile: name })),
    files,
  });
  checkEq('archived: the clients are listed', page.byId('archivedList').children.length, names.length);

  const expected = {
    'psi.json': [['Old Pad Sensor 1'], 'Reading (psi)'],
    'tanks.json': [['Old Pad Sensor 1', 'Old Pad Sensor 2'], 'Level (inches)'],
    'mixed.json': [['Old Pad Sensor 1 (psi)', 'Old Pad Sensor 2 (in)'], 'Reading (mixed units)'],
    'quiet-tank.json': [['Old Pad Sensor 1'], 'Reading (psi)'],
    'quiet-first.json': [['Old Pad Sensor 2 (psi)', 'Old Pad Sensor 3 (in)'], 'Reading (mixed units)'],
    'other-order.json': [['Old Pad Sensor 1 (psi)', 'Old Pad Sensor 2 (in)'], 'Reading (mixed units)'],
    'no-sensors.json': [['Old Pad Sensor 1'], 'Level (inches)'],
    'odd-sensors.json': [['Old Pad Sensor 1'], 'Level (inches)'],
    'null-sensor.json': [['Old Pad Sensor 1'], 'Level (inches)'],
    'unlisted.json': [['Old Pad Sensor 1'], 'Level (inches)'],
  };
  for (let n = 0; n < names.length; n++) {
    const name = names[n];
    await page.loadArchive(n);
    const chart = page.chart('archivedChart');
    checkSame('archived, ' + name + ': the lines\' names', chart.labels, expected[name][0]);
    checkEq('archived, ' + name + ': the axis', chart.yTitle, expected[name][1]);
    checkEq('archived, ' + name + ': the page says it is loaded', page.byId('toast').textContent, 'Loaded: Old Pad');
    checkSame('archived, ' + name + ': the readings', chart.points,
              files[name].history.filter(h => h.readings.length).map(h => h.readings));
  }
  // The page's own chart is as it was beside them.
  checkEq('archived: the live sensors\' axis', page.chart('levelChart').yTitle, 'Level (inches)');
  checkEq('archived: no error', page.errors.join(' | '), '');
}

// ---------------------------------------------------------------------------
// The page names a unit as the dashboard and the site page do
// ---------------------------------------------------------------------------

function testSameNames() {
  const history = scriptFunction(HISTORY_SCRIPT, 'unitLabel', 'HISTORICAL_DATA_HTML');
  ['DASHBOARD_HTML', 'SITE_CONFIG_HTML'].forEach(name => {
    checkEq('unitLabel() is ' + name + '\'s', history,
            scriptFunction(pageScript(pageText(name), name), 'unitLabel', name));
  });
}

// ---------------------------------------------------------------------------
// The server gives each sensor's type and unit
// ---------------------------------------------------------------------------

// A function of the sketch, from the first line of its definition to its closing brace, without
// its comments (strings and character constants are stepped over, so a brace in one is not
// counted).
function sketchFunction(name) {
  const head = new RegExp('^static\\s+[\\w\\s\\*&:<>]*\\b' + name + '\\s*\\([^;{}]*\\)\\s*\\{', 'm').exec(sketchText);
  if (!head) throw new Error(name + '() not found in ' + SKETCH + ': update this test');
  let code = '';
  let depth = 0;
  for (let i = head.index; i < sketchText.length; i++) {
    const c = sketchText[i];
    const two = sketchText.substr(i, 2);
    if (two === '//') {
      i = sketchText.indexOf('\n', i) - 1;
    } else if (two === '/*') {
      i = sketchText.indexOf('*/', i + 2) + 1;
    } else if (c === '"' || c === '\'') {
      if (c === '"' && sketchText[i - 1] === 'R') throw new Error(name + '() holds a raw string: update this test');
      const start = i;
      for (i++; sketchText[i] !== c; i++) if (sketchText[i] === '\\') i++;
      code += sketchText.slice(start, i + 1);
    } else {
      code += c;
      if (c === '{') depth++;
      else if (c === '}' && --depth === 0) return code;
    }
    if (i < head.index) break;  // a comment that does not end
  }
  throw new Error(name + '() is not terminated: update this test');
}

// history_units_test.cpp tests addHistorySensorDisplay(); this holds that sendHistoryJson() calls
// it for each sensor, on the sensor's own entry, between the keys the page reads before and after.
function testServerAsks() {
  const body = sketchFunction('sendHistoryJson');
  const calls = body.match(/\baddHistorySensorDisplay\s*\(/g) || [];
  checkEq('server: sendHistoryJson() asks for a sensor\'s type and unit in one place', calls.length, 1);
  const call = body.search(
    /\baddHistorySensorDisplay\s*\(\s*sensorObj\s*,\s*hist\.clientUid\s*,\s*hist\.sensorIndex\s*\)\s*;/);
  const label = body.search(/sensorObj\s*\[\s*"label"\s*\]\s*=/);
  const height = body.search(/sensorObj\s*\[\s*"heightInches"\s*\]\s*=/);
  check('server: it asks for the sensor whose entry it writes', call >= 0, 'no such call in sendHistoryJson()');
  check('server: it asks while it writes the entry (after "label", before "heightInches")',
        label >= 0 && label < call && call < height,
        'label at ' + label + ', the call at ' + call + ', heightInches at ' + height);
}

process.on('unhandledRejection', err => {
  check('nothing the page waits for fails unseen', false, err && err.stack ? err.stack : String(err));
});

(async () => {
  for (const test of [testCards, testLevelChart, testFilters, testNoLibrary, testDataLine, testExport, testArchived,
                      testSameNames, testServerAsks]) {
    try {
      await test();
    } catch (err) {
      check(test.name + ' ran', false, err && err.stack ? err.stack : String(err));
    }
  }
  await tick();
  console.log('history_page: ' + checks + ' checks, ' + failures + ' failures');
  process.exit(failures === 0 ? 0 : 1);
})();
