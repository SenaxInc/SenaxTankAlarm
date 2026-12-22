// Pictures of the web pages of the server and the viewer, taken with an invented fleet.
//
//   node .github/scripts/page_screenshots.js            write the pictures into the screenshots folders
//   node .github/scripts/page_screenshots.js --serve    serve the pages on this computer until stopped:
//                                                       the server's on port 8080, the viewer's on 8081
//   --out <folder>    write the pictures below another folder
//   --cdn <folder>    take the chart library of the History page from a folder (npm/chart.js@.../...)
//                     instead of cdn.jsdelivr.net, where the internet cannot be reached
//
// The pages are read out of the two sketches and served over HTTP together with the answers in
// sample_fleet.js, so each page's own program runs as it does in front of a board. Nothing is saved:
// a button that sends something is told that it went well. The first form needs Playwright.
//
// A page whose program fails, or that asks for an address without a sample answer, ends the run with
// an error, so an empty picture is never taken for a good one.

'use strict';

const fs = require('fs');
const http = require('http');
const path = require('path');
const sample = require('./sample_fleet.js');

const ROOT = path.resolve(__dirname, '../..');
const SERVER_DIR = 'TankAlarm-112025-Server-BluesOpta';
const VIEWER_DIR = 'TankAlarm-112025-Viewer-BluesOpta';

// The text of one page constant, its raw-string pieces joined (as check_web_pages.py joins them).
function pageText(sketch, name) {
  const head = new RegExp('const char ' + name + '\\[\\] PROGMEM\\s*=\\s*R"HTML\\(');
  const m = head.exec(sketch);
  if (!m) throw new Error(name + ' not found');
  let pos = m.index + m[0].length;
  let text = '';
  for (;;) {
    const end = sketch.indexOf(')HTML"', pos);
    if (end < 0) throw new Error(name + ' is not terminated');
    text += sketch.slice(pos, end);
    pos = end + ')HTML"'.length;
    const next = /^\s*R"HTML\(/.exec(sketch.slice(pos));
    if (!next) return text;
    pos += next[0].length;
  }
}

function readSketch(dir) {
  return fs.readFileSync(path.join(ROOT, dir, dir + '.ino'), 'utf8');
}

const serverSketch = readSketch(SERVER_DIR);
const viewerSketch = readSketch(VIEWER_DIR);
const server = (name) => pageText(serverSketch, name);
const viewer = (name) => pageText(viewerSketch, name);

const SERVER_PAGES = {
  '/': server('DASHBOARD_HTML'),
  '/client-console': server('CLIENT_CONSOLE_HTML'),
  '/config-generator': server('CONFIG_GENERATOR_HTML'),
  '/site-config': server('SITE_CONFIG_HTML'),
  '/serial-monitor': server('SERIAL_MONITOR_HTML'),
  '/calibration': server('CALIBRATION_HTML'),
  '/contacts': server('CONTACTS_MANAGER_HTML'),
  '/server-settings': server('SERVER_SETTINGS_HTML'),
  '/email-format': server('EMAIL_FORMAT_HTML'),
  '/email-setup': server('EMAIL_SETUP_HTML'),
  '/sms-setup': server('SMS_SETUP_HTML'),
  '/historical': server('HISTORICAL_DATA_HTML'),
  '/transmission-log': server('TRANSMISSION_LOG_HTML'),
  '/login': server('LOGIN_HTML'),
  '/style.css': server('STYLE_CSS'),
};

const VIEWER_PAGES = {
  '/': viewer('VIEWER_DASHBOARD_HTML'),
  '/contacts': viewer('VIEWER_CONTACTS_HTML'),
};

// What a page sent, as an object: empty when it sent no JSON.
function sentJson(text) {
  try {
    return JSON.parse(text) || {};
  } catch (e) {
    return {};
  }
}

// Serves the pages and the sample answers. `answersNow` gives the answers of the moment, their reads
// and their writes (see sample_fleet.js). `unknown` collects what no sample answer covers.
function serve(pages, answersNow, port, unknown) {
  const answer = (method, url, sent) => {
    const { reads, writes } = answersNow();
    const json = (value) => [200, 'application/json', JSON.stringify(value)];
    if (method !== 'GET') {
      return url.pathname in writes ? json(writes[url.pathname](sentJson(sent))) : [200, 'text/plain', 'OK'];
    }
    if (url.pathname in pages) {
      return [200, url.pathname.endsWith('.css') ? 'text/css' : 'text/html; charset=utf-8', pages[url.pathname]];
    }
    if (url.pathname in reads) return json(reads[url.pathname](url.searchParams));
    if (url.pathname !== '/favicon.ico') unknown.push(url.pathname);
    return [404, 'text/plain', 'Not Found'];
  };
  const srv = http.createServer((req, res) => {
    let sent = '';
    req.on('data', (part) => { sent += part; });
    req.on('end', () => {
      const [status, type, body] = answer(req.method, new URL(req.url, 'http://localhost'), sent);
      res.writeHead(status, { 'Content-Type': type, 'Cache-Control': 'no-store' });
      res.end(body);
    });
  });
  return new Promise((resolve) => srv.listen(port, '127.0.0.1', () => resolve(srv)));
}

