// Host test for the solar panel's label on the server's client config page (CONFIG_GENERATOR_HTML):
// the block of its figures, which the page shows only for the RS485 voltage monitor, how the page
// fills it from a stored config's "solarPanel" (loadConfig()) and how it writes it back
// (collectConfig()). And the battery's capacity and model beside the battery's type and voltage,
// kept in the config's "batteryConfig", with the note that the page shows under the label while
// the figures are typed: a lead-acid battery too big for its panel, or on the big side.
//
//   node panel_label_test.js        (or: make test)
//
// The page's own code is read from the sketch and run under node, so the test covers what the page
// runs: updatePowerConfigInfo(), validatePowerCombination(), loadConfig() and collectConfig(), with
// the label's fillSolarPanel() and collectSolarPanel(), the battery's fillBattery() and
// collectBattery(), decimalComma(), which reads a decimal comma as a point, thousandsPoint(), which
// finds a thousand written with a point, the note's updateBatterySizingNote() and
// batterySizingText(), and the listeners that the page gives the inputs. They are handed made-up
// elements, one for each id in the page's markup (an id that the markup lacks is not found, as in a
// browser), each input holding what it is given as a browser's input holds it and disabled as its
// markup says, and a sensor card with a float switch, since the page saves no config without a
// sensor. The page's whole script is started as a browser starts a page that it brings back from its
// history, with saves made before and after the server's first answer, and its load code,
// basicInit(), is run on a form given back (b2); its toast, showToast(), runs with submitConfig() on
// a clock of the test's own (w). These wait for the page's promises, and run after the others.
//
// The server reads only the rated power and the number of panels, with panelday::labelWatts()
// (TankAlarm_PanelDay.h, checked by tests/host/panel_day). The page keeps to that function's
// limits, which this test reads from the header. Of the battery the server reads the capacity, with
// the type and the voltage (panelday::readSettings()), and judges the battery's size against the
// label as the note does (panelday::chargeRate() and judgeBattery()): the page's limits and figures
// are the header's, which this test reads from it too, and works the note's figures out again with
// the header's whole-number rules.

'use strict';

const fs = require('fs');
const path = require('path');
const vm = require('vm');

const ROOT = path.resolve(__dirname, '../../..');
const SKETCH = path.join(ROOT, 'TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino');
const HEADER = path.join(ROOT, 'TankAlarm-112025-Common/src/TankAlarm_PanelDay.h');

let checks = 0;
let failures = 0;

function check(name, ok, detail) {
  checks++;
  if (!ok) {
    failures++;
    console.log('FAIL ' + name + (detail === undefined ? '' : ': ' + detail));
  }
}

function checkEq(name, actual, expected) {
  check(name, actual === expected,
        '\n  got      ' + JSON.stringify(actual) + '\n  expected ' + JSON.stringify(expected));
}

// The cases that wait for the page's own promises ((b2), (w)), each with its name: they run once
// the others are done, before the count of checks is given (at the end of the file). One that stops
// on an error counts as a failure.
const WAITING = [];

// A constant of the header, as the header writes it: "static const <type> NAME = <value>;". Each
// is read once, as the grid of (r) asks for them over and over.
const HEADER_TEXT = fs.readFileSync(HEADER, 'utf8');
const HEADER_CONSTANTS = new Map();
function headerConstant(name) {
  if (!HEADER_CONSTANTS.has(name)) {
    const m = new RegExp('static const (?:float|uint8_t|uint16_t) ' + name + ' = ([0-9.]+)f?;').exec(HEADER_TEXT);
    if (!m) throw new Error(name + ' not found in ' + HEADER);
    HEADER_CONSTANTS.set(name, Number(m[1]));
  }
  return HEADER_CONSTANTS.get(name);
}

// ---------------------------------------------------------------------------
// The page, from the sketch
// ---------------------------------------------------------------------------

const TEXT = fs.readFileSync(SKETCH, 'utf8');

function sketchPage(name) {
  const head = 'static const char ' + name + '[] PROGMEM = R"HTML(';
  const start = TEXT.indexOf(head);
  if (start < 0) throw new Error(name + ' not found in ' + SKETCH);
  const end = TEXT.indexOf(')HTML";', start);
  if (end < 0) throw new Error(name + ' is not terminated');
  // A page may be written as raw string literals side by side, which the compiler joins.
  return TEXT.slice(start + head.length, end).split(')HTML" R"HTML(').join('');
}

const PAGE = sketchPage('CONFIG_GENERATOR_HTML');
const SCRIPT_AT = PAGE.indexOf('<script>');
if (SCRIPT_AT < 0) throw new Error('the page has no script');
const MARKUP = PAGE.slice(0, SCRIPT_AT);
const LINES = PAGE.split('\n');

// The one line of the page that starts with `start`.
function line(start) {
  const found = LINES.filter(l => l.startsWith(start));
  if (found.length !== 1) {
    throw new Error('expected one line of the page that starts with ' + start + ', found ' + found.length);
  }
  return found[0];
}

// The lines of the page from the one that starts with `start` to the first after it that ends with
// `last`.
function lines(start, last) {
  const first = LINES.findIndex(l => l.startsWith(start));
  if (first < 0 || LINES.filter(l => l.startsWith(start)).length !== 1) {
    throw new Error('expected one line that starts with ' + start);
  }
  for (let i = first; i < LINES.length; i++) {
    if (LINES[i].endsWith(last)) return LINES.slice(first, i + 1).join('\n');
  }
  throw new Error('no line after ' + start + ' ends with ' + last);
}

// A function assigned to window, from its first line to the line that closes it ("};").
function windowFunction(name) {
  const head = 'window.' + name + '=function(){';
  const start = PAGE.indexOf(head);
  if (start < 0 || PAGE.indexOf(head, start + 1) >= 0) throw new Error('expected one ' + head);
  const end = PAGE.indexOf('\n};', start);
  if (end < 0) throw new Error(name + ' is not closed');
  return PAGE.slice(start, end + 3);
}

// A piece of the label's own code: the lines of the page from the one that starts with `start` to
// the first after it for which `isLast` holds. A page without it counts as a failure, and the test
// goes on with a stand-in that does nothing, so that a run against a page without the label says
// what fails.
function labelLines(start, isLast, standIn) {
  const found = LINES.filter(l => l.startsWith(start)).length;
  const first = LINES.findIndex(l => l.startsWith(start));
  const last = first < 0 ? -1 : LINES.findIndex((l, i) => i >= first && isLast(l));
  check('the page has the lines that start with ' + start, found === 1 && last >= 0,
        'found ' + found + (found === 1 && last < 0 ? ', with no end' : ''));
  return found === 1 && last >= 0 ? LINES.slice(first, last + 1).join('\n') : standIn;
}

// The script that the test runs: the page's elements object, the power section's two functions with
// the voltage divider's ratio that they work out, the label's code, the battery's, and loadConfig()
// and collectConfig() with what they call.
const SCRIPT = [
  line('const els={'),
  line('const OPTA_INPUT_V='),
  line('function dividerRatio('),
  windowFunction('validatePowerCombination'),
  windowFunction('updatePowerConfigInfo'),
  // The label's fields and limits, and its two functions, each closed by a line that is "}" alone.
  labelLines('const SOLAR_PANEL_FIELDS=', l => l.startsWith('const SOLAR_PANEL_MODEL_MAX='), ''),
  labelLines('function fillSolarPanel(', l => l === '}', 'function fillSolarPanel(){}'),
  labelLines('function collectSolarPanel(', l => l === '}', 'function collectSolarPanel(){return {panel:null};}'),
  // The battery's limits and figures, its two functions and the note's two, and the listeners.
  labelLines('const BATTERY_AH_MAX=', l => l.endsWith(';'), ''),
  labelLines('function fillBattery(', l => l === '}', 'function fillBattery(){}'),
  labelLines('function collectBattery(', l => l === '}', 'function collectBattery(){return {battery:{}};}'),
  labelLines('function updateBatterySizingNote(', l => l === '}', 'function updateBatterySizingNote(){}'),
  labelLines('function batterySizingText(', l => l === '}', 'function batterySizingText(){return \'\';}'),
  labelLines("['batteryCapacityAh']", l => l.startsWith('if(batteryVoltageSelect)'), ''),
  lines('const CLIENT_MAX_MONITORS=', 'return (Number.isInteger(n)&&n>=1&&n<=255)?n:0;}'),
  line('function sensorKeyFromValue('),
  lines('function collectConfig(){', 'return cfg;}'),
  lines('window.loadConfig=function(', '};'),
].join('\n');

// ---------------------------------------------------------------------------
// The page's script read as code
// ---------------------------------------------------------------------------
// The functions that the page's script defines, each taken whole, and the names that a piece of it
// uses are found in its code alone: what a string, a template literal's text, a comment or a regular
// expression literal holds is not code, so a brace, a parenthesis or a word in one of them opens and
// closes nothing, and defines or names nothing.

// The words after which a slash opens a regular expression literal, as it does after an operator.
const BEFORE_REGEX = new Set(['return', 'typeof', 'instanceof', 'in', 'of', 'new', 'delete', 'void', 'throw',
                              'case', 'do', 'else', 'yield', 'await']);

// The text with what is not code blanked: each character inside a string, a template literal's text, a
// comment or a regular expression literal (with its flags) is a space, but a line break, which stays.
// What opens and closes each stays, and so does the code of each ${} of a template literal, with its
// braces. So each brace, parenthesis and word that is left is the code's, where it was. A slash after a
// value (a name, a number, a string, ")" or "]") divides; after "}", an operator or a word of
// BEFORE_REGEX, it opens a regular expression literal. One that is not closed stops the test, with the
// line in which it starts.
function codeOf(text) {
  const out = text.split('');
  const blank = (from, to) => { for (let k = from; k < to; k++) if (out[k] !== '\n') out[k] = ' '; };
  const n = text.length;
  const notClosed = (what, at) => {
    const from = text.lastIndexOf('\n', at) + 1;
    throw new Error(what + ' is not closed, in the line that starts ' + JSON.stringify(text.slice(from, from + 60)));
  };
  // The depth of braces at which each template literal that is open went into the code of a ${}.
  const templates = [];
  let depth = 0;
  let prev = 'op';
  let i = 0;
  // A template literal's text, from i to its closing backquote or to the next ${.
  const templateText = () => {
    const start = i;
    for (; i < n; i++) {
      if (text[i] === '\\') {
        i++;
      } else if (text[i] === '`') {
        blank(start, i);
        i++;
        prev = 'value';
        return;
      } else if (text[i] === '$' && text[i + 1] === '{') {
        blank(start, i + 1);
        templates.push(depth++);
        i += 2;
        prev = 'op';
        return;
      }
    }
    notClosed('a template literal', start);
  };
  while (i < n) {
    const c = text[i];
    if (c === '/' && text[i + 1] === '/') {
      const end = text.indexOf('\n', i) < 0 ? n : text.indexOf('\n', i);
      blank(i + 2, end);
      i = end;
    } else if (c === '/' && text[i + 1] === '*') {
      const end = text.indexOf('*/', i + 2);
      if (end < 0) notClosed('a comment', i);
      blank(i + 2, end);
      i = end + 2;
    } else if (c === '\'' || c === '"') {
      let j = i + 1;
      for (; j < n && text[j] !== c; j++) {
        if (text[j] === '\\') j++;
        else if (text[j] === '\n') notClosed('a string', i);
      }
      if (j >= n) notClosed('a string', i);
      blank(i + 1, j);
      i = j + 1;
      prev = 'value';
    } else if (c === '`') {
      i++;
      templateText();
    } else if (c === '/' && (prev === 'op' || prev === '}' || BEFORE_REGEX.has(prev))) {
      let j = i + 1;
      for (let inClass = false; j < n && (inClass || text[j] !== '/'); j++) {
        if (text[j] === '\\') j++;
        else if (text[j] === '\n') notClosed('a regular expression literal', i);
        else if (text[j] === '[') inClass = true;
        else if (text[j] === ']') inClass = false;
      }
      if (j >= n) notClosed('a regular expression literal', i);
      blank(i + 1, j);
      i = j + 1;
      const flags = i;
      while (i < n && /[A-Za-z]/.test(text[i])) i++;
      blank(flags, i);
      prev = 'value';
    } else if (/[\w$]/.test(c)) {
      let j = i;
      while (j < n && /[\w$]/.test(text[j])) j++;
      const word = text.slice(i, j);
      prev = BEFORE_REGEX.has(word) ? word : 'value';
      i = j;
    } else if (c === '}' && templates.length > 0 && templates[templates.length - 1] === depth - 1) {
      // The brace that closes a ${}: the template literal's text goes on.
      templates.pop();
      depth--;
      i++;
      templateText();
    } else {
      if (c === '{') depth++;
      else if (c === '}') depth--;
      if (!/\s/.test(c)) prev = c === ')' || c === ']' ? 'value' : (c === '}' ? '}' : 'op');
      i++;
    }
  }
  return out.join('');
}

// The index just after the bracket that closes the one at `at` of code (codeOf()), or -1 when none
// does.
function closing(code, at) {
  const pairs = { '(': ')', '[': ']', '{': '}' };
  const open = [];
  for (let i = at; i < code.length; i++) {
    const c = code[i];
    if (pairs[c]) {
      open.push(pairs[c]);
    } else if (c === ')' || c === ']' || c === '}') {
      if (open.pop() !== c) return -1;
      if (open.length === 0) return i + 1;
    }
  }
  return -1;
}

