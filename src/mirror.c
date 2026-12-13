/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the screen mirror (5 Dec). While the computer's Screen page (web/screen.html) asks for it, the screen goes to
 * it over USB MIDI SysEx (remote.c frames it: F0 7D 4C 50 49 seq data F7, the data packed 7 in 8), so it can be shown
 * large and recorded. The link carries ~80 KB/s and a whole screen is 115 KB, so only what changed goes: the screen
 * is 30 x 30 tiles of 8 x 8 pixels, each tile's hash remembered (what the page has), and a tile whose drawing hashes
 * otherwise is queued, run-length coded:
 *
 *   a record: length (the record's bytes, these 3 included), tile (2: low, high; row-major, 30 a row), then its 64
 *             pixels left to right, top to bottom, as runs: a byte c < 0x80: c + 1 pixels of the colour that follows;
 *             c >= 0x80: c - 0x7F pixels follow, each its colour; a colour RGB565, high byte first
 *
 * The queue holds 12 KB. A tile that doesn't fit stays as the page had it and its row is marked; once the queue has
 * room again the firmware draws those rows again (mirror_stale), and the changed tiles go then. Nothing here costs
 * anything while the mirror is off. Control context (the firmware's main loop draws the screen).
 *
 * Format 2 (12 Dec; when the page asks for it): the id's high byte carries a kind in bits 4..6 and the records are
 *   kind 0: the runs above
 *   kind 1: a palette, for a tile of 16 colours or fewer, when it is the shorter: k (1..16), the k colours (RGB565,
 *           high byte first), then each pixel's index in b bits (b = 0, 1, 2, 3, 4 for k = 1, 2, 3..4, 5..8,
 *           9..16), packed from each byte's low bit up (the piano roll's tiles, 3 to 5 colours: half the bytes)
 *   kind 2: a frame's end: the screen as drawn at that time is complete up to here. 4 bytes, the keyboard's
 *           milliseconds (low byte first), then 1 if some rows didn't fit the queue (they follow)
 * and a tile drawn again while its last record still waits replaces it (the old one is never sent: when the link
 * falls behind, only the newest of each tile goes). The page shows each frame a fixed time after it was drawn,
 * so the picture keeps one steady delay behind the sound (web/screen.js). */
#include "mirror.h"
#include "loupe.h"

#define MR_Q 12288

static uint16_t mr_hash[MR_NTILES];      /* what the page has (0: nothing yet) */
static uint8_t mr_q[MR_Q] LP_BIG;        /* the records waiting, a ring */
static uint16_t mr_last[MR_NTILES] LP_BIG;   /* (format 2) a tile's record still waiting: 0x8000 | where it starts (low
                                              * 15 bits: the queue spans less); 0 none (cleared as it leaves) */
static uint32_t mr_r, mr_w;              /* (byte counts; r == w empty) */
static uint32_t mr_stale_rows, mr_until;
static uint8_t mr_active, mr_fmt = 1;
#define MR_MARK 8                        /* a frame's end record */
#define MR_OLD 0x80u                     /* (in a waiting record's third byte: replaced, skipped) */

void mirror_set(int on, uint32_t now, int fmt)
{
    fmt = fmt >= 2 ? 2 : 1;
    if (on) {
        if (!mr_active || fmt != mr_fmt) {
            int i;
            mr_fmt = (uint8_t)fmt;
            for (i = 0; i < MR_NTILES; i++) {
                mr_hash[i] = 0;
                mr_last[i] = 0;
            }
            mr_r = mr_w = 0;
            mr_stale_rows = (1u << MR_ROWS) - 1u;   /* the whole screen, from its next drawing */
        }
        mr_active = 1;
        mr_until = now + MR_KEEP_MS;
    } else {
        mr_active = 0;
        mr_r = mr_w = 0;
    }
}

int mirror_format(void) { return mr_fmt; }

int mirror_on(uint32_t now)
{
    if (mr_active && (int32_t)(now - mr_until) > 0)
        mirror_set(0, now, mr_fmt);
    return mr_active;
}

static void q_put(uint8_t b)
{
    mr_q[mr_w % MR_Q] = b;
    mr_w++;
}

/* a tile's 64 pixels (row-major) as runs, into o (MR_RECMAX - 3 bytes at most): the bytes */
static int tile_runs(const uint16_t *t, uint8_t *o)
{
    int i = 0, w = 0;
    while (i < MR_T * MR_T) {
        int r = 1;
        while (i + r < MR_T * MR_T && t[i + r] == t[i] && r < 128)
            r++;
        if (r >= 2) {                            /* a run */
            o[w++] = (uint8_t)(r - 1);
            o[w++] = (uint8_t)(t[i] >> 8);
            o[w++] = (uint8_t)t[i];
            i += r;
        } else {                                 /* literals, up to the next run of two */
            int n = 1, k;
            while (i + n < MR_T * MR_T && n < 128 && !(i + n + 1 < MR_T * MR_T && t[i + n] == t[i + n + 1]))
                n++;
            o[w++] = (uint8_t)(0x7F + n);
            for (k = 0; k < n; k++) {
                o[w++] = (uint8_t)(t[i + k] >> 8);
                o[w++] = (uint8_t)t[i + k];
            }
            i += n;
        }
    }
    return w;
}

