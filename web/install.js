// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Marius Tarceatu (Loupe)
// The Install page: Loupe onto an SMK-37 (or an update of it, or M-VAVE's V016 back) from the browser, over Web MIDI.
// The update protocol is Skiff's (fm1ota.js, fm1pkg.js: the keyboard asks for the package piece by piece, the page
// answers; the keyboard's own update loader writes it, never the calibration). The packages come with the site
// (firmware/packages.json and firmware/dev/packages.json, written by the pages workflow: see below).
import { Updater, IS_OTA, OTA_REV, sameModel, packageFor, needsStockUpdate, stockRefusal } from './fm1ota.js';
import { productOf, logicalImage, validateStockPackage, sha256hex } from './fm1pkg.js';

const $ = (id) => document.getElementById(id);
let manifest = null, entries = [], midi = null, writing = false, stock = null;
// the sets of packages (13 Dec): the newest release in firmware/ and main's newest build in firmware/dev/ (pages.yml);
// with no release yet, main's build alone in firmware/. The choice is kept for the next visit.
let channels = [], shown;
const CHANNELKEY = 'loupe-install-channel';
const images = new Map();

function say(msg, kind) {
  const s = $('status');
  s.textContent = msg;
  s.className = kind || 'muted';
}
// the log, also kept in this browser as it goes (13 Dec: from V016 the tab froze while it waited for update mode, and
// what it was doing went with it): the next visit shows a run that didn't end, to copy and send
const LOGKEY = 'loupe-install-log';
let logT0 = 0;
const keep = (t) => {
  try { localStorage.setItem(LOGKEY, (localStorage.getItem(LOGKEY) || '').slice(-60000) + t + '\n'); } catch (_) { /* (none) */ }
};
const log = (t) => {
  const line = logT0 ? `${((performance.now() - logT0) / 1000).toFixed(2).padStart(7)} ${t}` : t;
  $('log').textContent += line + '\n';
  if (logT0) keep(line);
};
const logStart = (what) => {
  try { localStorage.setItem(LOGKEY, ''); } catch (_) { /* (none) */ }
  logT0 = performance.now();
  log(`${what}, ${new Date().toISOString()}, ${navigator.userAgent}`);
};
const logEnd = (how) => { log(`ENDED: ${how}`); logT0 = 0; };
// (an install from V016 that stopped halfway for a new Chrome: the next visit, within the hour, says to finish it)
const FINISHKEY = 'loupe-install-finish';
(() => {
  let at = 0;
  try { at = +(localStorage.getItem(FINISHKEY) || 0); localStorage.removeItem(FINISHKEY); } catch (_) { /* (none) */ }
  if (at && Date.now() - at < 3600000)
    say('Carry on: the keyboard should still be in update mode. Click Connect, then Finish the install.', 'ok');
})();
(() => {                                         // a run that didn't end, last time: shown once, the box open
  let old = '';
  try {
    old = localStorage.getItem(LOGKEY) || '';
    if (old && !/ENDED: /.test(old)) localStorage.setItem(LOGKEY, old + 'ENDED: shown after the page was opened again\n');
  } catch (_) { /* (none) */ }
  if (!old || /ENDED: /.test(old)) return;
  $('log').textContent = "The last install on this computer didn't finish (the page froze or was closed). Its log, "
    + 'to send if you report it (Copy the log):\n' + old + '\n';
  $('log').closest('details').open = true;
})();
$('copy-log').addEventListener('click', async () => {
  try {
    await navigator.clipboard.writeText($('log').textContent);
    $('copy-log').textContent = 'Copied';
  } catch (_) {
    $('copy-log').textContent = "Couldn't copy: select the text";
  }
  setTimeout(() => { $('copy-log').textContent = 'Copy the log'; }, 2000);
});
let unlock = null, locked = false;               // (13 Dec) a Web Lock held while it talks to the keyboard: Chrome
const lock = (on) => {                           // doesn't freeze or discard a background tab that holds one
  if (on && !locked && navigator.locks) {
    locked = true;
    navigator.locks.request('loupe-install', () => new Promise((r) => { if (locked) unlock = r; else r(); }))
      .catch(() => {});
  }
  if (!on && locked) {
    locked = false;
    if (unlock) { unlock(); unlock = null; }
  }
  writing = on;
  // (the page's state on <body>: data-busy while it talks to the keyboard, data-runs counts what it finished)
  document.body.dataset.busy = on ? '1' : '';
  if (!on) document.body.dataset.runs = String(+(document.body.dataset.runs || 0) + 1);
  $('connect').disabled = on;
  $('install').disabled = on || !$('install').dataset.ready;
  $('stock-go').disabled = on || !stock;
  $('stock-file').disabled = on;
  $('channel').disabled = on;
};
window.addEventListener('beforeunload', (e) => {
  if (writing) { e.preventDefault(); e.returnValue = 'Writing: do not close the page.'; }
});