// Where a function that starts at `at` of code (past spaces) ends: one written with "function" or
// "async function", with a name or without, or an arrow function, with "async" or without. null when
// no function starts there, and -1 when one does that cannot be taken whole: an arrow function whose
// body is an expression, which no brace closes.
function functionAt(code, at) {
  const skip = i => { while (i < code.length && /\s/.test(code[i])) i++; return i; };
  const wordAt = i => (/^[A-Za-z_$][\w$]*/.exec(code.slice(i, i + 100)) || [''])[0];
  let i = skip(at);
  if (/^async\s*(?:function\b|\(|[A-Za-z_$])/.test(code.slice(i, i + 100))) i = skip(i + 'async'.length);
  if (wordAt(i) === 'function') {
    i = skip(i + 'function'.length);
    if (code[i] === '*') i = skip(i + 1);
    i = skip(i + wordAt(i).length);
    const params = code[i] === '(' ? closing(code, i) : -1;
    if (params < 0) return -1;
    i = skip(params);
    return code[i] === '{' ? closing(code, i) : -1;
  }
  if (code[i] === '(') i = closing(code, i);
  else if (wordAt(i) !== '') i += wordAt(i).length;
  else return null;
  if (i < 0) return null;
  i = skip(i);
  if (code.slice(i, i + 2) !== '=>') return null;
  i = skip(i + 2);
  return code[i] === '{' ? closing(code, i) : -1;
}

// The functions that code (codeOf()) defines at its top level, the least depth of brackets at which
// it defines one (for the page's script, inside the async function around all of it, which it calls
// at once): each declared, with "function NAME(" or "async function NAME(" where a statement may
// start (at the start of a line, or after ";", "{", "}" or a comment), and each given to window,
// "window.NAME=" with a function. A function defined inside another, and the name of a function
// expression (but one at the start of a line, which looks like a declaration here), are out of the
// reach of the rest of the script in a browser. They are left out: the test gives them no stand-in
// and takes no text of them, so that a call to one from elsewhere fails, as it would there. Each is
// {name, start, end, toWindow}: where its definition starts and ends in the text (with the ";" after
// a function given to window), end -1 when it cannot be taken whole, and whether it is given to
// window.
function definitions(code) {
  const depths = [];
  for (let i = 0, depth = 0; i < code.length; i++) {
    depths.push(depth);
    if ('([{'.includes(code[i])) depth++;
    else if (')]}'.includes(code[i])) depth--;
  }
  const found = [];
  for (const m of code.matchAll(/(?<=(?:^|[;{}\n]|\*\/)\s*)(?:async\s+)?function(?:\s*\*\s*|\s+)([A-Za-z_$][\w$]*)\s*\(/g)) {
    found.push({ name: m[1], start: m.index, end: functionAt(code, m.index), toWindow: false });
  }
  for (const m of code.matchAll(/(?<![\w$.])window\s*\.\s*([A-Za-z_$][\w$]*)\s*=(?![=>])/g)) {
    const end = functionAt(code, m.index + m[0].length);
    if (end !== null) {
      found.push({ name: m[1], start: m.index, end: end >= 0 && code[end] === ';' ? end + 1 : end,
                   toWindow: true });
    }
  }
  const top = Math.min(...found.map(d => depths[d.start]));
  return found.filter(d => depths[d.start] === top).sort((a, b) => a.start - b.start);
}

// The page's script, from <script> to </script>, and the functions that it defines.
const PAGE_SCRIPT = PAGE.slice(SCRIPT_AT + '<script>'.length, PAGE.lastIndexOf('</script>'));
const PAGE_DEFINITIONS = definitions(codeOf(PAGE_SCRIPT));

// The one definition of `name` in the page's script (definitions()), as its text: null when the
// script does not define it, and '' when it cannot be taken whole (the script defines it more than
// once, or it is an arrow function whose body is an expression).
function pageFunction(name) {
  const found = PAGE_DEFINITIONS.filter(d => d.name === name);
  if (found.length === 0) return null;
  return found.length === 1 && found[0].end >= 0 ? PAGE_SCRIPT.slice(found[0].start, found[0].end) : '';
}

// The names that code (codeOf()) uses, each once: those that may be the page's functions, called or
// handed on to be called (a timer's, say). A name after a point is another object's property
// ("els.toast.classList.add"), and is left out unless that object is window ("window.loadConfig").
function namesIn(code) {
  const names = new Set();
  let windowEnd = null;
  for (const m of code.matchAll(/((?<!\.)\.\s*)?(?<![\w$])([A-Za-z_$][\w$]*)/g)) {
    const property = m[1] !== undefined;
    if (!property || (windowEnd !== null && code.slice(windowEnd, m.index).trim() === '')) names.add(m[2]);
    windowEnd = !property && m[2] === 'window' ? m.index + m[0].length : null;
  }
  return [...names];
}

// Gives a context the page's own definition of each function that `code` uses, and in turn of each
// that those use, where the context lacks it and the page's script defines it (definitions()): taken
// whole from the script (pageFunction()) and run in the context, as the page has it. One that cannot
// be taken whole, or whose text does not compile alone, gets a stand-in that does nothing instead,
// and what it would use is not followed: a case that needs what it does then fails. A name that the
// script does not define as a function (the browser's confirm(), or a variable of the page) is left
// as the context has it.
function givePageFunctions(sandbox, code) {
  const names = namesIn(codeOf(code));
  const seen = new Set();
  while (names.length > 0) {
    const name = names.shift();
    if (seen.has(name)) continue;
    seen.add(name);
    const text = pageFunction(name);
    if (text === null || vm.runInContext('typeof ' + name, sandbox) !== 'undefined') continue;
    let compiles = text !== '';
    try {
      if (compiles) new vm.Script(text);
    } catch (e) {
      compiles = false;
    }
    if (compiles) {
      vm.runInContext(text, sandbox);
      names.push(...namesIn(codeOf(text)));
    } else {
      sandbox[name] = () => undefined;
    }
  }
}

// The page's other functions: each that its script defines (definitions()) and SCRIPT does not. The
// test gives each a stand-in that does nothing: the code that it runs may call one (a line that
// another change adds to updatePowerConfigInfo() or loadConfig(), say), and the label depends on none
// of them.
const STAND_INS = (() => {
  const run = new Set(definitions(codeOf(SCRIPT)).map(d => d.name));
  return [...new Set(PAGE_DEFINITIONS.map(d => d.name))].filter(name => !run.has(name));
})();

// The page's functions that its script gives to window. It gives each only when it comes to it, most
// after its wait for the server's first answer, and a browser has none of them before then.
const GIVEN_TO_WINDOW = new Set(PAGE_DEFINITIONS.filter(d => d.toWindow).map(d => d.name));

// ---------------------------------------------------------------------------
// Made-up elements, one for each id of the markup, with its value as the markup sets it
// ---------------------------------------------------------------------------

function attribute(attrs, name) {
  const m = new RegExp('\\b' + name + '="([^"]*)"').exec(attrs);
  return m ? m[1] : null;
}

// Whether a tag has an attribute that is written without a value, as "disabled" (not in the text
// of another attribute's value).
function booleanAttribute(attrs, name) {
  return new RegExp('\\s' + name + '(?=[\\s=]|$)').test(' ' + attrs.replace(/"[^"]*"/g, '""'));
}

// What an input of the given type holds when it is given a value, as a browser holds a value that a
// script sets. A text input holds any text but its line breaks. A number input holds only a number
// written as HTML writes one, and nothing for anything else ("70 W", " 70 ", "70,5", "+70", "70.",
// "Infinity"). What is typed into a number input can differ: Chrome drops the space and the letter
// of "70 W" as they are typed, and in English takes "70,5" for 705. Other inputs hold what they are
// given.
function inputValue(type, given) {
  const text = String(given);
  if (type === 'number') {
    return /^-?(\d+|\d*\.\d+)([eE][-+]?\d+)?$/.test(text) && Number.isFinite(Number(text)) ? text : '';
  }
  return type === null || type === 'text' ? text.replace(/[\r\n]/g, '') : text;
}

function markupElements() {
  const elements = {};
  const tagRe = /<([a-z0-9]+)\b([^>]*?)\sid="([^"]+)"([^>]*)>/g;
  let m;
  while ((m = tagRe.exec(MARKUP)) !== null) {
    const tag = m[1];
    const attrs = m[2] + ' ' + m[4];
    const id = m[3];
    if (elements[id]) continue;  // the first of two, as getElementById() gives
    // The listeners that the page's script gives it, by the event's type (fire(), below), and takes
    // back. One given {once: true} is taken back as it runs, as a browser does.
    const listeners = {};
    const el = { id: id, tagName: tag, attrs: attrs, value: '', checked: false, innerHTML: '', textContent: '',
                 style: {}, listeners: listeners,
                 addEventListener: (type, fn, options) => {
                   const once = e => { el.removeEventListener(type, fn); return fn(e); };
                   once.given = fn;
                   (listeners[type] = listeners[type] || []).push(options && options.once ? once : fn);
                 },
                 removeEventListener: (type, fn) => {
                   const at = (listeners[type] || []).findIndex(l => l === fn || l.given === fn);
                   if (at >= 0) listeners[type].splice(at, 1);
                 },
                 classList: { contains: () => false, add: () => {}, remove: () => {} },
                 querySelectorAll: () => [], querySelector: () => null };
    if (tag === 'input') {
      const type = attribute(attrs, 'type');
      let held = inputValue(type, attribute(attrs, 'value') || '');
      Object.defineProperty(el, 'value', { enumerable: true, get: () => held,
                                           set: given => { held = inputValue(type, given); } });
      el.checked = booleanAttribute(attrs, 'checked');
      el.disabled = booleanAttribute(attrs, 'disabled');
    } else if (tag === 'select') {
      const body = MARKUP.slice(tagRe.lastIndex, MARKUP.indexOf('</select>', tagRe.lastIndex));
      const options = [...body.matchAll(/<option value="([^"]*)"([^>]*)>/g)];
      const chosen = options.find(o => /\bselected\b/.test(o[2])) || options[0];
      el.value = chosen ? chosen[1] : '';
    }
    elements[id] = el;
  }
  return elements;
}

// A sensor card with a float switch, sensor number 1: what collectConfig() reads of it. Anything
// else it asks for is an empty input. Its id is the one that the page gives the first card that it
// makes (createSensorHtml(): "sensor-" and sensorCount, 0 for the first), for code that reads a
// card's place from its id, as the page's does for the alarm contacts.
function floatSwitchCard() {
  const values = { '.monitor-type': 'tank', '.sensor-type': '0', '.sensor-pin': '0', '.tank-num': '1',
                   '.tank-name': 'Tank 1', '.switch-mode': 'NO', '.pulses-per-rev': '1' };
  return {
    id: 'sensor-0',
    dataset: { sensorNumber: '1' },
    querySelector: sel => ({ value: values[sel] !== undefined ? values[sel] : '', checked: false,
                             classList: { contains: () => false } }),
  };
}

function makePage(wholePage) {
  const elements = markupElements();
  const toasts = [];
  const document = {
    getElementById: id => elements[id] || null,
    querySelectorAll: sel => (sel === '#sensorsContainer .sensor-card' ? [floatSwitchCard()] : []),
    querySelector: () => null,
  };
  const sandbox = {
    document: document,
    showToast: (text, error) => toasts.push({ text: text, error: !!error }),
    updateVinCalc: () => {},
    renderDailyTimeInfo: () => {},
    emailUtcMinutes: () => 300,
    loadContactsDirectory: () => {},
    autoOpenMsgSections: () => {},
    addSensor: () => { throw new Error('the test configs have no sensors to load'); },
    dirLoaded: true,
    sensorCount: 0,
  };
  // The sandbox's own entries come first: a stand-in is given only for a name that it lacks. The
  // page's whole script (wholePage, startWholePage()) gets none for a function that the page gives to
  // window (GIVEN_TO_WINDOW): until the script gives it, a call to it fails, as in a browser, and then
  // the page's own takes its place.
  STAND_INS.forEach(name => {
    if (!(name in sandbox) && !(wholePage && GIVEN_TO_WINDOW.has(name))) sandbox[name] = () => undefined;
  });
  sandbox.window = sandbox;
  vm.createContext(sandbox);
  vm.runInContext(SCRIPT, sandbox);
  // An id that the markup lacks (on a page without the label) gets an element of its own that the
  // page's code does not see: the checks that use it then fail, and the test goes on.
  const missing = {};
  const el = id => elements[id] || missing[id] ||
                   (missing[id] = { id: id, value: '', textContent: '', innerHTML: '', style: {}, listeners: {} });
  return {
    el: el,
    // What the browser does when a person types into an input or chooses in a select: the page's
    // listeners of that type on that element, each once, in the order they were given.
    fire: (id, type) => (el(id).listeners[type] || []).forEach(fn => fn({ type: type, target: el(id) })),
    toasts: toasts,
    // A constant of the page's script, or undefined when it has none.
    constant: name => vm.runInContext('typeof ' + name + ' === "undefined" ? undefined : ' + name, sandbox),
    loadConfig: c => sandbox.loadConfig(c),
    collectConfig: () => sandbox.collectConfig(),
    updatePowerConfigInfo: () => sandbox.updatePowerConfigInfo(),
    // Code run in the page's context: more of the page's code (its load code, (b2)), or a stand-in.
    run: code => vm.runInContext(code, sandbox),
  };
}

const PANEL_INPUTS = ['panelModel', 'panelWatts', 'panelVmp', 'panelImp', 'panelVoc', 'panelIsc', 'panelCount'];

// The page with a client that reads its SunSaver over RS-485, and the label's inputs as given.
function rs485Page(figures) {
  const page = makePage();
  page.el('powerSource').value = 'solar_modbus_mppt';
  page.el('batteryType').value = 'agm';
  page.el('voltageMonitor').value = 'rs485';
  page.updatePowerConfigInfo();
  setFigures(page, figures || {});
  return page;
}

function setFigures(page, figures) {
  const ids = { model: 'panelModel', watts: 'panelWatts', vmp: 'panelVmp', imp: 'panelImp', voc: 'panelVoc',
                isc: 'panelIsc', count: 'panelCount' };
  for (const key of Object.keys(figures)) page.el(ids[key]).value = figures[key];
}

// What collectConfig() makes of the inputs: the config's "solarPanel" as JSON text ('none' when the
// config has none), or the page's error when it saves nothing.
function collected(page) {
  const before = page.toasts.length;
  const cfg = page.collectConfig();
  if (!cfg) {
    const toast = page.toasts.slice(before).find(t => t.error);
    return 'refused: ' + (toast ? toast.text : '(no message)');
  }
  return cfg.solarPanel === undefined ? 'none' : JSON.stringify(cfg.solarPanel);
}

function figures(page) {
  return PANEL_INPUTS.map(id => page.el(id).value).join('|');
}

// How an element is shown: the display that the page's code gave its style, or until it gives one,
// the display that the element's style attribute gives in the markup ('' when that gives none: shown
// as its tag is). A made-up element has no style of its own until the page gives it one.
function shownAs(page, id) {
  if (page.el(id).style.display !== undefined) return page.el(id).style.display;
  const tag = new RegExp('<[a-z0-9]+\\b[^>]*\\sid="' + id + '"[^>]*>').exec(MARKUP);
  const style = tag ? /\sstyle="([^"]*)"/.exec(tag[0]) : null;
  const display = style ? /(?:^|;)\s*display:\s*([a-z-]+)/.exec(style[1]) : null;
  return display ? display[1] : '';
}

// Each of the inputs given, 'on' when it is enabled and 'off' when it is disabled.
function enabled(page, ids) {
  return ids.map(id => (page.el(id).disabled ? 'off' : 'on')).join(' ');
}
const PANEL_ON = PANEL_INPUTS.map(() => 'on').join(' ');
const PANEL_OFF = PANEL_INPUTS.map(() => 'off').join(' ');

// The config's "solarPanel" itself, or an empty object when the page saved nothing or no label.
function panelOf(page) {
  const cfg = page.collectConfig();
  return (cfg && cfg.solarPanel) || {};
}

// Bytes of the label as it stands in the config's JSON text, with the comma before its name.
function labelBytes(page) {
  return Buffer.byteLength(',"solarPanel":' + JSON.stringify(panelOf(page)));
}

// A config as the server holds it, with the label given (none when undefined).
function storedConfig(solarPanel, voltageMonitor) {
  const c = { productUid: 'com.example.fleet:tankalarm', deviceUid: 'dev:860322068056545', site: 'North Yard',
              deviceLabel: 'North Yard Client', sampleSeconds: 1800, dailyReportOffsetMinutes: 120,
              powerSupply: 'solar_modbus_mppt', solarCharger: { enabled: voltageMonitor === 'rs485' },
              voltageMonitor: voltageMonitor || 'rs485',
              batteryConfig: { enabled: true, batteryType: 1, batteryTypeName: 'agm', nominalVoltage: 12 },
              sensors: [] };
  if (solarPanel !== undefined) c.solarPanel = solarPanel;
  return c;
}

// ---------------------------------------------------------------------------
// (a) The block's markup
// ---------------------------------------------------------------------------

{
  // Hidden in its own markup, as the markup's voltage monitor is None: the page shows it once its
  // load code has run updatePowerConfigInfo() for the voltage monitor that the select holds then
  // (b2), and until then shows no block that the monitor would hide.
  const blocks = MARKUP.split('id="solarPanelSection"').length - 1;
  checkEq('(a) one solar panel block', blocks, 1);
  const tag = /<div id="solarPanelSection" style="([^"]*)">/.exec(MARKUP);
  check('(a) the block is hidden in its markup', tag !== null && tag[1].startsWith('display:none;'), tag && tag[1]);
  // Inside the form, before the sensors.
  const at = MARKUP.indexOf('id="solarPanelSection"');
  check('(a) the block is in the form',
        at > MARKUP.indexOf('<form id="generatorForm">') && at < MARKUP.indexOf('</form>'));
  check('(a) the block comes before the sensors', at < MARKUP.indexOf('<h3>Sensors</h3>'));
  // The page says where the figures come from and what the server does with them.
  const block = at < 0 ? '' : MARKUP.slice(at, MARKUP.indexOf('<h3>Sensors</h3>', at));
  check('(a) the block says the figures are on the label sticker', block.includes('label sticker'));
  check('(a) the block says what the server judges', block.includes('weak or too small for its site'));
  // Its inputs are the label's seven, each of which the page disables while the block is hidden (b).
  checkEq('(a) the inputs in the block', (block.match(/<input\b[^>]*>/g) || [])
    .map(tag => (/\sid="([^"]+)"/.exec(tag) || [null, '(no id)'])[1]).join(' '), PANEL_INPUTS.join(' '));
  // Each figure has its input in the block, with a label and a tooltip that says what it is.
  for (const id of PANEL_INPUTS) {
    const field = new RegExp('<label class="field"><span>([^<]+)<span class="tooltip-icon" tabindex="0" ' +
                             'data-tooltip="([^"]+)">\\?</span></span><input id="' + id + '"([^>]*)>').exec(block);
    check('(a) ' + id + ' has a label and a tooltip in the block', field !== null);
    const attrs = field ? field[3] : '';
    if (id === 'panelModel') {
      // A text input that takes up to 40 characters, as collectSolarPanel() keeps.
      check('(a) panelModel is a text input of up to 40 characters',
            attribute(attrs, 'type') === 'text' && attribute(attrs, 'maxlength') === '40', attrs);
    } else {
      // A text input that brings up a keypad for numbers, of which the browser checks nothing: the
      // page reads what was typed, and says what is wrong with it (f). A number input gave the page
      // nothing for "70 W" or "1e", and Chrome in English took "70,5" typed into one for 705.
      check('(a) ' + id + ' is a text input with a keypad for numbers',
            attribute(attrs, 'type') === 'text' && attribute(attrs, 'inputmode') === 'decimal', attrs);
      check('(a) ' + id + ' has nothing that the browser checks',
            ['min', 'max', 'step', 'pattern', 'maxlength', 'minlength'].every(a => attribute(attrs, a) === null) &&
            !booleanAttribute(attrs, 'required'), attrs);
    }
    // The input is not disabled in its markup, though the block is hidden there: a browser that
    // brings the page back from its history (Back, when it has not kept the page in its
    // back/forward cache, or a tab that it restores) gives nothing back to an input that its markup
    // disables, and the figures typed would be lost (b2). The page's load code disables it while the
    // block is hidden (b).
    check('(a) ' + id + ' is not disabled in its markup', field !== null && !booleanAttribute(attrs, 'disabled'),
          attrs);
    // Each id once in the page.
    checkEq('(a) ' + id + ' once in the page', PAGE.split('id="' + id + '"').length - 1, 1);
  }
}

{
  // The made-up inputs hold what they are given as a browser's do (markupElements()), so that what
  // this test types into one is what the page reads from it: a number input, as the figures were,
  // holds only a number, and a text input any text but its line breaks.
  const page = makePage();
  const number = /<input id="([^"]+)" type="number"/.exec(MARKUP);
  const text = /<input id="([^"]+)" type="text"/.exec(MARKUP);
  check('(a) the markup has a number input and a text input', number !== null && text !== null);
  const held = (input, given) => { page.el(input[1]).value = given; return page.el(input[1]).value; };
  const numbers = ['70', '-2.5', '.5', '1e1', '70 W', ' 70 ', '70,5', '+70', '70.', 'Infinity', '1e999', 'x'];
  checkEq('(a) a made-up number input', number ? numbers.map(v => held(number, v)).join('|') : '',
          '70|-2.5|.5|1e1||||||||');
  const texts = ['70 W', ' 70 ', '70,5', 'two', '7\r\n0'];
  checkEq('(a) a made-up text input', text ? texts.map(v => held(text, v)).join('|') : '', '70 W| 70 |70,5|two|70');
}

