// Host test for the solar panel badge on the server's site page: panelBadge() in
// SITE_CONFIG_HTML, and the page's listener that opens and closes the badge's details.
//
//   node panel_badge_test.js        (or: make test)
//
// The function is read from the sketch, so the test covers what the page runs. It is fed the
// object that panelday::writeStatus() writes for each client (TankAlarm_PanelDay.h), in the
// forms that tests/host/panel_day checks that function to write: of the panel, and of its
// battery and the site's use; and beside it the panel's estimates ("pe",
// panelday::writeEstimateStatus()). The page's own escapeHtml() and formatEpoch() are replaced by plain
// ones, and the clock (Date.now()) is the test's. The badge writes some of the header's figures
// out on its own, which a static_assert in the sketch pins: the test holds that static_assert to
// the badge's figures and to the header's values.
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
  // And the panel's estimates with it (o11).
  if (PAGE.split('pan:c.pan||null,pe:c.pe||null').length !== 3) {
    throw new Error('the page does not hand "pe" on to the client in both places');
  }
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

// ---------------------------------------------------------------------------
// (k) what the days' profiles say: a panel that looks weak, too small for its site or shaded
// ---------------------------------------------------------------------------

// In the forms that testStatusWithVerdicts() in tests/host/panel_day checks writeStatus() to
// write, with figures of its own and at this test's times: what the profiles say as bits ("vd")
// and in the server's words ("txt"), the best half hour of the days held ("pk", W) and the rated
// power ("lbl", W, when a label is entered). The badge gives the words with a capital and a full
// stop, then the best half hour against the rated power where it has both, then the newest day's
// figures. A weak panel's words give the best half hour against the rated power already, and the
// badge does not say it twice. Its words name the best half hour of the days read, and the newest
// day's best poll beside them may be higher, here 54.9 W, at half the rated power and more: a poll
// is not a half hour, and with days read the server judges their half hours alone.
const WEAK_WORDS = 'the solar panel looks weak: its best half hour in 14 days gave 18.1 W, under half its rated 70 W';
const SMALL_WORDS = 'the solar panel looks too small for this site: the battery took all it gave on 7 days of the ' +
                    'last week';
const BOTH_WORDS = SMALL_WORDS + '; it looks shaded from 04:30 to 05:30 (server time)';
const SHADE_WORDS = 'the solar panel looks shaded from 13:00 to 15:30 (UTC)';
// A panel of those forms: its newest day, what the profiles say of it, and what a case changes.
function verdictPan(said, change) {
  return Object.assign({ at: RECENT, day: RECENT, sun: 600, v: 19.2, w: 54.9, usual: 600 }, said, change);
}
const BEST_55 = ' At its best it gave 55.5 W for half an hour, against its rated 70 W.';
const OK_DAY = 'Sun on the solar panel for 10.0 h in its last day. 10.0 h of sun a day is usual for it.';

// Each status as the server writes it: weak, too small (here with shade as well, which the words
// tell) and shaded, which needs no label and has none here.
const WEAK = { st: 'weak', vd: 1, txt: WEAK_WORDS, pk: 18.1, lbl: 70 };
const SMALL = { st: 'small', vd: 6, txt: BOTH_WORDS, pk: 55.5, lbl: 70 };
const SHADE = { st: 'shade', vd: 4, txt: SHADE_WORDS, pk: 18.1 };
const WEAK_SAYS = 'The solar panel looks weak: its best half hour in 14 days gave 18.1 W, under half its rated 70 W.';
const SMALL_SAYS = 'The solar panel looks too small for this site: the battery took all it gave on 7 days of the ' +
                   'last week; it looks shaded from 04:30 to 05:30 (server time).' + BEST_55;
const SHADE_SAYS = 'The solar panel looks shaded from 13:00 to 15:30 (UTC).';
checkBadge('(k) weak', badge, verdictPan(WEAK), 'Panel: looks weak', 'var(--warn)', WEAK_SAYS + FIGURES);
checkBadge('(k) too small, and shaded', badge, verdictPan(SMALL), 'Panel: looks too small', 'var(--warn)',
           SMALL_SAYS + FIGURES);
checkBadge('(k) shaded, no label entered', badge, verdictPan(SHADE), 'Panel: looks shaded', 'var(--warn)',
           SHADE_SAYS + FIGURES);
checkBadge('(k) shaded, with a label', badge, verdictPan(SHADE, { pk: 55.5, lbl: 70 }), 'Panel: looks shaded',
           'var(--warn)', SHADE_SAYS + BEST_55 + FIGURES);
// Weak and shaded: the status is the first, the words tell of both, and the best half hour
// against the rated power is given once, in the words.
checkBadge('(k) weak, and shaded', badge,
           verdictPan(WEAK, { vd: 5, txt: WEAK_WORDS + '; it looks shaded from 13:00 to 15:30 (UTC)' }),
           'Panel: looks weak', 'var(--warn)',
           WEAK_SAYS.slice(0, -1) + '; it looks shaded from 13:00 to 15:30 (UTC).' + FIGURES);
// Weak held by a best a little over half the rated power, under WEAK_END_PERCENT
// (testWeakEndsOverItsLine() in tests/host/panel_day): the server's words say about half, and the
// badge gives them as they are, without the best half hour against the rated power a second time.
const ABOUT_HALF = { st: 'weak', vd: 1, pk: 36.0, lbl: 70,
                     txt: 'the solar panel looks weak: its best half hour in 14 days gave 36.0 W, about half its ' +
                          'rated 70 W' };
checkBadge('(k) weak, held about half', badge, verdictPan(ABOUT_HALF), 'Panel: looks weak', 'var(--warn)',
           'The solar panel looks weak: its best half hour in 14 days gave 36.0 W, about half its rated 70 W.' +
           FIGURES);

// Without the best half hour or without the label (the server writes both with weak and too
// small), the badge says nothing of the two. A weak panel's words have them in any case.
const SMALL_ONLY = { st: 'small', vd: 2, txt: SMALL_WORDS };
const SMALL_ONLY_SAYS = 'The solar panel looks too small for this site: the battery took all it gave on 7 days of ' +
                        'the last week.';
checkBadge('(k) too small, without the best half hour', badge, verdictPan(SMALL_ONLY, { lbl: 70 }),
           'Panel: looks too small', 'var(--warn)', SMALL_ONLY_SAYS + FIGURES);
checkBadge('(k) too small, without the label', badge, verdictPan(SMALL_ONLY, { pk: 55.5 }),
           'Panel: looks too small', 'var(--warn)', SMALL_ONLY_SAYS + FIGURES);
checkBadge('(k) weak, without either', badge, verdictPan(WEAK, { pk: undefined, lbl: undefined }),
           'Panel: looks weak', 'var(--warn)', WEAK_SAYS + FIGURES);
checkBadge('(k) shaded, without either', badge, verdictPan(SHADE, { pk: undefined }),
           'Panel: looks shaded', 'var(--warn)', SHADE_SAYS + FIGURES);
