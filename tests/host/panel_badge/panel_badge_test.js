// Host test for the solar panel badge on the server's site page: panelBadge() in
// SITE_CONFIG_HTML, and the page's listener that opens and closes the badge's details.
//
//   node panel_badge_test.js        (or: make test)
//
// The function is read from the sketch, so the test covers what the page runs. It is fed the
// object that panelday::writeStatus() writes for each client (TankAlarm_PanelDay.h), in the
// forms that tests/host/panel_day checks that function to write. The page's own escapeHtml() and
// formatEpoch() are replaced by plain ones, and the clock (Date.now()) is the test's.
//
// The badge is a button. Pressing it (a click, a tap, or Enter or Space while it has the focus)
// shows its details on a line of their own below the client's badges, and pressing it again hides
// them; the page keeps them shown when it draws its cards again. The listener that does this is on
// the badge's line of the page, and the test hands it made-up elements. The badge's colours, and
// that of its details, are checked against the card that they sit on, with the values of the
// page's stylesheet (STYLE_CSS): small text needs a contrast of 4.5:1.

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

const TEXT = fs.readFileSync(SKETCH, 'utf8');

// A page of the sketch, as the server sends it.
function sketchPage(name) {
  const head = 'static const char ' + name + '[] PROGMEM = R"HTML(';
  const start = TEXT.indexOf(head);
  if (start < 0) throw new Error(name + ' not found in ' + SKETCH);
  const end = TEXT.indexOf(')HTML";', start);
  if (end < 0) throw new Error(name + ' is not terminated');
  // A page is written as raw string literals side by side, which the compiler joins.
  return TEXT.slice(start + head.length, end).split(')HTML" R"HTML(').join('');
}

const PAGE = sketchPage('SITE_CONFIG_HTML');
const CSS = sketchPage('STYLE_CSS');

function loadBadge() {
  // The function, and the listener after it, have a line of the page to themselves.
  const lines = PAGE.split('\n').filter(l => l.startsWith('function panelBadge('));
  if (lines.length !== 1) throw new Error('expected one line with panelBadge() in SITE_CONFIG_HTML, found ' + lines.length);
  // The page shows a client's badges side by side, and hands each the client.
  if (PAGE.split('${panelBadge(client)}').length !== 2) throw new Error('the page does not show panelBadge(client) once');
  if (PAGE.split('pan:c.pan||null').length !== 3) throw new Error('the page does not hand "pan" on to the client in both places');
  return lines[0];
}

const NOW = 1797400000;  // the test's clock, UTC seconds

function makePage(source) {
  const listeners = [];
  const sandbox = {
    Date: { now: () => NOW * 1000 },
    escapeHtml: t => String(t).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;'),
    formatEpoch: e => 'T' + e,
    document: { addEventListener: (type, fn) => listeners.push({ type: type, fn: fn }) },
  };
  vm.createContext(sandbox);
  vm.runInContext(source + '\nthis.panelBadge = panelBadge;', sandbox);
  return { badge: sandbox.panelBadge, listeners: listeners };
}

// What the badge is made of: a button with its label, its colour and a mark that says whether its
// details are shown, then the details on a line of their own.
const BADGE_RE = new RegExp(
  '^ <button type="button" class="panel-badge" data-uid="([^"]*)" aria-expanded="(true|false)" ' +
  'style="font:inherit;font-size:0\\.7rem;color:([^;]+);background:none;border:1px solid ([^;]+);border-radius:3px;' +
  'margin:0 0 0 8px;padding:1px 6px;white-space:nowrap;transform:none;box-shadow:none;">([^<]*) ' +
  '<span aria-hidden="true">(&#9662;|&#9652;)</span></button>' +
  '<div( hidden)? style="flex-basis:100%;font-size:0\\.8rem;font-weight:400;color:([^;]+);margin-top:2px;">([^<]*)</div>$');

