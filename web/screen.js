// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Marius Tarceatu (Loupe)
// The Screen page: the keyboard's screen on this computer, large, to watch, record (with the keyboard's sound) or
// capture with OBS. The keyboard sends the tiles that change (src/mirror.c) over Web MIDI SysEx; web/screen-link.js
// rebuilds the screen from them.
import * as L from './loupe-link.js';
import { ScreenCopy, isScreenFrame, W, H } from './screen-link.js';

const $ = (id) => document.getElementById(id);
let access = null, input = null, output = null, link = null, live = false;
const copy = new ScreenCopy();
const small = document.createElement('canvas');
small.width = W;
small.height = H;
const sctx = small.getContext('2d');
const img = sctx.createImageData(W, H);
const big = $('view');
const bctx = big.getContext('2d');

function say(msg, err) {
  const s = $('status');
  s.textContent = msg;
  s.className = err ? 'err' : 'muted';
}
function stamp() {
  const d = new Date(), p = (n) => String(n).padStart(2, '0');
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())}-${p(d.getHours())}${p(d.getMinutes())}${p(d.getSeconds())}`;
}
function download(blob, name) {
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = name;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 10000);
}

// ---- timers in a worker: they keep time while the tab is in the background (the page's own slow down there) ----
const ticker = new Worker(URL.createObjectURL(new Blob(
  ['const t = {}; onmessage = (e) => { const [k, ms] = e.data; clearInterval(t[k]); if (ms) t[k] = setInterval(() => postMessage(k), ms); };'],
  { type: 'text/javascript' })));
ticker.onmessage = (e) => {
  if (e.data === 'keep') keepAlive();
  else if (e.data === 'frame') paint(true);
  else if (e.data === 'stats') stats();
  else if (e.data === 'present' && copy.present(performance.now(), delay())) schedule();
};

// ---- timing: each frame shown a fixed time after the keyboard drew it, so the picture keeps one delay behind the
// sound (OBS: the keyboard's sound delayed as much, its Sync Offset); or as soon as it comes ----
const STEADY_MS = 250, OBS_EXTRA_MS = 10;        // (the browser and OBS's capture take ~a frame, the sound ~as long)
const delay = () => ($('timing').value === 'steady' && copy.fmt >= 2 ? STEADY_MS : 0);
function timingNote() {
  const n = $('timing-note');
  if (!live) { n.textContent = ''; return; }
  if (copy.fmt < 2) { n.textContent = 'This keyboard runs an older Loupe: the picture comes as fast as it can.'; return; }
  n.innerHTML = delay()
    ? `The picture shows ${STEADY_MS} ms after the keyboard draws it, always. In OBS, give the keyboard's sound a
       <b>Sync Offset</b> of <b>${STEADY_MS + OBS_EXTRA_MS} ms</b> (Advanced Audio Properties) and they line up.`
    : 'The picture shows as soon as it arrives: quickest, but its delay varies (not for recording with OBS).';
}
$('timing').onchange = () => { timingNote(); if (recDelay) recDelay.delayTime.value = delay() / 1000; };

// ---- drawing: the 240 x 240 copy, scaled up with sharp pixels ----
let pending = false, painted = 0;
function schedule() {
  if (pending) return;
  pending = true;
  if (document.hidden) setTimeout(() => paint(false), 0);
  else requestAnimationFrame(() => paint(false));
}
function paint(force) {
  pending = false;
  if (!copy.dirty && !force) return;
  if (copy.dirty) {
    img.data.set(copy.rgba);
    sctx.putImageData(img, 0, 0);
    copy.dirty = false;
    painted++;
  }
  bctx.imageSmoothingEnabled = false;
  bctx.drawImage(small, 0, 0, big.width, big.height);
}
let lastBytes = 0;
function stats() {
  const kb = (copy.bytes - lastBytes) / 1024;
  lastBytes = copy.bytes;
  const r = rec ? `<span class="dot"></span>${clock((performance.now() - recAt) / 1000)} · ` : '';
  const late = copy.shown ? ` · ${Math.round(100 - (100 * copy.late) / copy.shown)}% on time` : '';
  $('live').innerHTML = live ? `${r}${painted} updates/s · ${kb.toFixed(1)} KB/s${delay() ? late : ''}` : '';
  painted = 0;
  copy.late = copy.shown = 0;
}
function clock(s) {
  s = Math.floor(s);
  return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')}`;
}

