'use strict';
// Host test for stable sensor numbers on the server's Config Generator page (S-T01/S1).
//
//   node generator_numbers_test.js [path/to/TankAlarm-112025-Server-BluesOpta.ino]
//
// Needs node 18 or later and no packages. Reads the CONFIG_GENERATOR_HTML raw string from the
// server sketch, runs its numbering helpers (nextSensorNumber, sensorNumbersValid,
// loadSensorNumbers, cardSensorNumber) in a vm context, runs addSensor and startCommissioning
// against a small fake DOM, runs cachedSensorHigh, the import handler, submitConfig, the loading of a
// client and the Device UID change handler against a stub fetch (including a client switch while a
// request is in flight, so a late mark never raises another client's, and Add Sensor before the
// server has answered for the client, or when it does not), and checks that the page uses the helpers
// where a sensor's number is created, sent, loaded and turned into an alarm-contact id.

const fs = require('fs');
const path = require('path');
const vm = require('vm');

const SKETCH = process.argv[2] ||
  path.resolve(__dirname, '../../../TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino');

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
  const a = JSON.stringify(actual);
  const e = JSON.stringify(expected);
  check(name, a === e, 'got ' + a + ', expected ' + e);
}

function generatorPage() {
  const text = fs.readFileSync(SKETCH, 'utf8');
  const open = 'static const char CONFIG_GENERATOR_HTML[] PROGMEM = R"HTML(';
  const s = text.indexOf(open);
  if (s < 0) throw new Error('CONFIG_GENERATOR_HTML not found');
  const e = text.indexOf(')HTML";', s);
  if (e < 0) throw new Error('CONFIG_GENERATOR_HTML not terminated');
  return text.slice(s + open.length, e).split(')HTML" R"HTML(').join('');
}

// Index just past the '}' that closes the body opening at the first '{' at or after `from`.
// Skips quoted strings, template literals and block comments. The extracted helpers use no ${}
// inside templates; the test fails loudly if that ever changes.
function bodyEnd(src, from) {
  let depth = 0;
  for (let i = src.indexOf('{', from); i < src.length; i++) {
    const c = src[i];
    if (c === '"' || c === "'" || c === '`') {
      for (i++; i < src.length && src[i] !== c; i++) {
        if (src[i] === '\\') i++;
        else if (c === '`' && src[i] === '$' && src[i + 1] === '{') throw new Error('template substitution in an extracted helper');
      }
    } else if (c === '/' && src[i + 1] === '*') {
      i = src.indexOf('*/', i + 2) + 1;
    } else if (c === '{') {
      depth++;
    } else if (c === '}') {
      depth--;
      if (depth === 0) return i + 1;
    }
  }
  throw new Error('unbalanced braces');
}

function extractFunction(page, name) {
  const marker = 'function ' + name + '(';
  const at = page.indexOf(marker);
  if (at < 0) throw new Error(name + ' not found in CONFIG_GENERATOR_HTML');
  if (page.indexOf(marker, at + 1) >= 0) throw new Error('more than one ' + name);
  return page.slice(at, bodyEnd(page, page.indexOf(')', at)));
}

// The same for an async function: the source must say "async function <name>(".
function extractAsyncFunction(page, name) {
  if (!page.includes('async function ' + name + '(')) throw new Error(name + ' is not an async function');
  return 'async ' + extractFunction(page, name);
}

// The arrow function that follows `marker` (which must occur once), e.g. an event handler.
function extractArrow(page, marker) {
  const at = page.indexOf(marker);
  if (at < 0) throw new Error(marker + ' not found in CONFIG_GENERATOR_HTML');
  if (page.indexOf(marker, at + 1) >= 0) throw new Error('more than one ' + marker);
  const start = at + marker.length;
  return page.slice(start, bodyEnd(page, page.indexOf('=>', start)));
}

const page = generatorPage();
const ctx = {};
vm.createContext(ctx);
for (const n of ['nextSensorNumber', 'sensorNumbersValid', 'loadSensorNumbers', 'cardSensorNumber']) {
  vm.runInContext(extractFunction(page, n), ctx);
}
const { nextSensorNumber, sensorNumbersValid, loadSensorNumbers, cardSensorNumber } = ctx;
// Results cross the vm boundary; compare them as plain JSON.
const load = (sensors, snh, floor) => JSON.parse(JSON.stringify(loadSensorNumbers(sensors, snh, floor)));
const card = (n) => ({ dataset: { sensorNumber: String(n) } });

// nextSensorNumber: max(numbers in use, high-water mark) + 1
checkEq('next of an empty client', nextSensorNumber([], 0), 1);
checkEq('next of [1,2,3]', nextSensorNumber([1, 2, 3], 3), 4);
checkEq('next after removing #2', nextSensorNumber([1, 3], 3), 4);
checkEq('next after removing the newest (#4)', nextSensorNumber([1, 3], 4), 5);
checkEq('next ignores an invalid high-water mark', nextSensorNumber([2], 999), 3);
checkEq('next ignores a fractional high-water mark', nextSensorNumber([2], 7.5), 3);
checkEq('next ignores card numbers of 0', nextSensorNumber([0, 0], 0), 1);
checkEq('next can pass 255 (addSensor refuses it)', nextSensorNumber([255], 0), 256);

// The page flow: add three, remove #2, add, remove the newest, add.
{
  let high = 0;
  let nums = [];
  const add = () => { const n = nextSensorNumber(nums, high); high = n; nums.push(n); return n; };
  add(); add(); add();
  checkEq('three new sensors', nums, [1, 2, 3]);
  nums = nums.filter((n) => n !== 2);
  checkEq('remove #2 and add: #3 keeps its number', (add(), nums), [1, 3, 4]);
  nums = nums.filter((n) => n !== 4);
  checkEq('remove the newest and add: its number is not reused', (add(), nums), [1, 3, 5]);
}

// sensorNumbersValid: every number an integer 1-255, no duplicates
check('valid [1,3,4]', sensorNumbersValid([1, 3, 4]));
check('valid [255]', sensorNumbersValid([255]));
check('duplicate is invalid', !sensorNumbersValid([1, 1]));
check('0 is invalid', !sensorNumbersValid([0]));
check('256 is invalid', !sensorNumbersValid([256]));
check('1.5 is invalid', !sensorNumbersValid([1.5]));
check('"1" is invalid', !sensorNumbersValid(['1']));
check('undefined is invalid', !sensorNumbersValid([undefined]));

// loadSensorNumbers: explicit numbers 1-255 first; with snh, anything else is renumbered past the
// high mark and reported; without snh (older configs), a missing or unusable number is the position
// when free (as the client runs it), and 0 or a duplicate is renumbered past the mark.
checkEq('legacy config (index+1, no snh)', load([{ number: 1 }, { number: 2 }, { number: 3 }]),
  { nums: [1, 2, 3], high: 3, repaired: [] });
checkEq('gaps and snh kept', load([{ number: 1 }, { number: 3 }, { number: 4 }], 5),
  { nums: [1, 3, 4], high: 5, repaired: [] });
checkEq('snh below the numbers in use', load([{ number: 6 }], 2), { nums: [6], high: 6, repaired: [] });
checkEq('missing number without snh is the position', load([{}, {}]), { nums: [1, 2], high: 2, repaired: [] });
checkEq('missing number without snh: position taken, so renumbered', load([{ number: 1 }, {}, { number: 2 }]),
  { nums: [1, 3, 2], high: 3, repaired: [{ position: 2, number: 3 }] });
checkEq('missing number with snh is renumbered past it', load([{ number: 1 }, {}], 5),
  { nums: [1, 6], high: 6, repaired: [{ position: 2, number: 6 }] });
checkEq('null number with snh is renumbered past it', load([{ number: null }], 3),
  { nums: [4], high: 4, repaired: [{ position: 1, number: 4 }] });
checkEq('not an object with snh is renumbered past it', load([5, { number: 1 }], 2),
  { nums: [3, 1], high: 3, repaired: [{ position: 1, number: 3 }] });
// A sensor without a number never takes an explicit number from a later sensor (it used to take
// #1 by position, push the real #1 to #6 and name the wrong sensor in the warning).
checkEq('explicit #1 kept ahead of a missing number (snh)', load([{}, { number: 1 }], 5),
  { nums: [6, 1], high: 6, repaired: [{ position: 1, number: 6 }] });
checkEq('explicit #1 kept ahead of a missing number (no snh)', load([{}, { number: 1 }]),
  { nums: [2, 1], high: 2, repaired: [{ position: 1, number: 2 }] });
checkEq('explicit #2 kept ahead of a duplicate #2', load([{ number: 3 }, { number: 3 }, { number: 2 }], 3),
  { nums: [3, 4, 2], high: 4, repaired: [{ position: 2, number: 4 }] });
checkEq('duplicate repaired', load([{ number: 2 }, { number: 2 }]),
  { nums: [2, 3], high: 3, repaired: [{ position: 2, number: 3 }] });
checkEq('default that collides is repaired', load([{ number: 2 }, {}], 4),
  { nums: [2, 5], high: 5, repaired: [{ position: 2, number: 5 }] });
checkEq('zero repaired', load([{ number: 0 }]), { nums: [1], high: 1, repaired: [{ position: 1, number: 1 }] });
// A repair never goes past 255: it takes the lowest number not on the page and says so.
checkEq('repair at 255 takes the lowest free number', load([{ number: 255 }, { number: 1 }, { number: 255 }]),
  { nums: [255, 1, 2], high: 255, repaired: [{ position: 3, number: 2, reused: true }] });
checkEq('repair when snh is 255', load([{ number: 3 }, { number: 3 }], 255),
  { nums: [3, 1], high: 255, repaired: [{ position: 2, number: 1, reused: true }] });
checkEq('repair up to 255, then reuse', load([{ number: 254 }, { number: 0 }, { number: 0 }]),
  { nums: [254, 255, 1], high: 255, repaired: [{ position: 2, number: 255 }, { position: 3, number: 1, reused: true }] });