/* (format 2) the tile as a palette into o: the bytes, 0 if it has more than 16 colours */
static int tile_palette(const uint16_t *t, uint8_t *o)
{
    uint16_t pal[16];
    uint8_t ix[MR_T * MR_T];
    int k = 0, i, j, b, w;
    for (i = 0; i < MR_T * MR_T; i++) {
        for (j = 0; j < k && pal[j] != t[i]; j++)
            ;
        if (j == k) {
            if (k == 16)
                return 0;
            pal[k++] = t[i];
        }
        ix[i] = (uint8_t)j;
    }
    b = k <= 1 ? 0 : k <= 2 ? 1 : k <= 4 ? 2 : k <= 8 ? 3 : 4;
    o[0] = (uint8_t)k;
    for (j = 0; j < k; j++) {
        o[1 + 2 * j] = (uint8_t)(pal[j] >> 8);
        o[2 + 2 * j] = (uint8_t)pal[j];
    }
    w = 1 + 2 * k;
    for (j = 0; j < 8 * b; j++)
        o[w + j] = 0;
    for (i = 0; b && i < MR_T * MR_T; i++) {
        int bit = i * b;
        o[w + (bit >> 3)] |= (uint8_t)(ix[i] << (bit & 7));
        if ((bit & 7) + b > 8)
            o[w + (bit >> 3) + 1] |= (uint8_t)(ix[i] >> (8 - (bit & 7)));
    }
    return w + 8 * b;
}

void mirror_band(const uint16_t *px, int y0, int h)
{
    int ty, tx;
    if (!mr_active || y0 < 0 || y0 % MR_T || h % MR_T || y0 + h > MR_H)
        return;
    for (ty = y0 / MR_T; ty < (y0 + h) / MR_T; ty++) {
        mr_stale_rows &= ~(1u << ty);
        for (tx = 0; tx < MR_COLS; tx++) {
            uint16_t t[MR_T * MR_T];
            uint32_t hs = 2166136261u;
            int x, y, id = ty * MR_COLS + tx;
            for (y = 0; y < MR_T; y++)
                for (x = 0; x < MR_T; x++) {
                    uint16_t c = px[(ty * MR_T - y0 + y) * MR_W + tx * MR_T + x];
                    t[y * MR_T + x] = c;
                    hs = (hs ^ c) * 16777619u;
                }
            hs = ((hs >> 16) ^ hs) & 0xFFFFu;
            if (!hs)
                hs = 1;
            if (hs == mr_hash[id])
                continue;
            if (MR_Q - (mr_w - mr_r) < MR_RECMAX + MR_MARK) {   /* no room: the page keeps the old one for now (a
                                                               * frame's end always fits) */
                mr_stale_rows |= 1u << ty;
                continue;
            }
            {
                uint8_t runs[MR_RECMAX], pal[1 + 32 + 32];
                int nr = tile_runs(t, runs), np = mr_fmt >= 2 ? tile_palette(t, pal) : 0, k, n = nr;
                const uint8_t *body = runs;
                uint32_t at = mr_w;
                if (np && np < nr) {
                    body = pal;
                    n = np;
                }
                if (mr_fmt >= 2) {               /* its last record still waiting: replaced */
                    if (mr_last[id]) {
                        uint32_t d = ((at & 0x7FFFu) - (mr_last[id] & 0x7FFFu)) & 0x7FFFu;
                        mr_q[(at - d + 2u) % MR_Q] |= MR_OLD;
                    }
                    mr_last[id] = (uint16_t)(0x8000u | (at & 0x7FFFu));
                }
                q_put((uint8_t)(3 + n));
                q_put((uint8_t)id);
                q_put((uint8_t)(id >> 8 | (body == pal ? 0x10 : 0)));
                for (k = 0; k < n; k++)
                    q_put(body[k]);
            }
            mr_hash[id] = (uint16_t)hs;
        }
    }
}

void mirror_frame(uint32_t now)
{
    if (!mr_active || mr_fmt < 2 || MR_Q - (mr_w - mr_r) < MR_MARK)
        return;
    q_put(MR_MARK);
    q_put(0);
    q_put(0x20);
    q_put((uint8_t)now);
    q_put((uint8_t)(now >> 8));
    q_put((uint8_t)(now >> 16));
    q_put((uint8_t)(now >> 24));
    q_put(mr_stale_rows ? 1 : 0);
}

int mirror_take(uint8_t *out, int max)
{
    int n = 0;
    while (mr_r != mr_w) {
        int len = mr_q[mr_r % MR_Q], k, hi = mr_q[(mr_r + 2u) % MR_Q], id = mr_q[(mr_r + 1u) % MR_Q] | (hi & 15) << 8;
        if (hi & MR_OLD) {                       /* replaced by a newer drawing of the tile */
            mr_r += (uint32_t)len;
            continue;
        }
        if (n + len > max)
            break;
        if (!(hi & 0x20) && id < MR_NTILES && mr_last[id] == (uint16_t)(0x8000u | (mr_r & 0x7FFFu)))
            mr_last[id] = 0;                     /* (sent: no longer waiting) */
        for (k = 0; k < len; k++)
            out[n + k] = mr_q[(mr_r + (uint32_t)k) % MR_Q];
        n += len;
        mr_r += (uint32_t)len;
    }
    return n;
}

uint32_t mirror_stale(void)
{
    if (!mr_active || MR_Q - (mr_w - mr_r) < MR_Q / 2)
        return 0;
    return mr_stale_rows;
}
