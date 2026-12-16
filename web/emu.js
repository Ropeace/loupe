// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Marius Tarceatu (Loupe)
// Loupe emulator: the SMK-37 panel in the page. Every control sends its event to the worklet, which runs the
// firmware core; the screen, LEDs and pad colours come back from it.
'use strict';

// buttons, in the firmware's order (src/loupe.h BTN_*): printed name, what Loupe does with it
const BUTTONS = [
  ['PAD BANK', 'pads: loops / scenes / play'], ['FADER BANK', 'faders 1-4 / 5-8'], ['◀', 'track / page'], ['▶', 'track / page'],
  ['OCT −', 'octave · both: reset'], ['OCT +', 'octave · ⇧transpose'], ['ARP', 'arp · ⇧settings'],
  ['NOTE REPEAT', 'repeat · ⇧rate'], ['SCALE', 'undo · ⇧redo'],
  ['CHORD', 'metronome · ⇧tap'], ['GLOBE', 'global'], ['BT', 'shift'], ['PATCH', 'presets · ⇧engine'],
  ['PARA', 'sound pages · ⇧copy'], ['FX', 'effects · ⇧bypass'], ['SEQ', 'loop page · ⇧clear'], ['SEQ ▶', 'play / stop · ⇧at bar end'],
  ['SEQ ●', 'record / close · ⇧ovr/rpl'],
];
const LEFT = [0, 1, 2, 3, 4, 5];   // as on the panel: PAD BANK, FADER BANK on top; the arrows; OCT - / + below
const RIGHT = [6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17];
const BTN_PLAY = 16, BTN_REC = 17, BTN_BT = 11, BTN_CHORD = 9, BTN_OCTDN = 4, BTN_OCTUP = 5;

let node = null, ctx = null;
const send = (m) => { if (node) node.port.postMessage(m); };
const $ = (id) => document.getElementById(id);

// ------------------------------------------------------------------ buttons
const btnEls = [];
function makeButton(id, parent) {
  const [name, what] = BUTTONS[id];
  const el = document.createElement('div');
  el.className = 'hbtn';
  el.dataset.learn = `btn:${id}`;
  el.innerHTML = `<div class="cap">${name}</div><div class="led"></div><div class="what">${what}</div>`;
  const cap = el.querySelector('.cap');
  const down = (e) => { e.preventDefault(); cap.setPointerCapture?.(e.pointerId); el.classList.add('down'); send({ t: 'btn', id, d: 1 }); };
  const up = () => { if (!el.classList.contains('down')) return; el.classList.remove('down'); send({ t: 'btn', id, d: 0 }); };
  cap.addEventListener('pointerdown', down);
  cap.addEventListener('pointerup', up);
  cap.addEventListener('pointercancel', up);
  parent.appendChild(el);
  btnEls[id] = el;
}
LEFT.forEach((id) => makeButton(id, $('left-buttons')));
RIGHT.forEach((id) => makeButton(id, $('right-buttons')));

// -------------------------------------------------------------------- knobs
const knobAngle = new Array(8).fill(0);
const knobTurn = [];
for (let i = 0; i < 8; i++) {
  const k = document.createElement('div');
  k.className = 'knob';
  k.dataset.learn = `knob:${i}`;
  k.innerHTML = `<div class="dial"></div><span>K${i + 1}</span>`;
  const dial = k.querySelector('.dial');
  let lastY = 0, acc = 0, dragging = false;
  const turn = (d) => {
    if (!d) return;
    knobAngle[i] = (knobAngle[i] + d * 12) % 360;
    dial.style.transform = `rotate(${knobAngle[i]}deg)`;
    send({ t: 'enc', i, d });
  };
  knobTurn[i] = turn;
  k.addEventListener('pointerdown', (e) => { dragging = true; lastY = e.clientY; acc = 0; k.setPointerCapture(e.pointerId); e.preventDefault(); });
  k.addEventListener('pointermove', (e) => {
    if (!dragging) return;
    acc += lastY - e.clientY;
    lastY = e.clientY;
    const steps = Math.trunc(acc / 6);
    if (steps) { acc -= steps * 6; turn(steps); }
  });
  const end = () => { dragging = false; };
  k.addEventListener('pointerup', end);
  k.addEventListener('pointercancel', end);
  k.addEventListener('wheel', (e) => { e.preventDefault(); turn(e.deltaY < 0 ? 1 : -1); }, { passive: false });
  $('knobs').appendChild(k);
}

