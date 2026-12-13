/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the arpeggiator and note repeat. Both take the notes played on a track and play notes of their own on the
 * tempo's grid, which are heard and recorded like played notes (the spec: "Arpeggiator output" and "Note repeat"
 * are recorded into the loop; the loop plays them back as notes, not through the arp again).
 *
 * The arp is per track (ARP: on or off for the selected track, SHIFT + ARP: its page): the keys held make a
 * pattern (MODE: up, down, up and down, as played, random, or the whole chord each step) over 1 .. 4 octaves, one
 * step each RATE, each note GATE long; LATCH keeps it going after the keys are let go (until new keys). Note repeat
 * is global (NOTE REPEAT on or off, SHIFT + NOTE REPEAT: the rate): a drum hit held on a drum track plays again at
 * each step of the rate, its velocity from the pad's pressure while pressed.
 *
 * Steps fall on the grid of the looper's play position (the free-running tempo while stopped), so recorded arp
 * notes line up with the loops. The first step of a new pattern sounds at once when the key comes on a step or up to
 * 1/32 after it, else at the next step; a repeated hit sounds at once, its repeats on the grid from half a step on.
 *
 * Audio context: app.c gives it the notes (arp_note) and runs it each block before the looper (arp_block). The
 * settings are read by the UI. */
#ifndef LOUPE_ARP_H
#define LOUPE_ARP_H
#include "loupe.h"

enum { AM_UP, AM_DOWN, AM_UPDN, AM_PLAYED, AM_RANDOM, AM_CHORD, AM_COUNT };   /* MODE */
enum { AR_4, AR_8, AR_8T, AR_16, AR_16T, AR_32, AR_COUNT };                   /* RATE (and note repeat's) */
enum { AS_ON, AS_MODE, AS_RATE, AS_OCT, AS_GATE, AS_LATCH, AS_COUNT };       /* a track's settings (arp_set) */

typedef struct {
    uint8_t on, mode, rate, oct, gate, latch;   /* oct 1..4, gate 10..100 % */
} arp_set_t;

typedef struct {
    arp_set_t s[LP_NTRK];
    uint8_t rep_on, rep_rate;    /* note repeat */
} arp_t;

extern arp_t ARP;
extern const char *const ARP_MODE_NAME[AM_COUNT];
extern const char *const ARP_RATE_NAME[AR_COUNT];
extern const uint16_t ARP_RATE_TICKS[AR_COUNT];

void arp_init(void);
int arp_note(int trk, int note, int vel, int on);   /* a played note: 1 when the arp or note repeat took it */
void arp_press(int trk, int v);                     /* pressure on the track (note repeat's velocity) */
void arp_block(void);                               /* a block: the steps due */
void arp_set(int trk, int field, int v);            /* AS_*: turning it off stops what it plays */
void arp_repeat(int on, int rate);
void arp_stop(int trk);                             /* everything let go (the track's sound changed) */

/* what they play (app.c): to the sound and into the loop, as a played note */
void arp_out(int trk, int note, int vel, int on);

#endif
