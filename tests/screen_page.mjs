// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Marius Tarceatu (Loupe)
// The Screen page (web/screen.html, screen.js) in headless Chrome, its Web MIDI wired to the host's simulated keyboard
// (build/host --remote-sim): it connects, asks for format 2, and the picture it draws is the keyboard's screen, after a
// page change too. Not part of tools/test.sh (it needs Playwright and Chrome):   node tests/screen_page.mjs
import { spawn, execFileSync } from 'node:child_process';
import { createInterface } from 'node:readline';
import { existsSync, readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { extname, join, normalize } from 'node:path';

let chromium;
try {
  ({ chromium } = await import('playwright'));
} catch {
  try {
    const root = execFileSync('npm', ['root', '-g'], { encoding: 'utf8' }).trim();
    ({ chromium } = await import(join(root, 'playwright/index.mjs')));
  } catch {
    console.log('screen page: skipped (no Playwright)');
    process.exit(0);
  }
}
const ROOT = new URL('..', import.meta.url).pathname;
let fails = 0;
const check = (ok, what) => { console.log((ok ? 'ok: ' : 'FAIL: ') + what); if (!ok) fails++; };
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css' };
const server = createServer((req, res) => {
  const path = normalize(decodeURIComponent(new URL(req.url, 'http://x').pathname)).replace(/^\/+/, '');
  const file = join(ROOT, 'web', path || 'screen.html');
  if (path.includes('..') || !existsSync(file)) { res.writeHead(404); res.end(); return; }
  res.writeHead(200, { 'content-type': TYPES[extname(file)] || 'application/octet-stream' });
  res.end(readFileSync(file));
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));

const sim = spawn(join(ROOT, 'build/host'), ['--remote-sim'], { stdio: ['pipe', 'pipe', 'inherit'] });
const lines = createInterface({ input: sim.stdout });
let page, dumpWait = null, ready;
const readyP = new Promise((r) => { ready = r; });
lines.on('line', (s) => {
  if (s === 'READY') return ready();
  if (s.startsWith('SHOT ')) return;
  if (s.startsWith('DUMP ')) { const w = dumpWait; dumpWait = null; if (w) w(s.slice(5)); return; }
  if (page) page.evaluate((h) => window.__kb(h), s).catch(() => {});
});
await readyP;

const browser = await chromium.launch({ executablePath: process.env.CHROME || '/usr/bin/google-chrome', headless: true });
page = await browser.newPage();
const errors = [];
page.on('pageerror', (e) => errors.push(String(e)));
await page.exposeFunction('__toKb', (hex) => sim.stdin.write(hex + '\n'));
await page.addInitScript(() => {
  const hex = (a) => Array.from(a, (b) => b.toString(16).padStart(2, '0')).join('');
  const input = { id: 'i1', name: 'Loupe SMK-37', state: 'connected', onmidimessage: null };
  const output = { id: 'o1', name: 'Loupe SMK-37', state: 'connected', send: (d) => window.__toKb(hex(Array.from(d).slice(1, -1))) };
  const access = { inputs: new Map([['i1', input]]), outputs: new Map([['o1', output]]), onstatechange: null, sysexEnabled: true };
  window.__kb = (h) => {
    const b = h.match(/../g).map((x) => parseInt(x, 16));
    if (input.onmidimessage) input.onmidimessage({ data: Uint8Array.from([0xf0, ...b, 0xf7]) });
  };
  Object.defineProperty(Navigator.prototype, 'requestMIDIAccess', { configurable: true, value: async () => access });
});
await page.goto(`http://127.0.0.1:${server.address().port}/screen.html`);
await page.click('#connect');
await page.waitForFunction(() => /Connected/.test(document.getElementById('status').textContent), null, { timeout: 5000 });
const note = await page.$eval('#timing-note', (e) => e.textContent);
check(/Sync Offset of 260 ms/.test(note), 'screen page: steady timing, the OBS Sync Offset shown (' + note.trim().slice(0, 60) + '...)');

// the picture against the keyboard's screen (each of its pixels at the middle of the 4 x 4 it is drawn as)
async function compare(what) {
  await new Promise((r) => setTimeout(r, 900));          // (the frames' steady delay, and the paint)
  const dump = await new Promise((r) => { dumpWait = r; sim.stdin.write('!dump\n'); });
  await new Promise((r) => setTimeout(r, 600));
  const px = await page.evaluate(() => {
    const c = document.getElementById('view'), g = c.getContext('2d'), d = g.getImageData(0, 0, c.width, c.height).data, o = [];
    for (let y = 0; y < 240; y++) for (let x = 0; x < 240; x++) { const i = ((y * 4 + 2) * c.width + x * 4 + 2) * 4; o.push(d[i], d[i + 1], d[i + 2]); }
    return o;
  });
  let bad = 0;
  for (let i = 0; i < 240 * 240; i++) {
    const c = parseInt(dump.slice(i * 4, i * 4 + 4), 16), r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    if (px[i * 3] !== ((r << 3) | (r >> 2)) || px[i * 3 + 1] !== ((g << 2) | (g >> 4)) || px[i * 3 + 2] !== ((b << 3) | (b >> 2))) bad++;
  }
  check(bad === 0, `screen page: the picture is the keyboard's screen${what} (${bad} pixels differ)`);
}
await compare('');
sim.stdin.write('!btn 10\n');                            // GLOBE: another page
await compare(', after a page change');
await page.selectOption('#timing', 'fast');
sim.stdin.write('!btn 10\n');
await compare(', as fast as possible');
check(errors.length === 0, 'screen page: no page errors' + (errors.length ? ': ' + errors[0] : ''));
await browser.close();
sim.stdin.end();
server.close();
console.log(fails ? 'SCREEN PAGE FAILED: ' + fails : 'SCREEN PAGE PASSED');
process.exit(fails ? 1 : 0);