// ---------------------------------------------------------------------------
// (b) Shown only for the RS485 voltage monitor, by updatePowerConfigInfo()
// ---------------------------------------------------------------------------

{
  const page = makePage();
  const block = page.el('solarPanelSection');
  // While the block is hidden its inputs are disabled, from the page's load code on (basicInit(),
  // which runs updatePowerConfigInfo() first once the server's first answer has come, (b2)): the
  // browser checks no disabled input before a save, and a model longer than its maxlength (from a
  // stored or imported config, once edited) would stop the save with no word of why, as the browser
  // cannot show its message on a hidden input. Shown, they are enabled.
  page.updatePowerConfigInfo();
  checkEq('(b) the inputs once the load code has run, before the voltage monitor is chosen',
          enabled(page, PANEL_INPUTS), PANEL_OFF);
  // Each choice of the voltage monitor, and back: only RS485 reads the SunSaver, whose polls give
  // the panel's days.
  for (const [monitor, shown] of [['none', 'none'], ['rs485', 'block'], ['vin-divider', 'none'], ['rs485', 'block'],
                                  ['none', 'none']]) {
    page.el('voltageMonitor').value = monitor;
    page.updatePowerConfigInfo();
    checkEq('(b) the block with the voltage monitor ' + monitor, block.style.display, shown);
    checkEq('(b) its inputs with the voltage monitor ' + monitor, enabled(page, PANEL_INPUTS),
            shown === 'block' ? PANEL_ON : PANEL_OFF);
  }
  // The power source and the battery do not matter.
  page.el('voltageMonitor').value = 'rs485';
  page.el('powerSource').value = 'grid';
  page.el('batteryType').value = 'none';
  page.updatePowerConfigInfo();
  checkEq('(b) the block with RS485 on grid power, without a battery', block.style.display, 'block');
  checkEq('(b) ... and its inputs', enabled(page, PANEL_INPUTS), PANEL_ON);
}

// ---------------------------------------------------------------------------
// (b2) A form that the browser gives back, and the page's load code
// ---------------------------------------------------------------------------
// A browser that brings the page back from its history (Back, when it has not kept the page in its
// back/forward cache, or a tab that it restores) gives back what each control held when the page was
// left, and runs no handler for it: the selects' choices, and what was typed into each input. It does
// so only after the page's load event, just before pageshow, when the page's script has started, and
// gives nothing back to an input that is disabled at that moment (Chromium 157, run on the page
// itself; other browsers were not tried). So the page's load code, basicInit(), which runs
// updatePowerConfigInfo() first, must not start before then: run on the markup's voltage monitor, it
// would disable the panel's inputs, and the figures typed would be lost. What holds it back is the
// wait at the top of the page's script, `await loadPauseState();`, for the server's first answer to
// /api/clients: at once on Back when the browser has that answer in its cache, otherwise when the
// Opta answers. Until then the block is hidden, as its markup has it, its inputs holding what was
// given back, and a save is stopped with a word of why: the form has no handler of its own yet, and
// the browser would load the page again, empty. Then the block is shown, with its inputs enabled and
// the figures given back, for the RS485 monitor given back, and hidden, with its inputs disabled and
// the figures kept, for another; and the battery's fields, and the power section's others, follow
// what was given back. The first case runs the page's whole script in that order
// (startWholePage()); the others run basicInit() on a form given back before it, as the browser has
// left the form by then (startGivenBack()).

// basicInit() as the page has it, from its first line to the brace that closes it (pageFunction()).
function basicInitText() {
  const head = 'async function basicInit(){';
  const start = PAGE.indexOf(head);
  if (start < 0 || PAGE.indexOf(head, start + 1) >= 0) throw new Error('expected one ' + head);
  const text = pageFunction('basicInit');
  if (!text) throw new Error('basicInit() cannot be taken whole');
  return text;
}

// The page as basicInit() finds it once the server's first answer has come: the browser has given
// back what each control held when the page was left (`left`), to each but an input that its markup
// disables, as nothing of the page's script has disabled one before then. basicInit() is then started
// alone, with the server's answers as `server` gives them (code run in the page's context, as
// fetch()), and the client in the address as `uid` gives it (none when it is not given). Of what
// basicInit() calls, populateRelayTargets() and addSensor() are stand-ins that do nothing, and so is
// fetchClientConfig(), but for a client in the address, which gets the page's own, with
// startCommissioning().
function startGivenBack(left, server, uid) {
  const page = makePage();
  page.run(basicInitText());
  page.run('populateRelayTargets=()=>{};addSensor=()=>{};fetchClientConfig=async()=>{};');
  if (uid) page.run(line('window.fetchClientConfig=') + '\n' + line('function startCommissioning('));
  page.run('fetch=' + server + ';getQueryParam=n=>n==="uid"?' + JSON.stringify(uid || '') + ':"";');
  for (const id of Object.keys(left)) {
    const el = page.el(id);
    if (el.tagName === 'input' && booleanAttribute(el.attrs, 'disabled')) continue;
    el.value = left[id];
  }
  return { page: page, done: page.run('basicInit()') };
}

// The server's answer to the page's list of clients.
const SERVER_ANSWERS = 'async u=>u.startsWith("/api/client?")?{status:404,ok:false,text:async()=>noConfigWords}:' +
                       '{json:async()=>({srv:{pu:"com.example.fleet:tankalarm",cf:"fleet"},cs:[]})}';

// The page's whole script (from <script> to </script>), as a browser starts it on a page that it
// brings back from its history: on the markup's values, with stand-ins for what the script reads of
// the browser (a session in localStorage, the address, timers and the document's listeners, none of
// which fire), the window's listeners kept for giveBack(), and a fetch() that answers nothing until
// the case gives the server's list of clients to a request (requests, in the order the page made
// them, each with answer()). A function that the page gives to window has no stand-in until the
// script gives it (makePage()), as in a browser. giveBack() then does what Chromium does just before
// pageshow: it gives
// `left` back to each control but an input that is disabled at that moment, and fires pageshow.
// submit() does what the browser does when Save is pressed, or Enter in one of the form's fields,
// with the form's required fields filled: it gives a submit event to the form's listeners, in the
// order they were given, and says whether one of them stopped the browser from loading the form's
// address (the page itself, as the form has no action, with nothing of the form, as its inputs have
// no names). Each toast that the page's own showToast() shows is kept, in order (toasts).
function startWholePage() {
  const page = makePage(true);
  const toasts = [];
  Object.defineProperty(page.el('toast'), 'innerText', { get: () => toasts[toasts.length - 1] || '',
                                                         set: text => { toasts.push(String(text)); } });
  const g = page.run('this');
  g.localStorage = { getItem: () => 'x', setItem: () => {}, removeItem: () => {} };
  g.Headers = Headers;
  g.URLSearchParams = URLSearchParams;
  g.location = { search: '', pathname: '/config-generator', href: '' };
  g.setInterval = () => 0;
  g.setTimeout = () => 0;
  g.clearTimeout = () => {};
  g.document.addEventListener = () => {};
  const listeners = {};
  g.addEventListener = (type, fn) => { (listeners[type] = listeners[type] || []).push(fn); };
  const requests = [];
  const clients = { srv: { pu: 'com.example.fleet:tankalarm', cf: 'fleet' }, cs: [] };
  g.fetch = url => new Promise(resolve => requests.push({ url: String(url), answer: () => resolve({
    ok: true, status: 200, json: async () => clients }) }));
  const started = { error: null };
  Promise.resolve(page.run(PAGE_SCRIPT)).catch(e => { started.error = e; });
  return {
    page: page,
    requests: requests,
    giveBack: left => {
      for (const id of Object.keys(left)) {
        const el = page.el(id);
        if (el.tagName === 'input' && el.disabled) continue;
        el.value = left[id];
      }
      (listeners.pageshow || []).forEach(fn => fn({ type: 'pageshow', persisted: false }));
    },
    submit: () => {
      const form = page.el('generatorForm');
      const event = { type: 'submit', target: form, defaultPrevented: false,
                      preventDefault: () => { event.defaultPrevented = true; } };
      (form.listeners.submit || []).slice().forEach(fn => fn(event));
      return event.defaultPrevented ? 'stopped' : 'the page loaded again, empty';
    },
    toasts: toasts,
    error: () => started.error,
  };
}

// A turn of node's loop, in which the promises that are due run.
const tick = () => new Promise(resolve => setImmediate(resolve));

// What a person left: an RS485 client on a 100 Ah AGM battery, the KC70's label partly typed.
const LEFT = { siteName: 'North Yard', deviceLabel: 'Pump 3', powerSource: 'solar_modbus_mppt', batteryType: 'agm',
               batteryCapacityAh: '100', voltageMonitor: 'rs485', panelModel: 'Kyocera KC70', panelWatts: '70',
               panelVmp: '16.9', panelCount: '1' };
const LEFT_FIGURES = 'Kyocera KC70|70|16.9||||1';

// What the page says of a save made before the server's first answer.
const LOADING = 'The page is still loading, so nothing was saved. Try again in a moment.';

WAITING.push(['(b2)', async () => {
  {
    // The page's whole script, in the browser's order: it starts on the markup's values and waits for
    // the server's first answer; the form is given back (pageshow); then that answer comes.
    const { page, requests, giveBack, submit, toasts, error } = startWholePage();
    for (let i = 0; i < 5; i++) await tick();
    giveBack(LEFT);
    for (let i = 0; i < 5; i++) await tick();
    // The server has not answered yet: the script waits at its first request, and the block is as
    // its markup has it, hidden, its inputs enabled and holding what was given back.
    checkEq('(b2) the page\'s whole script, given back with RS485, before the server answers: its requests',
            requests.map(r => r.url).join(' '), '/api/clients?summary=1');
    checkEq('(b2) ... the block', shownAs(page, 'solarPanelSection'), 'none');
    checkEq('(b2) ... its inputs', enabled(page, PANEL_INPUTS), PANEL_ON);
    checkEq('(b2) ... its figures', figures(page), LEFT_FIGURES);
    checkEq('(b2) ... no note', noteOf(page), '');
    // Save pressed then, or Enter in a field, once and again: the form has no handler of its own yet
    // (submitConfig()), and the browser would load the page again, empty. The page stops each save and
    // says why, in red, and keeps what was given back.
    for (const time of ['once', 'again']) {
      const before = toasts.length;
      checkEq('(b2) ... Save pressed ' + time + ' before the answer', submit(), 'stopped');
      checkEq('(b2) ... what the page says', toasts.slice(before).join(' / ') + ' | ' + page.el('toast').style.background,
              LOADING + ' | #dc2626');
    }
    checkEq('(b2) ... no more asked of the server, the figures kept', requests.length + ' ' + figures(page),
            '1 ' + LEFT_FIGURES);
    // The server's first answer: the script goes on to basicInit(), which shows the block for the
    // RS485 monitor given back before it waits for its own request (left unanswered here: the cases
    // below follow basicInit() to its end).
    if (requests.length > 0) requests[0].answer();
    for (let i = 0; i < 20; i++) await tick();
    checkEq('(b2) ... once the server\'s first answer has come: the block', shownAs(page, 'solarPanelSection'),
            'block');
    checkEq('(b2) ... its inputs', enabled(page, PANEL_INPUTS), PANEL_ON);
    checkEq('(b2) ... its figures', figures(page), LEFT_FIGURES);
    check('(b2) ... the note', noteOf(page).startsWith('Warning: this battery is too big for the panel.'),
          noteOf(page));
    checkEq('(b2) ... the label saved', collected(page), '{"model":"Kyocera KC70","watts":70,"vmp":16.9,"count":1}');
    checkEq('(b2) ... the battery saved', batteryCollected(page),
            '{"enabled":true,"batteryType":1,"batteryTypeName":"agm","nominalVoltage":12,"capacityAh":100}');
    checkEq('(b2) ... basicInit()\'s own request, waiting',
            requests.slice(1).filter(r => r.url === '/api/clients?summary=1').length, 1);
    // Save pressed now is the page's own (submitConfig()), and the stop above says nothing more: with
    // no Device UID given back, the page asks for one.
    const before = toasts.length;
    checkEq('(b2) ... Save pressed once the answer has come', submit(), 'stopped');
    checkEq('(b2) ... what the page says', toasts.slice(before).join(' / '), 'Device UID is required to send config');
    check('(b2) ... the script ran with no error', error() === null, String(error() && (error().stack || error())));
  }
  {
    const { page, done } = startGivenBack(LEFT, SERVER_ANSWERS);
    await done;
    checkEq('(b2) given back with RS485: the load code ran to its end', page.el('productUid').value,
            'com.example.fleet:tankalarm');
    checkEq('(b2) ... the block', shownAs(page, 'solarPanelSection'), 'block');
    checkEq('(b2) ... its inputs', enabled(page, PANEL_INPUTS), PANEL_ON);
    checkEq('(b2) ... its figures', figures(page), LEFT_FIGURES);
    check('(b2) ... the note', noteOf(page).startsWith('Warning: this battery is too big for the panel.'),
          noteOf(page));
    checkEq('(b2) ... the label saved', collected(page), '{"model":"Kyocera KC70","watts":70,"vmp":16.9,"count":1}');
    checkEq('(b2) ... the battery saved', batteryCollected(page),
            '{"enabled":true,"batteryType":1,"batteryTypeName":"agm","nominalVoltage":12,"capacityAh":100}');
  }
  {
    // A client in the address that the server holds no config for: the page starts a new one
    // (startCommissioning()), with what was given back.
    const { page, done } = startGivenBack(LEFT, SERVER_ANSWERS, 'dev:860322068056545');
    await done;
    check('(b2) given back with RS485 and a new client in the address: the page says so',
          page.toasts.some(t => t.text.startsWith('No stored configuration for dev:860322068056545 yet.')),
          JSON.stringify(page.toasts));
    checkEq('(b2) ... the block', shownAs(page, 'solarPanelSection') + ' ' + enabled(page, PANEL_INPUTS),
            'block ' + PANEL_ON);
    checkEq('(b2) ... the label saved', collected(page), '{"model":"Kyocera KC70","watts":70,"vmp":16.9,"count":1}');
  }
  for (const monitor of ['none', 'vin-divider']) {
    const { page, done } = startGivenBack(Object.assign({}, LEFT, { voltageMonitor: monitor }), SERVER_ANSWERS);
    await done;
    checkEq('(b2) given back with the voltage monitor ' + monitor + ': the block',
            shownAs(page, 'solarPanelSection'), 'none');
    checkEq('(b2) ... its inputs', enabled(page, PANEL_INPUTS), PANEL_OFF);
    checkEq('(b2) ... its figures, kept', figures(page), LEFT_FIGURES);
    checkEq('(b2) ... no label saved', collected(page), 'none');
    checkEq('(b2) ... no note', noteOf(page), '');
    checkEq('(b2) ... the Vin divider\'s section', shownAs(page, 'vinConfigSection'),
            monitor === 'vin-divider' ? 'block' : 'none');
  }
  for (const [type, literal] of [
    ['none', '{"enabled":false,"batteryType":0,"batteryTypeName":"none","nominalVoltage":0}'],
    ['lipo', '{"enabled":true,"batteryType":7,"batteryTypeName":"lipo","nominalVoltage":0}']]) {
    const left = Object.assign({}, LEFT, { powerSource: 'solar', batteryType: type, batteryModel: 'Optima D31T' });
    const { page, done } = startGivenBack(left, SERVER_ANSWERS);
    await done;
    checkEq('(b2) given back with the battery ' + type + ': the capacity and the model',
            shownAs(page, 'batteryCapacityField') + ' ' + shownAs(page, 'batteryModelField'), 'none none');
    checkEq('(b2) ... their inputs, and what they hold', enabled(page, BATTERY_INPUTS) + ' ' + batteryInputs(page),
            'off off 100|Optima D31T');
    checkEq('(b2) ... not saved', batteryCollected(page), literal);
    checkEq('(b2) ... the solar-only section', shownAs(page, 'solarOnlyConfigSection'),
            type === 'none' ? 'block' : 'none');
  }
  {
    // Nothing given back: a page opened as new.
    const { page, done } = startGivenBack({}, SERVER_ANSWERS);
    await done;
    checkEq('(b2) a new page: the block and its inputs', shownAs(page, 'solarPanelSection') + ' ' +
            enabled(page, PANEL_INPUTS), 'none ' + PANEL_OFF);
    checkEq('(b2) ... the battery\'s inputs', enabled(page, BATTERY_INPUTS), 'on on');
    checkEq('(b2) ... nothing saved of the panel or the battery', collected(page) + ' ' + batteryCollected(page),
            'none {"enabled":true,"batteryType":1,"batteryTypeName":"agm","nominalVoltage":12}');
  }
}]);

// ---------------------------------------------------------------------------
// (c) The page keeps to the limits of panelday::labelWatts()
// ---------------------------------------------------------------------------

