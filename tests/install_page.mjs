// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Marius Tarceatu (Loupe)
// The Install page (web/install.html, install.js) in headless Chrome against a simulated keyboard on Web MIDI: the
// update protocol as an SMK-37 speaks it (identity, then "the keyboard asks, the page answers" reads; its update
// loader; the restart), with Loupe-like packages written into the site by tools/site_packages.mjs.
// Not part of tools/test.sh (it needs Playwright and Chrome):
//
//   node tests/install_page.mjs        (CHROME=<path> for another Chrome; LOUPE_STOCK=<SMK-37_Elite_016.fwsc>)
import { execFileSync } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { tmpdir } from 'node:os';
import { extname, join, normalize } from 'node:path';
import { logicalImage, productOf } from '../web/fm1pkg.js';

let chromium;
try {
  ({ chromium } = await import('playwright'));
} catch {
  try {
    const root = execFileSync('npm', ['root', '-g'], { encoding: 'utf8' }).trim();
    ({ chromium } = await import(join(root, 'playwright/index.mjs')));
  } catch {
    console.log('install page: skipped (no Playwright)');
    process.exit(0);
  }
}

const ROOT = new URL('..', import.meta.url).pathname;
let fails = 0;
const check = (ok, what) => { console.log((ok ? 'ok: ' : 'FAIL: ') + what); if (!ok) fails++; };

// a package as the site would carry it: the identity's marker bytes after the first 20 blocks of 48 (fm1pkg.js), the
// rest a pattern (the page never looks inside: the keyboard does)
function fakePackage(product, size = 0x3000, seed = 3) {
  const b = Uint8Array.from({ length: size }, (_, i) => (i * 7 + seed) & 0xFF);
  for (let n = 20; (n + 1) * 48 <= size; n++) b[n * 48 + 47] = 0;   // (no 0x7D: no more blocks)
  for (let i = 0; i < 20; i++) b[i * 48 + 47] = i < product.length ? (product.charCodeAt(i) + i + 1) & 0xFF : 0x7D;
  if (productOf(b) !== product) throw new Error('fakePackage ' + product);
  return b;
}

const tmp = mkdtempSync(join(tmpdir(), 'loupe-install-'));
const dl = join(tmp, 'packages'), pk = join(dl, 'build'), site = join(tmp, 'site');   // (as the build's download)
mkdirSync(pk, { recursive: true });
const PKG = {
  elite: fakePackage('SMK-37 Elite_800', 0x3000, 3),
  pro: fakePackage('SMK-37 Pro_800', 0x3000, 5),
  mke: fakePackage('MKE-P37_800', 0x3000, 9),
};
writeFileSync(join(pk, 'loupe-smk37-elite.fwsc'), PKG.elite);
writeFileSync(join(pk, 'loupe-smk37-pro.fwsc'), PKG.pro);
writeFileSync(join(pk, 'loupe-smk37-mke.fwsc'), PKG.mke);
writeFileSync(join(pk, 'loupe-smk37-elite-diag.fwsc'), fakePackage('SMK-37 Elite_800', 0x3000, 11));
execFileSync('node', [join(ROOT, 'tools/site_packages.mjs'), dl, site, 'abcdef0123456789', '2026-12-06T21:00:00Z'], { stdio: 'inherit' });
const man = JSON.parse(readFileSync(join(site, 'firmware/packages.json'), 'utf8'));
check(man.version === 'DEV' && man.packages.length === 3 && man.packages[0].product === 'SMK-37 Elite_800'
  && man.packages.every((p) => /^[0-9a-f]{64}$/.test(p.sha256) && p.size === 0x3000)
  && existsSync(join(site, 'firmware/LICENSE')) && existsSync(join(site, 'firmware/Apache-2.0.txt'))
  && !existsSync(join(site, 'firmware/loupe-smk37-elite-diag.fwsc')),
  'site_packages: three packages, their identities, sizes and digests, the licences (not the diagnostic build)');

