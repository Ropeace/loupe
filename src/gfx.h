/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: band-based drawing. The screen (240 x 240, RGB565) is drawn one horizontal band at a time into a small
 * buffer, so the hardware needs no full frame buffer: the UI draws its whole scene once per band and every
 * primitive clips to the band. Anti-aliased text blends into what is already in the band. */
#ifndef LOUPE_GFX_H
#define LOUPE_GFX_H
#include <stdint.h>

#define SCR_W 240
#define SCR_H 240

typedef struct {
    uint8_t h, ascent, first, last;    /* cell height, baseline, character range */
    const uint8_t *adv;                /* advance (= stored columns) per character */
    const uint32_t *off;               /* byte offset of each glyph in bits */
    const uint8_t *bits;               /* 4-bit alpha, rows packed MSB-first, two pixels a byte */
} font_t;

#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

void gfx_band(uint16_t *buf, int y0, int h);           /* the band being drawn (buf holds SCR_W x h pixels) */
int gfx_band_y0(void);                                 /* its rows: y0 .. y1 - 1 */
int gfx_band_y1(void);
void gfx_fill(int x, int y, int w, int h, uint16_t c);
void gfx_frame(int x, int y, int w, int h, int t, uint16_t c);   /* an outline t pixels thick */
void gfx_round(int x, int y, int w, int h, int r, uint16_t c);   /* a filled rounded rectangle */
void gfx_disc(int cx, int cy, int r, uint16_t c);
void gfx_ring(int cx, int cy, int r, int t, uint16_t c);
void gfx_tri_right(int x, int y, int h, uint16_t c);   /* a play triangle, h tall */
int gfx_text(int x, int y, const font_t *f, const char *s, uint16_t c);   /* returns the end x */
int gfx_text_w(const font_t *f, const char *s);
void gfx_text_c(int cx, int y, const font_t *f, const char *s, uint16_t c);   /* centred on cx */
void gfx_text_r(int rx, int y, const font_t *f, const char *s, uint16_t c);   /* right edge at rx */
uint16_t gfx_mix(uint16_t a, uint16_t b, int t);       /* a -> b by t / 256 */
void gfx_blend(int x, int y, uint16_t c, int t);       /* one pixel towards c by t / 256 */

#endif
