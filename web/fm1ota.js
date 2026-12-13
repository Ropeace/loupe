// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
//
// The FM-1 USB-MIDI update protocol over WebMIDI (after tools/fm1_install.py).
// (From Skiff 2.7.2, commit 392c1dfab4d8d2700e0d24f1ef61cc071d2529ab, as firmware/skiff/UPSTREAM.md; Loupe's install
// page uses it. Local changes are marked "Loupe, local change".)
// Step 1: the running firmware (official
// or Felucca) reads parts of the package and stages the update loader. Step 2:
// the loader reads the whole image and writes it. Both steps are "the device
// asks, we answer": cmd 0x30 read requests on the logical image.

import { flashSpan } from "./fm1pkg.js";

const HS_QUERY = [0xF0, 0x00, 0x32, 0x45, 0x00, 0x00, 0x00, 0x40, 0x7F, 0xF7];
const UPGRADE = [0xF0, 0x22, 0x24, 0x35, 0x7F, 0xF7];
const MAXDATA = 512;
// ((Loupe) 13 Dec) the timers from a worker: Chrome holds back a hidden tab's own timers (to once a second, after five
// minutes once a minute), and the write waits 10 ms before each piece it sends: with the page in another tab the
// install crawled, or stood. A dedicated worker's timers are not held back. (No Worker, as in Node: the page's own.)
const timer = (() => {
  let w = null, n = 0;
  const due = new Map();
  try {
    if (typeof Worker !== "undefined" && typeof Blob !== "undefined") {
      w = new Worker(URL.createObjectURL(new Blob(["onmessage = (e) => setTimeout(() => postMessage(e.data[0]), e.data[1]);"],
        { type: "text/javascript" })));
      w.onmessage = (e) => { const f = due.get(e.data); if (f) { due.delete(e.data); f(); } };
    }
  } catch (_) { w = null; }
  return {
    set(fn, ms) {
      if (!w) return setTimeout(fn, ms);
      const id = ++n;
      due.set(id, fn);
      w.postMessage([id, ms]);
      return id;
    },
    clear(id) { if (w) due.delete(id); else clearTimeout(id); },
  };
})();
const sleep = (ms) => new Promise((r) => timer.set(r, ms));
export const IS_OTA = (id) => /^ota-/i.test(id.model);
export const OTA_REV = "loupe 13 Dec c";             // ((Loupe) which installer ran: in the log)
// two models ("ota-" aside) are exactly the same: a package installs only on its own model (the SMK-37 Pro,
// SMK-37 Elite, MKE-P37 and STARRYKEY-37 PLAY builds each on their own model, never an FM-1 and an SMK).
// Hyphens do not count: STARRYKEY-37 PLAY's package identity is "STARRYKEY37 PLAY_nnn", without them (the
// package's marker string keeps 20 characters); the firmware keeps the true name everywhere else
export const sameModel = (a, b) => a.replace(/^ota-/i, "").replace(/-/g, "") === b.replace(/^ota-/i, "").replace(/-/g, "");
// the site's package for a device's model, from [{ product, pkg }], or null (no build for that model)
export const packageFor = (packages, model) => packages.find((p) => sameModel(model, p.product.split("_")[0])) || null;
// a stock SMK-37 Pro / Elite / MKE-P37 / STARRYKEY-37 PLAY older than V016 (identity _011.._015) is updated with
// M-VAVE's tool first: the SMK port's install was verified from V016. FM-1s, Skiff (7xx), other ports (9xx) and
// recovery (000) pass
export const SMK_MODELS = ["SMK-37 Pro", "SMK-37 Elite", "MKE-P37", "STARRYKEY-37 PLAY"];
export const needsStockUpdate = (id) => SMK_MODELS.includes(id.model) && id.version > 0 && id.version < 16;
// (2.0.2, #64) why a running Skiff turned an official FM-1 file away, from where its reads stopped (firmware/src/ota.c
// ota_stage, the counts pinned by tests/ota_test.c): after the header's 2, flash.bin's size (V16's file, a Skiff before
// 2.0.2); within the boot area's 32 after the 3 before them, the head (the unit started on the other version). (2.0.3,
// #64) An SMK-37's head there is not V016's, the only SMK file the page takes: no version to name. The message's key
// (index_pkg.html), or null
export function stockRefusal(product, e) {
  const smk = SMK_MODELS.some((m) => sameModel(m, product.split("_")[0]));
  if (!e || e.code !== "stopped" || (!smk && !/^FM-1_/.test(product))) return null;
  if (e.served === 2 && !smk) return "stockSkiffOld";
  if (e.served >= 4 && e.served <= 35) return smk ? "stockSmkHead" : product === "FM-1_016" ? "stockNeedsV15" : "stockNeedsV16";
  return null;
}

