// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Marius Tarceatu (Loupe)
// The Library page: the keyboard's songs and user patches saved as files on this computer and written back
// (Web MIDI with SysEx; the protocol is web/loupe-link.js, the keyboard's side src/remote.c).
import * as L from './loupe-link.js';

const $ = (id) => document.getElementById(id);
let access = null, input = null, output = null, link = null, info = null, patches = null, working = false;

function say(msg, err) {
  const s = $('status');
  s.textContent = msg;
  s.className = err ? 'err' : 'muted';
}
function bar(done, total) {
  const b = $('bar');
  b.classList.toggle('on', total > 0);
  b.firstElementChild.style.width = total > 0 ? Math.round(100 * done / total) + '%' : '0';
}
function today() { return new Date().toISOString().slice(0, 10); }
function download(bytes, name) {
  const url = URL.createObjectURL(new Blob([bytes], { type: 'application/octet-stream' }));
  const a = document.createElement('a');
  a.href = url;
  a.download = name;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 5000);
}
function pickFile(accept) {
  return new Promise((resolve) => {
    const f = $('file');
    f.value = '';
    f.accept = accept;
    f.onchange = async () => resolve(f.files[0] ? { name: f.files[0].name, bytes: new Uint8Array(await f.files[0].arrayBuffer()) } : null);
    f.click();
  });
}
// one job at a time, its buttons off meanwhile, its error shown
async function job(what, fn) {
  if (working || !link) return;
  working = true;
  document.querySelectorAll('#lib button').forEach((b) => { b.disabled = true; });
  say(what + '...');
  try {
    const done = await fn();
    say(done || 'Done.');
  } catch (e) {
    say(what + ': ' + e.message, true);
  }
  bar(0, 0);
  working = false;
  document.querySelectorAll('#lib button').forEach((b) => { b.disabled = false; });
}

// ---- the connection ----
async function connect() {
  if (!navigator.requestMIDIAccess) {
    say('This browser has no Web MIDI. Use Chrome or Edge on a computer (or Chrome on Android).', true);
    return;
  }
  try {
    access = await navigator.requestMIDIAccess({ sysex: true });
  } catch (e) {
    say('MIDI access was refused. Allow it for this page (the icon in the address bar), then connect again.', true);
    return;
  }
  access.onstatechange = () => ports(false);
  ports(true);
}
function ports(first) {
  const ins = [...access.inputs.values()], outs = [...access.outputs.values()];
  const fill = (sel, list, want) => {
    sel.innerHTML = '';
    for (const p of list) sel.add(new Option(p.name, p.id, false, p.id === want));
  };
  const loupe = (list) => list.find((p) => /loupe/i.test(p.name)) || list.find((p) => /smk/i.test(p.name));
  const i = input && ins.includes(input) ? input : loupe(ins), o = output && outs.includes(output) ? output : loupe(outs);
  fill($('in-port'), ins, i && i.id);
  fill($('out-port'), outs, o && o.id);
  $('ports').classList.remove('hidden');
  if (!i || !o) {
    if (first || !link) say('No Loupe keyboard found. Plug it in over USB (and close other music apps), or pick its ports below.', true);
    return;
  }
  if (i !== input || o !== output) attach(i, o);
}
function attach(i, o) {
  if (input) input.onmidimessage = null;
  input = i;
  output = o;
  link = new L.LoupeLink({ send: (b) => output.send([0xf0, ...b, 0xf7]) });
  input.onmidimessage = (e) => {
    const d = e.data;
    if (d[0] === 0xf0) link.frame(d.subarray(1, d[d.length - 1] === 0xf7 ? d.length - 1 : d.length));
  };
  refresh();
}
$('in-port').onchange = $('out-port').onchange = () => {
  const i = access.inputs.get($('in-port').value), o = access.outputs.get($('out-port').value);
  if (i && o) attach(i, o);
};
$('connect').onclick = connect;