// (13 Dec) a release's site: its packages (named X.Y-beta, identity _809) in firmware/, main's build in firmware/dev/
const rdl = join(tmp, 'release'), site2 = join(tmp, 'site2');
mkdirSync(rdl, { recursive: true });
const REL = {
  elite: fakePackage('SMK-37 Elite_809', 0x3000, 13),
  pro: fakePackage('SMK-37 Pro_809', 0x3000, 15),
  mke: fakePackage('MKE-P37_809', 0x3000, 17),
};
for (const k of Object.keys(REL)) writeFileSync(join(rdl, `loupe-smk37-${k}-0.9-beta.fwsc`), REL[k]);
writeFileSync(join(rdl, 'SHA256SUMS'), '');
execFileSync('node', [join(ROOT, 'tools/site_packages.mjs'), rdl, site2, '9876543210fedcba', '2026-12-13T12:00:00Z',
  '--tag', 'v0.9-beta'], { stdio: 'inherit' });
execFileSync('node', [join(ROOT, 'tools/site_packages.mjs'), dl, site2, 'abcdef0123456789', '2026-12-14T09:00:00Z',
  '--dir', 'dev'], { stdio: 'inherit' });
{
  const r = JSON.parse(readFileSync(join(site2, 'firmware/packages.json'), 'utf8'));
  const d = JSON.parse(readFileSync(join(site2, 'firmware/dev/packages.json'), 'utf8'));
  check(r.version === '0.9 beta' && r.tag === 'v0.9-beta' && r.packages[0].file === 'loupe-smk37-elite-0.9-beta.fwsc'
    && r.packages.every((p) => /_809$/.test(p.product)) && existsSync(join(site2, 'firmware/loupe-smk37-mke-0.9-beta.fwsc'))
    && d.version === 'DEV' && !d.tag && d.packages[0].file === 'loupe-smk37-elite.fwsc'
    && existsSync(join(site2, 'firmware/dev/loupe-smk37-elite.fwsc')),
    `site_packages: a release (${r.version}, ${r.tag}) in firmware/, the development build in firmware/dev/`);
  const bad = join(tmp, 'bad');
  mkdirSync(bad);
  writeFileSync(join(bad, 'loupe-smk37-elite-0.9-beta.fwsc'), PKG.elite);   // a development build named as the release
  writeFileSync(join(bad, 'loupe-smk37-pro-0.9-beta.fwsc'), REL.pro);
  writeFileSync(join(bad, 'loupe-smk37-mke-0.9-beta.fwsc'), REL.mke);
  let refused = '';
  try { execFileSync('node', [join(ROOT, 'tools/site_packages.mjs'), bad, join(tmp, 'site3'), 'x'], { stdio: 'pipe' }); }
  catch (e) { refused = String(e.stderr); }
  check(/identity SMK-37 Elite_800, not _809/.test(refused), 'site_packages: a package whose identity is not its name\'s release, refused');
}

const STOCK = process.env.LOUPE_STOCK || '/root/src/smk37_open/sdk/firmware/SMK37-Elite-V16.fwsc';
const stockImage = existsSync(STOCK) ? Array.from(logicalImage(new Uint8Array(readFileSync(STOCK)))) : null;