function parts(html) {
  if (html === '') return null;
  const m = BADGE_RE.exec(html);
  if (!m) return { broken: html };
  // The label and the border are in one colour.
  if (m[3] !== m[4]) return { broken: html };
  // The button says the details are shown, its mark points up and the details are not hidden, or
  // none of the three.
  const open = m[2] === 'true';
  if ((m[6] === '&#9652;') !== open || (m[7] === undefined) !== open) return { broken: html };
  return { uid: m[1], open: open, colour: m[3], label: m[5], detailsColour: m[8], details: m[9] };
}

const COLOURS = new Set();  // every colour that a badge was seen to use, for (h)

function checkBadge(name, badge, pan, label, colour, details) {
  const got = parts(badge({ uid: 'dev:1', pan: pan }));
  checkEq(name + ': label', got && got.label, label);
  checkEq(name + ': colour', got && got.colour, colour);
  checkEq(name + ': details', got && got.details, details);
  // Shown only when the badge is pressed, in the colour of the card's other small print.
  checkEq(name + ': details hidden', got && got.open, false);
  checkEq(name + ': details colour', got && got.detailsColour, 'var(--muted)');
  checkEq(name + ': client', got && got.uid, 'dev:1');
  if (got && got.colour) COLOURS.add(got.colour);
  if (got && got.detailsColour) COLOURS.add(got.detailsColour);
}

const page = makePage(loadBadge());
const badge = page.badge;
const RECENT = NOW - 3600;
const FIGURES = ' In its last day it read 19.2 V at most and gave 54.9 W at best.';

// (a) no client, a client without a panel, and a panel the server has only heard "sun again" of
checkEq('(a) no client', badge(undefined), '');
checkEq('(a) no panel', badge({ uid: 'dev:1' }), '');
checkEq('(a) null panel', badge({ uid: 'dev:1', pan: null }), '');
checkEq('(a) nothing to say', badge({ uid: 'dev:1', pan: { st: 'none', at: RECENT } }), '');
checkEq('(a) a status this page does not know', badge({ uid: 'dev:1', pan: { st: 'later', at: RECENT } }), '');

// (b) a healthy panel, before and after there are days enough for a usual figure
checkBadge('(b) ok, first day', badge, { st: 'ok', at: RECENT, day: RECENT, sun: 829, v: 19.2, w: 54.9 },
           'Panel OK', 'var(--ok)', 'Sun on the solar panel for 13.8 h in its last day.' + FIGURES);
checkBadge('(b) ok, with a usual figure', badge, { st: 'ok', at: RECENT, day: RECENT, sun: 600, v: 19.2, w: 54.9, usual: 829 },
           'Panel OK', 'var(--ok)',
           'Sun on the solar panel for 10.0 h in its last day. 13.8 h of sun a day is usual for it.' + FIGURES);
// Whole numbers arrive without a decimal.
checkBadge('(b) ok, whole numbers', badge, { st: 'ok', at: RECENT, day: RECENT, sun: 1440, v: 200, w: 0 },
           'Panel OK', 'var(--ok)',
           'Sun on the solar panel for 24.0 h in its last day. In its last day it read 200.0 V at most and gave 0.0 W at best.');

// (c) a last day that readings covered for under 20 hours is not called OK
checkBadge('(c) not judged', badge, { st: 'ok', at: RECENT, day: RECENT, v: 19.2, w: 54.9, usual: 829 },
           'Panel: not judged', 'var(--muted)',
           'Readings covered under 20 hours of the last day of the solar panel, too little to judge it.' + FIGURES);

// (d) dropping out
checkBadge('(d) dropping out', badge, { st: 'drop', at: RECENT, day: RECENT, sun: 250, v: 19.2, w: 54.9, usual: 829 },
           'Panel: dropping out', 'var(--warn)',
           'The solar panel shows sun for much less of the day than is usual for it: 4.2 h in its last day.' +
           ' 13.8 h of sun a day is usual for it.' + FIGURES);
checkBadge('(d) dropping out, last day not judged', badge, { st: 'drop', at: RECENT, day: RECENT, v: 19.2, w: 54.9, usual: 829 },
           'Panel: dropping out', 'var(--warn)',
           'The solar panel shows sun for much less of the day than is usual for it.' +
           ' 13.8 h of sun a day is usual for it.' + FIGURES);