const SHOTS = [
  { dir: SERVER_DIR, page: '/', file: 'dashboard' },
  { dir: SERVER_DIR, page: '/client-console', file: 'client-console' },
  { dir: SERVER_DIR, page: '/site-config?site=North%20Lease', file: 'site-config' },
  { dir: SERVER_DIR, page: '/config-generator?uid=' + encodeURIComponent(sample.NORTH), file: 'config-generator' },
  { dir: SERVER_DIR, page: '/serial-monitor', file: 'serial-monitor' },
  { dir: SERVER_DIR, page: '/calibration', file: 'calibration' },
  { dir: SERVER_DIR, page: '/contacts', file: 'contacts' },
  { dir: SERVER_DIR, page: '/server-settings', file: 'server-settings' },
  { dir: SERVER_DIR, page: '/email-format', file: 'email-format' },
  { dir: SERVER_DIR, page: '/historical', file: 'historical' },
  { dir: SERVER_DIR, page: '/transmission-log', file: 'transmission-log' },
  { dir: VIEWER_DIR, page: '/', file: 'dashboard' },
  { dir: VIEWER_DIR, page: '/contacts', file: 'contacts' },
];

function option(name) {
  const at = process.argv.indexOf(name);
  return at > 0 && process.argv[at + 1] ? path.resolve(process.argv[at + 1]) : '';
}

async function takeAll(outRoot, cdnDir) {
  const { chromium } = require('playwright');
  const unknown = [];
  const answers = sample.answersAt(sample.NOW);
  const servers = {
    [SERVER_DIR]: await serve(SERVER_PAGES, () => answers.server, 0, unknown),
    [VIEWER_DIR]: await serve(VIEWER_PAGES, () => answers.viewer, 0, unknown),
  };
  const problems = [];
  let browser;
  try {
    browser = await chromium.launch();
    const context = await browser.newContext({
      viewport: { width: 1280, height: 900 }, locale: 'en-US', timezoneId: 'America/Chicago', colorScheme: 'light',
    });
    // What a login leaves in the browser. The values open nothing: there is no server behind them.
    await context.addInitScript(() => {
      localStorage.setItem('tankalarm_token', 'sample');
      localStorage.setItem('tankalarm_session', 'sample');
    });
    // Before the first page is there: set on a page that is still being opened, it fails now and then.
    await context.clock.setSystemTime(new Date(sample.NOW * 1000));  // it runs on from there
    if (cdnDir) {
      await context.route('https://cdn.jsdelivr.net/**', (route) => route.fulfill({
        path: path.join(cdnDir, decodeURIComponent(new URL(route.request().url()).pathname)),
      }));
    }
    const take = async (shot) => {
      const page = await context.newPage();
      page.on('pageerror', (e) => problems.push(shot.dir + ' ' + shot.page + ': ' + e.message));
      const url = 'http://127.0.0.1:' + servers[shot.dir].address().port + shot.page;
      await page.goto(url, { waitUntil: 'load' });
      await page.waitForTimeout(2000);  // the answers come at once; the charts draw themselves in
      const landed = new URL(page.url()).pathname;
      if (landed !== shot.page.split('?')[0]) problems.push(shot.dir + ' ' + shot.page + ' went to ' + landed);
      const out = path.join(outRoot, shot.dir, 'screenshots', shot.file + '.png');
      fs.mkdirSync(path.dirname(out), { recursive: true });
      await page.screenshot({ path: out, fullPage: true });
      console.log('saved ' + path.relative(outRoot, out));
      await page.close();
    };
    for (let i = 0; i < SHOTS.length; i += 4) await Promise.all(SHOTS.slice(i, i + 4).map(take));
  } finally {
    // Also when Chromium did not start: a server that still listens would keep the process alive.
    if (browser) await browser.close();
    Object.values(servers).forEach((s) => s.close());
  }
  unknown.forEach((p) => problems.push('no sample answer for ' + p));
  if (problems.length) throw new Error(problems.join('\n'));
}

async function main() {
  if (process.argv.includes('--serve')) {
    const answers = () => sample.answersAt(Math.floor(Date.now() / 1000));
    await serve(SERVER_PAGES, () => answers().server, 8080, []);
    await serve(VIEWER_PAGES, () => answers().viewer, 8081, []);
    console.log('server pages: http://127.0.0.1:8080/login (any four digits)\nviewer pages: http://127.0.0.1:8081/');
    return;
  }
  await takeAll(option('--out') || ROOT, option('--cdn'));
}

if (require.main === module) {
  main().catch((e) => {
    console.error(e.message);
    process.exitCode = 1;
  });
}

module.exports = { SERVER_PAGES, VIEWER_PAGES, serve };
