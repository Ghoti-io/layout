// SPDX-License-Identifier: LGPL-3.0-only
//
// Copyright (C) 2026 Corey Pennycuff
//
// This file is part of Ghoti.io Layout.
//
// Ghoti.io Layout is free software: you can redistribute it and/or modify it
// under the terms of the GNU Lesser General Public License version 3 as
// published by the Free Software Foundation.
//
// Ghoti.io Layout is distributed in the hope that it will be useful, but
// WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
// or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
// License for more details.
//
// You should have received a copy of the GNU Lesser General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

// The browser half of capture.py: run inside the pinned browser image, it turns web-platform-tests pages that measure
// boxes by script into documents without scripts.
//
//   capture_driver.mjs chromium|firefox capture WPT_DIR             page paths, `mathml/...html`, on standard input
//   capture_driver.mjs chromium|firefox measure WPT_DIR DOCS_DIR    document names on standard input
//
// Each line of the input is one JSON string.
//
// It serves the files of WPT_DIR, a checkout of the pinned commit, on a loopback port, with two exceptions:
// /resources/testharnessreport.js is REPORT below, which turns the harness's own output off (it would be in the document),
// waits for its end, and counts the script's readings of boxes; and /captured/<name>.html is DOCS_DIR/<name>.html.
//
// `capture`: each page is loaded in a viewport of 1280x800 at device pixel ratio 1. When its harness has completed and its
// fonts are loaded, the document is serialized (SNAPSHOT): every element of the body gets an `id` if it has none, scripts
// are left out, and so is every attribute that would run one. The rectangle of each element with an `id` is read from the
// same page at the same moment. An answer is {name, html, title, help, boxes, fonts, failed, results}, `results` being how
// many of its own tests pass and how many it has, or {name, drop: REASON} where the document cannot be the page.
//
// `measure`: each document is loaded, and the same rectangles are read: {name, boxes, fonts, failed}.
//
// A rectangle is [id, x, y, width, height], as getBoundingClientRect() gives it; capture.py turns it into the engine's
// units. The first line of the output is `#` and a JSON object naming the engine and its version. Nothing but the loopback
// connection is used.

import { spawn } from 'node:child_process';
import { readFileSync, existsSync, statSync } from 'node:fs';
import { createServer } from 'node:http';
import { createInterface } from 'node:readline';
import { join, normalize } from 'node:path';

const TIMEOUT_MS = 60000;
const PAGE_MS = 20000;
const TYPES = { html: 'text/html; charset=utf-8', js: 'text/javascript; charset=utf-8', css: 'text/css', json: 'application/json',
  woff: 'font/woff', woff2: 'font/woff2', ttf: 'font/ttf', otf: 'font/otf', png: 'image/png', svg: 'image/svg+xml' };

const REPORT = `
setup({ output: false });
window.__capture = { done: false, reads: 0 };
(function () {
const c = window.__capture;
const count = function (proto, name) {
  const d = Object.getOwnPropertyDescriptor(proto, name);
  if (d && d.get) { Object.defineProperty(proto, name, Object.assign({}, d, { get: function () { c.reads++; return d.get.call(this); } })); }
  if (d && d.value) { proto[name] = function () { c.reads++; return d.value.apply(this, arguments); }; }
};
['getBoundingClientRect', 'getClientRects', 'clientWidth', 'clientHeight', 'scrollWidth', 'scrollHeight'].forEach(function (n) { count(Element.prototype, n); });
['offsetWidth', 'offsetHeight', 'offsetLeft', 'offsetTop'].forEach(function (n) { count(HTMLElement.prototype, n); });
add_completion_callback(function (tests, status) {
  Object.assign(c, { done: true, passed: tests.filter(function (t) { return t.status === 0; }).length, tests: tests.length });
});
})();
`;

const ENGINES = {
  chromium: {
    driver: ['/opt/chromedriver/chromedriver', ['--port=9515', '--allowed-ips=127.0.0.1']],
    port: 9515,
    capabilities: { browserName: 'chrome', 'goog:chromeOptions': { binary: '/opt/chrome/chrome',
      args: ['--headless=new', '--no-sandbox', '--disable-gpu', '--disable-dev-shm-usage', '--no-first-run', '--disable-extensions',
        '--disable-background-networking', '--disable-component-update', '--disable-sync', '--no-proxy-server',
        '--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1', '--mute-audio'] } },
  },
  firefox: {
    driver: ['/opt/geckodriver/geckodriver', ['--port=4444', '--host=127.0.0.1', '--binary=/opt/firefox/firefox']],
    port: 4444,
    capabilities: { browserName: 'firefox', 'moz:firefoxOptions': { binary: '/opt/firefox/firefox', args: ['-headless'], prefs: {
      'app.update.auto': false, 'app.update.enabled': false, 'datareporting.policy.dataSubmissionEnabled': false,
      'browser.shell.checkDefaultBrowser': false, 'network.proxy.type': 1, 'network.proxy.http': '127.0.0.1', 'network.proxy.http_port': 9,
      'network.proxy.ssl': '127.0.0.1', 'network.proxy.ssl_port': 9, 'layout.css.prefers-color-scheme.content-override': 1,
      'ui.useOverlayScrollbars': 0 } } },
  },
};