// (e) a day without sun, which the client's alarm has not (or not yet) reported. Such a day is
// one with under half an hour of sun: the badge gives the minutes when there were any, as the
// daily email's line does. A day of 20 minutes can count toward a dropping out, whose email
// gives its sun as 0.3 h: "no sun" would not go with that.
checkBadge('(e) no sun in the last day', badge, { st: 'darkDay', at: RECENT, day: RECENT, sun: 0, v: 10.4, w: 0, usual: 829 },
           'Panel: no sun last day', 'var(--danger)',
           'Under half an hour of sun on the solar panel in its last day.' +
           ' In its last day it read 10.4 V at most and gave 0.0 W at best.');
checkBadge('(e) three minutes of sun in the last day', badge, { st: 'darkDay', at: RECENT, day: RECENT, sun: 3, v: 10.4, w: 0, usual: 829 },
           'Panel: 3 min sun last day', 'var(--danger)',
           'Under half an hour of sun on the solar panel in its last day: 3 min.' +
           ' In its last day it read 10.4 V at most and gave 0.0 W at best.');
checkBadge('(e) twenty minutes of sun in the last day', badge,
           { st: 'darkDay', at: RECENT, day: RECENT, sun: 20, v: 18.5, w: 3.1, usual: 829 },
           'Panel: 20 min sun last day', 'var(--danger)',
           'Under half an hour of sun on the solar panel in its last day: 20 min.' +
           ' In its last day it read 18.5 V at most and gave 3.1 W at best.');
// The minutes are always there for such a day (it is one that was judged). Without them the
// badge says no more than it knows.
checkBadge('(e) a day without sun and without its minutes', badge, { st: 'darkDay', at: RECENT, day: RECENT, v: 10.4, w: 0 },
           'Panel: no sun last day', 'var(--danger)',
           'Under half an hour of sun on the solar panel in its last day.' +
           ' In its last day it read 10.4 V at most and gave 0.0 W at best.');
checkBadge('(g) an old day with a few minutes', badge, { st: 'darkDay', at: NOW - 400000, day: NOW - 400000, sun: 20, v: 18.5, w: 3.1 },
           'Panel: no recent day', 'var(--muted)',
           'Nothing heard of the solar panel since T' + (NOW - 400000) + '. Before that: Panel: 20 min sun last day.');

// (f) the client's alarm: with the last day's figures, and before any day
checkBadge('(f) no steady sun, alarm on', badge, { st: 'noSun', at: RECENT, h: 31, day: RECENT - 3600, sun: 3, v: 0.2, w: 0, usual: 829 },
           'Panel: NO STEADY SUN 31 h', 'var(--danger)',
           'No steady sun on the solar panel for 31 hours of readings.' +
           ' In its last day it read 0.2 V at most and gave 0.0 W at best.');
checkBadge('(f) no steady sun, no day yet', badge, { st: 'noSun', at: RECENT, h: 27 },
           'Panel: NO STEADY SUN 27 h', 'var(--danger)', 'No steady sun on the solar panel for 27 hours of readings.');

// (g) nothing heard for over 48 hours: the badge says so, with what it said before
checkBadge('(g) 48 hours old is still shown', badge, { st: 'ok', at: NOW - 172800, day: NOW - 172800, sun: 829, v: 19.2, w: 54.9 },
           'Panel OK', 'var(--ok)', 'Sun on the solar panel for 13.8 h in its last day.' + FIGURES);
checkBadge('(g) older than that', badge, { st: 'ok', at: NOW - 172801, day: NOW - 172801, sun: 829, v: 19.2, w: 54.9 },
           'Panel: no recent day', 'var(--muted)',
           'Nothing heard of the solar panel since T' + (NOW - 172801) + '. Before that: Panel OK.');
checkBadge('(g) an old alarm', badge, { st: 'noSun', at: NOW - 400000, h: 50 },
           'Panel: no recent day', 'var(--muted)',
           'Nothing heard of the solar panel since T' + (NOW - 400000) + '. Before that: Panel: NO STEADY SUN 50 h.');
