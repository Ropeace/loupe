// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Marius Tarceatu (Loupe)
// The Screen page's copy of the keyboard's screen: the tile frames src/mirror.c sends (their formats are there),
// decoded into 240 x 240 RGB565 and RGBA for a canvas; format 2's frames held and shown at a steady delay. Used by screen.js and by tests/library_test.mjs.
import { HDR, unpack7 } from './loupe-link.js';

export const W = 240, H = 240, T = 8, COLS = W / T;
export const SCREEN_FRAME = 0x49;              // (SCREEN's reply 0x48, | 1: the tiles that follow it)

export function isScreenFrame(f) {
  return f.length >= 5 && f[0] === HDR[0] && f[1] === HDR[1] && f[2] === HDR[2] && f[3] === SCREEN_FRAME;
}

export class ScreenCopy {
  constructor() {
    this.px = new Uint16Array(W * H);          // RGB565, as the keyboard draws it
    this.rgba = new Uint8ClampedArray(W * H * 4);
    for (let i = 3; i < this.rgba.length; i += 4) this.rgba[i] = 255;
    this.tiles = 0;                            // decoded so far
    this.bytes = 0;                            // received so far (F0 .. F7)
    this.dirty = false;                        // something changed since the page last drew it
    this.fmt = 1;                              // the records the keyboard sends (SCREEN's reply)
    this.held = false;                         // format 2: tiles wait for their frame's end, shown by present()
    this.pending = [];                         // tiles since the last frame's end: [id, Uint16Array(64)]
    this.frames = [];                          // whole frames waiting: { t (keyboard ms), at (arrived), tiles }
    this.transit = [];                         // [arrived, arrived - t] of the last frames: the steadiest delay
    this.base = null;                          // the shortest arrived - t lately (the link's own delay + clocks)
    this.late = 0;                             // frames shown after their time (behind: the link was full)
    this.shown = 0;
  }
  // a frame (the bytes between F0 and F7): the tiles it carried; -1 if it is no screen frame or is malformed
  frame(f, now = 0) {
    if (!isScreenFrame(f)) return -1;
    const raw = unpack7(f, 5);
    let i = 0, n = 0;
    while (i < raw.length) {
      const len = raw[i], id = raw[i + 1] | ((raw[i + 2] & 15) << 8), kind = raw[i + 2] >> 4;   // (format 1: always 0)
      const end = i + len;
      if (len < 4 || end > raw.length || (kind !== 2 && id >= COLS * COLS) || kind > 2) return -1;
      if (kind === 2) {                        // a frame's end: its time (keyboard ms)
        if (len !== 8) return -1;
        const t = (raw[i + 3] | (raw[i + 4] << 8) | (raw[i + 5] << 16) | (raw[i + 6] << 24)) >>> 0;
        this.endFrame(t, now);
        i = end;
        continue;
      }
      const tile = new Uint16Array(T * T);
      let k = i + 3, p = 0;
      if (kind === 1) {                        // a palette: k colours, then b-bit indices from each byte's low bit
        const pk = raw[k++], b = pk <= 1 ? 0 : pk <= 2 ? 1 : pk <= 4 ? 2 : pk <= 8 ? 3 : 4;
        if (pk < 1 || pk > 16 || len !== 4 + 2 * pk + 8 * b) return -1;
        const pal = [];
        for (let j = 0; j < pk; j++, k += 2) pal.push((raw[k] << 8) | raw[k + 1]);
        for (; p < T * T; p++) {
          const bit = p * b, at = k + (bit >> 3);
          const v = b ? (((raw[at] | ((raw[at + 1] || 0) << 8)) >> (bit & 7)) & ((1 << b) - 1)) : 0;
          if (v >= pk) return -1;
          tile[p] = pal[v];
        }
        k = end;
      } else {
        while (p < T * T && k < end) {
          const c = raw[k++];
          if (c < 0x80) {                      // a run: c + 1 pixels of one colour
            if (k + 2 > end) return -1;
            const col = (raw[k] << 8) | raw[k + 1];
            k += 2;
            for (let r = c + 1; r > 0 && p < T * T; r--) tile[p++] = col;
          } else {                             // c - 0x7F pixels, each its own colour
            for (let r = c - 0x7f; r > 0 && p < T * T; r--) {
              if (k + 2 > end) return -1;
              tile[p++] = (raw[k] << 8) | raw[k + 1];
              k += 2;
            }
          }
        }
      }
      if (p !== T * T || k !== end) return -1;
      if (this.held) this.pending.push([id, tile, now]);
      else this.put(id, tile);
      i = end;
      n++;
    }
    this.tiles += n;
    this.bytes += f.length + 2;
    return n;
  }
  endFrame(t, now) {
    if (!this.held) return;
    this.frames.push({ t, at: now, tiles: this.pending });
    this.pending = [];
    const d = now - t;                         // (any clocks: only its changes count)
    if (this.base !== null && Math.abs(d - this.base) > 2000) this.transit = [];   // (the keyboard started again)
    this.transit.push([now, d]);
    while (this.transit.length && now - this.transit[0][0] > 10000) this.transit.shift();
    this.base = Math.min(...this.transit.map((x) => x[1]));
  }
  // format 2: the frames due by now shown, each delay ms after it was drawn (0: as they come); true if any were
  present(now, delay) {
    let any = false;
    while (this.frames.length) {
      const f = this.frames[0], due = f.t + this.base + delay;
      if (delay && due > now) break;
      if (delay && now - due > 50) this.late++;
      this.shown++;
      for (const [id, tile] of f.tiles) this.put(id, tile);
      this.frames.shift();
      any = true;
    }
    if (this.pending.length && now - this.pending[0][2] > 1000) {   // (no frame's end for a second: shown anyway)
      for (const [id, tile] of this.pending) this.put(id, tile);
      this.pending = [];
      any = true;
    }
    return any;
  }
  flush() {                                    // everything received, shown now
    for (const f of this.frames) for (const [id, tile] of f.tiles) this.put(id, tile);
    for (const [id, tile] of this.pending) this.put(id, tile);
    this.frames = [];
    this.pending = [];
  }
  put(id, tile) {
    const x0 = (id % COLS) * T, y0 = Math.floor(id / COLS) * T;
    for (let p = 0; p < T * T; p++) this.pix(x0, y0, p, tile[p]);
    this.dirty = true;
  }
  pix(x0, y0, p, c) {
    const o = (y0 + (p >> 3)) * W + x0 + (p & 7), q = o * 4, r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    this.px[o] = c;
    this.rgba[q] = (r << 3) | (r >> 2);
    this.rgba[q + 1] = (g << 2) | (g >> 4);
    this.rgba[q + 2] = (b << 3) | (b >> 2);
  }
  // FNV-1a over the pixels, high byte first (the host's !shot prints the same of the real screen)
  hash() {
    let h = 0x811c9dc5;
    for (let i = 0; i < this.px.length; i++) {
      h = Math.imul(h ^ (this.px[i] >> 8), 16777619) >>> 0;
      h = Math.imul(h ^ (this.px[i] & 255), 16777619) >>> 0;
    }
    return h >>> 0;
  }
}
