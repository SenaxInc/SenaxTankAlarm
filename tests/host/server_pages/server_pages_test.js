// Host test of the server's web pages as a person uses them (see README.md).
//
//   node server_pages_test.js [path/to/TankAlarm-112025-Server-BluesOpta.ino]
//
// Each page is read out of the sketch and run in small_browser.js, with the invented answers of
// .github/scripts/sample_fleet.js where a test names none of its own. The tests press buttons, fill
// in fields and let time pass, and look at what the page then shows, sends and saves.

'use strict';

process.env.TZ = 'America/Chicago';  // before the first date: the tests name times of day

const fs = require('fs');
const path = require('path');
const { open } = require('./small_browser.js');
const sample = require('../../../.github/scripts/sample_fleet.js');

const SKETCH = path.resolve(process.argv[2] ||
  path.join(__dirname, '../../../TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino'));

const NOW = sample.NOW;
const MINUTE = 60;
const HOUR = 3600;
const { NORTH, SOUTH, STATION } = sample;

let checks = 0;
let failures = 0;
let current = '';

function check(name, ok, detail) {
  checks++;
  if (!ok) {
    failures++;
    console.log('FAIL ' + current + ': ' + name + (detail !== undefined ? ': ' + detail : ''));
  }
}

function checkEq(name, actual, expected) {
  const a = JSON.stringify(actual);
  const e = JSON.stringify(expected);
  check(name, a === e, 'got ' + a + ', expected ' + e);
}

function checkHas(name, text, part) { check(name, String(text).includes(part), JSON.stringify(part) + ' not in ' + JSON.stringify(text)); }
function checkHasNot(name, text, part) { check(name, !String(text).includes(part), JSON.stringify(part) + ' in ' + JSON.stringify(text)); }

const tests = [];
const test = (name, run) => tests.push({ name, run });

// A page with the sample's answers. `answers` replaces some of them: { 'GET /api/x': (request) =>
// what to answer }, as JSON, or as { status, json | text } when it has a status, or { lost: true }; or
// a promise of one of these, for an answer that is still on its way.
async function openPage(name, url, answers = {}, options = {}) {
  const page = await open(SKETCH, name, Object.assign({
    url,
    now: NOW,
    answer: async (request) => {
      const own = answers[request.method + ' ' + request.path];
      if (own) {
        const given = await own(request);
        return given && (given.status || given.lost) ? given : { json: given };
      }
      const usual = sample.answersAt(NOW).server;
      const from = request.method === 'GET' ? usual.reads : usual.writes;
      if (request.path in from) return { json: from[request.path](request.method === 'GET' ? request.query : request.body) };
      return request.method === 'GET' ? null : { text: 'OK' };
    },
  }, options));
  return page;
}
const shown = (page, selector) => page.$$(selector).filter((e) => {
  for (let n = e; n && n.style; n = n.parentNode) if (n.style.display === 'none' || n.classList.contains('hidden')) return false;
  return true;
});
const textOf = (page, selector) => shown(page, selector).map((e) => e.textContent.replace(/\s+/g, ' ').trim());

// ---------------------------------------------------------------------------
// Dashboard
// ---------------------------------------------------------------------------

function fleet(clients, srv) {
  return () => ({ srv: Object.assign({ n: 'Server', ps: false, fv: '2.3.1' }, srv), cs: clients });
}
function tankClient(uid, site, more, sensor) {
  const s = Object.assign({ n: 'Tank', k: 1, l: 95.96, mu: 'inches', ot: 'tank', st: 'currentLoop', ma: 9, a: false, at: '', u: NOW - HOUR }, sensor);
  return Object.assign({ c: uid, s: site, a: s.a, at: s.at, tc: 1, ts: [s], v: 13, ve: NOW - HOUR, fv: '2.3.1' }, s, { ts: [s] }, more);
}

test('dashboard: the details of a client stay open over a refresh, one client at a time', async () => {
  let level = 40;
  const page = await openPage('DASHBOARD_HTML', '/', {
    'GET /api/clients': () => fleet([tankClient(NORTH, 'North', {}, { l: level }), tankClient(SOUTH, 'South', {}, {})])(),
  });
  const open = () => page.$$('.cdot-info strong').map((e) => e.textContent);
  const dot = (uid) => page.$('.cdot[data-uid="' + uid + '"]');
  checkEq('none at first', open(), []);
  await page.click(dot(NORTH));
  checkEq('the pressed one', open(), [NORTH]);
  level = 50;
  await page.run(2 * MINUTE * 1000);
  check('the page asked again', page.requests.filter((r) => r.path === '/api/clients').length > 1);
  checkEq('still open after the refresh', open(), [NORTH]);
  await page.click(dot(SOUTH));
  checkEq('another one takes its place', open(), [SOUTH]);
  await page.click(dot(SOUTH));
  checkEq('pressed again, it closes', open(), []);
  await page.run(2 * MINUTE * 1000);
  checkEq('and stays closed', open(), []);
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('dashboard: a refresh that fails is told, and what stands there is kept', async () => {
  let lost = false;
  const page = await openPage('DASHBOARD_HTML', '/', {
    'GET /api/clients': () => (lost ? { lost: true } : fleet([tankClient(NORTH, 'North', {}, {})])()),
  });
  checkHas('at first', page.$('#refreshNote').textContent, 'Auto-refreshes');
  lost = true;
  await page.run(2 * MINUTE * 1000);
  checkHas('after a miss', page.$('#refreshNote').textContent, 'Not refreshed since');
  checkEq('the fleet still stands there', page.$$('.cdot').length, 1);
  lost = false;
  await page.run(2 * MINUTE * 1000);
  checkHas('after the next good one', page.$('#refreshNote').textContent, 'Auto-refreshes');
  page.close();
});

test('dashboard: a page that never loaded says so', async () => {
  const page = await openPage('DASHBOARD_HTML', '/', { 'GET /api/clients': () => ({ status: 503, text: 'busy' }) });
  checkHas('told in place of the fleet', page.$('#siteContainer').textContent, 'Failed to load');
  page.close();
});

test('dashboard: a level and its unit', async () => {
  // A tank's level is shown in feet and inches, rounded before it is split: 95.96 in is 8' 0.0",
  // not 7' 12.0", and no unit stands behind it. The server keeps "inches" for every tank
  // (readingUnit()), a record from before that has no unit, and both are shown alike.
  const kept = /strcmp\(objectType, "tank"\) == 0\) return "([^"]*)";/.exec(fs.readFileSync(SKETCH, 'utf8'));
  checkEq('the unit that the server keeps for a tank', kept && kept[1], 'inches');
  const sensors = [
    [{ mu: kept && kept[1] }, '8\' 0.0"'],
    [{ mu: '' }, '8\' 0.0"'],
    [{ mu: undefined, l: 11.96 }, '1\' 0.0"'],
    [{ mu: 'in', l: 100.25 }, '8\' 4.3"'],
    [{ mu: 'm', l: 2.5 }, '2.5 m'],
    [{ ot: 'gas', mu: 'psi', l: 31.84 }, '31.8 psi'],
    [{ ot: 'gas', mu: 'inches', l: 27.68 }, '27.7 in'],  // of water, not of a level
    [{ ot: 'gas', mu: '', l: 31.84 }, '31.8 psi'],
  ];
  const page = await openPage('DASHBOARD_HTML', '/', {
    'GET /api/clients': fleet(sensors.map(([more], i) => tankClient('dev:' + i, 'Site ' + i, {}, more))),
  });
  checkEq('the values', textOf(page, '.dc-value'), sensors.map(([, text]) => text));
  page.close();
});

test('dashboard: how long an update request may wait', async () => {
  // On solar power a client looks for requests every hour, on grid power every ten minutes. A solar
  // client without a charge controller tells it by its configuration ("sp") alone.
  const asked = NOW - 30 * MINUTE;
  const page = await openPage('DASHBOARD_HTML', '/', {
    'GET /api/clients': fleet([tankClient(NORTH, 'North', { ureq: asked }, {}), tankClient(SOUTH, 'South', { ureq: asked, sp: true }, {})]),
  });
  const [north, south] = page.$$('.dc-actions').map((e) => e.textContent);
  checkHas('grid power: over', north, 'Retry Update');
  checkHas('solar power: still waiting', south, 'Update requested');
  page.close();
});

test('dashboard: the update banner', async () => {
  const banner = async (answer) => {
    const page = await openPage('DASHBOARD_HTML', '/', { 'GET /api/github/update': () => answer });
    const lines = textOf(page, '#dfuUpdateServerLine, #ghUpdateServerLine, #ghUpdateClientLine');
    page.close();
    return lines;
  };
  const none = { available: false, latestVersion: '2.3.1', currentVersion: '2.3.1', releaseUrl: '', dfuUpdateAvailable: false, dfuVersion: '', outdatedClientCount: 0 };
  checkEq('nothing to tell', await banner(none), []);
  const usb = await banner(Object.assign({}, none, { dfuUpdateAvailable: true, dfuVersion: '2.4.0' }));
  checkEq('one line for the server', usb.length, 1);
  checkHas('its version', usb[0], 'v2.4.0');
  checkHas('and the way', usb[0], 'over USB');
  const old = await banner(Object.assign({}, none, { outdatedClientCount: 2 }));
  checkEq('one line for the clients', old.length, 1);
  checkHas('how many', old[0], '2 client(s) run firmware older than v2.3.1');
});

// ---------------------------------------------------------------------------
// Removing a client, on the three pages that offer it, and how long a message stays
// ---------------------------------------------------------------------------

test('removing a client: the message tells of an archive that failed, and stays long enough to be read', async () => {
  const removed = 'Client removed';
  const notArchived = 'Client removed. Its history was not archived to the FTP server: the Serial Monitor page says why';
  const pages = [
    ['DASHBOARD_HTML', '/', '.dc-remove'],
    ['CLIENT_CONSOLE_HTML', '/client-console', '.cc-approve'],
    ['SITE_CONFIG_HTML', '/site-config?site=North', '.sc-remove'],
  ];
  for (const [name, url, button] of pages) {
    let answer = { status: 200, text: removed };
    const page = await openPage(name, url, {
      // Nothing heard for nine days: the console offers the removal as well.
      'GET /api/clients': () => fleet([tankClient(NORTH, 'North', { u: NOW - 9 * 24 * HOUR, dp: true }, { u: NOW - 9 * 24 * HOUR })])(),
      'DELETE /api/client': () => answer,
    });
    const toast = page.$('#toast');
    const remove = async () => {
      // On the dashboard the button is among the details that a click on the client's dot opens.
      if (name === 'DASHBOARD_HTML' && !page.$$(button).length) await page.click('.cdot');
      await page.click(button);
    };
    await remove();
    checkEq(name + ': sent', page.sent('DELETE', '/api/client').map((r) => r.body), [{ client: NORTH }]);
    checkEq(name + ': removed', toast.textContent, removed);
    checkHasNot(name + ': no warning', toast.style.background, '#dc2626');
    await page.run(2600);
    check(name + ': a short message goes', !toast.classList.contains('show'));

    await remove();
    await page.run(1000);
    answer = { status: 200, text: notArchived };
    await remove();  // the time of the message before must not end this one
    checkEq(name + ': its archive is missing', toast.textContent, notArchived);
    checkHas(name + ': as a warning', toast.style.background, '#dc2626');
    await page.run(5000);
    check(name + ': a long message is still there', toast.classList.contains('show'));
    await page.run(1000);
    check(name + ': and goes too', !toast.classList.contains('show'));

    answer = { status: 503, text: 'Not now' };
    await remove();
    checkEq(name + ': not removed', toast.textContent, 'Not now');
    checkEq(name + ': no script errors', page.errors, []);
    page.close();
  }
});

