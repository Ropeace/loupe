// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Marius Tarceatu (Loupe)
// Loupe emulator: runs the firmware core (loupe.wasm) on the audio thread, as the audio interrupt runs it on the
// keyboard. Inputs arrive as messages from the page; the screen, LEDs and pad colours go back as messages.
class LoupeProcessor extends AudioWorkletProcessor {
  constructor(options) {
    super();
    this.ex = null;
    this.pending = [];
    this.frames = 0;
    this.lastFrame = 0;
    this.lastState = 0;
    this.port.onmessage = (e) => (this.ex ? this.handle(e.data) : this.pending.push(e.data));
    // the 8 session slots and the settings slot: the page keeps them in the browser's storage and hands them over; the core reads and
    // writes them here (loupe_store_*), and each saved slot goes back to the page to keep
    this.slots = (options.processorOptions.slots || []).map((b) => (b ? new Uint8Array(b) : null));
    this.io = null;                                   // { slot, write, pos, chunks }
    const mem = () => new Uint8Array(this.ex.memory.buffer);
    const env = {
      loupe_store_open: (slot, write) => {
        if (slot < 0 || slot > 9) return 0;   // 0..7 sessions, 8 the device settings, 9 the user patch bank
        this.io = { slot, write, pos: 0, chunks: [] };
        return write ? 1 : (this.slots[slot] && this.slots[slot].length ? 1 : 0);
      },
      loupe_store_io: (ptr, n) => {
        const io = this.io;
        if (!io) return 0;
        if (io.write) { io.chunks.push(mem().slice(ptr, ptr + n)); return n; }
        const src = this.slots[io.slot];
        if (!src) return 0;
        const k = Math.max(0, Math.min(n, src.length - io.pos));
        mem().set(src.subarray(io.pos, io.pos + k), ptr);
        io.pos += k;
        return k;
      },
      loupe_store_close: (commit) => {
        const io = this.io;
        this.io = null;
        if (!io || !io.write || !commit) return;
        const len = io.chunks.reduce((a, c) => a + c.length, 0);
        const all = new Uint8Array(len);
        let at = 0;
        for (const c of io.chunks) { all.set(c, at); at += c.length; }
        this.slots[io.slot] = len ? all : null;
        const copy = all.slice();
        this.port.postMessage({ t: 'store', slot: io.slot, bytes: copy }, [copy.buffer]);
      },
    };
    WebAssembly.instantiate(options.processorOptions.wasm, { env }).then(({ instance }) => {
      this.ex = instance.exports;
      this.ex.w_init();
      if (this.ex.w_splash) this.ex.w_splash();           // the start screen, as the keyboard shows it
      for (const m of this.pending) this.handle(m);
      this.pending = [];
      this.port.postMessage({ t: 'ready', sr: sampleRate });
    }).catch((err) => this.port.postMessage({ t: 'error', msg: String(err) }));
  }

  handle(m) {
    const x = this.ex;
    switch (m.t) {
      case 'key': x.w_key(m.i, m.v, m.d); break;
      case 'pad': x.w_pad(m.i, m.v, m.d); break;
      case 'press': x.w_pad_pressure(m.i, m.v); break;
      case 'btn': x.w_button(m.id, m.d); break;
      case 'enc': x.w_encoder(m.i, m.d); break;
      case 'fader': x.w_fader(m.i, m.v); break;
      case 'wheel': x.w_wheel(m.w, m.v); break;
      case 'pedal': x.w_pedal(m.d); break;
      case 'midi': x.w_midi(m.st, m.d1, m.d2); break;
      case 'rt': x.w_rt(m.port || 0, m.b); break;
      case 'redraw': this.lastFrame = -1e9; break;
    }
  }

  process(inputs, outputs) {
    const out = outputs[0];
    const L = out[0], R = out[1] || out[0];
    const x = this.ex;
    if (!x) return true;
    const n = L.length;
    const ptr = x.w_audio(n);
    const pcm = new Int16Array(x.memory.buffer, ptr, n * 2);
    for (let i = 0; i < n; i++) {
      L[i] = pcm[2 * i] / 32768;
      R[i] = pcm[2 * i + 1] / 32768;
    }
    this.frames += n;
    const ms = (this.frames * 1000 / sampleRate) | 0;
    x.w_control(ms);
    const mn = x.w_midi_out();                     // MIDI out (clock, External tracks) to the page
    if (mn > 0) {
      const bytes = new Uint8Array(x.memory.buffer, x.w_midi_buf(), mn).slice();
      this.port.postMessage({ t: 'midiout', bytes }, [bytes.buffer]);
    }
    if (ms - this.lastFrame >= 33) {               // the screen, at most ~30 times a second
      const s = x.w_screen(this.lastFrame < 0 ? 1 : 0);
      this.lastFrame = ms;
      if (s) {
        const px = new Uint16Array(x.memory.buffer, s, 240 * 240).slice();
        this.port.postMessage({ t: 'frame', px }, [px.buffer]);
      }
    }
    if (ms - this.lastState >= 40) {               // LEDs and pads
      this.lastState = ms;
      const leds = new Uint8Array(18), pads = new Uint32Array(16);
      for (let i = 0; i < 18; i++) leds[i] = x.w_led(i);
      for (let i = 0; i < 16; i++) pads[i] = x.w_pad_rgb(i);
      this.port.postMessage({ t: 'state', leds, pads });
    }
    return true;
  }
}
registerProcessor('loupe', LoupeProcessor);
