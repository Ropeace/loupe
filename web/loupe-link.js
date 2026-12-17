// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Marius Tarceatu (Loupe)
// Loupe's Library link: the keyboard's SysEx protocol (src/remote.c has it in full) and the files it moves.
// Used by library.html in the browser (Web MIDI) and by tests/library_test.mjs (against the C core).

export const HDR = [0x7d, 0x4c, 0x50];            // the non-commercial ID, then "LP"
export const CMD = { INFO: 1, READ: 2, CHUNK: 3, WRITE: 4, DATA: 5, COMMIT: 6, LOAD: 7, SCREEN: 8 };
export const STATUS = ['ok', 'empty', 'unreadable, or it failed its check', 'busy: a track is recording',
  'the flash failed', 'a bad request'];
export const BANK = 9;                             // the patch bank's area (slots are 0..7)
export const ENGINES = ['VA', 'DRUMS', 'KEYS', 'EXT', 'ORGAN', 'MALLET', 'PLUCK', 'STRINGS', 'WAVE', 'PIANO'];
const CHUNK = 256;

export function fnv(bytes) {
  let h = 0x811c9dc5;
  for (let i = 0; i < bytes.length; i++) h = Math.imul(h ^ bytes[i], 16777619) >>> 0;
  return h >>> 0;
}
export function put7(v, k) {
  const o = [];
  for (let i = 0; i < k; i++) { o.push(v & 127); v = Math.floor(v / 128); }
  return o;
}
export function get7(a, off, k) {
  let v = 0;
  for (let i = k - 1; i >= 0; i--) v = v * 128 + (a[off + i] & 127);
  return v;
}
export function pack7(bytes) {
  const o = [];
  for (let i = 0; i < bytes.length; i += 7) {
    const k = Math.min(7, bytes.length - i);
    let top = 0;
    for (let j = 0; j < k; j++) top |= (bytes[i + j] >> 7) << j;
    o.push(top);
    for (let j = 0; j < k; j++) o.push(bytes[i + j] & 127);
  }
  return o;
}
export function unpack7(a, off = 0) {
  const o = [];
  for (let i = off; i < a.length;) {
    const top = a[i++];
    for (let j = 0; j < 7 && i < a.length; j++, i++) o.push((a[i] & 127) | (((top >> j) & 1) << 7));
  }
  return Uint8Array.from(o);
}

// ---- the link: one request at a time, each answered (the keyboard holds one frame) ----
export class LoupeLink {
  // transport: { send(bytesBetweenF0andF7) }, and it calls link.frame(bytesBetweenF0andF7) for each SysEx in
  constructor(transport) {
    this.t = transport;
    this.seq = 0;
    this.pending = null;
  }
  frame(f) {
    const p = this.pending;
    if (!p || f.length < 5 || f[0] !== HDR[0] || f[1] !== HDR[1] || f[2] !== HDR[2]) return;
    if (f[3] !== (p.cmd | 0x40) || f[4] !== p.seq) return;
    this.pending = null;
    clearTimeout(p.timer);
    p.resolve(f);
  }
  req(cmd, args = [], ms = 3000) {
    if (this.pending) return Promise.reject(new Error('busy'));
    this.seq = (this.seq + 1) & 127;
    const seq = this.seq;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pending = null;
        reject(new Error('the keyboard did not answer'));
      }, ms);
      this.pending = { cmd, seq, resolve, timer };
      this.t.send([...HDR, cmd, seq, ...args]);
    });
  }
  // the screen mirror on or off (the Screen page; say it again every few seconds or it stops after 20 s)
  // fmt: the records this page reads (2: palettes, frame ends; src/mirror.c); the reply's fmt: what it will send
  async screen(on, fmt = 2) {
    const r = await this.req(CMD.SCREEN, [on ? 1 : 0, fmt]);
    if (r.length < 11) throw new Error('this Loupe build has no screen mirror yet: install a newer one');
    return { on: !!r[5], w: get7(r, 6, 2), h: get7(r, 8, 2), tile: r[10], fmt: r.length >= 12 ? r[11] : 1 };
  }
  async info() {
    const r = await this.req(CMD.INFO);
    const n = r[6], slots = [];
    let o = 8;
    for (let i = 0; i < n; i++, o += 4) slots.push({ used: !!r[o], loops: r[o + 1], bpm: get7(r, o + 2, 2) / 10 });
    const bankPatches = r[o], curSlot = r[o + 1] - 1;
    const name = String.fromCharCode(...r.slice(o + 2));
    return { version: r[5], slots, bankArea: r[7], bankPatches, curSlot, name };
  }
  // an area's bytes (null: empty); progress(done, total)
  async read(area, progress) {
    const r = await this.req(CMD.READ, [area]);
    const st = r[6], len = get7(r, 7, 3), want = get7(r, 10, 5);
    if (st === 1) return null;
    if (st) throw new Error(STATUS[st] || 'error ' + st);
    const out = new Uint8Array(len);
    for (let off = 0; off < len;) {
      const c = await this.req(CMD.CHUNK, [...put7(off, 3), ...put7(CHUNK, 2)]);
      const n = get7(c, 8, 2);
      if (get7(c, 5, 3) !== off || n <= 0) throw new Error('a piece went missing');
      const d = unpack7(c, 10);
      if (d.length !== n) throw new Error('a piece came broken');
      out.set(d, off);
      off += n;
      if (progress) progress(off, len);
    }
    if (fnv(out) !== want) throw new Error('what arrived does not match its checksum');
    return out;
  }
  // bytes into an area: the keyboard checks them whole before it writes; progress(done, total)
  async write(area, bytes, progress) {
    let r = await this.req(CMD.WRITE, [area, ...put7(bytes.length, 3)]);
    if (r[5]) throw new Error(STATUS[r[5]] || 'error ' + r[5]);
    for (let off = 0; off < bytes.length; off += CHUNK) {
      const piece = bytes.subarray(off, Math.min(bytes.length, off + CHUNK));
      r = await this.req(CMD.DATA, [...put7(off, 3), ...pack7(piece)]);
      if (r[5] || get7(r, 9, 2) !== piece.length) throw new Error(STATUS[r[5]] || 'a piece was refused');
      if (progress) progress(off + piece.length, bytes.length);
    }
    r = await this.req(CMD.COMMIT, put7(fnv(bytes), 5), 15000);   // (the flash takes a moment)
    if (r[5]) throw new Error(STATUS[r[5]] || 'error ' + r[5]);
  }
  async load(slot) {
    const r = await this.req(CMD.LOAD, [slot]);
    if (r[5]) throw new Error(r[5] === 1 ? 'that slot is empty' : STATUS[r[5]] || 'error ' + r[5]);
  }
}