// ---------------------------------------------------------------------------
// Site page: the log that a client's solar charger keeps
// ---------------------------------------------------------------------------

// The page of a site with `clients`, and with `log` (a function of the client's id) as the log.
const sitePage = (clients, log, answers) => openPage('SITE_CONFIG_HTML', '/site-config?site=South', Object.assign({
  'GET /api/clients': () => fleet(typeof clients === 'function' ? clients() : clients)(),
  'GET /api/charger-log': (request) => log(request.query.get('client')),
}, answers));
const solarClient = (uid, name, more) => tankClient(uid, 'South', Object.assign({ sol: { ok: true, init: true, last: NOW } }, more), { n: name });
const logRows = (page) => page.$$('#logDays tbody tr').map((r) => r.children.map((c) => c.textContent));
const logSaid = (page) => page.$('#logSaid').textContent;
const logIsOpen = (page) => !page.$('#logCard').hidden;
const logAsked = (page) => page.sent('GET', '/api/charger-log').map((r) => r.query.get('client'));
// What stands below the table: how to read it, and the head of the words.
const LOG_NOTES = 'The charger writes a record by itself, as a rule once a day, also while the TankAlarm is off. The days are dated by its '
  + 'hourmeter, which stands still while the charger has no power. Two columns are not confirmed yet: the first log of a real charger '
  + '(December 2026) had 0.0 Ah out of LOAD on every day, also with the TankAlarm running, and minutes of absorption on days without any '
  + 'charge.The words as the charger gave them16 registers for each record, after its place in the log. The figures above read them as '
  + 'that first real log had them: its hours lie in other bytes than Morningstar\'s specification seemed to say.';
const logDay = (more) => Object.assign({ h: 20339, end: NOW - 9 * HOUR, bMin: 11.94, bMax: 14.4, in: 17.6, out: 8, pMax: 20.4, ab: 92,
  eq: 0, fl: 140, place: 4, raw: '4F73 0000' }, more);

test('site page: the button stands with a client whose solar charger is heard of', async () => {
  const page = await sitePage([
    tankClient(NORTH, 'South', {}, { n: 'Grid' }), solarClient(SOUTH, 'Polled'),
    tankClient('dev:3', 'South', { chg: { at: NOW, ls: 1 } }, { n: 'Charger' }),
    tankClient('dev:4', 'South', { pan: { st: 'ok', at: NOW } }, { n: 'Panel' })], () => ({}));
  checkEq('of these', page.$$('.sc-log').map((b) => b.dataset.uid), [SOUTH, 'dev:3', 'dev:4']);
  const buttons = (uid) => page.$('.sc-remove[data-uid="' + uid + '"]').parentNode.textContent;
  checkEq('among its others', [buttons(SOUTH), buttons(NORTH)],
    ['Edit ConfigExpect UpdateCharger LogRemove Client', 'Edit ConfigExpect UpdateRemove Client']);
  check('nothing is open', !logIsOpen(page));
  await page.run(5 * MINUTE * 1000);
  checkEq('nor asked for before it is', logAsked(page), []);
  // The server's own code answers what the page asks for.
  const sketch = fs.readFileSync(SKETCH, 'utf8');
  for (const route of ['method == "GET" && path.startsWith("/api/charger-log?")', 'method == "POST" && path == "/api/charger-log"']) {
    check('the route ' + route, sketch.split(route).length === 2);
  }
  page.close();
});