check('repaired numbers are always sendable',
  sensorNumbersValid(load([{ number: 255 }, { number: 255 }, { number: 0 }, {}], 255).nums));
// With snh, a number that is present but unusable is renumbered past the mark and reported.
checkEq('snh 5 and number 300: renumbered past snh', load([{ number: 300 }], 5),
  { nums: [6], high: 6, repaired: [{ position: 1, number: 6 }] });
for (const bad of [1.5, '3', -1, 256, true]) {
  checkEq('snh 5 and number ' + JSON.stringify(bad) + ': renumbered past snh', load([{ number: bad }], 5),
    { nums: [6], high: 6, repaired: [{ position: 1, number: 6 }] });
}
// Without snh, the client runs a number it cannot use (is<uint8_t>() fails) as its position, so the
// page keeps the position (the sensor's history, contacts and calibration stay on it) and warns.
checkEq('number 300 without snh is reported', load([{ number: 300 }]),
  { nums: [1], high: 1, repaired: [{ position: 1, number: 1, kept: true }] });
checkEq('number 300 without snh keeps the position the client runs', load([{ number: 300 }, { number: 2 }, { number: 3 }]),
  { nums: [1, 2, 3], high: 3, repaired: [{ position: 1, number: 1, kept: true }] });
for (const bad of [-1, 1.5, '3', null, 256, true]) {
  checkEq('number ' + JSON.stringify(bad) + ' without snh keeps the position', load([{ number: 1 }, { number: bad }]),
    { nums: [1, 2], high: 2, repaired: [{ position: 2, number: 2, kept: true }] });
}
checkEq('number "2" without snh is reported, not taken as 2', load([{ number: 1 }, { number: '2' }]),
  { nums: [1, 2], high: 2, repaired: [{ position: 2, number: 2, kept: true }] });
checkEq('number 300 without snh: position taken, so renumbered', load([{ number: 300 }, { number: 1 }]),
  { nums: [2, 1], high: 2, repaired: [{ position: 1, number: 2 }] });
// 0 is a number the client does run (k=0), and a duplicate is really in use, so neither takes the
// position: both are renumbered past the mark, as before.
checkEq('zero without snh does not take the position', load([{ number: 0 }, { number: 5 }]),
  { nums: [6, 5], high: 6, repaired: [{ position: 1, number: 6 }] });
checkEq('duplicate without snh does not take the position', load([{ number: 3 }, { number: 3 }, { number: 1 }]),
  { nums: [3, 4, 1], high: 4, repaired: [{ position: 2, number: 4 }] });
checkEq('warnings are listed in page order', load([{ number: 0 }, { number: 300 }]),
  { nums: [3, 2], high: 3, repaired: [{ position: 1, number: 3 }, { position: 2, number: 2, kept: true }] });
checkEq('snh 0 counts as present', load([{}], 0), { nums: [1], high: 1, repaired: [{ position: 1, number: 1 }] });
checkEq('no sensors keep snh', load(undefined, 4), { nums: [], high: 4, repaired: [] });
checkEq('invalid snh ignored', load([{ number: 1 }], 'x'), { nums: [1], high: 1, repaired: [] });

// The floor (the mark the server holds for the client) raises the high mark, so a sensor added
// or repaired after loading an older file never reuses a number the server has already used.
checkEq('floor above the file: kept numbers, high mark raised', load([{ number: 1 }, { number: 2 }], undefined, 5),
  { nums: [1, 2], high: 5, repaired: [] });
checkEq('floor above the file: next number passes it', nextSensorNumber([1, 2], load([{ number: 1 }, { number: 2 }], undefined, 5).high), 6);
checkEq('floor above snh: a repair lands past the floor', load([{ number: 1 }, { number: 0 }], 2, 5),
  { nums: [1, 6], high: 6, repaired: [{ position: 2, number: 6 }] });
checkEq('floor above snh: a duplicate lands past the floor', load([{ number: 2 }, { number: 2 }], 2, 5),
  { nums: [2, 6], high: 6, repaired: [{ position: 2, number: 6 }] });
// hasSnh still comes from the file: without snh the position rule is unchanged under a floor.
checkEq('no snh under a floor: missing and unusable numbers keep the position', load([{}, { number: 'x' }], undefined, 5),
  { nums: [1, 2], high: 5, repaired: [{ position: 2, number: 2, kept: true }] });
checkEq('no snh under a floor: missing numbers are the positions', load([{}, {}], undefined, 5),
  { nums: [1, 2], high: 5, repaired: [] });
checkEq('no snh under a floor: 0 lands past the floor', load([{ number: 0 }, { number: 1 }], undefined, 5),
  { nums: [6, 1], high: 6, repaired: [{ position: 1, number: 6 }] });
checkEq('no snh under a floor: a taken position lands past the floor', load([{ number: 1 }, {}, { number: 2 }], undefined, 5),
  { nums: [1, 6, 2], high: 6, repaired: [{ position: 2, number: 6 }] });
checkEq('floor below snh never lowers it', load([{ number: 1 }], 7, 5), { nums: [1], high: 7, repaired: [] });
checkEq('floor below the numbers in use never lowers it', load([{ number: 9 }], undefined, 5), { nums: [9], high: 9, repaired: [] });
checkEq('floor with no sensors', load(undefined, undefined, 5), { nums: [], high: 5, repaired: [] });
checkEq('floor 255: a repair reuses the lowest free number', load([{ number: 3 }, { number: 3 }], undefined, 255),
  { nums: [3, 1], high: 255, repaired: [{ position: 2, number: 1, reused: true }] });
for (const bad of [0, -1, 256, 5.5, '5', null, undefined, true]) {
  checkEq('floor ' + JSON.stringify(bad) + ' ignored', load([{ number: 1 }, { number: 2 }], undefined, bad),
    { nums: [1, 2], high: 2, repaired: [] });
}

// cardSensorNumber: the number stored on the card, 0 when there is none
checkEq('card number', cardSensorNumber(card(7)), 7);
checkEq('card number 0', cardSensorNumber(card(0)), 0);
checkEq('card number 256', cardSensorNumber(card(256)), 0);
checkEq('card without a number', cardSensorNumber({ dataset: {} }), 0);
checkEq('no card', cardSensorNumber(null), 0);

// The server's words for a client that it holds no configuration of (handleClientConfigGet()), and
// answers that say nothing of the client's numbers: a 404 that is not about the client (a browser can
// read one that the server gave to a connection without a request), a busy server, a cut-off answer.
const NO_CONFIG = 'No config found for client';
const NOT_SAID = [[404, 'Not Found'], [404, ''], [503, 'The stored client configurations could not be read just now. Try again in a minute.'],
  [500, ''], [200, '{"config":']];
const NOT_ADDED = { msg: 'Sensor not added: the server has not said which sensor numbers this client has used. Press Add Sensor again.', kind: true };