async function refresh() {
  try {
    info = await link.info();
    const bank = await link.read(L.BANK);
    patches = L.parseBank(bank) || Array.from({ length: 32 }, () => ({ used: false }));
  } catch (e) {
    $('lib').classList.add('off');
    say('The keyboard did not answer. Is it running Loupe (this build or newer)? Pick its ports below if they are wrong.', true);
    return;
  }
  $('lib').classList.remove('off');
  say('Connected: ' + input.name + '.');
  $('connect').textContent = 'Reconnect';
  drawSlots();
  drawPatches();
}

// ---- songs ----
function slotText(s) { return s.used ? s.bpm.toFixed(1).replace(/\.0$/, '') + ' BPM · ' + s.loops + (s.loops === 1 ? ' loop' : ' loops') : 'Empty'; }
function button(text, fn) {
  const b = document.createElement('button');
  b.className = 'chip';
  b.type = 'button';
  b.textContent = text;
  b.onclick = fn;
  return b;
}
function drawSlots() {
  const box = $('slots');
  box.innerHTML = '';
  info.slots.forEach((s, i) => {
    const c = document.createElement('div');
    c.className = 'card slot';
    c.innerHTML = '<h3>Slot ' + (i + 1) + (i === info.curSlot ? '<span class="cur">loaded now</span>' : '') + '</h3><div class="what"></div><div class="row"></div>';
    c.querySelector('.what').textContent = slotText(s);
    const row = c.querySelector('.row');
    if (s.used) {
      row.append(button('Save to computer', () => saveSong(i)), button('Play', () => playSong(i)),
        button('Replace from file…', () => putSong(i)));
    } else {
      row.append(button('Put a song here…', () => putSong(i)));
    }
    box.append(c);
  });
}
function saveSong(i) {
  job('Saving slot ' + (i + 1), async () => {
    const b = await link.read(i, bar);
    if (!b) return 'Slot ' + (i + 1) + ' is empty.';
    const s = L.sessionSummary(b);
    download(b, 'Loupe song ' + (i + 1) + ' - ' + (s ? s.bpm + ' BPM - ' : '') + today() + '.loupe');
    return 'Slot ' + (i + 1) + ' saved (' + b.length + ' bytes).';
  });
}
async function putSong(i) {
  const f = await pickFile('.loupe');
  if (!f) return;
  const s = L.sessionSummary(f.bytes);
  if (!s) { say(f.name + ' is not a Loupe song (or it is damaged).', true); return; }
  if (info.slots[i].used && !confirm('Replace the song in slot ' + (i + 1) + ' with ' + f.name + '? The song there now is gone unless you saved it.')) return;
  job('Writing ' + f.name + ' to slot ' + (i + 1), async () => {
    await link.write(i, f.bytes, bar);
    info = await link.info();
    drawSlots();
    return f.name + ' is in slot ' + (i + 1) + '.';
  });
}
function playSong(i) {
  job('Loading slot ' + (i + 1) + ' on the keyboard', async () => {
    await link.load(i);
    await new Promise((r) => setTimeout(r, 600));
    info = await link.info();
    drawSlots();
    return 'Slot ' + (i + 1) + ' is loaded on the keyboard.';
  });
}

