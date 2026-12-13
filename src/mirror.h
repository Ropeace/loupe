/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the screen mirror (mirror.c): the keyboard's screen on the computer, for the Screen page (web/screen.html) */
#ifndef LOUPE_MIRROR_H
#define LOUPE_MIRROR_H
#include <stdint.h>

#define MR_W 240                 /* the screen */
#define MR_H 240
#define MR_T 8                   /* a tile: 8 x 8 pixels */
#define MR_COLS (MR_W / MR_T)
#define MR_ROWS (MR_H / MR_T)
#define MR_NTILES (MR_COLS * MR_ROWS)
#define MR_RECMAX (3 + 1 + 2 * MR_T * MR_T)   /* the longest tile record: every pixel a literal */
#define MR_KEEP_MS 20000u        /* on this long after the Screen page's last word */

/* on: everything sent again from the start (the page has nothing yet); fmt: the records the page reads (1, 2: mirror.c) */
void mirror_set(int on, uint32_t now, int fmt);
int mirror_format(void);
int mirror_on(uint32_t now);             /* (off once the page has been quiet for MR_KEEP_MS) */
/* rows y0 .. y0 + h - 1 as drawn (RGB565, 240 a row; y0 and h multiples of MR_T): the tiles that changed are queued */
void mirror_band(const uint16_t *px, int y0, int h);
/* (format 2) a whole screen drawn (every band, top to bottom): its end marked, with the time */
void mirror_frame(uint32_t now);
/* whole tile records, up to max bytes (MR_RECMAX at least): the bytes, 0 if none wait */
int mirror_take(uint8_t *out, int max);
/* tile rows (bit r: rows r * MR_T ..) that changed but found the queue full: draw them again once it has room (0 until
 * then, so a long backlog costs no redraws) */
uint32_t mirror_stale(void);

#endif