// ---- the files ----
function le32(v) { return [v & 255, (v >>> 8) & 255, (v >>> 16) & 255, (v >>> 24) & 255]; }
function rd32(b, o) { return (b[o] | b[o + 1] << 8 | b[o + 2] << 16 | b[o + 3] << 24) >>> 0; }

// a session (src/session.c): what it holds, for showing; null when it isn't one
export function sessionSummary(b) {
  if (!b || b.length < 24 || String.fromCharCode(b[0], b[1], b[2], b[3]) !== 'LOUP') return null;
  if (rd32(b, b.length - 4) !== fnv(b.subarray(0, b.length - 4))) return null;
  const v = b[4], out = { version: v, bpm: (b[7] | b[8] << 8) / 10, tracks: [] };
  let o = 16 + (v >= 2 ? 16 : 0);
  for (let i = 0; i < b[5]; i++) {
    if (o + 12 > b.length) return null;
    const eng = b[o], len = b[o + 9] | b[o + 10] << 8;
    o += 12 + 32 + 129 + (v >= 2 ? 16 : 0) + (v >= 4 ? 8 : 0);   // (v4, v5: the track's own effects)
    const n = b[o] | b[o + 1] << 8;
    o += 2 + n * 5;
    out.tracks.push({ engine: ENGINES[eng] || '?', bars: len / 1920, events: n });
  }
  return out;
}

// the user patch bank: 32 patches of 44 bytes after "LUPB", 1, 32, 0; its hash last
export function parseBank(b) {
  if (!b || b.length < 8 + 32 * 44 + 4 || String.fromCharCode(b[0], b[1], b[2], b[3]) !== 'LUPB') return null;
  const n = b[5], list = [];
  if (rd32(b, 8 + n * 44) !== fnv(b.subarray(0, 8 + n * 44))) return null;
  for (let i = 0; i < n; i++) {
    const r = b.slice(8 + i * 44, 8 + (i + 1) * 44);
    list.push({ used: !!r[0], engine: ENGINES[r[1]] || '?', name: String.fromCharCode(...r.slice(4, 12)).trimEnd(), rec: r });
  }
  return list;
}
export function buildBank(list) {
  const out = [0x4c, 0x55, 0x50, 0x42, 1, list.length, 0, 0];
  for (const p of list) out.push(...(p.used ? p.rec : new Uint8Array(44)));
  const body = Uint8Array.from(out);
  return Uint8Array.from([...body, ...le32(fnv(body))]);
}

// one patch as a file: "LUPP", 1, 0, 0, 0, its 44 bytes, the hash
export function patchFile(rec) {
  const body = Uint8Array.from([0x4c, 0x55, 0x50, 0x50, 1, 0, 0, 0, ...rec]);
  return Uint8Array.from([...body, ...le32(fnv(body))]);
}
export function readPatchFile(b) {
  if (!b || b.length !== 8 + 44 + 4 || String.fromCharCode(b[0], b[1], b[2], b[3]) !== 'LUPP') return null;
  if (rd32(b, 52) !== fnv(b.subarray(0, 52))) return null;
  return b.slice(8, 52);
}

// a whole backup: "LUBK", 1, the count, 0; each: its area, its length (3 bytes), its bytes; the hash
export function backupFile(items) {
  const out = [0x4c, 0x55, 0x42, 0x4b, 1, items.length, 0, 0];
  for (const it of items) out.push(it.area, it.bytes.length & 255, (it.bytes.length >> 8) & 255, it.bytes.length >> 16, ...it.bytes);
  const body = Uint8Array.from(out);
  return Uint8Array.from([...body, ...le32(fnv(body))]);
}
export function readBackupFile(b) {
  if (!b || b.length < 12 || String.fromCharCode(b[0], b[1], b[2], b[3]) !== 'LUBK') return null;
  if (rd32(b, b.length - 4) !== fnv(b.subarray(0, b.length - 4))) return null;
  const items = [];
  let o = 8;
  for (let i = 0; i < b[5]; i++) {
    const area = b[o], len = b[o + 1] | b[o + 2] << 8 | b[o + 3] << 16;
    items.push({ area, bytes: b.slice(o + 4, o + 4 + len) });
    o += 4 + len;
  }
  return o === b.length - 4 ? items : null;
}
