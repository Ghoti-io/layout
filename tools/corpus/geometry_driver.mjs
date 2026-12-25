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

// The geometry driver of layout's corpus (design.md §11), run inside the pinned browser image by record.py.
//
//   geometry_driver.mjs chromium|firefox CASES_DIR FONTS_DIR IMAGES_DIR FILE=FAMILY...    read case names (one JSON string a line) on standard input, write one answer a line
//   geometry_driver.mjs selftest                                 check the conversion of a page's report on planted reports
//
// It serves CASES_DIR at /cases/, exactly the files of FONTS_DIR named on its command line at /fonts/ (the files PINS
// names, whose hashes record.py has checked; each a font with the family its faces must have, or a style sheet with
// none), and the PNG, JPEG and SVG files of IMAGES_DIR at /images/ (the images images.py writes, which record.py has
// just written there), and nothing else, on a loopback port; anything else is a 404, which a case uses for an image
// that fails to load. For each case it loads /cases/<name>.html in a viewport
// of 1280x800 at device pixel ratio 1, loads the document's fonts and waits for them, and reads the border box of every element with
// an `id`, in document order, with getBoundingClientRect(). It also reads, through CSSOM View, the initial containing
// block (the viewport less its scrollbars), the viewport's scrolling area (`scrollWidth` and `scrollHeight` of the
// scrolling element), and for each element with an `id` that is a scroll container its scrolling area, its scrollport
// (`clientWidth`, `clientHeight`) and the scrollport's offset in its border box (`clientLeft`, `clientTop`). Those are
// whole CSS px in both engines, and are written in the engine's unit like the rest.
//
// The browser's scrollbars are its own: before the cases, it measures the thickness of a scrollbar, and of a
// `scrollbar-width: thin` one, on a page of its own, and the header carries both, in CSS px, as `scrollbar`. Layout
// answers each engine's recording in that engine's thickness.
//
// A case may declare a state for the page to be measured in, each as a `<meta name="..." content="...">`:
//
// - `top-layer` "modal ID" or "popover ID": `showModal()` or `showPopover()` on that element, in the order declared.
// - `scroll` "ID X Y": that element, or the viewport for `(viewport)`, scrolled to scrollLeft X, scrollTop Y (CSSOM View;
//   whole CSS px). The offsets the browser took (it clamps them) are read back and are part of the answer.
// - `hit` "X Y": the ids of the elements `elementsFromPoint(X, Y)` answers, topmost first, are part of the answer.
// - `resolved` "ID PROPERTY...", or "ID::PSEUDO PROPERTY...": the resolved value getComputedStyle() gives of each
//   property, as the browser writes it, is part of the answer.
// - `baseline` "ID": the element's first and last baselines, each as the distance from its border box's block-start
//   edge, are part of the answer. No DOM API reports a baseline, so it is read from where the engine puts a box aligned
//   to it: the element is put, at its measured size, in a flex row of its own beside an empty box, aligned `first
//   baseline` and then `last baseline`, and the empty box's edge is the baseline (an element with none has the one a
//   flex container synthesizes for it). The element and what is in it must be laid out there as they were, or the case
//   is an error; the element is then put back. It is the last thing measured. A block-level box in the flow only.
// - `fragments` "ID...": every client rectangle of each element, as getClientRects() lists them, is part of the answer: a
//   box broken across columns, or an inline box across lines, has one for each fragment.
// - `page` "ID...", or "" for the pages alone: the case is printed, and the rectangle of each element on each page is part
//   of the answer, with each page's size. No API reports a printed geometry, so it is read from the PDF the browser writes:
//   before printing, each element is given a background of its own, and what the PDF fills in that color is where it was
//   painted. Each rectangle is [page, x, y, width, height], from the top left corner of the page box, in order of page, y
//   and x, less what a clip cuts off (the page area's, for a box taller than it that cannot break). An element painted
//   as several rectangles has them all (a row group is painted cell by cell), and one that paints none has none. The
//   page is 480 by 288 px with margins of 48 px, web-platform-tests' for print reftests, unless the case's @page says
//   otherwise. Chromium paints a background on whole px, so a case must place its boxes on whole px: Firefox does not
//   round them, and a rectangle off the px is an error.
// - `page-mark` "NAME R G B", in a case with a `page`: what the pages fill in that color, as the element `(mark NAME)`:
//   for what has no element, a page's margin box or a pseudo-element, whose background the case sets itself.
// - `restyle` "ID DECLARATIONS": after the measurement, the element's `style` attribute is replaced by the declarations,
//   and the page is measured again: the answer's `then`.
//
// Each value is written as an integer in the engine's own unit (1/64 px for Chromium, 1/60 px for Firefox): the
// integer the engine laid the box out in. Both engines lay out in integers of their unit, and report them through
// floating point:
//
// - Chromium's 1/64 px values are exact in a float32 at every magnitude a case reaches, and so is the difference of
//   two, so a Chromium value must be n/64 exactly (or the float32 of it). Anything else is an error.
// - Firefox reports a rectangle through float32 arithmetic on its edges, so the value it gives is n/60 give or take a
//   few float32 ulps (a width of 20000 units reads 333.33331298828125, one ulp under the float32 of 20000/60). The
//   driver takes n when the value is within 1/8 unit of n/60: within the viewport an ulp is under 1/100 unit, so that
//   bound cannot reach a neighbour (half a unit away) and is never near met by the error it allows.
//
// A value further from a whole unit than that is not rounded to one: the case's answer is an error, because a
// recording that had to be rounded is not the engine's. The comparison of recordings is exact, in integers.
//
// At another device pixel ratio (`--ratio=R`) Chromium lays out in 1/64 device px, which is 1/(64 R) CSS px and that
// recording's unit; it is a float32 near n/(64 R), so 1/8 unit is allowed it too. Firefox's unit is the same at any ratio.
// A scroll position is a whole number of device px in Chromium and of CSS px in Firefox.
//
// The first line of the output is `#` and a JSON object naming the engine, the browser's version, the unit and the
// scrollbar thicknesses. The
// network is off; nothing but the browser's loopback connection to this server is used.

import { spawn } from 'node:child_process';
import { readFileSync, existsSync, statSync } from 'node:fs';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { createInterface } from 'node:readline';
import { join, normalize } from 'node:path';
import { inflateSync } from 'node:zlib';

const require = createRequire('/opt/browsers/package.json');
const WebSocket = require('ws');

const TIMEOUT_MS = 60000;
const VIEW_W = 1280;
const VIEW_H = 800;
const BLANK = 'data:text/html,%3C!doctype%20html%3E%3Ctitle%3Et%3C%2Ftitle%3E';
const NAME = /^[a-z0-9][a-z0-9-]*$/;
// The page a case is printed on, in CSS px; the BiDi command takes cm.
const PAGE_W = 480;
const PAGE_H = 288;
const PAGE_MARGIN = 48;
// The red of every background the driver gives an element to be printed; its green and blue say which element.
const MARK_RED = 7;
const MAX_MARKS = 256;

// The device pixel ratio the browser runs at (`--ratio=R`, 1 without it), set the way a display sets it and never by BiDi's
// `devicePixelRatio`: with that Chromium lays the page out as at 1.
const RATIO = (process.argv[2] || '').startsWith('--ratio=') ? Number(process.argv.splice(2, 1)[0].slice(8)) : 1;