// --------------------------------------------------------------------- pads
const padEls = [];
for (let i = 0; i < 16; i++) {
  const p = document.createElement('div');
  p.className = 'pad';
  p.dataset.learn = `pad:${i}`;
  p.setAttribute('aria-label', `Pad ${i + 1}`);
  const down = (e) => {
    e.preventDefault();
    p.setPointerCapture?.(e.pointerId);
    p.classList.add('down');
    const r = p.getBoundingClientRect();
    const v = Math.max(30, Math.min(127, Math.round(127 - ((e.clientY - r.top) / r.height) * 70)));
    send({ t: 'pad', i, v, d: 1 });
  };
  const up = () => { if (!p.classList.contains('down')) return; p.classList.remove('down'); send({ t: 'pad', i, v: 0, d: 0 }); };
  p.addEventListener('pointerdown', down);
  p.addEventListener('pointerup', up);
  p.addEventListener('pointercancel', up);
  p.addEventListener('pointermove', (e) => { if (p.classList.contains('down') && e.pressure > 0 && e.pointerType === 'pen') send({ t: 'press', i, v: Math.round(e.pressure * 127) }); });
  $('pads').appendChild(p);
  padEls.push(p);
}

// ------------------------------------------------------------------- faders
const faderInputs = [];
for (let i = 0; i < 4; i++) {
  const f = document.createElement('label');
  f.className = 'fader';
  f.dataset.learn = `fader:${i}`;
  f.innerHTML = `<input type="range" min="0" max="127" value="100" aria-label="Fader ${i + 1}"><span>F${i + 1}</span>`;
  faderInputs[i] = f.querySelector('input');
  faderInputs[i].addEventListener('input', (e) => send({ t: 'fader', i, v: +e.target.value }));
  $('faders').appendChild(f);
}

// ------------------------------------------------------------------- wheels
const pitch = $('pitch');
pitch.addEventListener('input', () => send({ t: 'wheel', w: 0, v: +pitch.value }));
const springBack = () => {
  const step = () => {
    const v = +pitch.value, d = 8192 - v;
    if (Math.abs(d) < 200) { pitch.value = 8192; send({ t: 'wheel', w: 0, v: 8192 }); return; }
    pitch.value = v + d * 0.35;
    send({ t: 'wheel', w: 0, v: +pitch.value });
    requestAnimationFrame(step);
  };
  requestAnimationFrame(step);
};
pitch.addEventListener('pointerup', springBack);
pitch.addEventListener('pointercancel', springBack);
$('mod').addEventListener('input', (e) => send({ t: 'wheel', w: 1, v: +e.target.value }));

