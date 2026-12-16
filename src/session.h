/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: sessions in the platform's save slots (session.c). Control context. */
#ifndef LOUPE_SESSION_H
#define LOUPE_SESSION_H
#include <stdint.h>

typedef struct {
    uint8_t used;                /* the slot holds a session Loupe can read */
    uint8_t loops;               /* tracks with a loop */
    uint16_t bpm10;
} slot_info_t;

int session_save(int slot);                     /* 1 saved */
int session_load(int slot);                     /* 1 loaded; 0: unreadable, nothing changed. Only with the audio
                                                 * held (app.c) */
void session_info(int slot, slot_info_t *out);  /* reads the slot's header */
int session_size_bound(void);                   /* (17 Dec) the most bytes session_save could write now */
int session_erase(int slot);
int session_check_mem(const uint8_t *b, int n);  /* (the Library) a session in memory: its length if whole, else 0 */
int session_load_mem(const uint8_t *b, int n);   /* (16 Dec, the setups) a session in memory made the session, as
                                                 * session_load: 1 loaded; 0 unreadable, nothing changed */

/* the user patch bank (the slot LP_PATCH_SLOT, 5 Dec): sounds of the VA or the DX7 keys built on the keyboard, kept
 * across sessions. Each: its engine, the preset it was built on (the DX7's patch under its macros), an 8-letter name and
 * its parameters. UPATCH is the bank as loaded; upatch_save writes it whole */
#define UP_N 32
#define UP_NAME 8
#define UP_NPARAM 32
typedef struct {
    uint8_t used, eng, base;
    char name[UP_NAME + 1];
    uint8_t p[UP_NPARAM];
} upatch_t;
extern upatch_t UPATCH[UP_N];
int upatch_load(void);                          /* 1: read (an empty bank: 0, UPATCH all unused) */
int upatch_save(void);                          /* 1 written */
int upatch_check_mem(const uint8_t *b, int n);  /* (the Library) a bank in memory: its length if whole, else 0 */

/* the device's own settings (not a session's): the slot LP_SETTINGS_SLOT */
typedef struct {
    uint8_t theme, met_auto, clock_src;   /* (met_auto: unused since 4 Dec, written 0) */
    uint8_t master;              /* the master volume 0..127 (SHIFT + knob 1); 0xFF: none saved yet */
    uint8_t usb_click;           /* the metronome on USB audio too (0: older files) */
    uint8_t vel_keys, vel_pads, vel_fixed, pedal_on;   /* (17 Dec; older files: NORMAL, NORMAL, 100, on) */
} settings_t;
int settings_load(settings_t *out);             /* 1 read (else out is untouched) */
int settings_save(const settings_t *in);

#endif