// Weak held through two weeks of days of which none is read (no profile, or snow on the panel): the
// server's words give no figure, only what the best half hour was when last seen, and it writes no
// best half hour, which would be a figure of no day (testWeakHeldThroughDaysWithNothingRead() in
// tests/host/panel_day). The badge adds none either, also when the panel is dropping out. Its
// newest day gave under half the rated power at its best poll, as every day held did: one that gave
// half ends it.
const HELD_WEAK = { st: 'weak', vd: 1, lbl: 70, w: 20.3,
                    txt: 'the solar panel looks weak: its best half hour was about half its rated 70 W or less ' +
                         'when last seen, and no day since has shown half of it' };
const HELD_WEAK_SAYS = 'The solar panel looks weak: its best half hour was about half its rated 70 W or less when ' +
                       'last seen, and no day since has shown half of it.';
const HELD_WEAK_FIGURES = ' In its last day it read 19.2 V at most and gave 20.3 W at best.';
checkBadge('(k) weak, no day read', badge, verdictPan(HELD_WEAK), 'Panel: looks weak', 'var(--warn)',
           HELD_WEAK_SAYS + HELD_WEAK_FIGURES);
checkBadge('(k) weak, no day read, dropping out', badge,
           verdictPan(HELD_WEAK, { st: 'drop', sun: 250, usual: 829 }), 'Panel: dropping out', 'var(--warn)',
           'The solar panel shows sun for much less of the day than is usual for it: 4.2 h in its last day. ' +
           '13.8 h of sun a day is usual for it. ' + HELD_WEAK_SAYS + HELD_WEAK_FIGURES);
// Weak where no working day gave the best of the days read: a full battery may have set it, and the
// server writes no best half hour (testWeakWordsInEveryPlace() in tests/host/panel_day). Its words
// give no figure, only the share of the rated power that the best half hour of the days read gave:
// under half, or from half up, about half. The badge gives them as they are, and adds no best half
// hour either. The newest day's best poll beside them may be at half the rated power or over it, as
// on a day of patchy cloud in the simulated seasons (42.4 W of 70 W): the words name the half
// hours, which the poll does not contradict.
const FULL_BEST = { st: 'weak', vd: 1, lbl: 70, w: 8.5,
                    txt: 'the solar panel looks weak: its best half hour in 14 days gave under half its rated 70 W' };
const FULL_BEST_SAYS = 'The solar panel looks weak: its best half hour in 14 days gave under half its rated 70 W.';
checkBadge('(k) weak, a full battery\'s best under half', badge, verdictPan(FULL_BEST), 'Panel: looks weak',
           'var(--warn)', FULL_BEST_SAYS + ' In its last day it read 19.2 V at most and gave 8.5 W at best.');
checkBadge('(k) weak, a full battery\'s best under half, beside a poll at half', badge,
           verdictPan(FULL_BEST, { w: 36.0 }), 'Panel: looks weak', 'var(--warn)',
           FULL_BEST_SAYS + ' In its last day it read 19.2 V at most and gave 36.0 W at best.');
const FULL_ABOUT_HALF = { st: 'weak', vd: 1, lbl: 70, w: 42.8,
                          txt: 'the solar panel looks weak: its best half hour in 4 days gave about half its rated ' +
                               '70 W' };
checkBadge('(k) weak, a full battery\'s best about half, beside a poll at 61%', badge, verdictPan(FULL_ABOUT_HALF),
           'Panel: looks weak', 'var(--warn)',
           'The solar panel looks weak: its best half hour in 4 days gave about half its rated 70 W. In its last day ' +
           'it read 19.2 V at most and gave 42.8 W at best.');
// Without the server's words (it writes them with every verdict), the badge says what it shows,
// and then gives the best half hour against the rated power also for a weak panel.
checkBadge('(k) weak, without the words', badge, verdictPan(WEAK, { txt: undefined }), 'Panel: looks weak',
           'var(--warn)',
           'The solar panel looks weak. At its best it gave 18.1 W for half an hour, against its rated 70 W.' +
           FIGURES);
checkBadge('(k) too small, without the words', badge, verdictPan({ st: 'small', vd: 2 }),
           'Panel: looks too small', 'var(--warn)', 'The solar panel looks too small.' + FIGURES);
checkBadge('(k) shaded, without the words', badge, verdictPan({ st: 'shade', vd: 4 }),
           'Panel: looks shaded', 'var(--warn)', 'The solar panel looks shaded.' + FIGURES);
// The words are text in the page, not markup.
checkBadge('(k) words with markup in them', badge,
           verdictPan(SHADE, { txt: 'the solar panel looks shaded from <b>13:00</b> & "on"' }),
           'Panel: looks shaded', 'var(--warn)',
           'The solar panel looks shaded from &lt;b&gt;13:00&lt;/b&gt; &amp; &quot;on&quot;.' + FIGURES);

// An OK panel gives the best half hour against the rated power too, where it has both: not for
// days without a profile (no "pk"), nor without a label.
checkBadge('(k) OK, with the best half hour and the label', badge, verdictPan({ st: 'ok', pk: 27.8, lbl: 70 }),
           'Panel OK', 'var(--ok)',
           OK_DAY + ' At its best it gave 27.8 W for half an hour, against its rated 70 W.' + FIGURES);
checkBadge('(k) OK, days without a profile', badge, verdictPan({ st: 'ok', lbl: 70 }), 'Panel OK', 'var(--ok)',
           OK_DAY + FIGURES);
checkBadge('(k) OK, no label entered', badge, verdictPan({ st: 'ok', pk: 27.8 }), 'Panel OK', 'var(--ok)',
           OK_DAY + FIGURES);
// Whole numbers arrive without a decimal, and a best half hour of 0 W is a figure like any other.
checkBadge('(k) OK, whole numbers', badge, verdictPan({ st: 'ok', pk: 60, lbl: 70 }), 'Panel OK', 'var(--ok)',
           OK_DAY + ' At its best it gave 60.0 W for half an hour, against its rated 70 W.' + FIGURES);
checkBadge('(k) OK, a best half hour of nothing', badge, verdictPan({ st: 'ok', pk: 0, lbl: 70 }),
           'Panel OK', 'var(--ok)',
           OK_DAY + ' At its best it gave 0.0 W for half an hour, against its rated 70 W.' + FIGURES);
checkBadge('(k) not judged, with the best half hour and the label', badge,
           verdictPan({ st: 'ok', pk: 27.8, lbl: 70 }, { sun: undefined, usual: undefined }),
           'Panel: not judged', 'var(--muted)',
           'Readings covered under 20 hours of the last day of the solar panel, too little to judge it.' +
           ' At its best it gave 27.8 W for half an hour, against its rated 70 W.' + FIGURES);

// A panel that drops out comes before what the profiles say, and gives their words as well, as
// the daily email's line does (panelday::describeAttention()).
const DROPPING = { st: 'drop', sun: 250, usual: 829 };
const DROPPING_SAYS = 'The solar panel shows sun for much less of the day than is usual for it: 4.2 h in its last ' +
                      'day. 13.8 h of sun a day is usual for it.';
