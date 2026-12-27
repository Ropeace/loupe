/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the Library's link (5 Dec). The computer's Library page (web/library.html, Web MIDI in Chrome or Edge)
 * backs up the session slots and the user patch bank as files and writes them back, over USB MIDI SysEx:
 *
 *   F0 7D 4C 50 cmd seq args... F7      (7D: the non-commercial ID, then "LP"; seq comes back in the reply)
 *
 * Numbers go as 7-bit groups, low first (n14: 2 bytes, n21: 3, n32: 5); data packed 7 bytes in 8 (a byte of their
 * top bits, bit k = byte k's, then their 7 low bits). A reply's cmd is the request's | 0x40.
 *
 *   01 INFO                     -> 41 ver nslots bank-slot, a slot each: used loops bpm10(n14); the bank's patches,
 *                                     the current slot + 1 (0 none), the firmware's name (ASCII to the end)
 *   02 READ area                -> 42 area status len(n21) hash(n32)   (area: 0..7 a session slot, 9 the patch bank)
 *   03 CHUNK off(n21) n(n14)    -> 43 off(n21) n(n14) data             (of what READ took; n up to 256)
 *   04 WRITE area len(n21)      -> 44 status
 *   05 DATA off(n21) data       -> 45 status off(n21) n(n14)
 *   06 COMMIT hash(n32)         -> 46 status                           (checked whole, written, read back)
 *   07 LOAD slot                -> 47 status                           (as the SESSION page loads it)
 *   08 SCREEN on                -> 48 on w(n14) h(n14) tile            (5 Dec: the screen mirror, mirror.c; the
 *                                     Screen page says it again every few seconds, or it stops after 20 s)
 *      then, unasked, while on: 49 seq data                            (tiles, packed; mirror.c has their format)
 *
 * status: 0 ok, 1 empty, 2 unreadable or failed its check, 3 busy (a track recording), 4 the flash failed,
 * 5 a bad request. What is written is held whole in RAM and checked (magic, sizes, its hash) before the flash is
 * touched, so a transfer that breaks off leaves the slot as it was. The hash: FNV-1a over the data. Runs in the
 * control context (the firmware's main loop), one request at a time. */
#include "remote.h"
#include "looper.h"
#include "loupe_api.h"
#include "app.h"
#include "session.h"
#include "mirror.h"

#define RM_MAX 0x8000            /* a session slot */
#define RM_CHUNK 256

static uint8_t rm_buf[RM_MAX];   /* a slot's bytes: read for the computer, or arriving from it */
static int rm_area = -1, rm_len, rm_writing;
static uint8_t rm_out[16 + RM_CHUNK + RM_CHUNK / 7 + 8];

static uint32_t fnv(const uint8_t *p, int n)
{
    uint32_t h = 2166136261u;
    while (n-- > 0)
        h = (h ^ *p++) * 16777619u;
    return h;
}

static int get_n(const uint8_t *p, int k)        /* k 7-bit groups, low first */
{
    int v = 0, i;
    for (i = k - 1; i >= 0; i--)
        v = v << 7 | (p[i] & 127);
    return v;
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)(p[0] & 127) | (uint32_t)(p[1] & 127) << 7 | (uint32_t)(p[2] & 127) << 14
         | (uint32_t)(p[3] & 127) << 21 | (uint32_t)(p[4] & 15) << 28;
}

static int put_n(uint8_t *o, uint32_t v, int k)
{
    int i;
    for (i = 0; i < k; i++, v >>= 7)
        o[i] = (uint8_t)(v & 127);
    return k;
}

int remote_pack7(const uint8_t *in, int n, uint8_t *o)
{
    int i = 0, w = 0;
    while (i < n) {
        int k = n - i < 7 ? n - i : 7, j, top = 0;
        for (j = 0; j < k; j++)
            top |= (in[i + j] >> 7) << j;
        o[w++] = (uint8_t)top;
        for (j = 0; j < k; j++)
            o[w++] = in[i + j] & 127;
        i += k;
    }
    return w;
}

int remote_unpack7(const uint8_t *in, int n, uint8_t *o, int max)
{
    int i = 0, w = 0;
    while (i < n) {
        int top = in[i++], j;
        for (j = 0; j < 7 && i < n; j++, i++) {
            if (w >= max)
                return -1;
            o[w++] = (uint8_t)((in[i] & 127) | ((top >> j) & 1) << 7);
        }
    }
    return w;
}

static int area_ok(int a) { return (a >= 0 && a < LP_SLOTS) || a == LP_PATCH_SLOT; }
static int area_max(int a) { return a == LP_PATCH_SLOT ? 0x1000 : RM_MAX; }
static int check(int a, int n) { return a == LP_PATCH_SLOT ? upatch_check_mem(rm_buf, n) : session_check_mem(rm_buf, n); }

/* a slot's bytes into rm_buf: the status, and its length when whole */
static int read_area(int a)
{
    int n = 0, k, max = area_max(a);
    rm_area = -1;
    rm_writing = 0;
    if (!loupe_store_open(a, 0))
        return 1;
    while (n < max && (k = loupe_store_io(rm_buf + n, max - n < RM_CHUNK ? max - n : RM_CHUNK)) > 0)
        n += k;
    loupe_store_close(0);
    n = check(a, n);
    if (!n)
        return 2;
    rm_area = a;
    rm_len = n;
    return 0;
}

/* the bytes that arrived: checked whole, written, read back */
static int commit(uint32_t want)
{
    int a = rm_area, n = rm_len, k;
    uint8_t chk[RM_CHUNK];
    if (!rm_writing || a < 0)
        return 5;
    if (fnv(rm_buf, n) != want || check(a, n) != n)
        return 2;
    if (app_recording())
        return 3;
    rm_writing = 0;
    if (!loupe_store_open(a, 1))
        return 4;
    for (k = 0; k < n; k += RM_CHUNK) {
        int m = n - k < RM_CHUNK ? n - k : RM_CHUNK;
        if (loupe_store_io(rm_buf + k, m) != m) {
            loupe_store_close(0);
            return 4;
        }
    }
    loupe_store_close(1);
    if (!loupe_store_open(a, 0))
        return 4;
    for (k = 0; k < n; k += RM_CHUNK) {
        int m = n - k < RM_CHUNK ? n - k : RM_CHUNK, j;
        if (loupe_store_io(chk, m) != m) {
            loupe_store_close(0);
            return 4;
        }
        for (j = 0; j < m; j++)
            if (chk[j] != rm_buf[k + j]) {
                loupe_store_close(0);
                return 4;
            }
    }
    loupe_store_close(0);
    if (a == LP_PATCH_SLOT)
        upatch_load();
    app_slot_written(a == LP_PATCH_SLOT ? -1 : a);
    return 0;
}

void remote_frame(const uint8_t *p, int n, void (*send)(const uint8_t *msg, int n))
{
    int cmd, w, i;
    uint8_t *o = rm_out;
    if (n < 5 || p[0] != 0x7D || p[1] != 0x4C || p[2] != 0x50)
        return;
    cmd = p[3];
    o[0] = 0x7D;
    o[1] = 0x4C;
    o[2] = 0x50;
    o[3] = (uint8_t)(cmd | 0x40);
    o[4] = p[4];                                 /* seq */
    w = 5;
    p += 5;
    n -= 5;
    switch (cmd) {
    case RM_INFO: {
        static const char NAME[] = "LOUPE";
        int used = 0;
        o[w++] = RM_VERSION;
        o[w++] = LP_SLOTS;
        o[w++] = LP_PATCH_SLOT;
        for (i = 0; i < LP_SLOTS; i++) {
            slot_info_t si;
            session_info(i, &si);
            o[w++] = si.used;
            o[w++] = si.loops;
            w += put_n(o + w, si.bpm10, 2);
        }
        for (i = 0; i < UP_N; i++)
            used += UPATCH[i].used;
        o[w++] = (uint8_t)used;
        o[w++] = (uint8_t)(APP.cur_slot + 1);
        for (i = 0; NAME[i]; i++)
            o[w++] = (uint8_t)NAME[i];
        break;
    }
    case RM_READ: {
        int a = n >= 1 ? p[0] : -1, st = area_ok(a) ? read_area(a) : 5;
        o[w++] = (uint8_t)(a & 127);
        o[w++] = (uint8_t)st;
        w += put_n(o + w, st ? 0 : (uint32_t)rm_len, 3);
        w += put_n(o + w, st ? 0 : fnv(rm_buf, rm_len), 5);
        break;
    }
    case RM_CHUNK_CMD: {
        int off = n >= 5 ? get_n(p, 3) : -1, m = n >= 5 ? get_n(p + 3, 2) : 0;
        if (rm_area < 0 || rm_writing || off < 0 || off > rm_len)
            m = 0, off = off < 0 ? 0 : off;
        if (m > RM_CHUNK)
            m = RM_CHUNK;
        if (off + m > rm_len)
            m = rm_len - off;
        w += put_n(o + w, (uint32_t)off, 3);
        w += put_n(o + w, (uint32_t)(m > 0 ? m : 0), 2);
        if (m > 0)
            w += remote_pack7(rm_buf + off, m, o + w);
        break;
    }
    case RM_WRITE: {
        int a = n >= 4 ? p[0] : -1, len = n >= 4 ? get_n(p + 1, 3) : 0, st = 0;
        if (!area_ok(a) || len <= 0 || len > area_max(a))
            st = 5;
        else if (app_recording())
            st = 3;
        if (!st) {
            rm_area = a;
            rm_len = len;
            rm_writing = 1;
            lp_memset(rm_buf, 0, RM_MAX);
        }
        o[w++] = (uint8_t)st;
        break;
    }
    case RM_DATA: {
        int off = n >= 3 ? get_n(p, 3) : -1, m = 0, st = 0;
        if (!rm_writing || off < 0) {
            st = 5;
        } else {
            m = remote_unpack7(p + 3, n - 3, rm_buf + off, rm_len - off);
            if (m < 0) {
                st = 5;
                m = 0;
            }
        }
        o[w++] = (uint8_t)st;
        w += put_n(o + w, (uint32_t)(off < 0 ? 0 : off), 3);
        w += put_n(o + w, (uint32_t)m, 2);
        break;
    }
    case RM_COMMIT:
        o[w++] = (uint8_t)(n >= 5 ? commit(get32(p)) : 5);
        break;
    case RM_LOAD:
        o[w++] = (uint8_t)(n >= 1 && p[0] < LP_SLOTS ? (app_request_load(p[0]) ? 0 : app_recording() ? 3 : 1) : 5);
        break;
    case RM_SCREEN:
        mirror_set(n >= 1 && p[0], APP.now, n >= 2 ? p[1] : 1);   /* (p[1]: the records the page reads, 12 Dec) */
        o[w++] = (uint8_t)mirror_on(APP.now);
        w += put_n(o + w, MR_W, 2);
        w += put_n(o + w, MR_H, 2);
        o[w++] = MR_T;
        o[w++] = (uint8_t)mirror_format();
        break;
    default:
        o[w++] = 5;
        break;
    }
    send(o, w);
}

/* the screen mirror's next frame (without F0/F7; RM_SCREEN_FRAME bytes at most): its length, 0 if no tile waits */
int remote_screen_frame(uint8_t *out)
{
    static uint8_t raw[RM_SCREEN_RAW], seq;
    int n = mirror_take(raw, RM_SCREEN_RAW);
    if (n <= 0)
        return 0;
    out[0] = 0x7D;
    out[1] = 0x4C;
    out[2] = 0x50;
    out[3] = RM_SCREEN | 0x40 | 1;
    out[4] = seq;
    seq = (uint8_t)((seq + 1) & 127);
    return 5 + remote_pack7(raw, n, out + 5);
}

static int send_trk = -1, send_i;

void remote_track_start(int trk)
{
    send_trk = trk;
    send_i = 0;
}

int remote_track_frame(uint8_t *out)
{
    uint8_t raw[RM_SCREEN_RAW];
    const track_lp_t *t;
    int n = 4, first = send_i == 0, last;
    if (send_trk < 0)
        return 0;
    t = &LP.t[send_trk];
    for (; send_i < t->nev && n + 5 <= RM_SCREEN_RAW; send_i++) {
        const lev_t *e = &t->ev[send_i];
        int note = e->d1 + t->transpose;
        if (e->kind > EV_NOTEOFF || e->born > t->cur_pass || (e->dead && e->dead <= t->cur_pass) ||
            note < 0 || note > 127)
            continue;
        raw[n++] = (uint8_t)e->etick;
        raw[n++] = (uint8_t)(e->etick >> 8);
        raw[n++] = e->kind == EV_NOTEON;
        raw[n++] = (uint8_t)note;
        raw[n++] = e->d2;
    }
    last = send_i >= t->nev;
    raw[0] = (uint8_t)send_trk;
    raw[1] = (uint8_t)((first ? 1 : 0) | (last ? 2 : 0));
    raw[2] = (uint8_t)t->len;
    raw[3] = (uint8_t)(t->len >> 8);
    if (last)
        send_trk = -1;
    out[0] = 0x7D;
    out[1] = 0x4C;
    out[2] = 0x50;
    out[3] = 0x4B;
    return 4 + remote_pack7(raw, n, out + 4);
}
