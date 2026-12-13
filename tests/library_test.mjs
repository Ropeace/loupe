// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Marius Tarceatu (Loupe)
// The Library page's link (web/loupe-link.js) against the keyboard's own code: build/host --remote-sim runs src/remote.c
// with the real sessions and patch bank, frames in and out as hex lines. Run by tools/test.sh after the host tests.
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import * as L from '../web/loupe-link.js';
import * as S from '../web/screen-link.js';

const sim = spawn('./build/host', ['--remote-sim'], { stdio: ['pipe', 'pipe', 'inherit'] });
const lines = createInterface({ input: sim.stdout });
let link, fails = 0, shotWait = null, badFrames = 0;
const copy = new S.ScreenCopy();
const check = (ok, what) => { console.log((ok ? 'ok: ' : 'FAIL: ') + what); if (!ok) fails++; };
const hex = (a) => Array.from(a, (x) => x.toString(16).padStart(2, '0')).join('');

const ready = new Promise((res) => {
  lines.on('line', (s) => {
    if (s === 'READY') return res();
    if (s.startsWith('SHOT ')) { const w = shotWait; shotWait = null; if (w) w(parseInt(s.slice(5), 16)); return; }
    const b = Uint8Array.from(s.match(/../g).map((h) => parseInt(h, 16)));
    if (S.isScreenFrame(b)) { if (copy.frame(b, clock) < 0) badFrames++; return; }
    link.frame(b);
  });
});
link = new L.LoupeLink({ send: (bytes) => sim.stdin.write(hex(bytes) + '\n') });
const clock = 0;                               // (frames arrive "at once": the keyboard's times alone space them)

try {
  await ready;
  const info = await link.info();
  check(info.name === 'LOUPE' && info.slots.length === 8, 'library: INFO (' + info.name + ', ' + info.slots.length + ' slots)');
  check(info.slots[0].used && info.slots[0].bpm === 123.5 && info.slots[2].bpm === 90 && !info.slots[4].used,
    'library: the slots as saved (123.5 and 90 BPM, slot 5 empty)');
  check(info.bankPatches === 2, 'library: two user patches');

  let seen = 0;
  const song = await link.read(0, (d) => { seen = d; });
  const sum = L.sessionSummary(song);
  check(song && seen === song.length && sum && sum.bpm === 123.5 && sum.tracks.length === 8,
    'library: a song comes out (' + (song ? song.length : 0) + ' bytes) and reads as one');
  check((await link.read(4)) === null, 'library: an empty slot reads as empty');

  await link.write(5, song);
  const back = await link.read(5);
  check(back && hex(back) === hex(song), 'library: a song written to another slot reads back the same');
  const info2 = await link.info();
  check(info2.slots[5].used && info2.slots[5].bpm === 123.5, 'library: the keyboard lists it');

  const bad = song.slice();
  bad[Math.floor(bad.length / 2)] ^= 0x20;
  let refused = '';
  try { await link.write(6, bad); } catch (e) { refused = e.message; }
  check(/check/.test(refused), 'library: a damaged song is refused (' + refused + ')');
  check((await link.read(6)) === null, 'library: and the slot stays as it was');

  const bank = await link.read(L.BANK);
  const list = L.parseBank(bank);
  check(list && list.length === 32 && list[0].name === 'BIG SAW' && list[3].name === 'TINE' && list[3].engine === 'KEYS',
    'library: the patch bank lists BIG SAW and TINE');
  const pf = L.patchFile(list[0].rec);
  const rec = L.readPatchFile(pf);
  check(rec && hex(rec) === hex(list[0].rec), 'library: one patch as a file and back');
  rec.set(Array.from('NEW NAME', (c) => c.charCodeAt(0)), 4);
  list[7] = { used: true, rec };
  await link.write(L.BANK, L.buildBank(list));
  const list2 = L.parseBank(await link.read(L.BANK));
  check(list2 && list2[7].name === 'NEW NAME' && list2[0].name === 'BIG SAW', 'library: a patch imported into U08');
  check((await link.info()).bankPatches === 3, 'library: the keyboard has it');

  const full = L.backupFile([{ area: 0, bytes: song }, { area: L.BANK, bytes: bank }]);
  const items = L.readBackupFile(full);
  check(items && items.length === 2 && hex(items[0].bytes) === hex(song) && items[1].area === L.BANK,
    'library: a full backup file reads back');
  const broken = full.slice();
  broken[20] ^= 1;
  check(L.readBackupFile(broken) === null, 'library: a damaged backup file is refused');

  await link.load(2);
  let empty = '';
  try { await link.load(4); } catch (e) { empty = e.message; }
  check(/empty/.test(empty), 'library: loading an empty slot says so');

  // the Screen page (5 Dec): SCREEN on, the tiles rebuilt into the screen as the keyboard draws it
  const shot = () => new Promise((res) => { shotWait = res; sim.stdin.write('!shot\n'); });
  const on = await link.screen(true);
  copy.fmt = on.fmt;
  check(on.on && on.w === 240 && on.h === 240 && on.tile === 8 && on.fmt === 2,
    'screen: SCREEN on (240 x 240, 8-pixel tiles, format 2)');
  let want = await shot();
  check(!badFrames && copy.tiles >= 900 && copy.hash() === want,
    'screen: the copy is the screen (' + copy.tiles + ' tiles, ' + copy.bytes + ' bytes)' + (badFrames ? ', ' + badFrames + ' bad frames' : ''));
  const t0 = copy.tiles;
  sim.stdin.write('!btn 10\n');                // GLOBE: another page
  want = await shot();
  check(!badFrames && copy.tiles > t0 && copy.hash() === want, 'screen: and after a page change (' + (copy.tiles - t0) + ' tiles)');
  const t1 = copy.tiles;
  want = await shot();
  check(copy.tiles === t1 && copy.hash() === want, 'screen: nothing sent while nothing changes');
  // (12 Dec) held frames: shown a steady time after they were drawn, none before
  copy.held = true;
  sim.stdin.write('!btn 10\n');                // GLOBE again: back
  want = await shot();
  const n0 = copy.frames.length;
  copy.present(clock, 250);
  const early = copy.hash();
  copy.present(clock + 1000, 250);
  check(!badFrames && n0 > 0 && early !== want && copy.hash() === want && copy.frames.length === 0,
    'screen: frames held, shown 250 ms after they were drawn (' + n0 + ' frames)');
  copy.held = false;
  const off = await link.screen(false);
  check(!off.on, 'screen: SCREEN off');
} catch (e) {
  check(false, 'library: ' + e.message);
}
sim.stdin.end();
console.log(fails ? 'LIBRARY FAILED: ' + fails : 'LIBRARY PASSED');
process.exit(fails ? 1 : 0);