checkBadge('(k) dropping out, and weak', badge, verdictPan(WEAK, DROPPING), 'Panel: dropping out', 'var(--warn)',
           DROPPING_SAYS + ' ' + WEAK_SAYS + FIGURES);
checkBadge('(k) dropping out, and shaded', badge, verdictPan(SHADE, Object.assign({ pk: 55.5, lbl: 70 }, DROPPING)),
           'Panel: dropping out', 'var(--warn)', DROPPING_SAYS + ' ' + SHADE_SAYS + BEST_55 + FIGURES);
checkBadge('(k) dropping out, nothing said of the profiles', badge,
           verdictPan({ pk: 55.5, lbl: 70 }, DROPPING), 'Panel: dropping out', 'var(--warn)',
           DROPPING_SAYS + BEST_55 + FIGURES);
// A day without sun and the client's alarm come before them too, and go without the words and
// the best half hour, as the daily email's line does: they are the panel's state in its last day
// and now, where the profiles are of the days held.
checkBadge('(k) a day without sun, beside a verdict', badge,
           verdictPan(SMALL, { st: 'darkDay', sun: 12, v: 10.4, w: 0 }), 'Panel: 12 min sun last day', 'var(--danger)',
           'Under half an hour of sun on the solar panel in its last day: 12 min.' +
           ' In its last day it read 10.4 V at most and gave 0.0 W at best.');
checkBadge('(k) the alarm on, beside a verdict', badge, verdictPan(SMALL, { st: 'noSun', at: RECENT + 60, h: 27 }),
           'Panel: NO STEADY SUN 27 h', 'var(--danger)',
           'No steady sun on the solar panel for 27 hours of readings.' + FIGURES);
checkBadge('(k) the alarm on, beside a verdict of a day three weeks old', badge,
           verdictPan(SMALL, { st: 'noSun', h: 27, day: WEEKS }), 'Panel: NO STEADY SUN 27 h', 'var(--danger)',
           'No steady sun on the solar panel for 27 hours of readings.');
checkBadge('(k) an old alarm, beside a verdict', badge,
           verdictPan(WEAK, { st: 'noSun', at: NOW - 172801, h: 27, day: WEEKS }), 'Panel: no recent day',
           'var(--muted)',
           'Nothing heard of the solar panel since T' + (NOW - 172801) + '. Before that: Panel: NO STEADY SUN 27 h.');

// What the three say stands for the newest day (panelday::statusAt()), as the other statuses of
// a day do: it is shown until 48 hours after that day ended, then as old, also while the
// client's alarm notes still come (the review's fourteenth round, as in (j)); and as nothing
// heard once the server has heard nothing of the panel for that long.
const OLD_DAY = 'No daily report has brought a day of the solar panel since T';
for (const v of [{ said: WEAK, label: 'Panel: looks weak', details: WEAK_SAYS },
                 { said: SMALL, label: 'Panel: looks too small', details: SMALL_SAYS },
                 { said: SHADE, label: 'Panel: looks shaded', details: SHADE_SAYS }]) {
  const name = '(k) ' + v.said.st + ', ';
  checkBadge(name + 'a day 48 hours old is still shown', badge, verdictPan(v.said, { day: NOW - 172800 }),
             v.label, 'var(--warn)', v.details + FIGURES);
  checkBadge(name + 'a day a second older', badge, verdictPan(v.said, { day: NOW - 172801 }),
             'Panel: no recent day', 'var(--muted)', OLD_DAY + (NOW - 172801) + '. Before that: ' + v.label + '.');
  checkBadge(name + 'a day three weeks old', badge, verdictPan(v.said, { day: WEEKS }),
             'Panel: no recent day', 'var(--muted)', OLD_DAY + WEEKS + '. Before that: ' + v.label + '.');
  checkBadge(name + 'nothing heard', badge, verdictPan(v.said, { at: NOW - 172801, day: NOW - 172801 }),
             'Panel: no recent day', 'var(--muted)',
             'Nothing heard of the solar panel since T' + (NOW - 172801) + '. Before that: ' + v.label + '.');
}

// They are the same button as the others: pressed, the badge is drawn open with its details shown.
press(madeUpBadge('dev:9'));
const pressedWeak = parts(badge({ uid: 'dev:9', pan: verdictPan(WEAK) }));
checkEq('(k) pressed: drawn open', pressedWeak && pressedWeak.open + ' ' + pressedWeak.label, 'true Panel: looks weak');
// And no colour came in that (h) did not check on the card.
checkEq('(k) colours seen', [...COLOURS].sort().join(' '), 'var(--danger) var(--muted) var(--ok) var(--warn)');

// ---------------------------------------------------------------------------
// (l) the battery: too big for its panel, a panel that barely keeps up with the site's use, a
// battery of few days of backup, and the note of a battery on the big side; and the site's use
// ---------------------------------------------------------------------------

// In the forms that testBatteryStatus() and testBatteryTexts() in tests/host/panel_day check
// writeStatus() and describeVerdicts() to write, at this test's times. Beside what is said ("vd",
// "txt"), the server writes the battery's capacity ("bah", Ah, for a battery with rules), the
// site's use ("use", Wh a day, once it is measured) and the days of that use that the battery's
// usable charge lasts ("bk", with both, when the backup judges that use, so that days under its
// line never come without its words). The badge gives the use after the words, or says that it
// is not measured where it has a capacity (but beside a panel that barely keeps up, vd 32), then
// the best half hour against the rated power and the newest day's figures. The words of a short
// backup give the use already (vd 64), and the badge does not give it again.
const NOTE_WORDS = 'the battery (75 Ah) is on the big side for the solar panel (rated 70 W): about 3.7 A at a ' +
                   'clear noon, C/20; a lead-acid battery fills well with C/12 (6.3 A) or more';
const BIG_WORDS = 'the battery (150 Ah) is too big for the solar panel (rated 70 W): about 3.7 A at a clear noon, ' +
                  'C/40, under the C/20 a lead-acid battery needs to fill';
const MARGIN_WORDS = 'the panel\'s best sunny day of the last two weeks on which the battery took all it gave ' +
                     'covered only 2.1 days of the site\'s use: 110 Wh, against 52 Wh a day';
const BACKUP_WORDS = 'the battery (75 Ah) lasts only 2.8 days of the site\'s use (160 Wh a day) on half its charge';
// The server's words as the badge gives them, with a capital and a full stop.
function says(words) { return words.charAt(0).toUpperCase() + words.slice(1) + '.'; }
// The use, with the days of backup when they are given.
function uses(wh, days) {
  return ' The site uses about ' + wh + ' Wh a day' +
         (days === undefined ? '.' : ', so the battery\'s usable charge lasts about ' + days + ' days.');
}
const NOT_MEASURED = ' The site\'s use is not measured: that takes the TankAlarm on the charger\'s LOAD output, ' +
                     'with readings on 3 days of the last week.';