// what an identity says ("SMK-37 Elite_016", "SMK-37 Elite_800", "ota-SMK-37 Elite_800") in words
function running(id) {
  if (IS_OTA(id)) return 'update mode (an install was cut off: Install carries it on)';
  const v = id.version;
  if (v === 0) return 'its recovery screen';
  if (v < 100) return `M-VAVE's firmware V${String(v).padStart(3, '0')}`;
  if (v >= 700 && v < 800) return `Skiff or Felucca (${id.text})`;
  if (v === 800) return 'Loupe, a development build';
  if (v > 800 && v < 900) return `Loupe ${Math.floor(v / 10) % 10}.${v % 10}`;
  return `another firmware (${id.text})`;
}
const modelName = (id) => id.model.replace(/^ota-/i, '');

// ------------------------------------------------------------- the packages ---
async function getJSON(url) {
  const r = await fetch(url, { cache: 'no-store' });
  if (!r.ok) throw new Error(`HTTP ${r.status}`);
  return r.json();
}
const dayOf = (m) => m.date ? new Date(m.date).toLocaleDateString(undefined, { day: 'numeric', month: 'short', year: 'numeric' }) : '';
const nameOf = (m) => m.version === 'DEV' ? 'Development build' : `Loupe ${m.version}`;

async function loadManifest() {
  let main, dev = null;
  try {
    main = await getJSON('firmware/packages.json');
  } catch (e) {
    $('build').textContent = "Loupe's packages aren't on this site yet.";
    return;
  }
  /* the development build only for whoever opens the page with ?dev (20 Dec: the release alone for everyone else) */
  const wantDev = new URLSearchParams(location.search).has('dev');
  try { if (wantDev && main.version !== 'DEV') dev = await getJSON('firmware/dev/packages.json'); } catch (e) { /* none */ }
  channels = [{ key: main.version === 'DEV' ? 'dev' : 'release', manifest: main, base: 'firmware/' }];
  if (dev) channels.push({ key: 'dev', manifest: dev, base: 'firmware/dev/' });
  const sel = $('channel');
  if (channels.length > 1) {
    for (const c of channels) {
      const o = document.createElement('option');
      o.value = c.key;
      o.textContent = c.key === 'dev' ? `Development build, ${dayOf(c.manifest)} (newer, for testing)`
        : `${nameOf(c.manifest)} (the release)`;
      sel.append(o);
    }
    let want = 'release';
    try { want = localStorage.getItem(CHANNELKEY) || want; } catch (e) { /* storage off */ }
    sel.value = channels.some((c) => c.key === want) ? want : channels[0].key;
    sel.addEventListener('change', () => {
      try { localStorage.setItem(CHANNELKEY, sel.value); } catch (e) { /* storage off */ }
      use(sel.value);
      if (shown !== undefined) showDevice(shown);
    });
    $('channel-row').classList.remove('hidden');
  }
  use(channels.length > 1 ? sel.value : channels[0].key);
  for (const p of entries) {
    const t = document.createElement('span');
    t.className = 'tag' + (p.tested ? ' on' : '');
    t.textContent = p.model + (p.tested ? ': tried' : ': not tried yet');
    t.title = p.tested ? 'Loupe runs on this model' : 'Built for it, but not tried on one yet: back up its flash first';
    $('models').append(t);
  }
}

