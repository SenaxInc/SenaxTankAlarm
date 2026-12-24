// Host test of the viewer's contacts page as a person uses it.
//
//   node viewer_contacts_test.js [path/to/TankAlarm-112025-Viewer-BluesOpta.ino]
//
// The page is read out of the sketch and run in the server_pages suite's small_browser.js. The
// viewer behind it is a few lines here (what the sketch does is held by viewer_notes_test.cpp): it
// keeps the list, gives a new contact its id and can refuse a save.

'use strict';

const path = require('path');
const { open } = require('../server_pages/small_browser.js');

const SKETCH = path.resolve(process.argv[2] ||
  path.join(__dirname, '../../../TankAlarm-112025-Viewer-BluesOpta/TankAlarm-112025-Viewer-BluesOpta.ino'));
const NOW = 1781535600;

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

const tests = [];
const test = (name, run) => tests.push({ name, run });

const ANN = { id: 'vc_1_0', name: 'Ann', phone: '+19185550102' };
const BEN = { id: 'vc_1_1', name: 'Ben <b>', phone: '+19185550103', email: 'ben@example.org' };

// The viewer: its list, whether that is the server's (`known`), and what it answers a save instead
// of taking it (null: it takes it).
function viewer(contacts) {
  const v = { contacts, known: true, synced: NOW - 300, refuses: null, away: false, busy: false, saves: 0 };
  v.answer = (request) => {
    if (v.away) return { lost: true };
    if (request.method === 'GET') {
      if (v.busy) return { status: 503, text: 'The viewer is short of memory. Try again in a minute.' };
      return { json: { synced: v.synced, known: v.known, contacts: v.contacts } };
    }
    ++v.saves;
    if (v.refuses) return v.refuses;
    v.contacts = request.body.contacts.map((c, i) => Object.assign({ id: 'vc_2_' + i }, c));
    return { json: { success: true, queued: true, message: 'Contacts queued to server' } };
  };
  return v;
}
const openPage = (v, options) => open(SKETCH, 'VIEWER_CONTACTS_HTML',
  Object.assign({ url: '/contacts', now: NOW, answer: v.answer }, options));

const names = (page) => page.$$('.contact-name').map((e) => e.textContent);
const toast = (page) => (page.$('#toast').classList.contains('show') ? page.$('#toast').textContent : '');
async function add(page, name, phone, email) {
  await page.type('#cName', name);
  await page.type('#cPhone', phone);
  await page.type('#cEmail', email);
  await page.click('#addBtn');
}

test('the list, and when it came', async () => {
  const page = await openPage(viewer([ANN, BEN]));
  checkEq('the names as they are', names(page), ['Ann', 'Ben <b>']);
  checkEq('the details', page.$$('.contact-details').map((e) => e.textContent), ['+19185550102', '+19185550103 \u00b7 ben@example.org']);
  checkEq('its age', page.$('#syncLine').textContent, 'Last synced from server 5m ago');
  checkEq('no fault on the page', page.errors, []);
  page.close();
});

test('a new contact goes to the server and comes back with its id', async () => {
  const v = viewer([ANN]);
  const page = await openPage(v);
  await add(page, ' Cy ', '+19185550104', 'cy@example.org');
  checkEq('what is sent', page.sent('POST', '/api/contacts').map((r) => r.body.contacts),
    [[ANN, { name: 'Cy', phone: '+19185550104', email: 'cy@example.org' }]]);
  checkEq('it is listed', names(page), ['Ann', 'Cy']);
  checkEq('and told', toast(page), 'Saved \u2014 syncing to server.');
  checkEq('the fields are empty again', ['#cName', '#cPhone', '#cEmail'].map((f) => page.$(f).value), ['', '', '']);
  // The next save sends its id: without one, the server would take it for another new contact.
  await add(page, 'Di', '+19185550105', '');
  checkEq('ids in the next save', page.sent('POST', '/api/contacts')[1].body.contacts.map((c) => c.id), ['vc_1_0', 'vc_2_1', undefined]);
  page.close();
});