// startCommissioning: a client with no stored config starts at #1, even when the page still holds
// another client's cards as a template. Runs the page's addSensor and startCommissioning against a
// fake DOM; addSensorCard, showToast and renderMsgContacts are stubs.
let flowTests = null;
{
  let cards = [];
  let nextId = 0;
  const rendered = [];
  const fakeCard = (num, msgOpen) => {
    const title = { textContent: 'Sensor #' + num };
    return {
      id: 'sensor-' + nextId++,
      dataset: { sensorNumber: String(num) },
      querySelector(sel) {
        if (sel === '.sensor-title') return title;
        if (sel === '.msg-section.visible') return msgOpen ? {} : null;
        return null;
      },
    };
  };
  const container = {
    querySelectorAll(sel) {
      if (sel !== '.sensor-card') throw new Error('unexpected container query ' + sel);
      return cards.slice();
    },
  };
  const addSensorBtn = { disabled: false, textContent: '+ Add Sensor' };
  Object.assign(ctx, {
    CLIENT_MAX_MONITORS: 8,
    els: { clientUid: { value: 'dev:A' } },
    document: {
      getElementById: (id) => ({ sensorsContainer: container, addSensorBtn }[id] || null),
      querySelectorAll(sel) {
        if (sel !== '#sensorsContainer .sensor-card') throw new Error('unexpected query ' + sel);
        return cards.slice();
      },
      querySelector(sel) { return this.querySelectorAll(sel)[0] || null; },
    },
    fetch: () => { throw new Error('the page asks the server'); },
    showToast: () => {},
    renderMsgContacts: (id) => rendered.push(id),
    addSensorCard: (num) => cards.push(fakeCard(num, false)),
  });
  for (const declared of ['let sensorNumberHigh=0;', "let sensorHighUid='';", 'let sensorHighAsk=null;', 'let formLoads=0;',
    'let reusedNumbers=[];', 'let givenNumbers=[];', "const noConfigWords='No config found for client';"]) {
    check('the page has ' + declared, page.split(declared).length === 2);
    vm.runInContext(declared, ctx);
  }
  for (const n of ['startCommissioning', 'currentClientUid', 'raiseSensorHighFor', 'takeSensorHigh']) {
    vm.runInContext(extractFunction(page, n), ctx);
  }
  for (const n of ['cachedSensorHigh', 'addSensor']) vm.runInContext(extractAsyncFunction(page, n), ctx);
  const high = () => vm.runInContext('sensorNumberHigh', ctx);
  const nums = () => cards.map(cardSensorNumber);

  // Client A is loaded: #1, #3 (contact list open), #4, and it once used #6.
  cards = [fakeCard(1, false), fakeCard(3, true), fakeCard(4, false)];
  vm.runInContext('sensorNumberHigh=6;', ctx);
  ctx.startCommissioning('dev:B');
  checkEq('commissioning renumbers template cards from 1', nums(), [1, 2, 3]);
  checkEq('commissioning retitles template cards', cards.map((c) => c.querySelector('.sensor-title').textContent),
    ['Sensor #1', 'Sensor #2', 'Sensor #3']);
  checkEq('commissioning resets the high-water mark', high(), 3);
  checkEq('commissioning sets the new client', ctx.els.clientUid.value, 'dev:B');
  checkEq('commissioning redraws the open contact list', rendered, [1]);
  ctx.addSensor();  // at once: a client without a configuration has no numbers to ask for
  checkEq('a sensor added after commissioning is next', nums(), [1, 2, 3, 4]);

  // Every card removed, then a client with no stored config: its first sensor is #1.
  cards = [];
  ctx.startCommissioning('dev:C');
  checkEq('commissioning an empty page starts at #1', nums(), [1]);
  checkEq('high-water mark after commissioning an empty page', high(), 1);

  // The page learns the server's mark (P323 review): importing a file and sending a config both
  // read GET /api/client, so Add Sensor never reuses a number the server has already used. Runs the
  // page's cachedSensorHigh, the import handler, submitConfig, the loading of a client and the Device
  // UID change handler against a stub fetch. loadConfig is a stub that runs the loader's numbering
  // statements.
  const toasts = [];
  let stored = {};        // uid -> GET /api/client reply body; a missing uid is a 404
  let getFails = false;   // GET /api/client throws (server unreachable)
  let getAnswer = null;   // [status, text] of every GET, in place of what is stored
  let getHeld = null;     // what the next GET waits for before it is answered
  let postStatus = 200;
  let postText = 'OK';
  let onGet = null;       // runs while a GET is in flight
  let onPost = null;      // runs while a POST is in flight
  let postReply = null;   // (body) => [status, text], in place of postStatus and postText
  let confirmAnswer = false;
  const confirms = [];
  const gets = [];
  const posts = [];
  ctx.showToast = (msg, kind) => toasts.push({ msg: String(msg), kind });
  ctx.confirm = (msg) => { confirms.push(String(msg)); return confirmAnswer; };
  ctx.fetch = async (url, opts) => {
    if (url === '/api/config') {
      const body = JSON.parse(opts.body);
      posts.push(body);
      if (onPost) { const f = onPost; onPost = null; f(); }
      const [status, text] = postReply ? postReply(body) : [postStatus, postText];
      return { status, statusText: '', text: async () => text };
    }
    const prefix = '/api/client?uid=';
    if (!url.startsWith(prefix)) throw new Error('unexpected fetch ' + url);
    gets.push(url);
    if (onGet) { const f = onGet; onGet = null; f(); }
    const uid = decodeURIComponent(url.slice(prefix.length));
    const [status, text] = getAnswer || (uid in stored ? [200, JSON.stringify(stored[uid])] : [404, NO_CONFIG]);
    const lost = getFails;
    const held = getHeld;
    getHeld = null;
    if (held) await held;
    if (lost) throw new Error('network down');
    return { ok: status === 200, status, text: async () => text, json: async () => JSON.parse(text) };
  };
  // Holds the answer to the next GET until the function that it gives is called.
  const holdGet = () => { let go; getHeld = new Promise((done) => { go = done; }); return go; };
  const pause = () => new Promise((done) => setImmediate(done));
  ctx.__nums = nums;
  ctx.__setCards = (list) => { cards = list.map((n) => fakeCard(n, false)); };
  ctx.retryBtn = { style: {} };
  ctx.syncBtn = { style: {} };
  // The line that says what became of the configuration (server_pages holds what it shows): which
  // client it was asked for.
  const dispatchLines = [];
  ctx.dispatchUid = '';
  ctx.refreshDispatch = () => { dispatchLines.push(ctx.dispatchUid); };
  ctx.closeSelectClientModal = () => {};
  ctx.showDispatch = () => {};
  vm.runInContext(extractAsyncFunction(page, 'submitConfig'), ctx);
  // The loader's Device UID and numbering, as window.loadConfig runs them (pinned below); null
  // throws like the page. What it notes of the numbers that it gave out is the page's own text.
  const notes = page.match(/reusedNumbers=loadedNumbers\.[^;]*;givenNumbers=[^;]*;/);
  if (!notes) throw new Error('the loader notes neither reused nor given numbers');
  vm.runInContext('var loadConfig=function(c,floor){if(c===null)throw new TypeError("null config");' +
    "if(els.clientUid)els.clientUid.value=c.deviceUid||'';" +
    'const loadedNumbers=loadSensorNumbers(c.sensors,c.snh,floor);' +
    "sensorNumberHigh=loadedNumbers.high;sensorHighUid='';formLoads++;" +
    notes[0] +
    '__setCards(loadedNumbers.nums);};', ctx);
  // collectConfig's number handling: each card's number, snh = max(mark, numbers in use).
  vm.runInContext('var collectConfig=function(){const ns=__nums();return {sensors:ns.map(n=>({number:n})),' +
    'snh:Math.max(sensorNumberHigh,...ns)};};', ctx);
  const onload = vm.runInContext('(' + extractArrow(page, 'const r=new FileReader();r.onload=') + ')', ctx);
  const onUidChange = vm.runInContext('(' + extractArrow(page, "if(els.clientUid)els.clientUid.addEventListener('change',") + ')', ctx);
  const loadClient = vm.runInContext('(' + extractArrow(page, 'window.fetchClientConfig=') + ')', ctx);
  const setHigh = (n) => vm.runInContext('sensorNumberHigh=' + n + ';', ctx);
  const setHighUid = (uid) => vm.runInContext('sensorHighUid=' + JSON.stringify(uid) + ';sensorHighAsk=null;', ctx);
  const highUid = () => vm.runInContext('sensorHighUid', ctx);
  const importFile = (text) => onload({ target: { result: text } });
  const submit = () => ctx.submitConfig({ preventDefault() {} });
  const reset = () => {
    stored = {}; getFails = false; getAnswer = null; getHeld = null;
    postStatus = 200; postText = 'OK'; onGet = null; onPost = null;
    postReply = null; confirmAnswer = false; confirms.length = 0;
    gets.length = 0; posts.length = 0; toasts.length = 0; dispatchLines.length = 0;
    cards = []; setHigh(0); setHighUid(''); ctx.els.clientUid.value = 'dev:A';
    vm.runInContext('reusedNumbers=[];givenNumbers=[];', ctx);
  };
  // Client dev:A once used #1, #2, #4 and #5; #3 and #5 were removed (the server's mark is 5).
  const clientA = { config: { snh: 5, sensors: [{ number: 1 }, { number: 2 }, { number: 4 }] } };

  flowTests = async () => {
    // cachedSensorHigh
    reset();
    stored = { 'dev:A': clientA };
    checkEq('cached mark is the stored snh', await ctx.cachedSensorHigh('dev:A'), 5);
    checkEq('cached mark reads the client by its encoded UID', gets, ['/api/client?uid=dev%3AA']);
    stored = { 'dev:A': { config: { snh: 3, sensors: [{ number: 7 }, 'x', null] } } };
    checkEq('cached mark is the highest stored number above snh', await ctx.cachedSensorHigh('dev:A'), 7);
    stored = { 'dev:A': { config: { sensors: [{ number: 255 }] } } };
    checkEq('cached mark at 255', await ctx.cachedSensorHigh('dev:A'), 255);
    stored = { 'dev:A': { config: { snh: 999, sensors: 'x' } } };
    checkEq('cached mark ignores a bad stored config', await ctx.cachedSensorHigh('dev:A'), 0);
    stored = { 'dev:A': {} };
    checkEq('cached mark without a stored config', await ctx.cachedSensorHigh('dev:A'), 0);
    stored = {};
    checkEq('cached mark of a client without a configuration', await ctx.cachedSensorHigh('dev:A'), 0);
    // The server has not said: that is not "none".
    for (const [status, text] of NOT_SAID) {
      getAnswer = [status, text];
      checkEq('cached mark on ' + status + ' ' + JSON.stringify(text), await ctx.cachedSensorHigh('dev:A'), -1);
    }
    getAnswer = null;
    getFails = true;
    checkEq('cached mark when the server cannot be reached', await ctx.cachedSensorHigh('dev:A'), -1);
    getFails = false;
    gets.length = 0;
    checkEq('cached mark without a UID', await ctx.cachedSensorHigh(''), 0);
    checkEq('no request without a UID', gets, []);

    // Import an older file (no snh) of client A, then Add Sensor: #6, not #3 or #5.
    reset();
    stored = { 'dev:A': clientA };
    await importFile(JSON.stringify({ deviceUid: ' dev:A ', sensors: [{ number: 1 }, { number: 2 }] }));
    checkEq('import reads the file client\'s mark', gets, ['/api/client?uid=dev%3AA']);
    checkEq('import keeps the file\'s numbers', nums(), [1, 2]);
    checkEq('import raises the mark to the server\'s', high(), 5);
    ctx.addSensor();
    checkEq('import then Add Sensor passes the server\'s mark, without another question', [nums(), gets.length], [[1, 2, 6], 1]);

    // A repair made while loading also lands past the server's mark.
    reset();
    stored = { 'dev:A': clientA };
    await importFile(JSON.stringify({ deviceUid: 'dev:A', snh: 2, sensors: [{ number: 1 }, { number: 0 }] }));
    checkEq('import repairs past the server\'s mark', nums(), [1, 6]);

    // A file whose mark is above the server's keeps its own.
    reset();
    stored = { 'dev:A': clientA };
    await importFile(JSON.stringify({ deviceUid: 'dev:A', snh: 7, sensors: [{ number: 1 }] }));
    checkEq('import never lowers the file\'s mark', high(), 7);

    // A client without a configuration and a file without a UID: numbered from the file alone.
    for (const [label, file, questions] of [
      ['no configuration', { deviceUid: 'dev:new', sensors: [{ number: 1 }, { number: 2 }] }, 1],
      ['no UID in the file', { sensors: [{ number: 1 }, { number: 2 }] }, 0],
    ]) {
      reset();
      stored = { 'dev:A': clientA };
      await importFile(JSON.stringify(file));
      ctx.addSensor();
      checkEq('import, ' + label + ': numbered from the file', [nums(), high(), gets.length, toasts], [[1, 2, 3], 3, questions, []]);
    }
    // While the server has not said, the file is shown with the numbers that it has. One whose sensors
    // need new numbers is not: they could be some that the client has used.
    for (const [status, text] of NOT_SAID.concat([[0, 'unreachable']])) {
      const label = 'import, the server answers ' + status + ' ' + JSON.stringify(text);
      reset();
      stored = { 'dev:A': clientA };
      setHigh(5);
      setHighUid('dev:A');  // A was loaded before: its mark goes with the form that the file replaces
      if (status) getAnswer = [status, text]; else getFails = true;
      await importFile(JSON.stringify({ deviceUid: 'dev:A', sensors: [{ number: 1 }, { number: 2 }] }));
      checkEq(label + ': the file\'s numbers', [nums(), high(), highUid(), toasts], [[1, 2], 2, '', []]);
      await ctx.addSensor();
      checkEq(label + ': no new one', [nums(), toasts], [[1, 2], [NOT_ADDED]]);
      toasts.length = 0;
      ctx.els.clientUid.value = 'dev:B';
      ctx.__setCards([4]);
      setHigh(4);
      setHighUid('dev:B');
      await importFile(JSON.stringify({ deviceUid: 'dev:A', snh: 2, sensors: [{ number: 1 }, { number: 0 }] }));
      checkEq(label + ', which the file needs: the page stays as it is', [ctx.els.clientUid.value, nums(), high(), highUid()],
        ['dev:B', [4], 4, 'dev:B']);
      checkEq(label + ', which the file needs: told', toasts, [{ msg: 'Not loaded: some sensors in this file need a new number, ' +
        'and the server has not said which numbers this client has used. Import the file again in a moment.', kind: true }]);
      getAnswer = null;
      getFails = false;
      await importFile(JSON.stringify({ deviceUid: 'dev:A', snh: 2, sensors: [{ number: 1 }, { number: 0 }] }));
      checkEq(label + ', then the mark: loaded', [ctx.els.clientUid.value, nums(), highUid()], ['dev:A', [1, 6], 'dev:A']);
    }
    reset();
    stored = { 'dev:A': clientA };
    await importFile(JSON.stringify({ deviceUid: 'dev:A', sensors: [{ number: 1 }, { number: 2 }] }).replace('{', '{,'));
    checkEq('import of invalid JSON', [toasts.map((t) => t.msg), gets.length, nums()], [['Invalid JSON'], 0, []]);
    reset();
    await importFile('null');
    checkEq('import of null', [toasts.map((t) => t.msg), gets.length], [['Invalid JSON'], 0]);

    // Send a config loaded while the server was unreachable, then Add Sensor: #6.
    for (const [status, text] of [[200, 'OK'], [200, 'WARNING: saved, but ...'], [202, 'Config saved locally']]) {
      reset();
      stored = { 'dev:A': clientA };
      getFails = true;
      await importFile(JSON.stringify({ deviceUid: 'dev:A', sensors: [{ number: 1 }, { number: 2 }] }));
      checkEq('submit ' + status + ' ' + text.slice(0, 7) + ': starts from the file\'s mark', high(), 2);
      getFails = false;
      postStatus = status;
      postText = text;
      gets.length = 0;
      await submit();
      checkEq('submit ' + status + ' ' + text.slice(0, 7) + ': sends to the client', [posts.length, posts[0] && posts[0].client], [1, 'dev:A']);
      checkEq('submit ' + status + ' ' + text.slice(0, 7) + ': reads the server\'s mark', gets, ['/api/client?uid=dev%3AA']);
      checkEq('submit ' + status + ' ' + text.slice(0, 7) + ': raises the mark', high(), 5);
      checkEq('submit ' + status + ' ' + text.slice(0, 7) + ': the line below the buttons is this client\'s', dispatchLines, ['dev:A']);
      ctx.addSensor();
      checkEq('submit ' + status + ' ' + text.slice(0, 7) + ' then Add Sensor passes the server\'s mark, without another question',
        [nums(), gets.length], [[1, 2, 6], 1]);
    }
    // A refused send leaves the mark and makes no extra request.
    reset();
    stored = { 'dev:A': clientA };
    ctx.__setCards([1, 2]);
    setHigh(2);
    postStatus = 400;
    postText = 'Sensor numbers must be unique';
    await submit();
    checkEq('refused submit leaves the mark', [high(), gets.length, dispatchLines.length], [2, 0, 0]);
    // No mark after a good send: the sent one stays, and the next Add Sensor asks. A server that has
    // just taken the configuration has one, so "none" is no answer either.
    for (const [label, setup] of [['no configuration', () => { stored = {}; }], ['server unreachable', () => { getFails = true; }],
      ['503', () => { getAnswer = [503, 'busy']; }]]) {
      reset();
      stored = { 'dev:A': clientA };
      ctx.__setCards([1, 2]);
      setHigh(3);
      setup();
      await submit();
      checkEq('submit, ' + label + ': mark unchanged', [high(), highUid()], [3, '']);
      stored = { 'dev:A': clientA };
      getFails = false;
      getAnswer = null;
      await ctx.addSensor();
      checkEq('submit, ' + label + ', then Add Sensor asks', [nums(), gets.length], [[1, 2, 6], 2]);
    }
    // The page had the mark before: it keeps it.
    reset();
    ctx.__setCards([1, 2]);
    setHigh(3);
    setHighUid('dev:A');
    getFails = true;
    await submit();
    checkEq('submit for a client whose mark the page has, server unreachable after it', [high(), highUid()], [3, 'dev:A']);
    // The send never lowers the mark, even when Add Sensor runs while the GET is in flight.
    reset();
    stored = { 'dev:A': clientA };
    ctx.__setCards([1, 2]);
    setHigh(7);
    await submit();
    checkEq('submit never lowers the mark', high(), 7);
    reset();
    stored = { 'dev:A': { config: { snh: 2, sensors: [{ number: 1 }, { number: 2 }] } } };
    ctx.__setCards([1, 2]);
    setHigh(2);
    setHighUid('dev:A');
    onGet = () => ctx.addSensor();
    await submit();
    checkEq('Add Sensor during the send keeps its number', [nums(), high()], [[1, 2, 3], 3]);

    // A Device UID typed in raises the mark to that client's; never lowers it.
    reset();
    stored = { 'dev:A': clientA };
    ctx.__setCards([1, 2]);
    setHigh(2);
    ctx.els.clientUid.value = ' dev:A ';
    await onUidChange();
    checkEq('typed UID raises the mark', [gets, high()], [['/api/client?uid=dev%3AA'], 5]);
    setHigh(7);
    await onUidChange();
    checkEq('typed UID never lowers the mark', high(), 7);
    reset();
    ctx.__setCards([1, 2]);
    setHigh(2);
    ctx.els.clientUid.value = 'dev:new';
    await onUidChange();
    checkEq('typed UID of a new client leaves the mark', [high(), highUid()], [2, 'dev:new']);
    ctx.els.clientUid.value = ' ';
    gets.length = 0;
    await onUidChange();
    checkEq('an emptied Device UID box asks nothing', [gets, high(), highUid()], [[], 2, 'dev:new']);

    // Copilot 5048666409: a sensor is numbered only once the server has said which numbers the client
    // in the Device UID box has used. The click on Add Sensor that ends the typing of a UID comes
    // while the question that the typing asked is still on its way. The page's own cards do not show
    // A's #3: a new sensor with that number would take over its history, contacts and calibration, and
    // the server would not ask, as #3 is in use and not retired.
    const clientA3 = { config: { deviceUid: 'dev:A', snh: 5, sensors: [{ number: 1 }, { number: 2 }, { number: 3 }] } };
    const button = () => [addSensorBtn.disabled, addSensorBtn.textContent];
    const typedOverTwoCards = () => {
      reset();
      stored = { 'dev:A': clientA3 };
      ctx.__setCards([1, 2]);
      setHigh(2);
    };
    {
      typedOverTwoCards();
      const answer = holdGet();
      const typed = onUidChange();
      const added = ctx.addSensor();
      await pause();
      checkEq('Add Sensor before the answer: no sensor yet', nums(), [1, 2]);
      checkEq('Add Sensor before the answer: the button says why', button(), [true, 'Asking the server...']);
      answer();
      await Promise.all([typed, added]);
      checkEq('Add Sensor before the answer: then a number that A never had', [nums(), high()], [[1, 2, 6], 6]);
      checkEq('Add Sensor before the answer: the button is back', button(), [false, '+ Add Sensor']);
      checkEq('Add Sensor before the answer: one question for both, and nothing told', [gets.length, toasts], [1, []]);
      ctx.addSensor();
      checkEq('the next Add Sensor asks nothing', [nums(), gets.length], [[1, 2, 6, 7], 1]);
    }
    // The server does not say: no sensor, and the next click asks again.
    for (const [status, text] of NOT_SAID.concat([[0, 'unreachable']])) {
      const label = 'Add Sensor, the server answers ' + status + ' ' + JSON.stringify(text);
      typedOverTwoCards();
      if (status) getAnswer = [status, text]; else getFails = true;
      await onUidChange();
      await ctx.addSensor();
      checkEq(label + ': no sensor', [nums(), high(), highUid()], [[1, 2], 2, '']);
      checkEq(label + ': told, and the button is back', [toasts, button()], [[NOT_ADDED], [false, '+ Add Sensor']]);
      getAnswer = null;
      getFails = false;
      await ctx.addSensor();
      checkEq(label + ', then the mark', [nums(), toasts.length], [[1, 2, 6], 1]);
    }
    // A client that the server holds no configuration of: numbered from the cards.
    typedOverTwoCards();
    stored = {};
    await ctx.addSensor();
    checkEq('Add Sensor for a new client', [nums(), gets.length, toasts], [[1, 2, 3], 1, []]);
    // Without a Device UID there is nothing to ask for.
    typedOverTwoCards();
    ctx.els.clientUid.value = ' ';
    ctx.addSensor();
    checkEq('Add Sensor without a Device UID', [nums(), gets.length], [[1, 2, 3], 0]);
    // Another UID is typed while the click waits: A's answer does not number B's sensor.
    {
      typedOverTwoCards();
      stored['dev:B'] = { config: { snh: 9, sensors: [{ number: 1 }] } };
      const answer = holdGet();
      const added = ctx.addSensor();
      ctx.els.clientUid.value = 'dev:B';
      answer();
      await added;
      checkEq('Add Sensor, another UID typed meanwhile: no sensor', [nums(), high(), highUid(), toasts], [[1, 2], 2, '', [NOT_ADDED]]);
      await ctx.addSensor();
      checkEq('Add Sensor again: past that client\'s mark', [nums(), gets[1]], [[1, 2, 10], '/api/client?uid=dev%3AB']);
    }
    // A typed, then B, then A's answer: it ends A's question only, and B's is the one that counts.
    {
      typedOverTwoCards();
      stored['dev:B'] = { config: { snh: 9, sensors: [{ number: 1 }] } };
      const answerA = holdGet();
      const typedA = onUidChange();
      ctx.els.clientUid.value = 'dev:B';
      const answerB = holdGet();
      const typedB = onUidChange();
      checkEq('B typed before A\'s answer: B is asked for at once', gets, ['/api/client?uid=dev%3AA', '/api/client?uid=dev%3AB']);
      answerA();
      await typedA;
      const added = ctx.addSensor();
      await pause();
      checkEq('A\'s answer after B was typed: Add Sensor waits for B\'s', [nums(), gets.length], [[1, 2], 2]);
      answerB();
      await Promise.all([typedB, added]);
      checkEq('A\'s answer after B was typed: then B\'s mark', [nums(), highUid()], [[1, 2, 10], 'dev:B']);
    }
    // Another form takes the page while the click waits: nothing is added to that one.
    for (const [label, replace, want] of [
      ['A is loaded', () => loadClient('dev:A'), ['dev:A', [1, 2, 3], 5]],
      ['a file of A is imported', () => importFile(JSON.stringify({ deviceUid: 'dev:A', sensors: [{ number: 4 }] })), ['dev:A', [4], 5]],
      ['a new client is started', () => ctx.startCommissioning('dev:C'), ['dev:C', [1, 2], 2]],
    ]) {
      typedOverTwoCards();
      const answer = holdGet();
      const added = ctx.addSensor();
      await replace();
      toasts.length = 0;
      answer();
      await added;
      checkEq('Add Sensor, ' + label + ' meanwhile', [[ctx.els.clientUid.value, nums(), high()], highUid(), toasts], [want, want[0], []]);
      checkEq('Add Sensor, ' + label + ' meanwhile: the button is back', button(), [false, '+ Add Sensor']);
    }
    // The limits count after the answer as they do without one.
    typedOverTwoCards();
    stored = { 'dev:A': { config: { snh: 255, sensors: [{ number: 1 }] } } };
    await ctx.addSensor();
    checkEq('Add Sensor, every number used', [nums(), toasts], [[1, 2],
      [{ msg: 'This client has used every sensor number (1-255); a new sensor cannot be numbered', kind: true }]]);
    typedOverTwoCards();
    ctx.__setCards([1, 2, 3, 4, 5, 6, 7, 8]);
    await ctx.addSensor();
    checkEq('Add Sensor, eight sensors', [nums().length, toasts], [8, [{ msg: 'A client supports at most 8 sensors', kind: true }]]);

    // A client that is loaded from the server brings its mark along.
    reset();
    stored = { 'dev:A': clientA3 };
    ctx.els.clientUid.value = '';
    await loadClient('dev:A');
    ctx.addSensor();
    checkEq('A loaded, then Add Sensor', [ctx.els.clientUid.value, nums(), gets.length], ['dev:A', [1, 2, 3, 6], 1]);
    // What is stored under A names another client: the box does too, and Add Sensor asks for that one.
    reset();
    stored = { 'dev:A': { config: { deviceUid: 'dev:B', snh: 2, sensors: [{ number: 1 }] } }, 'dev:B': clientA3 };
    await loadClient('dev:A');
    await ctx.addSensor();
    checkEq('A loaded with B\'s UID, then Add Sensor', [nums(), gets[1]], [[1, 6], '/api/client?uid=dev%3AB']);
    // Only the server's own word that it holds no configuration starts a new one.
    for (const [status, text] of NOT_SAID) {
      typedOverTwoCards();
      ctx.els.clientUid.value = 'dev:B';
      setHighUid('dev:B');
      getAnswer = [status, text];
      await loadClient('dev:A');
      checkEq('A not loaded, ' + status + ' ' + JSON.stringify(text) + ': the page stays as it is',
        [ctx.els.clientUid.value, nums(), high(), highUid()], ['dev:B', [1, 2], 2, 'dev:B']);
      check('A not loaded, ' + status + ' ' + JSON.stringify(text) + ': told', toasts.length === 1 && toasts[0].kind === true &&
        toasts[0].msg.startsWith('Error loading config: ' + (status === 200 ? '' : text || 'HTTP ' + status)), JSON.stringify(toasts));
    }
    typedOverTwoCards();
    stored = {};
    ctx.els.clientUid.value = 'dev:B';
    await loadClient('dev:A');
    checkEq('A has no configuration: a new one', [ctx.els.clientUid.value, nums(), highUid(), toasts.length], ['dev:A', [1, 2], 'dev:A', 1]);
    check('A has no configuration: told', toasts[0].msg.startsWith('No stored configuration for dev:A yet.'), toasts[0].msg);

    // C323 review (Copilot 4211390806): a mark is applied only while the Device UID box (trimmed)
    // still names the client it was read or sent for. The operator switches to client B while the
    // request for A is in flight; B's mark must not move.
    checkEq('current client is the trimmed Device UID', (ctx.els.clientUid.value = ' dev:A ', ctx.currentClientUid()), 'dev:A');
    checkEq('no Device UID box is no client', (() => {
      const box = ctx.els.clientUid; ctx.els.clientUid = null;
      try { return ctx.currentClientUid(); } finally { ctx.els.clientUid = box; }
    })(), '');
    {
      reset();
      setHigh(4);
      checkEq('raise for the current client', [ctx.raiseSensorHighFor('dev:A', 9), high()], [true, 9]);
      checkEq('raise never lowers', [ctx.raiseSensorHighFor('dev:A', 3), high()], [true, 9]);
      checkEq('raise for another client is dropped', [ctx.raiseSensorHighFor('dev:B', 200), high()], [false, 9]);
      checkEq('raise without a UID is dropped', [ctx.raiseSensorHighFor('', 200), high()], [false, 9]);
      for (const bad of [256, 12.5, '20', null, undefined, NaN]) {
        ctx.raiseSensorHighFor('dev:A', bad);
        checkEq('raise ignores mark ' + String(bad), high(), 9);
      }
    }
    // Client B, loaded with mark 2; client A's server mark is 255.
    const clientA255 = { config: { snh: 255, sensors: [{ number: 1 }, { number: 2 }] } };
    const switchToB = () => { ctx.els.clientUid.value = 'dev:B'; ctx.__setCards([1, 2]); setHigh(2); };
    for (const [label, arm] of [
      ['during the POST', () => { onPost = switchToB; }],
      ['during the GET after the POST', () => { onGet = switchToB; }],
    ]) {
      reset();
      stored = { 'dev:A': clientA255, 'dev:B': { config: { snh: 2, sensors: [{ number: 1 }, { number: 2 }] } } };
      ctx.__setCards([1, 2]);
      setHigh(255);
      arm();
      await submit();
      checkEq('submit for A, switched to B ' + label + ': sent to A', posts.map((b) => b.client), ['dev:A']);
      checkEq('submit for A, switched to B ' + label + ': B keeps its mark', [ctx.els.clientUid.value, high()], ['dev:B', 2]);
      await ctx.addSensor();
      checkEq('submit for A, switched to B ' + label + ': Add Sensor on B is #3', nums(), [1, 2, 3]);
    }
    // Switched to B and back to A (with spaces) before the reply: the reply is A's, so it applies.
    reset();
    stored = { 'dev:A': clientA };
    ctx.__setCards([1, 2]);
    setHigh(2);
    onPost = () => { ctx.els.clientUid.value = 'dev:B'; onGet = () => { ctx.els.clientUid.value = ' dev:A '; }; };
    await submit();
    checkEq('submit for A, switched away and back: A\'s mark applies', high(), 5);
    // Unchanged client: the reply applies (the raise this guard must keep).
    reset();
    stored = { 'dev:A': clientA255 };
    ctx.__setCards([1, 2]);
    setHigh(2);
    await submit();
    checkEq('submit for A, unchanged: raised to A\'s mark', high(), 255);
    // A client started (no stored config) while A's send is in flight starts at #1, not past A's mark.
    reset();
    stored = { 'dev:A': clientA255 };
    ctx.__setCards([1, 2]);
    setHigh(255);
    onGet = () => ctx.startCommissioning('dev:C');
    await submit();
    checkEq('submit for A, client C started meanwhile: C keeps its mark', [ctx.els.clientUid.value, high(), highUid()], ['dev:C', 2, 'dev:C']);
    ctx.addSensor();
    checkEq('submit for A, client C started meanwhile: Add Sensor on C is #3', nums(), [1, 2, 3]);
    // The Device UID change handler: A typed in, then B loaded before A's mark arrives.
    reset();
    stored = { 'dev:A': clientA255 };
    ctx.__setCards([1, 2]);
    setHigh(2);
    ctx.els.clientUid.value = 'dev:A';
    onGet = switchToB;
    await onUidChange();
    checkEq('typed A, switched to B before the reply: B keeps its mark', [gets, high()], [['/api/client?uid=dev%3AA'], 2]);
    reset();
    stored = { 'dev:A': clientA255 };
    ctx.__setCards([1, 2]);
    setHigh(2);
    ctx.els.clientUid.value = 'dev:A';
    await onUidChange();
    checkEq('typed A, unchanged: raised to A\'s mark', high(), 255);
    // The import handler cannot cross clients: the mark it reads is for the file's UID, and the
    // loader sets the Device UID box to that same UID together with the mark.
    reset();
    stored = { 'dev:A': clientA };
    onGet = switchToB;
    await importFile(JSON.stringify({ deviceUid: 'dev:A', sensors: [{ number: 1 }, { number: 2 }] }));
    checkEq('import of A, switched to B meanwhile: the page holds A with A\'s mark',
      [ctx.els.clientUid.value, nums(), high()], ['dev:A', [1, 2], 5]);

    // C323 (owner, 2026-10-07): the server refuses (409) a number the client used before and
    // removed, unless the resend carries the top-level reuseRetired: true. A stub server applies
    // handleConfigPost's guard to the stored config (sensorNumbersRetiredReuse in C++).
    const guard = (body) => {
      const c = stored[body.client] && stored[body.client].config;
      if (!c || !Array.isArray(c.sensors) || body.reuseRetired === true) return [200, 'OK'];
      const active = new Set(c.sensors.map((t) => t.number));
      const high = Math.max(Number.isInteger(c.snh) ? c.snh : 0, ...active);
      for (const n of body.newNumbers || []) active.delete(n);
      const retired = body.config.sensors.map((t) => t.number).filter((n) => n <= high && !active.has(n))
        .sort((a, b) => a - b);
      return retired.length ? [409, 'Sensor numbers already used: ' + retired.join(', ')] : [200, 'OK'];
    };
    const lastToast = () => toasts[toasts.length - 1] || {};
    // Client A holds #1, #2, #4 with mark 5; the page sends #1, #2, #3 (#3 was removed).
    for (const answer of [false, true]) {
      const label = answer ? 'confirmed' : 'cancelled';
      reset();
      stored = { 'dev:A': clientA };
      postReply = guard;
      confirmAnswer = answer;
      ctx.__setCards([1, 2, 3]);
      setHigh(5);
      await submit();
      checkEq('retired reuse ' + label + ': one confirm', confirms.length, 1);
      check('retired reuse ' + label + ': confirm names the number and the consequences',
        confirms.length === 1 && confirms[0].includes(' 3 ') &&
        confirms[0].includes('history, alarm contacts and learned calibration'), confirms[0]);
      check('retired reuse ' + label + ': first post has no override',
        posts.length >= 1 && !('reuseRetired' in posts[0]) && !('reuseRetired' in posts[0].config));
      if (!answer) {
        checkEq('retired reuse cancelled: no second post', posts.length, 1);
        checkEq('retired reuse cancelled: refusal toast', lastToast(),
          { msg: 'Not sent: Sensor numbers already used: 3', kind: true });
        checkEq('retired reuse cancelled: mark unchanged, no GET', [high(), gets.length], [5, 0]);
      } else {
        checkEq('retired reuse confirmed: resent once', posts.length, 2);
        check('retired reuse confirmed: resend carries reuseRetired outside the config',
          posts.length === 2 && posts[1].reuseRetired === true && posts[1].client === 'dev:A' &&
          !('reuseRetired' in posts[1].config) && JSON.stringify(posts[1].config) === JSON.stringify(posts[0].config));
        checkEq('retired reuse confirmed: saved toast', lastToast().msg, 'Configuration saved and queued for device');
        checkEq('retired reuse confirmed: mark read after the send', [high(), gets.length], [5, 1]);
      }
    }
    // No retired number (new numbers past the mark): no confirm, one post.
    reset();
    stored = { 'dev:A': clientA };
    postReply = guard;
    ctx.__setCards([1, 2, 4, 6]);
    setHigh(6);
    await submit();
    checkEq('no retired number: no confirm, one post', [confirms.length, posts.length, lastToast().msg],
      [0, 1, 'Configuration saved and queued for device']);
    // Two retired numbers are listed together.
    reset();
    stored = { 'dev:A': clientA };
    postReply = guard;
    ctx.__setCards([1, 3, 5]);
    setHigh(5);
    await submit();
    check('two retired numbers in one confirm', confirms.length === 1 && confirms[0].includes(' 3, 5 '), confirms[0]);
    checkEq('two retired numbers: refusal toast', lastToast().msg, 'Not sent: Sensor numbers already used: 3, 5');
    // A 409 that is not the retired-number refusal is an ordinary error: no confirm.
    reset();
    stored = { 'dev:A': clientA };
    postStatus = 409;
    postText = 'Something else';
    ctx.__setCards([1, 2]);
    await submit();
    checkEq('other 409: error toast, no confirm', [confirms.length, posts.length, lastToast()],
      [0, 1, { msg: 'Error: Something else', kind: true }]);
    // A confirmed resend that fails is reported like any failed send.
    reset();
    stored = { 'dev:A': clientA };
    postReply = (body) => (body.reuseRetired ? [500, 'Failed to queue config'] : guard(body));
    confirmAnswer = true;
    ctx.__setCards([1, 2, 3]);
    setHigh(5);
    await submit();
    checkEq('confirmed resend fails: error toast, mark unchanged', [posts.length, lastToast(), high(), gets.length],
      [2, { msg: 'Error: Failed to queue config', kind: true }, 5, 0]);
    // The page's own reuse fallback at 255 (loadSensorNumbers): the page asks by itself, as the server
    // takes a number that another sensor of the client still has, and asks once: not again when the
    // server refuses the number of a removed sensor.
    for (const answer of [false, true]) {
      reset();
      stored = { 'dev:A': { config: { snh: 255, sensors: [{ number: 255 }, { number: 3 }] } } };
      postReply = guard;
      confirmAnswer = answer;
      await importFile(JSON.stringify({ deviceUid: 'dev:A', snh: 255, sensors: [{ number: 3 }, { number: 3 }] }));
      checkEq('255 fallback ' + answer + ': the loader reuses #1', nums(), [3, 1]);
      await submit();
      check('255 fallback ' + answer + ': confirm names #1', confirms.length === 1 && confirms[0].includes(' 1 '), confirms[0]);
      checkEq('255 fallback ' + answer + ': posts', posts.map((b) => b.reuseRetired === true), answer ? [false, true] : []);
    }
    // No stored config (commissioning): the server has nothing to compare, so no confirm.
    reset();
    postReply = guard;
    ctx.__setCards([1, 2]);
    await submit();
    checkEq('commissioning: no confirm, one post', [confirms.length, posts.length], [0, 1]);

    // A number that Add Sensor gave is one of a new sensor. The page names it with every send until one
    // has stored it, and no other: not one that the loaded configuration has, nor that of a sensor which
    // was added and removed again.
    const given = () => posts.map((b) => b.newNumbers || []);
    const known = { config: { ...clientA.config, deviceUid: 'dev:A' } };  // as the loader wants it
    reset();
    stored = { 'dev:A': known };
    postReply = guard;
    await loadClient('dev:A');
    await submit();
    checkEq('nothing was added: nothing is named', [given(), 'newNumbers' in posts[0]], [[[]], false]);
    ctx.addSensor();
    ctx.addSensor();
    checkEq('two are added', nums(), [1, 2, 4, 6, 7]);
    cards.splice(3, 1);
    postReply = () => [503, 'Try again in a minute.'];
    await submit();
    postReply = guard;
    await submit();
    await submit();
    checkEq('the added one is named until it is stored', given(), [[], [7], [7], []]);
    check('beside the configuration', posts.every((b) => !('newNumbers' in b.config)));
    checkEq('no question', confirms.length, 0);

    // Another tab saved a sensor of its own under the same number in between.
    for (const answer of [false, true]) {
      const label = 'given by two tabs, ' + (answer ? 'confirmed' : 'cancelled');
      reset();
      stored = { 'dev:A': known };
      postReply = guard;
      confirmAnswer = answer;
      await loadClient('dev:A');
      ctx.addSensor();
      stored = { 'dev:A': { config: { ...known.config, snh: 6, sensors: [...known.config.sensors, { number: 6 }] } } };
      await submit();
      check(label + ': asked', confirms.length === 1 && confirms[0].includes(' 6 are already used on this client'), confirms[0]);
      checkEq(label + ': posts', posts.map((b) => [b.newNumbers, b.reuseRetired === true]), answer ? [[[6], false], [[6], true]] : [[[6], false]]);
      if (answer) {
        await submit();
        checkEq(label + ': stored now, so not asked again', [posts.length, confirms.length], [3, 1]);
      } else {
        checkEq(label + ': told', lastToast(), { msg: 'Not sent: Sensor numbers already used: 6', kind: true });
        await submit();
        checkEq(label + ': asked again at the next send', confirms.length, 2);
        await loadClient('dev:A');  // as the question says: with the other tab's sensor
        ctx.addSensor();
        await submit();
        checkEq(label + ': the client loaded again, and the sensor added there', [nums(), given().pop(), confirms.length],
          [[1, 2, 4, 6, 7], [7], 2]);
      }
    }
    // The number that a repair gives out is as new as that of an added sensor. The place in the list is
    // not, which stands for a number that the client runs so already, nor is one that is asked for by itself.
    for (const [label, file, expected] of [
      ['a zero', { snh: 2, sensors: [{ number: 1 }, { number: 0 }] }, [3]],
      ['a duplicate and none', { snh: 2, sensors: [{ number: 2 }, { number: 2 }, {}] }, [3, 4]],
      ['whole numbers', { snh: 2, sensors: [{ number: 1 }, { number: 2 }] }, []],
      ['an older list', { sensors: [{}, { number: 300 }] }, []],
      ['an older list with a zero', { sensors: [{ number: 1 }, { number: 0 }] }, [3]],
      ['every number used', { snh: 255, sensors: [{ number: 2 }, { number: 2 }] }, []],
    ]) {
      reset();
      const two = { ...known.config, snh: 2, sensors: [{ number: 1 }, { number: 2 }] };
      stored = { 'dev:A': { config: two } };
      confirmAnswer = true;
      await importFile(JSON.stringify({ deviceUid: 'dev:A', ...file }));
      await submit();
      checkEq('a loaded file, ' + label, given(), [expected]);
    }
    // Two tabs that repaired the same file: the second one's new sensor is not the first one's.
    reset();
    stored = { 'dev:A': { config: { ...known.config, snh: 2, sensors: [{ number: 1 }, { number: 2 }] } } };
    postReply = guard;
    await importFile(JSON.stringify({ deviceUid: 'dev:A', snh: 2, sensors: [{ number: 1 }, { number: 0 }] }));
    stored = { 'dev:A': { config: { ...known.config, snh: 3, sensors: [{ number: 1 }, { number: 3 }] } } };
    await submit();
    check('a file repaired in two tabs: asked', confirms.length === 1 && confirms[0].includes(' 3 are already used'), confirms[0]);
    checkEq('and sent once', posts.length, 1);
    // A form that was filled in before its client was typed: that client has other sensors with these numbers.
    reset();
    setHighUid('dev:A');  // (asked for already, so that addSensor() does not wait)
    ctx.addSensor();
    ctx.addSensor();
    stored = { 'dev:A': known };
    postReply = guard;
    await submit();
    check('typed later: asked', confirms.length === 1 && confirms[0].includes(' 1, 2 are already used'), confirms[0]);
    // A template that is used for a new client: every number is the page's own
    reset();
    ctx.__setCards([1, 4]);
    ctx.startCommissioning('dev:B');
    ctx.addSensor();
    await submit();
    checkEq('commissioning from a template', given(), [[1, 2, 3]]);
    // Another form took this one's place while its send was on the way, and has the same new numbers
    reset();
    ctx.startCommissioning('dev:B');
    ctx.addSensor();
    onPost = () => { ctx.__setCards([]); ctx.startCommissioning('dev:C'); ctx.addSensor(); };
    await submit();
    onPost = null;
    await submit();
    await submit();
    checkEq('the new form keeps its own', given(), [[1, 2], [1, 2], []]);
    // What was used a second time in the file before is no question for a client that is new
    reset();
    stored = { 'dev:A': { config: { ...known.config, snh: 255, sensors: [{ number: 255 }] } } };
    await importFile(JSON.stringify({ deviceUid: 'dev:A', snh: 255, sensors: [{ number: 255 }, { number: 255 }] }));
    checkEq('a file with every number used', nums(), [255, 1]);
    ctx.startCommissioning('dev:C');
    await submit();
    checkEq('a new client after it: not asked', [confirms.length, given()], [0, [[1, 2]]]);
  };
}