// ---- patches ----
function drawPatches() {
  const box = $('patches');
  box.innerHTML = '';
  $('patch-title').textContent = 'User patches · ' + patches.filter((p) => p.used).length + ' of ' + patches.length;
  patches.forEach((p, i) => {
    const c = document.createElement('div');
    c.className = 'card patch' + (p.used ? '' : ' empty');
    const nm = document.createElement('span');
    nm.className = 'nm';
    nm.innerHTML = '<span class="num">U' + String(i + 1).padStart(2, '0') + '</span>';
    nm.append(p.used ? p.name + ' ' : '(empty)');
    if (p.used) {
      const e = document.createElement('span');
      e.className = 'eng';
      e.textContent = p.engine === 'KEYS' ? 'DX7' : p.engine;
      nm.append(e);
    }
    const row = document.createElement('span');
    row.className = 'row';
    if (p.used) row.append(button('Save', () => savePatch(i)));
    row.append(button(p.used ? 'Replace…' : 'Load…', () => putPatch(i)));
    c.append(nm, row);
    box.append(c);
  });
}
function savePatch(i) {
  const p = patches[i];
  download(L.patchFile(p.rec), 'Loupe patch U' + String(i + 1).padStart(2, '0') + ' ' + p.name.trim() + '.loupepatch');
  say('Patch U' + String(i + 1).padStart(2, '0') + ' saved.');
}
async function putPatch(i) {
  const f = await pickFile('.loupepatch');
  if (!f) return;
  const rec = L.readPatchFile(f.bytes);
  if (!rec) { say(f.name + ' is not a Loupe patch (or it is damaged).', true); return; }
  if (patches[i].used && !confirm('Replace U' + String(i + 1).padStart(2, '0') + ' ' + patches[i].name + ' with ' + f.name + '?')) return;
  const list = patches.slice();
  list[i] = { used: true, rec };
  job('Writing the patch to U' + String(i + 1).padStart(2, '0'), async () => {
    await link.write(L.BANK, L.buildBank(list), bar);
    patches = L.parseBank(await link.read(L.BANK)) || list;
    drawPatches();
    return 'The patch is in U' + String(i + 1).padStart(2, '0') + '.';
  });
}
$('save-bank').onclick = () => job('Saving all patches', async () => {
  const b = await link.read(L.BANK, bar);
  if (!b) return 'There are no user patches yet.';
  download(b, 'Loupe patches ' + today() + '.loupebank');
  return 'All patches saved.';
});
$('load-bank').onclick = async () => {
  const f = await pickFile('.loupebank');
  if (!f) return;
  const list = L.parseBank(f.bytes);
  if (!list) { say(f.name + ' is not a Loupe patch bank (or it is damaged).', true); return; }
  if (!confirm('Replace all 32 user patches on the keyboard with the ones in ' + f.name + '?')) return;
  job('Writing all patches', async () => {
    await link.write(L.BANK, f.bytes, bar);
    patches = list;
    drawPatches();
    return 'The patches from ' + f.name + ' are on the keyboard.';
  });
};

// ---- everything ----
$('save-all').onclick = () => job('Saving a full backup', async () => {
  const items = [];
  for (let i = 0; i < info.slots.length; i++) {
    if (!info.slots[i].used) continue;
    say('Saving a full backup: slot ' + (i + 1) + '...');
    const b = await link.read(i, bar);
    if (b) items.push({ area: i, bytes: b });
  }
  const bank = await link.read(L.BANK, bar);
  if (bank) items.push({ area: L.BANK, bytes: bank });
  if (!items.length) return 'The keyboard has no songs or patches to save yet.';
  download(L.backupFile(items), 'Loupe backup ' + today() + '.loupebackup');
  return 'Backup saved: ' + items.filter((x) => x.area !== L.BANK).length + ' songs' + (bank ? ' and the patches.' : '.');
});
$('restore-all').onclick = async () => {
  const f = await pickFile('.loupebackup');
  if (!f) return;
  const items = L.readBackupFile(f.bytes);
  if (!items) { say(f.name + ' is not a Loupe backup (or it is damaged).', true); return; }
  const songs = items.filter((x) => x.area !== L.BANK).map((x) => x.area + 1);
  if (!confirm('Write ' + (songs.length ? 'the songs for slots ' + songs.join(', ') : 'no songs') +
      (items.some((x) => x.area === L.BANK) ? ' and the 32 user patches' : '') +
      ' back to the keyboard? What is in those slots now is replaced.')) return;
  job('Restoring ' + f.name, async () => {
    for (const it of items) {
      say('Restoring: ' + (it.area === L.BANK ? 'the patches' : 'slot ' + (it.area + 1)) + '...');
      await link.write(it.area, it.bytes, bar);
    }
    await refresh();
    return f.name + ' is back on the keyboard.';
  });
};
