/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
#include "gfx.h"

static uint16_t *g_buf;
static int g_y0, g_y1;                 /* the band: rows g_y0 .. g_y1 - 1 */

void gfx_band(uint16_t *buf, int y0, int h)
{
    g_buf = buf;
    g_y0 = y0;
    g_y1 = y0 + h;
}

int gfx_band_y0(void) { return g_y0; }
int gfx_band_y1(void) { return g_y1; }

static inline void put(int x, int y, uint16_t c)
{
    if ((unsigned)x < SCR_W && y >= g_y0 && y < g_y1)
        g_buf[(y - g_y0) * SCR_W + x] = c;
}

void gfx_blend(int x, int y, uint16_t c, int t)
{
    uint16_t *p;
    if ((unsigned)x >= SCR_W || y < g_y0 || y >= g_y1 || t <= 0)
        return;
    p = &g_buf[(y - g_y0) * SCR_W + x];
    *p = gfx_mix(*p, c, t);
}

uint16_t gfx_mix(uint16_t a, uint16_t b, int t)
{
    int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31;
    int br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
    if (t <= 0)
        return a;
    if (t >= 256)
        return b;
    ar += ((br - ar) * t) >> 8;
    ag += ((bg - ag) * t) >> 8;
    ab += ((bb - ab) * t) >> 8;
    return (uint16_t)(ar << 11 | ag << 5 | ab);
}

static inline void blend(int x, int y, uint16_t c, int a16)   /* a16: 0..15 */
{
    uint16_t *p;
    if ((unsigned)x >= SCR_W || y < g_y0 || y >= g_y1 || !a16)
        return;
    p = &g_buf[(y - g_y0) * SCR_W + x];
    *p = a16 >= 15 ? c : gfx_mix(*p, c, a16 * 17);
}

void gfx_fill(int x, int y, int w, int h, uint16_t c)
{
    int x1 = x + w, y1 = y + h, i, j;
    if (x < 0)
        x = 0;
    if (x1 > SCR_W)
        x1 = SCR_W;
    if (y < g_y0)
        y = g_y0;
    if (y1 > g_y1)
        y1 = g_y1;
    for (j = y; j < y1; j++) {
        uint16_t *row = &g_buf[(j - g_y0) * SCR_W];
        for (i = x; i < x1; i++)
            row[i] = c;
    }
}

void gfx_frame(int x, int y, int w, int h, int t, uint16_t c)
{
    gfx_fill(x, y, w, t, c);
    gfx_fill(x, y + h - t, w, t, c);
    gfx_fill(x, y + t, t, h - 2 * t, c);
    gfx_fill(x + w - t, y + t, t, h - 2 * t, c);
}

static int isqrt(int v)
{
    int r = 0, b = 1 << 14;
    while (b > v)
        b >>= 2;
    while (b) {
        if (v >= r + b) {
            v -= r + b;
            r = (r >> 1) + b;
        } else {
            r >>= 1;
        }
        b >>= 2;
    }
    return r;
}

void gfx_round(int x, int y, int w, int h, int r, uint16_t c)
{
    int j;
    if (r * 2 > h)
        r = h / 2;
    if (r * 2 > w)
        r = w / 2;
    for (j = 0; j < h; j++) {
        int inset = 0, d;
        if (j < r)
            d = r - j;
        else if (j >= h - r)
            d = j - (h - r) + 1;
        else
            d = 0;
        if (d)
            inset = r - isqrt(r * r - (d - 1) * (d - 1) > 0 ? r * r - d * d + d : 0);
        if (inset < 0)
            inset = 0;
        gfx_fill(x + inset, y + j, w - 2 * inset, 1, c);
    }
}

void gfx_disc(int cx, int cy, int r, uint16_t c)
{
    int dy;
    for (dy = -r; dy <= r; dy++) {
        int dx = isqrt(r * r - dy * dy + r);
        gfx_fill(cx - dx, cy + dy, 2 * dx + 1, 1, c);
    }
}

void gfx_ring(int cx, int cy, int r, int t, uint16_t c)
{
    int dy, ri = r - t;
    for (dy = -r; dy <= r; dy++) {
        int dxo = isqrt(r * r - dy * dy + r), dxi = -1;
        if (dy > -ri && dy < ri)
            dxi = isqrt(ri * ri - dy * dy);
        if (dxi < 0) {
            gfx_fill(cx - dxo, cy + dy, 2 * dxo + 1, 1, c);
        } else {
            gfx_fill(cx - dxo, cy + dy, dxo - dxi, 1, c);
            gfx_fill(cx + dxi + 1, cy + dy, dxo - dxi, 1, c);
        }
    }
}

void gfx_tri_right(int x, int y, int h, uint16_t c)
{
    int j, half = h / 2;
    for (j = 0; j < h; j++) {
        int d = j <= half ? j : h - 1 - j;
        gfx_fill(x, y + j, d + 1, 1, c);
    }
}

int gfx_text_w(const font_t *f, const char *s)
{
    int w = 0;
    for (; *s; s++) {
        unsigned ch = (unsigned char)*s;
        if (ch >= f->first && ch <= f->last)
            w += f->adv[ch - f->first];
    }
    return w;
}

int gfx_text(int x, int y, const font_t *f, const char *s, uint16_t c)
{
    if (y >= g_y1 || y + f->h <= g_y0) {
        return x + gfx_text_w(f, s);
    }
    for (; *s; s++) {
        unsigned ch = (unsigned char)*s, adv, rowb, gx, gy;
        const uint8_t *g;
        if (ch < f->first || ch > f->last)
            continue;
        adv = f->adv[ch - f->first];
        g = f->bits + f->off[ch - f->first];
        rowb = (adv + 1) >> 1;
        for (gy = 0; gy < f->h; gy++) {
            int py = y + (int)gy;
            if (py < g_y0 || py >= g_y1)
                continue;
            for (gx = 0; gx < adv; gx++) {
                uint8_t b = g[gy * rowb + (gx >> 1)];
                int a = (gx & 1) ? (b & 15) : (b >> 4);
                if (a)
                    blend(x + (int)gx, py, c, a);
            }
        }
        x += (int)adv;
    }
    (void)put;
    return x;
}

void gfx_text_c(int cx, int y, const font_t *f, const char *s, uint16_t c)
{
    gfx_text(cx - gfx_text_w(f, s) / 2, y, f, s, c);
}

void gfx_text_r(int rx, int y, const font_t *f, const char *s, uint16_t c)
{
    gfx_text(rx - gfx_text_w(f, s), y, f, s, c);
}