// one set of packages: the page's entries, and what it says about them
function use(key) {
  const c = channels.find((x) => x.key === key) || channels[0];
  manifest = c.manifest;
  entries = manifest.packages.map((p) => ({ ...p, pkg: c.base + p.file }));
  const when = dayOf(manifest);
  const c7 = manifest.commit ? manifest.commit.slice(0, 7) : '';
  $('build').textContent = channels.length > 1 ? (manifest.tag ? `released ${when}` : `commit ${c7}`)
    : nameOf(manifest) + (when ? `, ${when}` : '') + (c7 ? ` (${c7})` : '');
  if (manifest.tag) {
    const n = document.createElement('a');
    n.href = `https://github.com/marius-tarceatu/loupe/releases/tag/${manifest.tag}`;
    n.textContent = "what's in it";
    n.target = '_blank';
    n.rel = 'noopener';
    $('build').append(' · ', n);
  }
  $('src-commit').replaceChildren();
  if (manifest.commit) {
    const a = document.createElement('a');
    a.href = `https://github.com/marius-tarceatu/loupe/tree/${manifest.commit}`;
    a.textContent = manifest.commit.slice(0, 7);
    a.target = '_blank';
    a.rel = 'noopener';
    $('src-commit').append(' (this build: ', a, ')');
  }
}

async function imageFor(entry) {
  if (images.has(entry.pkg)) return images.get(entry.pkg);
  const r = await fetch(entry.pkg, { cache: 'no-store' });
  if (!r.ok) throw Object.assign(new Error(`${entry.pkg}: HTTP ${r.status}`), { code: 'loadfail' });
  const pkg = new Uint8Array(await r.arrayBuffer());
  if ((entry.size && pkg.length !== entry.size) || (entry.sha256 && (await sha256hex(pkg)) !== entry.sha256)
      || productOf(pkg) !== entry.product)
    throw Object.assign(new Error(entry.product), { code: 'badpkg' });
  const image = logicalImage(pkg);
  images.set(entry.pkg, image);
  return image;
}

// ---------------------------------------------------------------- messages ---
const MSG = {
  nomidi: 'This browser has no Web MIDI. Open the page in Chrome or Edge on a computer.',
  denied: 'MIDI (SysEx) access was not allowed. Allow MIDI for this page (the icon in the address bar) and try again.',
  notfound: 'No SMK-37 found. Check the USB cable (a data cable, straight into the computer), close other apps and '
    + 'pages that use its MIDI, and try again.',
  model: 'The keyboard is another model than this package is for.',
  stopped: 'It stopped before writing anything. Replug the USB cable and press Install again.',
  unfinished: "The write didn't finish. The keyboard stays in update mode: replug the USB cable (straight into the "
    + 'computer), switch it on and press the button again: it carries on.',
  lost: 'The USB connection was lost. Plug it back in and press Install again: it carries on.',
  samedevice: 'Halfway there: the keyboard is in update mode now (its screen says so), but on Windows M-VAVE\'s '
    + 'firmware and its update mode look like the same device, so Chrome didn\'t see it restart. Keep the keyboard '
    + 'on and plugged in. Close Chrome completely (every window), open this page again, click Connect and press '
    + 'Finish the install.',
  noloader: 'The keyboard in update mode was not found. Leave the keyboard on and plugged in: close Chrome completely '
    + '(every window), open this page again and connect. The button says Finish the install: press it. If it happens '
    + 'again, open Details and send what it says.',
  noreturn: 'The keyboard did not come back. Switch it off, unplug it, plug it in and switch it on.',
  mismatch: 'Written, but the keyboard reports another firmware: ',
  badreq: 'The keyboard asked for something outside the package. Nothing more was sent: press Install again.',
  loadfail: "Couldn't load the package: ",
  badpkg: 'The package on this site is damaged. Reload the page and try again.',
  stockSmkHead: "Nothing was written. This keyboard's start-up part isn't M-VAVE's V016 one, so V016 can't go back on "
    + 'it from here. Loupe runs as before.',
};
const sayErr = (e) => {
  const k = e && e.code;
  say(k && MSG[k] ? MSG[k] + (k === 'mismatch' || k === 'loadfail' ? (e.detail || e.message) : '') : 'Error: ' + (e && e.message), 'err');
  log(String((e && e.stack) || e));
};