{
  const constant = headerConstant;
  const page = makePage();
  // The most watts in all (rated power times the number of panels), and the most panels.
  checkEq('(c) the page\'s total watts are the header\'s WATTS_MAX', page.constant('SOLAR_PANEL_WATTS_MAX'),
          constant('WATTS_MAX'));
  checkEq('(c) the page\'s most panels are the header\'s PANELS_MAX', page.constant('SOLAR_PANELS_MAX'),
          constant('PANELS_MAX'));
  // The other figures are at most what the header takes as a voltage or a current.
  checkEq('(c) VOLTS_MAX', page.constant('SOLAR_PANEL_FIGURE_MAX'), constant('VOLTS_MAX'));
  checkEq('(c) AMPS_MAX', page.constant('SOLAR_PANEL_FIGURE_MAX'), constant('AMPS_MAX'));
  // The model's length, as the input's maxlength (a).
  checkEq('(c) the model\'s length', page.constant('SOLAR_PANEL_MODEL_MAX'), 40);
  // The least: labelWatts() sums the panels in whole tenths of a watt, as the page does, and rounds
  // the total half up, so that under half a watt in all is 0 W, no label, which the page refuses (f).
  // The header's suite runs it on every label within the page's limits
  // (testLabelWattsAsThePageSumsThem()).
  check('(c) labelWatts() sums whole tenths', HEADER_TEXT.includes('const uint32_t tenths = (uint32_t)lround(each * 10.0) * count;'));
  check('(c) labelWatts() rounds the total half up', HEADER_TEXT.includes('return (uint16_t)((tenths + 5UL) / 10UL);'));
}

// ---------------------------------------------------------------------------
// (d) loadConfig() fills the block from a stored config, and empties it for a config without one
// ---------------------------------------------------------------------------

{
  const page = makePage();
  const kc70 = { model: 'Kyocera KC70', watts: 70, vmp: 16.9, imp: 4.14, voc: 21.5, isc: 4.35, count: 2 };
  page.loadConfig(storedConfig(kc70));
  checkEq('(d) every figure of the label', figures(page), 'Kyocera KC70|70|16.9|4.14|21.5|4.35|2');
  checkEq('(d) the block is shown for the stored RS485 voltage monitor', page.el('solarPanelSection').style.display,
          'block');
  // The form is never reset: a client without a label must not keep the last client's figures,
  // which the next save would send as its own.
  page.loadConfig(storedConfig(undefined));
  checkEq('(d) a config without a label empties the block', figures(page), '||||||');
  // A label with only its rated power: the number of panels is left empty, which counts as 1.
  page.loadConfig(storedConfig({ watts: 100 }));
  checkEq('(d) a label with only its rated power', figures(page), '|100|||||');
  // What is not a label, or not a figure, leaves the inputs empty.
  for (const [name, value] of [['null', null], ['a number', 70], ['a text', 'KC70'], ['a list', [{ watts: 70 }]]]) {
    page.loadConfig(storedConfig(kc70));
    page.loadConfig(storedConfig(value));
    checkEq('(d) a "solarPanel" that is ' + name, figures(page), '||||||');
  }
  page.loadConfig(storedConfig({ model: { name: 'KC70' }, watts: true, vmp: null, count: 3 }));
  checkEq('(d) members that are not figures', figures(page), '||||||3');
  // A figure written as text, by hand, is shown as it is, in a text input, and the next save takes
  // it as it would take it typed (h): as a number, or refused with what is wrong with it.
  page.loadConfig(storedConfig({ watts: '70' }));
  checkEq('(d) a rated power written as text', figures(page), '|70|||||');
  for (const [name, label, shown] of [['"70 W"', { watts: '70 W' }, '|70 W|||||'],
                                      ['" 70 "', { watts: ' 70 ' }, '| 70 |||||'],
                                      ['"70,5"', { watts: '70,5' }, '|70,5|||||'],
                                      ['70 with a count of "two"', { watts: 70, count: 'two' }, '|70|||||two']]) {
    page.loadConfig(storedConfig(label));
    checkEq('(d) a rated power of ' + name, figures(page), shown);
  }
  // The server writes some figures back with 7 digits (8.4 as 8.400001): each is shown rounded as
  // the save rounds it, a tenth of a watt or a hundredth of a volt or an ampere.
  page.loadConfig(storedConfig({ watts: 8.400001, vmp: 8.059999, imp: 4.139999, voc: 21.50001, isc: 4.350001,
                                 count: 1 }));
  checkEq('(d) figures as the server writes them back', figures(page), '|8.4|8.06|4.14|21.5|4.35|1');
  // A count that is no whole number is shown as it is, for the save to refuse (f), not rounded
  // into one.
  page.loadConfig(storedConfig({ watts: 70, count: 2.5 }));
  checkEq('(d) a count of 2.5', figures(page), '|70|||||2.5');
  // The block is hidden for a client without the RS485 voltage monitor, its figures filled all the
  // same (a client changed by hand, say), and the next save leaves them out (f).
  page.loadConfig(storedConfig(kc70, 'vin-divider'));
  checkEq('(d) the block is hidden for a Vin divider', page.el('solarPanelSection').style.display, 'none');
  checkEq('(d) ... with the stored figures in it', figures(page), 'Kyocera KC70|70|16.9|4.14|21.5|4.35|2');
}

// ---------------------------------------------------------------------------
// (e) collectConfig() writes "solarPanel" from the block: numbers as numbers, the count whole
// ---------------------------------------------------------------------------

{
  // Nothing entered: no label in the config, and the config is saved.
  checkEq('(e) nothing entered', collected(rs485Page()), 'none');
  checkEq('(e) only spaces', collected(rs485Page({ model: '  ', watts: ' ' })), 'none');
  // The rated power alone: one panel.
  checkEq('(e) the rated power alone', collected(rs485Page({ watts: '70' })), '{"watts":70,"count":1}');
  // Every figure, in the order of the label, and the number of panels.
  const full = { model: 'Kyocera KC70', watts: '70', vmp: '16.9', imp: '4.14', voc: '21.5', isc: '4.35', count: '2' };
  checkEq('(e) every figure', collected(rs485Page(full)),
          '{"model":"Kyocera KC70","watts":70,"vmp":16.9,"imp":4.14,"voc":21.5,"isc":4.35,"count":2}');
  {
    const page = rs485Page(full);
    const cfg = page.collectConfig();
    const p = cfg && cfg.solarPanel;
    check('(e) the figures are numbers',
          p && ['watts', 'vmp', 'imp', 'voc', 'isc', 'count'].every(k => typeof p[k] === 'number'));
    check('(e) the count is a whole number', p && Number.isInteger(p.count));
    // The rest of the config is as before: the charger's settings say RS485.
    check('(e) the rest of the config', cfg && cfg.solarCharger.enabled === true && cfg.voltageMonitor === 'rs485' &&
          cfg.sensors.length === 1);
  }
  // Some of the figures: those left empty are left out.
  checkEq('(e) the rated power and Voc', collected(rs485Page({ watts: '100', voc: '22.6' })),
          '{"watts":100,"voc":22.6,"count":1}');
  // Spaces around a figure, a count written as 3.0 or 1e1, and figures rounded to what a label gives
  // (a tenth of a watt, a hundredth of a volt or an ampere).
  checkEq('(e) spaces and rounding',
          collected(rs485Page({ watts: ' 70.04 ', vmp: '16.904', imp: '4.146', count: '3.0' })),
          '{"watts":70,"vmp":16.9,"imp":4.15,"count":3}');
  checkEq('(e) a count of 1e1', collected(rs485Page({ watts: '50', count: '1e1' })), '{"watts":50,"count":10}');
  checkEq('(e) a figure as the server writes it back (8.400001)',
          collected(rs485Page({ watts: '8.400001', vmp: '8.059999' })), '{"watts":8.4,"vmp":8.06,"count":1}');
  // The limits of panelday::labelWatts() themselves are a label.
  checkEq('(e) 20000 W on one panel', collected(rs485Page({ watts: '20000' })), '{"watts":20000,"count":1}');
  checkEq('(e) 100 panels of 200 W', collected(rs485Page({ watts: '200', count: '100' })), '{"watts":200,"count":100}');
  checkEq('(e) 200 V and 200 A', collected(rs485Page({ watts: '70', vmp: '200', imp: '200', voc: '200', isc: '200' })),
          '{"watts":70,"vmp":200,"imp":200,"voc":200,"isc":200,"count":1}');
  // The model: spaces at its ends and control characters are dropped, and it is cut to 40
  // characters, a character that takes two places in a JavaScript text counting once and never cut
  // in two.
  checkEq('(e) the model trimmed, its tab dropped', collected(rs485Page({ model: ' KC\t70 ', watts: '70' })),
          '{"model":"KC70","watts":70,"count":1}');
  checkEq('(e) a model of 50 letters', collected(rs485Page({ model: 'A'.repeat(50), watts: '70' })),
          '{"model":"' + 'A'.repeat(40) + '","watts":70,"count":1}');
  {
    const model = String(panelOf(rs485Page({ model: '\u{1F31E}'.repeat(45), watts: '70' })).model);
    checkEq('(e) a model of 45 suns, cut to 40', Array.from(model).length, 40);
    check('(e) ... none of them cut in two', !/[\uD800-\uDFFF]/.test(model.replace(/\u{1F31E}/gu, '')));
  }
  // A model with quotes and a backslash goes as JSON escapes them.
  checkEq('(e) quotes in the model', collected(rs485Page({ model: 'KC "70" \\ B', watts: '70' })),
          '{"model":"KC \\"70\\" \\\\ B","watts":70,"count":1}');
}

// ---------------------------------------------------------------------------
// (f) Figures the page does not save, with what it says
// ---------------------------------------------------------------------------

{
  const refused = (name, figuresGiven, message) => checkEq('(f) ' + name, collected(rs485Page(figuresGiven)),
                                                          'refused: Solar panel: ' + message);
  const noPower = 'enter the rated power from its label, or clear the other panel figures.';
  // Other figures without the rated power: they would be lost, and nothing could be judged.
  refused('a model without the rated power', { model: 'KC70' }, noPower);
  refused('Voc without the rated power', { voc: '21.5' }, noPower);
  refused('a count without the rated power', { count: '2' }, noPower);
  // The rated power: a number above 0, at most WATTS_MAX (also after rounding to a tenth).
  const badPower = 'the rated power must be a number of watts above 0 and at most 20000.';
  for (const watts of ['0', '-70', '0.04', '20000.1', '1e6', 'seventy', 'Infinity']) {
    refused('a rated power of ' + watts, { watts: watts }, badPower);
  }
  // The number of panels: whole, 1 to PANELS_MAX.
  const badCount = 'the number of panels must be a whole number from 1 to 100.';
  for (const count of ['0', '101', '1.5', '-1', 'two', '256']) {
    refused('a count of ' + count, { watts: '70', count: count }, badCount);
  }
  // Rated power times the number of panels over WATTS_MAX: the server would judge against nothing.
  refused('100 panels of 200.1 W', { watts: '200.1', count: '100' },
          '100 panels of 200.1 W come to more than the 20000 W in all that the server judges.');
  refused('2 panels of 10000.1 W', { watts: '10000.1', count: '2' },
          '2 panels of 10000.1 W come to more than the 20000 W in all that the server judges.');
  // Vmp, Imp, Voc, Isc: a number above 0, at most 200.
  for (const [key, name] of [['vmp', 'Vmp'], ['imp', 'Imp'], ['voc', 'Voc'], ['isc', 'Isc']]) {
    for (const value of ['-1', '0', '0.004', '200.01', 'x']) {
      const given = { watts: '70' };
      given[key] = value;
      refused(name + ' of ' + value, given, name + ' must be a number above 0 and at most 200.');
    }
  }
  // Figures that no label has: swapped, as like as not.
  refused('Vmp above Voc', { watts: '70', vmp: '21.5', voc: '16.9' },
          'Vmp is above Voc. On the label Vmp is the lower of the two.');
  refused('Imp above Isc', { watts: '70', imp: '4.35', isc: '4.14' },
          'Imp is above Isc. On the label Imp is the lower of the two.');
  // Equal is not refused, nor is either of a pair alone.
  checkEq('(f) Vmp equal to Voc', collected(rs485Page({ watts: '70', vmp: '20', voc: '20' })),
          '{"watts":70,"vmp":20,"voc":20,"count":1}');
  checkEq('(f) Imp without Isc', collected(rs485Page({ watts: '70', imp: '9' })), '{"watts":70,"imp":9,"count":1}');
  // A decimal comma (digits, one comma and one or two digits after it) is read as a point, as a
  // phone's keypad for numbers may offer only a comma (v): the figure is saved as with a point.
  for (const [watts, saved] of [['70,5', 70.5], ['0,5', 0.5], [',5', 0.5], [' 70,5 ', 70.5], ['199,99', 200]]) {
    checkEq('(f) a rated power of ' + JSON.stringify(watts) + ', saved', collected(rs485Page({ watts: watts })),
            JSON.stringify({ watts: saved, count: 1 }));
  }
  for (const [key, name, value, saved] of [['vmp', 'Vmp', '16,9', 16.9], ['imp', 'Imp', '4,14', 4.14],
                                           ['voc', 'Voc', '21,5', 21.5], ['isc', 'Isc', '4,35', 4.35]]) {
    const given = { watts: '70' };
    given[key] = value;
    const panel = { watts: 70 };
    panel[key] = saved;
    panel.count = 1;
    checkEq('(f) ' + name + ' of ' + value + ', saved', collected(rs485Page(given)), JSON.stringify(panel));
  }
  checkEq('(f) every figure with a decimal comma, saved', collected(rs485Page({ watts: '70,5', vmp: '16,9',
          imp: '4,14', voc: '21,5', isc: '4,35', count: '2' })),
          '{"watts":70.5,"vmp":16.9,"imp":4.14,"voc":21.5,"isc":4.35,"count":2}');
  // Any other comma may be a thousands separator ("1,000"), stands with a point ("1,000.5",
  // "1.000,5") or has no digit after it ("70,"). The page says so of the first figure that has one,
  // where the figure's own refusal would only say that it is no number, in words that can be
  // followed on a keypad that has only a comma. The count reads a decimal comma as the figures do
  // ("2,0" is 2, as "2.0" is), and a count with another comma is no whole number, as the count's own
  // refusal says.
  const comma = name => name + ' has a comma that is not a decimal one. Write decimals as 70.5 or 70,5, and no ' +
                        'thousands separator, as 1000.';
  for (const watts of ['1,000', '70,', '1,000.5', '1.000,5', '70,555', ',', '7,0,5', ' 1,000 ']) {
    refused('a rated power of ' + JSON.stringify(watts), { watts: watts }, comma('the rated power'));
  }
  for (const [key, name, value] of [['vmp', 'Vmp', '1,690'], ['imp', 'Imp', '4,'], ['voc', 'Voc', '2.15,0'],
                                    ['isc', 'Isc', '4,350']]) {
    const given = { watts: '70' };
    given[key] = value;
    refused(name + ' of ' + value, given, comma(name));
  }
  refused('Vmp and Isc with commas that are not decimal ones', { watts: '70', vmp: '1,690', isc: '4,350' },
          comma('Vmp'));
  refused('the rated power and Vmp with commas that are not decimal ones', { watts: '1,000', vmp: '1,690' },
          comma('the rated power'));
  refused('a rated power with a decimal comma and Vmp with another', { watts: '70,5', vmp: '1,690' }, comma('Vmp'));
  refused('Voc with a comma that is not a decimal one, and a count of two', { watts: '70', voc: '2,150',
          count: 'two' }, comma('Voc'));
  refused('Vmp with a comma, without the rated power', { vmp: '16,9' }, noPower);
  for (const count of ['1,000', '2,', '1,5']) {
    refused('a count of ' + count, { watts: '70', count: count }, badCount);
  }
  checkEq('(f) a count of 2,0, saved', collected(rs485Page({ watts: '70', count: '2,0' })), '{"watts":70,"count":2}');
  // A rated power of one to three digits, the first not 0, a point and three digits is a thousand as
  // many of the regions that write 16,9 write it ("1.000" for a 1000 W array), which would be read
  // as 1 W: a label gives the rated power to a tenth at the most, so the page refuses it, in words
  // that say so. Also where the other figures are typed with decimal commas, as there.
  const point = 'the rated power has a point that may be a thousands separator. Write a thousand as 1000, and ' +
                'decimals as 70.5 or 70,5.';
  for (const watts of ['1.000', '2.500', '1.200', '20.000', '999.999', ' 1.000 ']) {
    refused('a rated power of ' + JSON.stringify(watts), { watts: watts }, point);
  }
  refused('a rated power of 1.000, the other figures with decimal commas', { watts: '1.000', vmp: '17,4',
          imp: '4,02', voc: '21,7', isc: '5,0', count: '2' }, point);
  // A figure that cannot be a thousand so written is read as before: with a 0 before the point, with
  // more or fewer digits after it, or with four digits before it; and the other figures, whose limits
  // are under a thousand.
  refused('a rated power of 0.449 (no thousand), rounded to 0.4', { watts: '0.449' },
          '0.4 W is under half a watt, which the server reads as no label. Enter the rated power in watts, not kW.');
  for (const [watts, saved] of [['0.500', 0.5], ['70.04', 70], ['70.0000', 70], ['1000.5', 1000.5], ['1000', 1000],
                                ['2500.000', 2500]]) {
    checkEq('(f) a rated power of ' + watts + ', saved', collected(rs485Page({ watts: watts })),
            JSON.stringify({ watts: saved, count: 1 }));
  }
  checkEq('(f) Vmp of 16.904 and Isc of 4.350, saved', collected(rs485Page({ watts: '70', vmp: '16.904',
          isc: '4.350' })), '{"watts":70,"vmp":16.9,"isc":4.35,"count":1}');
  // A comma in the model is the model's own.
  checkEq('(f) a comma in the model', collected(rs485Page({ model: 'KC70, 2 of', watts: '70' })),
          '{"model":"KC70, 2 of","watts":70,"count":1}');
  // Words beside a figure, as the label prints it, are no number either.
  refused('a rated power of 70 W', { watts: '70 W' }, badPower);
  refused('Vmp of 16.9 V', { watts: '70', vmp: '16.9 V' }, 'Vmp must be a number above 0 and at most 200.');
  // Under half a watt in all is no label: panelday::labelWatts() rounds it to 0 W. Such a label is
  // most likely a rated power typed in kW. The page takes the total as the server does: exactly, in
  // tenths of a watt, rounded half up.
  const noLabel = ', which the server reads as no label. Enter the rated power in watts, not kW.';
  refused('a rated power of 0.4', { watts: '0.4' }, '0.4 W is under half a watt' + noLabel);
  refused('a rated power of 0.07 (70 W in kW), rounded to 0.1', { watts: '0.07' },
          '0.1 W is under half a watt' + noLabel);
  refused('a rated power of 0.449, rounded to 0.4', { watts: '0.449' }, '0.4 W is under half a watt' + noLabel);
  refused('4 panels of 0.1 W', { watts: '0.1', count: '4' }, '4 panels of 0.1 W come to under half a watt in all' +
          noLabel);
  refused('2 panels of 0.2 W', { watts: '0.2', count: '2' }, '2 panels of 0.2 W come to under half a watt in all' +
          noLabel);
  // Half a watt in all is a label, of 1 W.
  checkEq('(f) 5 panels of 0.1 W', collected(rs485Page({ watts: '0.1', count: '5' })), '{"watts":0.1,"count":5}');
  checkEq('(f) a rated power of 0.45, rounded to 0.5', collected(rs485Page({ watts: '0.45' })),
          '{"watts":0.5,"count":1}');
  checkEq('(f) a rated power of 0.5', collected(rs485Page({ watts: '0.5' })), '{"watts":0.5,"count":1}');
  // Every rated power from 0.1 W to 1 W on every number of panels: refused just when the total is
  // under five tenths of a watt.
  {
    const page = rs485Page();
    let wrong = 0;
    let first = '';
    for (let tenths = 1; tenths <= 10; tenths++) {
      for (let count = 1; count <= 100; count++) {
        setFigures(page, { watts: String(tenths / 10), count: String(count) });
        const got = collected(page);
        const said = count === 1 ? tenths / 10 + ' W is under half a watt'
                                 : count + ' panels of ' + tenths / 10 + ' W come to under half a watt in all';
        const want = tenths * count < 5 ? 'refused: Solar panel: ' + said + noLabel
                                        : JSON.stringify({ watts: tenths / 10, count: count });
        if (got !== want) {
          wrong++;
          if (!first) first = count + ' x ' + tenths / 10 + ' W:\n  got      ' + got + '\n  expected ' + want;
        }
      }
    }
    check('(f) every rated power from 0.1 W to 1 W on 1 to 100 panels', wrong === 0, wrong + ' wrong; ' + first);
  }
}