// the site: web/ as it is, firmware/ from site_packages.mjs
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json' };
let siteDir = site;                                // (the release's site: site2)
const server = createServer((req, res) => {
  const path = normalize(decodeURIComponent(new URL(req.url, 'http://x').pathname)).replace(/^\/+/, '');
  const file = path.startsWith('firmware/') ? join(siteDir, path) : join(ROOT, 'web', path || 'install.html');
  if (path.includes('..') || !existsSync(file)) { res.writeHead(404); res.end(); return; }
  res.writeHead(200, { 'content-type': TYPES[extname(file)] || 'application/octet-stream' });
  res.end(readFileSync(file));
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const url = `http://127.0.0.1:${server.address().port}/install.html`;

// the simulated keyboard, in the page: one at a time on the "USB"; F.boot(identity, port name) plugs it in as that
function fakeKeyboard() {
  const eq = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);
  const pack7 = (data) => {
    const out = []; let acc = 0, nb = 0;
    for (const b of data) { acc |= b << nb; nb += 8; while (nb >= 7) { out.push(acc & 0x7F); acc >>>= 7; nb -= 7; } }
    if (nb) out.push(acc & 0x7F);
    return out;
  };
  const unpack7 = (s) => {
    const out = []; let acc = 0, nb = 0;
    for (const b of s) { acc |= (b & 0x7F) << nb; nb += 7; while (nb >= 8) { out.push(acc & 0xFF); acc >>>= 8; nb -= 8; } }
    return out;
  };
  const HS = [0xF0, 0x00, 0x32, 0x45, 0x00, 0x00, 0x00, 0x40, 0x7F, 0xF7];
  const UP = [0xF0, 0x22, 0x24, 0x35, 0x7F, 0xF7];
  const access = { inputs: new Map(), outputs: new Map(), onstatechange: null, sysexEnabled: true };
  const F = window.__fake = { access, identity: null, bad: 0, served: 0, writes: 0, expect: null, drops: [],
    refuseAfter: 0, loader: null, back: null, backName: null, waiting: null, queue: [] };
  const ota = () => /^ota-/.test(F.identity || '');
  F.unplug = () => {
    for (const m of [access.inputs, access.outputs]) { for (const p of m.values()) p.state = 'disconnected'; m.clear(); }
  };
  F.boot = (identity, name, keep) => {
    if (!keep) F.unplug();
    F.identity = identity; F.waiting = null; F.queue = [];
    const id = Math.random().toString(36).slice(2);
    const input = { id: 'i' + id, name, state: 'connected', onmidimessage: null, open: async () => {} };
    const output = { id: 'o' + id, name, state: 'connected', open: async () => {}, send: (d) => {
      if (output.state !== 'connected') throw new Error('InvalidStateError');
      setTimeout(() => rx(Array.from(d)), 1);
    } };
    F.input = input;
    access.inputs.set(input.id, input);
    access.outputs.set(output.id, output);
  };
  const tx = (bytes) => {
    const i = F.input;
    setTimeout(() => { if (i.state === 'connected' && i.onmidimessage) i.onmidimessage({ data: Uint8Array.from(bytes) }); }, 1);
  };
  function next() {
    const r = F.queue.shift();
    if (!r) return;
    F.waiting = r;
    const [addr, len] = r;
    const u = [0, 0x59, 0x30, 0, 0, 0, 0, addr & 0xFF, (addr >>> 8) & 0xFF, (addr >>> 16) & 0xFF, (addr >>> 24) & 0xFF,
      len & 0xFF, len >> 8, 0];
    let s = 0;
    for (let i = 6; i < 14; i++) s += u[i];
    u.push(~s & 0xFF);
    tx([0xF0, ...pack7(u), 0xF7]);
  }
  function rx(d) {
    if (eq(d, HS)) {
      const t = [...new TextEncoder().encode(F.identity)];
      tx([0xF0, ...pack7([0, 0x59, 0x11, 0, 0, 0, ...t, ...new Array(28 - t.length).fill(0)]), 0xF7]);
    } else if (eq(d, UP)) {
      // the running firmware checks parts of the package, then stages the loader (0xE0000000); the loader reads
      // it all and writes it, then restarts (0xF0000000)
      F.queue = ota() ? [...Array.from({ length: 6 }, (_, k) => [k * 512, 512]), [0xF0000000, 8]]
        : [[0, 64], [0x40, 160], ...Array.from({ length: 8 }, (_, k) => [0x1000 + k * 256, 256]), [0xE0000000, 8]];
      next();
    } else if (F.waiting) {
      const u = unpack7(d.slice(1, -1));
      const [addr, len] = F.waiting;
      const fin = addr >= 0xE0000000;
      const got = u.slice(14, 14 + (fin ? 8 : len));
      const want = fin ? [...new TextEncoder().encode('success'), 0]
        : F.expect ? Array.from(F.expect.subarray(addr, addr + len)) : got;
      if (!eq(got, want)) F.bad++;
      F.waiting = null;
      F.served++;
      if (ota() && !fin) F.writes++;
      if (!ota() && F.refuseAfter && F.served >= F.refuseAfter) return;   // turned the package away: no more reads
      const di = F.drops.indexOf(F.writes);
      if (ota() && !fin && di >= 0) {                                     // the cable pulled mid-write, plugged back
        F.drops.splice(di, 1);
        const id = F.identity;
        F.unplug();
        setTimeout(() => F.boot(id, 'Felucca Update'), 300);
        return;
      }
      if (addr === 0xE0000000 && F.sameDevice) {
        // (13 Dec, Marius's log) Windows from V016: update mode is the same device to the computer, so its port stays,
        // "connected", never seen to go; to this Chrome it is dead (a message to it froze the tab)
        const zo = [...access.outputs.values()].find((o) => o.name === F.input.name);
        zo.send = () => { F.zombieHit++; };
        F.identity = F.loader;
      } else if (addr === 0xE0000000 && F.zombieMs) {
        // (13 Dec) as V016 on Windows: the old port still listed, connected, while the loader comes up beside it;
        // a message to it never comes back (Chrome froze). Gone after zombieMs
        const zi = F.input, zo = [...access.outputs.values()].find((o) => o.name === zi.name);
        zo.send = () => { F.zombieHit++; };
        zi.onmidimessage = null;
        setTimeout(() => F.boot(F.loader, 'Felucca Update', true), 300);
        setTimeout(() => {
          zi.state = zo.state = 'disconnected';
          access.inputs.delete(zi.id);
          access.outputs.delete(zo.id);
        }, F.zombieMs);
      } else if (addr === 0xE0000000) setTimeout(() => F.boot(F.loader, 'Felucca Update'), 300);
      else if (addr === 0xF0000000) setTimeout(() => F.boot(F.back, F.backName), 300);
      else next();
    }
  }
  Object.defineProperty(Navigator.prototype, 'requestMIDIAccess', { configurable: true, value: async (o) => {
    if (!o || !o.sysex) throw new DOMException('SysEx needed', 'SecurityError');
    return access;
  } });
}

const browser = await chromium.launch({ executablePath: process.env.CHROME || '/usr/bin/google-chrome', headless: true });
const page = await browser.newPage();
const errors = [];
page.on('pageerror', (e) => errors.push(String(e)));
page.on('dialog', (d) => d.accept());
await page.addInitScript(fakeKeyboard);
await page.addInitScript(() => {                 // (13 Dec) the installer's waits never on the page's own timers
  const st = window.setTimeout;                  // (Chrome holds those back in a hidden tab)
  window.__otaTimers = 0;
  window.setTimeout = function (fn, ms, ...a) {
    if (/fm1ota\.js/.test((new Error().stack || '').split('\n')[2] || '')) window.__otaTimers++;   // (its caller
                                                 // itself: not the fake keyboard's reply to a message it sent)
    return st.call(this, fn, ms, ...a);
  };
});
await page.goto(url);
await page.waitForFunction(() => document.getElementById('build').textContent.length > 0);

const text = (sel) => page.$eval(sel, (e) => e.textContent);
const state = () => page.evaluate(() => {
  const F = window.__fake, $ = (id) => document.getElementById(id);
  return { identity: F.identity, bad: F.bad, writes: F.writes, status: $('status').textContent, cls: $('status').className,
    bar: +$('bar').value, fw: $('dev-fw').textContent, pkg: $('dev-pkg').textContent, btn: $('install').textContent,
    can: !$('install').disabled, note: $('install-note').textContent, log: $('log').textContent,
    stockNote: $('stock-note').textContent, stockCan: !$('stock-go').disabled };
});
// a keyboard as it is plugged in: what it runs and reports, what it reports after an install (back), the package
// the reads must match (expect)
const plug = (o) => page.evaluate((o) => {
  const F = window.__fake;
  Object.assign(F, { bad: 0, served: 0, writes: 0, drops: o.drops || [], refuseAfter: o.refuseAfter || 0,
    zombieMs: o.zombieMs || 0, zombieHit: 0, sameDevice: !!o.sameDevice,
    expect: o.expect ? Uint8Array.from(o.expect) : null, loader: o.loader || null, back: o.back || null,
    backName: o.backName || null });
  document.getElementById('log').textContent = '';
  if (o.identity) F.boot(o.identity, o.name); else F.unplug();
}, o);
// click and wait until the page has finished with the keyboard
const run = async (sel, ms = 120000) => {
  const n = await page.evaluate(() => +(document.body.dataset.runs || 0));
  await page.click(sel);
  await page.waitForFunction((n) => +(document.body.dataset.runs || 0) > n, n, { timeout: ms });
  return state();
};
const img = (k) => Array.from(logicalImage(PKG[k]));
const LOUPE = { name: 'Loupe SMK-37', loader: 'ota-SMK-37 Elite_800', back: 'SMK-37 Elite_800', backName: 'Loupe SMK-37' };

try {
  const build = await text('#build');
  const tags = await page.$$eval('#models .tag', (t) => t.map((x) => x.textContent));
  check(/Development build/.test(build) && /abcdef0/.test(build) && /abcdef0/.test(await text('#src-commit'))
    && tags.join() === 'SMK-37 Elite: tried,SMK-37 Pro: not tried yet,MKE-P37: not tried yet',
    `page: the build and the models it has (${build}; ${tags.join(', ')})`);

  await plug({});
  let s = await run('#connect');
  check(/No SMK-37 found/.test(s.status) && !s.can, 'connect: no keyboard -> what to check');

  await plug({ identity: 'SMK-37 Elite_016', name: 'SMK-37 Elite', expect: img('elite'), ...LOUPE, name: 'SMK-37 Elite' });
  s = await run('#connect');
  check(s.fw === "M-VAVE's firmware V016" && s.can && s.btn === 'Install Loupe' && s.pkg === 'loupe-smk37-elite.fwsc'
    && s.note === 'on this SMK-37 Elite', `connect: a stock Elite V016 (${s.fw}; ${s.btn})`);
  const t0 = Date.now();
  s = await run('#install');
  check(/^Done: Loupe is installed/.test(s.status) && s.cls === 'ok' && s.bar === 100 && s.identity === 'SMK-37 Elite_800'
    && s.bad === 0 && s.writes === 6 && /verify/.test(s.log) && /reboot/.test(s.log),
    `install from stock V016: checked, written, back as Loupe (${((Date.now() - t0) / 1000).toFixed(1)} s, ${s.status})`);
  check(s.btn === 'Update Loupe' && s.fw === 'Loupe, a development build', 'after it: the keyboard shown as Loupe, Update');
  check(await page.evaluate(() => !document.getElementById('thanks').classList.contains('hidden')
    && document.querySelector('#thanks a').href === 'https://ko-fi.com/mariustarceatu'
    && document.querySelector('.top-bar a.kofi').href === 'https://ko-fi.com/mariustarceatu'),
    'after it: the Ko-fi line shown (and Ko-fi in the top bar)');
  {
    const n = await page.evaluate(() => window.__otaTimers);
    const lk = await page.evaluate(async () => (navigator.locks ? (await navigator.locks.query()).held.length : -1));
    check(n === 0 && lk === 0, `the install's waits from a worker, none on the page's own timers (${n}); the Web Lock let go (${lk})`);
  }

  // (13 Dec, Marius's log) V016 on Windows, update mode the same device: the page stops after ~15 s, says to open
  // Chrome again; the new Chrome (a reload, the keyboard in update mode on fresh ports) finishes it
  await plug({ identity: 'SMK-37 Elite_016', name: 'SMK-37 Elite Midi', expect: img('elite'), ...LOUPE,
    name: 'SMK-37 Elite Midi', sameDevice: true });
  await run('#connect');
  const t1 = Date.now();
  s = await run('#install');
  const zh2 = await page.evaluate(() => window.__fake.zombieHit);
  check(/^Halfway there/.test(s.status) && zh2 === 0 && Date.now() - t1 < 30000 && /never went/.test(s.log),
    `from V016, update mode the same device: stops in ${((Date.now() - t1) / 1000).toFixed(0)} s, says to reopen Chrome, never writes to the dead port`);
  await page.reload();
  await page.waitForFunction(() => document.getElementById('build').textContent.length > 0);
  check(/^Carry on/.test(await text('#status')), 'the page opened again: "Carry on ... Finish the install"');
  await plug({ identity: 'ota-SMK-37 Elite_800', name: 'SMK-37 Elite Midi', ...LOUPE, expect: img('elite') });
  s = await run('#connect');
  check(s.btn === 'Finish the install', 'connected: Finish the install');
  s = await run('#install');
  check(/^Done/.test(s.status) && s.bad === 0 && s.identity === 'SMK-37 Elite_800', 'finished: Loupe installed');

  // (13 Dec) V016 on Windows: its port stays listed for 8 s while update mode comes up; it is never written to
  await plug({ identity: 'SMK-37 Elite_016', name: 'SMK-37 Elite', expect: img('elite'), ...LOUPE, name: 'SMK-37 Elite',
    zombieMs: 8000 });
  await run('#connect');
  s = await run('#install');
  const zh = await page.evaluate(() => window.__fake.zombieHit);
  check(/^Done: Loupe is installed/.test(s.status) && s.bad === 0 && s.writes === 6 && zh === 0,
    `install from V016, its old port lingering: the loader found beside it, the old one never written to (${zh} sends)`);

  await plug({ identity: 'SMK-37 Elite_800', ...LOUPE, expect: img('elite'), drops: [3] });
  s = await run('#install');
  check(/^Done/.test(s.status) && s.bad === 0 && s.writes === 9 && /dropped/.test(s.log) && /resume 2/.test(s.log)
    && s.identity === 'SMK-37 Elite_800', 'update from Loupe, the cable pulled mid-write: waits, carries on, done');

  await plug({ identity: 'ota-SMK-37 Elite_800', name: 'Felucca Update', ...LOUPE, expect: img('elite') });
  s = await run('#connect');
  check(/update mode/.test(s.fw) && s.btn === 'Finish the install' && s.can, `an install cut off: ${s.fw}`);
  s = await run('#install');
  check(/^Done/.test(s.status) && s.bad === 0 && s.writes === 6 && s.identity === 'SMK-37 Elite_800',
    'finish the install from update mode');

  await plug({ identity: 'SMK-37 Pro_016', name: 'SMK-37 Pro', expect: img('pro'), loader: 'ota-SMK-37 Pro_800',
    back: 'SMK-37 Pro_800', backName: 'Loupe SMK-37' });
  s = await run('#connect');
  check(s.pkg === 'loupe-smk37-pro.fwsc (not tried on this model yet)' && /not tried on one yet/.test(s.note) && s.can,
    `an SMK-37 Pro: its own package, said untried (${s.note})`);
  s = await run('#install');
  check(/^Done/.test(s.status) && s.bad === 0 && s.identity === 'SMK-37 Pro_800', 'an SMK-37 Pro gets the Pro package');

  await plug({ identity: 'SMK-37 Elite_015', name: 'SMK-37 Elite' });
  s = await run('#connect');
  check(/older than V016/.test(s.status) && !s.can, 'an Elite on V015: update it to V016 first, no install');

  await plug({ identity: 'FM-1_016', name: 'FM-1' });
  s = await run('#connect');
  check(/no Loupe for this keyboard/.test(s.status) && !s.can, 'an FM-1: no Loupe for it');

  await plug({ identity: 'SMK-37 Elite_727', name: 'Felucca' });
  s = await run('#connect');
  check(/^Skiff or Felucca/.test(s.fw) && s.can && s.btn === 'Install Loupe', `from Skiff: ${s.fw}`);

  await plug({ identity: 'SMK-37 Elite_016', name: 'SMK-37 Elite', ...LOUPE, back: 'SMK-37 Elite_727', expect: img('elite') });
  s = await run('#install');
  check(/reports another firmware: SMK-37 Elite_727/.test(s.status) && s.cls === 'err', `written, another identity back: ${s.status}`);

  // the way back
  await page.click('#back summary');
  await page.setInputFiles('#stock-file', { name: 'loupe.fwsc', mimeType: 'application/octet-stream', buffer: Buffer.from(PKG.elite) });
  await page.waitForFunction(() => document.getElementById('stock-note').textContent.length > 0);
  s = await state();
  check(/can't be used/.test(s.stockNote) && !s.stockCan, `the way back: a Loupe package is turned away (${s.stockNote})`);
  if (!stockImage) console.log('the way back with M-VAVE\'s file: skipped (no SMK-37_Elite_016.fwsc: LOUPE_STOCK)');
  else {
    await page.setInputFiles('#stock-file', STOCK);
    await page.waitForFunction(() => /Checked/.test(document.getElementById('stock-note').textContent));
    s = await state();
    check(s.stockNote === "Checked: M-VAVE's SMK-37 Elite V016." && s.stockCan, s.stockNote);

    await plug({ identity: 'SMK-37 Pro_800', name: 'Loupe SMK-37' });
    s = await run('#stock-go');
    check(/for the SMK-37 Elite; the keyboard is an SMK-37 Pro/.test(s.status), 'the way back: an Elite file, a Pro keyboard: nothing');

    await plug({ identity: 'SMK-37 Elite_800', name: 'Loupe SMK-37', refuseAfter: 5, expect: stockImage });
    s = await run('#stock-go');
    check(/start-up part isn't M-VAVE's V016/.test(s.status) && s.identity === 'SMK-37 Elite_800',
      'the way back: the keyboard turns V016 away (its head): said, Loupe stays');

    await plug({ identity: 'SMK-37 Elite_800', name: 'Loupe SMK-37', loader: 'ota-SMK-37 Elite_800', back: 'SMK-37 Elite_016',
      backName: 'SMK-37 Elite', expect: stockImage });
    s = await run('#stock-go');
    check(/M-VAVE's firmware is back/.test(s.status) && s.bad === 0 && s.writes === 6 && s.identity === 'SMK-37 Elite_016',
      'the way back: M-VAVE\'s V016 written, the keyboard back on it');

    await plug({ identity: 'SMK-37 Elite_016', name: 'SMK-37 Elite' });
    s = await run('#stock-go');
    check(/already runs that firmware/.test(s.status), 'the way back on a keyboard already on V016: nothing to do');
  }
  {   // (13 Dec) the log kept in the browser: a finished run ends ENDED; one that froze is shown on the next visit
    const kept = await page.evaluate(() => localStorage.getItem('loupe-install-log') || '');
    check(/install \(loupe 13 Dec/.test(kept) && /ENDED: /.test(kept), 'the install log kept in the browser, ended');
    await page.evaluate(() => localStorage.setItem('loupe-install-log', '   0.00 install (test)\n   9.00 loader\n'
      + '  14.10   probe "SMK-37 Elite" abc: open\n'));
    await page.reload();
    await page.waitForFunction(() => document.getElementById('build').textContent.length > 0);
    const shown = await page.evaluate(() => ({ text: document.getElementById('log').textContent,
      open: document.getElementById('log').closest('details').open }));
    check(/didn't finish/.test(shown.text) && /probe "SMK-37 Elite" abc: open/.test(shown.text) && shown.open,
      "a run that froze: its log shown after the page is opened again, Details open");
    await page.reload();
    await page.waitForFunction(() => document.getElementById('build').textContent.length > 0);
    const again = await page.evaluate(() => document.getElementById('log').textContent);
    check(!/didn't finish/.test(again), 'and only once');
  }
  {   // (13 Dec) a site with a release: the release by default, the development build to choose, the choice kept
    siteDir = site2;
    await page.evaluate(() => localStorage.removeItem('loupe-install-channel'));
    await page.reload();
    await page.waitForFunction(() => document.getElementById('build').textContent.length > 0);
    const v = await page.evaluate(() => {
      const sel = document.getElementById('channel'), b = document.getElementById('build');
      return { shown: !document.getElementById('channel-row').classList.contains('hidden'), value: sel.value,
        opts: [...sel.options].map((o) => o.textContent), build: b.textContent,
        link: (b.querySelector('a') || {}).href || '', src: document.getElementById('src-commit').textContent,
        tags: document.querySelectorAll('#models .tag').length };
    });
    check(v.shown && v.value === 'release' && /^Loupe 0\.9 beta \(the release\)$/.test(v.opts[0])
      && /^Development build, .*2026 \(newer, for testing\)$/.test(v.opts[1]) && /^released /.test(v.build)
      && /releases\/tag\/v0\.9-beta$/.test(v.link) && /9876543/.test(v.src) && v.tags === 3,
      `release site: the release chosen, the development build offered (${v.opts.join(' | ')}; ${v.build})`);
    await plug({ identity: 'SMK-37 Elite_016', name: 'SMK-37 Elite', expect: Array.from(logicalImage(REL.elite)),
      ...LOUPE, loader: 'ota-SMK-37 Elite_809', back: 'SMK-37 Elite_809' });
    s = await run('#connect');
    check(s.pkg === 'loupe-smk37-elite-0.9-beta.fwsc' && s.can, `release site: the Elite's release package (${s.pkg})`);
    s = await run('#install');
    check(/^Done: Loupe is installed/.test(s.status) && s.identity === 'SMK-37 Elite_809' && s.bad === 0
      && s.fw === 'Loupe 0.9' && s.btn === 'Update Loupe' && /packages 0\.9 beta 9876543/.test(s.log),
      `release site: the release installed from V016 (${s.status}; ${s.fw})`);
    await page.evaluate(() => { const e = document.getElementById('channel'); e.value = 'dev';
      e.dispatchEvent(new Event('change')); });
    s = await state();
    check(s.pkg === 'loupe-smk37-elite.fwsc' && /^commit abcdef0/.test(await text('#build'))
      && /abcdef0/.test(await text('#src-commit')), `release site: the development build chosen (${s.pkg})`);
    await page.reload();
    await page.waitForFunction(() => document.getElementById('build').textContent.length > 0);
    check(await page.$eval('#channel', (e) => e.value) === 'dev', 'release site: the choice kept for the next visit');
    await page.evaluate(() => localStorage.removeItem('loupe-install-channel'));
    siteDir = site;
  }
  check(errors.length === 0, 'no page errors' + (errors.length ? ': ' + errors.join('; ') : ''));
} catch (e) {
  check(false, 'install page: ' + (e.stack || e));
} finally {
  await browser.close();
  server.close();
}
console.log(fails ? `install page: ${fails} FAILED` : 'install page: all ok');
process.exit(fails ? 1 : 0);