// A day that ends after the browser's clock (the client's clock runs ahead) is not old.
checkBadge('(g) ahead of the clock', badge, { st: 'ok', at: NOW + 500, day: NOW + 500, sun: 829, v: 19.2, w: 54.9 },
           'Panel OK', 'var(--ok)', 'Sun on the solar panel for 13.8 h in its last day.' + FIGURES);
// "none" stays without a badge however old.
checkEq('(g) nothing to say, and old', badge({ uid: 'dev:1', pan: { st: 'none', at: NOW - 400000 } }), '');

// ---------------------------------------------------------------------------
// (h) the colours, against the card the badge sits on
// ---------------------------------------------------------------------------

// The stylesheet's own values (its :root block).
const VARS = {};
{
  const root = /:root\{([^}]*)\}/.exec(CSS);
  if (!root) throw new Error('no :root block in STYLE_CSS');
  for (const decl of root[1].split(';')) {
    const i = decl.indexOf(':');
    if (i > 0) VARS[decl.slice(0, i).trim()] = decl.slice(i + 1).trim();
  }
}

function resolve(value, depth) {
  const m = /^var\((--[\w-]+)\)$/.exec(value);
  if (!m) return value;
  if (!(m[1] in VARS) || (depth || 0) > 10) throw new Error('STYLE_CSS gives no value for ' + value);
  return resolve(VARS[m[1]], (depth || 0) + 1);
}

// WCAG 2's relative luminance and contrast ratio.
function luminance(hex) {
  const m = /^#([0-9a-f]{6}|[0-9a-f]{3})$/i.exec(hex);
  if (!m) throw new Error('not a colour this test reads: ' + hex);
  const h = m[1].length === 3 ? m[1].split('').map(c => c + c).join('') : m[1];
  const lin = [0, 2, 4].map(i => parseInt(h.slice(i, i + 2), 16) / 255)
                       .map(c => (c <= 0.03928 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4)));
  return 0.2126 * lin[0] + 0.7152 * lin[1] + 0.0722 * lin[2];
}

function contrast(a, b) {
  const la = luminance(a);
  const lb = luminance(b);
  return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05);
}

// The ratios of known pairs, and the badge's old colours, which had too little.
checkEq('(h) black on white', contrast('#000000', '#ffffff').toFixed(2), '21.00');
checkEq('(h) #777 on white', contrast('#777777', '#ffffff').toFixed(2), '4.48');
checkEq('(h) the old green on white', contrast('#10b981', '#ffffff').toFixed(2), '2.54');
checkEq('(h) the old amber on white', contrast('#f59e0b', '#ffffff').toFixed(2), '2.15');

// The card's background, from the page's own style.
const cardRule = /\.client-card\{background:([^;}]+)[;}]/.exec(PAGE);
checkEq('(h) the page gives its cards a background', !!cardRule, true);
const CARD = resolve(cardRule ? cardRule[1] : 'var(--card)');
checkEq('(h) the cards are white', CARD, '#ffffff');
// Each of the badge's states was seen above, and each colour has 4.5:1 or more on the card.
checkEq('(h) colours seen', [...COLOURS].sort().join(' '), 'var(--danger) var(--muted) var(--ok) var(--warn)');
for (const colour of [...COLOURS].sort()) {
  const ratio = contrast(resolve(colour), CARD);
  checkEq('(h) ' + colour + ' (' + resolve(colour) + ') on the card: ' + ratio.toFixed(2) + ':1, 4.5:1 or more', ratio >= 4.5, true);
}

// ---------------------------------------------------------------------------
// (i) pressing the badge
// ---------------------------------------------------------------------------

const clicks = page.listeners.filter(l => l.type === 'click');
checkEq('(i) one listener, for clicks', page.listeners.length + ' ' + clicks.length, '1 1');
const onClick = clicks.length ? clicks[0].fn : () => {};