const NOT_JUDGED = 'Readings covered under 20 hours of the last day of the solar panel, too little to judge it.';

// The field: the KC70 on a 75 Ah AGM battery, with the TankAlarm on the charger's LOAD output. The
// panel is OK, and its badge gives the note, which the daily email leaves out, and the use.
const FIELD = { st: 'ok', vd: 16, txt: NOTE_WORDS, pk: 55.5, lbl: 70, bah: 75, use: 39, bk: 11.5 };
checkBadge('(l) the field: OK, with the note and the use', badge, verdictPan(FIELD), 'Panel OK', 'var(--ok)',
           OK_DAY + ' ' + says(NOTE_WORDS) + uses(39, '11.5') + BEST_55 + FIGURES);
// With the TankAlarm on the battery's posts, the use is not measured: the badge says what it takes.
checkBadge('(l) the field on the battery\'s posts', badge, verdictPan(FIELD, { use: undefined, bk: undefined }),
           'Panel OK', 'var(--ok)', OK_DAY + ' ' + says(NOTE_WORDS) + NOT_MEASURED + BEST_55 + FIGURES);
// The use without the days, for a battery without a capacity or without rules (no "bah"), and
// nothing of the use without a capacity either.
checkBadge('(l) OK, the use without a capacity', badge, verdictPan({ st: 'ok', pk: 55.5, lbl: 70, use: 40 }),
           'Panel OK', 'var(--ok)', OK_DAY + uses(40) + BEST_55 + FIGURES);
checkBadge('(l) OK, no use and no capacity', badge, verdictPan({ st: 'ok', pk: 55.5, lbl: 70 }), 'Panel OK',
           'var(--ok)', OK_DAY + BEST_55 + FIGURES);
// Whole numbers arrive without a decimal: lithium's 24 days. And days of none at all are a
// figure like any other, as a best half hour of 0 W is in (k).
checkBadge('(l) OK, lithium\'s whole days', badge, verdictPan({ st: 'ok', pk: 55.5, bah: 100, use: 40, bk: 24 }),
           'Panel OK', 'var(--ok)', OK_DAY + uses(40, '24.0') + FIGURES);
checkBadge('(l) OK, days of none at all', badge, verdictPan({ st: 'ok', bah: 7, use: 900, bk: 0 }), 'Panel OK',
           'var(--ok)', OK_DAY + uses(900, '0.0') + FIGURES);
// A day not judged gives them too.
checkBadge('(l) not judged, with the note and the use', badge,
           verdictPan(FIELD, { sun: undefined, usual: undefined }), 'Panel: not judged', 'var(--muted)',
           NOT_JUDGED + ' ' + says(NOTE_WORDS) + uses(39, '11.5') + BEST_55 + FIGURES);
checkBadge('(l) not judged, the use not measured', badge,
           verdictPan({ st: 'ok', bah: 75 }, { sun: undefined, usual: undefined }), 'Panel: not judged',
           'var(--muted)', NOT_JUDGED + NOT_MEASURED + FIGURES);

// Too big: 150 Ah on the KC70, the use not measured, then measured.
const BIG = { st: 'bigBattery', vd: 8, txt: BIG_WORDS, pk: 55.5, lbl: 70, bah: 150 };
checkBadge('(l) too big', badge, verdictPan(BIG), 'Battery: too big for the panel', 'var(--warn)',
           says(BIG_WORDS) + NOT_MEASURED + BEST_55 + FIGURES);
checkBadge('(l) too big, with the use', badge, verdictPan(BIG, { use: 39, bk: 23 }), 'Battery: too big for the panel',
           'var(--warn)', says(BIG_WORDS) + uses(39, '23.0') + BEST_55 + FIGURES);
// The margin, without a label or a capacity (as testBatteryStatus() writes it), then with both.
const MARGIN = { st: 'margin', vd: 32, txt: MARGIN_WORDS, pk: 55.5, use: 52 };
checkBadge('(l) barely keeps up', badge, verdictPan(MARGIN), 'Panel: barely keeps up', 'var(--warn)',
           says(MARGIN_WORDS) + uses(52) + FIGURES);
checkBadge('(l) barely keeps up, with a label and a capacity', badge,
           verdictPan(MARGIN, { lbl: 70, bah: 75, bk: 8.6 }), 'Panel: barely keeps up', 'var(--warn)',
           says(MARGIN_WORDS) + uses(52, '8.6') + BEST_55 + FIGURES);
// The margin held through days that show nothing of the panel's harvest: the field after two
// weeks of overcast, as testHeldMarginTexts() has the server write it. Its words have no figure,
// and the badge gives the use after them, and an overcast day's best half hour.
const HELD_WORDS = NOTE_WORDS + '; the solar panel barely keeps up with the site\'s use';
checkBadge('(l) barely keeps up, held without a figure', badge,
           verdictPan(FIELD, { st: 'margin', vd: 48, txt: HELD_WORDS, pk: 20, use: 70, bk: 6.4 }),
           'Panel: barely keeps up', 'var(--warn)',
           says(HELD_WORDS) + uses(70, '6.4') + ' At its best it gave 20.0 W for half an hour, against its rated ' +
           '70 W.' + FIGURES);
// The margin alone, with the use of fewer days than the backup judges: the server gives the use
// without the days of backup, as testBackupDaysWithTheMarginAlone() has it write them.
const SHORT_WEEK_WORDS = 'the panel\'s best sunny day of the last two weeks on which the battery took all it gave ' +
                         'covered only 1.1 days of the site\'s use: 150 Wh, against 130 Wh a day';
checkBadge('(l) barely keeps up, the backup not judged', badge,
           verdictPan({ st: 'margin', vd: 32, txt: SHORT_WEEK_WORDS, pk: 55.5, lbl: 70, bah: 40, use: 130 }),
           'Panel: barely keeps up', 'var(--warn)', says(SHORT_WEEK_WORDS) + uses(130) + BEST_55 + FIGURES);
// A short backup: the days in the label, and the use in the words alone.
const BACKUP = { st: 'backup', vd: 64, txt: BACKUP_WORDS, pk: 55.5, bah: 75, use: 160, bk: 2.8 };
checkBadge('(l) a short backup', badge, verdictPan(BACKUP), 'Battery: only 2.8 days of backup', 'var(--warn)',
           says(BACKUP_WORDS) + FIGURES);
checkBadge('(l) a short backup, with a label', badge, verdictPan(BACKUP, { lbl: 70 }),
           'Battery: only 2.8 days of backup', 'var(--warn)', says(BACKUP_WORDS) + BEST_55 + FIGURES);
checkBadge('(l) a short backup of whole days', badge, verdictPan(BACKUP, { bk: 2 }),
           'Battery: only 2.0 days of backup', 'var(--warn)', says(BACKUP_WORDS) + FIGURES);
checkBadge('(l) a short backup of nothing', badge, verdictPan(BACKUP, { bk: 0 }),
           'Battery: only 0.0 days of backup', 'var(--warn)', says(BACKUP_WORDS) + FIGURES);