// --------------------------------------------------------------------- keys
const keyEls = [];
(function buildKeys() {
  const bed = $('keys');
  const isBlack = (n) => [1, 3, 6, 8, 10].includes(n % 12);
  const whites = [];
  for (let i = 0; i < 37; i++) if (!isBlack(i)) whites.push(i);
  const W = (1180 - 52 - 12) / whites.length;
  let wi = 0;
  const pointerKeys = new Map();
  for (let i = 0; i < 37; i++) {
    const el = document.createElement('div');
    const black = isBlack(i);
    el.className = 'key ' + (black ? 'black' : 'white');
    if (black) {
      el.style.left = `${6 + wi * W - W * 0.32}px`;
      el.style.width = `${W * 0.64}px`;
    } else {
      el.style.left = `${6 + wi * W}px`;
      el.style.width = `${W - 2}px`;
      if (i % 12 === 0) el.innerHTML = `<span class="lbl">C${3 + i / 12}</span>`;
      wi++;
    }
    el.dataset.i = i;
    bed.appendChild(el);
    keyEls[i] = el;
  }
  const velAt = (el, y) => { const r = el.getBoundingClientRect(); return Math.max(20, Math.min(127, Math.round(35 + ((y - r.top) / r.height) * 92))); };
  const press = (pid, el, y) => {
    const i = +el.dataset.i;
    const prev = pointerKeys.get(pid);
    if (prev === i) return;
    if (prev !== undefined) keyUp(prev);
    pointerKeys.set(pid, i);
    keyDown(i, velAt(el, y));
  };
  bed.addEventListener('pointerdown', (e) => {
    const el = e.target.closest('.key');
    if (!el) return;
    e.preventDefault();
    bed.setPointerCapture(e.pointerId);
    press(e.pointerId, el, e.clientY);
  });
  bed.addEventListener('pointermove', (e) => {
    if (!pointerKeys.has(e.pointerId)) return;
    const el = document.elementFromPoint(e.clientX, e.clientY)?.closest?.('.key');
    if (el) press(e.pointerId, el, e.clientY);
  });
  const release = (e) => {
    const i = pointerKeys.get(e.pointerId);
    if (i !== undefined) keyUp(i);
    pointerKeys.delete(e.pointerId);
  };
  bed.addEventListener('pointerup', release);
  bed.addEventListener('pointercancel', release);
})();
const keysDown = new Set();
function keyDown(i, v) { if (keysDown.has(i)) return; keysDown.add(i); keyEls[i]?.classList.add('down'); send({ t: 'key', i, v, d: 1 }); }
function keyUp(i) { if (!keysDown.has(i)) return; keysDown.delete(i); keyEls[i]?.classList.remove('down'); send({ t: 'key', i, v: 0, d: 0 }); }

// -------------------------------------------------------- computer keyboard
const NOTE_KEYS = { a: 0, w: 1, s: 2, e: 3, d: 4, f: 5, t: 6, g: 7, y: 8, h: 9, u: 10, j: 11, k: 12, o: 13, l: 14, p: 15, ';': 16, "'": 17 };
const BASE = 12;   // the A key plays the keybed's middle C (C4 at octave 0)
const pressBtn = (id, d) => { btnEls[id]?.classList.toggle('down', !!d); send({ t: 'btn', id, d }); };
window.addEventListener('keydown', (e) => {
  if (e.target.tagName === 'INPUT' && e.target.type !== 'range') return;
  if (e.repeat || e.metaKey || e.ctrlKey || e.altKey) return;
  const k = e.key.toLowerCase();
  if (k in NOTE_KEYS) { keyDown(BASE + NOTE_KEYS[k], 100); e.preventDefault(); return; }
  if (e.key === 'Shift') { pressBtn(BTN_BT, 1); return; }
  if (e.key === 'Tab') { send({ t: 'pedal', d: 1 }); e.preventDefault(); return; }   // (17 Dec) the sustain pedal
  if (k === ' ') { pressBtn(BTN_PLAY, 1); e.preventDefault(); return; }
  if (k === 'r') { pressBtn(BTN_REC, 1); return; }
  if (k === 'm') { pressBtn(BTN_CHORD, 1); return; }
  if (k === 'z') { pressBtn(BTN_OCTDN, 1); return; }
  if (k === 'x') { pressBtn(BTN_OCTUP, 1); return; }
  if (k >= '1' && k <= '8') { send({ t: 'pad', i: +k - 1, v: 100, d: 1 }); padEls[+k - 1].classList.add('down'); }
});
window.addEventListener('keyup', (e) => {
  const k = e.key.toLowerCase();
  if (k in NOTE_KEYS) { keyUp(BASE + NOTE_KEYS[k]); return; }
  if (e.key === 'Shift') { pressBtn(BTN_BT, 0); return; }
  if (e.key === 'Tab') { send({ t: 'pedal', d: 0 }); e.preventDefault(); return; }
  if (k === ' ') { pressBtn(BTN_PLAY, 0); return; }
  if (k === 'r') { pressBtn(BTN_REC, 0); return; }
  if (k === 'm') { pressBtn(BTN_CHORD, 0); return; }
  if (k === 'z') { pressBtn(BTN_OCTDN, 0); return; }
  if (k === 'x') { pressBtn(BTN_OCTUP, 0); return; }
  if (k >= '1' && k <= '8') { send({ t: 'pad', i: +k - 1, v: 0, d: 0 }); padEls[+k - 1].classList.remove('down'); }
});
window.addEventListener('blur', () => { [...keysDown].forEach(keyUp); pressBtn(BTN_BT, 0); });

