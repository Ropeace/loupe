/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the Library's link over USB MIDI SysEx (remote.c has the protocol) */
#ifndef LOUPE_REMOTE_H
#define LOUPE_REMOTE_H
#include <stdint.h>

#define RM_VERSION 1
enum { RM_INFO = 1, RM_READ, RM_CHUNK_CMD, RM_WRITE, RM_DATA, RM_COMMIT, RM_LOAD, RM_SCREEN };
#define RM_SCREEN_RAW 150        /* the tile bytes a screen frame carries at most: packed, F0 .. F7, it is 179 bytes, */
#define RM_SCREEN_FRAME 180      /* 60 USB-MIDI packets (the firmware queues 64) */

/* a received SysEx frame (the bytes between F0 and F7); a reply, if it is ours, through send (also without F0/F7) */
void remote_frame(const uint8_t *p, int n, void (*send)(const uint8_t *msg, int n));
int remote_pack7(const uint8_t *in, int n, uint8_t *out);           /* 8 bytes out for each 7 in */
int remote_unpack7(const uint8_t *in, int n, uint8_t *out, int max); /* -1: more than max */
int remote_screen_frame(uint8_t *out);   /* the screen mirror's next frame (no F0/F7), 0 if none waits */

/* a track's loop to the laptop: started by a button, sent in frames (7D 4C 50 4B, then packed: track, flags
 * (1 first, 2 last), length in ticks, then 5 bytes a note event: tick, on, note, velocity) */
void remote_track_start(int trk);
int remote_track_frame(uint8_t *out);    /* the next frame (no F0/F7), 0 if none waits */

#endif