// A button as the browser makes it of the badge's text: the mark is its one span, and the details
// are the element after it.
function madeUpBadge(uid) {
  const parsed = parts(badge({ uid: uid, pan: PAN }));
  const attrs = { 'aria-expanded': String(parsed.open) };
  const mark = { innerHTML: parsed.open ? '&#9652;' : '&#9662;' };
  const details = { hidden: !parsed.open };
  return {
    attrs: attrs, mark: mark, details: details,
    el: {
      dataset: { uid: uid },
      getAttribute: n => (n in attrs ? attrs[n] : null),
      setAttribute: (n, v) => { attrs[n] = String(v); },
      querySelector: s => (s === 'span' ? mark : null),
      nextElementSibling: details,
    },
  };
}

// A click on the badge (or on its mark, which is inside it), and one somewhere else.
function press(b) { onClick({ target: { closest: s => (s === '.panel-badge' ? b.el : null) } }); }
function clickElsewhere() { onClick({ target: { closest: () => null } }); }

function state(b) { return b.attrs['aria-expanded'] + ' ' + b.mark.innerHTML + ' ' + (b.details.hidden ? 'hidden' : 'shown'); }
function drawn(uid) {
  const p = parts(badge({ uid: uid, pan: PAN }));
  return !p ? null : p.broken ? 'broken' : p.open ? 'open' : 'closed';
}

const PAN = { st: 'drop', at: RECENT, day: RECENT, sun: 250, v: 19.2, w: 54.9, usual: 829 };
const b7 = madeUpBadge('dev:7');
const b8 = madeUpBadge('dev:8');
checkEq('(i) closed at first', state(b7), 'false &#9662; hidden');
press(b7);
checkEq('(i) pressed: shown', state(b7), 'true &#9652; shown');
checkEq('(i) pressed: drawn open again', drawn('dev:7'), 'open');
checkEq('(i) pressed: the next client stays closed', drawn('dev:8'), 'closed');
// The page draws its cards again every 30 seconds: what it draws of an open badge is open.
const again = parts(badge({ uid: 'dev:7', pan: PAN }));
checkEq('(i) drawn open: label', again && again.label, 'Panel: dropping out');
checkEq('(i) drawn open: details', again && again.details,
        'The solar panel shows sun for much less of the day than is usual for it: 4.2 h in its last day.' +
        ' 13.8 h of sun a day is usual for it.' + FIGURES);
clickElsewhere();
onClick({ target: {} });     // an element without closest() (none the page has)
onClick({ target: null });
checkEq('(i) a click elsewhere changes nothing', state(b7) + ' ' + drawn('dev:7') + ' ' + drawn('dev:8'), 'true &#9652; shown open closed');
press(b8);
checkEq('(i) two open', drawn('dev:7') + ' ' + drawn('dev:8'), 'open open');
press(b7);
checkEq('(i) pressed again: hidden', state(b7), 'false &#9662; hidden');
checkEq('(i) pressed again: drawn closed, the other one still open', drawn('dev:7') + ' ' + drawn('dev:8'), 'closed open');
// A badge drawn open after the cards were drawn again starts from there.
const b8again = madeUpBadge('dev:8');
checkEq('(i) drawn again open', state(b8again), 'true &#9652; shown');
press(b8again);
checkEq('(i) and closes', state(b8again) + ' ' + drawn('dev:8'), 'false &#9662; hidden closed');
// A client's uid in the page's text is escaped; the browser hands the listener the uid itself.
const odd = 'dev:"a<b>"';
const oddParts = parts(badge({ uid: odd, pan: PAN }));
checkEq('(i) an odd client uid, escaped', oddParts && oddParts.uid, 'dev:&quot;a&lt;b&gt;&quot;');
press(madeUpBadge(odd));
checkEq('(i) an odd client uid, opened', drawn(odd), 'open');

// ---------------------------------------------------------------------------
// (j) the newest day is old, though the client said something of its alarm since
// ---------------------------------------------------------------------------