// Where the page uses them
check('card carries its number',
  page.includes('function createSensorHtml(id,num){return `<div class="sensor-card" id="sensor-${id}" data-sensor-number="${num}">') &&
  page.includes('<span class="sensor-title">Sensor #${num}</span>'));
check('addSensor allocates the next number',
  page.includes('const num=nextSensorNumber(cards.map(cardSensorNumber),sensorNumberHigh);') &&
  page.includes('sensorNumberHigh=num;givenNumbers.push(num);addSensorCard(num);}'));
check('the button of Add Sensor is the one that waits',
  page.split('id="addSensorBtn" class="secondary">+ Add Sensor</button>').length === 2 &&
  page.includes("if(addSensorBtn)addSensorBtn.addEventListener('click',addSensor);"));
check('serializer writes the card number', page.includes('number:cardSensorNumber(card),') && !page.includes('number:index+1'));
check('config is refused with bad numbers and carries snh',
  page.includes('if(!sensorNumbersValid(sensorNums)){') && page.includes('cfg.snh=Math.max(sensorNumberHigh,...sensorNums);'));
check('alarm-contact id uses the number', page.includes("const num=cardSensorNumber(card);if(!num)return '';return uid+'_'+num;};"));
check('loader keeps numbers',
  page.includes('window.loadConfig=function(c,floor){') &&
  page.includes("const loadedNumbers=loadSensorNumbers(c.sensors,c.snh,floor);sensorNumberHigh=loadedNumbers.high;sensorHighUid='';formLoads++;" +
    'reusedNumbers=loadedNumbers.repaired.filter(r=>r.reused).map(r=>r.number);' +
    'givenNumbers=loadedNumbers.repaired.filter(r=>!r.kept&&!r.reused).map(r=>r.number);') &&
  page.includes('addSensorCard(loadedNumbers.nums[ti])') && !page.includes('forEach(t=>{addSensor();'));