const ENGINES = {
  chromium: {
    unit: 64 * RATIO,
    slack: RATIO === 1 ? 0 : 1 / 8,
    driver: ['/opt/chromedriver/chromedriver', ['--port=9515', '--allowed-ips=127.0.0.1']],
    port: 9515,
    capabilities: {
      browserName: 'chrome',
      webSocketUrl: true,
      'goog:chromeOptions': {
        binary: '/opt/chrome/chrome',
        args: ['--headless=new', '--no-sandbox', '--disable-gpu', '--disable-dev-shm-usage', '--no-first-run',
          '--disable-extensions', '--disable-background-networking', '--disable-component-update', '--disable-sync',
          // Grid lanes, behind a setting in this Chromium.
          '--enable-blink-features=CSSGridLanesLayout',
          '--no-proxy-server', `--force-device-scale-factor=${RATIO}`, '--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1', '--mute-audio'],
      },
    },
  },
  firefox: {
    unit: 60,
    slack: 1 / 8,
    driver: ['/opt/geckodriver/geckodriver', ['--port=4444', '--host=127.0.0.1', '--binary=/opt/firefox/firefox']],
    port: 4444,
    capabilities: {
      browserName: 'firefox',
      webSocketUrl: true,
      'moz:firefoxOptions': {
        binary: '/opt/firefox/firefox',
        args: ['-headless'],
        prefs: {
          'app.update.auto': false,
          'app.update.enabled': false,
          'datareporting.policy.dataSubmissionEnabled': false,
          'browser.shell.checkDefaultBrowser': false,
          'network.proxy.type': 1,
          'network.proxy.http': '127.0.0.1',
          'network.proxy.http_port': 9,
          'network.proxy.ssl': '127.0.0.1',
          'network.proxy.ssl_port': 9,
          'remote.log.level': 'Fatal',
          'layout.css.prefers-color-scheme.content-override': 1,
          'layout.css.devPixelsPerPx': String(RATIO),
          // Scroll-driven Animations, off by default in this Firefox: the view timelines' cases read their progress.
          'layout.css.scroll-driven-animations.enabled': true,
          // Scrollbars that take space, as Chromium's do here: this Firefox's default without a desktop is overlay ones, which
          // are 0 px thick in layout and fade.
          'ui.useOverlayScrollbars': 0,
          // Grid lanes, off by default in this Firefox.
          'layout.css.display-grid-lanes.enabled': true,
        },
      },
    },
  },
};

function fail(message) {
  process.stderr.write(`geometry-driver: ${message}\n`);
  process.exit(2);
}

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

const FONT_TYPES = { css: 'text/css', ttf: 'font/ttf', otf: 'font/otf', woff2: 'font/woff2' };
const IMAGE_TYPES = { png: 'image/png', jpg: 'image/jpeg', svg: 'image/svg+xml' };
const IMAGE_NAME = /^[a-z0-9][a-z0-9-]*\.(png|jpg|svg)$/;

function serve(cases, fonts, images, files) {
  const FONT_FILES = {};
  for (const name of Object.keys(files)) {
    FONT_FILES['/fonts/' + name] = FONT_TYPES[name.split('.').pop()];
  }
  const server = createServer((req, res) => {
    const path = decodeURIComponent((req.url || '/').split('?')[0].split('#')[0]);
    let file = null;
    let type = null;
    if (FONT_FILES[path]) {
      file = join(fonts, path.slice('/fonts/'.length));
      type = FONT_FILES[path];
    } else if (path.startsWith('/images/') && IMAGE_NAME.test(path.slice(8))) {
      file = join(images, path.slice(8));
      type = IMAGE_TYPES[path.split('.').pop()];
    } else if (path.startsWith('/cases/') && path.endsWith('.html') && NAME.test(path.slice(7, -5))) {
      file = normalize(join(cases, path.slice(7)));
      type = 'text/html; charset=utf-8';
    }
    if (!file || !existsSync(file) || !statSync(file).isFile()) {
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
  const response = await fetch(`http://127.0.0.1:${port}${path}`, {
    method,
    headers: { 'content-type': 'application/json' },
    body: body === undefined ? undefined : JSON.stringify(body),
    signal: AbortSignal.timeout(TIMEOUT_MS),
  });
  const text = await response.text();
  let json;
  try {
    json = JSON.parse(text);
  } catch {
    throw new Error(`${method} ${path}: ${response.status} ${text.slice(0, 200)}`);
  }
  if (!response.ok) {
    throw new Error(`${method} ${path}: ${response.status} ${JSON.stringify(json).slice(0, 300)}`);
  }
  return json.value;
}

class Session {
  constructor(engine) {
    this.spec = ENGINES[engine];
    this.child = null;
    this.ws = null;
    this.id = null;
    this.next = 1;
    this.pending = new Map();
    this.context = null;
  }

  async start() {
    const [binary, args] = this.spec.driver;
    this.child = spawn(binary, args, { stdio: ['ignore', 'ignore', 'ignore'] });
    this.child.on('error', (e) => fail(`${binary}: ${e.message}`));
    let ready = false;
    for (let i = 0; i < 100 && !ready; i++) {
      try {
        await http(this.spec.port, 'GET', '/status');
        ready = true;
      } catch {
        await sleep(100);
      }
    }
    if (!ready) {
      fail(`${binary} did not answer on port ${this.spec.port}`);
    }
    const value = await http(this.spec.port, 'POST', '/session', { capabilities: { alwaysMatch: this.spec.capabilities } });
    this.id = value.sessionId;
    this.browserVersion = value.capabilities.browserVersion;
    const url = value.capabilities.webSocketUrl;
    if (!url) {
      fail('the session has no BiDi socket (webSocketUrl)');
    }
    this.ws = new WebSocket(url);
    await new Promise((resolve, reject) => {
      this.ws.once('open', resolve);
      this.ws.once('error', reject);
    });
    this.ws.on('message', (data) => {
      let message;
      try {
        message = JSON.parse(data.toString());
      } catch {
        return;
      }
      const waiter = this.pending.get(message.id);
      if (waiter) {
        this.pending.delete(message.id);
        waiter(message);
      }
    });
    const tree = await this.send('browsingContext.getTree', {});
    this.context = tree.contexts[0].context;
  }

  send(method, params) {
    const id = this.next++;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new Error(`${method}: no answer in ${TIMEOUT_MS} ms`));
      }, TIMEOUT_MS);
      this.pending.set(id, (message) => {
        clearTimeout(timer);
        if (message.type === 'error') {
          reject(new Error(`${method}: ${message.error}: ${message.message}`));
        } else {
          resolve(message.result);
        }
      });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }

  async call(declaration) {
    const result = await this.send('script.callFunction', {
      functionDeclaration: declaration,
      arguments: [],
      awaitPromise: true,
      target: { context: this.context },
      resultOwnership: 'none',
    });
    if (result.type === 'exception') {
      throw new Error(`script: ${JSON.stringify(result.exceptionDetails).slice(0, 300)}`);
    }
    return result.result.value;
  }

  // The page printed, as the bytes of a PDF.
  async print() {
    const cm = (px) => px * 2.54 / 96;
    const margin = cm(PAGE_MARGIN);
    const result = await this.send('browsingContext.print', {
      context: this.context,
      background: true,
      shrinkToFit: false,
      page: { width: cm(PAGE_W), height: cm(PAGE_H) },
      margin: { top: margin, right: margin, bottom: margin, left: margin },
    });
    return Buffer.from(result.data, 'base64');
  }

  async stop() {
    try {
      this.ws && this.ws.close();
    } catch { /* closing */ }
    try {
      this.id && await http(this.spec.port, 'DELETE', `/session/${this.id}`);
    } catch { /* the browser may already be gone */ }
    if (this.child) {
      this.child.kill('SIGKILL');
      await new Promise((resolve) => this.child.once('exit', resolve));
    }
  }
}