test('a save that is refused is told, and nothing stands there that was not saved', async () => {
  for (const [refuses, says] of [
    [{ json: { success: false, message: 'Notecard unavailable - changes not saved, try again' } }, 'Notecard unavailable - changes not saved, try again'],
    [{ status: 400, text: 'Too many contacts (max 12)' }, 'Too many contacts (max 12)'],
    [{ status: 503, text: '' }, 'The viewer answered 503'],
  ]) {
    const v = viewer([ANN]);
    v.refuses = refuses;
    const page = await openPage(v);
    await add(page, 'Cy', '+19185550104', '');
    checkEq('told', toast(page), says);
    checkEq('not listed', names(page), ['Ann']);
    checkEq('what was typed is still there', ['#cName', '#cPhone'].map((f) => page.$(f).value), ['Cy', '+19185550104']);
    v.refuses = null;
    await page.click('#addBtn');
    checkEq('the second try is saved', names(page), ['Ann', 'Cy']);
    checkEq('once', page.sent('POST', '/api/contacts')[1].body.contacts.length, 2);
    page.close();
  }

  // Removing one
  const v = viewer([ANN, BEN]);
  v.refuses = { json: { success: false, message: 'Notecard unavailable - changes not saved, try again' } };
  const page = await openPage(v);
  await page.click(page.$$('.contact-row button')[0]);
  checkEq('it is back', names(page), ['Ann', 'Ben <b>']);
  v.refuses = null;
  await page.click(page.$$('.contact-row button')[0]);
  checkEq('removed', names(page), ['Ben <b>']);
  checkEq('what is sent', page.sent('POST', '/api/contacts')[1].body.contacts, [BEN]);
  page.close();
});

test('the viewer does not answer', async () => {
  const v = viewer([ANN]);
  const page = await openPage(v);
  v.away = true;
  await add(page, 'Cy', '+19185550104', '');
  check('told', /failed/.test(toast(page)), toast(page));
  checkEq('what was typed is still there', page.$('#cName').value, 'Cy');
  page.close();
});