// In the page: load every face it declares and wait for two frames, then answer what the report script saw.
const WAIT = `
  const done = arguments[arguments.length - 1];
  const until = Date.now() + arguments[0];
  const poll = function () {
    if (!window.__capture) { return document.readyState === 'complete' && Date.now() > until - ${PAGE_MS - 3000} ? done('no harness') : setTimeout(poll, 20); }
    if (!window.__capture.done) { return Date.now() > until ? done('the harness did not complete') : setTimeout(poll, 20); }
    done('');
  };
  poll();
`;
const SETTLE = `
  const done = arguments[arguments.length - 1];
  void document.documentElement.offsetWidth;
  Promise.allSettled(Array.from(document.fonts, function (f) { return f.load(); })).then(function () { return document.fonts.ready; })
    .then(function () { requestAnimationFrame(function () { requestAnimationFrame(function () { done(''); }); }); });
`;
const READ = `
  const boxes = Array.from(document.querySelectorAll('[id]')).filter(function (e) { return document.body.contains(e) && e.localName !== 'script'; })
    .map(function (e) { const r = e.getBoundingClientRect(); return [e.id, r.x, r.y, r.width, r.height]; });
  const fonts = performance.getEntriesByType('resource').map(function (r) { return new URL(r.name).pathname; })
    .filter(function (p) { return /\\.(woff2?|ttf|otf)$/.test(p); });
  const failed = Array.from(document.fonts).filter(function (f) { return f.status === 'error'; }).map(function (f) { return f.family; });
`;
const SNAPSHOT = `
  const drop = function (why) { return JSON.stringify({ drop: why }); };
  if (!window.__capture.reads) { return drop('measures no box'); }
  if (!document.body) { return drop('no body'); }
  if (document.compatMode === 'BackCompat') { return drop('in quirks mode'); }
  if (document.adoptedStyleSheets && document.adoptedStyleSheets.length) { return drop('has style sheets made by script'); }
  const elements = Array.from(document.body.querySelectorAll('*'));
  if (elements.some(function (e) { return e.shadowRoot; })) { return drop('has a shadow tree'); }
  if (document.querySelector('iframe, object, embed, canvas, dialog[open]')) { return drop('has embedded content or an open dialog'); }
  let n = 0;
  const ids = new Set();
  for (const e of [document.body].concat(elements)) {
    if (e.localName === 'script') { continue; }
    if (e.id && ids.has(e.id)) { e.removeAttribute('id'); }
    if (!e.id) { do { n++; } while (document.getElementById('c' + n)); e.id = 'c' + n; }
    ids.add(e.id);
  }
${READ}
  const copy = document.documentElement.cloneNode(true);
  copy.querySelectorAll('script, link[rel=match], link[rel=mismatch]').forEach(function (e) { e.remove(); });
  copy.querySelectorAll('*').forEach(function (e) {
    // In one order: a style set by script comes before a new \`id\` in one browser and after it in the other.
    const attributes = Array.from(e.attributes).filter(function (a) { return !/^on/i.test(a.name); });
    while (e.attributes.length) { e.removeAttributeNode(e.attributes[0]); }
    // \`name\` before \`content\`, as corpus.py reads them.
    const order = e.localName === 'meta' ? -1 : 1;
    attributes.sort(function (a, b) { return a.name < b.name ? -order : order; }).forEach(function (a) { e.setAttributeNode(a); });
  });
  copy.querySelectorAll('meta[name=timeout], link[rel=author], link[rel=help]').forEach(function (e) { e.remove(); });
  return JSON.stringify({
    html: copy.outerHTML, title: document.title,
    help: Array.from(document.querySelectorAll('link[rel=help]'), function (l) { return l.getAttribute('href'); }),
    boxes: boxes, fonts: fonts, failed: failed, results: [window.__capture.passed, window.__capture.tests],
  });
`;
const MEASURE = READ + '  return JSON.stringify({ boxes: boxes, fonts: fonts, failed: failed });';

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