// Without the days (the server writes them with the backup) the badge says no more than it
// knows, and with the words of a backup it says nothing of the use, measured or not.
checkBadge('(l) a short backup without its days', badge, verdictPan(BACKUP, { bk: undefined }),
           'Battery: little backup', 'var(--warn)', says(BACKUP_WORDS) + FIGURES);
checkBadge('(l) a short backup, the use not measured', badge, verdictPan(BACKUP, { use: undefined, bk: undefined }),
           'Battery: little backup', 'var(--warn)', says(BACKUP_WORDS) + FIGURES);
// Held by days that the charger's low voltage disconnect cut too short to judge, as
// testCutDaysNeverEndTheWarnings() in tests/host/panel_day has the server write them: the words
// have no figure, and the page has no days of backup, which the use of those days could put over
// the line. It has the use, which the badge gives after the margin's words, and not after the
// backup's.
const HELD_BACKUP_WORDS = NOTE_WORDS + '; the battery holds few days of the site\'s use';
checkBadge('(l) a short backup, held by days cut short', badge,
           verdictPan(FIELD, { st: 'backup', vd: 80, txt: HELD_BACKUP_WORDS, use: 96, bk: undefined }),
           'Battery: little backup', 'var(--warn)', says(HELD_BACKUP_WORDS) + BEST_55 + FIGURES);
const HELD_MARGIN_WORDS = 'the solar panel barely keeps up with the site\'s use';
checkBadge('(l) barely keeps up, held by days cut short', badge,
           verdictPan({ st: 'margin', vd: 32, txt: HELD_MARGIN_WORDS, pk: 55.5, bah: 150, use: 96 }),
           'Panel: barely keeps up', 'var(--warn)', says(HELD_MARGIN_WORDS) + uses(96) + FIGURES);
// Held by a week that shows nothing of the use (days at the disconnect that polls covered for under
// 6 hours), as testDaysThatShowNothingOfTheUse() has the server write them: the page has no use.
// The badge gives the words as they are, as the emails do, and says nothing of the use: not that
// it is not measured, which would contradict the margin it gives (vd 32), said only with a use.
checkBadge('(l) barely keeps up, held by a week that shows nothing of the use', badge,
           verdictPan({ st: 'margin', vd: 32, txt: HELD_MARGIN_WORDS, pk: 55.5, bah: 150 }),
           'Panel: barely keeps up', 'var(--warn)', says(HELD_MARGIN_WORDS) + FIGURES);
checkBadge('(l) a short backup, held by a week that shows nothing of the use', badge,
           verdictPan(FIELD, { st: 'backup', vd: 80, txt: HELD_BACKUP_WORDS, use: undefined, bk: undefined }),
           'Battery: little backup', 'var(--warn)', says(HELD_BACKUP_WORDS) + BEST_55 + FIGURES);

// Without the server's words (it writes them with every verdict), the badge says what it shows.
checkBadge('(l) too big, without the words', badge, verdictPan(BIG, { txt: undefined }),
           'Battery: too big for the panel', 'var(--warn)',
           'The battery looks too big for the solar panel.' + NOT_MEASURED + BEST_55 + FIGURES);
checkBadge('(l) barely keeps up, without the words', badge, verdictPan(MARGIN, { txt: undefined }),
           'Panel: barely keeps up', 'var(--warn)',
           'The solar panel barely keeps up with the site\'s use.' + uses(52) + FIGURES);
checkBadge('(l) a short backup, without the words', badge, verdictPan(BACKUP, { txt: undefined }),
           'Battery: only 2.8 days of backup', 'var(--warn)',
           'The battery holds few days of the site\'s use.' + FIGURES);
// The words are text in the page, not markup.
checkBadge('(l) words with markup in them', badge, verdictPan(BIG, { txt: 'the battery <i>is</i> & "big"' }),
           'Battery: too big for the panel', 'var(--warn)',
           'The battery &lt;i&gt;is&lt;/i&gt; &amp; &quot;big&quot;.' + NOT_MEASURED + BEST_55 + FIGURES);

// Several at once: the status is the first in the server's order (panelday::status()), and the
// words tell of all. Shaded, with the note and a short backup (testBatteryTexts()): the backup's.
const ALL_WORDS = SHADE_WORDS + '; ' + NOTE_WORDS + '; ' + BACKUP_WORDS;
checkBadge('(l) shaded, the note and a short backup', badge, verdictPan(BACKUP, { vd: 84, txt: ALL_WORDS, lbl: 70 }),
           'Battery: only 2.8 days of backup', 'var(--warn)', says(ALL_WORDS) + BEST_55 + FIGURES);
// Too big and barely keeping up: the margin's, with the use.
checkBadge('(l) too big, and barely keeps up', badge,
           verdictPan(BIG, { st: 'margin', vd: 40, txt: BIG_WORDS + '; ' + MARGIN_WORDS, use: 52, bk: 17.3 }),
           'Panel: barely keeps up', 'var(--warn)',
           says(BIG_WORDS + '; ' + MARGIN_WORDS) + uses(52, '17.3') + BEST_55 + FIGURES);
// Weak, with a short backup: the words have the best half hour and the use, and the badge gives
// neither again.
checkBadge('(l) weak, and a short backup', badge,
           verdictPan(WEAK, { vd: 65, txt: WEAK_WORDS + '; ' + BACKUP_WORDS, bah: 75, use: 160, bk: 2.8 }),
           'Panel: looks weak', 'var(--warn)', says(WEAK_WORDS + '; ' + BACKUP_WORDS) + FIGURES);
// Weak, too small or shaded: the use after the words, before the best half hour where it goes.
checkBadge('(l) weak, the use not measured', badge, verdictPan(WEAK, { bah: 75 }), 'Panel: looks weak', 'var(--warn)',
           WEAK_SAYS + NOT_MEASURED + FIGURES);
checkBadge('(l) too small, and shaded, with the use', badge, verdictPan(SMALL, { bah: 75, use: 39, bk: 11.5 }),
           'Panel: looks too small', 'var(--warn)', says(BOTH_WORDS) + uses(39, '11.5') + BEST_55 + FIGURES);
checkBadge('(l) shaded, with the use', badge, verdictPan(SHADE, { pk: 55.5, lbl: 70, use: 40 }), 'Panel: looks shaded',
           'var(--warn)', SHADE_SAYS + uses(40) + BEST_55 + FIGURES);
// Dropping out: what is said of the battery after the usual sun, then the use, as the daily
// email's line gives the battery's clauses after the dropping out.
checkBadge('(l) dropping out, and barely keeps up', badge, verdictPan(MARGIN, DROPPING), 'Panel: dropping out',
           'var(--warn)', DROPPING_SAYS + ' ' + says(MARGIN_WORDS) + uses(52) + FIGURES);
checkBadge('(l) dropping out, with the note and a short backup', badge,
           verdictPan(BACKUP, Object.assign({ vd: 80, txt: NOTE_WORDS + '; ' + BACKUP_WORDS, lbl: 70 }, DROPPING)),
           'Panel: dropping out', 'var(--warn)',
           DROPPING_SAYS + ' ' + says(NOTE_WORDS + '; ' + BACKUP_WORDS) + BEST_55 + FIGURES);
