// Host test for the solar charger's badge on the server's site page: chargerBadge() in
// SITE_CONFIG_HTML.
//
//   node charger_badge_test.js        (or: make test)
//
// The function is read from the sketch, so the test covers what the page runs. It is fed the
// object that charger::writePage() writes for each client (TankAlarm_ChargerWatch.h), in the
// forms that tests/host/charger_watch checks that function to write; and the names that the two
// use are held against each other.
//
// The badge is a button like the solar panel's, which stands before it, and the listener on
// panelBadge()'s line of the page opens and closes the details of both. So the two lines run
// together here, with made-up elements for the listener: each badge has details of its own.
// panel_badge_test.js checks the contrast of the colours.
//
// At its end the test runs the two functions that tell of the RS-485 link to the charger, the site
// page's solarBadge() and the client console's solarHealthHtml(): they say nothing of the charger's
// set points.

'use strict';

const fs = require('fs');
const path = require('path');
const vm = require('vm');

const ROOT = path.resolve(__dirname, '../../..');
const SKETCH = path.join(ROOT, 'TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino');
const HEADER = path.join(ROOT, 'TankAlarm-112025-Common/src/TankAlarm_ChargerWatch.h');

let checks = 0;
let failures = 0;

function checkEq(name, actual, expected) {
  checks++;
  if (actual !== expected) {
    failures++;
    console.log('FAIL ' + name + ':\n  got      ' + JSON.stringify(actual) + '\n  expected ' + JSON.stringify(expected));
  }
}

// ---------------------------------------------------------------------------
// The page
// ---------------------------------------------------------------------------

function sitePage() {
  const text = fs.readFileSync(SKETCH, 'utf8');
  const head = 'static const char SITE_CONFIG_HTML[] PROGMEM = R"HTML(';
  const start = text.indexOf(head);
  const end = text.indexOf(')HTML";', start);
  if (start < 0 || end < 0) throw new Error('SITE_CONFIG_HTML not found in ' + SKETCH);
  // A page is written as raw string literals side by side, which the compiler joins.
  return text.slice(start + head.length, end).split(')HTML" R"HTML(').join('');
}

const PAGE = sitePage();

// A function that has a line of the page to itself.
function lineOf(name) {
  const lines = PAGE.split('\n').filter(l => l.startsWith('function ' + name + '('));
  if (lines.length !== 1) throw new Error('expected one line with ' + name + '() in SITE_CONFIG_HTML, found ' + lines.length);
  return lines[0];
}

const SOURCE = lineOf('chargerBadge');
const NOW = 1798100000;  // the test's clock, UTC seconds

const listeners = [];
const sandbox = {
  Date: { now: () => NOW * 1000 },
  escapeHtml: t => String(t).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;'),
  formatEpoch: e => 'T' + e,
  document: { addEventListener: (type, fn) => listeners.push({ type: type, fn: fn }) },
};
vm.createContext(sandbox);
vm.runInContext(lineOf('panelBadge') + '\n' + SOURCE + '\nthis.badges = { panel: panelBadge, charger: chargerBadge };', sandbox);
const badge = sandbox.badges.charger;

// A button with its label, its colour and a mark that says whether its details are shown, then the
// details on a line of their own: the panel badge's, but for the words.
const BADGE_RE = new RegExp(
  '^ <button type="button" class="panel-badge" data-uid="([^"]*)" aria-expanded="(true|false)" ' +
  'style="font:inherit;font-size:0\\.7rem;color:([^;]+);background:none;border:1px solid ([^;]+);border-radius:3px;' +
  'margin:0 0 0 8px;padding:1px 6px;white-space:nowrap;transform:none;box-shadow:none;">([^<]*) ' +
  '<span aria-hidden="true">(&#9662;|&#9652;)</span></button>' +
  '<div( hidden)? style="flex-basis:100%;font-size:0\\.8rem;font-weight:400;color:var\\(--muted\\);margin-top:2px;">([^<]*)</div>$');

function parts(html) {
  const m = BADGE_RE.exec(html);
  if (!m || m[3] !== m[4]) return { broken: html };
  const open = m[2] === 'true';
  if ((m[6] === '&#9652;') !== open || (m[7] === undefined) !== open) return { broken: html };
  return { uid: m[1], open: open, colour: m[3], label: m[5], details: m[8] };
}