// ------------------------------------------------------------------- screen
const canvas = $('screen');
const g = canvas.getContext('2d');
const img = g.createImageData(240, 240);
function drawFrame(px) {
  const d = img.data;
  for (let i = 0, j = 0; i < px.length; i++, j += 4) {
    const c = px[i];
    d[j] = ((c >> 11) & 31) * 255 / 31;
    d[j + 1] = ((c >> 5) & 63) * 255 / 63;
    d[j + 2] = (c & 31) * 255 / 31;
    d[j + 3] = 255;
  }
  g.putImageData(img, 0, 0);
}
function applyState(leds, pads) {
  for (let i = 0; i < 18; i++) {
    const led = btnEls[i]?.querySelector('.led');
    if (!led) continue;
    led.classList.toggle('on', !!leds[i]);
    led.classList.toggle('green', i === BTN_PLAY);
    led.classList.toggle('red', i === BTN_REC);
  }
  for (let i = 0; i < 16; i++) {
    const c = pads[i];
    padEls[i].style.background = c ? `rgb(${(c >> 16) & 255},${(c >> 8) & 255},${c & 255})` : '#26272d';
    padEls[i].style.boxShadow = c ? `0 0 14px rgba(${(c >> 16) & 255},${(c >> 8) & 255},${c & 255},.35)` : 'none';
  }
}

// --------------------------------------------------------------------- MIDI
// Any keyboard: notes play the selected track (channel 10 notes 36..51 can be the pads), pitch bend, CC 1 and
// pressure work as is. Everything else can be linked with MIDI Learn: click a control here, then move or press the
// one on the keyboard. The links are kept in this browser.
const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
const noteName = (n) => NOTE_NAMES[n % 12] + (Math.floor(n / 12) - 1);
let links = {};
try { links = JSON.parse(localStorage.getItem('loupe-midi-links') || '{}') || {}; } catch (e) { links = {}; }
const saveLinks = () => { try { localStorage.setItem('loupe-midi-links', JSON.stringify(links)); } catch (e) { /* private mode */ } };
let learning = false, learnTarget = null, lastLinked = null;
const ccState = {};