checkBadge('(l) dropping out, nothing said, with the use', badge, verdictPan({ bah: 75, use: 39, bk: 11.5 }, DROPPING),
           'Panel: dropping out', 'var(--warn)', DROPPING_SAYS + uses(39, '11.5') + FIGURES);
checkBadge('(l) dropping out, the use not measured', badge, verdictPan({ bah: 75 }, DROPPING), 'Panel: dropping out',
           'var(--warn)', DROPPING_SAYS + NOT_MEASURED + FIGURES);
// A day without sun and the client's alarm go without the words and the use, as before (k).
checkBadge('(l) a day without sun, beside a short backup', badge,
           verdictPan(BACKUP, { st: 'darkDay', sun: 12, v: 10.4, w: 0 }), 'Panel: 12 min sun last day', 'var(--danger)',
           'Under half an hour of sun on the solar panel in its last day: 12 min.' +
           ' In its last day it read 10.4 V at most and gave 0.0 W at best.');
checkBadge('(l) a day without sun, the use not measured', badge,
           verdictPan({ st: 'darkDay', sun: 0, v: 10.4, w: 0, bah: 75 }), 'Panel: no sun last day', 'var(--danger)',
           'Under half an hour of sun on the solar panel in its last day.' +
           ' In its last day it read 10.4 V at most and gave 0.0 W at best.');
checkBadge('(l) the alarm on, beside the field\'s note and use', badge,
           verdictPan(FIELD, { st: 'noSun', at: RECENT + 60, h: 27 }), 'Panel: NO STEADY SUN 27 h', 'var(--danger)',
           'No steady sun on the solar panel for 27 hours of readings.' + FIGURES);
checkBadge('(l) the alarm on, the use not measured', badge,
           verdictPan({ st: 'noSun', at: RECENT + 60, h: 27, bah: 75 }), 'Panel: NO STEADY SUN 27 h', 'var(--danger)',
           'No steady sun on the solar panel for 27 hours of readings.' + FIGURES);

// What they say stands for the newest day, as in (k): shown until 48 hours after that day
// ended, then as old, by its label; and as nothing heard once the server has heard nothing of
// the panel for that long.
for (const v of [{ said: BIG, label: 'Battery: too big for the panel', colour: 'var(--warn)',
                   details: says(BIG_WORDS) + NOT_MEASURED + BEST_55 },
                 { said: MARGIN, label: 'Panel: barely keeps up', colour: 'var(--warn)',
                   details: says(MARGIN_WORDS) + uses(52) },
                 { said: BACKUP, label: 'Battery: only 2.8 days of backup', colour: 'var(--warn)',
                   details: says(BACKUP_WORDS) },
                 { said: FIELD, label: 'Panel OK', colour: 'var(--ok)',
                   details: OK_DAY + ' ' + says(NOTE_WORDS) + uses(39, '11.5') + BEST_55 }]) {
  const name = '(l) ' + v.said.st + (v.said.vd === 16 ? ' with the note' : '') + ', ';
  checkBadge(name + 'a day 48 hours old is still shown', badge, verdictPan(v.said, { day: NOW - 172800 }),
             v.label, v.colour, v.details + FIGURES);
  checkBadge(name + 'a day a second older', badge, verdictPan(v.said, { day: NOW - 172801 }),
             'Panel: no recent day', 'var(--muted)', OLD_DAY + (NOW - 172801) + '. Before that: ' + v.label + '.');
  checkBadge(name + 'a day three weeks old', badge, verdictPan(v.said, { day: WEEKS }),
             'Panel: no recent day', 'var(--muted)', OLD_DAY + WEEKS + '. Before that: ' + v.label + '.');
  checkBadge(name + 'nothing heard', badge, verdictPan(v.said, { at: NOW - 172801, day: NOW - 172801 }),
             'Panel: no recent day', 'var(--muted)',
             'Nothing heard of the solar panel since T' + (NOW - 172801) + '. Before that: ' + v.label + '.');
}
checkBadge('(l) a short backup without its days, three weeks old', badge,
           verdictPan(BACKUP, { bk: undefined, day: WEEKS }), 'Panel: no recent day', 'var(--muted)',
           OLD_DAY + WEEKS + '. Before that: Battery: little backup.');

// They are the same button as the others: pressed, the badge is drawn open with its details shown.
press(madeUpBadge('dev:10'));
const pressedBackup = parts(badge({ uid: 'dev:10', pan: verdictPan(BACKUP) }));
checkEq('(l) pressed: drawn open', pressedBackup && pressedBackup.open + ' ' + pressedBackup.label,
        'true Battery: only 2.8 days of backup');
// And no colour came in that (h) did not check on the card.
checkEq('(l) colours seen', [...COLOURS].sort().join(' '), 'var(--danger) var(--muted) var(--ok) var(--warn)');

// ---------------------------------------------------------------------------
// (m) the header's figures that the badge writes out, which the sketch pins
// ---------------------------------------------------------------------------

// The page is a fixed string, so the figures of the header (TankAlarm_PanelDay.h) that the badge
// writes in its words and its script are its own: a static_assert next to addPanelStatus() pins
// each at the value that the badge writes, and stops the build when the header changes one. This
// holds that static_assert to the badge's figures and to the header's values.
const HEADER = path.resolve(__dirname, '../../../TankAlarm-112025-Common/src/TankAlarm_PanelDay.h');
const HEADER_TEXT = fs.readFileSync(HEADER, 'utf8');

// A whole number as the header or the sketch writes it: "1800UL", "0x40", "156UL * 3600UL".
// NaN for anything else.
function wholeNumber(expr) {
  const plain = String(expr).replace(/\b(0x[0-9a-fA-F]+|[0-9]+)(?:UL|U|L)?\b/g, '$1').trim();
  if (!/^[0-9a-fA-Fx *+()]+$/.test(plain)) return NaN;
  return Function('return (' + plain + ');')();
}

// A constant of the header: "static const <type> NAME = <value>;". NaN when it has none.
function headerFigure(name) {
  const m = new RegExp('static const [a-z0-9_]+ ' + name + ' = ([^;]+);').exec(HEADER_TEXT);
  return m ? wholeNumber(m[1]) : NaN;
}