const COLOURS = new Set();

function checkBadge(name, chg, label, colour, details) {
  const got = parts(badge({ uid: 'dev:1', chg: chg }));
  checkEq(name + ': one badge', got.broken, undefined);
  checkEq(name + ': label', got.label, label);
  checkEq(name + ': colour', got.colour, colour);
  checkEq(name + ': details', got.details, details);
  checkEq(name + ': details hidden', got.open, false);
  COLOURS.add(got.colour);
}

const OK = 'var(--ok)', WARN = 'var(--warn)', DANGER = 'var(--danger)', MUTED = 'var(--muted)';
const ON = 'The solar charger\'s LOAD output is on.';
const OFF = 'The solar charger\'s LOAD output is off.';
const NEAR = 'The battery is close to the voltage at which the solar charger switches its LOAD output off.';
const CUT = 'The battery is low, and the solar charger switched its LOAD output off.';
const UNKNOWN = 'It is not known whether the solar charger\'s LOAD output is on.';
const NO_FAULT = ' The charger reports no fault.';
const NOT_READ = ' The charger\'s faults are not known.';
const OTHERS = ' Its other faults are not known.';
const AT = NOW - 3600;

// ---------------------------------------------------------------------------
// (a) where the page shows it, and what it reads
// ---------------------------------------------------------------------------

checkEq('(a) the page shows it once, after the panel\'s', PAGE.split('${panelBadge(client)}${chargerBadge(client)}').length, 2);
checkEq('(a) and nowhere else', PAGE.split('chargerBadge(').length, 3);
checkEq('(a) "chg" is handed on to the client in both places', PAGE.split('chg:c.chg||null').length, 3);
{
  // Every name that charger::writePage() writes is one that the badge reads, and none is missing.
  const header = fs.readFileSync(HEADER, 'utf8');
  const start = header.indexOf('inline void writePage(');
  const body = header.slice(start, header.indexOf('\n}\n', start));
  checkEq('(a) writePage() found', start > 0 && body.length > 500, true);
  const written = new Set([...body.matchAll(/\bout\["(\w+)"\]/g)].map(m => m[1]));
  const read = new Set([...SOURCE.matchAll(/\bg\.(\w+)/g)].map(m => m[1]));
  checkEq('(a) the names written and read', [...written].sort().join(' '), [...read].sort().join(' '));
  checkEq('(a) "chg" is what it writes', body.includes('client["chg"].to<JsonObject>()'), true);
}

// ---------------------------------------------------------------------------
// (b) no badge where nothing was heard of a charger
// ---------------------------------------------------------------------------

checkEq('(b) no client', badge(undefined), '');
checkEq('(b) no charger', badge({ uid: 'dev:1' }), '');
checkEq('(b) null', badge({ uid: 'dev:1', chg: null }), '');

// ---------------------------------------------------------------------------
// (c) LOAD
// ---------------------------------------------------------------------------

checkBadge('(c) on', { at: AT, ls: 1, lvd: 11.5, flt: '' }, 'Charger OK', OK, ON + ' The cut-off is at 11.5 V.' + NO_FAULT);
// Whether it is well is not known without its faults.
checkBadge('(c) on, no more than that', { at: AT, ls: 1 }, 'Charger: LOAD on', OK, ON + NOT_READ);
checkBadge('(c) near the cut-off, on', { at: AT, ls: 1, cut: 1, lvd: 11.5 }, 'Charger: near LOAD cut-off', WARN,
           NEAR + ' The cut-off is at 11.5 V.' + NOT_READ);
checkBadge('(c) near the cut-off, the charger\'s own warning', { at: AT, ls: 2, cut: 1, lvd: 11.12, flt: '' },
           'Charger: near LOAD cut-off', WARN, NEAR + ' The cut-off is at 11.1 V.' + NO_FAULT);
checkBadge('(c) off, low battery', { at: AT, ls: 3, cut: 2, lvd: 11.5 }, 'Charger: LOAD off, low battery', DANGER,
           CUT + ' The cut-off is at 11.5 V.' + NOT_READ);