// ---- the connection (as the Library page's) ----
async function connect() {
  if (!navigator.requestMIDIAccess) {
    say('This browser has no Web MIDI. Use Chrome or Edge on a computer.', true);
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
    if (d[0] !== 0xf0) return;
    const f = d.subarray(1, d[d.length - 1] === 0xf7 ? d.length - 1 : d.length);
    if (isScreenFrame(f)) {
      const n = copy.frame(f, performance.now());
      if (copy.held) {
        if (!delay() && copy.present(performance.now(), 0)) schedule();
      } else if (n > 0) {
        schedule();
      }
    } else {
      link.frame(f);
    }
  };
  start();
}
$('in-port').onchange = $('out-port').onchange = () => {
  const i = access.inputs.get($('in-port').value), o = access.outputs.get($('out-port').value);
  if (i && o) attach(i, o);
};
$('connect').onclick = connect;

async function start() {
  try {
    await link.screen(false);                    // (off first: on again sends the whole screen, as this page has none)
    const r = await link.screen(true);
    copy.fmt = r.fmt;
    copy.held = r.fmt >= 2;
    copy.frames = [];
    copy.pending = [];
  } catch (e) {
    live = false;
    $('tools').classList.add('off');
    say(/no screen mirror/.test(e.message)
      ? 'This keyboard runs an older Loupe: install the newest build to use this page.'
      : 'The keyboard did not answer. Is it running Loupe? Pick its ports below if they are wrong.', true);
    return;
  }
  live = true;
  $('tools').classList.remove('off');
  $('connect').textContent = 'Reconnect';
  say('Connected: ' + input.name + '. The keyboard\'s screen shows below.');
  ticker.postMessage(['keep', 3000]);
  ticker.postMessage(['stats', 1000]);
  ticker.postMessage(['present', 8]);
  timingNote();
}
let missed = 0;
async function keepAlive() {                     // the keyboard stops sending 20 s after the last of these
  if (!link || link.pending) return;
  try {
    await link.screen(true);
    if (missed) say('Connected: ' + input.name + '.');
    missed = 0;
  } catch (e) {
    if (++missed >= 2) say('The keyboard stopped answering. Is it still plugged in?', true);
  }
}
window.addEventListener('pagehide', () => {      // (best effort: otherwise it stops by itself after 20 s)
  if (output && live) output.send([0xf0, ...L.HDR, L.CMD.SCREEN, 0, 0, 0xf7]);
});

// ---- size, picture ----
$('size').onchange = () => {
  big.width = big.height = W * Number($('size').value);
  paint(true);
};
$('snap').onclick = () => big.toBlob((b) => download(b, `loupe-screen-${stamp()}.png`), 'image/png');

// ---- the keyboard's sound: the inputs this computer has (names once the browser may use them) ----
async function listSound(ask) {
  if (!navigator.mediaDevices) return;
  if (ask) {
    try {
      const s = await navigator.mediaDevices.getUserMedia({ audio: true });
      s.getTracks().forEach((t) => t.stop());
    } catch (e) {
      say('The browser may not use the sound inputs (allow it in the address bar to record sound).', true);
    }
  }
  const sel = $('sound'), keep = sel.value;
  const devs = (await navigator.mediaDevices.enumerateDevices()).filter((d) => d.kind === 'audioinput');
  const named = devs.some((d) => d.label);
  sel.innerHTML = '';
  sel.add(new Option('No sound', ''));
  if (!named) {
    sel.add(new Option('Find the keyboard…', '?'));
    return;
  }
  for (const d of devs) if (d.deviceId !== 'default' && d.deviceId !== 'communications') sel.add(new Option(d.label, d.deviceId));
  const kb = devs.find((d) => /loupe|smk|m-?vave/i.test(d.label));
  sel.value = keep && keep !== '?' && devs.some((d) => d.deviceId === keep) ? keep : kb ? kb.deviceId : '';
}
$('sound').onchange = () => { if ($('sound').value === '?') listSound(true); };
listSound(false);