function setLearning(on) {
  learning = on;
  learnTarget = null;
  lastLinked = null;
  $('learn-btn').classList.toggle('on', on);
  $('learn-btn').textContent = on ? 'Done learning' : 'MIDI Learn';
  $('device').classList.toggle('learning', on);
  document.querySelectorAll('[data-learn].target').forEach((el) => el.classList.remove('target'));
  $('learn-status').textContent = on ? 'Click a control here (knob, fader, pad, button or wheel).'
    : `Learn: click a control here, then move or press the same control on your keyboard. ${Object.keys(links).length} linked.`;
}
$('learn-btn').addEventListener('click', () => setLearning(!learning));
$('unlearn-btn').addEventListener('click', () => { links = {}; saveLinks(); setLearning(false); });
$('copy-log-btn').addEventListener('click', async () => {
  const text = logLines.slice().reverse().join('\n');      // oldest first, as played
  try { await navigator.clipboard.writeText(text); $('copy-log-btn').textContent = 'Copied'; }
  catch (e) { $('copy-log-btn').textContent = 'Select the text below and copy it'; }
  setTimeout(() => { $('copy-log-btn').textContent = 'Copy messages'; }, 2000);
});
for (const type of ['pointerdown', 'mousedown', 'click', 'touchstart']) {
  $('device').addEventListener(type, (e) => {
    if (!learning) return;
    const el = e.target.closest('[data-learn]');
    e.preventDefault();
    e.stopPropagation();
    if (!el || type !== 'pointerdown') return;
    document.querySelectorAll('[data-learn].target').forEach((x) => x.classList.remove('target'));
    el.classList.add('target');
    learnTarget = el.dataset.learn;
    $('learn-status').textContent = `Now move or press the control on your keyboard for ${targetName(learnTarget)}.`;
  }, { capture: true, passive: false });
}

function targetName(t) {               // 'knob:0' -> 'K1', 'btn:16' -> 'SEQ ▶' ...
  const [kind, n] = t.split(':');
  const i = +n;
  return kind === 'knob' ? `K${i + 1}` : kind === 'fader' ? `F${i + 1}` : kind === 'pad' ? `pad ${i + 1}`
    : kind === 'btn' ? BUTTONS[i][0] : kind === 'wheel' ? (i ? 'mod wheel' : 'pitch wheel') : t;
}

const keyOf = (type, ch, d1) => (type === 0xb0 ? `cc:${ch}:${d1}` : (type === 0x90 || type === 0x80) ? `note:${ch}:${d1}` : null);

function knobDelta(key, v) {            // absolute (0..127) or relative (1/127 or 65/63) encoders
  let s = ccState[key];
  if (!s) {
    s = ccState[key] = { last: v, mode: (v === 1 || v === 127) ? '2c' : (v === 63 || v === 65) ? '64' : 'abs' };
    if (s.mode === 'abs') return 0;
  } else if (s.mode === 'abs' && v === s.last && (v === 1 || v === 127)) {
    s.mode = '2c';
  }
  let d;
  if (s.mode === '2c') d = v < 64 ? v : v - 128;
  else if (s.mode === '64') d = v - 64;
  else { d = v - s.last; if (!d && (v === 0 || v === 127)) d = v ? 1 : -1; }
  s.last = v;
  return Math.max(-8, Math.min(8, d));
}

function act(target, key, type, v) {
  const [kind, n] = target.split(':');
  const i = +n;
  const on = type === 0x80 ? false : v > 0;
  switch (kind) {
    case 'knob': if (type === 0xb0) { const d = knobDelta(key, v); if (d) knobTurn[i](d); } break;
    case 'fader': if (type === 0xb0) { faderInputs[i].value = v; send({ t: 'fader', i, v }); } break;
    case 'btn': btnEls[i]?.classList.toggle('down', on); send({ t: 'btn', id: i, d: on ? 1 : 0 }); break;
    case 'pad': padEls[i].classList.toggle('down', on); send({ t: 'pad', i, v: on ? Math.max(1, v) : 0, d: on ? 1 : 0 }); break;
    case 'wheel': if (type === 0xb0) send({ t: 'wheel', w: i, v: i === 0 ? v * 129 : v }); break;
  }
}

const logLines = [];
function log(text) {
  logLines.unshift(text);
  if (logLines.length > 300) logLines.pop();
  $('midi-log').textContent = logLines.join('\n');
}
function describe(st, d1, d2) {
  const type = st & 0xf0, ch = (st & 0x0f) + 1;
  const c = `ch${String(ch).padEnd(2)} `;
  switch (type) {
    case 0x90: return d2 ? `${c}note on   ${noteName(d1).padEnd(4)} (${d1}) vel ${d2}` : `${c}note off  ${noteName(d1).padEnd(4)} (${d1})`;
    case 0x80: return `${c}note off  ${noteName(d1).padEnd(4)} (${d1})`;
    case 0xb0: return `${c}CC ${String(d1).padEnd(3)} = ${d2}`;
    case 0xe0: return `${c}pitch bend ${(d1 | d2 << 7) - 8192}`;
    case 0xd0: return `${c}pressure ${d1}`;
    case 0xa0: return `${c}poly pressure ${noteName(d1)} ${d2}`;
    case 0xc0: return `${c}program ${d1}`;
    default: return `${st.toString(16)} ${d1} ${d2}`;
  }
}