// the bar: the check the running firmware makes takes the first 5 %, the loader's write the rest
const stepper = () => {
  let lastPct = -10, verifies = 0;
  return (k, a) => {
    // (the log: a write's progress every 5 %, the check's every 10th read; the rest each time)
    if (k === 'write' ? a - lastPct >= 5 || a >= 100 : k === 'verify' ? verifies++ % 10 === 0 : true) {
      if (k === 'write') lastPct = a;
      log(`${k} ${typeof a === 'number' ? Math.round(a) : a ?? ''}`);
    }
    if (k === 'start') say('Starting…');
    if (k === 'verify') { say('Checking the package…'); $('bar').value = Math.min(5, a * 5 / 80); }
    if (k === 'loader') say('Switching to update mode… (the screen says UPDATE MODE)');
    if (k === 'write') { say(`Writing… ${Math.round(a)} % (keep it plugged in and switched on)`); $('bar').value = 5 + a * 0.95; }
    if (k === 'dropped') say('The connection dropped. The keyboard stays in update mode: plug it back in (or switch it '
      + 'on) and it carries on. Waiting…', 'err');
    if (k === 'resume') say(`Carrying on with the write (try ${a})…`);
    if (k === 'reboot') say('Restarting…');
    if (k === 'done') $('bar').value = 100;
  };
};

async function access() {
  if (!navigator.requestMIDIAccess) { say(MSG.nomidi, 'err'); return null; }
  if (midi) return midi;
  try {
    midi = await navigator.requestMIDIAccess({ sysex: true });
  } catch (e) {
    say(MSG.denied, 'err');
    return null;
  }
  return midi;
}

// ----------------------------------------------------------------- connect ---
async function connect() {
  const m = await access();
  if (!m) return;
  lock(true);
  say('Looking for the keyboard…');
  try {
    const dev = await new Updater(m, log).find();
    if (!dev) { say(MSG.notfound, 'err'); showDevice(null); return; }
    dev.link.close();
    showDevice(dev.id);
  } catch (e) {
    sayErr(e);
  } finally {
    lock(false);
  }
}

function showDevice(id) {
  shown = id;
  const btn = $('install');
  delete btn.dataset.ready;
  btn.disabled = true;
  $('dev').classList.toggle('hidden', !id);
  if (!id) {
    for (const k of ['dev-model', 'dev-fw', 'dev-pkg']) $(k).textContent = '';
    $('install-note').textContent = 'Connect first.';
    return;
  }
  const model = modelName(id), entry = packageFor(entries, id.model);
  $('dev-model').textContent = model;
  $('dev-fw').textContent = running(id);
  if (!manifest) {
    $('dev-pkg').textContent = 'not on this site yet';
    $('install-note').textContent = '';
    say("This site has no packages yet.", 'err');
    return;
  }
  if (!entry) {
    $('dev-pkg').textContent = 'none';
    $('install-note').textContent = '';
    say(`There's no Loupe for this keyboard (it reports ${id.text}). If it runs another custom firmware, put M-VAVE's `
      + 'V016 back with that firmware\'s own way first, then come back.', 'err');
    return;
  }
  $('dev-pkg').textContent = `${entry.file}` + (entry.tested ? '' : ' (not tried on this model yet)');
  if (!IS_OTA(id) && needsStockUpdate(id)) {
    $('install-note').textContent = '';
    say(`This keyboard runs M-VAVE's firmware older than V016. Update it to V016 with M-VAVE's own updater first, then `
      + 'install Loupe.', 'err');
    return;
  }
  btn.dataset.ready = '1';
  btn.disabled = writing;
  btn.textContent = IS_OTA(id) ? 'Finish the install' : id.version >= 800 && id.version < 900 ? 'Update Loupe' : 'Install Loupe';
  $('install-note').textContent = entry.tested ? `on this ${model}` : `on this ${model}: not tried on one yet, back up its flash first`;
  say('Ready.', 'muted');
}

// the counter (goatcounter.com, no cookies): what was installed, how often it finished. Nothing if it didn't load
function count(name, title) {
  try { window.goatcounter?.count?.({ path: name, title: title || name, event: true }); } catch (e) { /* (only a count) */ }
}