// step 2's percentage, forward only, from the flash.bin bytes served (as tools/fm1_install.py WriteMeter).
// Felucca's and Skiff's loaders read flash.bin twice, upward: a check pass, then the write pass without the
// 16 KiB head, the app's header sector last. M-VAVE's reads it once, downward. The first reads past the head
// tell which; until then it shows 0
export class WriteMeter {
  constructor(image) {
    this.span = flashSpan(image); this.len = image.length;
    this.done = 0; this.total = 0; this.pct = 0; this.seen = [];
  }
  add(addr, n) {
    let p;
    if (!this.span) p = Math.floor((addr + n) * 100 / this.len);     // no file list: how far up the image
    else {
      const { off: lo, size } = this.span;
      if (addr < lo || addr >= lo + size) return this.pct;
      this.done += n;
      const o = addr - lo;
      if (!this.total && o >= 0x4000 && (!this.seen.length || o !== this.seen[this.seen.length - 1])) {
        this.seen.push(o);
        if (this.seen.length > 8) {
          let up = 0;
          for (let i = 1; i < this.seen.length; i++) if (this.seen[i] > this.seen[i - 1]) up++;
          this.total = up * 2 > 8 ? 2 * size - 0x4000 : size;
        }
      }
      p = this.total ? Math.floor(this.done * 100 / this.total) : 0;
    }
    this.pct = Math.max(this.pct, Math.min(99, p));
    return this.pct;
  }
}

// errors carry a code the pages translate: notfound, model, stopped, noloader, lost, noreturn,
// mismatch (detail: the identity the device reports), badreq
function fail(code, msg, detail = "") { const e = new Error(msg); e.code = code; e.detail = detail; return e; }

export function pack7(data) {
  const out = []; let acc = 0, nb = 0;
  for (const b of data) {
    acc |= b << nb; nb += 8;
    while (nb >= 7) { out.push(acc & 0x7F); acc >>>= 7; nb -= 7; }
  }
  if (nb) out.push(acc & 0x7F);
  return out;
}

export function unpack7(s) {
  const out = []; let acc = 0, nb = 0;
  for (const b of s) {
    acc |= (b & 0x7F) << nb; nb += 7;
    while (nb >= 8) { out.push(acc & 0xFF); acc >>>= 8; nb -= 8; }
  }
  return out;
}

function response(addr, data, fl = 0) {
  const len = data.length;
  const body = [0x00, 0x59, 0x30, (len + 8) & 0xFF, ((len + 8) >> 8) & 0xFF, 0, fl,
    addr & 0xFF, (addr >>> 8) & 0xFF, (addr >>> 16) & 0xFF, (addr >>> 24) & 0xFF,
    len & 0xFF, (len >> 8) & 0xFF, 0, ...data];
  let s = 0;
  for (let i = 6; i < body.length; i++) s += body[i];
  body.push(~s & 0xFF);
  return [0xF0, ...pack7(body), 0xF7];
}

function parseRequest(pkt) {
  if (pkt[0] !== 0xF0 || pkt[pkt.length - 1] !== 0xF7) return null;
  const u = unpack7(pkt.slice(1, -1));
  if (u.length !== 15 || u[0] !== 0 || u[1] !== 0x59 || u[2] !== 0x30) return null;
  let s = 0;
  for (let i = 6; i < 14; i++) s += u[i];
  if ((~s & 0xFF) !== u[14]) return null;
  return { fl: u[6], addr: (u[7] | (u[8] << 8) | (u[9] << 16) | (u[10] << 24)) >>> 0, len: u[11] | (u[12] << 8) | (u[13] << 16) };
}

function parseIdentity(pkt) {
  const d = unpack7(pkt.slice(1, -1));
  if (d.length !== 34 || d[0] !== 0 || d[1] !== 0x59 || d[2] !== 0x11) return null;
  const txt = String.fromCharCode(...d.slice(6, 33)).replace(/\0+$/, "");
  const m = /^([^_]+)_(\d+)$/.exec(txt);
  return m ? { text: txt, model: m[1], version: parseInt(m[2], 10) } : null;
}