// The figures, as the badge writes them: in its words a day without sun had "under half an hour"
// of sun, a day not judged was covered by "under 20 hours" of readings, the best half hour is a
// power given "for half an hour", the use is measured with "readings on 3 days of the last
// week", and an estimate of the panel's power or Voc "takes 3 clear days" or 3 days on which the
// battery fills; in its script, a badge is old after 172800 s, and it reads the bits 1, 32 and 64
// of "vd".
const BADGE = loadBadge();
const WRITTEN = {
  DARK_DAY_SUN_MIN: ['Under half an hour of sun', 30],
  JUDGED_SEEN_MIN: ['Readings covered under 20 hours', 20 * 60],
  SLOT_SEC: ['W for half an hour', 1800],
  USE_DAYS: ['with readings on 3 days of the last week', 3],
  FRESH_SEC: ['now-p.at>172800', 172800],
  VERDICT_WEAK: ['(p.vd&1)', 1],
  VERDICT_BACKUP: ['p.vd&64', 64],
  VERDICT_MARGIN: ['!(p.vd&32)', 32],
  ESTIMATE_PANEL_DAYS: ['that takes 3 clear days', 3],
};
for (const name of Object.keys(WRITTEN)) {
  checkEq('(m) the badge writes ' + JSON.stringify(WRITTEN[name][0]), BADGE.includes(WRITTEN[name][0]), true);
}
checkEq('(m) the badge writes 172800 s for the newest day as well', BADGE.includes('now-p.day>172800'), true);
checkEq('(m) the badge writes the days of an estimate of the Voc as well',
        BADGE.includes('that takes ' + headerFigure('ESTIMATE_PANEL_DAYS') + ' days on which the battery fills'), true);