// MIDI out: Loupe's clock and External tracks, to the output picked in the panel (remembered)
let midiOut = null, midiAccess = null;
function pickOutput() {
  const id = $('midi-out').value;
  midiOut = id && midiAccess ? midiAccess.outputs.get(id) || null : null;
  try { localStorage.setItem('loupe-midi-out', id); } catch (e) { /* private mode */ }
}
function listOutputs() {
  const sel = $('midi-out'), keep = sel.value || localStorage.getItem('loupe-midi-out') || '';
  sel.innerHTML = '<option value="">(none)</option>';
  midiAccess.outputs.forEach((o) => {
    const opt = document.createElement('option');
    opt.value = o.id;
    opt.textContent = o.name;
    sel.appendChild(opt);
  });
  sel.value = [...sel.options].some((o) => o.value === keep) ? keep : '';
  pickOutput();
}
$('midi-out').addEventListener('change', pickOutput);
function sendOut(bytes) {
  if (!midiOut) return;
  try { midiOut.send(bytes); } catch (e) { /* the device went away */ }
}

$('midi-btn').addEventListener('click', async () => {
  const status = $('midi-status');
  if (!navigator.requestMIDIAccess) { status.textContent = 'This browser has no Web MIDI (use Chrome or Edge).'; return; }
  try {
    const access = await navigator.requestMIDIAccess({ sysex: false });
    midiAccess = access;
    const hook = () => {
      const names = [];
      access.inputs.forEach((input) => { input.onmidimessage = onMidi; names.push(input.name); });
      status.textContent = names.length ? 'Listening to: ' + names.join(', ') : 'No MIDI inputs found.';
      listOutputs();
    };
    access.onstatechange = hook;
    hook();
    $('midi-panel').classList.remove('hidden');
    setLearning(false);
    fit();
  } catch (err) {
    status.textContent = 'MIDI was not allowed: ' + err.message;
  }
});

function onMidi(e) {
  const [st, d1 = 0, d2 = 0] = e.data;
  if (st === 0xf8 || st === 0xfa || st === 0xfb || st === 0xfc) {   // clock, start, continue, stop: as USB
    send({ t: 'rt', port: 0, b: st });
    return;
  }
  if (st >= 0xf0) return;                      // active sensing, SysEx
  const type = st & 0xf0, ch = st & 0x0f;
  const key = keyOf(type, ch, d1);
  const isRelease = type === 0x80 || (type === 0x90 && d2 === 0);
  let note = '';
  if (learning && key === lastLinked) return;  // the control just linked, still moving or being released
  if (learning && learnTarget && key && !isRelease) {
    for (const k of Object.keys(links)) if (links[k] === learnTarget) delete links[k];
    links[key] = learnTarget;
    saveLinks();
    lastLinked = key;
    note = `  -> linked to ${targetName(learnTarget)}`;
    document.querySelector(`[data-learn="${learnTarget}"]`)?.classList.remove('target');
    // the next control of the same kind is next: press the pads (or turn the knobs) in order
    const [kind, n] = learnTarget.split(':');
    const count = { pad: 16, knob: 8, fader: 4 }[kind] || 0;
    const next = +n + 1 < count ? `${kind}:${+n + 1}` : null;
    learnTarget = next;
    if (next) {
      document.querySelector(`[data-learn="${next}"]`)?.classList.add('target');
      $('learn-status').textContent = `Linked. Now ${targetName(next)} (or click another control). ${Object.keys(links).length} linked.`;
    } else {
      $('learn-status').textContent = `Linked. Click another control, or press "Done learning". ${Object.keys(links).length} linked.`;
    }
    log(describe(st, d1, d2) + note);
    return;
  }
  if (key && links[key]) {
    act(links[key], key, type, d2);
    log(describe(st, d1, d2) + `  -> ${targetName(links[key])}`);
    return;
  }
  log(describe(st, d1, d2));
  if ($('ch10-pads').checked && ch === 9 && (type === 0x90 || type === 0x80) && d1 >= 36 && d1 < 52) {
    const on = type === 0x90 && d2 > 0;
    send({ t: 'pad', i: d1 - 36, v: d2 || 0, d: on ? 1 : 0 });
    return;
  }
  if (type >= 0x80 && type <= 0xe0) send({ t: 'midi', st, d1, d2 });
}