// Its daily reports bring no day of the panel, and its alarm notes still come (the review's
// fourteenth round). What that day says shows as old by the day's own end ("day"), and its
// figures are not given beside the alarm, which is the panel's state now.
const WEEKS = NOW - 21 * 86400;
checkBadge('(j) OK, three weeks old', badge, { st: 'ok', at: RECENT, day: WEEKS, sun: 829, v: 19.2, w: 54.9 },
           'Panel: no recent day', 'var(--muted)',
           'No daily report has brought a day of the solar panel since T' + WEEKS + '. Before that: Panel OK.');
checkBadge('(j) a day without sun, 48 hours old, is still shown', badge,
           { st: 'darkDay', at: RECENT, day: NOW - 172800, sun: 12, v: 10.4, w: 0 },
           'Panel: 12 min sun last day', 'var(--danger)',
           'Under half an hour of sun on the solar panel in its last day: 12 min.' +
           ' In its last day it read 10.4 V at most and gave 0.0 W at best.');
checkBadge('(j) a day without sun, a second older', badge,
           { st: 'darkDay', at: RECENT, day: NOW - 172801, sun: 12, v: 10.4, w: 0 },
           'Panel: no recent day', 'var(--muted)',
           'No daily report has brought a day of the solar panel since T' + (NOW - 172801) +
           '. Before that: Panel: 12 min sun last day.');
checkBadge('(j) dropping out, old', badge, { st: 'drop', at: RECENT, day: WEEKS, sun: 250, v: 19.2, w: 54.9, usual: 829 },
           'Panel: no recent day', 'var(--muted)',
           'No daily report has brought a day of the solar panel since T' + WEEKS + '. Before that: Panel: dropping out.');
checkBadge('(j) not judged, old', badge, { st: 'ok', at: RECENT, day: WEEKS, v: 19.2, w: 54.9 },
           'Panel: no recent day', 'var(--muted)',
           'No daily report has brought a day of the solar panel since T' + WEEKS + '. Before that: Panel: not judged.');
checkBadge('(j) the alarm, with a day three weeks old', badge,
           { st: 'noSun', at: RECENT, h: 26, day: WEEKS, sun: 829, v: 19.2, w: 54.9 },
           'Panel: NO STEADY SUN 26 h', 'var(--danger)', 'No steady sun on the solar panel for 26 hours of readings.');
checkBadge('(j) the alarm, with a day 48 hours old', badge,
           { st: 'noSun', at: RECENT, h: 26, day: NOW - 172800, sun: 829, v: 19.2, w: 54.9 },
           'Panel: NO STEADY SUN 26 h', 'var(--danger)',
           'No steady sun on the solar panel for 26 hours of readings.' + FIGURES);
checkBadge('(j) the alarm, with a day a second older', badge,
           { st: 'noSun', at: RECENT, h: 26, day: NOW - 172801, sun: 829, v: 19.2, w: 54.9 },
           'Panel: NO STEADY SUN 26 h', 'var(--danger)', 'No steady sun on the solar panel for 26 hours of readings.');
// Nothing heard at all for over 48 hours: that is what the badge says, also of an older day.
checkBadge('(j) nothing heard, and an older day', badge,
           { st: 'ok', at: NOW - 172801, day: WEEKS, sun: 829, v: 19.2, w: 54.9 },
           'Panel: no recent day', 'var(--muted)',
           'Nothing heard of the solar panel since T' + (NOW - 172801) + '. Before that: Panel OK.');
checkBadge('(j) an old alarm, with an older day', badge,
           { st: 'noSun', at: NOW - 172801, h: 50, day: WEEKS, sun: 829, v: 19.2, w: 54.9 },
           'Panel: no recent day', 'var(--muted)',
           'Nothing heard of the solar panel since T' + (NOW - 172801) + '. Before that: Panel: NO STEADY SUN 50 h.');
// A day that ends after the browser's clock is recent.
checkBadge('(j) a day ahead of the clock', badge, { st: 'ok', at: NOW + 600, day: NOW + 500, sun: 829, v: 19.2, w: 54.9 },
           'Panel OK', 'var(--ok)', 'Sun on the solar panel for 13.8 h in its last day.' + FIGURES);

console.log('panel_badge: ' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