// one MIDI in/out pair with a SysEx queue
class Link {
  constructor(input, output) {
    this.input = input; this.output = output; this.q = []; this.waiter = null;
    input.onmidimessage = (ev) => {
      if (ev.data[0] !== 0xF0) return;
      this.q.push(Array.from(ev.data));
      if (this.waiter) { const w = this.waiter; this.waiter = null; w(); }
    };
  }
  get lost() { return this.input.state === "disconnected" || this.output.state === "disconnected"; }
  // false when the port is gone (unplugged): WebMIDI throws on a disconnected output
  send(bytes) {
    try { this.output.send(bytes); return true; } catch (_) { return false; }
  }
  drain() { this.q.length = 0; }
  async read(ms) {
    if (!this.q.length) {
      let tm;
      await Promise.race([new Promise((r) => { this.waiter = r; }), new Promise((r) => { tm = timer.set(r, ms); })]);
      timer.clear(tm);
      this.waiter = null;
    }
    return this.q.shift() || null;
  }
  // (Loupe, 13 Dec: the ports closed too. They stayed open, and each wait for the update loader opened every port
  // again each second; on Windows, an open port whose keyboard restarts into update mode (V016's) froze Chrome)
  close() {
    this.input.onmidimessage = null;
    for (const p of [this.input, this.output]) {
      try { const r = p.close && p.close(); if (r && r.catch) r.catch(() => {}); } catch (_) { /* (gone already) */ }
    }
  }
}

async function handshake(link, tries = 3) {
  link.drain();
  for (let t = 0; t < tries; t++) {
    if (!link.send(HS_QUERY)) return null;
    const end = Date.now() + 1000;
    while (Date.now() < end) {
      const p = await link.read(end - Date.now());
      if (!p) break;
      const id = parseIdentity(p);
      if (id) return id;
    }
  }
  return null;
}

export class Updater {
  // opts.resumeWaitMs / opts.resumeMax: a write cut off (cable, power, a loader that resets or stalls) waits that
  // long for the same model's loader to answer again, and is tried that many times in all
  constructor(access, log, opts = {}) {
    this.access = access;
    this.log = log || (() => {});
    this.resumeWaitMs = opts.resumeWaitMs ?? 120000;
    this.resumeMax = opts.resumeMax ?? 5;
    this.loaderWaitMs = opts.loaderWaitMs ?? 60000;   // ((2.2) how long the update loader may take to appear; (Loupe)
                                                      // 60 s: Windows sets up its USB device the first time)
    this.seen = new Set();                            // ((2.2, #83) the MIDI inputs a wait saw: said when nothing came)
  }

  // every in/out pair with the same port name that answers the handshake. (Loupe) skip: a port id not to touch
  // (the running firmware's, until it has gone: see install())
  async find(filter, skip) {
    const outs = [...this.access.outputs.values()];
    for (const input of this.access.inputs.values()) {
      this.seen.add(`${input.name || "?"}${input.state === "disconnected" ? " (disconnected)" : ""}`);
      if (input.state === "disconnected") continue;
      if (skip && input.id === skip) { if (this.verbose) this.log(`  skip "${input.name}" (the old port)`); continue; }
      // never probe other gear ((2.5, #83) "FMini-1 Update": macOS's name for the SMK-37's update loader)
      // (Loupe, local change: "loupe", the name Loupe's USB gives its port)
      if (!/fm-1|fmini|smk|elite|mke-p37|starry|felucca|ota|composite|sinco|usb-midi|loupe/i.test(input.name || "")) continue;
      const output = outs.find((o) => o.name === input.name && o.state !== "disconnected");
      if (!output) continue;
      const v = this.verbose ? (t) => this.log(`  ${t}`) : () => {};   // ((Loupe) each step, for a hang)
      v(`probe "${input.name}" ${input.id.slice(0, 12)} (${input.connection || "?"}): open`);
      try { await input.open(); await output.open(); } catch (e) { v(`open failed: ${e && e.message}`); continue; }
      v("opened: who are you?");
      const link = new Link(input, output);
      const id = await handshake(link, 2);
      v(id ? `answer: ${id.text}` : "no answer");
      if (id && (!filter || filter(id))) return { link, id, name: input.name };
      link.close();
    }
    return null;
  }