test('site page: the days of the log', async () => {
  const page = await openPage('SITE_CONFIG_HTML', '/site-config?site=South%20Lease');
  await page.click('.sc-log');
  check('its card opens', logIsOpen(page));
  checkEq('of the client', logAsked(page), [SOUTH]);
  checkEq('with its name', page.$('#logName').textContent, ' - Wellhead');
  checkEq('and when it was read', logSaid(page), 'Last read 6/15/2026, 1:00 AM.');
  const rows = logRows(page);
  checkEq('thirty days', rows.length, 30);
  checkEq('the newest', rows[0], ['Jun 14, 7 PM', '12.52 to 14.38 V', '17.6 Ah', '17.1 Ah', '20.4 V', '92 min', '140 min', 'none']);
  checkEq('a dark one', rows[11], ['Jun 3, 7 PM', '11.94 to 12.61 V', '3.1 Ah', '17.2 Ah', '16.2 V', '0 min', '0 min', 'none']);
  const words = page.$('#logDays pre').textContent.split('\n');
  checkEq('the words of each', words.length, 30);
  checkEq('after their place', words[0], '#4  4F73 0000 0000 1094 130B 00B0 00AB 0000 0000 1B03 005C 0000 008C 0000 0000 0000');
  check('which stand behind the figures', !page.$('#logDays details').open);
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('site page: what cannot be, and what is rare, in the log', async () => {
  const page = await sitePage([solarClient(SOUTH, 'Well')], () => ({ open: false, whole: true, read: NOW - HOUR, hours: 20345, days: [
    logDay({ eq: 1, faults: 'overload on LOAD, <b>short</b>' }),
    { h: 20315, place: 3, raw: '4F5B 0000' }] }));
  await page.click('.sc-log');
  checkEq('the columns', page.$$('#logDays th').map((h) => h.textContent),
    ['Day', 'Battery', 'Into battery', 'Out of LOAD', 'Panel at most', 'Absorption', 'Equalize', 'Float', 'Faults']);
  checkEq('a day', logRows(page)[0], ['Jun 15, 1 AM', '11.94 to 14.40 V', '17.6 Ah', '8.0 Ah', '20.4 V', '92 min', '1 min', '140 min', 'overload on LOAD, <b>short</b>']);
  checkEq('one without a date or a figure', logRows(page)[1], ['Hour 20315', '--', '--', '--', '--', '--', '--', '--', 'none']);
  checkEq('all of it', page.$('#logDays').textContent, 'DayBatteryInto batteryOut of LOADPanel at mostAbsorptionEqualizeFloatFaults'
    + 'Jun 15, 1 AM11.94 to 14.40 V17.6 Ah8.0 Ah20.4 V92 min1 min140 minoverload on LOAD, <b>short</b>Hour 20315--------------none' + LOG_NOTES
    + '#4  4F73 0000\n#3  4F5B 0000');
  page.close();
});

test('site page: what stands above the days of the log', async () => {
  const said = async (log) => {
    const page = await sitePage([solarClient(SOUTH, 'Well')], () => Object.assign({ open: false, whole: false, days: [] }, log));
    await page.click('.sc-log');
    checkEq('the table, or nothing', page.$('#logDays').textContent, log.days ? 'DayBatteryInto batteryOut of LOADPanel at mostAbsorption'
      + 'FloatFaultsJun 15, 1 AM11.94 to 14.40 V17.6 Ah8.0 Ah20.4 V92 min140 minnone' + LOG_NOTES + '#4  4F73 0000' : '');
    const text = logSaid(page);
    page.close();
    return text;
  };
  checkEq('nothing came yet', await said({}), 'Nothing of this log has reached the server since the server started. A client sends all of it '
    + 'after its own start, and what is new with each daily report. One with firmware up to v2.4.0 does not.');
  checkEq('a charger without a log', await said({ no: 1 }), 'The charger answers that it keeps no log.');
  checkEq('one that is silent', await said({ no: 2 }), 'The client gets no answer from its charger, or does not read one.');
  checkEq('an empty one', await said({ whole: true }), 'The log is empty.');
  checkEq('a part', await said({ read: NOW - HOUR, days: [logDay()] }), 'Last read 6/15/2026, 9:00 AM. Not all of the log is here yet.');
  checkEq('all, read at a time that is not known', await said({ whole: true, days: [logDay()] }), '');
  checkEq('days, and a charger that is silent since', await said({ whole: true, read: NOW - HOUR, no: 2, days: [logDay()] }),
    'The client gets no answer from its charger, or does not read one. Last read 6/15/2026, 9:00 AM.');
  checkEq('asked, beside what there is', await said({ open: true, asked: NOW - 2 * MINUTE, whole: true, read: NOW - HOUR, days: [logDay()] }),
    'Asked 6/15/2026, 9:58 AM. The answer comes with the client\'s next check-in: within about 2 hours on a good battery, later on a low one. '
    + 'Last read 6/15/2026, 9:00 AM.');
  checkHas('asked at a time that is not known', await said({ open: true }), 'Asked. The answer comes');
});

test('site page: the log stays as it is read while the page refreshes, and follows what is new', async () => {
  let days = [logDay()];
  let label = 'Well';
  const page = await sitePage(() => [solarClient(SOUTH, label), solarClient(NORTH, 'Other')], () => ({ open: false, whole: true, read: NOW, hours: 20345, days }));
  const button = (uid) => page.$('.sc-log[data-uid="' + uid + '"]');
  const pressed = () => page.$$('.sc-log').map((b) => b.getAttribute('aria-expanded'));
  const scrolled = () => page.scrolledTo.map((e) => e.id);
  checkEq('closed', pressed(), ['false', 'false']);
  await page.click(button(SOUTH));
  checkEq('open', pressed(), ['true', 'false']);
  checkEq('and brought into view', scrolled(), ['logCard']);
  const row = page.$('#logDays tbody tr');
  page.$('#logDays details').open = true;
  label = 'Another name';
  await page.run(2 * MINUTE * 1000);
  check('the page refreshed', page.sent('GET', '/api/clients').length > 1 && page.$('.sc-log').dataset.name.startsWith(label));
  check('and asked for the log again', logAsked(page).length > 1);
  check('the same rows stand there', page.$('#logDays tbody tr') === row && page.$('#logDays details').open);
  checkEq('and the button says so', pressed(), ['true', 'false']);
  days = [logDay({ h: 20363, end: NOW + 15 * HOUR, place: 5 }), logDay()];
  await page.run(MINUTE * 1000);
  checkEq('a new day', logRows(page).map((r) => r[0]), ['Jun 16, 1 AM', 'Jun 15, 1 AM']);
  check('the words stay open', page.$('#logDays details').open);
  checkEq('the page stays where it is', scrolled(), ['logCard']);

  await page.click('#logClose');
  check('closed', !logIsOpen(page));
  checkEq('with nothing left in it', [page.$('#logName').textContent, page.$('#logDays').textContent], ['', '']);
  checkEq('and the button says so', pressed(), ['false', 'false']);
  const before = logAsked(page).length;
  await page.run(5 * MINUTE * 1000);
  checkEq('nothing is asked for while it is', logAsked(page).length, before);
  await page.click(button(SOUTH));
  check('open again', logIsOpen(page) && logRows(page).length === 2);
  await page.click(button(SOUTH));
  check('the button closes it too', !logIsOpen(page));
  await page.click(button(SOUTH));
  await page.click(button(NORTH));
  checkEq('another client\'s takes its place', [pressed(), page.$('#logName').textContent], [['false', 'true'], ' - Other']);
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('site page: an answer that comes late is not another client\'s log', async () => {
  let release;
  let slow = new Promise((resolve) => { release = resolve; });
  const page = await sitePage([solarClient(SOUTH, 'Slow'), solarClient(NORTH, 'Quick')], (uid) => {
    const log = { open: false, whole: true, days: [logDay({ h: uid === SOUTH ? 1 : 2, end: undefined })] };
    return uid === SOUTH ? slow.then((bad) => bad || log) : log;
  });
  await page.click('.sc-log[data-uid="' + SOUTH + '"]');
  checkEq('on its way', [logSaid(page), page.$('#logDays').textContent], ['Loading...', '']);
  await page.click('.sc-log[data-uid="' + NORTH + '"]');
  checkEq('the other one', logRows(page).map((r) => r[0]), ['Hour 2']);
  const scrolls = page.scrolledTo.length;
  release();
  await page.run(1000);
  checkEq('stays', logRows(page).map((r) => r[0]), ['Hour 2']);
  checkEq('where it is', page.scrolledTo.length, scrolls);
  await page.click('.sc-log[data-uid="' + SOUTH + '"]');
  checkEq('and it is shown when it is asked for', logRows(page).map((r) => r[0]), ['Hour 1']);
  // Nor is what went wrong with it.
  for (const wrong of [{ status: 500, text: 'busy' }, { lost: true }]) {
    slow = new Promise((resolve) => { release = resolve; });
    await page.run(MINUTE * 1000);  // a refresh, which asks again
    await page.click('.sc-log[data-uid="' + NORTH + '"]');
    release(wrong);
    await page.run(1000);
    checkEq('one that fails late', [logSaid(page), logRows(page).map((r) => r[0])], ['', ['Hour 2']]);
    slow = Promise.resolve();
    await page.click('.sc-log[data-uid="' + SOUTH + '"]');
  }
  page.close();
});

test('site page: of the answers for one client the newest counts, in whatever order they come', async () => {
  const waiting = [];  // each request's answer, to be given later
  const page = await sitePage([solarClient(SOUTH, 'Well')], () => new Promise((resolve) => { waiting.push(resolve); }));
  const answer = async (request, h, more) => {
    waiting[request](h ? Object.assign({ open: false, whole: true, days: [logDay({ h, end: undefined })] }, more) : more);
    await page.run(10);
  };
  const shows = () => [logSaid(page), logRows(page).map((r) => r[0])];
  await page.click('.sc-log');
  await page.run(MINUTE * 1000);
  checkEq('asked with each refresh, though none was answered', waiting.length, 3);
  await answer(0, 1);
  checkEq('the first one is shown while newer ones are on their way', shows(), ['', ['Hour 1']]);
  await answer(2, 3, { open: true });
  checkHas('and then the newest', shows()[0], 'Asked. The answer comes');
  const now = shows();
  checkEq('with its days', now[1], ['Hour 3']);
  await answer(1, 2);
  checkEq('which one that was asked for before it does not undo', shows(), now);

  // Nor does what went wrong with an older one, and what went wrong with the newest is told.
  await page.run(MINUTE * 1000);
  checkEq('two more', waiting.length, 5);
  await answer(4, 5);
  await answer(3, 0, { status: 500, text: 'busy' });
  checkEq('the server had no answer to the older one', shows(), ['', ['Hour 5']]);
  await page.run(MINUTE * 1000);
  await answer(6, 7);
  await answer(5, 0, { lost: true });
  checkEq('it was lost', shows(), ['', ['Hour 7']]);
  await page.run(MINUTE * 1000);
  await answer(7, 8);
  await answer(8, 0, { status: 500, text: 'busy' });
  checkEq('the newest', shows(), ['The log could not be loaded. busy', ['Hour 8']]);
  await page.run(MINUTE * 1000);
  await answer(9, 0, { status: 500, text: 'busy still' });
  checkEq('or the newest so far', shows(), ['The log could not be loaded. busy still', ['Hour 8']]);
  await answer(10, 11);
  checkEq('until one comes', shows(), ['', ['Hour 11']]);

  // An answer from before the log was closed is not shown, also where the same one is open again.
  await page.run(MINUTE / 2 * 1000);
  await page.click('#logClose');
  await answer(11, 12);
  checkEq('closed', [logIsOpen(page), page.$('#logDays').textContent], [false, '']);
  await page.click('.sc-log');
  await page.click('.sc-log');
  await page.click('.sc-log');
  checkEq('open again', [logIsOpen(page), waiting.length], [true, 14]);
  await answer(12, 13);
  checkEq('waits for its own', shows(), ['Loading...', []]);
  await answer(13, 14);
  checkEq('and has it', shows(), ['', ['Hour 14']]);

  // What went wrong with the newest stays told when an older one is answered after that, well or not.
  for (const wrong of [{ status: 500, text: 'busy' }, { lost: true }]) {
    const first = waiting.length;
    await page.run(MINUTE * 1.5 * 1000);
    checkEq('three on their way', waiting.length, first + 3);
    await answer(first + 2, 0, wrong);
    const told = shows();
    checkHas('the newest is lost', told[0], 'The log could not be loaded.');
    await answer(first + 1, 20);
    checkEq('an older one has days', shows(), told);
    await answer(first, 0, { status: 500, text: 'busy before' });
    checkEq('or none', shows(), told);
    await page.run(MINUTE / 2 * 1000);
    await answer(first + 3, 14);
    checkEq('the next one is shown', shows(), ['', ['Hour 14']]);
  }
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('site page: a log that does not load says so', async () => {
  let answer = { status: 500, text: 'Not enough memory for the charger\'s log' };
  const page = await sitePage([solarClient(SOUTH, 'Well')], () => answer);
  await page.click('.sc-log');
  checkEq('with the server\'s reason', logSaid(page), 'The log could not be loaded. Not enough memory for the charger\'s log');
  answer = { status: 500, text: '' };
  await page.run(MINUTE * 1000);
  checkEq('or without one', logSaid(page), 'The log could not be loaded. ');
  answer = { open: false, whole: true, read: NOW - HOUR, days: [logDay()] };
  await page.run(MINUTE * 1000);
  checkEq('it comes with a refresh', [logRows(page).length, logSaid(page)], [1, 'Last read 6/15/2026, 9:00 AM.']);
  const row = page.$('#logDays tbody tr');
  answer = { lost: true };
  await page.run(MINUTE * 1000);
  checkHas('and one that is lost', logSaid(page), 'The log could not be loaded.');
  check('keeps the days', page.$('#logDays tbody tr') === row);
  answer = { open: false, whole: true, read: NOW - HOUR, days: [logDay()] };
  await page.run(MINUTE * 1000);
  checkEq('until the next good one', logSaid(page), 'Last read 6/15/2026, 9:00 AM.');
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('site page: Read charger log asks the client', async () => {
  let open = false;
  let answer = { status: 200, text: 'Asked \u2014 the client answers at its next check-in' };
  const page = await sitePage([solarClient(SOUTH, 'Well')], () => ({ open, asked: open ? NOW : undefined, whole: false, days: [] }), {
    'POST /api/charger-log': () => { open = open || answer.status === 200; return answer; },
  });
  await page.click('.sc-log');
  const toast = page.$('#toast');
  await page.click('#logRead');
  checkEq('sent', page.sent('POST', '/api/charger-log').map((r) => [r.body, r.headers['content-type']]), [[{ client: SOUTH }, 'application/json']]);
  checkEq('told', toast.textContent, answer.text);
  checkHasNot('no warning', toast.style.background, '#dc2626');
  checkHas('and the page says it at once', logSaid(page), 'Asked 6/15/2026, 10:00 AM.');
  const press = async (given) => {
    answer = given;
    toast.style.background = '';
    const before = logAsked(page).length;
    await page.click('#logRead');
    return [toast.textContent, toast.style.background === '#dc2626' ? 'a warning' : 'none', logAsked(page).length - before];
  };
  checkEq('one that did not go out', await press({ status: 500, text: 'Failed to send the request' }), ['Failed to send the request', 'a warning', 0]);
  checkEq('nor did one that is lost', await press({ lost: true }), ['Request failed', 'a warning', 0]);
  checkEq('an answer without a word', [await press({ status: 200, text: '' }), await press({ status: 500, text: '' })],
    [['Asked', 'none', 1], ['Failed', 'a warning', 0]]);
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('site page: the log goes with its client', async () => {
  let clients = [solarClient(SOUTH, 'Well'), solarClient(NORTH, 'Other')];
  const page = await sitePage(() => clients, () => ({ open: false, whole: true, days: [logDay()] }), {
    'DELETE /api/client': (request) => { clients = clients.filter((c) => c.c !== request.body.client); return { status: 200, text: 'Client removed' }; },
  });
  await page.click('.sc-log[data-uid="' + SOUTH + '"]');
  await page.click('.sc-remove[data-uid="' + NORTH + '"]');
  check('another one\'s removal leaves it', logIsOpen(page) && logRows(page).length === 1);
  await page.click('.sc-remove[data-uid="' + SOUTH + '"]');
  check('its own closes it', !logIsOpen(page));
  const before = logAsked(page).length;
  await page.run(5 * MINUTE * 1000);
  checkEq('and it is asked for no more', logAsked(page).length, before);
  checkEq('no script errors', page.errors, []);
  page.close();
});

// ---------------------------------------------------------------------------
// History
// ---------------------------------------------------------------------------

test('history: readings that do not come are told, and those shown before stay', async () => {
  let answer = { status: 500, text: 'Response too large' };
  const page = await openPage('HISTORICAL_DATA_HTML', '/historical', {
    'GET /api/history': (request) => answer || sample.answersAt(NOW).server.reads['/api/history'](request.query),
  });
  const banner = () => (shown(page, '#dataSourceBanner').length ? page.$('#dataSourceBanner').textContent : '');
  const sensors = () => page.$('#statTotalTanks').textContent;
  checkEq('told at the first load', banner(), 'The readings could not be loaded: the server answered 500.');
  checkEq('nothing to show', sensors(), '0');

  answer = null;
  await page.click('[onclick="refreshData()"]');
  const all = sensors();
  check('they come with Refresh', Number(all) > 0, all);
  checkHas('the usual line again', banner(), 'Shown here: the last');
  checkEq('and it says so', page.$('#toast').textContent, 'Data refreshed');

  answer = { lost: true };
  await page.click('[onclick="refreshData()"]');
  checkEq('a refresh that fails', page.$('#toast').textContent, 'Refresh failed');
  checkEq('keeps what stands there', sensors(), all);
  checkHas('and says that it is older', banner(), 'Those shown here came before.');
  checkEq('no script errors', page.errors, []);
  page.close();
});

// ---------------------------------------------------------------------------
// Transmission Log
// ---------------------------------------------------------------------------

test('transmission log: Cancel only where a configuration is still on its way', async () => {
  const entry = (minutes, client, status, type, detail) => ({ timestamp: NOW - minutes * MINUTE, site: 'S', client, type: type || 'config', status, detail: detail || '' });
  const page = await openPage('TRANSMISSION_LOG_HTML', '/transmission-log', {
    'GET /api/transmission-log': () => ({ entries: [
      entry(1, NORTH, 'outbox'), entry(5, SOUTH, 'applied'), entry(6, SOUTH, 'outbox'), entry(9, STATION, 'cancelled'),
      entry(12, STATION, 'outbox'), entry(20, NORTH, 'outbox'), entry(30, 'dev:4', 'outbox', 'relay')] }),
  });
  const rows = () => page.$$('#logBody tr').map((r) => (r.querySelector('.tl-cancel') ? r.querySelector('.tl-cancel').dataset.uid : ''));
  checkEq('the newest one of a client without an answer', rows(), [NORTH, '', '', '', '', '', '']);
  checkEq('and Cancel All with it', shown(page, '#cancelAllBtn').length, 1);
  await page.click('.tl-cancel');
  checkEq('it names the client', page.sent('POST', '/api/config/cancel').map((r) => r.body.client), [NORTH]);
  page.close();
});

test('transmission log: every field of the list is quoted', async () => {
  const page = await openPage('TRANSMISSION_LOG_HTML', '/transmission-log', {
    'GET /api/transmission-log': () => ({ entries: [
      { timestamp: NOW, site: 'North, "Old" Lease', client: NORTH, type: 'config', status: 'failed', detail: 'line, with "quotes"' }] }),
  });
  await page.click('#exportBtn');
  checkEq('one file', page.files.map((f) => f.name), ['transmission_log.csv']);
  const lines = (await page.savedText(0)).trim().split('\n');
  checkEq('its line', lines[1], '"2026-06-15T15:00:00.000Z","North, ""Old"" Lease","' + NORTH + '","config","failed","line, with ""quotes"""');
  page.close();
});

// ---------------------------------------------------------------------------
// Configuration page
// ---------------------------------------------------------------------------

test('configuration page: what became of the configuration', async () => {
  const usual = sample.answersAt(NOW).server.reads['/api/client'](new URLSearchParams({ uid: NORTH }));
  let dispatch;
  const load = () => openPage('CONFIG_GENERATOR_HTML', '/config-generator?uid=' + encodeURIComponent(NORTH), {
    'GET /api/client': () => Object.assign({}, usual, { dispatch }),
  });
  const told = async (d) => {
    dispatch = d;
    const page = await load();
    const text = textOf(page, '#configStatus').join('');
    page.close();
    return text;
  };
  // Whether the client has answered for this very configuration is the server's word
  // (clientConfigAnswered(), tested in config_time), not a comparison of times: the answer to the
  // first try can come after the second one.
  const sent = { attempts: 5, lastDispatchEpoch: NOW - 2 * HOUR, lastAckEpoch: 0, lastAckStatus: '', answered: false, pending: false };
  const yes = { attempts: 0, answered: true };
  checkHas('confirmed', await told(Object.assign({}, sent, yes, { lastAckEpoch: NOW - HOUR, lastAckStatus: 'applied' })), 'The client confirmed this configuration on Jun 15, 9:00');
  checkHas('refused', await told(Object.assign({}, sent, yes, { lastAckEpoch: NOW - HOUR, lastAckStatus: 'failed' })), 'could not apply this configuration (Jun 15, 9:00');
  checkHas('confirmed by an answer older than the last try', await told(Object.assign({}, sent, yes, { lastAckEpoch: NOW - 3 * HOUR, lastAckStatus: 'applied' })), 'The client confirmed this configuration on Jun 15, 7:00');
  checkHas('confirmed, at a time that the server did not know', await told(Object.assign({}, sent, yes, { lastAckStatus: 'applied' })), 'The client confirmed this configuration.');
  checkHas('given up', await told(sent), 'does not send it again by itself');
  checkHas('given up, and the answer to an older one is the last there is', await told(Object.assign({}, sent, { lastAckEpoch: NOW - HOUR })), 'has not confirmed this configuration');
  checkEq('never sent: nothing to tell', await told({ attempts: 0, lastDispatchEpoch: 0, lastAckEpoch: 0, lastAckStatus: '', answered: false, pending: false }), '');

  dispatch = Object.assign({}, sent, { pending: true, attempts: 2 });
  const page = await load();
  const status = () => textOf(page, '#configStatus').join('');
  checkHas('on its way', status(), 'has not confirmed this configuration yet (sent Jun 15, 8:00');
  checkHas('and its try', status(), 'try 2 of 5');
  dispatch = Object.assign({}, sent, yes, { lastAckEpoch: NOW + 30, lastAckStatus: 'applied' });
  await page.run(61 * 1000);
  checkHas('the page looks again by itself', status(), 'The client confirmed');
  const asked = page.sent('GET', '/api/client').length;
  await page.run(10 * MINUTE * 1000);
  checkEq('and then no more', page.sent('GET', '/api/client').length, asked);
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('configuration page: a loaded configuration is saved with all that it had, and with nothing of another client', async () => {
  const stored = {
    [NORTH]: { site: 'North', deviceUid: NORTH, deviceLabel: 'A', serverFleet: 'fleet-east', clearButtonPin: 3, clearButtonActiveHigh: true,
      sensors: [{ id: 'A', number: 1, name: 'Tank A', monitorType: 'tank', sensor: 'current', loopChannel: 0 }] },
    [SOUTH]: { site: 'South', deviceUid: SOUTH, deviceLabel: 'B', clearButtonPin: -1,
      sensors: [{ id: 'A', number: 1, name: 'Tank B', monitorType: 'tank', sensor: 'current', loopChannel: 0 }] },
  };
  const page = await openPage('CONFIG_GENERATOR_HTML', '/config-generator?uid=' + encodeURIComponent(NORTH), {
    'GET /api/client': (request) => ({ config: stored[request.query.get('uid')] }),
  });
  const saved = async () => {
    await page.click('#sendConfigBtn');
    return (page.sent('POST', '/api/config').pop() || { body: {} }).body.config || {};
  };
  let cfg = await saved();
  checkEq('the clear button', [cfg.clearButtonPin, cfg.clearButtonActiveHigh], [3, true]);
  checkEq('the server fleet', cfg.serverFleet, 'fleet-east');

  page.window.loadConfig(stored[SOUTH]);
  cfg = await saved();
  checkEq('the other client', cfg.deviceLabel, 'B');
  checkEq('has no clear button', [cfg.clearButtonPin, page.$$('#inputsContainer .sensor-card').length], [-1, 0]);
  checkEq("nor the first one's fleet", cfg.serverFleet, 'tankalarm-server');
  checkEq('no script errors', page.errors, []);
  page.close();
});

// What the page saves after it has loaded `config`, and what it says of it.
async function loadedAndSaved(config) {
  const usual = sample.answersAt(NOW).server.reads['/api/client']();
  const page = await openPage('CONFIG_GENERATOR_HTML', '/config-generator?uid=' + encodeURIComponent(NORTH), {
    'GET /api/client': () => Object.assign({}, usual, { config }),
  });
  const status = textOf(page, '#configStatus').join('');
  await page.click('#sendConfigBtn');
  const sent = page.sent('POST', '/api/config').map((r) => r.body.config);
  checkEq('no script errors', page.errors, []);
  page.close();
  return { status, sent };
}
// Fields in the order of their names: the page may send them in another order than they are stored.
const inOrder = (value) => JSON.parse(JSON.stringify(value, (k, v) => (
  v && typeof v === 'object' && !Array.isArray(v) ? Object.fromEntries(Object.entries(v).sort()) : v)));

// The page adds the highest sensor number that the client ever had ("snh"), which a configuration
// that was stored by firmware up to v2.5.0 does not have.
const withMark = (config) => ({ snh: Math.max(...config.sensors.map((sensor) => sensor.number)), ...config });

test('configuration page: the client of the website pictures', async () => {
  const { config } = sample.answersAt(NOW).server.reads['/api/client']();
  const { status, sent } = await loadedAndSaved(config);
  checkHas('it has confirmed its configuration', status, 'The client confirmed this configuration on Jun 9, 10:11');
  checkEq('which the page saves as it was', inOrder(sent), inOrder([withMark(config)]));
  const marked = { ...config, snh: 7 };  // it had seven sensors, one after the other
  checkEq('with the mark that it has', inOrder((await loadedAndSaved(marked)).sent), inOrder([marked]));
});

test('configuration page: each kind of sensor is saved as it was stored', async () => {
  const { config } = sample.answersAt(NOW).server.reads['/api/client']();
  const loop = config.sensors[0];
  const { fluidType, ...noFluid } = loop;
  const { highAlarm, lowAlarm, ...noLimits } = loop;
  const other = {
    id: 'A', monitorType: 'tank', name: 'X', contents: '', number: 1, userNumber: 7, primaryPin: 0, secondaryPin: -1,
    loopChannel: -1, rpmPin: -1, hysteresis: 2, daily: true, upload: true, reportThreshold: 1.5, stuckDetection: false,
    calibrationEnabled: false, alarmsEnabled: true, alarmSms: false,
  };
  const kinds = {
    'a sensor above the liquid': { ...loop, currentLoopType: 'ultrasonic', sensorMountHeight: 120.5, sensorRangeMin: 0.3,
                                   sensorRangeMax: 10, sensorRangeUnit: 'm' },
    'loop power from an output': { ...loop, loopPowerMode: 'pwm', loopPowerPwmChannel: 3, loopPowerWarmup: 50,
                                   loopPowerSampleDelay: 1000, sensorMinVoltage: 12.5 },
    'loop power from elsewhere': { ...loop, loopPowerEnabled: false },
    'a gas pressure': { ...noFluid, monitorType: 'gas', measurementUnit: 'psi' },
    'a voltage, and a fluid by its gravity': {
      ...other, sensor: 'analog', primaryPin: 2, sensorMountHeight: 3, sensorRangeMin: 1, sensorRangeMax: 8,
      sensorRangeUnit: 'bar', analogVoltageMin: 0.5, analogVoltageMax: 4.5, fluidType: 'custom',
      fluidSpecificGravity: 0.91, highAlarm: 90.5, lowAlarm: 0 },
    'a float that alarms when it is up': {
      ...other, sensor: 'digital', primaryPin: 1, hysteresis: 0, digitalSwitchMode: 'NC', fluidType: 'water',
      digitalTrigger: 'activated', highAlarm: 1 },
    'a float that alarms when it is down': {
      ...other, sensor: 'digital', primaryPin: 1, hysteresis: 0, digitalSwitchMode: 'NO', fluidType: 'water',
      digitalTrigger: 'not_activated', lowAlarm: 0 },
    'an engine': { ...other, monitorType: 'rpm', sensor: 'rpm', primaryPin: 3, rpmPin: 3, measurementUnit: 'rpm',
                   pulsesPerRev: 4, highAlarm: 1800, lowAlarm: 600 },
    'no alarm': { ...noLimits, alarmsEnabled: false, alarmSms: false },
    'a high alarm alone': { ...noLimits, highAlarm },
    'a low alarm alone': { ...noLimits, lowAlarm },
    'relays for a time': { ...loop, relayTargetClient: SOUTH, relayMask: 5, relayTrigger: 'high', relayMode: 'momentary',
                           relayMomentaryDurations: [10, 0, 65535, 3] },
    'relays until the alarm ends': { ...loop, relayTargetClient: NORTH, relayMask: 8, relayTrigger: 'low',
                                     relayMode: 'until_clear' },
    'relays until they are reset': { ...loop, relayTargetClient: NORTH, relayMask: 15, relayTrigger: 'any',
                                     relayMode: 'manual_reset', relayMaxOnSeconds: 7200 },
  };
  for (const [name, sensor] of Object.entries(kinds)) {
    const { sent } = await loadedAndSaved({ ...config, sensors: [sensor] });
    checkEq(name, inOrder(sent.map((c) => c.sensors)), inOrder([[sensor]]));
  }
});

test("configuration page: the client's report is timed for the earlier of the email's two hours", async () => {
  // A client's report goes at an hour of UTC. The email goes an hour of UTC earlier in summer.
  const { config } = sample.answersAt(NOW).server.reads['/api/client']();
  const timed = async (dailySchedule) => {
    const page = await openPage('CONFIG_GENERATOR_HTML', '/config-generator?uid=' + encodeURIComponent(NORTH), {
      'GET /api/client': () => Object.assign(sample.answersAt(NOW).server.reads['/api/client'](), { config: { ...config, dailyReportOffsetMinutes: 120 } }),
      'GET /api/contacts': directory([], { dailySchedule }),
    });
    const words = [page.$('#dailyEmailTimeDisplay').textContent, page.$('#dailyOffsetHint').textContent];
    await page.click('#sendConfigBtn');
    const { reportHour, reportMinute, dailyReportOffsetMinutes } = page.sent('POST', '/api/config').pop().body.config;
    checkEq('no script errors', page.errors, []);
    page.close();
    return [`${reportHour}:${reportMinute} UTC`, dailyReportOffsetMinutes, ...words];
  };
  checkEq('it changes by itself', await timed({ hour: 4, minute: 0, tzOffsetMinutes: -360, dstMode: 2 }),
    ['7:0 UTC', 120, '04:00 US Central', 'Client daily telemetry will be sent at 02:00 US Central (T-2:00 before the email). ' +
     'In winter it is sent at 01:00: a client does not change its clock.']);
  checkEq('over midnight', (await timed({ hour: 2, minute: 30, tzOffsetMinutes: -360, dstMode: 2 })).pop(),
    'Client daily telemetry will be sent at 00:30 US Central (T-2:00 before the email). ' +
    'In winter it is sent at 23:30: a client does not change its clock.');
  checkEq('standard time all year', await timed({ hour: 4, minute: 0, tzOffsetMinutes: -360, dstMode: 0 }),
    ['8:0 UTC', 120, '04:00 US Central', 'Client daily telemetry will be sent at 02:00 US Central (T-2:00 before the email).']);
  checkEq('an hour ahead all year', await timed({ hour: 4, minute: 0, tzOffsetMinutes: -360, dstMode: 1 }),
    ['7:0 UTC', 120, '04:00 US Central (DST)', 'Client daily telemetry will be sent at 02:00 US Central (DST) (T-2:00 before the email).']);
});

test('configuration page: each kind of power is saved as it was stored', async () => {
  const { config } = sample.answersAt(NOW).server.reads['/api/client']();
  const noDivider = { enabled: false, pin: 0, r1Kohm: 22, r2Kohm: 47 };
  const kinds = {
    'a charge controller that is read, a battery and a panel with their labels': {
      powerSupply: 'solar_modbus_mppt', solarPowered: true, mpptEnabled: true, solarCharger: { enabled: true },
      voltageMonitor: 'rs485', vinMonitor: noDivider,
      batteryConfig: { enabled: true, batteryType: 5, batteryTypeName: 'lifepo4', nominalVoltage: 24, capacityAh: 100,
                       model: 'Sample 100' },
      solarPanel: { watts: 100, vmp: 18.5, imp: 5.41, voc: 22.1, isc: 5.8, count: 2, model: 'Sample panel' },
      solarOnlyConfig: { ...config.solarOnlyConfig, batteryFailureFallback: true, batteryFailureThreshold: 5 },
      sampleSeconds: 600, dailyReportOffsetMinutes: 90, reportHour: 9, reportMinute: 30,
    },
    'a panel without a battery': {
      powerSupply: 'solar', solarPowered: true, vinMonitor: { enabled: true, pin: 3, r1Kohm: 10, r2Kohm: 33 },
      batteryConfig: { enabled: false, batteryType: 0, batteryTypeName: 'none', nominalVoltage: 0 },
      solarOnlyConfig: { enabled: true, startupDebounceVoltage: 11.5, startupDebounceSec: 45, startupWarmupSec: 60,
                         sensorGateVoltage: 12, sunsetVoltage: 9.5, sunsetConfirmSec: 90, opportunisticReportHours: 12,
                         batteryFailureFallback: false, batteryFailureThreshold: 7 },
    },
    'the same without a voltage divider': {
      powerSupply: 'solar', solarPowered: true, voltageMonitor: 'none', vinMonitor: noDivider,
      batteryConfig: { enabled: false, batteryType: 0, batteryTypeName: 'none', nominalVoltage: 0 },
      solarOnlyConfig: { ...config.solarOnlyConfig, enabled: true, startupWarmupSec: 90 },
    },
  };
  for (const [name, power] of Object.entries(kinds)) {
    const { sent } = await loadedAndSaved({ ...config, ...power });
    checkEq(name, inOrder(sent), inOrder([withMark({ ...config, ...power })]));
  }
});

test('configuration page: an alarm with both limits off is no alarm', async () => {
  const page = await openPage('CONFIG_GENERATOR_HTML', '/config-generator?uid=' + encodeURIComponent(NORTH));
  await page.tick(page.$$('.high-alarm-enabled')[0], false);
  await page.tick(page.$$('.low-alarm-enabled')[0], false);
  await page.click('#sendConfigBtn');
  const alarms = page.sent('POST', '/api/config').map((r) => r.body.config.sensors.map((s) => (
    [s.alarmsEnabled, s.alarmSms, 'highAlarm' in s, 'lowAlarm' in s])));
  checkEq('the first sensor has none, the second keeps its own', alarms, [[[false, false, false, false], [true, true, true, true]]]);
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('configuration page: a relay control without a target is not dropped without a word', async () => {
  const page = await openPage('CONFIG_GENERATOR_HTML', '/config-generator?uid=' + encodeURIComponent(NORTH));
  await page.click('.add-relay-btn');
  await page.tick('.relay-2', true);
  await page.click('#sendConfigBtn');
  checkHas('told', page.$('#toast').textContent, 'needs a Target Client UID');
  checkEq('and not saved', page.sent('POST', '/api/config').length, 0);
  await page.type('.relay-target', SOUTH);
  await page.click('#sendConfigBtn');
  const sent = page.sent('POST', '/api/config');
  checkEq('saved with the target', sent.map((r) => [r.body.config.sensors[0].relayTargetClient, r.body.config.sensors[0].relayMask]), [[SOUTH, 2]]);
  checkEq('no script errors', page.errors, []);
  page.close();
});

// The sensors' numbers are what their history, calibration and alarms are filed under. (How the page
// gives them out, and to which client a late answer belongs: ../sensor_numbers.)
test('configuration page: a sensor keeps its number when another one is removed', async () => {
  const { config } = sample.answersAt(NOW).server.reads['/api/client']();
  const sensors = [1, 2, 3].map((number, i) => ({ ...config.sensors[0], id: 'ABC'[i], number, name: 'Tank ' + number, loopChannel: i }));
  const page = await openPage('CONFIG_GENERATOR_HTML', '/config-generator?uid=' + encodeURIComponent(NORTH), {
    'GET /api/client': () => ({ config: { ...config, sensors } }),
  });
  const headings = () => page.$$('.sensor-title').map((e) => e.textContent);
  const saved = async () => {
    await page.click('#sendConfigBtn');
    const { config: sent } = page.sent('POST', '/api/config').pop().body;
    return [sent.sensors.map((sensor) => [sensor.number, sensor.name]), sent.snh];
  };
  checkEq('the stored ones', headings(), ['Sensor #1', 'Sensor #2', 'Sensor #3']);
  await page.click(page.$$('#sensorsContainer .sensor-header .remove-btn')[1]);
  checkEq('without the second', headings(), ['Sensor #1', 'Sensor #3']);
  checkEq('it is saved so', await saved(), [[[1, 'Tank 1'], [3, 'Tank 3']], 3]);
  await page.click(page.$$('#sensorsContainer .sensor-header .remove-btn')[1]);
  await page.click('#addSensorBtn');
  checkEq('a new one gets a number that none had', headings(), ['Sensor #1', 'Sensor #4']);
  await page.type(page.$$('.tank-name')[1], 'Tank 4');
  checkEq('and is saved with it', await saved(), [[[1, 'Tank 1'], [4, 'Tank 4']], 4]);
  // What the page says of one sensor names it as its heading does.
  await page.click(page.$$('.add-relay-btn')[1]);
  await page.tick(page.$$('.relay-1')[1], true);
  await page.click('#sendConfigBtn');
  checkHas('told of', page.$('#toast').textContent, 'Sensor #4: its relay control needs a Target Client UID');
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('configuration page: the number of a removed sensor is used again only when that is confirmed', async () => {
  const { config } = sample.answersAt(NOW).server.reads['/api/client']();
  let yes = false;
  const page = await openPage('CONFIG_GENERATOR_HTML', '/config-generator?uid=' + encodeURIComponent(NORTH), {
    // An old file was loaded: in it the client still has the sensor that the server knows as removed.
    'GET /api/client': () => ({ config }),
    'POST /api/config': (request) => (request.body.reuseRetired ? { status: 200, text: 'OK' }
      : { status: 409, text: 'Sensor numbers already used: 2' }),
  }, { confirm: () => yes });
  await page.click('#sendConfigBtn');
  checkHas('it asks', page.dialogs[0] || '', 'Sensor number(s) 2 are already used on this client: by sensors that were removed');
  checkEq('no: it is not sent again', page.sent('POST', '/api/config').length, 1);
  checkEq('and says so', page.$('#toast').textContent, 'Not sent: Sensor numbers already used: 2');
  yes = true;
  await page.click('#sendConfigBtn');
  const sent = page.sent('POST', '/api/config');
  checkEq('yes: sent once more, with the answer beside the configuration',
    sent.map((r) => [r.body.reuseRetired === true, 'reuseRetired' in r.body.config]), [[false, false], [false, false], [true, false]]);
  checkHas('saved', page.$('#toast').textContent, 'Configuration saved');
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('configuration page: with every number up to 255 used, a sensor gets one of another only when that is confirmed', async () => {
  const { config } = sample.answersAt(NOW).server.reads['/api/client']();
  const sensors = [255, 255].map((number, i) => ({ ...config.sensors[0], id: 'AB'[i], number, name: 'Tank ' + i, loopChannel: i }));
  let yes = false;
  let answer = { status: 200, text: 'OK' };
  const page = await openPage('CONFIG_GENERATOR_HTML', '/config-generator?uid=' + encodeURIComponent(NORTH), {
    'GET /api/client': () => ({ config: { ...config, sensors, snh: 255 } }),
    'POST /api/config': (request) => (request.body.reuseRetired ? { status: 200, text: 'OK' } : answer),
  }, { confirm: () => yes });
  const posts = () => page.sent('POST', '/api/config').map((r) => [r.body.config.sensors.map((t) => t.number), r.body.reuseRetired === true]);
  checkHas('the second one is told of', page.$('#toast').textContent, 'sensor 2 is now #1 (an old number');
  await page.click('#sendConfigBtn');
  checkHas('it asks, whatever the server knows', page.dialogs[0] || '', 'so sensor number(s) 1 went to sensors');
  checkEq('no: nothing is sent', posts(), []);
  checkEq('and it says so', page.$('#toast').textContent, 'Not sent: sensor number(s) 1 may have been used before');
  yes = true;
  await page.click('#sendConfigBtn');
  checkEq('yes: the server takes it, as this client still has a sensor #1', posts(), [[[255, 1], false]]);
  checkHas('saved', page.$('#toast').textContent, 'Configuration saved');
  answer = { status: 409, text: 'Sensor numbers already used: 1' };
  await page.click('#sendConfigBtn');
  checkEq('the number of a removed one: confirmed already', [posts().slice(1), page.dialogs.length], [[[[255, 1], false], [[255, 1], true]], 3]);
  answer = { status: 409, text: 'Sensor numbers already used: 1, 7' };
  await page.click('#sendConfigBtn');
  checkHas('the server names another one, too: asked for', page.dialogs[4] || '', 'Sensor number(s) 1, 7 are already used on this client');
  checkEq('five questions in all', page.dialogs.length, 5);
  await page.click(page.$$('#sensorsContainer .sensor-card')[1].querySelector('.remove-btn'));
  answer = { status: 200, text: 'OK' };
  await page.click('#sendConfigBtn');
  checkEq('without that sensor there is nothing to ask', [posts().pop(), page.dialogs.length], [[[255], false], 5]);
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('configuration page: two tabs give their new sensors the same number, and the second one asks', async () => {
  const { config } = sample.answersAt(NOW).server.reads['/api/client']();
  const sensors = [1, 2, 3].map((number, i) => ({ ...config.sensors[0], id: 'ABC'[i], number, name: 'Tank ' + number, loopChannel: i }));
  let stored = { ...config, sensors, snh: 3 };
  const server = {  // it keeps what it is sent, and refuses numbers as handleConfigPost() does
    'GET /api/client': () => ({ config: stored }),
    'POST /api/config': ({ body }) => {
      const inUse = stored.sensors.map((t) => t.number).filter((number) => !(body.newNumbers || []).includes(number));
      const used = body.config.sensors.map((t) => t.number).filter((number) => number <= stored.snh && !inUse.includes(number));
      if (used.length && !body.reuseRetired) return { status: 409, text: 'Sensor numbers already used: ' + used.join(', ') };
      stored = body.config;
      return { status: 200, text: 'OK' };
    },
  };
  let yes = false;
  const tab = async (name) => {
    const page = await openPage('CONFIG_GENERATOR_HTML', '/config-generator?uid=' + encodeURIComponent(NORTH), server, { confirm: () => yes });
    await page.click('#addSensorBtn');
    await page.type(page.$$('.tank-name').pop(), name);
    return page;
  };
  const known = () => stored.sensors.map((sensor) => sensor.number + ' ' + sensor.name);
  const east = await tab('East');
  const west = await tab('West');
  await east.click('#sendConfigBtn');
  checkEq('the first one is stored', known(), ['1 Tank 1', '2 Tank 2', '3 Tank 3', '4 East']);
  checkEq('unasked', east.dialogs, []);
  await west.click('#sendConfigBtn');
  checkHas('the second one asks', west.dialogs[0] || '', 'Sensor number(s) 4 are already used on this client');
  checkEq('no: the first one\'s sensor is as it was', known(), ['1 Tank 1', '2 Tank 2', '3 Tank 3', '4 East']);
  const again = await tab('West');  // the client loaded again
  await again.click('#sendConfigBtn');
  checkEq('there it gets a number of its own', known(), ['1 Tank 1', '2 Tank 2', '3 Tank 3', '4 East', '5 West']);
  await again.type(again.$$('.tank-name').pop(), 'West 2');
  await again.click('#sendConfigBtn');
  checkEq('which is its own at the next send', [known().pop(), again.dialogs], ['5 West 2', []]);
  yes = true;
  await west.click('#sendConfigBtn');
  checkEq('yes: the form is stored as it is', known(), ['1 Tank 1', '2 Tank 2', '3 Tank 3', '4 West']);
  for (const page of [east, west, again]) {
    checkEq('no script errors', page.errors, []);
    page.close();
  }
});

test('configuration page: two tabs that repair the same configuration give out the same number, and the second one asks', async () => {
  const { config } = sample.answersAt(NOW).server.reads['/api/client']();
  const sensors = [1, 1].map((number, i) => ({ ...config.sensors[0], id: 'AB'[i], number, name: 'Tank ' + i, loopChannel: i }));
  const opened = () => openPage('CONFIG_GENERATOR_HTML', '/config-generator?uid=' + encodeURIComponent(NORTH), {
    'GET /api/client': () => ({ config: { ...config, sensors, snh: 2 } }),
    'POST /api/config': ({ body }) => ((body.newNumbers || []).includes(taken)
      ? { status: 409, text: 'Sensor numbers already used: ' + taken } : { status: 200, text: 'OK' }),
  }, { confirm: () => false });
  let taken = 0;
  const east = await opened();
  const west = await opened();
  await east.click('#sendConfigBtn');
  const [first] = east.sent('POST', '/api/config');
  checkEq('the first one is sent with its new number', [first.body.config.sensors.map((t) => t.number), first.body.newNumbers], [[1, 3], [3]]);
  taken = 3;
  await east.click('#sendConfigBtn');
  checkEq('which is its own from then on', [east.sent('POST', '/api/config').length, east.dialogs], [2, []]);
  await west.click('#sendConfigBtn');
  checkHas('the second one asks', west.dialogs[0] || '', 'Sensor number(s) 3 are already used on this client');
  checkEq('no script errors', [...east.errors, ...west.errors], []);
  east.close();
  west.close();
});

test('configuration page: a form that was filled in before its client was typed asks for the numbers that client has', async () => {
  const { config } = sample.answersAt(NOW).server.reads['/api/client']();
  const page = await openPage('CONFIG_GENERATOR_HTML', '/config-generator', {
    'GET /api/client': () => ({ config }),
    'POST /api/config': ({ body }) => ({ status: 409, text: 'Sensor numbers already used: ' + (body.newNumbers || ['none']).join(', ') }),
  }, { confirm: () => false });
  await page.type('#clientUid', NORTH);
  await page.click('#sendConfigBtn');
  checkHas('its first sensor is not the client\'s #1', page.dialogs[0] || page.$('#toast').textContent, 'Sensor number(s) 1 are already used');
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('configuration page: a sensor added right after a client was typed waits for what the server knows of it', async () => {
  const { config } = sample.answersAt(NOW).server.reads['/api/client']();
  const sensors = [1, 2, 3].map((number, i) => ({ ...config.sensors[0], id: 'ABC'[i], number, name: 'Tank ' + number, loopChannel: i }));
  let answer;
  const page = await openPage('CONFIG_GENERATOR_HTML', '/config-generator', {
    'GET /api/client': () => new Promise((done) => { answer = done; }),
  });
  const headings = () => page.$$('.sensor-title').map((e) => e.textContent);
  const button = page.$('#addSensorBtn');
  checkEq('a new page has one', headings(), ['Sensor #1']);
  await page.click(button);
  checkEq('without a client, another one at once', headings(), ['Sensor #1', 'Sensor #2']);
  await page.type('#clientUid', NORTH);
  await page.click(button);  // the click that takes the focus from the box
  checkEq('not yet', headings(), ['Sensor #1', 'Sensor #2']);
  checkEq('the button says why', [button.disabled, button.textContent], [true, 'Asking the server...']);
  await page.click(button);
  answer({ config: { ...config, sensors, snh: 5 } });
  await page.run(0);
  checkEq('one, with a number that no sensor of the client had', headings(), ['Sensor #1', 'Sensor #2', 'Sensor #6']);
  checkEq('the button is back', [button.disabled, button.textContent], [false, '+ Add Sensor']);
  checkEq('asked once', page.sent('GET', '/api/client').length, 1);
  await page.type('#clientUid', SOUTH);
  await page.click(button);
  answer({ status: 404, text: 'Not Found' });
  await page.run(0);
  checkEq('none while the server does not say', headings(), ['Sensor #1', 'Sensor #2', 'Sensor #6']);
  checkHas('told', page.$('#toast').textContent, 'Sensor not added: the server has not said');
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('configuration page: a configuration that does not come is not taken for a client without one', async () => {
  let answer = { status: 503, text: 'The stored client configurations could not be read just now. Try again in a minute.' };
  const url = '/config-generator?uid=' + encodeURIComponent(NORTH);
  let page = await openPage('CONFIG_GENERATOR_HTML', url, { 'GET /api/client': () => answer });
  checkEq('the server\'s words', page.$('#toast').textContent, 'Error loading config: ' + answer.text);
  checkEq('no sensor is made up', page.$$('.sensor-title').length, 0);
  page.close();
  answer = { status: 404, text: 'No config found for client' };
  page = await openPage('CONFIG_GENERATOR_HTML', url, { 'GET /api/client': () => answer });
  checkHas('a client without one', page.$('#toast').textContent, 'No stored configuration for ' + NORTH + ' yet.');
  checkEq('starts with a first sensor', page.$$('.sensor-title').map((e) => e.textContent), ['Sensor #1']);
  checkEq('no script errors', page.errors, []);
  page.close();
});

// ---------------------------------------------------------------------------
// Login
// ---------------------------------------------------------------------------

test('login: only to a page of this server', async () => {
  const goes = async (redirect) => {
    const page = await openPage('LOGIN_HTML', '/login?redirect=' + encodeURIComponent(redirect), {}, { storage: null });
    await page.type('#pin', '1234');
    await page.click('.login-button');
    checkEq('the PIN is sent', page.sent('POST', '/api/login').map((r) => r.body), [{ pin: '1234' }]);
    page.close();
    return page.wentTo.pop();
  };
  const home = ['/', 'http://server/'];
  const at = async (redirect) => { const to = await goes(redirect); return home.includes(to) ? '/' : to.replace('http://server', ''); };
  checkEq('a page', await at('/contacts'), '/contacts');
  checkEq('with its query', await at('/config-generator?uid=dev%3A1&a=b'), '/config-generator?uid=dev%3A1&a=b');
  checkEq('none', await at(''), '/');
  for (const other of ['https://example.com/', '//example.com/', '/\\example.com/', '\\\\example.com', '/\t/example.com', 'javascript:alert(1)', 'http:example.com//x', '/login?redirect=/login']) {
    checkEq('not to ' + JSON.stringify(other), (await goes(other)).replace(/^http:\/\/server\//, '/').replace(/^\/example\.com.*/, '/'), '/');
  }
});

// ---------------------------------------------------------------------------
// Contacts
// ---------------------------------------------------------------------------

function directory(contacts, more) {
  return () => Object.assign({
    contacts, smsAlertRecipients: contacts.map((c) => c.id), emailAlertRecipients: [], dailyReportRecipients: [], serverSmsRecipients: [],
    adminEmailRecipients: [],
    smsOptOut: [], emailOptOut: [], sites: ['North', 'South'], dailySchedule: { hour: 6, minute: 0, tzOffsetMinutes: -360, dstMode: 2 },
    alarms: [{ id: NORTH + '_1', site: 'North', label: 'Crude "A"', type: 'high' }, { id: SOUTH + '_1', site: 'South', label: 'Water', type: 'low' }],
  }, more);
}
const person = (id, name, alarms) => ({ id, name, phone: '+15555550100', email: '', alarmAssociations: alarms });

test('contacts: who gets an alarm is what the filters show', async () => {
  const page = await openPage('CONTACTS_MANAGER_HTML', '/contacts', {
    'GET /api/contacts': directory([person('c1', 'All', []), person('c2', 'Ben', [NORTH + '_1']), person('c3', 'Cam', [SOUTH + '_1'])]),
  });
  const names = () => page.$$('#contactsList .ct-name span').map((e) => e.textContent.trim());
  checkEq('all', names(), ['All', 'Ben', 'Cam']);
  checkHas('without a choice: all alarms', page.$('#contactsList').textContent, 'All alarms');
  await page.choose('#viewFilter', 'site');
  await page.choose('#siteSelect', 'North');
  checkEq('those of a site', names(), ['All', 'Ben']);
  await page.choose('#viewFilter', 'alarm');
  await page.choose('#alarmSelect', SOUTH + '_1');
  checkEq('those of an alarm', names(), ['All', 'Cam']);
  page.close();
});

test('contacts: the last alarm of a contact is asked for before it goes', async () => {
  let yes = false;
  let held = [person('c2', 'Ben', [NORTH + '_1', SOUTH + '_1'])];
  const page = await openPage('CONTACTS_MANAGER_HTML', '/contacts', {
    'GET /api/contacts': () => directory(held)(),
    'POST /api/contacts': (request) => { held = request.body.contacts; return { success: true, saved: true }; },
  }, { confirm: () => yes });
  await page.click('.remove-tag');
  checkEq('one of two goes without a question', page.dialogs.length, 0);
  checkEq('and is sent', page.sent('POST', '/api/contacts').map((r) => r.body.contacts[0].alarmAssociations), [[SOUTH + '_1']]);
  await page.click('.remove-tag');
  checkHas('the last one asks', page.dialogs[0] || '', 'gets the alarms of every sensor');
  checkEq('no: it stays', page.sent('POST', '/api/contacts').length, 1);
  yes = true;
  await page.click('.remove-tag');
  checkEq('yes: it goes', page.sent('POST', '/api/contacts').map((r) => r.body.contacts[0].alarmAssociations).pop(), []);
  page.close();
});

test('contacts: names with quotes, and a choice that is gone from the configuration', async () => {
  const gone = 'dev:9_3';
  const page = await openPage('CONTACTS_MANAGER_HTML', '/contacts', {
    'GET /api/contacts': directory([person('c"2', 'Ben "B" <x>', [NORTH + '_1', gone])]),
  });
  checkHas('the name as it is', page.$('#contactsList .ct-name').textContent, 'Ben "B" <x>');
  checkEq('its id in the button', page.$('[data-action="edit"]').dataset.contactId, 'c"2');
  checkHas('the unknown one is named', page.$('#contactsList').textContent, gone + ' (no longer set on this sensor)');
  await page.click('[data-action="edit"]');
  checkEq('both ticked in the form', page.$$('input[name="alarmAssoc"]').filter((b) => b.checked).map((b) => b.value).sort(), [NORTH + '_1', gone].sort());
  page.$('#contactForm').dispatch('submit');
  await page.run(100);
  checkEq('saving keeps both', page.sent('POST', '/api/contacts').map((r) => r.body.contacts[0].alarmAssociations.slice().sort()), [[NORTH + '_1', gone].sort()]);
  page.close();
});

test("contacts: the server's clock, and whether it changes with daylight saving time", async () => {
  let dailySchedule = { hour: 4, minute: 5, tzOffsetMinutes: -360, dstMode: 2 };
  const page = await openPage('CONTACTS_MANAGER_HTML', '/contacts', {
    'GET /api/contacts': () => directory([person('c1', 'Ann', [])], { dailySchedule })(),
    'POST /api/contacts': (request) => { ({ dailySchedule } = request.body); return { success: true, saved: true }; },
  });
  const shows = () => ['#dailyTimeInput', '#dailyTzSelect', '#dailyDstSelect'].map((id) => page.$(id).value);
  const sent = () => page.sent('POST', '/api/contacts').map((r) => r.body.dailySchedule);
  const chosen = () => page.$('#dailyDstSelect').options.find((o) => o.selected).text;
  checkEq('as the server has it', shows(), ['04:05', '-360', '2']);
  checkHas('in words', chosen(), 'by itself');
  checkEq('nothing is sent by that', sent(), []);
  await page.choose('#dailyDstSelect', '0');
  checkEq('standard time all year', sent().pop(), { hour: 4, minute: 5, tzOffsetMinutes: -360, dstMode: 0 });
  await page.type('#dailyTimeInput', '17:30');
  checkEq('which another send time leaves alone', sent().pop(), { hour: 17, minute: 30, tzOffsetMinutes: -360, dstMode: 0 });
  // Another time zone comes with what is usual there, which can be changed after it
  for (const [zone, usual] of [['-300', 2], ['-420', 2], ['-480', 2], ['-540', 2], ['-600', 0], ['0', 0], ['-360', 2]]) {
    await page.choose('#dailyTzSelect', zone);
    checkEq('zone ' + zone, sent().pop(), { hour: 17, minute: 30, tzOffsetMinutes: Number(zone), dstMode: usual });
    checkEq('... which the page shows', shows(), ['17:30', zone, String(usual)]);
  }
  await page.choose('#dailyDstSelect', '1');
  checkEq('an hour ahead all year', sent().pop(), { hour: 17, minute: 30, tzOffsetMinutes: -360, dstMode: 1 });
  checkEq('each change is sent once', sent().length, 10);
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('contacts: the setting of a server that does not name it, as firmware up to v2.5.0 does', async () => {
  const page = await openPage('CONTACTS_MANAGER_HTML', '/contacts', {
    'GET /api/contacts': directory([person('c1', 'Ann', [])], { dailySchedule: { hour: 6, minute: 0, tzOffsetMinutes: -360, dst: true } }),
  });
  checkEq('is standard time', page.$('#dailyDstSelect').value, '0');
  page.close();
});

// ---------------------------------------------------------------------------
// Server Settings
// ---------------------------------------------------------------------------

test('settings: a new server recipient sends that list alone', async () => {
  // The contacts may have changed on another page since this one was opened.
  const page = await openPage('SERVER_SETTINGS_HTML', '/server-settings', {
    'GET /api/contacts': directory([person('c1', 'Ann', []), person('c2', 'Ben', [])], { serverSmsRecipients: ['c1'] }),
  });
  await page.click('#addSmsRecipientBtn');
  checkEq('those not in the list yet', page.$('#contactSelectDropdown').options.map((o) => o.value).filter(Boolean), ['c2']);
  await page.choose('#contactSelectDropdown', 'c2');
  page.$('#contactSelectForm').dispatch('submit');
  await page.run(100);
  checkEq('what is sent', page.sent('POST', '/api/contacts').map((r) => r.body), [{ serverSmsRecipients: ['c1', 'c2'] }]);
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('settings: the fingerprint of the host that stands on the page', async () => {
  const page = await openPage('SERVER_SETTINGS_HTML', '/server-settings');
  await page.type('#ftpHost', 'ftp.example.com');
  await page.type('#ftpPort', '2121');
  await page.type('#ftpsTlsServerName', 'files.example.com');
  await page.click('#ftpsDiscoverFingerprintBtn');
  checkEq('saved or not', page.sent('POST', '/api/ftp-discover-fingerprint').map((r) => r.body), [{ host: 'ftp.example.com', port: 2121, sni: 'files.example.com' }]);
  page.close();
});

test('settings: what is too long is refused by the server, not cut by the page', async () => {
  // A field with a maxlength takes the first part of a pasted password and says nothing.
  const long = 'correct horse battery staple, and then some';
  const why = 'FTP password is too long (max 31 characters)';
  const page = await openPage('SERVER_SETTINGS_HTML', '/server-settings', {
    'POST /api/server-settings': (request) => ((request.body.server.ftp.pass || '').length > 31 ? { status: 400, text: why } : { status: 200, text: 'OK' }),
  });
  await page.type('#ftpPass', long);
  await page.type('#ftpsFingerprint', 'ab:'.repeat(31) + 'ab');
  page.$('#settingsForm').dispatch('submit');
  await page.run(100);
  const sent = page.sent('POST', '/api/server-settings').map((r) => r.body.server.ftp);
  checkEq('the whole password', sent.map((ftp) => ftp.pass), [long]);
  checkEq('and the whole fingerprint', sent.map((ftp) => ftp.ftpsFingerprint), ['AB:'.repeat(31) + 'AB']);
  checkEq('what the server says', page.$('#toast').textContent, why);
  checkEq('it stays on the page', page.$('#ftpPass').value, long);
  await page.type('#ftpPass', 'short enough');
  page.$('#settingsForm').dispatch('submit');
  await page.run(100);
  checkEq('then it is taken', page.sent('POST', '/api/server-settings').map((r) => r.body.server.ftp.pass).pop(), 'short enough');
  checkEq('and the field is empty again', page.$('#ftpPass').value, '');
  checkEq('no script errors', page.errors, []);
  page.close();
});

test('settings: the daily backup, its switch and its time of day', async () => {
  const srv = (ftp) => () => {
    const clients = sample.answersAt(NOW).server.reads['/api/clients']({ summary: '1' });
    clients.srv.ftp = Object.assign({}, clients.srv.ftp, ftp);
    return clients;
  };
  const shows = (page) => [page.$('#ftpBackupDaily').checked, page.$('#ftpBackupDailyTime').value];
  const sent = (page) => {
    const ftp = page.sent('POST', '/api/server-settings').pop().body.server.ftp;
    return [ftp.backupDaily, ftp.backupDailyHour, ftp.backupDailyMinute];
  };
  const sentOnSave = (page) => page.sent('POST', '/api/server-settings').pop().body.server.ftp.backupOnChange;
  // What the server has stands on the page, each switch for itself.
  let page = await openPage('SERVER_SETTINGS_HTML', '/server-settings', {
    'GET /api/clients': srv({ backupOnChange: false, backupDaily: true, backupDailyHour: 4, backupDailyMinute: 5 }),
  });
  checkEq('the switch and the time', shows(page), [true, '04:05']);
  checkEq('beside the other switch', page.$('#ftpBackupOnChange').checked, false);
  page.$('#settingsForm').dispatch('submit');
  await page.run(100);
  checkEq('saved as they stand', sent(page), [true, 4, 5]);
  checkEq('and the other switch as it stands', sentOnSave(page), false);
  // Another time of day, and the switch off.
  await page.type('#ftpBackupDailyTime', '23:59');
  await page.tick('#ftpBackupDaily', false);
  page.$('#settingsForm').dispatch('submit');
  await page.run(100);
  checkEq('what was set', sent(page), [false, 23, 59]);
  // A time field that someone has emptied sends no time: the server keeps the one it has.
  await page.type('#ftpBackupDailyTime', '');
  await page.tick('#ftpBackupDaily', true);
  page.$('#settingsForm').dispatch('submit');
  await page.run(100);
  const last = page.sent('POST', '/api/server-settings').pop().body.server.ftp;
  checkEq('no time of day', [last.backupDaily, 'backupDailyHour' in last, 'backupDailyMinute' in last], [true, false, false]);
  checkEq('no script errors', page.errors, []);
  page.close();

  page = await openPage('SERVER_SETTINGS_HTML', '/server-settings', {
    'GET /api/clients': srv({ backupOnChange: true, backupDaily: false, backupDailyHour: 0, backupDailyMinute: 0 }),
  });
  checkEq('off, at midnight', shows(page), [false, '00:00']);
  checkEq('beside the other switch, on', page.$('#ftpBackupOnChange').checked, true);
  page.$('#settingsForm').dispatch('submit');
  await page.run(100);
  checkEq('saved as they stand', sent(page), [false, 0, 0]);
  checkEq('and the other switch as it stands', sentOnSave(page), true);
  checkEq('no script errors', page.errors, []);
  page.close();

  // Until the server has answered, the field shows the usual time of day, 02:00, which is what a
  // save would send then.
  page = await openPage('SERVER_SETTINGS_HTML', '/server-settings', {
    'GET /api/clients': srv({ backupDaily: true, backupDailyHour: undefined, backupDailyMinute: undefined }),
  });
  checkEq('the usual time of day', shows(page), [true, '02:00']);
  checkEq('no script errors', page.errors, []);
  page.close();

  // The server's own code gives the page the three under these names. Without them the page would
  // show the switch off at 02:00, and its next save would set the server so.
  const sketch = fs.readFileSync(SKETCH, 'utf8');
  for (const line of ['ftpObj["backupDaily"] = gConfig.ftpBackupDaily;',
    'ftpObj["backupDailyHour"] = gConfig.ftpBackupDailyHour;',
    'ftpObj["backupDailyMinute"] = gConfig.ftpBackupDailyMinute;']) {
    check('/api/clients has ' + line, sketch.split(line).length === 2);
  }
});

test('settings: the update card of a server that is updated over USB', async () => {
  const status = { currentVersion: '2.3.1', buildDate: 'Dec 20 2026', dfuInProgress: false, canInstall: false, selectedTarget: 'server',
                   selectedTargetStatusText: 'TankAlarm Server v2.4.0 waits in Notehub. Install it over USB', selectedTargetInstallEnabled: false };
  const page = await openPage('SERVER_SETTINGS_HTML', '/server-settings', { 'GET /api/dfu/status': () => status, 'POST /api/dfu/check': () => status });
  checkEq('what the server says', textOf(page, '#dfuStatusText'), [status.selectedTargetStatusText]);
  checkEq('no button that installs', shown(page, '#dfuEnableBtn').length, 0);
  checkEq('nothing to choose', shown(page, '#dfuTargetSelect').length, 0);
  await page.click('#dfuCheckBtn');
  checkEq('the check asks the server', page.sent('POST', '/api/dfu/check').map((r) => r.body), [{ target: 'server' }]);
  checkEq('and can be pressed again', page.$('#dfuCheckBtn').disabled, false);
  checkEq('policies that install are off', page.$('#updatePolicy').options.filter((o) => !o.disabled).map((o) => o.value), ['0', '1']);
  page.close();
});

test('settings: the update card of a server that can install', async () => {
  const status = (ready) => ({ currentVersion: '2.3.1', dfuInProgress: false, canInstall: true, selectedTarget: 'server',
                               selectedTargetStatusText: 'TankAlarm Server v2.4.0', selectedTargetInstallEnabled: ready });
  let ready = false;
  const page = await openPage('SERVER_SETTINGS_HTML', '/server-settings', {
    'GET /api/dfu/status': () => status(ready), 'POST /api/dfu/check': () => { ready = true; return status(true); },
    'POST /api/dfu/enable': () => ({ success: true, message: 'TankAlarm Server install starting from Notehub DFU' }),
  });
  checkEq('its button', shown(page, '#dfuEnableBtn').length, 1);
  checkEq('off without an update', page.$('#dfuEnableBtn').disabled, true);
  await page.click('#dfuCheckBtn');
  checkEq('on with one', page.$('#dfuEnableBtn').disabled, false);
  await page.click('#dfuEnableBtn');
  checkEq('asked first', page.dialogs.length, 1);
  checkEq('then sent', page.sent('POST', '/api/dfu/enable').map((r) => r.body), [{ target: 'server' }]);
  checkHas('and told', page.$('#dfuStatusText').textContent, 'install starting');
  page.close();
});

test('settings: an update status that does not come is no "up to date"', async () => {
  const page = await openPage('SERVER_SETTINGS_HTML', '/server-settings', { 'GET /api/dfu/status': () => ({ status: 500, text: 'busy' }) });
  checkHas('told', page.$('#dfuStatusText').textContent, 'could not be loaded');
  page.close();
});

// ---------------------------------------------------------------------------
// Calibration
// ---------------------------------------------------------------------------

test('calibration: which current a level is paired with, and how old that is', async () => {
  // The server gives the current's own time (mt) beside that of the last message (u). A message of a
  // fault or of an unload has just come here, and brought no current: the one from before is not new.
  const note = async (sensor) => {
    const entry = Object.assign({ c: NORTH, s: 'North', n: 'Crude', k: 1, l: 112.4, st: 'currentLoop', ot: 'tank', mu: 'inches', u: NOW }, sensor);
    const page = await openPage('CALIBRATION_HTML', '/calibration', { 'GET /api/sensors': () => ({ sensors: [entry] }) });
    await page.choose('#sensorSelect', NORTH + ':1');
    const text = page.$('#sensorReadingNote').textContent;
    checkEq('no script errors', page.errors, []);
    page.close();
    return text;
  };
  const paired = 'Your level is paired with the last reading: 11.02 mA, ';
  const update = ' If the level can have changed since, press Update on the dashboard first.';
  checkEq('just read', await note({ ma: 11.02, mt: NOW - 20 }), paired + '0 min old.');
  checkEq('half an hour ago', await note({ ma: 11.02, mt: NOW - 30 * MINUTE }), paired + '30 min old.');
  checkEq('longer ago', await note({ ma: 11.02, mt: NOW - 31 * MINUTE }), paired + '31 min old.' + update);
  checkEq('hours ago', await note({ ma: 11.02, mt: NOW - 26 * HOUR }), paired + '26 h old.' + update);
  checkEq('nobody knows when', await note({ ma: 11.02 }), paired + 'taken at a time that the server does not know.' + update);
  const fault = 'The sensor reports a fault now. Your level would be paired with its last good reading (11.02 mA, ';
  checkEq('a fault', await note({ ma: 11.02, mt: NOW - 3 * HOUR, flt: 'read_fail' }), fault + '3 h old): wait until it reads again.');
  checkEq('a fault, and nobody knows', await note({ ma: 11.02, flt: 'read_fail' }),
          fault + 'taken at a time that the server does not know): wait until it reads again.');
  const none = 'The server has no 4-20 mA reading of this sensor: a calibration would not be used.';
  checkEq('no current', await note({}), none);
  checkEq('a fault and no current', await note({ flt: 'read_fail' }), none);
  checkEq('one that is no reading', await note({ ma: 22.5, mt: NOW }), none);
});

test('calibration: a reading or a reset that did not work in full is shown as a problem', async () => {
  let answer = { status: 200, text: 'Calibration entry saved' };
  const page = await openPage('CALIBRATION_HTML', '/calibration', {
    'GET /api/sensors': () => ({ sensors: [{ c: NORTH, s: 'North', n: 'Crude', k: 1, l: 112.4, st: 'currentLoop', ot: 'tank', mu: 'inches', u: NOW, ma: 11.02, mt: NOW }] }),
    'GET /api/calibration': () => ({ calibrations: [{ clientUid: NORTH, sensorIndex: 1, entryCount: 0, minSensorMa: 0, maxSensorMa: 0, minLevelInches: 0, maxLevelInches: 0 }], logs: [] }),
    'POST /api/calibration': () => answer,
    'DELETE /api/calibration': () => answer,
  });
  const toast = page.$('#toast');
  const enter = async () => {
    await page.choose('#sensorSelect', NORTH + ':1');
    await page.type('#levelFeet', '9');
    await page.click('#calibrationForm button[type="submit"]');
  };
  await enter();
  const sent = page.sent('POST', '/api/calibration').map((r) => r.body);
  checkEq('sent', [sent.length, sent[0].clientUid, sent[0].sensorIndex, sent[0].verifiedLevelInches], [1, NORTH, 1, 108]);
  checkEq('taken', toast.textContent, 'Calibration entry saved');
  checkHasNot('no problem', toast.style.background, '#dc2626');
  // Such an answer is a 200: the reading is in the log, and entered again it would be there twice.
  answer = { status: 200, text: 'Calibration entry saved, but the client could not be told: its alarms go by the calibration that it had.' };
  await enter();
  checkEq('its words', toast.textContent, answer.text);
  checkHas('as a problem', toast.style.background, '#dc2626');
  checkEq('and the form is empty for the next', page.$('#levelFeet').value, '');

  // A sensor that was reset keeps its line in the table, and with it the button for the next try.
  answer = { status: 500, text: 'Calibration reset, but the client could not be told: its alarms go by the old one. Press Reset again in a minute.' };
  await page.click('.btn-reset');
  checkEq('asked', page.sent('DELETE', '/api/calibration').map((r) => r.body), [{ clientUid: NORTH, sensorIndex: 1 }]);
  checkEq('the words of the reset', toast.textContent, answer.text);
  checkHas('as a problem too', toast.style.background, '#dc2626');
  answer = { status: 200, text: 'Calibration reset for sensor 1' };
  await page.click('.btn-reset');
  checkEq('and it is done', toast.textContent, 'Calibration reset successfully');
  checkHasNot('no problem any more', toast.style.background, '#dc2626');
  checkEq('no script errors', page.errors, []);
  page.close();
});

// ---------------------------------------------------------------------------
// Daily Report Editor
// ---------------------------------------------------------------------------

test('report editor: nothing is saved over a format that was not read', async () => {
  let down = true;
  const page = await openPage('EMAIL_FORMAT_HTML', '/email-format', {
    'GET /api/email-format': () => (down ? { status: 500, text: 'busy' } : { emailSubject: 'Mine' }),
  });
  checkHas('told', page.$('#toast').textContent, 'was not loaded');
  page.$('#formatForm').dispatch('submit');
  await page.run(100);
  checkEq('nothing sent', page.sent('POST', '/api/email-format').length, 0);
  page.close();
  down = false;
  const good = await openPage('EMAIL_FORMAT_HTML', '/email-format', {
    'GET /api/email-format': () => ({ emailSubject: 'Mine' }), 'POST /api/email-format': () => ({ success: true, saved: true }),
  });
  good.$('#formatForm').dispatch('submit');
  await good.run(100);
  checkEq('a loaded one is sent', good.sent('POST', '/api/email-format').map((r) => r.body.emailSubject), ['Mine']);
  checkEq('and told', good.$('#toast').textContent, 'Format saved');
  good.close();
});

test('report editor: a format that the server could not write is told', async () => {
  const page = await openPage('EMAIL_FORMAT_HTML', '/email-format', {
    'POST /api/email-format': () => ({ status: 500, json: { success: false, saved: false, message: 'Could not write the format to flash' } }),
  });
  page.$('#formatForm').dispatch('submit');
  await page.run(100);
  checkEq('the server\'s words', page.$('#toast').textContent, 'Could not write the format to flash');
  page.close();
});

// ---------------------------------------------------------------------------
// Serial Monitor
// ---------------------------------------------------------------------------

test('serial monitor: a cleared display stays cleared, and lines of another day say so', async () => {
  const logs = [{ timestamp: NOW - 20 * HOUR, message: 'yesterday' }, { timestamp: NOW - MINUTE, message: 'today' }];
  const page = await openPage('SERIAL_MONITOR_HTML', '/serial-monitor', { 'GET /api/serial-logs': () => ({ logs, meta: {} }) });
  const lines = () => page.$$('#serverLogs .log-entry').map((e) => e.textContent);
  checkHas('another day', lines()[0], 'Jun 14 02:00:00 PM');
  check('this day', lines()[1].startsWith('09:59:00 AM'), lines()[1]);
  await page.click('#clearServerBtn');
  checkEq('cleared', lines(), []);
  await page.run(11 * 1000);
  checkEq('still cleared after the next looks', lines(), []);
  logs.push({ timestamp: NOW + 10, message: 'new' });
  await page.run(5 * 1000);
  checkEq('a new line comes', lines().map((l) => l.slice(-3)), ['new']);
  page.close();
});

test('serial monitor: the box stays where the reader has it', async () => {
  const logs = [{ timestamp: NOW - HOUR, message: 'a' }];
  const page = await openPage('SERIAL_MONITOR_HTML', '/serial-monitor', { 'GET /api/serial-logs': () => ({ logs, meta: {} }) });
  const box = page.$('#serverLogs');
  box.clientHeight = 200;
  box.scrollHeight = 1000;
  box.scrollTop = 100;
  logs.push({ timestamp: NOW, message: 'b' });
  await page.run(5 * 1000);
  checkEq('scrolled up: it stays', box.scrollTop, 100);
  box.scrollTop = 800;
  logs.push({ timestamp: NOW + 1, message: 'c' });
  await page.run(5 * 1000);
  checkEq('at the end: it follows', box.scrollTop, 1000);
  const first = box.children[0];
  await page.run(5 * 1000);
  check('nothing new: not drawn again', box.children[0] === first);
  page.close();
});

test('serial monitor: the answer of a client shows by itself', async () => {
  let answered = false;
  const page = await openPage('SERIAL_MONITOR_HTML', '/serial-monitor', {
    'GET /api/serial-logs': (r) => (r.query.get('source') === 'server' ? { logs: [], meta: {} }
      : { logs: answered ? [{ timestamp: NOW, message: 'from the client' }] : [], meta: { awaitingLogs: !answered } }),
  });
  await page.choose('#clientSelect', NORTH);
  await page.click('#pinClientBtn');
  await page.click('[data-action="request"]');
  checkEq('asked', page.sent('POST', '/api/serial-request').map((r) => r.body), [{ client: NORTH }]);
  await page.run(5 * MINUTE * 1000);
  checkHas('waiting', page.$('[data-role="status"]').textContent, 'awaiting client response');
  answered = true;
  await page.run(31 * 1000);
  checkHas('it is there', page.$('.client-panel .log-container').textContent, 'from the client');
  checkHas('and the wait is over', page.$('[data-role="status"]').textContent, 'ready');
  const looks = page.requests.filter((r) => r.path === '/api/serial-logs' && r.query.get('source') === 'client').length;
  await page.run(5 * MINUTE * 1000);
  checkEq('no more looks', page.requests.filter((r) => r.path === '/api/serial-logs' && r.query.get('source') === 'client').length, looks);
  page.close();
});

// ---------------------------------------------------------------------------

(async () => {
  for (const { name, run } of tests) {
    current = name;
    try {
      await run();
    } catch (e) {
      check('runs to its end', false, (e && e.stack) || e);
    }
  }
  console.log('server_pages: ' + tests.length + ' tests, ' + checks + ' checks, ' + failures + ' failed');
  process.exit(failures ? 1 : 0);
})();
