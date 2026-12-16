/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: what a platform (the browser emulator, the SMK-37) calls. Two contexts:
 *   control: the input calls, loupe_control, the screen and LED queries (a main loop);
 *   audio:   loupe_audio (the audio interrupt / worklet), which runs the looper and the synth.
 * The control side reaches the audio side only through a single-producer, single-consumer command queue. */
#ifndef LOUPE_API_H
#define LOUPE_API_H
#include <stdint.h>

void loupe_init(void);
/* what the platform lacks (LP_CAP_*: before or after loupe_init) */
enum { LP_CAP_NO_TRS_IN = 1 };                        /* no TRS MIDI IN (the SMK-37: its jack is MIDI OUT) */
void loupe_set_caps(int caps);
void loupe_set_load(int pct);                         /* the audio's share of the CPU (%), shown on the GLOBE page */
void loupe_set_usb_audio(int khz);                    /* the computer reads the USB audio at 44 / 48 kHz; 0 not */
/* the second core: run(fn, arg) hands it a job (1: taken), wait() returns 0 when it is done (else it is held, one core
 * from then on); the synth renders part of the tracks on it (synth.c split_parts) */
void loupe_second_core(int (*run)(void (*fn)(uint32_t), uint32_t arg), int (*wait)(void));
void loupe_scan_ticks(uint32_t ticks);                /* (the audio interrupt) the key scan's time inside a render */
/* the last crash since power-on (after the restart it caused): its core (0 / 1), vector, PC and return address; the
 * CPU page shows them, to look up in the build's symbols */
void loupe_set_fault(int core, uint32_t vec, uint32_t pc, uint32_t rets);
/* the cores' supply (SYSVDD) in mV, as raised at boot and as the boot loader left it: the CPU page shows it */
void loupe_set_rails(uint32_t mv, uint32_t mv_found);

/* inputs (control context) */
void loupe_key(int index, int velocity, int down);    /* keybed key 0..36 (C3..C6 at octave 0), velocity 1..127 */
void loupe_pad(int index, int velocity, int down);    /* pad 0..15: 0..7 the top row, 8..15 the bottom, left to right */
void loupe_pad_pressure(int index, int value);        /* 0..127 */
void loupe_button(int id, int down);                  /* BTN_* (loupe.h) */
void loupe_encoder(int index, int delta);             /* knob 0..7: steps since the last call, + clockwise; a list
                                                       * moves one a step (the emulator's wheel, a MIDI knob) */
void loupe_knob(int index, int steps);                /* the SMK's knobs: half cycles since the last call, + clockwise;
                                                       * a list moves one a whole cycle turned the same way (2) */
void loupe_fader(int index, int value);               /* fader 0..3: 0..127 */
void loupe_wheel(int which, int value);               /* 0: pitch bend 0..16383 (8192 centre), 1: modulation 0..127 */
void loupe_pedal(int down);                           /* (17 Dec) the sustain pedal: 1 down, 0 up */
int loupe_pedal_relearn(void);                        /* 1 once after the GLOBE page turned the pedal on: the platform
                                                       * takes the pedal's rest (up) again */
void loupe_midi_in(const uint8_t *msg, int len);      /* a complete short MIDI message from outside */
void loupe_midi_rt(int port, int byte);               /* a MIDI real-time byte (clock F8, start FA, continue FB,
                                                       * stop FC) as it arrives; port LP_PORT_* (loupe.h) */

void loupe_control(uint32_t now_ms);                  /* call every few milliseconds */

/* outputs (control context) */
int loupe_screen_dirty(void);                         /* 1 when the screen should be drawn again */
void loupe_screen_band(uint16_t *buf, int y0, int h); /* draw rows y0 .. y0 + h - 1 (RGB565, 240 a row) */
uint32_t loupe_pad_rgb(int index);                    /* 0xRRGGBB */
int loupe_led(int button);                            /* 0 / 1 */

/* audio context: interleaved stereo int16, frames a multiple of 32 */
void loupe_audio(int16_t *lr, int frames);
void loupe_audio_dry(int16_t *lr, int16_t *dry, int frames);   /* and dry: without the metronome (USB audio) */
void loupe_audio_rt(int port, int byte);              /* a real-time byte (as loupe_midi_rt) that came in before the
                                                       * next loupe_audio: the clock followed to the block */

/* a full-screen message drawn instead of everything (update progress, a crash, safe mode); title 0 ends it. Safe
 * before loupe_init and from a fault handler: it reads nothing else */
void loupe_screen_message(const char *title, const char *line);

/* the start screen (about 1.9 s from the next loupe_control on; any key, pad, button or knob ends it, and that
 * press does nothing else). After loupe_init */
void loupe_splash(void);

/* MIDI out (any context, as often as the platform likes): the bytes waiting, whole messages only, up to max.
 * Clock (as master) and the External tracks' notes, CCs, bend and pressure; the platform sends them on every MIDI
 * port it has (USB, TRS, Bluetooth) */
int loupe_midi_out(uint8_t *buf, int max);

/* what the platform provides: storage for 9 slots (flash on the keyboard, the browser's storage in the emulator):
 * 0..7 the sessions, 8 the device's settings (a few bytes). A slot is read or written from its start, in pieces,
 * between open and close; control context */
#ifdef __wasm__
#define LOUPE_IMPORT(name) __attribute__((import_module("env"), import_name(#name)))
#else
#define LOUPE_IMPORT(name)
#endif
LOUPE_IMPORT(loupe_store_open) int loupe_store_open(int slot, int write);   /* read: 1 if the slot holds anything;
                                                                             * write: 1 ok */
LOUPE_IMPORT(loupe_store_io) int loupe_store_io(uint8_t *buf, int n);       /* the next n bytes: written, or read
                                                                             * (returns how many) */
LOUPE_IMPORT(loupe_store_close) void loupe_store_close(int commit);         /* writing: 1 keeps the bytes as the
                                                                             * slot (none: the slot is empty) */

#endif