  // (Loupe) old: { port, gone }: the running firmware's input port, left alone until the computer says it has
  // gone (a statechange to disconnected, caught by install(); or it shows disconnected, or is no longer listed).
  // Coming from V016, Chrome on Windows froze: the wait probed that port each second while the keyboard restarted
  // into update mode, and a message sent to it then never returned
  async waitFor(filter, ms, old) {
    const end = Date.now() + ms;
    let gone = !old, ports = "";
    this.seen = new Set();
    this.verbose = true;
    try {
    this.stale = false;
    while (Date.now() < end) {
      if (!gone && (old.gone || old.port.state === "disconnected" || !this.access.inputs.has(old.port.id))) {
        gone = true;
        this.log(`the running firmware's port (${old.port.name}) has gone`);
      }
      // ((Loupe) 13 Dec, Marius's logs, Windows, from V016: this Chrome never saw the keyboard restart. It kept
      // "SMK-37 Elite Midi" (input-8) listed, connected, no port ever going or coming, while Windows had update mode
      // there as "Felucca Update" (the same input-8, as a new Chrome showed at once and finished the install with).
      // A message to the stale port froze the tab: wait no longer, say to open Chrome again)
      if (!gone && old.until && Date.now() > old.until) {
        this.log(`the running firmware's port (${old.port.name}) never went: the computer didn't see the restart`);
        this.stale = true;
        return null;
      }
      const now = [...this.access.inputs.values()].map((i) => `${i.name} (${i.state})`).join(", ");
      if (now !== ports) this.log(`MIDI inputs: ${(ports = now) || "none"}`);
      const dev = await this.find(filter, gone ? null : old.port.id);
      if (dev) return dev;
      await sleep(1000);
    }
    return null;
    } finally {
      this.verbose = false;
    }
  }

  // serve read requests until the device asks for one of the finish addresses; stops early
  // when the port disappears (lost: true) instead of waiting out idleMs
  async serve(link, image, finishAddr, idleMs, onProgress) {
    let served = 0, last = Date.now();
    for (;;) {
      const pkt = await link.read(1000);
      if (!pkt) {
        if (link.lost) return { served, finished: false, lost: true };
        if (Date.now() - last > idleMs) return { served, finished: false };
        continue;
      }
      const r = parseRequest(pkt);
      if (!r) continue;
      last = Date.now();
      if (r.addr === 0xE0000000 || r.addr === 0xF0000000) {
        link.send(response(r.addr, [...new TextEncoder().encode("success"), 0]));
        if (r.addr === finishAddr) return { served, finished: true };
        continue;
      }
      if (r.len > MAXDATA || r.addr + r.len > image.length) throw fail("badreq", `bad request ${r.addr.toString(16)}+${r.len}`);
      await sleep(10);
      if (!link.send(response(r.addr, Array.from(image.subarray(r.addr, r.addr + r.len)), r.fl))) {
        return { served, finished: false, lost: true };
      }
      served++;
      if (onProgress) onProgress(served, r.addr, r.len);
    }
  }