// ----------------------------------------------------------------- install ---
async function install() {
  if (writing) return;
  const m = await access();
  if (!m) return;
  if (!confirm('Install Loupe now?\n\nIt takes about two minutes. Keep the keyboard plugged in and switched on, and '
    + 'keep this page open until it says it is done.')) return;
  lock(true);
  $('bar').value = 0;
  try {
    const up = new Updater(m, log);
    logStart(`install (${OTA_REV}; packages ${manifest ? `${manifest.version} ${(manifest.commit || '?').slice(0, 7)}` : '?'})`);
    if (m.addEventListener) m.addEventListener('statechange', portLog);
    const dev = await up.find();
    if (!dev) { say(MSG.notfound, 'err'); return; }
    log(`found ${dev.id.text} on ${dev.name}`);
    dev.link.close();
    const entry = packageFor(entries, dev.id.model);
    if (!entry) { showDevice(dev.id); return; }
    if (!IS_OTA(dev.id) && needsStockUpdate(dev.id)) { showDevice(dev.id); return; }
    say('Loading the package…');
    const image = await imageFor(entry);
    const step = stepper();
    const kind = IS_OTA(dev.id) ? 'finish' : dev.id.version >= 800 && dev.id.version < 900 ? 'update' : 'install';
    count(`loupe-${kind}-start`, `${kind} started (${modelName(dev.id)})`);
    if (IS_OTA(dev.id)) {
      if (!(await up.resume(image, step, entry.product))) { say(MSG.unfinished, 'err'); count(`loupe-${kind}-unfinished`); return; }
    } else {
      await up.install(image, entry.product, step);
    }
    count(`loupe-${kind}-done`, `${kind} done (${modelName(dev.id)})`);
    say('Done: Loupe is installed. The keyboard shows its start screen, then its main screen.', 'ok');
    const back = await up.find((id) => !IS_OTA(id));
    if (back) { back.link.close(); showDevice(back.id); say('Done: Loupe is installed. Enjoy!', 'ok'); $('thanks').classList.remove('hidden'); }
    if (logT0) logEnd('done');
  } catch (e) {
    sayErr(e);
    if (e && e.code === 'samedevice') {           // (the next visit says where it stands)
      try { localStorage.setItem(FINISHKEY, String(Date.now())); } catch (_) { /* (none) */ }
    }
    if (logT0) logEnd('error: ' + (e && (e.code || e.message)));
  } finally {
    if (m.removeEventListener) m.removeEventListener('statechange', portLog);
    if (logT0) logEnd('stopped');
    lock(false);
  }
}
// (every port the computer adds, takes away or changes while it installs: in the log)
function portLog(e) {
  const p = e.port;
  if (p) log(`port ${p.type} "${p.name}" ${p.id.slice(0, 12)}: ${p.state}${p.connection ? ' / ' + p.connection : ''}`);
}

// ---------------------------------------------------------- back to stock ---
$('stock-file').addEventListener('change', async () => {
  const file = $('stock-file').files[0];
  stock = null;
  lock(writing);
  $('stock-note').textContent = '';
  if (!file) return;
  try {
    stock = await validateStockPackage(new Uint8Array(await file.arrayBuffer()));
    $('stock-note').textContent = `Checked: M-VAVE's ${stock.product.replace('_0', ' V0')}.`;
  } catch (e) {
    $('stock-note').textContent = "That file can't be used: " + e.message;
  }
  lock(writing);
});

async function backToStock() {
  if (!stock || writing) return;
  const m = await access();
  if (!m) return;
  const sel = stock, model = sel.product.split('_')[0];
  lock(true);
  $('bar').value = 0;
  try {
    const up = new Updater(m, log);
    const dev = await up.find();
    if (!dev) { say(MSG.notfound, 'err'); return; }
    dev.link.close();
    if (!sameModel(dev.id.model, model)) {
      say(`That file is for the ${model}; the keyboard is an ${modelName(dev.id)}.`, 'err');
      return;
    }
    if (dev.id.text === sel.product) { say('The keyboard already runs that firmware.', 'ok'); return; }
    if (!confirm(`Put M-VAVE's firmware back?\n\nThe Loupe songs on the keyboard will be lost: save them first with the `
      + 'Library if you want them. It takes about two minutes; keep it plugged in and switched on.')) return;
    const step = stepper();
    if (IS_OTA(dev.id)) {
      if (!(await up.resume(sel.image, step, sel.product))) { say(MSG.unfinished, 'err'); return; }
    } else {
      try {
        await up.install(sel.image, sel.product, step);
      } catch (e) {
        const k = stockRefusal(sel.product, e);
        if (k === 'stockSmkHead') { say(MSG.stockSmkHead, 'err'); log(String(e.stack || e)); return; }
        throw e;
      }
    }
    count('stock-done', "back to M-VAVE's firmware");
    say("Done: M-VAVE's firmware is back.", 'ok');
  } catch (e) {
    sayErr(e);
  } finally {
    lock(false);
  }
}

$('connect').addEventListener('click', connect);
$('install').addEventListener('click', install);
$('stock-go').addEventListener('click', backToStock);
if (!navigator.requestMIDIAccess) say(MSG.nomidi, 'err');
loadManifest();