// ---------------------------------------------------------------------------
// (g) A hidden block is neither sent nor checked
// ---------------------------------------------------------------------------

{
  // Figures left in the block when the voltage monitor is set to something else are not the
  // client's label any more: the config goes without them, and their mistakes stop no save.
  for (const monitor of ['none', 'vin-divider']) {
    for (const [name, given] of [['a whole label', { model: 'KC70', watts: '70', count: '2' }],
                                 ['figures the page would refuse', { watts: '-5', count: '0', vmp: 'x' }]]) {
      const page = rs485Page(given);
      page.el('voltageMonitor').value = monitor;
      page.updatePowerConfigInfo();
      checkEq('(g) ' + name + ' with the voltage monitor ' + monitor, collected(page), 'none');
      // Its inputs are disabled (b), so that the browser checks none of them before the save.
      checkEq('(g) ... its inputs, with ' + monitor, enabled(page, PANEL_INPUTS), PANEL_OFF);
    }
  }
  // A disabled input keeps what it holds: shown again, the block is enabled and saved as it was.
  {
    const page = rs485Page({ model: 'KC70', watts: '70', vmp: '16.9', count: '2' });
    page.el('voltageMonitor').value = 'vin-divider';
    page.updatePowerConfigInfo();
    checkEq('(g) hidden: what the inputs hold', figures(page), 'KC70|70|16.9||||2');
    page.el('voltageMonitor').value = 'rs485';
    page.updatePowerConfigInfo();
    checkEq('(g) shown again: the inputs', enabled(page, PANEL_INPUTS), PANEL_ON);
    checkEq('(g) ... and the label saved', collected(page), '{"model":"KC70","watts":70,"vmp":16.9,"count":2}');
  }
  // A client loaded without the RS485 monitor has its block filled (d), hidden and disabled. The
  // next client, with the monitor, has it enabled.
  {
    const page = makePage();
    page.loadConfig(storedConfig({ model: 'KC70', watts: 70, count: 2 }, 'vin-divider'));
    checkEq('(g) a Vin divider client loaded: the inputs', enabled(page, PANEL_INPUTS), PANEL_OFF);
    page.loadConfig(storedConfig({ model: 'KC70', watts: 70, count: 2 }));
    checkEq('(g) an RS485 client loaded next: the inputs', enabled(page, PANEL_INPUTS), PANEL_ON);
  }
}

// ---------------------------------------------------------------------------
// (h) Loaded and saved again, a label comes back as it was
// ---------------------------------------------------------------------------

{
  for (const label of [{ model: 'Kyocera KC70', watts: 70, vmp: 16.9, imp: 4.14, voc: 21.5, isc: 4.35, count: 2 },
                       { watts: 100, count: 1 },
                       { model: 'Renogy RNG-100D-SS', watts: 100, voc: 22.5, count: 4 }]) {
    const page = makePage();
    page.loadConfig(storedConfig(label));
    checkEq('(h) ' + JSON.stringify(label), collected(page), JSON.stringify(label));
  }
  // A label written by hand without its count gets one, and one written as text gets numbers.
  {
    const page = makePage();
    page.loadConfig(storedConfig({ watts: '70', vmp: '16.9' }));
    checkEq('(h) a hand-written label', collected(page), '{"watts":70,"vmp":16.9,"count":1}');
  }
  // Figures written as text by hand are shown as they are (d), and saved or refused as they would
  // be typed.
  for (const [name, label, saved] of [
    ['rated power of "70 W"', { watts: '70 W' },
     'refused: Solar panel: the rated power must be a number of watts above 0 and at most 20000.'],
    ['count of "two"', { watts: 70, count: 'two' },
     'refused: Solar panel: the number of panels must be a whole number from 1 to 100.'],
    ['rated power of "70,5"', { watts: '70,5' }, '{"watts":70.5,"count":1}'],
    ['rated power of "1,000"', { watts: '1,000' }, 'refused: Solar panel: the rated power has a comma that is not a ' +
     'decimal one. Write decimals as 70.5 or 70,5, and no thousands separator, as 1000.'],
    ['rated power of "1.000"', { watts: '1.000' }, 'refused: Solar panel: the rated power has a point that may be a ' +
     'thousands separator. Write a thousand as 1000, and decimals as 70.5 or 70,5.'],
    ['rated power of " 70 "', { watts: ' 70 ' }, '{"watts":70,"count":1}']]) {
    const page = makePage();
    page.loadConfig(storedConfig(label));
    checkEq('(h) a hand-written ' + name, collected(page), saved);
  }
  // A count of 2.5 written by hand is refused when saved, not rounded.
  {
    const page = makePage();
    page.loadConfig(storedConfig({ watts: 70, count: 2.5 }));
    checkEq('(h) a hand-written count of 2.5', collected(page),
            'refused: Solar panel: the number of panels must be a whole number from 1 to 100.');
  }
  // A client loaded after one with a label keeps none of it.
  {
    const page = makePage();
    page.loadConfig(storedConfig({ watts: 70, count: 2 }));
    page.loadConfig(storedConfig(undefined));
    checkEq('(h) the next client, without a label', collected(page), 'none');
  }
}

// ---------------------------------------------------------------------------
// (i) The block at its longest, as the page writes it
// ---------------------------------------------------------------------------

{
  // The server keeps a client's config, which it also sends to the client, only when it is under
  // 4,096 bytes as the server writes it (cacheClientConfigFromBuffer()), and answers 413 otherwise.
  // The label's share of that at its longest: a model of 40 characters of 4 bytes each in UTF-8,
  // and the longest figures the page writes (8 characters for the rated power and the count
  // together, 6 for each of the other four). The server writes the figures again with ArduinoJson
  // 7, which writes some of them longer (8.4 as 8.400001) but none longer than 8 characters, over
  // every value the page can write. So the server's text of a label is 275 bytes at the most
  // (all five figures at 8 characters, and 100 panels), and that of the KC70's 103, as here.
  const longest = rs485Page({ model: '\u{1F31E}'.repeat(40), watts: '19999.9', vmp: '199.98', imp: '199.98',
                              voc: '199.99', isc: '199.99', count: '1' });
  checkEq('(i) the longest label, bytes as the page writes it', labelBytes(longest), 264);
  // A label as it mostly is.
  const kc70 = rs485Page({ model: 'Kyocera KC70', watts: '70', vmp: '16.9', imp: '4.14', voc: '21.5', isc: '4.35' });
  checkEq('(i) the KC70 label, bytes', labelBytes(kc70), 103);
}

// ===========================================================================
// The battery's capacity and model, and the note of the battery against the panel's label
// ===========================================================================

const BATTERY_INPUTS = ['batteryCapacityAh', 'batteryModel'];
const CAPACITY_TIP = 'The whole battery bank\'s capacity in amp hours, from its label (for lead-acid, the 20-hour ' +
                     'rate). Two 75 Ah batteries side by side make 150 Ah; two in series for 24 V make 75 Ah. The ' +
                     'server judges the battery against the solar panel and the site\'s use with it. Leave it empty ' +
                     'when it is not known: nothing is then judged against it.';
const MODEL_TIP = 'Make and model as printed on the battery, up to 40 characters. Kept for reference, and saved ' +
                  'only with a capacity.';

// The page with a battery as given ({type, volts, ah, model, monitor, power}: AGM at 12 V and the
// RS485 voltage monitor unless given) and the panel's label as given (setFigures()), as a person
// leaves them: the page has worked out what it shows (updatePowerConfigInfo(), which the selects
// run when they change).
function batteryPage(battery, figures) {
  const b = battery || {};
  const page = makePage();
  page.el('powerSource').value = b.power || (b.type === 'none' ? 'grid' : 'solar_modbus_mppt');
  page.el('voltageMonitor').value = b.monitor || 'rs485';
  page.el('batteryType').value = b.type || 'agm';
  page.el('batteryVoltage').value = String(b.volts || 12);
  page.el('batteryCapacityAh').value = b.ah === undefined ? '' : b.ah;
  page.el('batteryModel').value = b.model === undefined ? '' : b.model;
  setFigures(page, figures || {});
  page.updatePowerConfigInfo();
  return page;
}

// What collectConfig() makes of the page: the config's "batteryConfig" as JSON text, or the page's
// error when it saves nothing.
function batteryCollected(page) {
  const before = page.toasts.length;
  const cfg = page.collectConfig();
  if (!cfg) {
    const toast = page.toasts.slice(before).find(t => t.error);
    return 'refused: ' + (toast ? toast.text : '(no message)');
  }
  return JSON.stringify(cfg.batteryConfig);
}

// The note as the page shows it: its text, '' when it is hidden (and empty, so that nothing of an
// earlier note is read out), or what is wrong with it. Until the page's code sets its style, it is
// as its markup shows it (hidden).
function noteOf(page) {
  const note = page.el('batterySizingNote');
  const text = String(note.textContent);
  const display = shownAs(page, 'batterySizingNote');
  if (display === 'block' && text !== '') return text;
  if (display === 'none' && text === '') return '';
  return 'broken: display ' + display + ' with ' + JSON.stringify(text);
}

function batteryInputs(page) {
  return BATTERY_INPUTS.map(id => page.el(id).value).join('|');
}

// A config as the server holds it (storedConfig()), with the "batteryConfig" given (none when
// undefined).
function batteryStored(batteryConfig, solarPanel) {
  const c = storedConfig(solarPanel);
  delete c.batteryConfig;
  if (batteryConfig !== undefined) c.batteryConfig = batteryConfig;
  return c;
}

// The field: a Kyocera KC70 (70 W) on an Optima YELLOWTOP D31T (75 Ah AGM, 12 V).
const KC70 = { model: 'Kyocera KC70', watts: '70', vmp: '16.9', imp: '4.14', voc: '21.5', isc: '4.35' };
const D31T = { ah: '75', model: 'Optima YELLOWTOP D31T' };
const STORED_D31T = { enabled: true, batteryType: 1, batteryTypeName: 'agm', nominalVoltage: 12, capacityAh: 75,
                      model: 'Optima YELLOWTOP D31T' };
// The literal's batteryConfig for AGM at 12 V, without its closing brace.
const AGM = '{"enabled":true,"batteryType":1,"batteryTypeName":"agm","nominalVoltage":12';

// The note's words, as the build spec gives them (section 9), with the field's figures. The server
// gives the same figures in its own words for the same settings (testBatteryTexts() in
// tests/host/panel_day): about 3.7 A, C/20, C/12 (6.3 A); for 50 W about 2.6 A, C/28, 71 W and 118 W.
const SUN = ' (a panel gives about three quarters of its label in real sun).';
const FIELD_NOTE = 'Note: this battery is on the big side for the panel. At a clear noon the 70 W panel charges it ' +
                   'at about 3.7 A, about C/20 for 75 Ah' + SUN + ' A lead-acid battery fills well with C/12 (6.3 A) ' +
                   'or more, which takes about 118 W of panel here; under C/20 it never quite fills and sulfates.';
const SULFATES = ' A lead-acid battery that gets less than C/20 never quite fills, and sulfates: it loses capacity ' +
                 'year by year, and goes flat sooner in winter.';
const WARNED = ' Saved like this, the site page and an email will warn of it.';
const BACKUP_ALLOWS = '; a smaller battery also helps where the site\'s backup allows.';
const WARNING_50 = 'Warning: this battery is too big for the panel. At a clear noon the 50 W panel charges it ' +
                   'at about 2.6 A, about C/28 for 75 Ah' + SUN + SULFATES + ' About 71 W of panel gives C/20, ' +
                   'and 118 W C/12' + BACKUP_ALLOWS + WARNED;

// ---------------------------------------------------------------------------
// (j) The battery's two fields, after its voltage, and the note, in the panel's block
// ---------------------------------------------------------------------------

{
  const voltageAt = MARKUP.indexOf('id="batteryVoltageField"');
  const voltageEnd = voltageAt < 0 ? -1 : MARKUP.indexOf('</select></label>', voltageAt);
  const after = voltageEnd < 0 ? '' : MARKUP.slice(voltageEnd + '</select></label>'.length);
  const field = (id, label, input) => new RegExp(
    '^<label class="field" id="' + id + '"><span>' + label + '<span class="tooltip-icon" tabindex="0" ' +
    'data-tooltip="([^"]+)">\\?</span></span><input id="' + input + '"([^>]*)></label>');
  const capacity = field('batteryCapacityField', 'Battery Capacity \\(Ah\\)', 'batteryCapacityAh').exec(after);
  check('(j) the capacity\'s field right after the battery\'s voltage', capacity !== null, after.slice(0, 160));
  const model = capacity ? field('batteryModelField', 'Battery Model', 'batteryModel')
                             .exec(after.slice(capacity[0].length)) : null;
  check('(j) the model\'s field right after the capacity\'s', model !== null);
  checkEq('(j) the capacity\'s tooltip', capacity && capacity[1], CAPACITY_TIP);
  checkEq('(j) the model\'s tooltip', model && model[1], MODEL_TIP);
  // A text input that brings up a keypad for numbers, of which the browser checks nothing, as the
  // panel's figures (a).
  const ah = capacity ? capacity[2] : '';
  check('(j) the capacity is a text input with a keypad for numbers',
        attribute(ah, 'type') === 'text' && attribute(ah, 'inputmode') === 'decimal', ah);
  check('(j) the capacity has nothing that the browser checks',
        ['min', 'max', 'step', 'pattern', 'maxlength', 'minlength'].every(a => attribute(ah, a) === null) &&
        !booleanAttribute(ah, 'required'), ah);
  checkEq('(j) the capacity\'s placeholder', attribute(ah, 'placeholder'), 'e.g. 75');
  const text = model ? model[2] : '';
  check('(j) the model is a text input', attribute(text, 'type') === 'text', text);
  checkEq('(j) the model\'s input takes BATTERY_MODEL_MAX characters', Number(attribute(text, 'maxlength')),
          headerConstant('BATTERY_MODEL_MAX'));
  checkEq('(j) the model\'s placeholder', attribute(text, 'placeholder'), 'e.g. Optima YELLOWTOP D31T');
  // The two inputs are enabled in their markup, which shows them, as the markup's battery is AGM (k).
  check('(j) the two inputs are enabled in their markup', capacity !== null && model !== null &&
        !booleanAttribute(ah, 'disabled') && !booleanAttribute(text, 'disabled'));
  const agm = /<select id="batteryType"[^>]*>(<option [^>]*>[^<]*<\/option>)*?<option value="agm" selected>/;
  check('(j) ... for the markup\'s battery, AGM', agm.test(MARKUP));
  // Their handlers are given by the script (s), and none is in their markup.
  check('(j) no handler in their markup', capacity !== null && model !== null &&
        !/\son[a-z]+\s*=/i.test(capacity[0] + model[0]));
  for (const id of ['batteryCapacityField', 'batteryCapacityAh', 'batteryModelField', 'batteryModel',
                    'batterySizingNote']) {
    checkEq('(j) ' + id + ' once in the page', PAGE.split('id="' + id + '"').length - 1, 1);
  }
  // The note: the last child of the panel's block, which only the RS485 voltage monitor shows,
  // hidden in its markup, read out when it changes, and in the colours of the power section's
  // warning.
  const blockAt = MARKUP.indexOf('id="solarPanelSection"');
  const block = blockAt < 0 ? '' : MARKUP.slice(blockAt, MARKUP.indexOf('<h3>Sensors</h3>', blockAt));
  const note = /<div id="batterySizingNote" role="status" style="([^"]*)"><\/div><\/div>$/.exec(block);
  check('(j) the note is the last child of the panel\'s block', note !== null, block.slice(-240));
  const style = note ? note[1] : '';
  check('(j) the note is hidden in its markup', style.startsWith('display:none;'), style);
  const warning = new RegExp('<div id="powerCombinationWarning" style="display:none;' +
                             '(background:#[0-9a-f]+;border:1px solid #[0-9a-f]+;color:#[0-9a-f]+;)').exec(MARKUP);
  check('(j) the note in the colours of the power section\'s warning', warning !== null && style.includes(warning[1]),
        style);
}