checkBadge('(c) off, low battery, cut-off not known', { at: AT, ls: 3, cut: 2 }, 'Charger: LOAD off, low battery', DANGER, CUT + NOT_READ);
// Without the word that it was the battery.
checkBadge('(c) off', { at: AT, ls: 3, flt: '' }, 'Charger: LOAD off', DANGER, OFF + NO_FAULT);
checkBadge('(c) off by a fault', { at: AT, ls: 4, flt: '' }, 'Charger: LOAD off', DANGER, OFF + NO_FAULT);
checkBadge('(c) off by a command', { at: AT, ls: 5, flt: '' }, 'Charger: LOAD off', DANGER, OFF + NO_FAULT);
checkBadge('(c) off by a command, near the cut-off', { at: AT, ls: 5, cut: 1, flt: '' }, 'Charger: LOAD off', DANGER, OFF + NO_FAULT);
checkBadge('(c) not known', { at: AT, lvd: 11.4 }, 'Charger: LOAD not known', MUTED, UNKNOWN + ' The cut-off is at 11.4 V.' + NOT_READ);
checkBadge('(c) not known, as of a controller that was starting', { at: AT, flt: '' }, 'Charger: LOAD not known', MUTED, UNKNOWN + NO_FAULT);

// ---------------------------------------------------------------------------
// (d) faults and alarms
// ---------------------------------------------------------------------------

const HOT = 'charger hot';                                    // told of, and no alarm
const BAD = 'overload on LOAD, panel voltage too high';       // each of them an alarm
checkBadge('(d) named, no alarm', { at: AT, ls: 1, flt: HOT }, 'Charger OK', OK, ON + ' The charger reports: ' + HOT + '.');
checkBadge('(d) an alarm', { at: AT, ls: 1, flt: BAD, al: 1 }, 'Charger: fault', DANGER, ON + ' The charger reports: ' + BAD + '.');
checkBadge('(d) an alarm, LOAD off', { at: AT, ls: 4, flt: BAD, al: 1 }, 'Charger: fault', DANGER, OFF + ' The charger reports: ' + BAD + '.');
checkBadge('(d) an alarm, near the cut-off', { at: AT, ls: 1, cut: 1, lvd: 11.5, flt: BAD, al: 1 }, 'Charger: fault', DANGER,
           NEAR + ' The cut-off is at 11.5 V. The charger reports: ' + BAD + '.');
checkBadge('(d) an alarm, LOAD not known', { at: AT, flt: BAD, al: 1 }, 'Charger: fault', DANGER, UNKNOWN + ' The charger reports: ' + BAD + '.');
// Every fault and alarm at once, as the server names them all (charger::writePage(),
// CONDITION_NAMES_MAX): each of them is in the details, which have no limit of their own.
const EVERY = 'short circuit on LOAD, overload on LOAD, charger overheated, battery voltage too high, panel voltage too high, ' +
              'charge current too high, charging transistor shorted, LOAD transistor shorted, charger transistor open, charger miswired, ' +
              'charger software fault, charger temperature sensor failed, battery temperature sensor lost, ' +
              'battery temperature sensor miswired, charger hot, restart due for new settings, not calibrated, current reading off';
checkEq('(d) every one of them is 440 characters', EVERY.length, 440);
checkBadge('(d) every one of them', { at: AT, ls: 1, flt: EVERY, al: 1 }, 'Charger: fault', DANGER, ON + ' The charger reports: ' + EVERY + '.');
// The battery has cut the power: that comes first.
checkBadge('(d) an alarm, off by the battery', { at: AT, ls: 3, cut: 2, lvd: 11.5, flt: BAD, al: 1 }, 'Charger: LOAD off, low battery', DANGER,
           CUT + ' The cut-off is at 11.5 V. The charger reports: ' + BAD + '.');
// The last report could not read all of them: those that are known, and no "OK".
checkBadge('(d) named, no alarm, not all read', { at: AT, ls: 1, flt: HOT, fltp: 1 }, 'Charger: LOAD on', OK,
           ON + ' The charger reports: ' + HOT + '.' + OTHERS);
checkBadge('(d) an alarm, not all read', { at: AT, ls: 1, lvd: 11.5, flt: BAD, fltp: 1, al: 1, ai: 85, aih: 24, ao: 18, aoh: 24 }, 'Charger: fault', DANGER,
           ON + ' The cut-off is at 11.5 V. The charger reports: ' + BAD + '.' + OTHERS +
           ' Up to its last report 8.5 Ah went into the battery in 24 h and 1.8 Ah went out of LOAD in 24 h.');