// --------------------------------------------------------------- sessions
// the 8 save slots and the settings (slot 8: theme, metronome option, clock) live in this browser's storage
// (base64), one key each
function loadSlot(i) {
  try {
    const b64 = localStorage.getItem(`loupe-slot-${i}`);
    if (!b64) return null;
    const bin = atob(b64), u = new Uint8Array(bin.length);
    for (let k = 0; k < bin.length; k++) u[k] = bin.charCodeAt(k);
    return u.buffer;
  } catch (e) { return null; }
}
function saveSlot(i, bytes) {
  try {
    if (!bytes || !bytes.length) { localStorage.removeItem(`loupe-slot-${i}`); return; }
    let bin = '';
    for (let k = 0; k < bytes.length; k += 0x8000) bin += String.fromCharCode.apply(null, bytes.subarray(k, k + 0x8000));
    localStorage.setItem(`loupe-slot-${i}`, btoa(bin));
  } catch (e) {
    $('midi-status').textContent = 'This browser would not keep the session (storage full or private mode).';
  }
}

// ------------------------------------------------------------- start, scale
function fit() {
  const dev = $('device'), stage = $('stage');
  const avail = stage.clientWidth - 24;
  const s = Math.min(1, avail / 1180);
  const x = Math.max(12, (stage.clientWidth - 1180 * s) / 2);
  dev.style.transform = `translateX(${x}px) scale(${s})`;
  stage.style.height = `${dev.offsetHeight * s + 16}px`;
}
window.addEventListener('resize', fit);
fit();

$('start-btn').addEventListener('click', async () => {
  const err = $('start-err');
  try {
    ctx = new AudioContext({ sampleRate: 44100, latencyHint: 'interactive' });
    const v = encodeURIComponent(window.LOUPE_VERSION || 'dev');   // a new version never comes from the cache
    await ctx.audioWorklet.addModule(`worklet.js?v=${v}`);
    const wasm = await (await fetch(`loupe.wasm?v=${v}`)).arrayBuffer();
    const slots = [];
    for (let i = 0; i < 11; i++) slots.push(loadSlot(i));   // (9: the user patch bank; 10: the last jam, 17 Dec)
    node = new AudioWorkletNode(ctx, 'loupe', { numberOfInputs: 0, outputChannelCount: [2], processorOptions: { wasm, slots } });
    node.port.onmessage = (e) => {
      const m = e.data;
      if (m.t === 'frame') drawFrame(m.px);
      else if (m.t === 'midiout') sendOut(m.bytes);
      else if (m.t === 'store') saveSlot(m.slot, m.bytes);
      else if (m.t === 'state') applyState(m.leds, m.pads);
      else if (m.t === 'ready') send({ t: 'redraw' });
      else if (m.t === 'error') err.textContent = m.msg;
    };
    node.connect(ctx.destination);
    await ctx.resume();
    $('start').classList.add('hidden');
  } catch (e) {
    err.textContent = 'Could not start: ' + e.message;
  }
});