function serve(wpt, docs) {
  const server = createServer((req, res) => {
    const path = normalize(decodeURIComponent((req.url || '/').split('?')[0].split('#')[0]));
    const type = TYPES[path.split('.').pop()];
    if (path === '/resources/testharnessreport.js') {
      res.writeHead(200, { 'content-type': TYPES.js });
      res.end(REPORT);
      return;
    }
    const file = docs && path.startsWith('/captured/') ? join(docs, path.slice('/captured/'.length)) : join(wpt, path);
    if (path.includes('..') || !type || !existsSync(file) || !statSync(file).isFile()) {
      res.writeHead(404, { 'content-type': 'text/plain' });
      res.end('not found');
      return;
    }
    res.writeHead(200, { 'content-type': type });
    res.end(readFileSync(file));
  });
  return new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve(server)));
}

async function http(port, method, path, body) {
  const response = await fetch(`http://127.0.0.1:${port}${path}`, { method, headers: { 'content-type': 'application/json' },
    body: body === undefined ? undefined : JSON.stringify(body), signal: AbortSignal.timeout(TIMEOUT_MS) });
  const json = await response.json();
  if (!response.ok) {
    throw new Error(`${method} ${path}: ${JSON.stringify(json).slice(0, 300)}`);
  }
  return json.value;
}

async function main() {
  const [engine, mode, wpt, docs] = process.argv.slice(2);
  const spec = ENGINES[engine];
  if (!spec || !wpt || !(mode === 'capture' || (mode === 'measure' && docs))) {
    process.stderr.write('capture-driver: chromium|firefox capture WPT_DIR, or chromium|firefox measure WPT_DIR DOCS_DIR\n');
    process.exit(2);
  }
  const names = [];
  for await (const line of createInterface({ input: process.stdin })) {
    if (line.trim()) {
      names.push(JSON.parse(line));
    }
  }
  const server = await serve(wpt, docs);
  const origin = `http://127.0.0.1:${server.address().port}`;
  const child = spawn(spec.driver[0], spec.driver[1], { stdio: 'ignore' });
  let session = null;
  let code = 0;
  try {
    for (let i = 0; ; i++) {
      try {
        await http(spec.port, 'GET', '/status');
        break;
      } catch (error) {
        if (i === 100) {
          throw new Error(`${spec.driver[0]} did not answer: ${error.message}`);
        }
        await sleep(100);
      }
    }
    const made = await http(spec.port, 'POST', '/session', { capabilities: { alwaysMatch: spec.capabilities } });
    session = `/session/${made.sessionId}`;
    process.stdout.write('#' + JSON.stringify({ engine, browser: made.capabilities.browserVersion }) + '\n');
    await http(spec.port, 'POST', session + '/timeouts', { script: PAGE_MS + 10000, pageLoad: 30000 });
    const run = (kind, script, args) => http(spec.port, 'POST', `${session}/execute/${kind}`, { script, args: args || [] });
    // The window's size takes in the browser's own frame, so it is set by what is left of it.
    const size = async function () { return JSON.parse(await run('sync', 'return JSON.stringify([innerWidth, innerHeight, outerWidth, outerHeight, devicePixelRatio]);')); };
    await http(spec.port, 'POST', session + '/url', { url: 'about:blank' });
    let now = await size();
    await http(spec.port, 'POST', session + '/window/rect', { width: 1280 + now[2] - now[0], height: 800 + now[3] - now[1] });
    now = await size();
    if (now[0] !== 1280 || now[1] !== 800 || now[4] !== 1) {
      throw new Error(`the viewport is ${now[0]}x${now[1]} at ${now[4]}, not 1280x800 at 1`);
    }
    for (const name of names) {
      let answer;
      try {
        await http(spec.port, 'POST', session + '/url', { url: origin + (mode === 'capture' ? '/' + name : `/captured/${name}.html`) });
        const why = mode === 'capture' ? await run('async', WAIT, [PAGE_MS]) : '';
        if (why) {
          answer = { drop: why };
        } else {
          await run('async', SETTLE);
          answer = JSON.parse(await run('sync', mode === 'capture' ? SNAPSHOT : MEASURE));
        }
      } catch (error) {
        answer = { drop: `the browser failed: ${error.message.slice(0, 200)}` };
      }
      process.stdout.write(JSON.stringify(Object.assign({ name }, answer)) + '\n');
    }
  } catch (error) {
    process.stderr.write(`capture-driver: ${error.message}\n`);
    code = 1;
  }
  if (session) {
    await http(spec.port, 'DELETE', session).catch(() => null);
  }
  child.kill('SIGKILL');
  server.close();
  process.exitCode = code;
  setTimeout(() => process.exit(code), 200);
}

main();
