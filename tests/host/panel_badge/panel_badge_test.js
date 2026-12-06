// Host test for the solar panel badge on the server's site page: panelBadge() in
// SITE_CONFIG_HTML.
//
//   node panel_badge_test.js        (or: make test)
//
// The function is read from the sketch, so the test covers what the page runs. It is fed the
// object that panelday::writeStatus() writes for each client (TankAlarm_PanelDay.h), in the
// forms that tests/host/panel_day checks that function to write. The page's own escapeHtml() and
// formatEpoch() are replaced by plain ones, and the clock (Date.now()) is the test's.

'use strict';

const fs = require('fs');
const path = require('path');
const vm = require('vm');

const SKETCH = path.resolve(__dirname, '../../../TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino');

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
// The function, from the sketch
// ---------------------------------------------------------------------------

function loadBadge() {
  const text = fs.readFileSync(SKETCH, 'utf8');
  const start = text.indexOf('static const char SITE_CONFIG_HTML[] PROGMEM = R"HTML(');
  if (start < 0) throw new Error('SITE_CONFIG_HTML not found in ' + SKETCH);
  const end = text.indexOf(')HTML";', start);
  if (end < 0) throw new Error('SITE_CONFIG_HTML is not terminated');
  // The page is written as raw string literals side by side, which the compiler joins.
  const page = text.slice(start, end).split(')HTML" R"HTML(').join('');
  // The function has a line of the page to itself.
  const lines = page.split('\n').filter(l => l.startsWith('function panelBadge('));
  if (lines.length !== 1) throw new Error('expected one line with panelBadge() in SITE_CONFIG_HTML, found ' + lines.length);
  // The page shows a client's badges side by side, and hands each the client.
  if (page.split('${panelBadge(client)}').length !== 2) throw new Error('the page does not show panelBadge(client) once');
  if (page.split('pan:c.pan||null').length !== 3) throw new Error('the page does not hand "pan" on to the client in both places');
  return lines[0];
}

const NOW = 1797400000;  // the test's clock, UTC seconds

function makePage(source) {
  const sandbox = {
    Date: { now: () => NOW * 1000 },
    escapeHtml: t => String(t).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;'),
    formatEpoch: e => 'T' + e,
  };
  vm.createContext(sandbox);
  vm.runInContext(source + '\nthis.panelBadge = panelBadge;', sandbox);
  return sandbox.panelBadge;
}

// What the badge is made of: its label, its colour and its tooltip.
function parts(html) {
  if (html === '') return null;
  const m = /^ <span title="([^"]*)" style="font-size:0\.7rem;color:([^;]+);margin-left:8px;padding:1px 6px;border:1px solid ([^;]+);border-radius:3px;white-space:nowrap;">([^<]*)<\/span>$/.exec(html);
  if (!m) return { broken: html };
  if (m[2] !== m[3]) return { broken: html };
  return { label: m[4], colour: m[2], tip: m[1] };
}

function checkBadge(name, badge, pan, label, colour, tip) {
  const got = parts(badge({ uid: 'dev:1', pan: pan }));
  checkEq(name + ': label', got && got.label, label);
  checkEq(name + ': colour', got && got.colour, colour);
  checkEq(name + ': tooltip', got && got.tip, tip);
}

const badge = makePage(loadBadge());
const RECENT = NOW - 3600;
const FIGURES = ' In its last day it read 19.2 V at most and gave 54.9 W at best.';

// (a) no client, a client without a panel, and a panel the server has only heard "sun again" of
checkEq('(a) no client', badge(undefined), '');
checkEq('(a) no panel', badge({ uid: 'dev:1' }), '');
checkEq('(a) null panel', badge({ uid: 'dev:1', pan: null }), '');
checkEq('(a) nothing to say', badge({ uid: 'dev:1', pan: { st: 'none', at: RECENT } }), '');
checkEq('(a) a status this page does not know', badge({ uid: 'dev:1', pan: { st: 'later', at: RECENT } }), '');

// (b) a healthy panel, before and after there are days enough for a usual figure
checkBadge('(b) ok, first day', badge, { st: 'ok', at: RECENT, sun: 829, v: 19.2, w: 54.9 },
           'Panel OK', '#10b981', 'Sun on the solar panel for 13.8 h in its last day.' + FIGURES);
checkBadge('(b) ok, with a usual figure', badge, { st: 'ok', at: RECENT, sun: 600, v: 19.2, w: 54.9, usual: 829 },
           'Panel OK', '#10b981',
           'Sun on the solar panel for 10.0 h in its last day. 13.8 h of sun a day is usual for it.' + FIGURES);
// Whole numbers arrive without a decimal.
checkBadge('(b) ok, whole numbers', badge, { st: 'ok', at: RECENT, sun: 1440, v: 200, w: 0 },
           'Panel OK', '#10b981',
           'Sun on the solar panel for 24.0 h in its last day. In its last day it read 200.0 V at most and gave 0.0 W at best.');

// (c) a last day that readings covered for under 20 hours is not called OK
checkBadge('(c) not judged', badge, { st: 'ok', at: RECENT, v: 19.2, w: 54.9, usual: 829 },
           'Panel: not judged', 'var(--muted)',
           'Readings covered under 20 hours of the last day of the solar panel, too little to judge it.' + FIGURES);