const ASSERTS = [...TEXT.matchAll(/static_assert\(([^;]*?),\s*"([^"]*)"\);/g)]
  .filter(m => m[2].includes('panelBadge()'));
checkEq('(m) one static_assert pins the badge\'s figures', ASSERTS.length, 1);
const PINNED = {};
for (const term of (ASSERTS.length ? ASSERTS[0][1] : '').split('&&')) {
  const m = /^\s*panelday::([A-Z_]+)\s*==\s*(.+?)\s*$/.exec(term);
  if (m) PINNED[m[1]] = wholeNumber(m[2]);
  else checkEq('(m) a term of the static_assert that pins a figure of the header', term.trim(), '');
}
// "The last week": the days measured are those that ended within SMALL_WINDOW_SEC of the newest,
// the newest and the 6 before it (useOf()), which the static_assert pins too.
const ALL_PINNED = Object.keys(WRITTEN).concat(['SMALL_WINDOW_SEC']).sort();
checkEq('(m) the figures pinned', Object.keys(PINNED).sort().join(' '), ALL_PINNED.join(' '));
for (const name of Object.keys(WRITTEN)) {
  checkEq('(m) ' + name + ' pinned at the badge\'s ' + WRITTEN[name][1], PINNED[name], WRITTEN[name][1]);
}
checkEq('(m) SMALL_WINDOW_SEC pinned within the last week (over 6 days, up to 7)',
        PINNED.SMALL_WINDOW_SEC > 6 * 86400 && PINNED.SMALL_WINDOW_SEC <= 7 * 86400, true);
for (const name of ALL_PINNED) {
  checkEq('(m) ' + name + ' pinned at the header\'s value', PINNED[name], headerFigure(name));
}

// ---------------------------------------------------------------------------
// (n) two panels of 70 W: their rated power, which no label shows
// ---------------------------------------------------------------------------

// The client's settings give two panels of 70 W ({"watts":70,"count":2}), and the server writes
// their total, 140 W, as "lbl": a figure on no label, as the label of each panel says 70 W. The
// server's words call it the panel's rated power, and so does the badge, in the forms that
// testRatedPowerOfTwoPanels() in tests/host/panel_day checks writeStatus() to write.
const TWO_WEAK_WORDS = 'the solar panel looks weak: its best half hour in 3 days gave 42.0 W, under half its rated ' +
                       '140 W';
const TWO_SMALL_WORDS = 'the solar panel looks too small for this site: the battery took all it gave on 5 days of ' +
                        'the last week';
const TWO_BIG_WORDS = 'the battery (300 Ah) is too big for the solar panel (rated 140 W): about 7.4 A at a clear ' +
                      'noon, C/40, under the C/20 a lead-acid battery needs to fill';
const TWO_NOTE_WORDS = 'the battery (150 Ah) is on the big side for the solar panel (rated 140 W): about 7.4 A at a ' +
                       'clear noon, C/20; a lead-acid battery fills well with C/12 (12.5 A) or more';
const TWO_BEST = ' At its best it gave 111.0 W for half an hour, against its rated 140 W.';
const TWO_CASES = [
  ['(n) weak', { st: 'weak', vd: 1, txt: TWO_WEAK_WORDS, pk: 42, lbl: 140 }, 'Panel: looks weak',
   says(TWO_WEAK_WORDS)],
  ['(n) weak, without the words', { st: 'weak', vd: 1, pk: 42, lbl: 140 }, 'Panel: looks weak',
   'The solar panel looks weak. At its best it gave 42.0 W for half an hour, against its rated 140 W.'],
  ['(n) too small', { st: 'small', vd: 2, txt: TWO_SMALL_WORDS, pk: 111, lbl: 140 }, 'Panel: looks too small',
   says(TWO_SMALL_WORDS) + TWO_BEST],
  ['(n) too big', { st: 'bigBattery', vd: 8, txt: TWO_BIG_WORDS, pk: 111, lbl: 140, bah: 300 },
   'Battery: too big for the panel', says(TWO_BIG_WORDS) + NOT_MEASURED + TWO_BEST],
];
for (const [name, said, label, details] of TWO_CASES) {
  checkBadge(name, badge, verdictPan(said), label, 'var(--warn)', details + FIGURES);
}
checkBadge('(n) OK, with the note', badge,
           verdictPan({ st: 'ok', vd: 16, txt: TWO_NOTE_WORDS, pk: 111, lbl: 140, bah: 150 }), 'Panel OK',
           'var(--ok)', OK_DAY + ' ' + says(TWO_NOTE_WORDS) + NOT_MEASURED + TWO_BEST + FIGURES);
checkBadge('(n) OK', badge, verdictPan({ st: 'ok', pk: 111, lbl: 140 }), 'Panel OK', 'var(--ok)',
           OK_DAY + TWO_BEST + FIGURES);
// Nothing that the badge writes of its own calls a power the label's.
checkEq('(n) the badge says "label" nowhere', /label/i.test(BADGE.replace(/\blbl\b/g, '')), false);

// ---------------------------------------------------------------------------
// (o) the panel's estimates ("pe"), after all else that the badge says
// ---------------------------------------------------------------------------

// Where a client's settings give neither the panel's rated power nor its open-circuit voltage, the
// server estimates them from the panel's days and writes them beside the badge, in the forms that
// tests/host/panel_day checks panelday::writeEstimateStatus() to write:
// "p" is the best half hour that went into the battery (in tenths of a watt), its current (in
// tenths of an amp, 0 without a battery of 12 or 24 V) and the clear days it rests on; "o" is the
// panel's highest voltage on the days the battery filled whose polls read it, 3.0 V or more (in
// tenths of a volt), and those days;
// "wp" and "wo" say why there is no "p" or no "o" yet. The badge gives them after every sentence
// of its own and of the server's, the power first.
function checkBadgePe(name, pan, pe, label, colour, details) {
  const got = parts(badge({ uid: 'dev:1', pan: pan, pe: pe }));
  checkEq(name + ': label', got && got.label, label);
  checkEq(name + ': colour', got && got.colour, colour);
  checkEq(name + ': details', got && got.details, details);
}
const PE_PAN = { st: 'ok', at: RECENT, day: RECENT, sun: 829, v: 19.2, w: 54.9 };
const PE_OK = 'Sun on the solar panel for 13.8 h in its last day.' + FIGURES;
const PE_POWER = ' Estimated from 23 clear days: about 52 W went into the battery for half an hour at its best' +
                 ' (about 3.9 A). This is not the panel\'s rated power: enter the rated power printed on the panel.';
const PE_VOC = ' Estimated from 52 days the battery filled: the panel\'s open-circuit voltage is about 21 V.';
const PE_NO_POWER_YET = ' Its power is not estimated yet: that takes 3 clear days on which the battery takes all the' +
                        ' panel gives.';
const PE_NO_VOC_YET = ' Its open-circuit voltage is not estimated yet: that takes 3 days on which the battery fills.';
const PE_BOTH = { p: [521, 39, 23], o: [209, 52] };

checkBadgePe('(o1) the power and the Voc', PE_PAN, PE_BOTH, 'Panel OK', 'var(--ok)', PE_OK + PE_POWER + PE_VOC);
checkBadgePe('(o2) the power without its current', PE_PAN, { p: [521, 0, 23] }, 'Panel OK', 'var(--ok)',
             PE_OK + ' Estimated from 23 clear days: about 52 W went into the battery for half an hour at its best.' +
             ' This is not the panel\'s rated power: enter the rated power printed on the panel.');
checkBadgePe('(o3) a battery that fills first', PE_PAN, { wp: 'f', o: [214, 41] }, 'Panel OK', 'var(--ok)',
             PE_OK + ' Its power is not estimated: the battery fills before the panel\'s best hours.' +
             ' Estimated from 41 days the battery filled: the panel\'s open-circuit voltage is about 21 V.');
checkBadgePe('(o4) neither yet', PE_PAN, { wp: 'n', wo: 'n' }, 'Panel OK', 'var(--ok)',
             PE_OK + PE_NO_POWER_YET + PE_NO_VOC_YET);
checkBadgePe('(o5) the Voc alone (the rated power entered)', PE_PAN, { o: [212, 4] }, 'Panel OK', 'var(--ok)',
             PE_OK + ' Estimated from 4 days the battery filled: the panel\'s open-circuit voltage is about 21 V.');

// What a later server may add (other keys, more elements, other words of "wp" and "wo") changes
// nothing.
checkEq('(o6) keys and elements the badge does not know',
        badge({ uid: 'dev:1', pan: PE_PAN, pe: { p: [521, 39, 23, 7], o: [209, 52, 1], b: [1, 2], wb: 'n', n: 3, zz: true } }),
        badge({ uid: 'dev:1', pan: PE_PAN, pe: PE_BOTH }));
checkEq('(o6) words of "wp" and "wo" the badge does not know',
        badge({ uid: 'dev:1', pan: PE_PAN, pe: { wp: 'x', wo: 'x' } }), badge({ uid: 'dev:1', pan: PE_PAN, pe: {} }));
checkEq('(o6) and those add nothing', parts(badge({ uid: 'dev:1', pan: PE_PAN, pe: { wp: 'x', wo: 'x' } })).details, PE_OK);

// Without "pe" the badge is what it was.
const PE_STALE = { st: 'ok', at: NOW - 172801, day: NOW - 172801, sun: 829, v: 19.2, w: 54.9 };
for (const [name, pan] of [['OK', PE_PAN], ['weak', verdictPan(WEAK)], ['no recent day', PE_STALE]]) {
  const without = badge({ uid: 'dev:1', pan: pan });
  checkEq('(o7) ' + name + ', "pe" undefined', badge({ uid: 'dev:1', pan: pan, pe: undefined }), without);
  checkEq('(o7) ' + name + ', "pe" null', badge({ uid: 'dev:1', pan: pan, pe: null }), without);
}

// An old badge says that it is old, and then the estimates.
checkBadgePe('(o8) no recent day', PE_STALE, PE_BOTH, 'Panel: no recent day', 'var(--muted)',
             'Nothing heard of the solar panel since T' + (NOW - 172801) + '. Before that: Panel OK.' + PE_POWER + PE_VOC);

// No badge, no estimate.
checkEq('(o9) "pe" without "pan"', badge({ uid: 'dev:1', pe: PE_BOTH }), '');
checkEq('(o9) "pe" with "pan" null', badge({ uid: 'dev:1', pan: null, pe: PE_BOTH }), '');

// The figures, to whole watts and volts and tenths of an amp, halves up.
checkBadgePe('(o10) 52.5 W and 4.0 A', PE_PAN, { p: [525, 40, 3], wo: 'n' }, 'Panel OK', 'var(--ok)',
             PE_OK + ' Estimated from 3 clear days: about 53 W went into the battery for half an hour at its best' +
             ' (about 4.0 A). This is not the panel\'s rated power: enter the rated power printed on the panel.' +
             PE_NO_VOC_YET);
checkBadgePe('(o10) 52.4 W and 20.5 V', PE_PAN, { p: [524, 39, 3], o: [205, 3] }, 'Panel OK', 'var(--ok)',
             PE_OK + ' Estimated from 3 clear days: about 52 W went into the battery for half an hour at its best' +
             ' (about 3.9 A). This is not the panel\'s rated power: enter the rated power printed on the panel.' +
             ' Estimated from 3 days the battery filled: the panel\'s open-circuit voltage is about 21 V.');
checkBadgePe('(o10) 20.4 V', PE_PAN, { wp: 'n', o: [204, 3] }, 'Panel OK', 'var(--ok)',
             PE_OK + PE_NO_POWER_YET +
             ' Estimated from 3 days the battery filled: the panel\'s open-circuit voltage is about 20 V.');

// The server gives the power from a tenth of a watt: under half a watt the badge says about 0 W,
// with no current (under a tenth of an amp), which is what a panel that has failed gave at its
// best on its clear days; at half a watt it says about 1 W.
for (const tenths of [1, 4]) {
  checkBadgePe('(o12) ' + tenths / 10 + ' W', PE_PAN, { p: [tenths, 0, 3], wo: 'n' }, 'Panel OK', 'var(--ok)',
               PE_OK + ' Estimated from 3 clear days: about 0 W went into the battery for half an hour at its' +
               ' best. This is not the panel\'s rated power: enter the rated power printed on the panel.' +
               PE_NO_VOC_YET);
}
checkBadgePe('(o12) 0.5 W', PE_PAN, { p: [5, 0, 3], wo: 'n' }, 'Panel OK', 'var(--ok)',
             PE_OK + ' Estimated from 3 clear days: about 1 W went into the battery for half an hour at its best.' +
             ' This is not the panel\'s rated power: enter the rated power printed on the panel.' + PE_NO_VOC_YET);

console.log('panel_badge: ' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