// ---- recording: the canvas at 30 frames a second, the sound if picked, into one file saved when it stops ----
let rec = null, recAt = 0, recAudio = null, recCtx = null, recDelay = null;
function pickType(sound) {
  const v = ['video/mp4;codecs=avc1.640028', 'video/mp4;codecs=avc1.42E01F', 'video/mp4;codecs=avc1', 'video/mp4',
    'video/webm;codecs=vp9', 'video/webm;codecs=vp8', 'video/webm'];
  const a = ['video/mp4;codecs=avc1.640028,mp4a.40.2', 'video/mp4;codecs=avc1.42E01F,mp4a.40.2', 'video/mp4;codecs=avc1,mp4a.40.2',
    'video/mp4;codecs=avc1,opus', 'video/mp4', 'video/webm;codecs=vp9,opus', 'video/webm;codecs=vp8,opus', 'video/webm'];
  return (sound ? a : v).find((t) => MediaRecorder.isTypeSupported(t)) || '';
}
async function startRec() {
  if (!window.MediaRecorder || !big.captureStream) {
    say('This browser cannot record a video here. Capture the window with OBS instead.', true);
    return;
  }
  const dev = $('sound').value && $('sound').value !== '?' ? $('sound').value : '';
  const stream = big.captureStream(30);
  if (dev) {
    try {
      recAudio = await navigator.mediaDevices.getUserMedia({ audio: { deviceId: { exact: dev }, echoCancellation: false,
        noiseSuppression: false, autoGainControl: false, channelCount: { ideal: 2 } } });
      // (the sound as late as the picture: through a delay as long as the steady timing's)
      recCtx = new AudioContext({ latencyHint: 'playback' });
      recDelay = recCtx.createDelay(1);
      recDelay.delayTime.value = delay() / 1000;
      const out = recCtx.createMediaStreamDestination();
      out.channelCount = 2;
      recCtx.createMediaStreamSource(recAudio).connect(recDelay).connect(out);
      out.stream.getAudioTracks().forEach((t) => stream.addTrack(t));
    } catch (e) {
      say('The sound input could not be opened (' + e.message + '). Recording without sound.', true);
      recAudio = null;
    }
  }
  const type = pickType(!!recAudio);
  try {
    rec = new MediaRecorder(stream, { mimeType: type, videoBitsPerSecond: 12000000, audioBitsPerSecond: 256000 });
  } catch (e) {
    say('The browser refused to record (' + e.message + ').', true);
    stopAudio();
    return;
  }
  const chunks = [], ext = /mp4/.test(rec.mimeType || type) ? 'mp4' : 'webm', name = `loupe-${stamp()}.${ext}`;
  rec.ondataavailable = (e) => { if (e.data.size) chunks.push(e.data); };
  rec.onstop = () => {
    download(new Blob(chunks, { type: rec.mimeType || type }), name);
    say('Saved ' + name + ' (in your downloads).');
    rec = null;
    stopAudio();
    $('rec').textContent = 'Record';
    $('size').disabled = false;
  };
  rec.start(1000);
  recAt = performance.now();
  ticker.postMessage(['frame', 33]);
  $('rec').textContent = 'Stop';
  $('size').disabled = true;
  say(`Recording ${ext.toUpperCase()}${recAudio ? ' with sound' : ''}. Press Stop to save it.`);
}
function stopAudio() {
  if (recAudio) recAudio.getTracks().forEach((t) => t.stop());
  recAudio = null;
  if (recCtx) recCtx.close();
  recCtx = recDelay = null;
  ticker.postMessage(['frame', 0]);
}
$('rec').onclick = () => {
  if (rec) rec.stop();
  else startRec();
};

paint(true);