// ---------------------------------------------------------------------------
// (k) The two fields are shown and hidden with the battery's voltage, whatever the voltage monitor
// ---------------------------------------------------------------------------

{
  const page = makePage();
  const shown = () => ['batteryVoltageField', 'batteryCapacityField', 'batteryModelField']
                        .map(id => page.el(id).style.display).join(' ');
  for (const [type, display] of [['none', 'none'], ['agm', 'flex'], ['sla', 'flex'], ['flooded', 'flex'],
                                 ['gel', 'flex'], ['lifepo4', 'flex'], ['li_ion', 'flex'], ['lipo', 'none'],
                                 ['custom', 'flex'], ['none', 'none']]) {
    page.el('batteryType').value = type;
    page.updatePowerConfigInfo();
    checkEq('(k) the voltage, the capacity and the model for ' + type, shown(), [display, display, display].join(' '));
    // While hidden, the two inputs are disabled, as the panel's are (b).
    checkEq('(k) their inputs for ' + type, enabled(page, BATTERY_INPUTS), display === 'none' ? 'off off' : 'on on');
  }
  for (const monitor of ['none', 'vin-divider', 'rs485']) {
    page.el('batteryType').value = 'agm';
    page.el('voltageMonitor').value = monitor;
    page.updatePowerConfigInfo();
    checkEq('(k) AGM with the voltage monitor ' + monitor, shown(), 'flex flex flex');
    checkEq('(k) ... and their inputs', enabled(page, BATTERY_INPUTS), 'on on');
  }
}

// ---------------------------------------------------------------------------
// (l) loadConfig() fills the two fields from the stored "batteryConfig", and empties them
// ---------------------------------------------------------------------------

{
  const page = makePage();
  const kc70 = { model: 'Kyocera KC70', watts: 70, count: 1 };
  page.loadConfig(batteryStored(STORED_D31T, kc70));
  checkEq('(l) the capacity and the model', batteryInputs(page), '75|Optima YELLOWTOP D31T');
  checkEq('(l) ... and the note for them, worked out once they are in', noteOf(page), FIELD_NOTE);
  // The form is never reset: a client without them must not keep the last client's, which the
  // next save would send as its own.
  page.loadConfig(batteryStored({ enabled: true, batteryType: 1, batteryTypeName: 'agm', nominalVoltage: 12 }, kc70));
  checkEq('(l) a battery without them empties them', batteryInputs(page), '|');
  checkEq('(l) ... and the note', noteOf(page), '');
  for (const [name, value] of [['missing', undefined], ['null', null], ['a list', [STORED_D31T]], ['a number', 75]]) {
    page.loadConfig(batteryStored(STORED_D31T, kc70));
    page.loadConfig(batteryStored(value, kc70));
    checkEq('(l) a "batteryConfig" that is ' + name, batteryInputs(page), '|');
  }
  // What is not a number or a text is not shown. A capacity written as text, by hand, is none to
  // the server too (panelday::readSettings()), and the next save leaves it out.
  page.loadConfig(batteryStored(Object.assign({}, STORED_D31T, { capacityAh: '75', model: 75 }), kc70));
  checkEq('(l) a capacity as text and a model as a number', batteryInputs(page), '|');
  page.loadConfig(batteryStored(Object.assign({}, STORED_D31T, { capacityAh: null, model: { name: 'D31T' } }), kc70));
  checkEq('(l) a capacity of null and a model that is an object', batteryInputs(page), '|');
  // A capacity of 75.5 written by hand is shown as it is, for the save to round (m).
  page.loadConfig(batteryStored(Object.assign({}, STORED_D31T, { capacityAh: 75.5 }), kc70));
  checkEq('(l) a capacity of 75.5', batteryInputs(page), '75.5|Optima YELLOWTOP D31T');
  // A LiPo cell with them, by hand: filled all the same, hidden, and not sent (o).
  page.loadConfig(batteryStored(Object.assign({}, STORED_D31T, { batteryType: 7, batteryTypeName: 'lipo',
                                                                 nominalVoltage: 0 }), kc70));
  checkEq('(l) LiPo: filled', batteryInputs(page), '75|Optima YELLOWTOP D31T');
  checkEq('(l) LiPo: hidden', page.el('batteryCapacityField').style.display + ' ' +
          page.el('batteryModelField').style.display, 'none none');
  checkEq('(l) LiPo: no note', noteOf(page), '');
}

// ---------------------------------------------------------------------------
// (m) collectConfig() merges them into the literal's "batteryConfig"
// ---------------------------------------------------------------------------

{
  // Nothing entered: the literal as it was, and the config is saved.
  checkEq('(m) nothing entered', batteryCollected(batteryPage()), AGM + '}');
  checkEq('(m) only spaces', batteryCollected(batteryPage({ ah: '  ', model: '  ' })), AGM + '}');
  checkEq('(m) the capacity', batteryCollected(batteryPage({ ah: '75' })), AGM + ',"capacityAh":75}');
  checkEq('(m) the capacity and the model', batteryCollected(batteryPage(D31T)),
          AGM + ',"capacityAh":75,"model":"Optima YELLOWTOP D31T"}');
  // The literal's keys are as they were, in their order, and the two come after them. The keys are
  // those that the page saves: the keys of the JSON text that it sends (submitConfig()), which leaves
  // out a key whose value is undefined. Another change may add a key to the literal whose value comes
  // from a function of its own: the test gives that function a stand-in that gives undefined
  // (STAND_INS), so the key is not saved here, and is not counted. The check still sees a key that our
  // code saves of its own, and one of the literal's that it drops, moves or leaves undefined.
  {
    const cfg = batteryPage(D31T, KC70).collectConfig();
    const saved = cfg && JSON.parse(JSON.stringify(cfg)).batteryConfig;
    checkEq('(m) the keys of "batteryConfig"', saved && Object.keys(saved).join(' '),
            'enabled batteryType batteryTypeName nominalVoltage capacityAh model');
    check('(m) the capacity is a whole number', cfg && Number.isInteger(cfg.batteryConfig.capacityAh));
    // The rest of the config is as before: the label goes in "solarPanel", not with the battery.
    check('(m) the rest of the config', cfg && cfg.solarPanel && cfg.solarPanel.watts === 70 &&
          cfg.voltageMonitor === 'rs485' && cfg.sensors.length === 1);
  }
  // Whole amp hours: rounded half up, from 1 to BATTERY_AH_MAX after rounding.
  for (const [given, saved] of [['7.2', 7], ['7.5', 8], ['74.5', 75], ['0.5', 1], ['1', 1], ['5000.4', 5000],
                                ['5000', 5000], [' 75 ', 75], ['75.0', 75], ['1e3', 1000]]) {
    checkEq('(m) a capacity of ' + JSON.stringify(given), batteryCollected(batteryPage({ ah: given })),
            AGM + ',"capacityAh":' + saved + '}');
  }
  // The model: spaces at its ends and control characters are dropped, and it is cut to
  // BATTERY_MODEL_MAX characters, a character that takes two places in a JavaScript text counting
  // once and never cut in two.
  checkEq('(m) the model trimmed, its tab dropped', batteryCollected(batteryPage({ ah: '75', model: ' D31\tT ' })),
          AGM + ',"capacityAh":75,"model":"D31T"}');
  checkEq('(m) a model with control characters',
          batteryCollected(batteryPage({ ah: '75', model: 'D\u0001 3\u007f1T' })),
          AGM + ',"capacityAh":75,"model":"D 31T"}');
  checkEq('(m) a model of 50 letters', batteryCollected(batteryPage({ ah: '75', model: 'B'.repeat(50) })),
          AGM + ',"capacityAh":75,"model":"' + 'B'.repeat(40) + '"}');
  checkEq('(m) a model of 40 letters and a space, then more', batteryCollected(batteryPage({ ah: '75',
          model: 'B'.repeat(39) + ' C' })), AGM + ',"capacityAh":75,"model":"' + 'B'.repeat(39) + '"}');
  {
    const cfg = batteryPage({ ah: '75', model: '\u{1F50B}'.repeat(45) }).collectConfig();
    const model = String(cfg && cfg.batteryConfig.model);
    checkEq('(m) a model of 45 batteries, cut to 40', Array.from(model).length, 40);
    check('(m) ... none of them cut in two', !/[\uD800-\uDFFF]/.test(model.replace(/\u{1F50B}/gu, '')));
  }
  checkEq('(m) quotes in the model', batteryCollected(batteryPage({ ah: '75', model: 'D31T "Y" \\ 12' })),
          AGM + ',"capacityAh":75,"model":"D31T \\"Y\\" \\\\ 12"}');
  // A model of nothing but spaces and control characters is none, with a capacity or without one.
  checkEq('(m) a model of control characters, with a capacity',
          batteryCollected(batteryPage({ ah: '75', model: ' \u0001\u007f ' })), AGM + ',"capacityAh":75}');
  checkEq('(m) a model of control characters, without', batteryCollected(batteryPage({ model: '\u0001\u0002' })),
          AGM + '}');
  // Every battery but none and LiPo has them saved, whatever the voltage monitor: they are the
  // battery's, not the panel's block's (which is not sent without the RS485 monitor, (g)).
  for (const [type, number] of [['agm', 1], ['flooded', 2], ['gel', 3], ['sla', 4], ['lifepo4', 5], ['li_ion', 6],
                                ['custom', 8]]) {
    checkEq('(m) ' + type, batteryCollected(batteryPage({ type: type, ah: '100' })),
            '{"enabled":true,"batteryType":' + number + ',"batteryTypeName":"' + type +
            '","nominalVoltage":12,"capacityAh":100}');
  }
  for (const monitor of ['none', 'vin-divider']) {
    checkEq('(m) with the voltage monitor ' + monitor, batteryCollected(batteryPage(Object.assign({ monitor: monitor },
            D31T))), AGM + ',"capacityAh":75,"model":"Optima YELLOWTOP D31T"}');
  }
  checkEq('(m) 24 V', batteryCollected(batteryPage({ ah: '75', volts: 24 })),
          '{"enabled":true,"batteryType":1,"batteryTypeName":"agm","nominalVoltage":24,"capacityAh":75}');
  // Loaded and saved again, the battery comes back as it was, and a capacity of 75.5 written by
  // hand is saved rounded.
  {
    const page = makePage();
    page.loadConfig(batteryStored(STORED_D31T, { watts: 70, count: 1 }));
    checkEq('(m) the field, loaded and saved', batteryCollected(page), JSON.stringify(STORED_D31T));
    page.loadConfig(batteryStored(Object.assign({}, STORED_D31T, { capacityAh: 75.5 })));
    checkEq('(m) a capacity of 75.5 written by hand', batteryCollected(page),
            AGM + ',"capacityAh":76,"model":"Optima YELLOWTOP D31T"}');
  }
}

// ---------------------------------------------------------------------------
// (n) What the page does not save, with what it says
// ---------------------------------------------------------------------------

{
  const badCapacity = 'refused: Battery: the capacity must be a number of amp hours from 1 to 5000.';
  for (const ah of ['0', '0.4', '-1', '-0.4', '5000.5', '5001', '1e6', 'seventy', 'Infinity', '-Infinity', 'NaN']) {
    checkEq('(n) a capacity of ' + ah, batteryCollected(batteryPage({ ah: ah })), badCapacity);
    checkEq('(n) a capacity of ' + ah + ', with a model', batteryCollected(batteryPage({ ah: ah, model: 'D31T' })),
            badCapacity);
  }
  // A capacity with a decimal comma (digits, one comma and one or two digits after it) is read as
  // with a point (v): saved rounded, or refused out of range, as the figure with a point is. Any other
  // comma, a thousands separator or one with a point, is refused in words that say so and that can
  // be followed on a keypad that has only a comma. Spaces around it are dropped, as (m) shows.
  for (const [ah, saved] of [['75,5', 76], ['74,5', 75], ['7,2', 7], [',5', 1], [' 75,5 ', 76], ['5000,4', 5000]]) {
    checkEq('(n) a capacity of ' + JSON.stringify(ah) + ', saved', batteryCollected(batteryPage({ ah: ah })),
            AGM + ',"capacityAh":' + saved + '}');
    checkEq('(n) a capacity of ' + JSON.stringify(ah) + ', with a model, saved',
            batteryCollected(batteryPage({ ah: ah, model: 'D31T' })),
            AGM + ',"capacityAh":' + saved + ',"model":"D31T"}');
  }
  for (const ah of ['5000,5', '0,4', '0,49']) {
    checkEq('(n) a capacity of ' + ah, batteryCollected(batteryPage({ ah: ah })), badCapacity);
  }
  const comma = 'refused: Battery: the capacity has a comma that is not a decimal one. Write decimals as 75.5 or ' +
                '75,5, and no thousands separator, as 1000.';
  for (const ah of ['1,000', '75,', '1,000.5', '1.000,5', '75,555', ',', ' 1,000 ']) {
    checkEq('(n) a capacity of ' + JSON.stringify(ah), batteryCollected(batteryPage({ ah: ah })), comma);
    checkEq('(n) a capacity of ' + JSON.stringify(ah) + ', with a model',
            batteryCollected(batteryPage({ ah: ah, model: 'D31T' })), comma);
  }
  // A capacity of one to three digits, the first not 0, a point and three digits is a thousand as
  // many of those regions write it ("1.000" Ah), which would be saved as 1 Ah: the capacity is whole
  // Ah, so the page refuses it, in words that say so, for each battery whose capacity it keeps.
  const point = 'refused: Battery: the capacity has a point that may be a thousands separator. Write a thousand ' +
                'as 1000, and decimals as 75.5 or 75,5.';
  for (const ah of ['1.000', '1.200', '2.500', '5.000', ' 1.000 ']) {
    checkEq('(n) a capacity of ' + JSON.stringify(ah), batteryCollected(batteryPage({ ah: ah })), point);
    checkEq('(n) a capacity of ' + JSON.stringify(ah) + ', with a model',
            batteryCollected(batteryPage({ ah: ah, model: 'D31T' })), point);
  }
  for (const type of ['flooded', 'lifepo4', 'custom']) {
    checkEq('(n) a capacity of 1.000 for ' + type, batteryCollected(batteryPage({ type: type, ah: '1.000' })), point);
  }
  // A figure that cannot be a thousand so written is read as before.
  for (const [ah, saved] of [['1000', 1000], ['75.5', 76], ['0.500', 1], ['75.0000', 75], ['1000.5', 1001],
                             ['2500.000', 2500]]) {
    checkEq('(n) a capacity of ' + JSON.stringify(ah) + ', saved', batteryCollected(batteryPage({ ah: ah })),
            AGM + ',"capacityAh":' + saved + '}');
  }
  // Words beside the capacity, as the battery's label prints it, are no number.
  for (const ah of ['75 Ah', '75Ah', 'Ah 75']) {
    checkEq('(n) a capacity of ' + ah, batteryCollected(batteryPage({ ah: ah })), badCapacity);
  }
  // A model without a capacity: the model is kept only with a capacity.
  const noCapacity = 'refused: Battery: enter its capacity in Ah, or clear its model.';
  checkEq('(n) a model without a capacity', batteryCollected(batteryPage({ model: 'Optima YELLOWTOP D31T' })),
          noCapacity);
  checkEq('(n) a model and spaces for a capacity', batteryCollected(batteryPage({ ah: '   ', model: 'D31T' })),
          noCapacity);
  // The refusal is said once, as an error.
  {
    const page = batteryPage({ ah: '0' });
    page.collectConfig();
    checkEq('(n) one error said', page.toasts.filter(t => t.error).length + ' ' + page.toasts.length, '1 1');
    // The panel's refusal, when there is one, comes first, and alone: a person who writes both figures
    // with a thousands point is told of the rated power, and of the capacity at the next save.
    const both = batteryPage({ ah: '1.000' }, { watts: '1.000' });
    checkEq('(n) a capacity of 1.000 with a rated power of 1.000', batteryCollected(both),
            'refused: Solar panel: the rated power has a point that may be a thousands separator. Write a thousand ' +
            'as 1000, and decimals as 70.5 or 70,5.');
    checkEq('(n) ... one error said', both.toasts.filter(t => t.error).length + ' ' + both.toasts.length, '1 1');
  }
}

// ---------------------------------------------------------------------------
// (o) For no battery and for LiPo, the hidden fields are neither sent nor checked
// ---------------------------------------------------------------------------