// (d) dropping out
checkBadge('(d) dropping out', badge, { st: 'drop', at: RECENT, sun: 250, v: 19.2, w: 54.9, usual: 829 },
           'Panel: dropping out', '#f59e0b',
           'The solar panel shows sun for much less of the day than is usual for it: 4.2 h in its last day.' +
           ' 13.8 h of sun a day is usual for it.' + FIGURES);
checkBadge('(d) dropping out, last day not judged', badge, { st: 'drop', at: RECENT, v: 19.2, w: 54.9, usual: 829 },
           'Panel: dropping out', '#f59e0b',
           'The solar panel shows sun for much less of the day than is usual for it.' +
           ' 13.8 h of sun a day is usual for it.' + FIGURES);

// (e) a day without sun, which the client's alarm has not (or not yet) reported. Such a day is
// one with under half an hour of sun: the badge gives the minutes when there were any, as the
// daily email's line does. A day of 20 minutes can count toward a dropping out, whose email
// gives its sun as 0.3 h: "no sun" would not go with that.
checkBadge('(e) no sun in the last day', badge, { st: 'darkDay', at: RECENT, sun: 0, v: 10.4, w: 0, usual: 829 },
           'Panel: no sun last day', 'var(--danger)',
           'Under half an hour of sun on the solar panel in its last day.' +
           ' In its last day it read 10.4 V at most and gave 0.0 W at best.');
checkBadge('(e) three minutes of sun in the last day', badge, { st: 'darkDay', at: RECENT, sun: 3, v: 10.4, w: 0, usual: 829 },
           'Panel: 3 min sun last day', 'var(--danger)',
           'Under half an hour of sun on the solar panel in its last day: 3 min.' +
           ' In its last day it read 10.4 V at most and gave 0.0 W at best.');
checkBadge('(e) twenty minutes of sun in the last day', badge, { st: 'darkDay', at: RECENT, sun: 20, v: 18.5, w: 3.1, usual: 829 },
           'Panel: 20 min sun last day', 'var(--danger)',
           'Under half an hour of sun on the solar panel in its last day: 20 min.' +
           ' In its last day it read 18.5 V at most and gave 3.1 W at best.');
// The minutes are always there for such a day (it is one that was judged). Without them the
// badge says no more than it knows.
checkBadge('(e) a day without sun and without its minutes', badge, { st: 'darkDay', at: RECENT, v: 10.4, w: 0 },
           'Panel: no sun last day', 'var(--danger)',
           'Under half an hour of sun on the solar panel in its last day.' +
           ' In its last day it read 10.4 V at most and gave 0.0 W at best.');
checkBadge('(g) an old day with a few minutes', badge, { st: 'darkDay', at: NOW - 400000, sun: 20, v: 18.5, w: 3.1 },
           'Panel: no recent day', 'var(--muted)',
           'Nothing heard of the solar panel since T' + (NOW - 400000) + '. Before that: Panel: 20 min sun last day.');

// (f) the client's alarm: with the last day's figures, and before any day
checkBadge('(f) no steady sun, alarm on', badge, { st: 'noSun', at: RECENT, h: 31, sun: 3, v: 0.2, w: 0, usual: 829 },
           'Panel: NO STEADY SUN 31 h', 'var(--danger)',
           'No steady sun on the solar panel for 31 hours of readings.' +
           ' In its last day it read 0.2 V at most and gave 0.0 W at best.');
checkBadge('(f) no steady sun, no day yet', badge, { st: 'noSun', at: RECENT, h: 27 },
           'Panel: NO STEADY SUN 27 h', 'var(--danger)', 'No steady sun on the solar panel for 27 hours of readings.');

// (g) nothing heard for over 48 hours: the badge says so, with what it said before
checkBadge('(g) 48 hours old is still shown', badge, { st: 'ok', at: NOW - 172800, sun: 829, v: 19.2, w: 54.9 },
           'Panel OK', '#10b981', 'Sun on the solar panel for 13.8 h in its last day.' + FIGURES);
checkBadge('(g) older than that', badge, { st: 'ok', at: NOW - 172801, sun: 829, v: 19.2, w: 54.9 },
           'Panel: no recent day', 'var(--muted)',
           'Nothing heard of the solar panel since T' + (NOW - 172801) + '. Before that: Panel OK.');
checkBadge('(g) an old alarm', badge, { st: 'noSun', at: NOW - 400000, h: 50 },
           'Panel: no recent day', 'var(--muted)',
           'Nothing heard of the solar panel since T' + (NOW - 400000) + '. Before that: Panel: NO STEADY SUN 50 h.');
// A day that ends after the browser's clock (the client's clock runs ahead) is not old.
checkBadge('(g) ahead of the clock', badge, { st: 'ok', at: NOW + 500, sun: 829, v: 19.2, w: 54.9 },
           'Panel OK', '#10b981', 'Sun on the solar panel for 13.8 h in its last day.' + FIGURES);
// "none" stays without a badge however old.
checkEq('(g) nothing to say, and old', badge({ uid: 'dev:1', pan: { st: 'none', at: NOW - 400000 } }), '');

console.log('panel_badge: ' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
