/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: shared constants. */
#ifndef LOUPE_H
#define LOUPE_H
#include <stdint.h>

#define LP_SR 44100              /* sample rate (Felucca-Engines' design rate) */
#define LP_BLOCK 32              /* samples a control block (the engines' CTL) */
#define LP_PPQN 480              /* looper ticks a quarter note: 1/16 = 120, 1/16T = 80, MIDI clock = 20 */
#define LP_BEAT LP_PPQN
#define LP_BAR (4 * LP_PPQN)     /* 4/4 */
#define LP_MAXBARS 16           /* (5 Dec: was 8; ticks are 16-bit: 16 bars = 30720) */
#define LP_MAXLEN (LP_MAXBARS * LP_BAR)
#define LP_NTRK 8
#define LP_MAXEV 1024            /* events a track */

/* the firmware (firmware/) puts the big zero-initialised buffers in the chip's large RAM region (app.ld's POOL: the
 * looper's tracks, the delay line, the engines' state); elsewhere nothing */
#ifdef LOUPE_FIRMWARE
#define LP_BIG __attribute__((section(".pool")))
#else
#define LP_BIG
#endif

#define LP_BPM_MIN 40
#define LP_BPM_MAX 300
#define LP_SLOTS 8               /* session save slots */
#define LP_SETTINGS_SLOT 8       /* the platform's slot for the device settings */
#define LP_PATCH_SLOT 9          /* the platform's slot for the user patch bank (one 4 KiB sector, 5 Dec) */
#define LP_AUTO_SLOT 10          /* (17 Dec) the last jam, kept by itself when the loops stop: a session of at most */
#define LP_AUTO_LEN 16384        /* LP_AUTO_LEN bytes (the 16 KiB left after the patch bank) */

enum { LP_PORT_USB, LP_PORT_TRS, LP_PORT_BT };   /* MIDI ports */

/* MIDI out (midi.c): queued from the audio context, taken by the platform (loupe_midi_out) */
void midi_send(int status, int d1, int d2);       /* a short message: 1, 2 or 3 bytes by its status */

/* SMK-37 buttons, in the hardware's order (Skiff hal/smk_input.h, confirmed on a unit). Button 0 is printed
 * KNOB BANK on the Pro; Loupe uses it as PAD BANK. */
enum {
    BTN_PADBANK, BTN_FADERBANK, BTN_LEFT, BTN_RIGHT, BTN_OCTDN, BTN_OCTUP, BTN_ARP, BTN_REPEAT, BTN_SCALE,
    BTN_CHORD, BTN_GLOBE, BTN_BT, BTN_PATCH, BTN_PARA, BTN_FX, BTN_SEQ, BTN_PLAY, BTN_REC, BTN_COUNT
};

#define LP_NKEYS 37
#define LP_KEY_LOW 48            /* C3 at octave 0 */
#define LP_NPADS 16
#define LP_NENC 8
#define LP_NFADERS 4

static inline int32_t lp_clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

void *lp_memset(void *d, int c, uint32_t n);
void *lp_memcpy(void *d, const void *s, uint32_t n);

#endif