// Runs in the page before anything is measured. Layout is forced, every face the document declares is loaded (a face loads
// only when text uses it, and a case with no text uses none), and the fonts are waited for. Then the declared state is
// applied: the top layer first, then the scroll positions, which depend on the boxes it leaves.
const SETUP = `async function () {
  void document.documentElement.offsetWidth;
  const loads = [];
  document.fonts.forEach(function (f) { loads.push(f.load().catch(function () { return null; })); });
  await Promise.all(loads);
  await document.fonts.ready;
  const declared = function (name) {
    return Array.from(document.querySelectorAll('meta[name="' + name + '"]'), function (m) { return m.content; });
  };
  const element = function (id) {
    const e = document.getElementById(id);
    if (!e) {
      throw new Error('no element with the id ' + id);
    }
    return e;
  };
  for (const content of declared('top-layer')) {
    const m = /^(modal|popover) (\\S+)$/.exec(content);
    if (!m) {
      throw new Error('not a top-layer declaration: ' + content);
    }
    element(m[2])[m[1] === 'modal' ? 'showModal' : 'showPopover']();
  }
  void document.documentElement.offsetWidth;
  for (const content of declared('scroll')) {
    const m = /^(\\S+) (-?[0-9]+) (-?[0-9]+)$/.exec(content);
    if (!m) {
      throw new Error('not a scroll declaration: ' + content);
    }
    const to = m[1] === '(viewport)' ? window : element(m[1]);
    to.scrollTo({ left: Number(m[2]), top: Number(m[3]), behavior: 'instant' });
  }
  // An animation on a scroll or view timeline takes its new time at the next rendering update.
  await new Promise(function (r) { requestAnimationFrame(function () { requestAnimationFrame(r); }); });
  return '';
}`;

// Runs in the page after the first measurement: each declared restyle. Answers whether there was one.
const RESTYLE = `function () {
  const all = document.querySelectorAll('meta[name="restyle"]');
  for (const meta of all) {
    const at = meta.content.indexOf(' ');
    const id = at < 0 ? meta.content : meta.content.slice(0, at);
    const e = document.getElementById(id);
    if (!e) {
      throw new Error('no element with the id ' + id);
    }
    e.setAttribute('style', at < 0 ? '' : meta.content.slice(at + 1));
  }
  return all.length > 0 ? 'yes' : '';
}`;

// Runs in the page. Layout is forced and the fonts are waited for (a restyle may use a face nothing had); every face
// must then be loaded, and be of a pinned family (each case is laid out in the pinned fonts, and a face that is not loaded
// means the recording is of a fallback font).
const MEASURE = `async function () {
  void document.documentElement.offsetWidth;
  const loads = [];
  document.fonts.forEach(function (f) { loads.push(f.load().catch(function () { return null; })); });
  await Promise.all(loads);
  await document.fonts.ready;
  // What a browser decides while it updates the rendering (which \`content-visibility: auto\` boxes are relevant to
  // the user) is decided before the case is measured.
  await new Promise(function (frame) { requestAnimationFrame(function () { requestAnimationFrame(frame); }); });
  void document.documentElement.offsetWidth;
  const declared = function (name) {
    return Array.from(document.querySelectorAll('meta[name="' + name + '"]'), function (m) { return m.content; });
  };
  const faces = [];
  document.fonts.forEach(function (f) { faces.push([String(f.family).replace(/["']/g, ''), f.status]); });
  const boxes = [];
  const scrollers = [];
  const root = document.documentElement;
  const body = document.body;
  const shown = function (s) { return s === 'hidden' || s === 'scroll' || s === 'auto'; };
  const rs = getComputedStyle(root);
  // CSS Overflow 3, 3.3: the element whose overflow the viewport takes, which is then no scroll container itself. CSS
  // Containment 2, 3: containment on the html element or the body keeps the body's own.
  const contained = function (s) {
    return s.contain !== 'none' || (s.contentVisibility !== undefined && s.contentVisibility !== 'visible');
  };
  const source = rs.overflowX === 'visible' && rs.overflowY === 'visible' && body && body.localName === 'body' &&
      body.parentElement === root && getComputedStyle(body).display !== 'none' && !contained(rs) &&
      !contained(getComputedStyle(body)) ? body : root;
  const fragments = [];
  for (const content of declared('fragments')) {
    for (const id of content.split(' ')) {
      const e = document.getElementById(id);
      if (!e) {
        throw new Error('no element for the fragments of ' + id);
      }
      fragments.push([id, Array.from(e.getClientRects(), function (r) { return [r.x, r.y, r.width, r.height]; })]);
    }
  }
  const REPLACED = ['img', 'video', 'canvas', 'iframe', 'embed', 'object', 'input', 'textarea', 'select', 'button'];
  for (const e of document.querySelectorAll('[id]')) {
    // What is inside an svg element has no CSS box: its geometry is SVG's, which the case is not about.
    if (e.ownerSVGElement) {
      continue;
    }
    const r = e.getBoundingClientRect();
    boxes.push([e.id, r.x, r.y, r.width, r.height]);
    const s = getComputedStyle(e);
    // A scroll container (CSS Overflow 3, 3.1): overflow applies to block, flex and grid containers, not to inline
    // boxes, tables and their parts, or replaced elements. A marquee is left out: what it scrolls over, and where, is
    // its animation's (HTML rendering, "The marquee element"), which each browser makes by padding its content.
    if (e !== root && e !== source && (shown(s.overflowX) || shown(s.overflowY)) && e.getClientRects().length > 0 &&
        s.display !== 'inline' && s.display !== 'contents' && s.display.indexOf('table') < 0 &&
        REPLACED.indexOf(e.localName) < 0 && e.localName !== 'marquee') {
      scrollers.push([e.id, e.scrollWidth, e.scrollHeight, e.clientWidth, e.clientHeight, e.clientLeft, e.clientTop]);
    }
  }
  const scrolling = document.scrollingElement || root;
  const scrolls = declared('scroll').map(function (content) {
    const id = content.slice(0, content.indexOf(' '));
    const e = id === '(viewport)' ? null : document.getElementById(id);
    return e ? [id, e.scrollLeft, e.scrollTop] : [id, window.scrollX, window.scrollY];
  });
  const hits = declared('hit').map(function (content) {
    const m = /^([0-9]+) ([0-9]+)$/.exec(content);
    if (!m) {
      throw new Error('not a hit declaration: ' + content);
    }
    const x = Number(m[1]);
    const y = Number(m[2]);
    return [x, y, document.elementsFromPoint(x, y).map(function (e) { return e.id; }).filter(function (id) { return id; })];
  });
  // Each declared resolved value: getComputedStyle() of an element, or of one of its pseudo-elements.
  const resolved = [];
  for (const content of declared('resolved')) {
    const [target, ...properties] = content.split(' ');
    const at = target.indexOf('::');
    const e = document.getElementById(at < 0 ? target : target.slice(0, at));
    if (!e) {
      throw new Error('no element for the resolved values of ' + content);
    }
    const style = getComputedStyle(e, at < 0 ? null : target.slice(at));
    for (const property of properties) {
      resolved.push([target, property, style.getPropertyValue(property)]);
    }
  }
  const baselines = declared('baseline').map(function (id) {
    const e = document.getElementById(id);
    if (!e) {
      throw new Error('no element for the baseline of ' + id);
    }
    const s = getComputedStyle(e);
    if (/^(inline|contents|none)$/.test(s.display) || /^(absolute|fixed)$/.test(s.position) || s.float !== 'none') {
      throw new Error('a baseline is read of a block-level box in the flow, which ' + id + ' is not');
    }
    const relative = function () {
      const o = e.getBoundingClientRect();
      return [e].concat(Array.from(e.querySelectorAll('*'))).map(function (n) {
        const r = n.getBoundingClientRect();
        return [r.x - o.x, r.y - o.y, r.width, r.height];
      });
    };
    const size = e.getBoundingClientRect();
    const before = relative();
    const mode = s.writingMode;
    const style = e.getAttribute('style');
    const parent = e.parentNode;
    const next = e.nextSibling;
    const read = ['first', 'last'].map(function (which) {
      const row = document.createElement('x-baseline-row');
      row.setAttribute('style', 'all:unset!important;display:flex!important;align-items:' + which +
          ' baseline!important;inline-size:max-content!important;writing-mode:' + mode + '!important');
      const probe = document.createElement('x-baseline-probe');
      probe.setAttribute('style', 'all:unset!important;display:block!important;flex:none!important;width:0!important;height:0!important');
      const fixed = { 'box-sizing': 'border-box', width: size.width + 'px', height: size.height + 'px', 'min-width': '0',
        'min-height': '0', 'max-width': 'none', 'max-height': 'none', margin: '0', flex: 'none', 'align-self': 'auto' };
      for (const name of Object.keys(fixed)) {
        e.style.setProperty(name, fixed[name], 'important');
      }
      parent.insertBefore(row, next);
      row.appendChild(e);
      row.appendChild(probe);
      const after = relative();
      const same = after.length === before.length && after.every(function (r, i) {
        return r.every(function (v, k) { return Math.abs(v - before[i][k]) < 1 / 32; });
      });
      const o = e.getBoundingClientRect();
      const p = probe.getBoundingClientRect();
      const at = /-rl$/.test(mode) ? o.right - p.right : /-lr$/.test(mode) ? p.x - o.x : p.y - o.y;
      parent.insertBefore(e, row);
      row.remove();
      if (style === null) {
        e.removeAttribute('style');
      } else {
        e.setAttribute('style', style);
      }
      if (!same) {
        throw new Error('the baseline probe changes the layout of ' + id);
      }
      return at;
    });
    return [id, read[0], read[1]];
  });
  return JSON.stringify({
    faces: faces,
    baselines: baselines,
    fragments: fragments,
    resolved: resolved,
    scroll: [window.scrollX, window.scrollY],
    scrolls: scrolls,
    hits: hits,
    viewport: [window.innerWidth, window.innerHeight],
    page: [scrolling.scrollWidth, scrolling.scrollHeight],
    scrollers: scrollers,
    // CSSOM View: the viewport's size excluding scrollbars is the root element's client size, except in quirks mode,
    // where the root's is its own box and the body element's is the viewport's.
    icb: (function () {
      const v = document.compatMode === 'BackCompat' && document.body ? document.body : document.documentElement;
      return [v.clientWidth, v.clientHeight];
    })(),
    boxes: boxes,
  });
}`;