check('loader reports repaired numbers', page.includes('if(loadedNumbers.repaired.length){') &&
  page.includes("sensor numbers repaired (missing, duplicate, 0 or invalid): '") &&
  page.includes("(r.reused?' (an old number: every number up to 255 has been used)':'')") &&
  page.includes("Check their contacts and history before sending.',true,15000);"));
// A blank name is the type word alone. Texts and emails add " #<Display Number>" when one is set;
// the internal sensor number, the Display Number and the position never go into the name.
check('default names are the type word only',
  page.includes("if(!name)name=monitorType==='gas'?'Gas System':(monitorType==='rpm'?'Engine':'Tank');"));
{
  // Every statement between reading the Name box and the next field of the sensor: none may put a
  // number (internal number, Display Number or position) into the name.
  const from = "let name=card.querySelector('.tank-name').value.trim();";
  const to = 'const sensor=sensorKeyFromValue(type);';
  const at = page.indexOf(from);
  const end = at < 0 ? -1 : page.indexOf(to, at);
  check('collectConfig name handling found', at >= 0 && page.indexOf(from, at + 1) < 0 && end > at);
  const region = end > at ? page.slice(at + from.length, end).replace(/\/\*[\s\S]*?\*\//g, '') : '';
  check('default names carry no number',
    region.includes('name=') && !/cardSensorNumber|userNum|index|\$\{/.test(region), region);
  check('no numbered default name anywhere on the page', !/(Tank|Gas System|Engine) \$\{/.test(page));
}
// The sensor name is trimmed like the site, so a name of only spaces is the type word.
check('sensor name is trimmed',
  page.split("let name=card.querySelector('.tank-name').value.trim();").length === 2 &&
  !page.includes("let name=card.querySelector('.tank-name').value;"));
// P323: the page learns the server's mark where a file is imported, a config is sent and a Device
// UID is typed; loading from the server passes no floor (the stored config carries its own snh).
check('import handler loads with the server\'s mark',
  page.includes("r.onload=async(evt)=>{let c;try{c=JSON.parse(evt.target.result);}catch(err){showToast('Invalid JSON',true);return;}" +
    "const uid=String((c&&c.deviceUid)||'').trim();const floor=await cachedSensorHigh(uid);try{if(floor<0&&") &&
  page.includes("return;}loadConfig(c,floor);if(floor>=0)sensorHighUid=uid;}catch(err){showToast('Invalid JSON',true);}};"));
{
  const submitSrc = extractFunction(page, 'submitConfig');
  check('submitConfig confirms a retired number and resends with the override outside the config',
    submitSrc.includes("const send=async(reuseRetired)=>{const body={client:clientUid,config:cfg};" +
      'if(given.length)body.newNumbers=given;if(reuseRetired)body.reuseRetired=true;') &&
    submitSrc.includes('if(sent.res.status===409&&sent.text.startsWith(usedPrefix)){' +
      "const used=sent.text.slice(usedPrefix.length);if(!used.split(', ').every(n=>again.includes(Number(n)))&&!confirm(") &&
    submitSrc.includes("{showToast('Not sent: '+sent.text,true);return;}sent=await send(true);}") &&
    submitSrc.split("fetch('/api/config'").length === 2);
}
// C323 review (Copilot 4211390806): the current client is the trimmed Device UID box, and every
// mark that arrives after an await goes through raiseSensorHighFor, which drops it when the box
// no longer names the client it was read or sent for.
check('current client is the trimmed Device UID box',
  extractFunction(page, 'currentClientUid') ===
    "function currentClientUid(){return (els.clientUid&&els.clientUid.value?els.clientUid.value:'').trim();}");
check('a late mark applies only to the client it was read for',
  extractFunction(page, 'raiseSensorHighFor') ===
    'function raiseSensorHighFor(uid,high){if(!uid||currentClientUid()!==uid)return false;' +
    'if(Number.isInteger(high)&&high>sensorNumberHigh&&high<=255)sensorNumberHigh=high;return true;}');
check('submitConfig captures the client before its awaits',
  extractFunction(page, 'submitConfig').startsWith(
    'function submitConfig(e){e.preventDefault();try{const clientUid=currentClientUid();if(!clientUid){'));
check('submitConfig raises the mark after 200 or 202, for the client it sent to',
  extractFunction(page, 'submitConfig').includes(
    'if(res.status===200||res.status===202){if(loads===formLoads)givenNumbers=givenNumbers.filter(n=>!given.includes(n));dispatchUid=clientUid;refreshDispatch();' +
    'const h=await cachedSensorHigh(clientUid);if(raiseSensorHighFor(clientUid,Math.max(cfg.snh,h))&&h>0)sensorHighUid=clientUid;}'));
check('Device UID change raises the mark, for the client it read',
  page.includes("if(els.clientUid)els.clientUid.addEventListener('change',async()=>{await takeSensorHigh(currentClientUid());});"));
check('the loader sets the Device UID with the mark (the import reads the file UID\'s mark)',
  page.includes("window.loadConfig=function(c,floor){if(els.siteName)els.siteName.value=c.site||'';if(els.clientUid)els.clientUid.value=c.deviceUid||'';"));
check('every read of the server\'s mark is applied through the guard or with its own UID',
  page.split('cachedSensorHigh(').length === 5 &&  // itself, takeSensorHigh(), the import and the send
  page.split('raiseSensorHighFor(').length === 4);
check('loading from the server passes no floor',
  page.includes('if(c&&c.config){loadConfig(c.config);sensorHighUid=uid;showDispatch(uid,c.dispatch);}else startCommissioning(uid);') &&
  page.split('loadConfig(').length === 3);
// Whose mark the page has: every place that says so, each beside the mark that it took in.
checkEq('every assignment of the client that the mark is of',
  (page.match(/sensorHighUid=(?!=)[^;]*;/g) || []).sort(),
  ["sensorHighUid='';", "sensorHighUid='';", 'sensorHighUid=clientUid;', 'sensorHighUid=uid;', 'sensorHighUid=uid;', 'sensorHighUid=uid;',
    'sensorHighUid=uid;'].sort());
check('a message about one sensor names it by its number, as its heading does',
  page.includes("else if(!noRelayTarget)noRelayTarget=cardSensorNumber(card);") &&
  page.includes("showToast('Sensor #'+noRelayTarget+': ") && page.split('noRelayTarget=').length === 3);
// Every place the mark is set: only the declaration and commissioning can lower it; a new one
// must be added here after checking that it never reuses a number.
checkEq('every assignment of the mark',
  (page.match(/sensorNumberHigh=(?!=)[^;]*;/g) || []).sort(),
  ['sensorNumberHigh=0;', 'sensorNumberHigh=high;',
    'sensorNumberHigh=loadedNumbers.high;', 'sensorNumberHigh=num;', 'sensorNumberHigh=tpl.length;'].sort());
check('commissioning restarts numbering at 1',
  page.includes("function startCommissioning(uid){if(els.clientUid)els.clientUid.value=uid;") &&
  page.includes('card.dataset.sensorNumber=String(i+1);') &&
  page.includes('sensorNumberHigh=tpl.length;sensorHighUid=uid;formLoads++;reusedNumbers=[];givenNumbers=tpl.map((card,i)=>i+1);if(!tpl.length)addSensor();'));

// The server registry takes every number the page can send (1-255). Numbers are never reused, so
// they pass MAX_SENSOR_RECORDS (which caps the record count, not the number); a note with no "k"
// (0) is still refused.
{
  const sketch = fs.readFileSync(SKETCH, 'utf8');
  const sig = 'static SensorRecord *upsertSensorRecord(const char *clientUid, uint8_t sensorIndex, bool *created) {';
  const at = sketch.indexOf(sig);
  const end = at < 0 ? -1 : sketch.indexOf('\n}\n', at);
  check('upsertSensorRecord found', at >= 0 && sketch.indexOf(sig, at + 1) < 0 && end > at);
  const upsert = end > at ? sketch.slice(at, end) : '';
  check('registry accepts numbers past MAX_SENSOR_RECORDS',
    !/sensorIndex\s*>=?\s*MAX_SENSOR_RECORDS/.test(upsert) && !/sensorIndex\s*>=?\s*MAX_SENSOR_RECORDS/.test(sketch));
  check('registry refuses sensor 0', /if \(sensorIndex == 0\) \{\s*Serial\.print\(F\("ERROR: Sensor index out of range: "\)\);[^}]*return nullptr;/.test(upsert));
  check('registry still caps the record count', upsert.includes('if (gSensorRecordCount >= MAX_SENSOR_RECORDS) {'));
}

// CR-5: handleConfigPost never lowers the high mark. After the number check and before dispatch it
// stores the largest of the posted snh, the cached snapshot's mark and the highest posted number
// (sensorNumbersHighMark, host-tested in sensor_numbers_test.cpp).
{
  const sketch = fs.readFileSync(SKETCH, 'utf8');
  const sig = 'static void handleConfigPost(EthernetClient &client, const String &body) {';
  const at = sketch.indexOf(sig);
  const end = at < 0 ? -1 : sketch.indexOf('\n}\n', at);
  check('handleConfigPost found', at >= 0 && sketch.indexOf(sig, at + 1) < 0 && end > at);
  const post = end > at ? sketch.slice(at, end) : '';
  const checkAt = post.indexOf('if (sensorNumbersCheck(doc["config"]["sensors"], numbersMsg, sizeof(numbersMsg)) != SENSOR_NUMBERS_OK) {');
  // C323: one parse of the snapshot gives the mark and the numbers in use; with a usable snapshot
  // and no top-level "reuseRetired": true, a retired number is refused (409) before dispatch.
  // What it does while the snapshot is not known is run in ../server_pages and ../short_memory.
  const stateAt = post.indexOf(
    '      ConfigDispatchStatus status = ConfigDispatchStatus::Ok;\n' +
    '      if (!storeUsable(STORE_CLIENT_CONFIGS)) {\n' +
    '        status = ConfigDispatchStatus::StorageUnread;\n' +
    '      } else if (doc["config"].is<JsonObject>()) {\n' +
    '        const ClientConfigSnapshot *prevSnap = findClientConfigSnapshot(clientUid);\n' +
    '        uint8_t cachedHigh = 0;\n' +
    '        uint8_t cachedActive[32] = {0};\n' +
    '        bool noMemory = false;\n' +
    '        const bool cachedKnown = prevSnap && sensorNumbersCachedState(prevSnap->payload, cachedHigh, cachedActive, &noMemory);\n');
  const guardAt = post.indexOf(
    '        const bool reuseRetired = doc["reuseRetired"].is<bool>() && doc["reuseRetired"].as<bool>();\n' +
    '        if (cachedKnown && !reuseRetired) {\n' +
    '          sensorNumbersTakeOut(doc["newNumbers"], cachedActive);\n' +
    '          char retired[64];\n' +
    '          if (sensorNumbersRetiredReuse(doc["config"]["sensors"], cachedActive, cachedHigh, retired, sizeof(retired)) > 0) {\n' +
    '            char body[96];\n' +
    '            snprintf(body, sizeof(body), "Sensor numbers already used: %s", retired);\n' +
    '            respondStatus(client, 409, body);\n' +
    '            return;\n' +
    '          }\n' +
    '        }\n' +
    '        const uint8_t highMark = sensorNumbersHighMark(doc["config"]["snh"], cachedHigh, doc["config"]["sensors"]);\n' +
    '        if (highMark > 0) {\n' +
    '          doc["config"]["snh"] = highMark;\n' +
    '        }\n' +
    '        if (noMemory || doc.overflowed()) {  // overflowed(): the mark did not fit into the config\n' +
    '          status = ConfigDispatchStatus::OutOfMemory;\n' +
    '        }\n' +
    '      }\n' +
    '      if (status == ConfigDispatchStatus::Ok) {\n' +
    '        status = dispatchClientConfig(clientUid, doc["config"]);\n' +
    '      }\n');
  check('config post refuses a retired number, after the number check and before dispatch',
    checkAt >= 0 && stateAt > checkAt && guardAt > stateAt && post.split('dispatchClientConfig(').length === 2);
  check('config post keeps the high mark from the same snapshot parse',
    !post.includes('sensorNumbersCachedHigh(') && post.split('sensorNumbersCachedState(').length === 2);
  check('newNumbers is read only at the top level', post.split('newNumbers"]').length === 2);
  check('reuseRetired is read only at the top level',
    post.split('doc["reuseRetired"]').length === 3 && !post.includes('["config"]["reuseRetired"]'));
  // C323 review: dispatchClientConfig caches a post whole, so a config without its "sensors" list
  // would empty the snapshot's list and disarm the 409. The check refuses a missing or null list
  // (host-tested in sensor_numbers_test.cpp) and runs for every client config, not behind a guard.
  const header = fs.readFileSync(path.join(path.dirname(SKETCH), 'TankAlarm_SensorNumbers.h'), 'utf8').replace(/\r\n/g, '\n');
  check('the number check refuses a config without its sensors list',
    header.includes('  if (sensorsValue.isNull()) {\n' +
      '    if (msg && msgLen) snprintf(msg, msgLen, "the config must include its sensors list");\n' +
      '    return SENSOR_NUMBERS_INVALID;\n  }\n'));
  const uidAt = post.indexOf('    if (clientUid && strlen(clientUid) > 0) {\n');
  const beforeCheck = uidAt >= 0 && checkAt > uidAt ? post.slice(uidAt, checkAt) : null;
  check('the number check runs for every client config post',
    beforeCheck !== null && !/\["sensors"\]\.isNull\(\)|containsKey\("sensors"\)|\["sensors"\]\.is<|cfgSensors\.isNull\(\)/.test(beforeCheck.replace('if (!cfgSensors.isNull() && cfgSensors.size() > 8) {', '')));
  // The page starts a new client's configuration on the server's words for one that it has none of,
  // and on no other 404 (what the server answers while it has not read its file: ../server_pages).
  check('the server\'s words for a client without a configuration are those that the page looks for',
    sketch.split('respondStatus(client, 404, F("' + NO_CONFIG + '"));').length === 2);
  check('409 has its reason phrase',
    sketch.includes('  } else if (status == 409) {\n    client.println(F("Conflict"));\n'));
}

flowTests().then(() => {
  console.log(failures ? failures + ' of ' + checks + ' checks FAILED' : 'generator numbers: all ' + checks + ' checks passed');
  process.exit(failures ? 1 : 0);
}, (err) => {
  console.log('FAIL the server-mark flow threw: ' + (err && err.stack || err));
  process.exit(1);
});