checkBadge('(d) not all read, near the cut-off', { at: AT, ls: 1, cut: 1, flt: HOT, fltp: 1 }, 'Charger: near LOAD cut-off', WARN,
           NEAR + ' The charger reports: ' + HOT + '.' + OTHERS);
checkBadge('(d) not all read, LOAD not known', { at: AT, flt: HOT, fltp: 1 }, 'Charger: LOAD not known', MUTED,
           UNKNOWN + ' The charger reports: ' + HOT + '.' + OTHERS);

// ---------------------------------------------------------------------------
// (e) the day's figures
// ---------------------------------------------------------------------------

const DAY = { at: AT, ls: 1, lvd: 11.5, flt: '', ai: 85, aih: 24, ao: 18, aoh: 24, pm: 49, vmp: 17.1, voc: 21.3, ta: [-10, 4], th: 23, tb: [2, 9] };
checkBadge('(e) all of them', DAY, 'Charger OK', OK,
           ON + ' The cut-off is at 11.5 V.' + NO_FAULT +
           ' Up to its last report 8.5 Ah went into the battery in 24 h and 1.8 Ah went out of LOAD in 24 h.' +
           ' The panel could give 49.0 W at the best sweep of its last day, at 17.1 V, and read 21.3 V without load.' +
           ' Temperatures: inside the charger 14 to 39 \u00b0F, its heatsink 73 \u00b0F at most, at the battery 36 to 48 \u00b0F.');
// Noughts are figures too.
checkBadge('(e) noughts', { at: AT, ls: 1, flt: '', ai: 0, aih: 1, ao: 0, aoh: 1, pm: 0, vmp: 0, voc: 0.4, ta: [0, 0], th: 0, tb: [0, 0] }, 'Charger OK', OK,
           ON + NO_FAULT + ' Up to its last report 0.0 Ah went into the battery in 1 h and 0.0 Ah went out of LOAD in 1 h.' +
           ' The panel could give 0.0 W at the best sweep of its last day, at 0.0 V, and read 0.4 V without load.' +
           ' Temperatures: inside the charger 32 \u00b0F, its heatsink 32 \u00b0F at most, at the battery 32 \u00b0F.');
checkBadge('(e) amp hours alone', { at: AT, ls: 1, flt: '', ai: 1234, aih: 720, ao: 5, aoh: 48 }, 'Charger OK', OK,
           ON + NO_FAULT + ' Up to its last report 123.4 Ah went into the battery in 720 h and 0.5 Ah went out of LOAD in 48 h.');
// A controller that gives only one of the two totals.
checkBadge('(e) those into the battery alone', { at: AT, ls: 1, flt: '', ai: 85, aih: 24 }, 'Charger OK', OK,
           ON + NO_FAULT + ' Up to its last report 8.5 Ah went into the battery in 24 h.');
checkBadge('(e) those out of LOAD alone', { at: AT, ls: 1, flt: '', ao: 18, aoh: 24 }, 'Charger OK', OK,
           ON + NO_FAULT + ' Up to its last report 1.8 Ah went out of LOAD in 24 h.');
checkBadge('(e) the sweep alone', { at: AT, ls: 1, flt: '', pm: 62.4, vmp: 16, voc: 20 }, 'Charger OK', OK,
           ON + NO_FAULT + ' The panel could give 62.4 W at the best sweep of its last day, at 16.0 V, and read 20.0 V without load.');
checkBadge('(e) the heatsink alone, below freezing', { at: AT, ls: 1, flt: '', th: -18 }, 'Charger OK', OK,
           ON + NO_FAULT + ' Temperatures: its heatsink 0 \u00b0F at most.');
checkBadge('(e) the battery\'s sensor alone', { at: AT, ls: 1, flt: '', tb: [-40, 60] }, 'Charger OK', OK,
           ON + NO_FAULT + ' Temperatures: at the battery -40 to 140 \u00b0F.');

// ---------------------------------------------------------------------------
// (f) nothing heard for over 48 hours: the badge says so, with what it said before
// ---------------------------------------------------------------------------

checkBadge('(f) 48 hours old is still shown', { at: NOW - 172800, ls: 1, flt: '' }, 'Charger OK', OK, ON + NO_FAULT);
checkBadge('(f) older than that', { at: NOW - 172801, ls: 1, flt: '' }, 'Charger: no recent report', MUTED,
           'Nothing heard of the solar charger since T' + (NOW - 172801) + '. Before that: Charger OK.');