// Runs in the page before it is printed: gives each element of a `page` declaration its own background, and answers the
// ids in the order of their colors and the declared marks; '' when the case declares no page.
const MARK = `function () {
  const all = document.querySelectorAll('meta[name="page"]');
  if (!all.length) {
    return '';
  }
  const ids = [];
  all.forEach(function (m) { ids.push.apply(ids, m.content.split(' ').filter(function (id) { return id; })); });
  window.unmarked = ids.map(function (id, i) {
    const e = document.getElementById(id);
    if (!e) {
      throw new Error('no element to print with the id ' + id);
    }
    const before = [e, e.getAttribute('style')];
    e.style.setProperty('background', 'rgb(${MARK_RED},' + (i >> 4) + ',' + (i & 15) + ')', 'important');
    e.style.setProperty('print-color-adjust', 'exact', 'important');
    return before;
  });
  const marks = Array.from(document.querySelectorAll('meta[name="page-mark"]'), function (m) {
    const parts = /^([a-z0-9-]+) ([0-9]+) ([0-9]+) ([0-9]+)$/.exec(m.content);
    if (!parts) {
      throw new Error('not a page-mark declaration: ' + m.content);
    }
    return [parts[1], Number(parts[2]), Number(parts[3]), Number(parts[4])];
  });
  return JSON.stringify({ ids: ids, marks: marks });
}`;
const UNMARK = `function () {
  window.unmarked.reverse().forEach(function (before) {
    if (before[1] === null) {
      before[0].removeAttribute('style');
    } else {
      before[0].setAttribute('style', before[1]);
    }
  });
  delete window.unmarked;
  return '';
}`;