// A change goes out with all that the page has, and the server drops the contacts that this lacks.
test('nothing can be changed before the server\u2019s list is here', async () => {
  // The viewer has started since the last summary.
  const v = viewer([]);
  v.known = false;
  v.synced = 0;
  let asked = 0;
  const page = await openPage(v, { confirm: () => { ++asked; return true; } });
  const place = () => page.$('#contactList').textContent;
  check('told in its place', /does not have the server's newest contacts/.test(place()) && /Request Update/.test(place()), place());
  await add(page, 'Cy', '+19185550104', '');
  check('and at a try', /Request Update/.test(toast(page)), toast(page));
  checkEq('nothing sent', v.saves, 0);
  checkEq('what was typed is still there', page.$('#cName').value, 'Cy');
  checkEq('nor does it stand there', names(page), []);
  // The summary has come. The page looks every two minutes.
  Object.assign(v, { known: true, synced: NOW + 60, contacts: [ANN, BEN] });
  await page.run(121 * 1000);
  checkEq('listed', names(page), ['Ann', 'Ben <b>']);
  await page.click('#addBtn');
  checkEq('added to them', page.sent('POST', '/api/contacts').map((r) => r.body.contacts.map((c) => c.name)), [['Ann', 'Ben <b>', 'Cy']]);
  page.close();

  // It has an older list: that is shown, with the reason why it stays as it is.
  const older = viewer([ANN]);
  older.known = false;
  const shown = await openPage(older, { confirm: () => { ++asked; return true; } });
  checkEq('shown', names(shown), ['Ann']);
  check('with the reason', /newest contacts/.test(shown.$('#lockLine').textContent), shown.$('#lockLine').textContent);
  await shown.click(shown.$$('.contact-row button')[0]);
  checkEq('not removed', [names(shown), older.saves, asked], [['Ann'], 0, 0]);
  shown.close();

  // A server without contacts: the first one can be added.
  const none = viewer([]);
  const first = await openPage(none);
  checkEq('none yet', first.$('#contactList').textContent, 'No viewer contacts yet.');
  checkEq('no reason', first.$('#lockLine').textContent, '');
  await add(first, 'Cy', '+19185550104', '');
  checkEq('the first', names(first), ['Cy']);
  first.close();
});

test('nothing can be changed while the list was not loaded', async () => {
  // The answer is still on its way.
  const slow = viewer([ANN, BEN]);
  let arrive = null;
  const early = await openPage(slow, {
    answer: (request) => (arrive ? slow.answer(request) : new Promise((come) => { arrive = () => come(slow.answer(request)); })),
  });
  await add(early, 'Cy', '+19185550104', '');
  checkEq('told', toast(early), 'The contacts are not loaded yet.');
  checkEq('nothing sent', slow.saves, 0);
  arrive();
  await early.run(0);
  checkEq('listed', names(early), ['Ann', 'Ben <b>']);
  await early.click('#addBtn');
  checkEq('and added to', names(early), ['Ann', 'Ben <b>', 'Cy']);
  early.close();

  for (const fault of ['away', 'busy']) {
    // From the first
    const v = viewer([ANN, BEN]);
    v[fault] = true;
    const page = await openPage(v);
    check('told in its place', /could not be loaded/.test(page.$('#contactList').textContent), page.$('#contactList').textContent);
    v[fault] = false;
    await add(page, 'Cy', '+19185550104', '');
    check('and at a try', /could not be loaded/.test(toast(page)), toast(page));
    checkEq('nothing sent', v.saves, 0);
    await page.run(121 * 1000);
    await page.click('#addBtn');
    checkEq('loaded since', names(page), ['Ann', 'Ben <b>', 'Cy']);

    // Later: what stands there may be old by now.
    v[fault] = true;
    await page.run(121 * 1000);
    checkEq('the list stays', names(page), ['Ann', 'Ben <b>', 'Cy']);
    check('with the reason', /could not be loaded/.test(page.$('#lockLine').textContent), page.$('#lockLine').textContent);
    v[fault] = false;
    await page.click(page.$$('.contact-row button')[0]);
    checkEq('not removed', [names(page), v.saves], [['Ann', 'Ben <b>', 'Cy'], 1]);
    await page.run(121 * 1000);
    checkEq('no reason any more', page.$('#lockLine').textContent, '');
    await page.click(page.$$('.contact-row button')[0]);
    checkEq('removed', names(page), ['Ben <b>', 'Cy']);
    page.close();
  }
});

test('what cannot be saved is not sent', async () => {
  const v = viewer([ANN]);
  const page = await openPage(v);
  for (const [name, phone, email, says] of [
    ['', '+19185550104', '', 'Name is required'],
    ['Cy', '', '', 'Provide a phone number or email'],
    ['Cy', '918 555 0104', '', 'Phone must be E.164 format, e.g. +15551234567'],
    ['Cy', '', 'cy at example', 'This is no email address: cy at example'],
  ]) {
    await add(page, name, phone, email);
    checkEq(says, toast(page), says);
  }
  checkEq('nothing sent', v.saves, 0);
  // A long name and a long address are taken as they are.
  const long = { name: 'n'.repeat(60), email: 'e'.repeat(60) + '.' + 'f'.repeat(60) + '@' + 'g'.repeat(60) + '.example.org' };
  await add(page, long.name, '', long.email);
  checkEq('as they were typed', page.sent('POST', '/api/contacts')[0].body.contacts[1], { name: long.name, phone: '', email: long.email });
  page.close();

  const full = viewer(Array.from({ length: 12 }, (_, i) => ({ id: 'vc_1_' + i, name: 'N' + i, phone: '+1918555010' + (i % 10) })));
  const last = await openPage(full);
  await add(last, 'Cy', '+19185550104', '');
  checkEq('the thirteenth', toast(last), 'Maximum 12 viewer contacts');
  checkEq('not sent', full.saves, 0);
  last.close();
});

test('a message stays as long as it takes to read', async () => {
  const v = viewer([ANN]);
  const page = await openPage(v);
  v.refuses = { json: { success: false, message: 'Twenty words ' + 'word '.repeat(17) + 'end' } };
  await add(page, 'Cy', '+19185550104', '');
  await page.run(5900);
  check('six seconds for twenty words', toast(page) !== '');
  await page.run(200);
  checkEq('then it goes', toast(page), '');
  page.close();
});

test('the list is read again every two minutes, and what is being typed stays', async () => {
  const v = viewer([ANN]);
  const page = await openPage(v);
  await page.type('#cName', 'Cy');
  v.contacts = [ANN, BEN];  // the server's admin has added one
  await page.run(121 * 1000);
  checkEq('listed', names(page), ['Ann', 'Ben <b>']);
  checkEq('typed', page.$('#cName').value, 'Cy');
  page.close();
});

(async () => {
  for (const { name, run } of tests) {
    current = name;
    try {
      await run();
    } catch (e) {
      check('runs to its end', false, (e && e.stack) || e);
    }
  }
  console.log('viewer_contacts: ' + tests.length + ' tests, ' + checks + ' checks, ' + failures + ' failed');
  process.exit(failures ? 1 : 0);
})();