// What a site says last before its power goes.
checkBadge('(f) an old cut', { at: NOW - 400000, ls: 3, cut: 2, lvd: 11.5 }, 'Charger: no recent report', MUTED,
           'Nothing heard of the solar charger since T' + (NOW - 400000) + '. Before that: Charger: LOAD off, low battery.');
checkBadge('(f) an old warning', { at: NOW - 400000, ls: 1, cut: 1, lvd: 11.5 }, 'Charger: no recent report', MUTED,
           'Nothing heard of the solar charger since T' + (NOW - 400000) + '. Before that: Charger: near LOAD cut-off.');
checkBadge('(f) ahead of the clock', { at: NOW + 500, ls: 1, flt: '' }, 'Charger OK', OK, ON + NO_FAULT);
{
  // The server leaves out each part that is older than that beside newer word: the two go by the same time.
  const recent = fs.readFileSync(HEADER, 'utf8').match(/\bRECENT_SEC = (\d+)UL \* (\d+)UL;/);
  checkEq('(f) the server\'s limit', recent && recent[1] * recent[2], 172800);
  checkEq('(f) the badge\'s limit', SOURCE.split('>172800)').length, 2);
}

// ---------------------------------------------------------------------------
// (g) what is written into the page is escaped
// ---------------------------------------------------------------------------

{
  const got = parts(badge({ uid: 'dev:"<1>', chg: { at: AT, ls: 1, flt: '<b>&', al: 1 } }));
  checkEq('(g) the client', got.uid, 'c|dev:&quot;&lt;1&gt;');
  checkEq('(g) the names', got.details, ON + ' The charger reports: &lt;b&gt;&amp;.');
}

// ---------------------------------------------------------------------------
// (h) the colours are the panel badge's, whose contrast panel_badge_test.js checks
// ---------------------------------------------------------------------------

checkEq('(h) colours seen', [...COLOURS].sort().join(' '), 'var(--danger) var(--muted) var(--ok) var(--warn)');

// ---------------------------------------------------------------------------
// (i) pressing it
// ---------------------------------------------------------------------------

const clicks = listeners.filter(l => l.type === 'click');
checkEq('(i) one listener for both badges', listeners.length + ' ' + clicks.length, '1 1');

const CLIENT = uid => ({ uid: uid, chg: DAY, pan: { st: 'noSun', at: AT, h: 27 } });
function drawn(kind, uid) {
  const got = parts(sandbox.badges[kind](CLIENT(uid)));
  return got.broken ? 'broken' : got.open ? 'open' : 'closed';
}
// Presses a badge as the page last drew it: its button, its mark and the details after it.
function press(kind, uid) {
  const got = parts(sandbox.badges[kind](CLIENT(uid)));
  const attrs = { 'aria-expanded': String(got.open) };
  const mark = { innerHTML: got.open ? '&#9652;' : '&#9662;' };
  const details = { hidden: !got.open };
  const button = {
    dataset: { uid: got.uid },
    getAttribute: n => attrs[n],
    setAttribute: (n, v) => { attrs[n] = v; },
    querySelector: s => (s === 'span' ? mark : null),
    nextElementSibling: details,
  };
  clicks[0].fn({ target: { closest: s => (s === '.panel-badge' ? button : null) } });
  return attrs['aria-expanded'] + ' ' + mark.innerHTML + ' ' + (details.hidden ? 'hidden' : 'shown');
}
const all = () => ['dev:7', 'dev:8'].map(uid => drawn('panel', uid) + '/' + drawn('charger', uid)).join(' ');
checkEq('(i) closed at first', all(), 'closed/closed closed/closed');
checkEq('(i) pressed: shown', press('charger', 'dev:7'), 'true &#9652; shown');
checkEq('(i) drawn again: open, and no other', all(), 'closed/open closed/closed');
checkEq('(i) drawn open, it says the same', parts(badge(CLIENT('dev:7'))).details, parts(badge(CLIENT('dev:8'))).details);
checkEq('(i) the panel\'s beside it', press('panel', 'dev:7'), 'true &#9652; shown');
checkEq('(i) both open', all(), 'open/open closed/closed');
checkEq('(i) pressed again: hidden', press('charger', 'dev:7'), 'false &#9662; hidden');
checkEq('(i) the panel\'s stays open', all(), 'open/closed closed/closed');