// The tokens of a PDF object or content stream: numbers, operators and names (a name keeps its `/`), and the brackets of
// arrays and dictionaries. Strings are tokens of their own, which nothing here reads.
function pdfTokens(text) {
  const out = [];
  const token = /\s+|%[^\r\n]*|<<|>>|<[0-9A-Fa-f\s]*>|\[|\]|\/[^\s()<>[\]{}/%]*|[^\s()<>[\]{}/%]+|\(/y;
  while (token.lastIndex < text.length) {
    const at = token.lastIndex;
    const m = token.exec(text);
    if (!m) {
      throw new Error(`the PDF has ${JSON.stringify(text.slice(at, at + 20))}, which is no token`);
    }
    if (m[0] === '(') {
      let depth = 1;
      let i = token.lastIndex;
      for (; i < text.length && depth > 0; i++) {
        depth += text[i] === '(' ? 1 : text[i] === ')' ? -1 : 0;
        i += text[i] === '\\' ? 1 : 0;
      }
      token.lastIndex = i;
      out.push('(string)');
    } else if (!/^[\s%]/.test(m[0])) {
      out.push(m[0]);
    }
  }
  return out;
}

// A PDF value from its tokens: a number, a name, an array, a dictionary as a Map, or a reference as { ref }.
function pdfValue(tokens, at) {
  const t = tokens[at.i++];
  if (t === '[') {
    const list = [];
    while (tokens[at.i] !== ']') {
      if (at.i >= tokens.length) {
        throw new Error('the PDF has an array without an end');
      }
      list.push(pdfValue(tokens, at));
    }
    at.i++;
    return list;
  }
  if (t === '<<') {
    const map = new Map();
    while (tokens[at.i] !== '>>') {
      if (at.i >= tokens.length) {
        throw new Error('the PDF has a dictionary without an end');
      }
      const key = tokens[at.i++];
      map.set(key, pdfValue(tokens, at));
    }
    at.i++;
    return map;
  }
  if (/^[0-9]+$/.test(t) && /^[0-9]+$/.test(tokens[at.i] || '') && tokens[at.i + 1] === 'R') {
    at.i += 2;
    return { ref: Number(t) };
  }
  return /^[-+.0-9]/.test(t) && Number.isFinite(Number(t)) ? Number(t) : t;
}

// The pages of a PDF as the two browsers write one (Skia's writer in both: plain objects, streams plain or deflated), each
// { width, height, fills }: its size in CSS px and every rectangle filled in one color, { color, rect } with rect
// [x0, y0, x1, y1] in CSS px from the top left corner, less what is clipped away. A fill in a color that is no axis-parallel
// rectangle has the rect null.
function readPdf(bytes) {
  const file = bytes.toString('latin1');
  const objects = new Map();
  const start = /(?:^|[\r\n])([0-9]+) 0 obj\b/g;
  for (let m = start.exec(file); m; m = start.exec(file)) {
    const from = start.lastIndex;
    const end = file.indexOf('endobj', from);
    const stream = file.slice(from, end < 0 ? file.length : end).search(/>>\s*stream\r?\n/);
    const head = stream < 0 ? file.slice(from, end) : file.slice(from, from + stream + 2);
    const value = pdfValue(pdfTokens(head), { i: 0 });
    let data = null;
    if (stream >= 0) {
      const at = file.indexOf('stream', from + stream) + 6;
      const first = at + (file[at] === '\r' ? 2 : 1);
      const length = value.get('/Length');
      if (typeof length !== 'number') {
        throw new Error('the PDF has a stream whose length is not a number');
      }
      data = bytes.subarray(first, first + length);
      start.lastIndex = first + length;
    }
    objects.set(Number(m[1]), { value, data });
  }
  const of = (v) => (v && v.ref !== undefined ? (objects.get(v.ref) || {}).value : v);
  const text = (ref) => {
    const o = objects.get(ref.ref);
    const filter = o.value.get('/Filter');
    if (filter !== undefined && filter !== '/FlateDecode') {
      throw new Error(`the PDF has content filtered by ${filter}`);
    }
    return (filter ? inflateSync(o.data) : o.data).toString('latin1');
  };
  const times = (m, n) => [m[0] * n[0] + m[1] * n[2], m[0] * n[1] + m[1] * n[3], m[2] * n[0] + m[3] * n[2],
    m[2] * n[1] + m[3] * n[3], m[4] * n[0] + m[5] * n[2] + n[4], m[4] * n[1] + m[5] * n[3] + n[5]];
  const run = (content, resources, state, fills) => {
    const xobjects = of(resources && of(resources).get('/XObject'));
    const saved = [];
    let args = [];
    let path = [];
    let clipping = false;
    // The path as one rectangle in the page's space; null when it is anything else.
    const only = () => (path.length === 1 && path[0] ? path[0] : null);
    const cut = (r, c) => [Math.max(r[0], c[0]), Math.max(r[1], c[1]), Math.min(r[2], c[2]), Math.min(r[3], c[3])];
    const painted = (fill) => {
      if (fill && path.length && state.color) {
        // Several rectangles in one path are that many fills.
        for (const r of path.every((x) => x) ? path : [null]) {
          const rect = r && cut(r, state.clip);
          if (!rect || (rect[2] > rect[0] && rect[3] > rect[1])) {
            fills.push({ color: state.color, rect });
          }
        }
      }
      if (clipping) {
        // A clip that is not one rectangle is left out: what it cuts off is then reported, never the reverse.
        state.clip = only() ? cut(only(), state.clip) : state.clip;
      }
      path = [];
      clipping = false;
    };
    for (const t of pdfTokens(content)) {
      if (/^[-+.0-9/(<>[\]]/.test(t)) {
        args.push(t);
        continue;
      }
      const n = args.map(Number);
      if (t === 'q') {
        saved.push({ ...state });
      } else if (t === 'Q') {
        state = saved.pop();
        if (!state) {
          throw new Error('the PDF restores a state it did not save');
        }
      } else if (t === 'cm') {
        state.m = times(n, state.m);
      } else if (t === 'rg') {
        state.color = n.map((v) => Math.round(v * 255));
      } else if (t === 'g') {
        state.color = [n[0], n[0], n[0]].map((v) => Math.round(v * 255));
      } else if (t === 'scn' || t === 'sc' || t === 'cs' || t === 'k') {
        state.color = null;
      } else if (t === 're') {
        const m = state.m;
        const straight = (m[1] === 0 && m[2] === 0) || (m[0] === 0 && m[3] === 0);
        const at = (x, y) => [m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5]];
        const [a, b] = [at(n[0], n[1]), at(n[0] + n[2], n[1] + n[3])];
        path.push(straight ? [Math.min(a[0], b[0]), Math.min(a[1], b[1]), Math.max(a[0], b[0]), Math.max(a[1], b[1])] : null);
      } else if (t === 'm' || t === 'l' || t === 'c' || t === 'v' || t === 'y') {
        path.push(null);
      } else if (t === 'W' || t === 'W*') {
        clipping = true;
      } else if (/^(f|F|f\*|B|B\*|b|b\*)$/.test(t)) {
        painted(true);
      } else if (t === 'n' || t === 'S' || t === 's') {
        painted(false);
      } else if (t === 'Do') {
        const ref = xobjects && xobjects.get(args[0]);
        const form = ref && of(ref);
        if (form && form.get('/Subtype') === '/Form') {
          const matrix = form.get('/Matrix') || [1, 0, 0, 1, 0, 0];
          run(text(ref), form.get('/Resources') || resources, { ...state, m: times(matrix, state.m) }, fills);
        }
      }
      args = [];
    }
  };
  const trailer = file.lastIndexOf('trailer');
  if (trailer < 0) {
    throw new Error('the PDF has no trailer');
  }
  const root = of(pdfValue(pdfTokens(file.slice(trailer + 7, file.indexOf('startxref', trailer))), { i: 0 }).get('/Root'));
  const pages = [];
  const walk = (node, inherited) => {
    const own = { box: of(node.get('/MediaBox')) || inherited.box, resources: node.get('/Resources') || inherited.resources };
    if (node.get('/Type') === '/Pages') {
      of(node.get('/Kids')).forEach((kid) => walk(of(kid), own));
      return;
    }
    const box = own.box;
    const fills = [];
    const contents = node.get('/Contents');
    // PDF points, y up from the bottom, to CSS px (4/3 of a point), y down from the top.
    const to = [4 / 3, 0, 0, -4 / 3, -box[0] * 4 / 3, box[3] * 4 / 3];
    const size = [(box[2] - box[0]) * 4 / 3, (box[3] - box[1]) * 4 / 3];
    run((Array.isArray(contents) ? contents : [contents]).map(text).join('\n'), own.resources,
      { m: to, color: [0, 0, 0], clip: [0, 0, ...size] }, fills);
    pages.push({ width: size[0], height: size[1], fills });
  };
  walk(of(root.get('/Pages')), { box: null, resources: null });
  return pages;
}

// Where the marked elements are on the pages: [name, [[page, x, y, width, height], ...]] for `(pages)`, each page's own box,
// then each element and each declared mark, in CSS px.
function printed(pages, { ids, marks }) {
  if (ids.length > MAX_MARKS) {
    throw new Error(`${ids.length} elements to print, more than ${MAX_MARKS}`);
  }
  const wanted = ids.map((id, i) => [id, [MARK_RED, i >> 4, i & 15]]).concat(marks.map(([name, ...color]) => [`(mark ${name})`, color]));
  const out = [['(pages)', pages.map((page, i) => [i + 1, 0, 0, page.width, page.height])]];
  for (const [name, color] of wanted) {
    if (wanted.some(([other, c]) => other !== name && c.join() === color.join())) {
      throw new Error(`${name} is printed in the color of another element or mark`);
    }
    const rects = [];
    pages.forEach((page, i) => {
      for (const fill of page.fills.filter((f) => f.color.join() === color.join())) {
        if (!fill.rect) {
          throw new Error(`${name} is not painted as a rectangle on page ${i + 1}`);
        }
        const [x0, y0, x1, y1] = fill.rect;
        rects.push([i + 1, x0, y0, x1 - x0, y1 - y0]);
      }
    });
    rects.sort((a, b) => a[0] - b[0] || Math.round(a[2] - b[2]) || a[1] - b[1]);
    out.push([name, rects]);
  }
  return out;
}

// Runs in the probe page: the thickness of each kind of scrollbar, in CSS px, as the browser lays it out.
const PROBE_PAGE = 'data:text/html,' + encodeURIComponent('<!doctype html><title>p</title>' +
  '<div id="auto" style="overflow:scroll;width:100px;height:100px;border:0;padding:0"></div>' +
  '<div id="thin" style="overflow:scroll;scrollbar-width:thin;width:100px;height:100px;border:0;padding:0"></div>');
const PROBE = `function () {
  return JSON.stringify(['auto', 'thin'].map(function (id) {
    const e = document.getElementById(id);
    return [100 - e.clientWidth, 100 - e.clientHeight];
  }));
}`;

// The thicknesses [auto, thin] from the probe's report; an error when a scrollbar is not as thick across as along the
// other axis, or is not a positive whole px no thicker than an auto one.
function thickness(raw) {
  const got = JSON.parse(raw);
  for (const [w, h] of got) {
    if (!Number.isInteger(w) || w <= 0 || w !== h) {
      return { error: `a scrollbar of ${w} by ${h} px: not one positive whole thickness` };
    }
  }
  if (got[1][0] > got[0][0]) {
    return { error: `a thin scrollbar of ${got[1][0]} px is thicker than an auto one of ${got[0][0]} px` };
  }
  return { scrollbar: [got[0][0], got[1][0]] };
}

// The integer n with n/unit equal to `value` (exactly, as float32, or within `slack` units); null if there is none.
const SCROLL_FIELDS = ['scrollWidth', 'scrollHeight', 'clientWidth', 'clientHeight', 'clientLeft', 'clientTop'];

function whole(value, unit, slack) {
  if (typeof value !== 'number' || !Number.isFinite(value) || Math.abs(value) > 4 * VIEW_W) {
    return null;
  }
  const n = Math.round(value * unit);
  if (n / unit === value || Math.fround(n / unit) === value || Math.abs(value * unit - n) <= slack) {
    return n;
  }
  return null;
}

// How far from a whole CSS px a printed length may be: a PDF's numbers are decimals of points, and Chromium's page is a
// whole number of its printer's 1/300 inch, so a page 300 px tall is written as 299.84.
const PRINT_SLACK = 1 / 50;
const PAGE_SLACK = 1 / 3;

// Whether a browser can be scrolled to `v` CSS px at a device pixel ratio: a whole number of device px in Chromium, which it reports
// as a float32, and of CSS px in Firefox.
function scrollable(v, ratio) {
  return Number.isInteger(v) || (ratio !== 1 && Math.abs(v * ratio - Math.round(v * ratio)) <= 1e-3);
}

function convert(raw, unit, slack, families) {
  const page = JSON.parse(raw);
  if (page.faces.length === 0) {
    return { error: 'the page has no font face: every case uses the pinned fonts' };
  }
  for (const [family, status] of page.faces) {
    if (!families.has(family) || status !== 'loaded') {
      return { error: `font face ${family} is ${status}, not a loaded pinned family` };
    }
  }
  const declaredViewport = page.scrolls.find(([id]) => id === '(viewport)');
  const [sx, sy] = declaredViewport ? [declaredViewport[1], declaredViewport[2]] : [0, 0];
  if (page.scroll[0] !== sx || page.scroll[1] !== sy) {
    return { error: `the page is scrolled (${page.scroll})` };
  }
  const icb = page.icb.map((v) => whole(v, unit, 0));
  if (icb.includes(null)) {
    return { error: `the initial containing block ${page.icb} is not whole units` };
  }
  if (page.viewport[0] !== VIEW_W || page.viewport[1] !== VIEW_H) {
    return { error: `the viewport is ${page.viewport}, not ${VIEW_W}x${VIEW_H}` };
  }
  // CSSOM View's scroll and client sizes are whole CSS px (long), so each is exactly that many px in the unit.
  const px = (v) => (Number.isInteger(v) && v >= 0 && v <= 4 * VIEW_W ? v * unit : null);
  const scrolling = page.page.map(px);
  if (scrolling.includes(null)) {
    return { error: `the viewport's scrolling area ${page.page} is not whole px` };
  }
  if (page.boxes.length === 0) {
    return { error: 'no element has an id' };
  }
  const seen = new Set();
  const boxes = [];
  let residual = 0;
  for (const [id, ...values] of page.boxes) {
    if (seen.has(id)) {
      return { error: `two elements have the id ${JSON.stringify(id)}` };
    }
    seen.add(id);
    const n = values.map((v) => whole(v, unit, slack));
    const bad = n.indexOf(null);
    if (bad >= 0) {
      return { error: `${id}: ${['x', 'y', 'width', 'height'][bad]} ${values[bad]} is not a whole number of 1/${unit} px` };
    }
    values.forEach((v, i) => { residual = Math.max(residual, Math.abs(v * unit - n[i])); });
    boxes.push([id, ...n]);
  }
  const scrollers = [];
  for (const [id, ...values] of page.scrollers) {
    if (!seen.has(id)) {
      return { error: `${id}: a scroll container that is not a measured element` };
    }
    const n = values.map(px);
    const bad = n.indexOf(null);
    if (bad >= 0) {
      return { error: `${id}: ${SCROLL_FIELDS[bad]} ${values[bad]} is not a whole number of px` };
    }
    scrollers.push([id, ...n]);
  }
  // A scroll position is CSSOM View's, negative where the scrolling area extends to the left of or above its origin.
  const scrolls = [];
  const scrolled = new Set();
  for (const [id, ...values] of page.scrolls) {
    if (id !== '(viewport)' && !scrollers.some((row) => row[0] === id)) {
      return { error: `${id}: scrolled, and not a measured scroll container` };
    }
    if (scrolled.has(id)) {
      return { error: `${id}: scrolled twice` };
    }
    scrolled.add(id);
    if (!values.every((v) => scrollable(v, RATIO) && Math.abs(v) <= 4 * VIEW_W)) {
      return { error: `${id}: the scroll position ${values} is not whole px` };
    }
    scrolls.push([id, ...values.map((v) => Math.round(v * unit))]);
  }
  const hits = [];
  for (const [x, y, ids] of page.hits) {
    if (!(x < VIEW_W && y < VIEW_H)) {
      return { error: `the hit point ${x} ${y} is outside the viewport` };
    }
    hits.push([x, y, ids.filter((id) => seen.has(id))]);
  }
  for (const [target, property, value] of page.resolved) {
    if (typeof value !== 'string' || value === '') {
      return { error: `${target}: ${property} has no resolved value` };
    }
  }
  const baselines = [];
  for (const [id, ...values] of page.baselines) {
    if (!seen.has(id)) {
      return { error: `${id}: a baseline of an element that is not measured` };
    }
    const n = values.map((v) => whole(v, unit, slack));
    if (n.includes(null)) {
      return { error: `${id}: the baselines ${values} are not whole numbers of 1/${unit} px` };
    }
    values.forEach((v, i) => { residual = Math.max(residual, Math.abs(v * unit - n[i])); });
    baselines.push([id, ...n]);
  }
  const fragments = [];
  for (const [id, rects] of page.fragments) {
    if (!seen.has(id)) {
      return { error: `${id}: fragments of an element that is not measured` };
    }
    const row = [];
    for (const rect of rects) {
      const n = rect.map((v) => whole(v, unit, slack));
      if (n.includes(null)) {
        return { error: `${id}: the fragment ${rect} is not whole numbers of 1/${unit} px` };
      }
      rect.forEach((v, i) => { residual = Math.max(residual, Math.abs(v * unit - n[i])); });
      row.push(n);
    }
    fragments.push([id, row]);
  }
  const pages = [];
  for (const [id, rects] of page.pages) {
    const row = [];
    for (const [number, ...rect] of rects) {
      const n = rect.map(Math.round);
      if (rect.some((v, i) => Math.abs(v - n[i]) > (id === '(pages)' ? PAGE_SLACK : PRINT_SLACK))) {
        return { error: `${id}: the rectangle ${rect} on page ${number} is not whole CSS px` };
      }
      row.push([number, ...n.map((v) => v * unit)]);
    }
    pages.push([id, row]);
  }
  // The largest distance of a reported value from the whole unit taken for it, in units: the evidence that the
  // slack above was never close to being needed in full.
  return { viewport: page.viewport.map((v) => v * unit), icb, page: scrolling, boxes, scrollers, scrolls, hits, resolved: page.resolved, baselines,
    fragments, pages, then: null,
    residual: Number(residual.toPrecision(3)) };
}

// The case's answer: its measurement, with the second one (of a restyled page) as `then`.
function answered(first, second) {
  if (first.error || !second) {
    return first;
  }
  if (second.error) {
    return { error: `after the restyle: ${second.error}` };
  }
  const { viewport, residual, then, ...rest } = second;
  return Object.assign({}, first, { then: rest, residual: Math.max(first.residual, residual) });
}

// What `f` answers, or its error, for the self-test.
function attempt(f) {
  try {
    return f();
  } catch (e) {
    return { error: e.message };
  }
}

// A PDF of two pages of 400 by 300 px as the browsers write one, for the self-test. Page one: the mark at the corner, and
// element a, 60 by 200 px at 20, 40, cut off at y 140 by a clip. Page two: a and b in a form of a transparency group.
function planted(from, to) {
  const color = (i) => `.${String(Math.round(MARK_RED * 10000 / 255)).padStart(4, '0')} 0 ${i ? '.0039' : '0'} rg`;
  const one = `.75 0 0 -.75 0 225 cm\n0 0 0 rg\nq .0039 .0078 .0118 rg 0 0 8 8 re f Q\nBT /F4 20 Tf <003A> Tj (a\\)b) Tj ET\n` +
    `q 10 20 200 120 re W* n q 1 0 0 1 10 20 cm ${color(0)} 10 20 60 200 re f Q Q`;
  const form = `${color(0)} 0 0 30 40 re f ${color(1)} 20 40 10 20 re f 500 0 5 5 re f`;
  const objects = ['<</Type /Catalog /Pages 2 0 R>>', '<</Type /Pages /Count 2 /Kids [3 0 R 4 0 R] /MediaBox [0 0 300 225]>>',
    '<</Type /Page /Parent 2 0 R /Contents 5 0 R>>',
    '<</Type /Page /Parent 2 0 R /Contents 6 0 R /Resources <</XObject <</X7 7 0 R>>>>>>',
    ['', one], ['', '.75 0 0 -.75 0 225 cm q 1 0 0 1 10 20 cm /X7 Do Q'], ['/Type /XObject /Subtype /Form ', form]];
  let text = '%PDF-1.4\n';
  objects.forEach((o, i) => {
    const body = Array.isArray(o) ? o[1].replace(from, to) : null;
    text += `${i + 1} 0 obj\n${body === null ? o : `<<${o[0]}/Length ${body.length}>> stream\n${body}\nendstream`}\nendobj\n`;
  });
  return Buffer.from(`${text}trailer\n<</Root 1 0 R>>\nstartxref\n0\n%%EOF`, 'latin1');
}

// The driver's own check, which record.py runs in the image before it records: each way a page's report can be
// unfit to record, planted, must be refused, and the control values must convert to the integers they are.
function selftest() {
  const PINNED = new Set(['Ahem', 'Lato']);
  const page = (boxes, faces = [['Ahem', 'loaded']], scroll = [0, 0], more = {}) => JSON.stringify(Object.assign(
    { faces, scroll, viewport: [1280, 800], page: [1280, 800], icb: [1280, 800], boxes, scrollers: [], scrolls: [], hits: [], resolved: [], baselines: [], fragments: [], pages: [] },
    more));
  const scroller = (row) => page([['a', 0, 0, 100, 100]], undefined, undefined, { scrollers: [row] });
  const box = (x) => [['a', x, 0, 1, 1]];
  const cases = [
    ['Firefox float32 noise is the whole unit', convert(page([['a', 0.6999969482421875, 0, 333.33331298828125, 10]]), 60, 1 / 8, PINNED),
      (r) => r.boxes && r.boxes[0][1] === 42 && r.boxes[0][3] === 20000],
    ['Chromium 1/64 is exact', convert(page(box(0.6875)), 64, 0, PINNED), (r) => r.boxes && r.boxes[0][1] === 44],
    ['two pinned families', convert(page(box(0), [['Ahem', 'loaded'], ['Lato', 'loaded']]), 64, 0, PINNED), (r) => r.boxes],
    ['Firefox 3/8 unit off', convert(page(box(0.70625)), 60, 1 / 8, PINNED), (r) => 'error' in r],
    ['Chromium off the grid', convert(page(box(0.69)), 64, 0, PINNED), (r) => 'error' in r],
    ['a face not loaded', convert(page(box(0), [['Ahem', 'unloaded']]), 64, 0, PINNED), (r) => 'error' in r],
    ['a pinned face not loaded', convert(page(box(0), [['Ahem', 'loaded'], ['Lato', 'error']]), 64, 0, PINNED), (r) => 'error' in r],
    ['another face', convert(page(box(0), [['Times', 'loaded']]), 64, 0, PINNED), (r) => 'error' in r],
    ['no face', convert(page(box(0), []), 64, 0, PINNED), (r) => 'error' in r],
    ['a scrolled page', convert(page(box(0), undefined, [0, 5]), 64, 0, PINNED), (r) => 'error' in r],
    ['an id twice', convert(page([['a', 0, 0, 1, 1], ['a', 0, 0, 1, 1]]), 64, 0, PINNED), (r) => 'error' in r],
    ['no element', convert(page([]), 64, 0, PINNED), (r) => 'error' in r],
    ['not a number', convert(page(box(NaN)), 64, 0, PINNED), (r) => 'error' in r],
    ['a scroll container in whole px', convert(scroller(['a', 120, 300, 85, 100, 0, 0]), 60, 1 / 8, PINNED),
      (r) => r.scrollers && r.scrollers[0][1] === 7200 && r.scrollers[0][3] === 5100 && r.page[0] === 76800 && r.viewport[0] === 76800],
    ['a scroll size off the px', convert(scroller(['a', 120.5, 300, 85, 100, 0, 0]), 64, 0, PINNED), (r) => 'error' in r],
    ['a scroll container not measured', convert(scroller(['b', 120, 300, 85, 100, 0, 0]), 64, 0, PINNED), (r) => 'error' in r],
    ['another viewport', convert(page(box(0), undefined, undefined, { viewport: [1265, 800] }), 64, 0, PINNED), (r) => 'error' in r],
    ['a page scrolling area off the px', convert(page(box(0), undefined, undefined, { page: [1280, 800.5] }), 64, 0, PINNED), (r) => 'error' in r],
    ['a declared viewport scroll', convert(page(box(0), undefined, [0, 5], { scrolls: [['(viewport)', 0, 5]] }), 64, 0, PINNED),
      (r) => r.scrolls && r.scrolls[0][2] === 320],
    ['a viewport scrolled past its declaration', convert(page(box(0), undefined, [0, 6], { scrolls: [['(viewport)', 0, 5]] }), 64, 0, PINNED),
      (r) => 'error' in r],
    ['a scroller scrolled to the left', convert(page(box(0), undefined, undefined,
      { scrollers: [['a', 120, 300, 85, 100, 0, 0]], scrolls: [['a', -5, 10]] }), 60, 1 / 8, PINNED),
      (r) => r.scrolls && r.scrolls[0][1] === -300 && r.scrolls[0][2] === 600],
    ['a scrolled element that does not scroll', convert(page(box(0), undefined, undefined, { scrolls: [['a', 0, 5]] }), 64, 0, PINNED),
      (r) => 'error' in r],
    ['a scroll position off the px', convert(page(box(0), undefined, undefined,
      { scrollers: [['a', 120, 300, 85, 100, 0, 0]], scrolls: [['a', 0, 2.5]] }), 64, 0, PINNED), (r) => 'error' in r],
    ['a hit answer without the elements not measured', convert(page(box(0), undefined, undefined, { hits: [[1, 1, ['b', 'a']]] }), 64, 0, PINNED),
      (r) => r.hits && r.hits[0][2].join() === 'a'],
    ['a hit point outside the viewport', convert(page(box(0), undefined, undefined, { hits: [[1280, 1, []]] }), 64, 0, PINNED),
      (r) => 'error' in r],
    ['a second measurement', answered(convert(page(box(0)), 64, 0, PINNED), convert(page(box(1)), 64, 0, PINNED)),
      (r) => r.then && r.boxes[0][1] === 0 && r.then.boxes[0][1] === 64 && !('viewport' in r.then)],
    ['a failed second measurement', answered(convert(page(box(0)), 64, 0, PINNED), convert(page([]), 64, 0, PINNED)),
      (r) => 'error' in r],
    ['a resolved value as the browser writes it', convert(page(box(0), undefined, undefined, { resolved: [['a', 'width', '1.5px']] }), 64, 0, PINNED),
      (r) => r.resolved && r.resolved[0][2] === '1.5px'],
    ['a property with no resolved value', convert(page(box(0), undefined, undefined, { resolved: [['a', 'widht', '']] }), 64, 0, PINNED),
      (r) => 'error' in r],
    ['baselines in the unit', convert(page(box(0), undefined, undefined, { baselines: [['a', 16, 36.5]] }), 60, 1 / 8, PINNED),
      (r) => r.baselines && r.baselines[0][1] === 960 && r.baselines[0][2] === 2190],
    ['a baseline off the grid', convert(page(box(0), undefined, undefined, { baselines: [['a', 16.01, 36]] }), 64, 0, PINNED),
      (r) => 'error' in r],
    ['a baseline of an element not measured', convert(page(box(0), undefined, undefined, { baselines: [['b', 16, 36]] }), 64, 0, PINNED),
      (r) => 'error' in r],
    ['fragments in the unit', convert(page(box(0), undefined, undefined, { fragments: [['a', [[0, 0, 100, 50], [110.5, 0, 100, 20]]]] }), 64, 0, PINNED),
      (r) => r.fragments && r.fragments[0][1].length === 2 && r.fragments[0][1][1][0] === 7072],
    ['a fragment off the grid', convert(page(box(0), undefined, undefined, { fragments: [['a', [[0.01, 0, 100, 50]]]] }), 64, 0, PINNED),
      (r) => 'error' in r],
    ['fragments of an element not measured', convert(page(box(0), undefined, undefined, { fragments: [['b', []]] }), 64, 0, PINNED),
      (r) => 'error' in r],
    ['a printed rectangle in the unit', convert(page(box(0), undefined, undefined, { pages: [['(pages)', [[1, 0, 0, 400, 299.84]]], ['a', [[2, 10, 20.001, 5, 6]]]] }), 60, 1 / 8, PINNED),
      (r) => r.pages && r.pages[0][1][0][4] === 18000 && r.pages[1][1][0].join() === '2,600,1200,300,360'],
    ['a printed rectangle off the px', convert(page(box(0), undefined, undefined, { pages: [['a', [[1, 10.3, 20, 5, 6]]]] }), 64, 0, PINNED),
      (r) => 'error' in r],
    ['the pages of a PDF', attempt(() => printed(readPdf(planted()), { ids: ['a', 'b', 'c'], marks: [['m', 1, 2, 3]] })),
      (r) => JSON.stringify(r) === JSON.stringify([['(pages)', [[1, 0, 0, 400, 300], [2, 0, 0, 400, 300]]],
        ['a', [[1, 20, 40, 60, 100], [2, 10, 20, 30, 40]]], ['b', [[2, 30, 60, 10, 20]]], ['c', []], ['(mark m)', [[1, 0, 0, 8, 8]]]])],
    ['a rectangle moved by one px', attempt(() => printed(readPdf(planted('10 20 60 200 re', '11 20 60 200 re')), { ids: ['a'], marks: [] })),
      (r) => r[1] && r[1][1][0][1] === 21],
    ['a mark that is not a rectangle', attempt(() => printed(readPdf(planted('0 0 8 8 re', '0 0 m 8 0 l 8 8 l h')), { ids: [], marks: [['m', 1, 2, 3]] })),
      (r) => /not painted as a rectangle/.test(r.error)],
    ['a mark in an element\'s color', attempt(() => printed(readPdf(planted()), { ids: ['a'], marks: [['m', MARK_RED, 0, 0]] })),
      (r) => /the color of another/.test(r.error)],
    ['a PDF cut short', attempt(() => readPdf(planted().subarray(0, 300))), (r) => 'error' in r],
    ['scrolled by device px', [scrollable(45.33333206176758, 1.5), scrollable(45, 1.5), scrollable(45.5, 1.5), scrollable(45.33333206176758, 1), scrollable(45, 1)],
      (r) => JSON.stringify(r) === '[true,true,false,false,true]'],
    ['two scrollbars', thickness('[[15,15],[10,10]]'), (r) => r.scrollbar && r.scrollbar[0] === 15 && r.scrollbar[1] === 10],
    ['a scrollbar not square', thickness('[[15,14],[10,10]]'), (r) => 'error' in r],
    ['no scrollbar', thickness('[[0,0],[0,0]]'), (r) => 'error' in r],
    ['a thin scrollbar thicker', thickness('[[6,6],[10,10]]'), (r) => 'error' in r],
  ];
  const failed = cases.filter(([, result, good]) => !good(result)).map(([label, result]) => `${label}: ${JSON.stringify(result)}`);
  if (failed.length) {
    fail(`self-test:\n  ${failed.join('\n  ')}`);
  }
  process.stdout.write(`geometry-driver self-test: ${cases.length} checks\n`);
}

async function main() {
  if (process.argv[2] === 'selftest') {
    selftest();
    return;
  }
  if (!(RATIO >= 0.25 && RATIO <= 8)) {
    fail('a ratio is from 0.25 to 8');
  }
  const engine = process.argv[2];
  const cases = normalize(process.argv[3] || '');
  const fonts = normalize(process.argv[4] || '');
  const images = normalize(process.argv[5] || '');
  if (!ENGINES[engine] || !process.argv[3] || !process.argv[4] || !process.argv[5] || process.argv.length < 7) {
    fail('usage: geometry_driver.mjs [--ratio=R] chromium|firefox CASES_DIR FONTS_DIR IMAGES_DIR FILE=FAMILY...');
  }
  const files = {};
  const families = new Set();
  for (const arg of process.argv.slice(6)) {
    const at = arg.indexOf('=');
    const name = arg.slice(0, at);
    if (at <= 0 || !/^[A-Za-z0-9][A-Za-z0-9._-]*$/.test(name) || !FONT_TYPES[name.split('.').pop()]) {
      fail(`not a pinned file: ${arg}`);
    }
    files[name] = arg.slice(at + 1);
    if (files[name]) {
      families.add(files[name]);
    }
  }
  const unit = ENGINES[engine].unit;
  const server = await serve(cases, fonts, images, files);
  const port = server.address().port;
  const session = new Session(engine);
  await session.start();
  await session.send('browsingContext.setViewport', { context: session.context, viewport: { width: VIEW_W, height: VIEW_H } });
  await session.send('browsingContext.navigate', { context: session.context, url: PROBE_PAGE, wait: 'complete' });
  const probed = thickness(await session.call(PROBE));
  if (probed.error) {
    fail(`the scrollbar probe: ${probed.error}`);
  }
  process.stdout.write('#' + JSON.stringify({ engine, browser: session.browserVersion, ratio: RATIO, unit, scrollbar: probed.scrollbar }) + '\n');
  const names = [];
  const rl = createInterface({ input: process.stdin, crlfDelay: Infinity });
  for await (const line of rl) {
    if (line.length) {
      const name = JSON.parse(line);
      if (typeof name !== 'string' || !NAME.test(name)) {
        fail(`not a case name: ${line}`);
      }
      names.push(name);
    }
  }
  for (const name of names) {
    let answer;
    try {
      // The viewport is part of every answer: set it again for each case rather than trust the session's.
      await session.send('browsingContext.setViewport', { context: session.context, viewport: { width: VIEW_W, height: VIEW_H } });
      await session.send('browsingContext.navigate', { context: session.context, url: BLANK, wait: 'complete' });
      await session.send('browsingContext.navigate', { context: session.context, url: `http://127.0.0.1:${port}/cases/${name}.html`, wait: 'complete' });
      await session.call(SETUP);
      const ratio = await session.call('() => window.devicePixelRatio');
      if (ratio !== RATIO) {
        throw new Error(`the page's device pixel ratio is ${ratio}, not ${RATIO}`);
      }
      const measure = async () => {
        const report = JSON.parse(await session.call(MEASURE));
        const marked = await session.call(MARK);
        report.pages = marked ? printed(readPdf(await session.print()), JSON.parse(marked)) : [];
        if (marked) {
          await session.call(UNMARK);
        }
        return convert(JSON.stringify(report), unit, ENGINES[engine].slack, families);
      };
      const first = await measure();
      const second = await session.call(RESTYLE) ? await measure() : null;
      answer = Object.assign({ case: name }, answered(first, second));
    } catch (e) {
      answer = { case: name, error: String(e.message).slice(0, 300) };
    }
    process.stdout.write(JSON.stringify(answer) + '\n');
  }
  await session.stop();
  server.close();
}

main().catch((e) => fail(e.stack || String(e)));