{
  for (const [type, literal] of [
    ['none', '{"enabled":false,"batteryType":0,"batteryTypeName":"none","nominalVoltage":0}'],
    ['lipo', '{"enabled":true,"batteryType":7,"batteryTypeName":"lipo","nominalVoltage":0}']]) {
    for (const [name, given] of [['the field\'s battery', D31T], ['a capacity the page would refuse', { ah: 'abc' }],
                                 ['a model alone', { model: 'D31T' }]]) {
      checkEq('(o) ' + type + ', with ' + name, batteryCollected(batteryPage(Object.assign({ type: type }, given))),
              literal);
    }
    // Their inputs are disabled (k), so that the browser checks neither before the save, and keep
    // what they hold: AGM chosen again, the battery is saved as it was.
    const page = batteryPage(Object.assign({ type: type }, D31T));
    checkEq('(o) ' + type + ': the inputs', enabled(page, BATTERY_INPUTS) + ' ' + batteryInputs(page),
            'off off 75|Optima YELLOWTOP D31T');
    page.el('batteryType').value = 'agm';
    page.updatePowerConfigInfo();
    checkEq('(o) ' + type + ', then AGM', batteryCollected(page),
            AGM + ',"capacityAh":75,"model":"Optima YELLOWTOP D31T"}');
  }
}

// ---------------------------------------------------------------------------
// (p) The note's words
// ---------------------------------------------------------------------------

{
  checkEq('(p) the field: the KC70 on the D31T', noteOf(batteryPage(D31T, KC70)), FIELD_NOTE);
  checkEq('(p) a 50 W panel on 75 Ah', noteOf(batteryPage({ ah: '75' }, { watts: '50' })), WARNING_50);
  // SLA and gel are lead-acid as AGM is, and a flooded battery needs more current to stir its acid.
  for (const type of ['sla', 'gel']) {
    checkEq('(p) the field\'s figures, ' + type, noteOf(batteryPage({ type: type, ah: '75' }, { watts: '70' })),
            FIELD_NOTE);
  }
  checkEq('(p) the field\'s figures, flooded', noteOf(batteryPage({ type: 'flooded', ah: '75' }, { watts: '70' })),
          'Note: this battery is on the big side for the panel. At a clear noon the 70 W panel charges it at about ' +
          '3.7 A, about C/20 for 75 Ah' + SUN + ' A flooded battery fills well with C/10 (7.5 A) or more, which ' +
          'takes about 142 W of panel here; under C/20 it never quite fills and sulfates.');
  // Two panels: what they give in all.
  checkEq('(p) two 70 W panels on 75 Ah at 24 V', noteOf(batteryPage({ ah: '75', volts: 24 }, { watts: '70',
          count: '2' })), 'Note: this battery is on the big side for the panel. At a clear noon the 2 panels (140 W ' +
          'in all) charge it at about 3.7 A, about C/20 for 75 Ah' + SUN + ' A lead-acid battery fills well with ' +
          'C/12 (6.3 A) or more, which takes about 236 W of panel here; under C/20 it never quite fills and sulfates.');
  // 24 V: the same panel charges the pack at half the current.
  checkEq('(p) the KC70 on 75 Ah at 24 V', noteOf(batteryPage({ ah: '75', volts: 24 }, { watts: '70' })),
          'Warning: this battery is too big for the panel. At a clear noon the 70 W panel charges it at about 1.8 A, ' +
          'about C/40 for 75 Ah' + SUN + SULFATES + ' About 142 W of panel gives C/20, and 236 W C/12' + BACKUP_ALLOWS +
          WARNED);
  checkEq('(p) a 140 W panel on 75 Ah at 24 V', noteOf(batteryPage({ ah: '75', volts: 24 }, { watts: '140' })),
          FIELD_NOTE.replace('70 W panel', '140 W panel').replace('118 W', '236 W'));
  // Two D31T side by side on the KC70, and of flooded batteries: C/10 is the rate that the words give.
  checkEq('(p) 150 Ah on the KC70', noteOf(batteryPage({ ah: '150' }, { watts: '70' })),
          'Warning: this battery is too big for the panel. At a clear noon the 70 W panel charges it at about 3.7 A, ' +
          'about C/40 for 150 Ah' + SUN + SULFATES + ' About 142 W of panel gives C/20, and 236 W C/12' +
          BACKUP_ALLOWS + WARNED);
  checkEq('(p) 150 Ah flooded on the KC70', noteOf(batteryPage({ type: 'flooded', ah: '150' }, { watts: '70' })),
          'Warning: this battery is too big for the panel. At a clear noon the 70 W panel charges it at about 3.7 A, ' +
          'about C/40 for 150 Ah' + SUN + SULFATES + ' About 142 W of panel gives C/20, and 283 W C/10' +
          BACKUP_ALLOWS + WARNED);
  // The label's watts are the exact total of the panels, rounded half up as the server rounds them
  // (panelday::labelWatts(): 15 panels of 4.1 W are 61.5 W, which is 62 W). Math.round() of the
  // product of the two doubles (61.49999...) would give 61 W, and with it C/21 and the warning.
  checkEq('(p) 15 panels of 4.1 W on 67 Ah', noteOf(batteryPage({ ah: '67' }, { watts: '4.1', count: '15' })),
          'Note: this battery is on the big side for the panel. At a clear noon the 15 panels (62 W in all) charge ' +
          'it at about 3.2 A, about C/20 for 67 Ah' + SUN + ' A lead-acid battery fills well with C/12 (5.6 A) or ' +
          'more, which takes about 106 W of panel here; under C/20 it never quite fills and sulfates.');
  // Plain ASCII, as the server's words are.
  for (const text of [FIELD_NOTE, noteOf(batteryPage({ ah: '75' }, { watts: '50' }))]) {
    check('(p) plain ASCII: ' + text.slice(0, 30), /^[\x20-\x7e]+$/.test(text));
  }
}

// ---------------------------------------------------------------------------
// (q) When the note shows: a lead-acid battery of 12 or 24 V with a capacity, the RS485 monitor's
// label, and a rate of C/13 (C/11 for a flooded battery) or slower
// ---------------------------------------------------------------------------

{
  const fifty = { watts: '50' };
  // Lithium fills at any rate, a custom battery's kind is not known, and LiPo and none have no pack.
  for (const type of ['lifepo4', 'li_ion', 'custom', 'lipo', 'none']) {
    checkEq('(q) no note for ' + type, noteOf(batteryPage({ type: type, ah: '75' }, fifty)), '');
  }
  // Only with the RS485 voltage monitor, whose block holds the label.
  for (const monitor of ['none', 'vin-divider']) {
    checkEq('(q) no note with the voltage monitor ' + monitor, noteOf(batteryPage({ monitor: monitor, ah: '75' },
            fifty)), '');
  }
  // Only with a capacity and a label that the save would take.
  for (const [name, battery, figures] of [
    ['no capacity', {}, fifty], ['a capacity of 0', { ah: '0' }, fifty], ['a capacity of 5001', { ah: '5001' }, fifty],
    ['a capacity that is not a number', { ah: 'x' }, fifty], ['a model without a capacity', { model: 'D31T' }, fifty],
    ['no label', { ah: '75' }, {}], ['a model of panel alone', { ah: '75' }, { model: 'KC70' }],
    ['a rated power of -5', { ah: '75' }, { watts: '-5' }], ['a count of 0', { ah: '75' }, { watts: '50', count: '0' }],
    ['a count of 1.5', { ah: '75' }, { watts: '50', count: '1.5' }],
    ['Vmp above Voc', { ah: '75' }, { watts: '50', vmp: '21.5', voc: '16.9' }],
    // Under half a watt in all is no label to the server either (panelday::labelWatts()), and the
    // save refuses it (f).
    ['a label of 0.4 W', { ah: '75' }, { watts: '0.4' }], ['a label of 4 panels of 0.1 W', { ah: '75' },
                                                          { watts: '0.1', count: '4' }],
    // The save refuses a figure with a comma that is not a decimal one too, and a thousand written
    // with a point, which the note would otherwise take for 1 W or 1 Ah: 75 Ah on 1 W would be a
    // warning, and 1 Ah on a 1 W panel a note (C/19).
    ['a rated power of 50,', { ah: '75' }, { watts: '50,' }], ['a capacity of 1,000', { ah: '1,000' }, fifty],
    ['a rated power of 1.000', { ah: '75' }, { watts: '1.000' }],
    ['a capacity of 1.000, on 1 W', { ah: '1.000' }, { watts: '1' }]]) {
    checkEq('(q) no note with ' + name, noteOf(batteryPage(battery, figures)), '');
  }
  // A decimal comma is read as a point (v): the note is the one for the figures with a point.
  for (const [name, battery, figures, withPoint] of [
    ['a rated power of 70,5', { ah: '75' }, { watts: '70,5' }, [{ ah: '75' }, { watts: '70.5' }]],
    ['a capacity of 75,5', { ah: '75,5' }, fifty, [{ ah: '75.5' }, fifty]]]) {
    const note = noteOf(batteryPage(battery, figures));
    check('(q) a note with ' + name, note !== '', note);
    checkEq('(q) ... the one with a point', note, noteOf(batteryPage(withPoint[0], withPoint[1])));
  }
  // A voltage that is not 12 or 24, as a config written by hand can bring (the select then shows
  // none of its options in a browser, and the page's own code reads what it holds).
  checkEq('(q) no note at 36 V', noteOf(batteryPage({ ah: '75', volts: 36 }, fifty)), '');
  // Half a watt in all is a label: 1 W.
  check('(q) a label of 0.5 W', noteOf(batteryPage({ ah: '75' }, { watts: '0.5' })).includes('the 1 W panel'));
  // The rate's edges, rounded half up as the server rounds it: C/12.5 is C/13, the note, and C/20.5
  // is C/21, the warning.
  const kind = text => text === '' ? 'none' : text.split(':')[0];
  for (const [name, battery, watts, said] of [
    ['77 Ah on 117 W: C/12.39', { ah: '77' }, '117', 'none'],
    ['77 Ah on 116 W: C/12.5', { ah: '77' }, '116', 'Note'],
    ['3157 Ah on 2901 W: C/20.49', { ah: '3157' }, '2901', 'Note'],
    ['3157 Ah on 2900 W: C/20.5', { ah: '3157' }, '2900', 'Warning'],
    ['75 Ah on 134 W: C/10.54', { ah: '75' }, '134', 'none'],
    ['75 Ah flooded on 134 W: C/10.54', { type: 'flooded', ah: '75' }, '134', 'Note'],
    ['75 Ah flooded on 135 W: C/10.46', { type: 'flooded', ah: '75' }, '135', 'none'],
    ['1617 Ah flooded on 2901 W: C/10.496', { type: 'flooded', ah: '1617' }, '2901', 'none'],
    ['1617 Ah flooded on 2900 W: C/10.5', { type: 'flooded', ah: '1617' }, '2900', 'Note'],
    ['3157 Ah flooded on 2900 W: C/20.5', { type: 'flooded', ah: '3157' }, '2900', 'Warning'],
    ['3157 Ah on 5800 W at 24 V: C/20.5', { ah: '3157', volts: 24 }, '5800', 'Warning'],
    ['3157 Ah on 5801 W at 24 V: C/20.496', { ah: '3157', volts: 24 }, '5801', 'Note'],
    // The widest figures: 5000 Ah on 1 W, and 1 Ah on all the watts the server judges.
    ['5000 Ah on 1 W at 24 V', { ah: '5000', volts: 24 }, '1', 'Warning'],
    ['1 Ah on 20000 W', { ah: '1' }, '20000', 'none']]) {
    checkEq('(q) ' + name, kind(noteOf(batteryPage(battery, { watts: watts }))), said);
  }
  checkEq('(q) 77 Ah on 116 W, its words', noteOf(batteryPage({ ah: '77' }, { watts: '116' })),
          'Note: this battery is on the big side for the panel. At a clear noon the 116 W panel charges it at about ' +
          '6.1 A, about C/13 for 77 Ah' + SUN + ' A lead-acid battery fills well with C/12 (6.5 A) or more, which ' +
          'takes about 121 W of panel here; under C/20 it never quite fills and sulfates.');
  checkEq('(q) 5000 Ah on 1 W at 24 V, its words', noteOf(batteryPage({ ah: '5000', volts: 24 }, { watts: '1' })),
          'Warning: this battery is too big for the panel. At a clear noon the 1 W panel charges it at about 0.0 A, ' +
          'about C/188312 for 5000 Ah' + SUN + SULFATES + ' About 9416 W of panel gives C/20, and 15693 W C/12' +
          BACKUP_ALLOWS + WARNED);
}

// ---------------------------------------------------------------------------
// (r) The note's figures and verdict, against the header's rules over a grid
// ---------------------------------------------------------------------------

{
  // The header's whole-number rules (TankAlarm_PanelDay.h), with its constants: chargeRate() and
  // judgeBattery()'s rule of the battery's size, noonTenths(), rateTenths(), rateWatts(),
  // nearRate() and goodRate(); and labelWatts(), which sums the panels in whole tenths of a watt as the
  // page does, rounded half up (the header's suite runs it on all 1,037,431 labels within the page's
  // limits, as the page writes them and as doubles: testLabelWattsAsThePageSumsThem()).
  const C = name => BigInt(headerConstant(name));
  const words = (type, volts, ah, count, tenths) => {
    const w = (BigInt(tenths) * BigInt(count) + 5n) / 10n;
    if (w < 1n) return '';
    const v = BigInt(volts), capacity = BigInt(ah);
    const num = 100n * C('CHARGE_TENTHS_V') * capacity * v, den = 120n * C('LOSS_PERCENT') * w;
    const n = (2n * num + den) / (2n * den);
    const flooded = type === 'flooded';
    const near = flooded ? C('NEAR_RATE_FLOODED') : C('NEAR_RATE');
    const good = flooded ? C('GOOD_RATE_FLOODED') : C('GOOD_RATE');
    const least = C('LEAST_RATE');
    if (n < near) return '';
    const noon = (12n * C('LOSS_PERCENT') * w) / (C('CHARGE_TENTHS_V') * v);
    const amps = t => (t / 10n) + '.' + (t % 10n);
    const panel = k => (num + 120n * C('LOSS_PERCENT') * k - 1n) / (120n * C('LOSS_PERCENT') * k);
    const at = ' At a clear noon ' + (count === 1 ? 'the ' + w + ' W panel charges' : 'the ' + count + ' panels (' +
               w + ' W in all) charge') + ' it at about ' + amps(noon) + ' A, about C/' + n + ' for ' + ah +
               ' Ah' + SUN;
    if (n >= C('BIG_RATE')) {
      return 'Warning: this battery is too big for the panel.' + at + SULFATES + ' About ' + panel(least) +
             ' W of panel gives C/' + least + ', and ' + panel(good) + ' W C/' + good + BACKUP_ALLOWS + WARNED;
    }
    return 'Note: this battery is on the big side for the panel.' + at + (flooded ? ' A flooded' : ' A lead-acid') +
           ' battery fills well with C/' + good + ' (' + amps((10n * capacity + good - 1n) / good) + ' A) or more, ' +
           'which takes about ' + panel(good) + ' W of panel here; under C/' + least + ' it never quite fills and ' +
           'sulfates.';
  };
  const page = batteryPage({ ah: '75' }, { watts: '70' });
  const seen = { none: 0, Note: 0, Warning: 0 };
  let cases = 0;
  let wrong = 0;
  let first = '';
  for (const ah of [1, 2, 7, 12, 20, 35, 50, 67, 75, 77, 100, 150, 200, 400, 1000, 1617, 3157, 5000]) {
    for (const watts of ['0.5', '1', '4.1', '10', '20', '33.3', '50', '69.9', '70', '70.4', '100', '116', '117', '134',
                         '135', '200', '2900', '2901', '10000', '20000']) {
      for (const count of [1, 2, 3, 15, 100]) {
        const tenths = Math.round(Number(watts) * 10);
        if (tenths * count > 200000) continue;
        for (const volts of [12, 24]) {
          for (const type of ['agm', 'sla', 'gel', 'flooded']) {
            page.el('batteryType').value = type;
            page.el('batteryVoltage').value = String(volts);
            page.el('batteryCapacityAh').value = String(ah);
            page.el('panelWatts').value = watts;
            page.el('panelCount').value = String(count);
            page.updatePowerConfigInfo();
            const got = noteOf(page);
            const expected = words(type, volts, ah, count, tenths);
            cases++;
            seen[expected === '' ? 'none' : expected.split(':')[0]]++;
            if (got !== expected) {
              wrong++;
              if (!first) {
                first = type + ' ' + volts + ' V ' + ah + ' Ah, ' + count + ' x ' + watts + ' W:\n  got      ' + got +
                        '\n  expected ' + expected;
              }
            }
          }
        }
      }
    }
  }
  check('(r) the note as the header\'s rules give it, in ' + cases + ' cases', wrong === 0, wrong + ' wrong; ' + first);
  check('(r) ... of which some have no note, some the note and some the warning',
        seen.none > 0 && seen.Note > 0 && seen.Warning > 0, JSON.stringify(seen));
}

// ---------------------------------------------------------------------------
// (s) The note follows what is typed and chosen, and never stops a save
// ---------------------------------------------------------------------------