// ---------------------------------------------------------------------------
// (j) Nothing about the charger's set points
// ---------------------------------------------------------------------------

// The RS-485 badge on the site page and the solar column of the client console showed "setpoints
// verified" where a client's telemetry had scSpv = 1 (the API's "spv"). Clients up to v2.4.0 send it
// for reads at register numbers that are not the set points', and the firmware after it sends none:
// the pages say nothing of it, whatever the field holds. The two functions are read from the sketch
// (the second is in another page), each from its name to the brace that ends it.
function functionOf(name) {
  const text = fs.readFileSync(SKETCH, 'utf8');
  const head = 'function ' + name + '(';
  const start = text.indexOf(head);
  if (start < 0 || text.indexOf(head, start + 1) >= 0) throw new Error('expected one ' + name + '() in ' + SKETCH);
  let depth = 0;
  let quote = '';
  for (let i = text.indexOf('{', start); i < text.length; i++) {
    const c = text[i];
    if (quote) {
      if (c === '\\') i++;
      else if (c === quote) quote = '';
    } else if (c === "'" || c === '"') {
      quote = c;
    } else if (c === '{') {
      depth++;
    } else if (c === '}' && --depth === 0) {
      return text.slice(start, i + 1);
    }
  }
  throw new Error(name + '() does not end in ' + SKETCH);
}

const solar = { escapeHtml: sandbox.escapeHtml };
vm.createContext(solar);
vm.runInContext(functionOf('solarBadge') + '\n' + functionOf('solarHealthHtml') +
                '\nthis.fns = { badge: solarBadge, health: solarHealthHtml };', solar);

const LINKS = [
  { init: 0 },
  { init: 1, ok: 1, last: 1, ever: 1 },
  { init: 1, ok: 1, last: 1, ever: 0 },
  { init: 1, ok: 1, last: 0, ever: 1, err: 'to', resMs: 1000 },
  { init: 1, ok: 1, last: 0, ever: 1 },
  { init: 1, ok: 0, last: 0, ever: 0, err: 'crc', maddr: 8 },
  { init: 1, ok: 0, last: 0, ever: 0 },
  { init: 1, ok: 0, last: 0, ever: 1, err: 'to', resMs: 1000, lastOkS: 600, impl: 1 },
  { init: 1, ok: 0, last: 0, ever: 1 },
];
let shown = 0;
for (const link of LINKS) {
  const plain = { badge: solar.fns.badge({ sol: link }), health: solar.fns.health({ sol: link }) };
  for (const kind of ['badge', 'health']) {
    checkEq('(j) ' + kind + ' is drawn: ' + JSON.stringify(link), plain[kind].indexOf('<span') >= 0, true);
    checkEq('(j) ' + kind + ' says nothing of set points: ' + JSON.stringify(link), /set ?-?points?|verified/i.test(plain[kind]), false);
    for (const spv of [0, 1, true, 'x']) {
      const withIt = Object.assign({ spv: spv }, link);
      checkEq('(j) ' + kind + ' with spv ' + JSON.stringify(spv) + ': ' + JSON.stringify(link),
              solar.fns[kind]({ sol: withIt }), plain[kind]);
    }
    shown++;
  }
}
checkEq('(j) both functions, in every state of the link', shown, 2 * LINKS.length);
checkEq('(j) a healthy link is still told as one', solar.fns.badge({ sol: LINKS[1] }).indexOf('>RS-485 OK</span>') >= 0 &&
        solar.fns.badge({ sol: LINKS[1] }).indexOf('title="Comm healthy. Link has succeeded since boot."') >= 0, true);
checkEq('(j) and in the console', solar.fns.health({ sol: LINKS[1] }),
        '<span style="color:#10b981;font-weight:500;" title="RS-485 / SunSaver Modbus: OK">OK</span>');
checkEq('(j) no client, no badge', solar.fns.badge({}) + '|' + solar.fns.health(null), '|<span style="color:var(--muted);">--</span>');
// And no page of the server has the words.
checkEq('(j) no page says it', /set ?-?points? verified/i.test(fs.readFileSync(SKETCH, 'utf8')), false);

console.log('charger_badge: ' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