  // full install: running firmware -> loader -> new firmware
  async install(image, product, onStep) {
    const step = onStep || (() => {});
    const [model] = product.split("_");   // the package's model first: an FM-1 and an SMK can share a computer
    const dev = await this.find((id) => !IS_OTA(id) && sameModel(id.model, model)) || await this.find((id) => !IS_OTA(id));
    if (!dev) throw fail("notfound", "FM-1 or SMK-37 not found (USB cable, and no other app using it?)");
    if (!sameModel(dev.id.model, model)) { dev.link.close(); throw fail("model", `the device is ${dev.id.text}, the package is for ${product}`); }
    step("start", dev.id.text);
    dev.link.send(UPGRADE);
    await sleep(2000);
    const s1 = await this.serve(dev.link, image, 0xE0000000, 8000, (n) => step("verify", n));
    const old = { port: dev.link.input, gone: false, until: Date.now() + 15000 };
    const onState = (e) => {                            // ((Loupe) the moment it goes, even if it comes back as fast)
      if (e.port && e.port.id === old.port.id && e.port.state === "disconnected") old.gone = true;
    };
    if (this.access.addEventListener) this.access.addEventListener("statechange", onState);
    dev.link.close();                                   // ((Loupe) its ports closed now, before the keyboard restarts)
    let ota;
    try {
      if (!s1.finished) {
        const e = fail(s1.lost ? "lost" : "stopped", `the device ${s1.lost ? "was disconnected" : "stopped"} after ${s1.served} requests: nothing was written`);
        e.served = s1.served;                           // ((2.0.2) where it stopped: stockRefusal)
        throw e;
      }
      step("loader");
      await sleep(5000);                                // ((Loupe) the restart, and Windows finding the new device)
      ota = await this.waitFor((id) => id.model === "ota-" + model, this.loaderWaitMs, old);
    } finally {
      if (this.access.removeEventListener) this.access.removeEventListener("statechange", onState);
    }
    if (!ota && this.stale)                             // ((Loupe) it is in update mode: a new Chrome finds it)
      throw fail("samedevice", "the device is in update mode, but this browser didn't see it restart: close the browser completely, open the page again and finish the install");
    if (!ota) {                                         // ((2.2, #83) what the computer showed meanwhile, for a report)
      const seen = this.seen.size ? ` (MIDI ports seen: ${[...this.seen].join(", ")})` : " (no MIDI ports seen)";
      throw fail("noloader", "the update loader did not appear. Replug the USB cable and press Install again: the device stays in update mode until it is finished." + seen, seen);
    }
    const s2 = await this.writeResuming(ota, image, model, step);
    if (!s2.finished) throw fail(s2.lost ? "lost" : "stopped", `the loader ${s2.lost ? "was disconnected" : "stopped"} after ${s2.served} requests. Replug and press Install again to resume.`);
    step("reboot");
    await sleep(3000);
    const back = await this.waitFor((id) => !IS_OTA(id) && sameModel(id.model, model), 40000);
    if (!back) throw fail("noreturn", "the device did not come back: power-cycle it");
    back.link.close();
    // the identity as reported, the "ota-" aside and the hyphens out (STARRYKEY-37 PLAY): the version is checked too
    if (back.id.text.replace(/^ota-/i, "").replace(/-/g, "") !== product.replace(/^ota-/i, "").replace(/-/g, ""))
      throw fail("mismatch", `installed, but the device reports ${back.id.text}`, back.id.text);
    step("done", back.id.text);
    return back.id.text;
  }

  // step 2 with the loader found by find()/waitFor(); step("write", percent), forward only
  async write(ota, image, step) {
    ota.link.send(UPGRADE);
    await sleep(2000);
    const meter = new WriteMeter(image);
    const s2 = await this.serve(ota.link, image, 0xF0000000, 180000, (n, addr, len) => step("write", meter.add(addr, len)));
    ota.link.close();
    return s2;
  }

  // step 2, resumed after a drop: the update record keeps the device in update mode and the loader writes the
  // app's header last, so writing again once the same model's loader answers is always safe.
  // step("dropped") while it waits, step("resume", try) when it goes on
  async writeResuming(ota, image, model, step) {
    let s = await this.write(ota, image, step);
    for (let t = 2; !s.finished && t <= this.resumeMax; t++) {
      step("dropped");
      const back = await this.waitFor((id) => IS_OTA(id) && sameModel(id.model, model), this.resumeWaitMs);
      if (!back) break;
      step("resume", t);
      s = await this.write(back, image, step);
    }
    return s;
  }

  // resume: the device is already in update mode (loader) -> true when the write finished. product: the
  // package's identity; the loader's model must be exactly the package's (sameModel, as install()): an SMK's
  // loader never gets an FM-1 image nor another model's, and without the identity nothing is written
  async resume(image, onStep, product = "") {
    const model = (product || "").split("_")[0];
    const ota = await this.find(IS_OTA);
    if (!ota) return false;
    if (!product || !sameModel(ota.id.model, model)) {
      ota.link.close();
      throw fail("model", `the device is in the update mode of ${ota.id.text}, the package is for ${product || "an unknown model"}`, ota.id.text);
    }
    const step = onStep || (() => {});
    const result = await this.writeResuming(ota, image, model, step);
    if (!result.finished) return false;
    if (product) {
      step("reboot");
      await sleep(3000);
      const back = await this.waitFor((id) => !IS_OTA(id) && sameModel(id.model, model), 40000);
      if (!back) throw fail("noreturn", "The device did not return after resuming the write.");
      back.link.close();
      if (back.id.text.replace(/^ota-/i, "").replace(/-/g, "") !== product.replace(/^ota-/i, "").replace(/-/g, ""))
        throw fail("mismatch", "The device reports a different firmware after resuming.", back.id.text);
      step("done", back.id.text);
    }
    return true;
  }
}