{
  // The listeners, each given once by the script: input on the capacity and on each of the panel's
  // figures (the note reads them all: one that the save would refuse hides it), and the battery's
  // voltage, which has no handler in the markup, chosen.
  const page = batteryPage({}, KC70);
  const given = ['batteryCapacityAh', 'batteryModel'].concat(PANEL_INPUTS, ['batteryVoltage', 'batteryType',
                                                                          'voltageMonitor'])
    .map(id => id + ':' + Object.keys(page.el(id).listeners || {}).map(type => type + ' ' +
                                                                       page.el(id).listeners[type].length).join(','));
  checkEq('(s) the listeners', given.join(' '),
          'batteryCapacityAh:input 1 batteryModel: panelModel:input 1 panelWatts:input 1 panelVmp:input 1 ' +
          'panelImp:input 1 panelVoc:input 1 panelIsc:input 1 panelCount:input 1 batteryVoltage:change 1 ' +
          'batteryType: voltageMonitor:');
  // The battery's type and the voltage monitor run updatePowerConfigInfo() from their markup, as
  // before, and that works out the note.
  check('(s) the battery type\'s select runs updatePowerConfigInfo()',
        MARKUP.includes('<select id="batteryType" onchange="updatePowerConfigInfo()">'));
  check('(s) the voltage monitor\'s select runs updatePowerConfigInfo()',
        MARKUP.includes('<select id="voltageMonitor" onchange="updatePowerConfigInfo()">'));
  checkEq('(s) the field\'s label, no capacity yet', noteOf(page), '');
  page.el('batteryCapacityAh').value = '75';
  page.fire('batteryCapacityAh', 'input');
  checkEq('(s) the capacity typed', noteOf(page), FIELD_NOTE);
  page.el('panelWatts').value = '50';
  page.fire('panelWatts', 'input');
  checkEq('(s) the rated power typed', noteOf(page), WARNING_50);
  const twoFifties = 'Note: this battery is on the big side for the panel. At a clear noon the 2 panels (100 W in ' +
                     'all) charge it at about 5.3 A, about C/14 for 75 Ah' + SUN + ' A lead-acid battery fills well ' +
                     'with C/12 (6.3 A) or more, which takes about 118 W of panel here; under C/20 it never quite ' +
                     'fills and sulfates.';
  page.el('panelCount').value = '2';
  page.fire('panelCount', 'input');
  checkEq('(s) the number of panels typed', noteOf(page), twoFifties);
  page.el('panelVoc').value = '15';
  page.fire('panelVoc', 'input');
  checkEq('(s) a Voc under the Vmp, which the save would refuse', noteOf(page), '');
  page.el('panelVoc').value = '21.5';
  page.fire('panelVoc', 'input');
  checkEq('(s) ... put right', noteOf(page), twoFifties);
  page.el('batteryVoltage').value = '24';
  page.fire('batteryVoltage', 'change');
  checkEq('(s) 24 V chosen', noteOf(page),
          'Warning: this battery is too big for the panel. At a clear noon the 2 panels (100 W in all) charge it at ' +
          'about 2.6 A, about C/28 for 75 Ah' + SUN + SULFATES + ' About 142 W of panel gives C/20, and 236 W C/12' +
          BACKUP_ALLOWS + WARNED);
  page.el('batteryCapacityAh').value = '';
  page.fire('batteryCapacityAh', 'input');
  checkEq('(s) the capacity cleared', noteOf(page), '');
  page.el('batteryCapacityAh').value = '75';
  page.fire('batteryCapacityAh', 'input');
  page.el('batteryType').value = 'lifepo4';
  page.updatePowerConfigInfo();
  checkEq('(s) LiFePO4 chosen', noteOf(page), '');
  page.el('batteryType').value = 'agm';
  page.updatePowerConfigInfo();
  page.el('voltageMonitor').value = 'vin-divider';
  page.updatePowerConfigInfo();
  checkEq('(s) the Vin divider chosen', noteOf(page), '');
  // The voltage's listener runs all of updatePowerConfigInfo(): here the power section's check of a
  // 24 V pack on the Vin divider's resistors, which had waited for the next change of another select.
  const divider = makePage();
  divider.el('voltageMonitor').value = 'vin-divider';
  divider.updatePowerConfigInfo();
  check('(s) 12 V on the Vin divider: no word of 24 V', !String(divider.el('powerCombinationWarning').innerHTML)
        .includes('24V pack'));
  // The default resistors read up to 42.9 V; these no 24 V pack that is being charged.
  divider.el('vinR1').value = '10';
  divider.el('batteryVoltage').value = '24';
  divider.fire('batteryVoltage', 'change');
  check('(s) 24 V chosen on the Vin divider: the warning', String(divider.el('powerCombinationWarning').innerHTML)
        .includes('24V pack with R1=10k, R2=47k caps at 25.4V'));
  // The note is text, not markup, and stops no save: the warning shown, the config is saved.
  const warned = batteryPage({ ah: '150' }, { watts: '70' });
  check('(s) the warning shown', noteOf(warned).startsWith('Warning: this battery is too big'));
  checkEq('(s) ... and the save goes on', batteryCollected(warned), AGM + ',"capacityAh":150}');
  checkEq('(s) ... the note set as text', warned.el('batterySizingNote').innerHTML, '');
}

// ---------------------------------------------------------------------------
// (t) The page's limits and figures are the header's
// ---------------------------------------------------------------------------

{
  const page = makePage();
  for (const name of ['BATTERY_AH_MAX', 'BATTERY_MODEL_MAX', 'LOSS_PERCENT', 'CHARGE_TENTHS_V', 'LEAST_RATE',
                      'BIG_RATE', 'NEAR_RATE', 'NEAR_RATE_FLOODED', 'GOOD_RATE', 'GOOD_RATE_FLOODED']) {
    checkEq('(t) the page\'s ' + name + ' is the header\'s', page.constant(name), headerConstant(name));
  }
  // The words that the figures stand for: three quarters of the label (77%), a twentieth of the
  // capacity as the least rate, the largest capacity in the refusal (n).
  checkEq('(t) LOSS_PERCENT, "about three quarters"', headerConstant('LOSS_PERCENT'), 77);
  checkEq('(t) BATTERY_AH_MAX, "from 1 to 5000"', headerConstant('BATTERY_AH_MAX'), 5000);
}

// ---------------------------------------------------------------------------
// (u) Bytes: the server keeps a client's config only under 4,096 bytes
// ---------------------------------------------------------------------------

{
  // The two fields' share of the config as the page writes it, which the server writes again with
  // ArduinoJson in as many bytes (a whole number and a text without control characters). The
  // widest is a capacity of 5000 and a model of 40 characters of 4 bytes each in UTF-8.
  const bytes = page => {
    const cfg = page.collectConfig();
    return cfg ? Buffer.byteLength(JSON.stringify(cfg)) : -1;
  };
  const without = bytes(batteryPage({}, KC70));
  checkEq('(u) a capacity of 75, bytes', bytes(batteryPage({ ah: '75' }, KC70)) - without, 16);
  checkEq('(u) ... and the field\'s model', bytes(batteryPage(D31T, KC70)) - without, 16 + 32);
  checkEq('(u) the widest, in ASCII', bytes(batteryPage({ ah: '5000', model: 'M'.repeat(40) }, KC70)) - without, 69);
  checkEq('(u) the widest', bytes(batteryPage({ ah: '5000', model: '\u{1F50B}'.repeat(40) }, KC70)) - without, 189);
  // A config like the field's (one sensor, the KC70's label with every figure, the D31T with its
  // model) stays well under the limit.
  const field = bytes(batteryPage(D31T, KC70));
  check('(u) the field\'s config, ' + field + ' bytes, under 4,096', field > 0 && field < 4096);
}

// ---------------------------------------------------------------------------
// (v) A figure typed with a decimal comma, on a keypad for numbers that has no point
// ---------------------------------------------------------------------------

{
  // The inputs that bring up a keypad for numbers (inputmode="decimal"): the battery's capacity, and
  // the panel's figures and count. A phone's keypad may offer only its region's decimal separator: an
  // iPhone set to a region that writes 16,9 is reported to show a comma and no point. So each takes a
  // figure typed with a decimal comma (digits, one comma and one or two digits after it) as the
  // figure with a point: saved the same, or refused in the same words, with the same note.
  const keypad = [...MARKUP.matchAll(/<input id="([^"]+)"[^>]*\sinputmode="decimal"/g)].map(m => m[1]);
  checkEq('(v) the inputs with a keypad for numbers', keypad.join(' '),
          'batteryCapacityAh panelWatts panelVmp panelImp panelVoc panelIsc panelCount');
  // What the page makes of the form: the label and the battery as the save writes them (or its
  // refusal), and the note. A figure is typed as a browser gives it: the input's listener runs.
  const outcome = page => collected(page) + ' | ' + batteryCollected(page) + ' | ' + noteOf(page);
  const type = (page, id, text) => {
    page.el(id).value = text;
    page.fire(id, 'input');
    return outcome(page);
  };
  // The field's battery, and two of the field's panels with every figure of the label.
  const fieldPage = () => batteryPage(D31T, Object.assign({ count: '2' }, KC70));
  const decimals = ['0,5', ',5', ',05', '1,5', '2,0', '2,00', '4,14', '16,9', '21,5', '70,5', '75,5', '99,99',
                    '199,99', '200,01', '0,04', '5000,4', '5000,5', '9999,9', '10000,05', '20000,0'];
  for (const id of keypad) {
    const page = fieldPage();
    let wrong = 0;
    let first = '';
    for (const comma of decimals) {
      const got = type(page, id, comma);
      const expected = type(page, id, comma.replace(',', '.'));
      if (got !== expected) {
        wrong++;
        if (!first) first = JSON.stringify(comma) + ':\n  got      ' + got + '\n  expected ' + expected;
      }
    }
    check('(v) ' + id + ' takes a decimal comma as a point, in ' + decimals.length + ' figures', wrong === 0,
          wrong + ' wrong; ' + first);
  }
  // No refusal that a keypad with only a comma can reach asks for a point: each string of up to four
  // of its keys (0, 1, 5, 9 and the comma stand for all of them), and some longer ones. A refusal
  // that speaks of a comma shows the decimal comma as the page reads it ("70,5").
  const keys = ['0', '1', '5', '9', ','];
  const strings = [];
  for (let n = 1, last = ['']; n <= 4; n++) {
    last = [].concat(...last.map(s => keys.map(k => s + k)));
    strings.push(...last);
  }
  strings.push('1,000', '20000,5', '5000,5', '1,000,000', '200,01', '10000,1');
  for (const id of keypad) {
    const page = fieldPage();
    const said = new Set();
    for (const text of strings) {
      for (const part of type(page, id, text).split(' | ').slice(0, 2)) {
        if (part.startsWith('refused: ')) said.add(part.slice('refused: '.length));
      }
    }
    const asks = [...said].filter(s => /\bpoint\b/i.test(s) || (/comma/.test(s) && !/[0-9],[0-9]/.test(s)));
    check('(v) ' + id + ': none of the ' + said.size + ' refusals reached on a keypad with only a comma asks ' +
          'for a point', said.size > 0 && asks.length === 0, JSON.stringify(asks));
  }
  check('(v) no words of the page say "Use a point"', !/use a point/i.test(PAGE));
}

// ---------------------------------------------------------------------------
// (w) A toast stays up as long as its words take to read
// ---------------------------------------------------------------------------
// The server refuses a save whose settings it would not keep with 413, and words that say what may
// be left out (respondStatus(client, 413, F(...)) in handleConfigPost(), read from the sketch). The
// page shows them in its toast (submitConfig(), showToast()). A toast stays up 300 ms a word (about
// 200 words a minute), never under 3 s, and longer where the page asks for longer (6 s for the
// server's WARNING). A toast shown while another is up takes its place with its own time: the other's
// timer does not hide it early. The page's showToast() and submitConfig() run under node, with the
// page's own functions that they use, a made-up toast, a fetch that answers as given, and a clock of
// the test's own.

// The 413 answer's words, as the compiler joins its F() literals ('' when the sketch has none).
function words413() {
  const at = TEXT.indexOf('ConfigDispatchStatus::PayloadTooLarge) {');
  const call = at < 0 ? -1 : TEXT.indexOf('respondStatus(client, 413,', at);
  const f = call < 0 ? -1 : TEXT.indexOf('F(', call);
  const end = f < 0 ? -1 : TEXT.indexOf('));', f);
  return end < 0 ? '' : [...TEXT.slice(f, end).matchAll(/"((?:[^"\\]|\\.)*)"/g)].map(m => m[1]).join('');
}

// The page's toast and its save, in a context of their own, with the page's own definition of each
// function that they use and the context lacks (givePageFunctions()), as a helper that another change
// gives submitConfig(). The made-up toast keeps each span of time in which it is shown; the timers run
// on the test's clock, which until() moves on, running the page's promises and then each timer that
// falls due, in time order; fetch() answers a save with `status` and `text`.
function toastPage(status, text) {
  let now = 0;
  let nextTimer = 1;
  const timers = new Map();
  const spans = [];
  let from = null;
  const toast = {
    innerText: '', style: {},
    classList: {
      add: c => { if (c === 'show' && from === null) from = now; },
      remove: c => { if (c === 'show' && from !== null) { spans.push([from, now]); from = null; } },
      contains: c => c === 'show' && from !== null,
    },
  };
  const sandbox = {
    els: { toast: toast, clientUid: { value: 'dev:860322068056545' } },
    collectConfig: () => ({ site: 'North Yard', sensors: [] }),
    reusedNumbers: [],
    givenNumbers: [],
    formLoads: 0,
    retryBtn: { style: {} },
    syncBtn: { style: {} },
    fetch: () => Promise.resolve({ status: status, statusText: '', text: () => Promise.resolve(text) }),
    setTimeout: (fn, ms) => { timers.set(nextTimer, { at: now + (ms || 0), fn: fn }); return nextTimer++; },
    clearTimeout: id => { timers.delete(id); },
  };
  // window is the context itself, as in a browser, for a function that the page gives to window.
  sandbox.window = sandbox;
  vm.createContext(sandbox);
  const run = line('function showToast(') + '\n' + line('async function submitConfig(');
  vm.runInContext(run, sandbox);
  givePageFunctions(sandbox, run);
  return {
    toast: toast,
    // Each span in which the toast was shown, [from, to] in ms of the test's clock.
    spans: () => JSON.stringify(spans.concat(from === null ? [] : [[from, 'still shown']])),
    show: (m, e, dur) => sandbox.showToast(m, e, dur),
    save: () => sandbox.submitConfig({ preventDefault: () => {} }),
    until: async to => {
      for (;;) {
        await new Promise(resolve => setImmediate(resolve));
        const due = [...timers.entries()].filter(([, t]) => t.at <= to).sort((a, b) => a[1].at - b[1].at)[0];
        if (!due) break;
        timers.delete(due[0]);
        now = due[1].at;
        due[1].fn();
      }
      now = to;
    },
  };
}

WAITING.push(['(w)', async () => {
  const words = words413();
  check('(w) the 413 answer\'s words in the sketch', words.startsWith('Config payload too large: ') &&
        words.split(' ').length > 30, JSON.stringify(words));
  const shown = 'Error: ' + words;
  const ms = shown.split(/\s+/).length * 300;
  // Save pressed once: the server's words, in red, up 300 ms a word.
  {
    const page = toastPage(413, words);
    page.save();
    await page.until(60000);
    checkEq('(w) a save refused with 413: the toast', page.toast.innerText + ' | ' + page.toast.style.background,
            shown + ' | #dc2626');
    checkEq('(w) ... up ' + ms + ' ms (' + ms / 300 + ' words at 300 ms)', page.spans(), JSON.stringify([[0, ms]]));
  }
  // Save pressed again 2 s later, to read the rest: the words stay up their whole time after it.
  {
    const page = toastPage(413, words);
    page.save();
    await page.until(2000);
    page.save();
    await page.until(60000);
    checkEq('(w) Save pressed again 2 s later: up ' + ms + ' ms after it', page.spans(),
            JSON.stringify([[0, 2000 + ms]]));
  }
  // A refusal of the page's own just before (a figure put right, and Save pressed again): its timer
  // does not hide the server's words early.
  {
    const page = toastPage(413, words);
    page.show('Solar panel: Vmp is above Voc. On the label Vmp is the lower of the two.', true);
    await page.until(1766);
    page.save();
    await page.until(60000);
    checkEq('(w) a refusal of the page, then the 413 1766 ms later: up ' + ms + ' ms after it', page.spans(),
            JSON.stringify([[0, 1766 + ms]]));
  }
  // The page's other toasts: 300 ms a word, never under 3 s, and the time that the page asks for
  // when it is longer.
  const text = n => Array(n).fill('word').join(' ');
  for (const [name, args, up] of [
    ['the save\'s own words', ['Configuration saved and queued for device'], 3000],
    ['10 words', [text(10)], 3000],
    ['11 words', [text(11), true], 3300],
    ['16 words', [text(16)], 4800],
    ['12 words, 6 s asked for (the WARNING)', [text(12), 'warn', 6000], 6000],
    ['30 words, 6 s asked for', [text(30), 'warn', 6000], 9000]]) {
    const page = toastPage(200, '');
    page.show(...args);
    await page.until(60000);
    checkEq('(w) a toast of ' + name + ': up ' + up + ' ms', page.spans(), JSON.stringify([[0, up]]));
  }
}]);

// The cases that wait for the page's promises, then the count.
(async () => {
  for (const [name, run] of WAITING) {
    try {
      await run();
    } catch (e) {
      check(name + ' ran to its end', false, e && e.stack ? e.stack : String(e));
    }
  }
  console.log(checks + ' checks, ' + failures + ' failures');
  process.exit(failures === 0 ? 0 : 1);
})();
