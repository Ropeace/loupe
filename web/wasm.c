/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe in the browser: the core compiled to WebAssembly, run inside an AudioWorklet (web/worklet.js).
 * The same sources as the firmware; this file only exports the API to JavaScript. */
#include "loupe_api.h"
#include "loupe.h"

#define EXPORT(name) __attribute__((export_name(#name)))

static int16_t audio_buf[2048 * 2];
static uint16_t screen[240 * 240];

EXPORT(w_init) void w_init(void) { loupe_init(); }
EXPORT(w_splash) void w_splash(void) { loupe_splash(); }
EXPORT(w_key) void w_key(int i, int vel, int down) { loupe_key(i, vel, down); }
EXPORT(w_pad) void w_pad(int i, int vel, int down) { loupe_pad(i, vel, down); }
EXPORT(w_pad_pressure) void w_pad_pressure(int i, int v) { loupe_pad_pressure(i, v); }
EXPORT(w_button) void w_button(int id, int down) { loupe_button(id, down); }
EXPORT(w_encoder) void w_encoder(int i, int delta) { loupe_encoder(i, delta); }
EXPORT(w_fader) void w_fader(int i, int v) { loupe_fader(i, v); }
EXPORT(w_wheel) void w_wheel(int which, int v) { loupe_wheel(which, v); }
EXPORT(w_pedal) void w_pedal(int down) { loupe_pedal(down); }
EXPORT(w_midi) void w_midi(int st, int d1, int d2)
{
    uint8_t m[3] = {(uint8_t)st, (uint8_t)d1, (uint8_t)d2};
    loupe_midi_in(m, (st & 0xF0) == 0xC0 || (st & 0xF0) == 0xD0 ? 2 : 3);
}
EXPORT(w_rt) void w_rt(int port, int byte) { loupe_midi_rt(port, byte); }
EXPORT(w_control) void w_control(uint32_t ms) { loupe_control(ms); }

/* MIDI out: the bytes waiting go to midi_buf; returns how many */
static uint8_t midi_buf[512];
EXPORT(w_midi_buf) uint8_t *w_midi_buf(void) { return midi_buf; }
EXPORT(w_midi_out) int w_midi_out(void) { return loupe_midi_out(midi_buf, (int)sizeof midi_buf); }
EXPORT(w_led) int w_led(int b) { return loupe_led(b); }
EXPORT(w_pad_rgb) uint32_t w_pad_rgb(int i) { return loupe_pad_rgb(i); }

/* render `frames` (<= 2048, a multiple of 32) and return the interleaved int16 buffer */
EXPORT(w_audio) int16_t *w_audio(int frames)
{
    if (frames > 2048)
        frames = 2048;
    loupe_audio(audio_buf, frames & ~31);
    return audio_buf;
}

/* the whole screen when it needs drawing, else 0 */
EXPORT(w_screen) uint16_t *w_screen(int force)
{
    int y;
    if (!loupe_screen_dirty() && !force)
        return 0;
    for (y = 0; y < 240; y += 16)
        loupe_screen_band(screen + y * 240, y, 16);
    return screen;
}
