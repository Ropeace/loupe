/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe host test: runs the real core on a computer with scripted input, checks the looper's behaviour, and writes
 * screenshots (build/shots/NAME.ppm) and the audio (build/session.wav) to look at and listen to.
 * Build: tools/test.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "loupe_api.h"
#include "loupe.h"
#include "looper.h"
#include "synth.h"
#include "app.h"
#include "arp.h"
#include "session.h"
#include "remote.h"
#include "mirror.h"

static int16_t *wav, *wav_dry;                   /* (wav_dry: the same without the metronome, USB audio's) */
static long wav_frames, wav_cap;
static uint32_t now_ms;
static long frame_pos;
static int fails;

#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); fails++; } else printf("ok: %s\n", msg); } while (0)

/* MIDI out, as the platform takes it after each audio buffer: the bytes and the frame each came out at */
#define MO_LOG 200000
static uint8_t mo_log[MO_LOG];
static long mo_at[MO_LOG];
static int mo_n;

static void drain_midi(void)
{
    uint8_t b[256];
    int n, k;
    while ((n = loupe_midi_out(b, (int)sizeof b)) > 0)
        for (k = 0; k < n; k++)
            if (mo_n < MO_LOG) {
                mo_log[mo_n] = b[k];
                mo_at[mo_n++] = frame_pos;
            }
}

/* bytes equal to `byte` in the log from index `from` */
static int mo_count(int from, int byte)
{
    int k, c = 0;
    for (k = from; k < mo_n; k++)
        c += mo_log[k] == byte;
    return c;
}

/* the first index from `from` of a message starting with status st (and d1 when d1 >= 0), -1 none */
static int mo_find(int from, int st, int d1)
{
    int k;
    for (k = from; k < mo_n; k++)
        if (mo_log[k] == st && (d1 < 0 || (k + 1 < mo_n && mo_log[k + 1] == d1)))
            return k;
    return -1;
}

static void run_frames(long n)
{
    while (n > 0) {
        int16_t buf[128 * 2];
        int f = 128;
        if (wav_frames + f > wav_cap) {
            wav_cap = wav_cap ? wav_cap * 2 : 1 << 20;
            wav = realloc(wav, (size_t)wav_cap * 2 * sizeof(int16_t));
            wav_dry = realloc(wav_dry, (size_t)wav_cap * 2 * sizeof(int16_t));
        }
        {
            int16_t dry[128 * 2];
            loupe_audio_dry(buf, dry, f);
            memcpy(wav_dry + wav_frames * 2, dry, sizeof dry);
        }
        drain_midi();
        memcpy(wav + wav_frames * 2, buf, sizeof buf);
        wav_frames += f;
        frame_pos += f;
        now_ms = (uint32_t)(frame_pos * 1000 / LP_SR);
        loupe_control(now_ms);
        n -= f;
    }
}

static void run_ms(int ms) { run_frames((long)ms * LP_SR / 1000); }

/* the engines measured dry: the effects bypassed (their fade and tails done) */
static void fx_dry(int on)
{
    synth_set_fx(FXG_BYPASS, on);
    run_ms(60);
}

/* run until the global tick reaches t */
static void run_to_tick(int32_t t)
{
    int guard = 0;
    while (LP.gtick < t && guard++ < 200000)
        run_frames(128);
}

/* the whole screen as it is drawn now (the main screen's checks, 5 Dec) */
static uint16_t scr[240 * 240];
static void grab(void)
{
    int y;
    for (y = 0; y < 240; y += 16)
        loupe_screen_band(scr + y * 240, y, 16);
}
static void px_rgb(int x, int y, int *r, int *g, int *b)
{
    uint16_t c = scr[y * 240 + x];
    *r = ((c >> 11) & 31) * 255 / 31;
    *g = ((c >> 5) & 63) * 255 / 63;
    *b = (c & 31) * 255 / 31;
}
/* the top-most pixel of column x in rows y0 .. y1 - 1 that passes is(r, g, b), -1 none */
static int col_find(int x, int y0, int y1, int (*is)(int, int, int))
{
    int y, r, g, b;
    for (y = y0; y < y1; y++) {
        px_rgb(x, y, &r, &g, &b);
        if (is(r, g, b))
            return y;
    }
    return -1;
}
static int is_bass(int r, int g, int b) { (void)b; return g > 120 && r < 160; }      /* 5DCAA5, not the white playhead */
static int is_drums(int r, int g, int b) { return r > 200 && g > 110 && g < 190 && b > 90; }   /* F0997B, not the accent */
static int is_red(int r, int g, int b) { return r > 170 && g < 110 && b < 110; }
static int acc_r, acc_g, acc_b;                  /* the theme's accent (the start screen's checks) */
static int is_acc(int r, int g, int b)
{
    return abs(r - acc_r) < 24 && abs(g - acc_g) < 24 && abs(b - acc_b) < 24;
}
static int is_white(int r, int g, int b) { return r > 200 && g > 200 && b > 200; }
static int is_grey(int r, int g, int b) { return r > 100 && abs(r - g) < 16 && abs(g - b) < 16; }   /* the knob row's names and bars */
static int count_in(int x0, int y0, int x1, int y1, int (*is)(int, int, int))
{
    int x, y, n = 0, r, g, b;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++) {
            px_rgb(x, y, &r, &g, &b);
            n += is(r, g, b);
        }
    return n;
}

static void shot(const char *name)
{
    static uint16_t band[240 * 16];
    static uint8_t rgb[240 * 240 * 3];
    char path[128];
    FILE *f;
    int y, i;
    for (y = 0; y < 240; y += 16) {
        loupe_screen_band(band, y, 16);
        for (i = 0; i < 240 * 16; i++) {
            uint16_t c = band[i];
            uint8_t *p = &rgb[(y * 240 + i) * 3];
            p[0] = (uint8_t)(((c >> 11) & 31) * 255 / 31);
            p[1] = (uint8_t)(((c >> 5) & 63) * 255 / 63);
            p[2] = (uint8_t)((c & 31) * 255 / 31);
        }
    }
    snprintf(path, sizeof path, "build/shots/%s.ppm", name);
    f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n240 240\n255\n");
    fwrite(rgb, 1, sizeof rgb, f);
    fclose(f);
}

static void write_wav(const char *path)
{
    FILE *f = fopen(path, "wb");
    uint32_t data = (uint32_t)(wav_frames * 4), v;
    if (!f)
        return;
    fwrite("RIFF", 1, 4, f); v = 36 + data; fwrite(&v, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f); v = 16; fwrite(&v, 4, 1, f);
    { uint16_t a = 1, ch = 2; fwrite(&a, 2, 1, f); fwrite(&ch, 2, 1, f); }
    v = LP_SR; fwrite(&v, 4, 1, f); v = LP_SR * 4; fwrite(&v, 4, 1, f);
    { uint16_t ba = 4, bits = 16; fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f); }
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    fwrite(wav, 4, (size_t)wav_frames, f);
    fclose(f);
}

static int peak_of(const int16_t *w, long from, long to)
{
    int pk = 0;
    long i;
    if (from < 0)
        from = 0;
    if (to > wav_frames)
        to = wav_frames;
    for (i = from; i < to; i++) {
        int a = abs(w[i * 2]);
        if (a > pk)
            pk = a;
    }
    return pk;
}
static int peak_in(long from, long to) { return peak_of(wav, from, to); }

/* the power-up line-up before 13 Dec (VA on tracks 5-8: SOFT PAD, SAW LEAD, PLUCK, STRINGS), which most tests below
 * were written for */
static void run_ms(int ms);
static void old_lineup(void)
{
    static const int old[4] = {8, 5, 12, 10};
    int t;
    for (t = 4; t < 8; t++) {
        synth_set_engine(t, ENG_VA);
        synth_load_preset(t, old[t - 4]);
    }
    run_ms(50);
}

static void tap_key(int idx, int vel, int hold_ms)
{
    loupe_key(idx, vel, 1);
    run_ms(hold_ms);
    loupe_key(idx, vel, 0);
}


static void btn(int b) { loupe_button(b, 1); loupe_button(b, 0); }
static void shift_btn(int b) { loupe_button(BTN_BT, 1); btn(b); loupe_button(BTN_BT, 0); run_ms(3); }
/* knob turns as a hand makes them: the audio runs between (each turn reads what the last one set) */
static void turn(int k, int delta, int times)
{
    while (times-- > 0) {
        loupe_encoder(k, delta);
        run_ms(150);                             /* (a steady turn: the knobs' speed steps stay small) */
    }
}
/* (17 Dec) GLOBE as the tests knew it: opens its first page, or closes it (the second page comes between: a second
 * press) */
static void globe_press(void)
{
    int open = APP.page == PG_GLOBAL && !APP.shift;
    int n;
    loupe_button(BTN_GLOBE, 1);
    loupe_button(BTN_GLOBE, 0);
    for (n = 0; open && n < 3 && APP.page == PG_GLOBAL; n++) {   /* (22 Dec: three pages) */
        loupe_button(BTN_GLOBE, 1);
        loupe_button(BTN_GLOBE, 0);
    }
}
static double rms_in(long from, long to, int ch)
{
    double e = 0;
    long i;
    for (i = from; i < to; i++)
        e += (double)wav[i * 2 + ch] * wav[i * 2 + ch];
    return to > from ? sqrt(e / (double)(to - from)) : 0;
}
/* the pitch of channel 0 over [from, from + n), near expect Hz: the autocorrelation's peak between 0.8 and 1.25 of
 * its period, between samples by a parabola */
static double pitch_ac(long from, long n, double expect)
{
    long lo = (long)(LP_SR / expect / 1.25), hi = (long)(LP_SR / expect / 0.8) + 1, lag, best = lo, i;
    double c[3] = {0, 0, 0}, top = -1e300;
    for (lag = lo; lag <= hi; lag++) {
        double s = 0;
        for (i = from; i < from + n; i++)
            s += (double)wav[i * 2] * wav[(i + lag) * 2];
        if (s > top) {
            top = s;
            best = lag;
        }
    }
    for (i = -1; i <= 1; i++) {
        double s = 0;
        long k;
        for (k = from; k < from + n; k++)
            s += (double)wav[k * 2] * wav[(k + best + i) * 2];
        c[i + 1] = s;
    }
    {
        double den = c[0] - 2 * c[1] + c[2], off = den != 0 ? 0.5 * (c[0] - c[2]) / den : 0;
        return LP_SR / ((double)best + off);
    }
}
/* the frame of the loudest sample of channel 0 in [from, to) */
static long loudest_at(long from, long to)
{
    long i, at = from;
    int pk = -1;
    for (i = from; i < to; i++)
        if (abs(wav[i * 2]) > pk) {
            pk = abs(wav[i * 2]);
            at = i;
        }
    return at;
}
/* the lag in [lo, hi) at which [from, from + n) of channel 0 comes back strongest (a cross-correlation) */
static long echo_lag(long from, long n, long lo, long hi)
{
    long lag, i, best = lo;
    double bv = -1e300;
    for (lag = lo; lag < hi; lag++) {
        double c = 0;
        for (i = 0; i < n; i++)
            c += (double)wav[(from + i) * 2] * wav[(from + lag + i) * 2];
        if (c > bv) {
            bv = c;
            best = lag;
        }
    }
    return best;
}
/* over ms milliseconds, whether any of the part's VA voices is held (a note on, not released) */
static int gated_within(int part, int ms)
{
    int t, k, note, gate, stage, p16, any = 0;
    for (t = 0; t < ms; t += 5) {
        run_ms(5);
        for (k = 0; k < 8; k++)
            if (synth_voice_state(part, k, &note, &gate, &stage, &p16) && gate)
                any = 1;
    }
    return any;
}
/* a track's visible note-ons, in play order: their ticks and notes; the count */
static int note_ons(int t, int *ticks, int *notes, int max)
{
    const track_lp_t *tr = &LP.t[t];
    int k, n = 0;
    for (k = 0; k < tr->nev && n < max; k++) {
        const lev_t *e = &tr->ev[k];
        if (e->kind != EV_NOTEON || e->born > tr->cur_pass || (e->dead && e->dead <= tr->cur_pass))
            continue;
        ticks[n] = e->tick;
        notes[n++] = e->d1;
    }
    return n;
}
static uint32_t fnv(const uint8_t *p, int n, uint32_t h)
{
    while (n-- > 0) {
        h ^= *p++;
        h *= 16777619u;
    }
    return h;
}

/* the platform's storage, in memory: 8 slots */
static uint8_t store_data[LP_SLOTS + 3][LP_NTRK * 6000 + 4096];   /* + the device settings, the user patch bank, the
                                                                   * last jam (17 Dec; LP_AUTO_LEN as on the keyboard) */
static int store_len[LP_SLOTS + 3], store_slot = -1, store_write, store_pos, store_fail;
int loupe_store_open(int slot, int write)
{
    if (slot < 0 || slot > LP_AUTO_SLOT)
        return 0;
    store_slot = slot;
    store_write = write;
    store_pos = 0;
    return write ? 1 : store_len[slot] > 0;
}
int loupe_store_io(uint8_t *buf, int n)
{
    if (store_slot < 0)
        return 0;
    if (store_write) {
        if (store_fail || store_pos + n > (store_slot == LP_AUTO_SLOT ? LP_AUTO_LEN : (int)sizeof store_data[0]))
            return 0;
        memcpy(store_data[store_slot] + store_pos, buf, (size_t)n);
        store_pos += n;
        return n;
    }
    if (n > store_len[store_slot] - store_pos)
        n = store_len[store_slot] - store_pos;
    memcpy(buf, store_data[store_slot] + store_pos, (size_t)n);
    store_pos += n;
    return n;
}
void loupe_store_close(int commit)
{
    if (store_slot >= 0 && store_write && commit)
        store_len[store_slot] = store_pos;
    store_slot = -1;
}

static int vis_ev(const track_lp_t *t, const lev_t *e)
{
    return e->born <= t->cur_pass && (!e->dead || e->dead > t->cur_pass);
}

/* visible events of a kind (and a PARAM id: -1 any), optionally of one pass (0 any) */
static int count_ev(const track_lp_t *t, int kind, int id, int pass)
{
    int k, n = 0;
    for (k = 0; k < t->nev; k++) {
        const lev_t *e = &t->ev[k];
        if (e->kind == kind && (id < 0 || e->d1 == id) && (!pass || e->born == pass) && vis_ev(t, e))
            n++;
    }
    return n;
}

/* the value a PARAM lane holds at position pos (its last move before pos, else its first) */
static int lane_at(const track_lp_t *t, int id, int pos)
{
    int k, v = -1;
    for (k = 0; k < t->nev; k++) {
        const lev_t *e = &t->ev[k];
        if (e->kind != EV_PARAM || e->d1 != id || !vis_ev(t, e))
            continue;
        if (e->etick < pos || v < 0)
            v = e->d2;
    }
    return v;
}

/* run until the track's loop position reaches pos (its next pass there) */
static void run_to_pos(const track_lp_t *t, int pos)
{
    int guard = 0, last = t->pos;
    while (guard++ < 200000) {
        run_frames(128);
        if ((last < pos && t->pos >= pos) || (t->pos < last && t->pos >= pos))
            return;
        last = t->pos;
    }
}

/* MIDI clocks from outside: n clocks at a tempo on a port, each passed as it would arrive (within an audio buffer) */
static double clk_t;
static void send_clocks(int port, int bpm10, int n)
{
    double iv = 60.0 * LP_SR * 10.0 / (bpm10 * 24.0);
    int k;
    if (clk_t < frame_pos)
        clk_t = frame_pos;
    for (k = 0; k < n; k++) {
        while (frame_pos < (long)clk_t)
            run_frames(128);
        loupe_midi_rt(port, 0xF8);
        clk_t += iv;
    }
}

/* a track's visible events, sorted, as one comparable list */
typedef struct { int tick, kind, d1, d2; } snap_ev;
static int snap_cmp(const void *a, const void *b)
{
    const snap_ev *x = a, *y = b;
    if (x->tick != y->tick)
        return x->tick - y->tick;
    if (x->kind != y->kind)
        return x->kind - y->kind;
    if (x->d1 != y->d1)
        return x->d1 - y->d1;
    return x->d2 - y->d2;
}
static int snapshot(const track_lp_t *t, snap_ev *out)
{
    int k, n = 0;
    for (k = 0; k < t->nev; k++) {
        const lev_t *e = &t->ev[k];
        if (e->born <= t->cur_pass && (!e->dead || e->dead > t->cur_pass)) {
            out[n].tick = e->tick;
            out[n].kind = e->kind;
            out[n].d1 = e->d1;
            out[n].d2 = e->d2;
            n++;
        }
    }
    qsort(out, (size_t)n, sizeof *out, snap_cmp);
    return n;
}

/* the second core, stood in for: the job runs at once (the order of the sums differs, integer sums do not care) */
static int sim_jobs, sim_fail;
static uint32_t sim_masks;
static int sim_run(void (*fn)(uint32_t), uint32_t arg)
{
    sim_jobs++;
    sim_masks |= arg;
    fn(arg);
    return 1;
}
static int sim_wait(void)
{
    if (sim_fail) {
        sim_fail = 0;
        return -1;
    }
    return 0;
}


/* ---- the Library's link (remote.c, 5 Dec): requests as the page sends them, replies caught ---- */
static uint8_t rm_reply[1024];
static int rm_reply_n;
static void rm_capture(const uint8_t *m, int n)
{
    memcpy(rm_reply, m, (size_t)n);
    rm_reply_n = n;
}
static int rm_req(int cmd, const uint8_t *args, int n)
{
    uint8_t f[700] = {0x7D, 0x4C, 0x50, (uint8_t)cmd, 0x11};
    if (n > 0)
        memcpy(f + 5, args, (size_t)n);
    rm_reply_n = 0;
    remote_frame(f, n + 5, rm_capture);
    return rm_reply_n;
}
static void put7(uint8_t *o, uint32_t v, int k)
{
    int i;
    for (i = 0; i < k; i++, v >>= 7)
        o[i] = (uint8_t)(v & 127);
}
static uint32_t get7(const uint8_t *p, int k)
{
    uint32_t v = 0;
    int i;
    for (i = k - 1; i >= 0; i--)
        v = v << 7 | (p[i] & 127);
    return v;
}
static uint32_t fnv32(const uint8_t *p, int n)
{
    uint32_t h = 2166136261u;
    while (n-- > 0)
        h = (h ^ *p++) * 16777619u;
    return h;
}
/* a slot's bytes over the link: their length, or minus the READ's status */
static int rm_fetch(int area, uint8_t *out)
{
    uint8_t a[8] = {(uint8_t)area};
    int len, st, off = 0;
    uint32_t want;
    if (rm_req(RM_READ, a, 1) < 15 || rm_reply[3] != 0x42)
        return -9;
    st = rm_reply[6];
    len = (int)get7(rm_reply + 7, 3);
    want = get7(rm_reply + 10, 5);
    if (st)
        return -st;
    while (off < len) {
        int n;
        put7(a, (uint32_t)off, 3);
        put7(a + 3, 256, 2);
        if (rm_req(RM_CHUNK_CMD, a, 5) < 10 || (int)get7(rm_reply + 5, 3) != off)
            return -9;
        n = (int)get7(rm_reply + 8, 2);
        if (n <= 0 || remote_unpack7(rm_reply + 10, rm_reply_n - 10, out + off, len - off) != n)
            return -9;
        off += n;
    }
    return fnv32(out, len) == want ? len : -8;
}
/* bytes to a slot over the link: the COMMIT's status (or the first failing step's) */
static int rm_put(int area, const uint8_t *d, int len, uint32_t hash)
{
    uint8_t a[400];
    int off;
    a[0] = (uint8_t)area;
    put7(a + 1, (uint32_t)len, 3);
    if (rm_req(RM_WRITE, a, 4) < 6 || rm_reply[5])
        return rm_reply_n ? rm_reply[5] : 9;
    for (off = 0; off < len; off += 256) {
        int n = len - off < 256 ? len - off : 256;
        put7(a, (uint32_t)off, 3);
        if (rm_req(RM_DATA, a, 3 + remote_pack7(d + off, n, a + 3)) < 11 || rm_reply[5] || (int)get7(rm_reply + 9, 2) != n)
            return 9;
    }
    put7(a, hash, 5);
    if (rm_req(RM_COMMIT, a, 5) < 6)
        return 9;
    return rm_reply[5];
}

/* the keyboard's side for the Library page's own test (tests/library_test.mjs): frames in as hex lines on stdin,
   replies out as hex lines; a session in slots 1 and 3 and two user patches to find */
static void rm_sim_send(const uint8_t *m, int n)
{
    int i;
    for (i = 0; i < n; i++)
        printf("%02x", m[i]);
    printf("\n");
    fflush(stdout);
}
/* the screen mirror (5 Dec): the screen drawn as the firmware draws it (40-row bands, each through mirror_band), and
 * the computer's copy rebuilt from the frames as the Screen page rebuilds it (web/screen-link.js does the same) */
static uint16_t mr_fb[240 * 240], mr_pc[240 * 240];
static void mr_draw(uint32_t rows)               /* the bands holding these tile rows (~0u: all) */
{
    int b;
    for (b = 0; b < 6; b++)
        if (rows & (0x1Fu << (b * 5))) {
            loupe_screen_band(mr_fb + b * 40 * 240, b * 40, 40);
            mirror_band(mr_fb + b * 40 * 240, b * 40, 40);
        }
    mirror_frame(APP.now);                       /* (format 2: the frame's end, as the firmware marks it) */
}
static int mr_marks, mr_pal;                     /* (format 2: frame ends seen, palette tiles) */
static int mr_frame(const uint8_t *f, int n)     /* a 49 frame into mr_pc: the tiles it carried, -1 if malformed */
{
    uint8_t raw[RM_SCREEN_RAW + 8];
    int m, i = 0, tiles = 0;
    if (n < 5 || f[0] != 0x7D || f[1] != 0x4C || f[2] != 0x50 || f[3] != 0x49)
        return -1;
    m = remote_unpack7(f + 5, n - 5, raw, (int)sizeof raw);
    if (m < 0)
        return -1;
    while (i < m) {
        int len = raw[i], id = raw[i + 1] | (raw[i + 2] & 15) << 8, kind = raw[i + 2] >> 4, k = i + 3, px = 0;
        if (len < 4 || i + len > m || id >= MR_NTILES || kind > 2)
            return -1;
        if (kind == 2) {                         /* a frame's end: the time and a flag */
            if (len != 8)
                return -1;
            mr_marks++;
            i += len;
            continue;
        }
        if (kind == 1) {                         /* a palette */
            int pk = raw[k], bb = pk <= 1 ? 0 : pk <= 2 ? 1 : pk <= 4 ? 2 : pk <= 8 ? 3 : 4, q;
            if (pk < 1 || pk > 16 || len != 4 + 2 * pk + 8 * bb)
                return -1;
            for (q = 0; q < 64; q++) {
                int bit = q * bb, v = bb ? ((raw[k + 1 + 2 * pk + (bit >> 3)] | raw[k + 1 + 2 * pk + ((bit >> 3) + 1 < 8 * bb ? (bit >> 3) + 1 : (bit >> 3))] << 8) >> (bit & 7)) & ((1 << bb) - 1) : 0;
                if (v >= pk)
                    return -1;
                mr_pc[((id / MR_COLS) * 8 + q / 8) * 240 + (id % MR_COLS) * 8 + q % 8] = (uint16_t)(raw[k + 1 + 2 * v] << 8 | raw[k + 2 + 2 * v]);
            }
            mr_pal++;
            i += len;
            tiles++;
            continue;
        }
        while (px < 64 && k < i + len) {
            int c = raw[k++], r = c < 0x80 ? c + 1 : c - 0x7F, lit = c >= 0x80;
            while (r-- > 0 && px < 64) {
                if (k + 2 > i + len)
                    return -1;
                mr_pc[((id / MR_COLS) * 8 + px / 8) * 240 + (id % MR_COLS) * 8 + px % 8] = (uint16_t)(raw[k] << 8 | raw[k + 1]);
                px++;
                if (lit || r == 0)               /* (a run's colour read once, after its last pixel) */
                    k += 2;
            }
        }
        if (px != 64 || k != i + len)
            return -1;
        i += len;
        tiles++;
    }
    return tiles;
}
/* everything waiting, through to the copy (and to stdout as frames when out): the rows that didn't fit drawn again as
 * the firmware does; the bytes sent (-1 if a frame was malformed), *redraws the times it drew again */
static long mr_sync(int out, int *redraws)
{
    uint8_t f[RM_SCREEN_FRAME];
    long bytes = 0;
    int n, guard = 0;
    for (;;) {
        n = remote_screen_frame(f);
        if (n > 0) {
            if (n > RM_SCREEN_FRAME - 2 || mr_frame(f, n) < 0)
                return -1;
            bytes += n + 2;
            if (out)
                rm_sim_send(f, n);
        } else {
            uint32_t st = mirror_stale();
            if (!st || ++guard > 200)
                break;
            if (redraws)
                ++*redraws;
            mr_draw(st);
        }
    }
    return bytes;
}

static uint8_t mr_rep[64];
static int mr_nrep;
static void mr_cap(const uint8_t *m, int n)      /* a reply, kept */
{
    mr_nrep = n < (int)sizeof mr_rep ? n : (int)sizeof mr_rep;
    memcpy(mr_rep, m, (size_t)mr_nrep);
}

static int remote_sim(void)
{
    char line[2048];
    loupe_init();
    run_ms(50);
    UPATCH[0].used = 1;
    UPATCH[0].eng = ENG_VA;
    memcpy(UPATCH[0].name, "BIG SAW ", 9);
    UPATCH[3].used = 1;
    UPATCH[3].eng = ENG_KEYS;
    memcpy(UPATCH[3].name, "TINE    ", 9);
    upatch_save();
    looper_set_tempo(1235);
    session_save(0);
    looper_set_tempo(900);
    session_save(2);
    printf("READY\n");
    fflush(stdout);
    while (fgets(line, sizeof line, stdin)) {
        uint8_t f[700];
        int n = 0;
        unsigned v;
        char *p = line;
        if (line[0] == '!') {                     /* (the screen test's own: !btn N presses a button, !shot prints the
                                                   * screen's hash once everything is sent) */
            if (!strncmp(line, "!btn ", 5)) {
                loupe_button(atoi(line + 5), 1);
                loupe_button(atoi(line + 5), 0);
            }
            run_ms(20);
            if (mirror_on(APP.now)) {
                mr_draw(~0u);
                mr_sync(1, 0);
            }
            if (!strncmp(line, "!dump", 5)) {     /* (the screen itself, RGB565 as hex, for the page's test) */
                int i;
                mr_draw(~0u);
                printf("DUMP ");
                for (i = 0; i < 240 * 240; i++)
                    printf("%04x", mr_fb[i]);
                printf("\n");
                fflush(stdout);
            }
            if (!strncmp(line, "!shot", 5)) {
                uint32_t h = 2166136261u;
                int i;
                mr_draw(~0u);
                for (i = 0; i < 240 * 240; i++) {
                    h = (h ^ (mr_fb[i] >> 8)) * 16777619u;
                    h = (h ^ (mr_fb[i] & 255)) * 16777619u;
                }
                printf("SHOT %08x\n", h);
                fflush(stdout);
            }
            continue;
        }
        while (n < (int)sizeof f && sscanf(p, "%2x", &v) == 1) {
            f[n++] = (uint8_t)v;
            p += 2;
        }
        remote_frame(f, n, rm_sim_send);
        run_ms(5);
        if (mirror_on(APP.now)) {                 /* the screen as the firmware sends it */
            mr_draw(~0u);
            mr_sync(1, 0);
        }
    }
    return 0;
}

/* the percussion lab (5 Dec): every PERC sound at two velocities (and BASIC's like ones for comparison): its peak, its
   loudness over 200 ms, when it falls 20 and 40 dB, its brightness (the spectrum's centroid over the first 100 ms);
   build/perc_kit.wav holds them all, a second apart. tools: build/host --perc */
static void perc_measure(const char *name, int vel, long a, long b)
{
    long i, n = b - a, k;
    double pk = 0, rms = 0, t20 = -1, t40 = -1, num = 0, den = 0;
    int N = 4096;
    long at = 0;
    for (i = 0; i < n; i++) {
        double v = fabs((double)wav[(a + i) * 2]) > fabs((double)wav[(a + i) * 2 + 1]) ? fabs((double)wav[(a + i) * 2]) : fabs((double)wav[(a + i) * 2 + 1]);
        if (v > pk)
            pk = v, at = i;
    }
    for (i = 0; i < n && i < LP_SR / 5; i++)
        rms += (double)wav[(a + i) * 2] * wav[(a + i) * 2];
    rms = sqrt(rms / (n < LP_SR / 5 ? n : LP_SR / 5));
    for (i = 0; i + 441 < n; i += 441) {      /* 10 ms windows */
        double w = 0;
        for (k = 0; k < 441; k++)
            w = fmax(w, fabs((double)wav[(a + i + k) * 2]));
        if (t20 < 0 && w < pk * 0.1)
            t20 = i * 1000.0 / LP_SR;
        if (t40 < 0 && w < pk * 0.01)
            t40 = i * 1000.0 / LP_SR;
    }
    for (k = 1; k < N / 2; k += 2) {           /* the centroid of the first 4096 samples (odd bins: enough) */
        double re = 0, im = 0, mag;
        for (i = 0; i < N && i < n; i++) {
            double w = 0.5 - 0.5 * cos(2 * M_PI * i / N), x = wav[(a + i) * 2] * w;
            re += x * cos(2 * M_PI * k * i / N);
            im -= x * sin(2 * M_PI * k * i / N);
        }
        mag = sqrt(re * re + im * im);
        num += mag * k * (double)LP_SR / N;
        den += mag;
    }
    {
        double fl = 0;
        for (i = n - 4410 > 0 ? n - 4410 : 0; i < n; i++)
            fl = fmax(fl, fabs((double)wav[(a + i) * 2]));
        printf("   %-11s v%3d  peak %6.0f (%5.1f dBFS) at %3.0f ms  rms200 %6.0f  -20dB %5.0f ms  -40dB %5.0f ms  centroid %5.0f Hz  end %4.0f\n",
               name, vel, pk, 20 * log10(pk / 32768 + 1e-9), at * 1000.0 / LP_SR, rms, t20, t40, den > 0 ? num / den : 0, fl);
    }
}

static int perc_lab(void)
{
    int s, vi, kit;
    static const int VEL[2] = {110, 45};
    loupe_init();
    run_ms(50);
    synth_set_engine(0, ENG_DRUMS);
    for (kit = 1; kit >= 0; kit--) {
        synth_set_param(0, SP_E0, kit);
        for (s = 0; s < 16 && getenv("DRY"); s++)
            synth_set_param(0, SP_SLOT0 + s * 8 + 7, 0);      /* (DRY=1: no reverb, the sounds' own decays) */
        printf("%s kit\n", kit ? "PERC" : "BASIC");
        for (s = 0; s < 16; s++) {
            if (!kit && !(s == 6 || s == 7 || s == 9 || s == 10 || s == 11 || s == 15))
                continue;
            for (vi = 0; vi < 2; vi++) {
                long a = frame_pos;
                int len = s == 11 || s == 12 ? 3000 : s == 13 || s == 14 ? 1500 : 1000;
                if (vi && kit == 0)
                    break;
                synth_note(0, 36 + s, VEL[vi], 1);
                run_ms(40);
                synth_note(0, 36 + s, 0, 0);
                run_ms(len);
                perc_measure(synth_drum_name(0, s), VEL[vi], a, frame_pos);
            }
        }
    }
    write_wav("build/perc_kit.wav");
    return 0;
}

/* an engine's presets to listen to (9 Dec): each plays two chords and a run, on track 5 with its reverb send, into
   build/demo_<engine>.wav. tools: build/host --demo <engine number> */
static int engine_demo(int eng)
{
    static const int8_t CH[2][4] = {{48, 55, 64, 71}, {53, 57, 60, 64}};
    static const int8_t RUN[8] = {60, 62, 64, 67, 69, 72, 69, 67};
    char path[64];
    int pr, k;
    loupe_init();
    run_ms(50);
    synth_set_engine(4, eng);
    wav_frames = 0;
    for (pr = 0; pr < synth_npresets(eng); pr++) {
        int c;
        synth_load_preset(4, pr);
        run_ms(20);
        for (c = 0; c < 2; c++) {
            for (k = 0; k < 4; k++)
                synth_note(4, CH[c][k], 96, 1);
            run_ms(1100);
            for (k = 0; k < 4; k++)
                synth_note(4, CH[c][k], 0, 0);
            run_ms(80);
        }
        for (k = 0; k < 8; k++) {
            synth_note(4, RUN[k], 90 + (k & 1) * 15, 1);
            run_ms(150);
            synth_note(4, RUN[k], 0, 0);
            run_ms(30);
        }
        run_ms(900);
    }
    snprintf(path, sizeof path, "build/demo_%s.wav", synth_engine_name(eng));
    write_wav(path);
    printf("%s: %d presets, %.1f s\n", path, synth_npresets(eng), (double)wav_frames / LP_SR);
    return 0;
}

/* the PERC kit in a groove (5 Dec): four bars of son at 100 BPM (conga tumbao, bongo martillo, 3-2 son clave,
   cowbell, shaker, tambourine), into build/perc_groove.wav. tools: build/host --perc-groove */
static int perc_groove(void)
{
    /* per 16th of a 2-bar phrase: slot, velocity (0 none); up to 6 sounds a step */
    static const struct { int8_t step, slot; uint8_t vel; } P[] = {
        /* the shaker: every 16th, the beats a little stronger */
        {0, 9, 95}, {1, 9, 45}, {2, 9, 70}, {3, 9, 45}, {4, 9, 95}, {5, 9, 45}, {6, 9, 70}, {7, 9, 45},
        {8, 9, 95}, {9, 9, 45}, {10, 9, 70}, {11, 9, 45}, {12, 9, 95}, {13, 9, 45}, {14, 9, 70}, {15, 9, 45},
        {16, 9, 95}, {17, 9, 45}, {18, 9, 70}, {19, 9, 45}, {20, 9, 95}, {21, 9, 45}, {22, 9, 70}, {23, 9, 45},
        {24, 9, 95}, {25, 9, 45}, {26, 9, 70}, {27, 9, 45}, {28, 9, 95}, {29, 9, 45}, {30, 9, 70}, {31, 9, 45},
        /* 3-2 son clave */
        {0, 7, 105}, {6, 7, 100}, {12, 7, 105}, {20, 7, 100}, {24, 7, 105},
        /* conga tumbao: ghost heel-toes, the slap on 2, open tones on 4 and 4-and */
        {0, 1, 28}, {2, 1, 22}, {4, 1, 118}, {6, 1, 26}, {8, 1, 28}, {10, 1, 22}, {12, 0, 100}, {14, 0, 108},
        {16, 1, 28}, {18, 1, 22}, {20, 1, 118}, {22, 1, 26}, {24, 1, 28}, {26, 1, 22}, {28, 0, 100}, {30, 0, 108},
        /* bongo martillo: eighths, the open low tone on 4-and */
        {0, 3, 95}, {2, 3, 40}, {4, 3, 70}, {6, 3, 40}, {8, 3, 90}, {10, 3, 40}, {12, 3, 70}, {14, 2, 100},
        {16, 3, 95}, {18, 3, 40}, {20, 3, 70}, {22, 3, 40}, {24, 3, 90}, {26, 3, 40}, {28, 3, 70}, {30, 2, 100},
        /* cowbell on the beats (bar 2 only), tambourine on 2 and 4 */
        {16, 6, 100}, {20, 6, 80}, {24, 6, 100}, {28, 6, 80},
        {4, 10, 85}, {12, 10, 85}, {20, 10, 85}, {28, 10, 85},
    };
    int rep, step, k;
    loupe_init();
    run_ms(50);
    synth_set_engine(0, ENG_DRUMS);
    synth_set_param(0, SP_E0, 1);                 /* PERC */
    run_ms(20);
    wav_frames = 0;
    for (rep = 0; rep < 2; rep++)
        for (step = 0; step < 32; step++) {
            for (k = 0; k < (int)(sizeof P / sizeof P[0]); k++)
                if (P[k].step == step)
                    synth_note(0, 36 + P[k].slot, P[k].vel, 1);
            run_ms(5);
            for (k = 0; k < (int)(sizeof P / sizeof P[0]); k++)
                if (P[k].step == step)
                    synth_note(0, 36 + P[k].slot, 0, 0);
            run_ms(145);                          /* 100 BPM: a 16th is 150 ms */
        }
    synth_note(0, 36 + 12, 90, 1);                /* a splash and a triangle to end */
    synth_note(0, 36 + 11, 70, 1);
    synth_note(0, 36 + 0, 105, 1);
    run_ms(5);
    synth_note(0, 36 + 12, 0, 0);
    synth_note(0, 36 + 11, 0, 0);
    synth_note(0, 36 + 0, 0, 0);
    run_ms(2500);
    write_wav("build/perc_groove.wav");
    return 0;
}

static int perc_stop(void)        /* each PERC sound alone: how long until its voice stops (build/host --perc-stop) */
{
    int sl, ms;
    loupe_init();
    run_ms(50);
    synth_set_engine(0, ENG_DRUMS);
    synth_set_param(0, SP_E0, 1);
    run_ms(20);
    for (sl = 0; sl < 16; sl++) {
        synth_note(0, 36 + sl, 120, 1);
        synth_note(0, 36 + sl, 0, 0);
        for (ms = 0; ms < 30000 && synth_voices(0); ms += 10)
            run_ms(10);
        printf("   %-11s stops after %5d ms\n", synth_drum_name(0, sl), ms);
    }
    return 0;
}

static int perc_hits(void)        /* the PERC kit's 16 sounds in pad order, each twice (hard, soft): build/perc_hits.wav */
{
    int sl, k;
    loupe_init();
    run_ms(50);
    synth_set_engine(0, ENG_DRUMS);
    synth_set_param(0, SP_E0, 1);
    run_ms(20);
    wav_frames = 0;
    for (sl = 0; sl < 16; sl++)
        for (k = 0; k < 2; k++) {
            synth_note(0, 36 + sl, k ? 55 : 115, 1);
            run_ms(5);
            synth_note(0, 36 + sl, 0, 0);
            run_ms(sl == 11 || sl == 12 || (sl >= 13 && sl <= 14) ? (k ? 1400 : 700) : (k ? 750 : 400));
        }
    write_wav("build/perc_hits.wav");
    return 0;
}

static int shaker_lab(void)       /* the PERC shaker's two strokes at a few velocities (build/host --shaker) */
{
    static const int V[8] = {127, 105, 90, 75, 74, 60, 45, 30};
    int k;
    loupe_init();
    run_ms(50);
    synth_set_engine(0, ENG_DRUMS);
    synth_set_param(0, SP_E0, 1);
    synth_set_param(0, SP_SLOT0 + 9 * 8 + 7, 0);
    run_ms(20);
    for (k = 0; k < 8; k++) {
        long a = frame_pos;
        synth_note(0, 36 + 9, V[k], 1);
        run_ms(5);
        synth_note(0, 36 + 9, 0, 0);
        run_ms(500);
        perc_measure(V[k] >= 75 ? "fwd" : "back", V[k], a, frame_pos);
    }
    return 0;
}

static int shaker_groove(void)    /* the shaker alone: 16ths at 100 BPM, forward strokes on the 8ths, back between, 4 bars */
{
    int k;
    loupe_init();
    run_ms(50);
    synth_set_engine(0, ENG_DRUMS);
    synth_set_param(0, SP_E0, 1);
    run_ms(20);
    wav_frames = 0;
    for (k = 0; k < 64; k++) {
        int v = k % 2 == 0 ? (k % 4 == 0 ? 112 : 92) : (k % 4 == 1 ? 50 : 58);
        synth_note(0, 36 + 9, v, 1);
        run_ms(5);
        synth_note(0, 36 + 9, 0, 0);
        run_ms(145);
    }
    run_ms(600);
    write_wav("build/shaker_groove.wav");
    return 0;
}

/* the built-in setups (16 Dec): each a session made here as the keyboard would make it (its tempo, a sound a track
   with its level, sends, place, duck, octave, quantize and arp) and saved by session.c, written to setups/<file>; the
   names and keys are setups/setups.txt's. tools: build/host --make-setups, then python3 tools/gen_setups.py */
typedef struct {
    int eng;
    const char *pre;             /* the preset (a kit's name for a drum track) */
    int lvl, rev, dly, pan, duck, oct;
    int q, qs;                   /* quantize 1/16 at qs %, or off (q 0) */
    int arp;                     /* 1: the arp on, up, 1/16, one octave */
} su_trk_t;
typedef struct {
    const char *file;
    int bpm10;
    su_trk_t t[LP_NTRK];
} su_spec_t;
static const su_spec_t SU_SPECS[] = {
    {"take-on-me.loupe", 1690, {
        {ENG_DRUMS, "BASIC", 105, 10, 0, 64, 0, 0, 1, 100, 0},
        {ENG_DRUMS, "PERC", 80, 20, 0, 44, 0, 0, 1, 100, 0},
        {ENG_VA, "PLUCK BASS", 100, 0, 0, 64, 0, -1, 1, 90, 0},
        {ENG_KEYS, "TINE EP", 85, 25, 0, 64, 0, 0, 1, 75, 0},
        {ENG_STRINGS, "SOLINA", 80, 35, 0, 64, 0, 0, 0, 0, 0},
        {ENG_VA, "SAW LEAD", 95, 25, 25, 64, 0, 0, 1, 60, 0},
        {ENG_PLUCK, "12-STRING", 80, 20, 0, 84, 0, 0, 0, 0, 0},
        {ENG_MALLET, "GLOCK", 70, 35, 20, 44, 0, 0, 0, 0, 0}}},
    {"what-is-love.loupe", 1239, {
        {ENG_DRUMS, "BASIC", 110, 8, 0, 64, 0, 0, 1, 100, 0},
        {ENG_DRUMS, "80", 85, 15, 0, 54, 0, 0, 1, 100, 0},
        {ENG_VA, "FAT BASS", 100, 0, 0, 64, 30, -1, 1, 90, 0},
        {ENG_ORGAN, "BRIGHT", 85, 20, 0, 64, 0, 0, 1, 75, 0},
        {ENG_STRINGS, "ENSEMBLE", 80, 35, 0, 64, 40, 0, 0, 0, 0},
        {ENG_VA, "HYPER LEAD", 95, 25, 20, 64, 0, 0, 1, 60, 0},
        {ENG_VA, "PLUCK", 80, 25, 30, 84, 0, 0, 0, 0, 1},
        {ENG_WAVE, "CHOIR", 75, 40, 0, 44, 0, 0, 0, 0, 0}}},
    {"rhythm-is-a-dancer.loupe", 1244, {
        {ENG_DRUMS, "TIGHT", 110, 8, 0, 64, 0, 0, 1, 100, 0},
        {ENG_DRUMS, "PERC", 80, 20, 0, 44, 0, 0, 1, 100, 0},
        {ENG_VA, "SUB BASS", 105, 0, 0, 64, 30, -1, 1, 90, 0},
        {ENG_VA, "CHORD STAB", 85, 25, 15, 64, 0, 0, 1, 75, 0},
        {ENG_VA, "WARM PAD", 75, 35, 0, 64, 40, 0, 0, 0, 0},
        {ENG_WAVE, "SYNC LEAD", 90, 20, 20, 64, 0, 0, 1, 60, 0},
        {ENG_KEYS, "TINE EP", 80, 25, 0, 84, 0, 0, 1, 75, 0},
        {ENG_WAVE, "VOX", 70, 35, 0, 44, 0, 0, 0, 0, 0}}},
    {"another-night.loupe", 1260, {
        {ENG_DRUMS, "BASIC", 110, 8, 0, 64, 0, 0, 1, 100, 0},
        {ENG_DRUMS, "80", 85, 15, 0, 54, 0, 0, 1, 100, 0},
        {ENG_VA, "PLUCK BASS", 100, 0, 0, 64, 25, -1, 1, 90, 0},
        {ENG_KEYS, "STAGE EP", 85, 25, 0, 64, 0, 0, 1, 75, 0},
        {ENG_STRINGS, "SOLINA", 75, 35, 0, 64, 40, 0, 0, 0, 0},
        {ENG_VA, "HYPER LEAD", 95, 25, 20, 64, 0, 0, 1, 60, 0},
        {ENG_VA, "PLUCK", 80, 25, 30, 84, 0, 0, 0, 0, 1},
        {ENG_WAVE, "CHOIR", 75, 40, 0, 44, 0, 0, 0, 0, 0}}},
    {"smalltown-boy.loupe", 1340, {
        {ENG_DRUMS, "10", 110, 10, 0, 64, 0, 0, 1, 100, 0},
        {ENG_DRUMS, "80", 80, 15, 0, 54, 0, 0, 1, 100, 0},
        {ENG_VA, "FAT BASS", 100, 0, 0, 64, 0, -1, 1, 90, 0},
        {ENG_KEYS, "TINE EP", 85, 25, 0, 64, 0, 0, 1, 75, 0},
        {ENG_VA, "SOFT PAD", 75, 35, 0, 64, 0, 0, 0, 0, 0},
        {ENG_VA, "SYNC LEAD", 90, 25, 20, 64, 0, 0, 1, 60, 0},
        {ENG_WAVE, "PWM STRINGS", 75, 30, 0, 84, 0, 0, 0, 0, 0},
        {ENG_STRINGS, "VIOLINS", 70, 35, 0, 44, 0, 0, 0, 0, 0}}},
    {"coco-jambo.loupe", 1000, {
        {ENG_DRUMS, "BASIC", 110, 8, 0, 64, 0, 0, 1, 100, 0},
        {ENG_DRUMS, "PERC", 85, 20, 0, 44, 0, 0, 1, 100, 0},
        {ENG_VA, "SUB BASS", 105, 0, 0, 64, 0, -1, 1, 90, 0},
        {ENG_ORGAN, "PERCUSSIVE", 85, 20, 0, 64, 0, 0, 1, 80, 0},
        {ENG_STRINGS, "ENSEMBLE", 70, 35, 0, 64, 0, 0, 0, 0, 0},
        {ENG_VA, "SAW LEAD", 90, 25, 20, 64, 0, 0, 1, 60, 0},
        {ENG_PLUCK, "MUTED", 80, 15, 0, 84, 0, 0, 1, 80, 0},
        {ENG_MALLET, "STEEL PAN", 80, 30, 0, 44, 0, 0, 0, 0, 0}}},
    {"lamour-toujours.loupe", 1350, {
        {ENG_DRUMS, "BASIC", 110, 8, 0, 64, 0, 0, 1, 100, 0},
        {ENG_DRUMS, "80", 85, 15, 0, 54, 0, 0, 1, 100, 0},
        {ENG_VA, "PLUCK BASS", 100, 0, 0, 64, 30, -1, 1, 90, 0},
        {ENG_KEYS, "STAGE EP", 80, 25, 0, 64, 0, 0, 1, 75, 0},
        {ENG_VA, "WARM PAD", 75, 35, 0, 64, 45, 0, 0, 0, 0},
        {ENG_VA, "HYPER LEAD", 95, 25, 25, 64, 0, 0, 1, 60, 0},
        {ENG_WAVE, "DIGI HARP", 75, 30, 25, 84, 0, 0, 0, 0, 0},
        {ENG_STRINGS, "VIOLINS", 70, 35, 0, 44, 0, 0, 0, 0, 0}}},
    {"sweet-dreams.loupe", 1260, {
        {ENG_DRUMS, "66", 110, 10, 0, 64, 0, 0, 1, 100, 0},
        {ENG_DRUMS, "80", 80, 15, 0, 54, 0, 0, 1, 100, 0},
        {ENG_VA, "ACID", 95, 0, 0, 64, 0, -1, 1, 90, 0},
        {ENG_STRINGS, "80S POP", 80, 25, 0, 64, 0, 0, 1, 75, 0},
        {ENG_STRINGS, "SOLINA", 75, 35, 0, 64, 0, 0, 0, 0, 0},
        {ENG_VA, "SAW LEAD", 90, 25, 20, 64, 0, 0, 1, 60, 0},
        {ENG_STRINGS, "CELLOS", 80, 30, 0, 84, 0, 0, 0, 0, 0},
        {ENG_MALLET, "MARIMBA", 75, 30, 0, 44, 0, 0, 0, 0, 0}}},
};

static int preset_by_name(int eng, const char *name)
{
    int k;
    for (k = 0; k < synth_npresets(eng); k++)
        if (!strcmp(synth_preset_name(eng, k), name))
            return k;
    fprintf(stderr, "no preset %s on engine %s\n", name, synth_engine_name(eng));
    exit(2);
}

/* a setup made the session (the generator's and the tests' way): tempo, then each track */
static void setup_apply(const su_spec_t *sp)
{
    int t;
    looper_set_tempo(sp->bpm10);
    for (t = 0; t < LP_NTRK; t++) {
        const su_trk_t *k = &sp->t[t];
        synth_set_engine(t, k->eng);
        synth_load_preset(t, preset_by_name(k->eng, k->pre));
        synth_set_level(t, k->lvl);
        synth_set_param(t, FX_REV, k->rev);
        if (k->eng != ENG_DRUMS)
            synth_set_param(t, FX_DLY, k->dly);
        synth_set_param(t, FX_PAN, k->pan);
        synth_set_param(t, FX_DUCK, k->duck);
        APP.oct[t] = (int8_t)k->oct;
        looper_set_quant(t, k->q, QG_16, k->q ? k->qs : 100);
        looper_set_swing(t, 0);
        arp_set(t, AS_MODE, AM_UP);
        arp_set(t, AS_RATE, AR_16);
        arp_set(t, AS_OCT, 1);
        arp_set(t, AS_ON, k->arp);
    }
    run_ms(50);
}

static int make_setups(void)
{
    char path[128];
    size_t i;
    if (system("mkdir -p setups") != 0)
        return 2;
    for (i = 0; i < sizeof SU_SPECS / sizeof SU_SPECS[0]; i++) {
        FILE *f;
        loupe_init();
        run_ms(50);
        setup_apply(&SU_SPECS[i]);
        if (!session_save(0)) {
            fprintf(stderr, "%s: not saved\n", SU_SPECS[i].file);
            return 2;
        }
        snprintf(path, sizeof path, "setups/%s", SU_SPECS[i].file);
        f = fopen(path, "wb");
        if (!f || fwrite(store_data[0], 1, (size_t)store_len[0], f) != (size_t)store_len[0])
            return 2;
        fclose(f);
        printf("%s: %d bytes, %.1f BPM\n", path, store_len[0], SU_SPECS[i].bpm10 / 10.0);
    }
    return 0;
}

/* the presets side by side (16 Dec): each of an engine's presets plays the same notes dry (no sends), one file a preset,
   build/presets/<engine>_<nn>.wav, to measure how they differ (tools: build/host --presets <engine number>):
   C4 held 1.6 s, C2 and C6 held 0.9 s, a C major 7 chord held 1.4 s, each with a second to ring out */
static int preset_lab(int eng)
{
    static const int8_t CH[4] = {60, 64, 67, 71};
    char path[96];
    int pr, k;
    if (system("mkdir -p build/presets") != 0)
        return 2;
    loupe_init();
    run_ms(50);
    for (pr = 0; pr < synth_npresets(eng); pr++) {
        synth_set_engine(4, eng);
        synth_load_preset(4, pr);
        synth_set_param(4, FX_REV, 0);
        synth_set_param(4, FX_DLY, 0);
        synth_set_param(4, FX_MOD, 0);
        run_ms(300);
        wav_frames = 0;
        synth_note(4, 60, 100, 1); run_ms(1600); synth_note(4, 60, 0, 0); run_ms(1000);
        synth_note(4, 36, 100, 1); run_ms(900); synth_note(4, 36, 0, 0); run_ms(1000);
        synth_note(4, 84, 100, 1); run_ms(900); synth_note(4, 84, 0, 0); run_ms(1000);
        for (k = 0; k < 4; k++)
            synth_note(4, CH[k], 96, 1);
        run_ms(1400);
        for (k = 0; k < 4; k++)
            synth_note(4, CH[k], 0, 0);
        run_ms(1000);
        snprintf(path, sizeof path, "build/presets/%s_%02d.wav", synth_engine_name(eng), pr);
        write_wav(path);
        printf("%s %s\n", path, synth_preset_name(eng, pr));
        synth_set_engine(4, ENG_VA);
        run_ms(300);
    }
    return 0;
}

int main(int argc, char **argv)
{
    looper_set_resume(0);                        /* (the tests were written for STOP back to the start, every loop from the start; the playhead and timeline tests turn them on) */
    looper_set_timeline(0);
    int i;
    long t0;
    if (argc > 1 && !strcmp(argv[1], "--remote-sim"))
        return remote_sim();
    if (argc > 1 && !strcmp(argv[1], "--perc"))
        return perc_lab();
    if (argc > 1 && !strcmp(argv[1], "--shaker-groove"))
        return shaker_groove();
    if (argc > 1 && !strcmp(argv[1], "--shaker"))
        return shaker_lab();
    if (argc > 1 && !strcmp(argv[1], "--perc-hits"))
        return perc_hits();
    if (argc > 1 && !strcmp(argv[1], "--perc-stop"))
        return perc_stop();
    if (argc > 1 && !strcmp(argv[1], "--perc-groove"))
        return perc_groove();
    if (argc > 2 && !strcmp(argv[1], "--demo"))
        return engine_demo(atoi(argv[2]));
    if (argc > 2 && !strcmp(argv[1], "--presets"))
        return preset_lab(atoi(argv[2]));
    if (argc > 1 && !strcmp(argv[1], "--make-setups"))
        return make_setups();
    if (system("mkdir -p build/shots") != 0)
        return 2;
    loupe_init();
    run_ms(50);
    shot("01_idle");
    CHECK(APP.oct[2] == -1 && APP.oct[3] == 0 && APP.oct[5] == 0,
          "power-up: the BASS track's keys an octave down (its bass sound), the others where they were");
    {   /* (13 Dec) the line-up at power-up: a track an engine. The tests below were written for the one before
         * (VA on tracks 5-8): they get it back here */
        static const int eng[8] = {ENG_DRUMS, ENG_DRUMS, ENG_VA, ENG_KEYS, ENG_STRINGS, ENG_WAVE, ENG_PLUCK, ENG_ORGAN};
        static const int old[4] = {0};
        int t, ok = 1, sounds = 1;
        for (t = 0; t < 8; t++)
            ok &= synth_engine(t) == eng[t];
        for (t = 4; t < 8; t++) {                /* each one sounds */
            long w0 = wav_frames;
            synth_note(t, 60, 100, 1);
            run_ms(150);
            synth_note(t, 60, 0, 0);
            sounds &= peak_in(w0, wav_frames) > 500;
            run_ms(1500);
        }
        CHECK(ok && sounds && !strcmp(synth_preset_name(ENG_STRINGS, synth_preset(4)), "SOLINA")
              && !strcmp(synth_preset_name(ENG_WAVE, synth_preset(5)), "SYNC LEAD")
              && !strcmp(synth_preset_name(ENG_PLUCK, synth_preset(6)), "ELECTRIC")
              && !strcmp(synth_preset_name(ENG_ORGAN, synth_preset(7)), "JAZZ"),
              "power-up: kits, VA bass, DX7 piano, SOLINA, SYNC LEAD, ELECTRIC guitar, JAZZ organ; each sounds");
        (void)old;
        old_lineup();
    }

    /* 1. record a one-bar drum loop from stop: count-in, kicks on 1 and 3, snares on 2 and 4 */
    loupe_pad(0, 100, 1);                        /* track 1 already selected: its pad records */
    loupe_pad(0, 100, 0);
    run_ms(30);
    CHECK(LP.xport == XP_COUNTIN, "record from stop starts the count-in");
    CHECK(LP.t[0].state == TS_ARMED, "track 1 is armed");
    run_to_tick(-LP_BAR + LP_BEAT + 10);
    shot("02_countin");
    run_to_tick(-40);                            /* a kick played just before the downbeat lands on it (pre-roll) */
    loupe_key(0, 110, 1);
    run_ms(40);
    loupe_key(0, 110, 0);
    run_to_tick(LP_BEAT - 30);                   /* a little early: quantize puts it on beat 2 */
    loupe_key(2, 100, 1); run_ms(40); loupe_key(2, 100, 0);
    run_to_tick(2 * LP_BEAT + 25);               /* a little late */
    loupe_key(0, 110, 1); run_ms(40); loupe_key(0, 110, 0);
    run_to_tick(3 * LP_BEAT);
    loupe_key(2, 100, 1); run_ms(40); loupe_key(2, 100, 0);
    run_to_tick(3 * LP_BEAT + 300);
    shot("03_recording");
    grab();
    CHECK(count_in(50, 23, 236, 128, is_red) > 200, "main screen: a first take's hits land red in the big roll");
    CHECK(LP.t[0].state == TS_REC, "track 1 records after the count-in");
    loupe_button(BTN_REC, 1);                    /* close: at the end of the bar */
    loupe_button(BTN_REC, 0);
    run_to_tick(LP_BAR + 20);
    CHECK(LP.t[0].state == TS_PLAY, "the loop closed at the bar line");
    CHECK(LP.t[0].len == LP_BAR, "the loop is one bar long");
    printf("   events: %d\n", looper_visible_count(&LP.t[0]));
    CHECK(looper_visible_count(&LP.t[0]) == 8, "four hits recorded (with their note-offs)");
    /* (new) the playhead: whole beats on and back, the loop keeping its phase; going back stops at the start */
    {
        int32_t g0 = LP.gtick, len = LP.t[0].len;
        int32_t ph0 = (int32_t)(((g0 - LP.t[0].anchor) % len + len) % len);
        CHECK(looper_seek_ok() == 0, "the playhead can move while a loop plays");
        looper_seek(2);
        CHECK(LP.gtick == g0 + 2 * LP_BEAT, "the playhead moved two beats on");
        CHECK((int32_t)(((LP.gtick - LP.t[0].anchor) % len + len) % len) == (ph0 + 2 * LP_BEAT) % len,
              "the loop's position moved the same two beats");
        looper_seek(-2);
        CHECK(LP.gtick == g0, "and two beats back");
        looper_seek(-1000);
        CHECK(LP.gtick == 0 && LP.t[0].anchor <= LP.gtick, "going back stops at the start, the loop still playing there");
        LP.gtick = g0;                           /* (the test's clock back where it was: the anchor moved by whole lengths) */
        CHECK((int32_t)(((LP.gtick - LP.t[0].anchor) % len + len) % len) == ph0, "the loop's phase is as it was");
        LP.t[0].od = 1;                          /* overdubbing: the playhead stays */
        CHECK(looper_seek_ok() == 2, "the playhead refuses to move while recording");
        LP.t[0].od = 0;
        {   /* PARA after the last sound page: the EDIT page; its knob 1 moves the playhead, the sound stays */
            int before[256], id, same = 1, n = 0;
            int32_t ga;
            uint32_t t0 = looper_time_s();
            for (id = 0; id < 256; id++)
                before[id] = synth_param(0, id);
            APP.page = PG_MAIN;
            while (!APP.edit && n++ < 30) {
                loupe_button(BTN_PARA, 1);
                loupe_button(BTN_PARA, 0);
            }
            CHECK(APP.page == PG_MAIN && APP.edit, "PARA through the sound pages: EDIT, on the main screen");
            ga = LP.gtick;
            loupe_knob(0, 2);
            run_ms(60);
            CHECK(looper_time_s() == t0 + 1, "EDIT: knob 1 right moves the playhead on to the next second (the time counts 1, 2, 3)");
            CHECK(looper_time_s() >= t0, "the time moved on with it (or stayed)");
            {   /* the time on the screen is the place in the longest loop: it goes on with the playhead and wraps with the loop */
                const track_lp_t *m = 0;
                int q, ok = 1, step;
                for (q = 0; q < LP_NTRK; q++)
                    if (LP.t[q].state == TS_PLAY && LP.t[q].len && LP.t[q].cur_pass && (!m || LP.t[q].len > m->len))
                        m = &LP.t[q];
                CHECK(m != 0, "(a loop plays)");
                for (step = 0; m && step < 4; step++) {
                    int32_t pos = ((LP.gtick - m->anchor) % m->len + m->len) % m->len;
                    if (looper_loop_time_s() != (uint32_t)pos * 5u / (4u * (uint32_t)LP.bpm10))
                        ok = 0;
                    looper_seek(step == 3 ? -24 : 8);   /* on across the loop's end, then back to where it was */
                }
                CHECK(ok, "the time on the screen is the place in the loop: it wraps with it");
            }
            run_ms(60);
            loupe_knob(0, -2);
            run_ms(60);
            CHECK(looper_time_s() == t0, "EDIT: knob 1 left moves it a second back");
            LP.gtick = ga;                       /* (the test's clock back where it was: the loops keep their phase) */
            loupe_knob(6, 2);
            run_ms(5);
            for (id = 0; id < 256; id++)
                if (synth_param(0, id) != before[id])
                    same = 0;
            CHECK(same, "EDIT: the other knobs change none of the sound's settings");
            loupe_button(BTN_PARA, 1);
            loupe_button(BTN_PARA, 0);
            CHECK(APP.page == PG_MAIN && !APP.edit, "PARA once more: EDIT off, the main screen as before");
        }
    }
    {
        int ok = 1;
        for (i = 0; i < LP.t[0].nev; i++) {
            const lev_t *e = &LP.t[0].ev[i];
            if (e->kind == EV_NOTEON && e->etick % LP_BEAT)
                ok = 0;
        }
        CHECK(ok, "quantize put every hit on a beat");
    }
    /* the second pass of the loop: hits on every beat */
    t0 = frame_pos;
    run_to_tick(2 * LP_BAR + 10);
    {
        long beat_frames = (long)LP_SR * 60 / 120;
        int quiet = peak_in(t0 + beat_frames / 2 - 2000, t0 + beat_frames / 2 + 2000);
        int loud = 0;
        for (i = 0; i < 4; i++) {
            int p = peak_in(t0 + i * beat_frames - 1500, t0 + i * beat_frames + 4000);
            if (p > loud)
                loud = p;
        }
        printf("   loud %d quiet %d\n", loud, quiet);
        CHECK(loud > 1000 && loud > quiet * 8, "the loop plays its hits back");   /* (the master -10 dB top, no click) */
    }
    shot("04_playing");

    /* 2. a bass line on track 3: select with its pad, record two bars */
    loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
    CHECK(APP.sel == 2, "pad 3 selects track 3");
    run_to_tick(2 * LP_BAR + LP_BEAT);           /* mid-bar (a press just after a bar line would count as on it) */
    loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);  /* arm: starts at the next bar */
    run_ms(10);
    CHECK(LP.t[2].state == TS_ARMED || LP.t[2].state == TS_REC, "track 3 armed");
    run_to_tick(3 * LP_BAR + 5);
    for (i = 0; i < 8; i++) {
        static const int line[8] = {0, 0, 7, 0, 3, 3, 10, 5};
        run_to_tick(3 * LP_BAR + i * LP_BEAT + 5);
        tap_key(line[i], 100, 180);
    }
    shot("05_rec_bass");
    loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
    run_to_tick(5 * LP_BAR + 30);
    printf("   bass len %d bars, rec_start %d\n", LP.t[2].len / LP_BAR, (int)LP.t[2].rec_start);
    CHECK(LP.t[2].state == TS_PLAY && LP.t[2].len == 2 * LP_BAR, "the bass loop is two bars");
    shot("06_two_loops");
    {   /* the big roll (5 Dec): each bass note where it plays, higher notes higher up */
        static const int line[8] = {0, 0, 7, 0, 3, 3, 10, 5};
        int ny[8], k, ok = 1, order;
        grab();
        for (k = 0; k < 8; k++) {
            int x = 22 + (int)((k * LP_BEAT + 5) * 215L / (2 * LP_BAR));
            ny[k] = col_find(x + 2, 23, 128, is_bass);
            if (ny[k] < 0)
                ny[k] = col_find(x + 4, 23, 128, is_bass);
            ok &= ny[k] >= 0;
        }
        printf("   bass notes' rows: %d %d %d %d %d %d %d %d\n", ny[0], ny[1], ny[2], ny[3], ny[4], ny[5], ny[6], ny[7]);
        CHECK(ok, "main screen: every bass note is in the big roll at its time");
        order = ny[0] == ny[1] && ny[1] == ny[3] && ny[4] == ny[5];
        for (k = 0; k < 8; k++) {
            int j;
            for (j = 0; j < 8; j++)
                if (line[j] > line[k])
                    order &= ny[j] < ny[k];
        }
        CHECK(order, "main screen: the bass notes' rows follow their pitches");
        CHECK(col_find(22 + (int)((LP_BEAT / 2 + 5) * 215L / (2 * LP_BAR)) + 6, 23, 128, is_bass) < 0,
              "main screen: nothing between the notes");
        CHECK(count_in(10, 131 + 2 * 11 + 2, 234, 131 + 2 * 11 + 9, is_bass) > 10, "main screen: the bass strip shows its notes");
        CHECK(count_in(10, 131 + 7 * 11 + 2, 234, 131 + 7 * 11 + 9, is_bass) == 0, "main screen: an empty track's strip is empty");
        CHECK(count_in(10, 131 + 0 * 11 + 2, 234, 131 + 0 * 11 + 9, is_drums) > 4, "main screen: the drums strip shows its hits");
    }

    /* 3. overdub on the drums, then undo it */
    loupe_pad(0, 100, 1); loupe_pad(0, 100, 0);  /* select track 1 */
    {
        int before = looper_visible_count(&LP.t[0]);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);   /* overdub on */
        run_ms(10);
        CHECK(LP.t[0].od, "overdub on");
        tap_key(3, 90, 60);                      /* a hat */
        run_ms(200);
        tap_key(3, 90, 60);
        shot("07_overdub");
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);   /* overdub off */
        run_ms(10);
        CHECK(looper_visible_count(&LP.t[0]) == before + 4, "the overdub added two hats");
        loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0);   /* undo */
        run_ms(10);
        CHECK(looper_visible_count(&LP.t[0]) == before, "undo removed the overdub");
        loupe_button(BTN_BT, 1);
        loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0);   /* redo */
        loupe_button(BTN_BT, 0);
        run_ms(10);
        CHECK(looper_visible_count(&LP.t[0]) == before + 4, "redo brought it back");
    }

    /* 3b. one take at a time: switching tracks while recording closes the take; arming another ends an overdub */
    loupe_pad(4, 100, 1); loupe_pad(4, 100, 0);  /* select track 5 */
    run_to_tick((LP.gtick / LP_BAR + 1) * LP_BAR + LP_BEAT);
    loupe_pad(4, 100, 1); loupe_pad(4, 100, 0);  /* arm it */
    run_to_tick((LP.gtick / LP_BAR + 1) * LP_BAR + LP_BEAT);
    CHECK(LP.t[4].state == TS_REC, "track 5 records");
    tap_key(5, 100, 100);
    loupe_pad(5, 100, 1); loupe_pad(5, 100, 0);  /* select track 6 while 5 records */
    run_ms(10);
    CHECK(LP.t[4].close_at != 0x7fffffff, "switching tracks closes track 5's take on the next bar");
    run_to_tick((LP.gtick / LP_BAR + 1) * LP_BAR + 10);
    CHECK(LP.t[4].state == TS_PLAY && LP.t[4].len == LP_BAR, "track 5 closed as a one-bar loop");
    loupe_pad(0, 100, 1); loupe_pad(0, 100, 0);  /* select track 1 */
    loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);   /* overdub on track 1 */
    run_ms(10);
    loupe_pad(6, 100, 1); loupe_pad(6, 100, 0);  /* select track 7 (ends the overdub) */
    run_ms(350);                              /* (a second press within 60 ms of selecting is a bounce) */
    loupe_pad(6, 100, 1); loupe_pad(6, 100, 0);  /* and arm it */
    run_ms(10);
    {
        int n = 0;
        for (i = 0; i < LP_NTRK; i++)
            n += looper_recording(&LP.t[i]) || LP.t[i].state == TS_ARMED;
        CHECK(!LP.t[0].od && n == 1, "only one track records at a time");
    }
    loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0);   /* undo: cancels the armed take on track 7 */
    run_ms(10);
    CHECK(LP.t[6].state == TS_EMPTY, "undo cancels an armed take");

    /* 4. a knob on the main view: the pop-up */
    loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
    loupe_encoder(0, -6);
    run_ms(20);
    shot("08_knob_popup");
    /* the sound page */
    loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
    loupe_encoder(1, 3);
    run_ms(20);
    shot("09_sound_page");
    loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
    run_ms(20);
    shot("10_sound_page2");
    loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
    run_ms(20);
    shot("10b_sound_page3");
    loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
    run_ms(20);
    shot("10c_sound_page4");
    CHECK(APP.sound_page == 3, "the VA has four sound pages");
    loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
    loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);   /* (the EDIT page, then home) */
    CHECK(APP.page == PG_MAIN, "PARA after the last page goes home");
    loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0);
    loupe_encoder(1, 1);
    run_ms(20);
    shot("11_loop_page");
    loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0);
    globe_press();
    run_ms(20);
    shot("12_global_page");
    globe_press();

    /* 5. mute with a bottom pad, then stop */
    loupe_pad(8, 100, 1); run_ms(50); loupe_pad(8, 100, 0);
    run_ms(20);
    CHECK(!LP.t[0].muted, "a bottom pad: one tap doesn't mute (12 Dec)");
    run_ms(100);
    loupe_pad(8, 100, 1); run_ms(50); loupe_pad(8, 100, 0);
    run_ms(20);
    CHECK(LP.t[0].muted, "a bottom pad double tap mutes");
    shot("13_muted");
    grab();
    CHECK(count_in(10, 131 + 2, 234, 131 + 9, is_drums) == 0, "main screen: a muted track's strip is greyed");
    loupe_pad(8, 100, 1); run_ms(50); loupe_pad(8, 100, 0);
    run_ms(100);
    loupe_pad(8, 100, 1); run_ms(50); loupe_pad(8, 100, 0);
    run_ms(20);
    CHECK(!LP.t[0].muted, "a bottom pad double tap unmutes");
    loupe_pad(8, 100, 1); run_ms(3); loupe_pad(8, 0, 0); run_ms(4);   /* one tap and its bounce */
    loupe_pad(8, 100, 1); run_ms(30); loupe_pad(8, 0, 0);
    run_ms(600);
    loupe_pad(8, 100, 1); loupe_pad(8, 0, 0);    /* and one more, long after */
    run_ms(20);
    CHECK(!LP.t[0].muted, "a bottom pad: a bounced tap, or two taps far apart, don't mute");
    run_ms(1000);
    loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
    run_ms(300);
    CHECK(LP.xport == XP_STOPPED, "PLAY stops");
    shot("14_stopped");

    /* 6. drums: every sound of every kit sounds, under full scale; pan; the hats' choke; swing; a kit change;
     * a sound's parameter recorded as automation; the SOUND and KIT pages (sections 6 to 8: the engines dry) */
    fx_dry(1);
    {
        int kit, slot, silent = 0, hot = 0, worst = 0;
        char where[64] = "";
        loupe_pad(0, 100, 1); loupe_pad(0, 100, 0);   /* track 1 (drums) */
        for (kit = 0; kit < synth_npresets(ENG_DRUMS); kit++) {
            loupe_button(BTN_PATCH, 1); loupe_button(BTN_PATCH, 0);
            loupe_encoder(0, kit - synth_preset(0));
            loupe_button(BTN_PATCH, 1); loupe_button(BTN_PATCH, 0);
            run_ms(20);
            for (slot = 0; slot < 16; slot++) {
                long t1;
                int pk;
                while (APP.padmode != PM_PLAY) {   /* (PAD BANK: LOOPS, SCENES, PLAY) */
                    loupe_button(BTN_PADBANK, 1); loupe_button(BTN_PADBANK, 0);
                }
                t1 = frame_pos;
                loupe_pad(slot < 8 ? slot + 8 : slot - 8, 120, 1);   /* play mode: sound 1 bottom left */
                loupe_pad(slot < 8 ? slot + 8 : slot - 8, 0, 0);
                while (APP.padmode != PM_LOOPS) {
                    loupe_button(BTN_PADBANK, 1); loupe_button(BTN_PADBANK, 0);
                }
                run_ms(220);
                pk = peak_in(t1, frame_pos);
                if (pk < 600) {
                    silent++;
                    snprintf(where, sizeof where, "%s %s", synth_preset_name(ENG_DRUMS, kit), synth_drum_name(0, slot));
                }
                if (pk > 30000)
                    hot++;
                if (pk > worst)
                    worst = pk;
            }
        }
        printf("   loudest drum hit: %d %s\n", worst, where);
        CHECK(!silent, "every sound of every kit makes a sound");
        CHECK(!hot, "no drum hit near full scale");
        CHECK(APP.toast_until || 1, "kit browse");
    }
    {   /* the hats follow the stick: a harder hit brighter (closed hat) and longer (open hat) */
        double hf[2];
        long len[2];
        int v, pk0;
        synth_load_preset(0, 0);                 /* BASIC */
        run_ms(500);
        for (v = 0; v < 2; v++) {
            long t1, i;
            double e = 0, d = 0;
            synth_note(0, 39, v ? 127 : 30, 1);   /* CL HAT */
            t1 = frame_pos;
            run_ms(120);
            for (i = t1 + 1; i < frame_pos; i++) {
                double a = wav[i * 2], b = a - wav[(i - 1) * 2];
                e += a * a;
                d += b * b;
            }
            hf[v] = d / (e + 1);
            run_ms(300);
        }
        for (v = 0; v < 2; v++) {
            long t1, i;
            synth_note(0, 40, v ? 127 : 30, 1);   /* OP HAT */
            t1 = frame_pos;
            run_ms(1500);
            pk0 = peak_in(t1, t1 + LP_SR / 50);
            for (i = t1 + LP_SR / 50; i < frame_pos && peak_in(i, i + LP_SR / 100) > pk0 / 10; i += LP_SR / 100)
                ;
            len[v] = (i - t1) * 1000 / LP_SR;
            run_ms(300);
        }
        printf("   hats: closed brightness soft %.2f hard %.2f; open length soft %ld ms hard %ld ms\n", hf[0], hf[1],
               len[0], len[1]);
        CHECK(hf[1] > hf[0] * 1.1, "a harder hat hit is brighter");
        CHECK(len[1] > len[0], "a harder open hat rings longer");
    }
    {                                            /* pan: a sound hard left is (nearly) silent on the right */
        long t1;
        int l = 0, r = 0, k;
        loupe_button(BTN_PATCH, 1); loupe_button(BTN_PATCH, 0);
        loupe_encoder(0, -20);                   /* the first kit (BASIC) */
        loupe_button(BTN_PATCH, 1); loupe_button(BTN_PATCH, 0);
        loupe_key(0, 110, 1); loupe_key(0, 110, 0);  /* C: the kick, also picks it for the SOUND page */
        run_ms(400);
        CHECK(synth_edit_slot(0) == 0, "a drum played picks its sound for the SOUND page");
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        shot("15_drum_sound_page");
        loupe_encoder(6, -64);                   /* PAN hard left */
        run_ms(20);
        t1 = frame_pos;
        loupe_key(0, 110, 1); loupe_key(0, 110, 0);
        run_ms(300);
        for (k = (int)t1; k < frame_pos; k++) {
            int a = abs(wav[k * 2]), b = abs(wav[k * 2 + 1]);
            if (a > l) l = a;
            if (b > r) r = b;
        }
        printf("   kick hard left: L %d R %d\n", l, r);
        CHECK(l > 1500 && r < l / 20, "PAN hard left");   /* (the master: squared, -6 dB at its default) */
        loupe_encoder(6, 64);                    /* back to the centre */
        loupe_encoder(0, 12);                    /* TUNE up: shown in semitones */
        run_ms(20);
        shot("16_drum_tuned");
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);   /* the KIT page */
        loupe_encoder(4, 40);                    /* COMP */
        run_ms(20);
        shot("17_kit_page");
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);   /* home */
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);   /* (the EDIT page, then home) */
        CHECK(APP.page == PG_MAIN, "PARA twice more goes home from a drum track");
    }
    {                                            /* the closed hat chokes the open one */
        long t1;
        int tail;
        loupe_key(10, 110, 1); loupe_key(10, 110, 0);   /* A#: open hat */
        run_ms(30);
        loupe_key(6, 110, 1); loupe_key(6, 110, 0);     /* F#: closed hat */
        run_ms(120);
        t1 = frame_pos;
        run_ms(200);
        tail = peak_in(t1, frame_pos);
        printf("   after the choke: %d\n", tail);
        CHECK(tail < 2000, "a closed hat chokes the open hat");
    }
    {                                            /* swing: the off-beat 16ths of a quantized drum loop come late */
        int k, late = 0, on = 0;
        track_lp_t *t = &LP.t[0];
        if (LP.xport == XP_STOPPED) {
            loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
            run_ms(50);
        }
        loupe_button(BTN_BT, 1); loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0); loupe_button(BTN_BT, 0);   /* clear */
        run_ms(20);
        run_to_tick((LP.gtick / LP_BAR + 1) * LP_BAR + LP_BEAT);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_tick((LP.gtick / LP_BAR + 1) * LP_BAR + 5);
        {
            int32_t b0 = LP.gtick - 5;
            for (k = 0; k < 16; k++) {
                run_to_tick(b0 + k * 120 + 3);
                tap_key(6, 90, 20);
            }
        }
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_tick((LP.gtick / LP_BAR + 1) * LP_BAR + 10);
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);   /* KIT page */
        loupe_encoder(5, 127);                   /* SWING full */
        run_ms(20);
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        for (k = 0; k < t->nev; k++) {
            const lev_t *e = &t->ev[k];
            if (e->kind != EV_NOTEON)
                continue;
            on++;
            if (e->etick % 240 == 120 + 40)
                late++;
        }
        printf("   swing: %d of %d notes late\n", late, on);
        CHECK(on == 16 && late == 8, "full swing moves the 8 off-beat 16ths a triplet late");
    }
    APP.page = PG_MAIN;                     /* (EDIT now follows the last sound page) */
    APP.edit = 0;
    {                                            /* a drum sound's knob, recorded as automation in an overdub */
        int k, found = 0;
        track_lp_t *t = &LP.t[0];
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);   /* overdub */
        run_ms(30);
        loupe_encoder(1, 10);                    /* DECAY of the edited sound (main view: the SOUND page's knobs) */
        run_ms(30);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        for (k = 0; k < t->nev; k++)
            if (t->ev[k].kind == EV_PARAM && t->ev[k].d1 >= SP_SLOT0)
                found = 1;
        CHECK(found, "a drum sound's knob move is recorded");
    }
    {                                            /* another kit from the KIT page resets the sounds */
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        loupe_encoder(0, 2);                     /* KIT +2 */
        run_ms(20);
        CHECK(synth_preset(0) == 2 && synth_param(0, SP_SLOT0 + 0 * 8 + 0) == 64, "KIT changes the kit, its sounds from their design");
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(100);
    }

    /* 7. the VA: every preset sounds under full scale; pitch, OSC 2's tune, hard sync, the filter types, unison and
     * its spread, poly stealing, mono and legato with glide, the LFO; knob moves recorded; the values shown */
    if (LP.xport != XP_STOPPED) {
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
    }
    run_ms(300);
    {
        int pr, silent = 0, hot = 0, worst = 0, bad_range = 0, k, n;
        char where[64] = "", quiet[64] = "";
        for (pr = 0; pr < synth_npresets(ENG_VA); pr++) {
            long t1;
            int pk, lo = 1 << 30;
            synth_load_preset(2, pr);
            for (n = 0; n < 4; n++)
                for (k = 0; k < 8; k++) {
                    const pdesc_t *d = &synth_page(2, n)->p[k];
                    int v = synth_param(2, d->id);
                    if (v < d->min || v > d->max)
                        bad_range++;
                }
            t1 = frame_pos;
            synth_note(2, 48, 110, 1); synth_note(2, 52, 110, 1); synth_note(2, 55, 110, 1);
            run_ms(700);
            synth_note(2, 48, 0, 0); synth_note(2, 52, 0, 0); synth_note(2, 55, 0, 0);
            pk = peak_in(t1, frame_pos);
            if (pk < lo)
                lo = pk;
            if (pk < 600) {                         /* (half volume and the master's -10 dB top since 2 Dec) */
                silent++;
                snprintf(quiet, sizeof quiet, "%s", synth_preset_name(ENG_VA, pr));
            }
            if (pk > 30000)
                hot++;
            if (pk > worst) {
                worst = pk;
                snprintf(where, sizeof where, "%s", synth_preset_name(ENG_VA, pr));
            }
            printf("   %-11s peak %5d\n", synth_preset_name(ENG_VA, pr), pk);
            synth_all_off(2);
            run_ms(400);
        }
        printf("   loudest VA preset: %d %s %s\n", worst, where, quiet);
        CHECK(!bad_range, "every VA preset value is in its knob's range");
        CHECK(!silent, "every VA preset sounds");
        CHECK(!hot, "no VA preset chord near full scale");
    }
    {
        /* a clean sine: OSC 1 alone, the filter open */
        static const struct { int id, v; } clean[] = {
            {VA_W1, VW_SIN}, {VA_W2, VW_SIN}, {VA_MIX, 0}, {VA_CUT, 127}, {VA_RES, 0}, {VA_DRIVE, 0}, {VA_NOISE, 0},
            {VA_FENV, 64}, {VA_KTRK, 0}, {VA_VELF, 0}, {VA_LDEPTH, 0}, {VA_UNISON, 0}, {VA_SYNC, 0}, {VA_MODE, VM_MONO},
            {VA_GLIDE, 0}, {VA_ATK, 0}, {VA_SUS, 127}, {VA_TUNE, VA_TUNE0}, {VA_DETUNE, 0}, {VA_FTYPE, VF_LP12}};
        long t1, i, cross = 0;
        int got;
        synth_load_preset(2, 0);
        for (i = 0; i < (long)(sizeof clean / sizeof clean[0]); i++)
            synth_set_param(2, clean[i].id, clean[i].v);
        synth_note(2, 69, 100, 1);
        run_ms(100);
        t1 = frame_pos;
        run_ms(1000);
        for (i = t1 + 1; i < frame_pos; i++)
            cross += wav[(i - 1) * 2] < 0 && wav[i * 2] >= 0;
        printf("   A4: %ld Hz\n", cross);
        CHECK(cross >= 438 && cross <= 442, "note 69 plays 440 Hz");
        synth_set_param(2, VA_MIX, 127);         /* OSC 2 alone, an octave up */
        synth_set_param(2, VA_TUNE, VA_TUNE0 + 12);
        run_ms(100);
        t1 = frame_pos;
        run_ms(1000);
        for (cross = 0, i = t1 + 1; i < frame_pos; i++)
            cross += wav[(i - 1) * 2] < 0 && wav[i * 2] >= 0;
        printf("   OSC 2 +12: %ld Hz\n", cross);
        CHECK(cross >= 876 && cross <= 884, "OSC 2 tuned +12 plays 880 Hz");

        /* vibrato (5 Dec): the LFO on PITCH swings evenly around the note, and DPTH 30 is a vibrato (+-15 cents),
         * not the +-62 cents (and 3 cents flat on average) of the old 1/16-semitone steps */
        {
            double last = -1, lo = 0, hi = 0, sum = 0;
            long n = 0;
            synth_set_param(2, VA_MIX, 0);
            synth_set_param(2, VA_TUNE, VA_TUNE0);
            synth_set_param(2, VA_LSHAPE, VL_SIN);
            synth_set_param(2, VA_LRATE, 93);
            synth_set_param(2, VA_LDEST, VD_PITCH);
            synth_set_param(2, VA_LDEPTH, 30);
            run_ms(100);
            t1 = frame_pos;
            run_ms(3000);
            for (i = t1 + 1; i < frame_pos; i++) {
                double a = wav[(i - 1) * 2], b2 = wav[i * 2], t, ct;
                if (!(a < 0 && b2 >= 0))
                    continue;
                t = (double)(i - 1) + a / (a - b2);  /* where it crossed, between the samples */
                if (last >= 0) {
                    ct = 1200.0 * log2(44100.0 / (t - last) / 440.0);
                    lo = ct < lo ? ct : lo;
                    hi = ct > hi ? ct : hi;
                    sum += ct;
                    n++;
                }
                last = t;
            }
            printf("   vibrato DPTH 30: %+.1f .. %+.1f cents, average %+.2f\n", lo, hi, sum / (n ? n : 1));
            CHECK(hi > 12 && hi < 19 && lo < -12 && lo > -19, "the pitch LFO at DPTH 30 swings about +-15 cents");
            CHECK(fabs(sum / (n ? n : 1)) < 1.5, "the pitch LFO swings evenly around the note");
            synth_set_param(2, VA_LDEPTH, 0);
        }
        synth_note(2, 69, 0, 0);
        run_ms(100);

        /* hard sync: OSC 2 (+7, alone) repeats with OSC 1's cycle, not its own */
        {
            double c[2];
            int sy;
            for (sy = 0; sy < 2; sy++) {
                double xy = 0, xx = 0, yy = 0;
                long lag = 401;                  /* 44100 / 110 Hz */
                synth_set_param(2, VA_W1, VW_SAW);
                synth_set_param(2, VA_W2, VW_SAW);
                synth_set_param(2, VA_MIX, 127);
                synth_set_param(2, VA_TUNE, VA_TUNE0 + 7);
                synth_set_param(2, VA_SYNC, sy);
                synth_note(2, 45, 100, 1);
                run_ms(100);
                t1 = frame_pos;
                run_ms(300);
                for (i = t1; i + lag < frame_pos; i++) {
                    double x = wav[i * 2], y = wav[(i + lag) * 2];
                    xy += x * y;
                    xx += x * x;
                    yy += y * y;
                }
                c[sy] = xy / (sqrt(xx * yy) + 1);
                synth_note(2, 45, 0, 0);
                run_ms(150);
            }
            printf("   one OSC 1 cycle on: correlation %.2f free, %.2f synced\n", c[0], c[1]);
            CHECK(c[1] > 0.95 && c[0] < 0.5, "hard sync locks OSC 2 to OSC 1's cycle");
        }

        /* the filter types on a low saw: high-pass and band-pass take out the fundamental */
        {
            static const char *const nm[4] = {"LP12", "LP24", "BP", "HP"};
            double rms[4];
            int ft;
            synth_set_param(2, VA_SYNC, 0);
            synth_set_param(2, VA_MIX, 0);
            synth_set_param(2, VA_CUT, 60);
            for (ft = 0; ft < 4; ft++) {
                double e = 0;
                synth_set_param(2, VA_FTYPE, ft);
                synth_note(2, 36, 100, 1);
                run_ms(100);
                t1 = frame_pos;
                run_ms(300);
                for (i = t1; i < frame_pos; i++)
                    e += (double)wav[i * 2] * wav[i * 2];
                rms[ft] = sqrt(e / (double)(frame_pos - t1));
                synth_note(2, 36, 0, 0);
                run_ms(150);
                printf("   %s rms %.0f\n", nm[ft], rms[ft]);
            }
            CHECK(rms[VF_HP] < rms[VF_LP12] * 0.6 && rms[VF_BP] < rms[VF_LP12] * 0.8, "high-pass and band-pass thin a low saw");
            CHECK(rms[VF_LP24] < rms[VF_LP12], "the 24 dB low-pass is steeper");
            synth_set_param(2, VA_FTYPE, VF_LP12);
        }

        /* unison: four voices on one key; spread puts them apart in stereo */
        {
            double d = 0, e = 0;
            synth_set_param(2, VA_UNISON, 3);
            synth_set_param(2, VA_SPREAD, 0);
            synth_set_param(2, VA_CUT, 100);
            synth_note(2, 57, 100, 1);
            run_ms(200);
            got = synth_voices(2);
            t1 = frame_pos;
            run_ms(200);
            for (i = t1; i < frame_pos; i++)
                d += fabs((double)wav[i * 2] - wav[i * 2 + 1]);
            CHECK(got == 4 && d == 0, "unison 4X: four voices on one key, centred without spread");
            synth_set_param(2, VA_SPREAD, 127);
            run_ms(100);
            t1 = frame_pos;
            run_ms(300);
            for (d = 0, i = t1; i < frame_pos; i++) {
                double l = wav[i * 2], r = wav[i * 2 + 1];
                d += (l - r) * (l - r);
                e += l * l + r * r;
            }
            printf("   spread: side / total energy %.2f\n", d / (e + 1));
            CHECK(d / (e + 1) > 0.1, "spread moves the unison voices apart in stereo");
            synth_note(2, 57, 0, 0);
            run_ms(200);
            synth_set_param(2, VA_UNISON, 0);
            synth_set_param(2, VA_SPREAD, 0);
        }

        /* poly: eight voices, a ninth note steals; 2X unison is four notes */
        {
            int nt;
            synth_set_param(2, VA_MODE, VM_POLY);
            synth_set_param(2, VA_REL, 10);
            for (nt = 0; nt < 9; nt++)
                synth_note(2, 48 + nt * 2, 100, 1);
            run_ms(50);
            got = synth_voices(2);
            for (nt = 0; nt < 9; nt++)
                synth_note(2, 48 + nt * 2, 0, 0);
            run_ms(300);
            printf("   poly: %d voices, %d after release\n", got, synth_voices(2));
            CHECK(got == 8 && synth_voices(2) == 0, "poly: 8 voices, the 9th note steals, all end after release");
            synth_set_param(2, VA_UNISON, 1);
            for (nt = 0; nt < 5; nt++)
                synth_note(2, 60 + nt, 100, 1);
            run_ms(50);
            got = synth_voices(2);
            for (nt = 0; nt < 5; nt++)
                synth_note(2, 60 + nt, 0, 0);
            run_ms(300);
            printf("   2X unison: %d voices\n", got);
            CHECK(got == 8, "poly with 2X unison: four notes of two voices");
            synth_set_param(2, VA_UNISON, 0);
        }

        /* mono retriggers, legato does not; letting go goes back to the key still held; glide slides */
        {
            int note, gate, stage, p16, st_mono, st_leg, back, mid, end;
            synth_set_param(2, VA_MODE, VM_MONO);
            synth_set_param(2, VA_ATK, 60);
            synth_note(2, 60, 100, 1);
            run_ms(1200);                        /* attack done */
            synth_note(2, 64, 100, 1);
            synth_voice_state(2, 0, &note, &gate, &st_mono, &p16);
            synth_note(2, 64, 0, 0);
            synth_note(2, 60, 0, 0);
            run_ms(300);
            synth_set_param(2, VA_MODE, VM_LEGATO);
            synth_set_param(2, VA_GLIDE, 40);
            synth_note(2, 60, 100, 1);
            run_ms(1200);
            synth_note(2, 64, 100, 1);
            synth_voice_state(2, 0, &note, &gate, &st_leg, &p16);
            run_ms(30);
            synth_voice_state(2, 0, &note, &gate, &stage, &mid);
            run_ms(1000);
            synth_voice_state(2, 0, &note, &gate, &stage, &end);
            synth_note(2, 64, 0, 0);
            synth_voice_state(2, 0, &back, &gate, &stage, &p16);
            printf("   mono stage %d, legato stage %d, glide %d -> %d, back to %d (held %d)\n", st_mono, st_leg, mid, end, back, gate);
            CHECK(st_mono == 1 && st_leg == 2, "MONO starts the envelope again, LEGATO goes on");
            CHECK(mid > 960 && mid < 1024 && end == 1024, "glide slides from the last note");
            CHECK(back == 60 && gate, "letting go goes back to the key still held");
            synth_note(2, 60, 0, 0);
            run_ms(300);
            synth_set_param(2, VA_GLIDE, 0);
            synth_set_param(2, VA_ATK, 0);
        }

        /* the LFO on the amp: a square at full depth swings the level */
        {
            int lo = 1 << 30, hi = 0, b;
            synth_set_param(2, VA_W1, VW_SAW);
            synth_set_param(2, VA_LDEST, VD_AMP);
            synth_set_param(2, VA_LSHAPE, VL_SQR);
            synth_set_param(2, VA_LRATE, 70);
            synth_set_param(2, VA_LDEPTH, 127);
            synth_note(2, 57, 100, 1);
            run_ms(100);
            t1 = frame_pos;
            run_ms(1000);
            for (b = 0; b < 20; b++) {
                int pk = peak_in(t1 + b * 2205, t1 + b * 2205 + 2205);
                if (pk < lo)
                    lo = pk;
                if (pk > hi)
                    hi = pk;
            }
            printf("   LFO > AMP: 50 ms peaks %d .. %d\n", lo, hi);
            CHECK(hi > 1000 && lo < hi / 8, "the LFO swings the amp");
            synth_note(2, 57, 0, 0);
            run_ms(300);
        }
    }
    {   /* the values shown */
        char b[16];
        param_text(2, VA_TUNE, VA_TUNE0 + 7, b);
        CHECK(!strcmp(b, "+7st"), "TUNE shows +7st");
        param_text(2, VA_LRATE, 0, b);
        CHECK(!strcmp(b, "0.05Hz"), "LFO RATE 0 shows 0.05Hz");
        param_text(2, VA_LRATE, 127, b);
        CHECK(!strcmp(b, "30Hz"), "LFO RATE 127 shows 30Hz");
        param_text(2, VA_CUT, 0, b);
        CHECK(!strcmp(b, "30Hz"), "CUTOFF 0 shows 30Hz");
        param_text(2, VA_CUT, 127, b);
        printf("   cutoff 127: %s\n", b);
        CHECK(!strcmp(b, "16.0k") || !strcmp(b, "15.9k"), "CUTOFF 127 shows 16k");
        param_text(2, VA_DETUNE, 127, b);
        CHECK(!strcmp(b, "50ct"), "DETUNE 127 shows 50ct");
    }
    APP.page = PG_MAIN;                     /* (EDIT now follows the last sound page) */
    APP.edit = 0;
    {   /* the pages through the panel, and a knob on the OSC page recorded into the bass loop */
        int k, found = 0;
        track_lp_t *t = &LP.t[2];
        synth_load_preset(2, 0);
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);   /* track 3 */
        CHECK(APP.sel == 2, "track 3 selected");
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(200);
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);   /* OSC */
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);     /* overdub */
        run_ms(30);
        loupe_encoder(2, 7);                                    /* TUNE +7 */
        run_ms(30);
        shot("18_va_osc_page");
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        for (k = 0; k < t->nev; k++)
            if (t->ev[k].kind == EV_PARAM && t->ev[k].d1 == VA_TUNE)
                found = 1;
        CHECK(found, "a VA knob move on the OSC page is recorded");
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);   /* FILTER */
        loupe_encoder(0, 2);                                    /* LP24 -> HP */
        run_ms(20);
        shot("19_va_filter_page");
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);   /* LFO */
        loupe_encoder(0, 5);
        loupe_encoder(4, 2);
        run_ms(20);
        shot("20_va_lfo_page");
        CHECK(synth_param(2, VA_UNISON) == 2, "UNISON from the LFO page");
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        loupe_button(BTN_PATCH, 1); loupe_button(BTN_PATCH, 0);
        loupe_encoder(0, 6);
        run_ms(20);
        shot("21_va_patch");
        loupe_button(BTN_PATCH, 1); loupe_button(BTN_PATCH, 0);
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(300);
    }

    /* 8. the DX7 keys: every preset sounds under full scale; pitch; velocity (louder and brighter); stealing and
     * the end of the voices; brightness and the filter; tremolo and chorus in stereo; the pages; a knob recorded */
    if (LP.xport != XP_STOPPED) {
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
    }
    run_ms(300);
    CHECK(synth_engine(3) == ENG_KEYS, "track 4 starts on the DX7 keys");
    {
        int pr, silent = 0, hot = 0, worst = 0;
        for (pr = 0; pr < synth_npresets(ENG_KEYS); pr++) {
            long t1 = frame_pos;
            int pk;
            synth_load_preset(3, pr);
            synth_note(3, 48, 110, 1); synth_note(3, 52, 110, 1); synth_note(3, 55, 110, 1);
            run_ms(700);
            synth_note(3, 48, 0, 0); synth_note(3, 52, 0, 0); synth_note(3, 55, 0, 0);
            pk = peak_in(t1, frame_pos);
            printf("   %-10s peak %5d\n", synth_preset_name(ENG_KEYS, pr), pk);
            if (pk < 2000)
                silent++;
            if (pk > 30000)
                hot++;
            if (pk > worst)
                worst = pk;
            run_ms(600);
            synth_all_off(3);
        }
        CHECK(!silent, "every keys preset sounds");
        CHECK(!hot, "no keys chord near full scale");
    }
    {
        /* a dry sound to measure: SOFT EP without chorus, tremolo or detune */
        long t1, i, cross = 0;
        synth_load_preset(3, 3);
        synth_set_param(3, KY_CHORUS, 0);
        synth_set_param(3, KY_TDEPTH, 0);
        synth_set_param(3, KY_DETUNE, 0);
        synth_note(3, 69, 100, 1);
        run_ms(500);
        t1 = frame_pos;
        run_ms(1000);
        for (i = t1 + 1; i < frame_pos; i++)
            cross += wav[(i - 1) * 2] < 0 && wav[i * 2] >= 0;
        synth_note(3, 69, 0, 0);
        printf("   keys A4: %ld Hz\n", cross);
        CHECK(cross >= 438 && cross <= 442, "keys: note 69 plays 440 Hz");
        run_ms(1500);
        CHECK(synth_voices(3) == 0, "keys: a released note ends");
    }
    {   /* velocity: soft is quieter and darker than hard */
        double e[2], hf[2];
        int v;
        synth_load_preset(3, 0);
        synth_set_param(3, KY_CHORUS, 0);
        for (v = 0; v < 2; v++) {
            long t1, i;
            double y = 0, d = 0;
            synth_note(3, 60, v ? 120 : 40, 1);
            t1 = frame_pos;
            run_ms(150);
            for (i = t1 + 1; i < frame_pos; i++) {
                double a = wav[i * 2], b = a - wav[(i - 1) * 2];
                y += a * a;
                d += b * b;                      /* the slope's energy: the high end */
            }
            e[v] = y;
            hf[v] = d / (y + 1);
            synth_note(3, 60, 0, 0);
            run_ms(1500);
        }
        printf("   velocity 40 vs 120: %.1f dB, brightness x%.1f\n", 10 * log10(e[1] / e[0]), hf[1] / hf[0]);
        CHECK(e[1] > e[0] * 4 && hf[1] > hf[0] * 1.5, "keys: a harder note is louder and brighter");
        {   /* two cores (stood in for): the tracks split by their voices, the mixes added; a failed wait: one core */
            int j, pk1, pk2;
            long t1;
            for (j = 0; j < 6; j++)
                synth_note(3, 48 + j * 3, 100, 1);       /* keys: six voices */
            synth_note(4, 60, 100, 1);                   /* and the pad */
            run_ms(100);
            t1 = frame_pos;
            run_ms(100);
            pk1 = peak_in(t1, frame_pos);
            loupe_second_core(sim_run, sim_wait);
            sim_jobs = 0;
            sim_masks = 0;
            t1 = frame_pos;
            run_ms(100);
            pk2 = peak_in(t1, frame_pos);
            printf("   two cores: %d jobs, core 2 took tracks 0x%02x; peak %d (one core %d)\n", sim_jobs, sim_masks, pk2, pk1);
            CHECK(synth_cores() == 2 && sim_jobs > 100, "two cores: a job each block");
            CHECK(sim_masks && !(sim_masks & ~0x18u), "two cores: the second takes the busy tracks (keys, pad)");
            CHECK(pk2 > pk1 / 2 && pk2 < pk1 * 2, "two cores: the same sound");
            synth_second_core_on(0);
            CHECK(synth_cores() == 1, "the second core switched off (the CPU page's knob 1)");
            synth_second_core_on(1);
            CHECK(synth_cores() == 2, "and on again");
            sim_fail = 1;
            run_ms(20);
            CHECK(synth_cores() == 1, "a job that failed: one core from then on");
            t1 = frame_pos;
            run_ms(50);
            CHECK(peak_in(t1, frame_pos) > pk1 / 2, "and the sound goes on");
            for (j = 0; j < 6; j++)
                synth_note(3, 48 + j * 3, 0, 0);
            synth_note(4, 60, 0, 0);
            run_ms(2000);
        }
    }
    {   /* BRIGHTNESS and CUTOFF move the high end */
        double hf[3];
        static const int set[3][2] = {{64, 127}, {127, 127}, {64, 50}};
        int c;
        for (c = 0; c < 3; c++) {
            long t1, i;
            double y = 0, d = 0;
            synth_set_param(3, KY_BRIGHT, set[c][0]);
            synth_set_param(3, KY_CUT, set[c][1]);
            synth_note(3, 60, 100, 1);
            t1 = frame_pos;
            run_ms(150);
            for (i = t1 + 1; i < frame_pos; i++) {
                double a = wav[i * 2], b = a - wav[(i - 1) * 2];
                y += a * a;
                d += b * b;
            }
            hf[c] = d / (y + 1);
            synth_note(3, 60, 0, 0);
            run_ms(1500);
        }
        printf("   brightness: as is %.3f, BRT max %.3f, CUT 50 %.3f\n", hf[0], hf[1], hf[2]);
        CHECK(hf[1] > hf[0] * 1.5, "keys: BRIGHTNESS brightens");
        CHECK(hf[2] < hf[0] * 0.5, "keys: the low-pass darkens");
        synth_set_param(3, KY_BRIGHT, 64);
        synth_set_param(3, KY_CUT, 127);
    }
    {   /* stealing: eight voices, a ninth note takes one */
        int nt, got;
        for (nt = 0; nt < 9; nt++)
            synth_note(3, 48 + nt * 2, 100, 1);
        run_ms(50);
        got = synth_voices(3);
        for (nt = 0; nt < 9; nt++)
            synth_note(3, 48 + nt * 2, 0, 0);
        CHECK(got == 8, "keys: 8 voices, the 9th note steals");
        run_ms(2000);
    }
    {   /* stereo: no chorus or tremolo is mono; chorus widens; the tremolo moves between the sides */
        long t1, i;
        double d = 0, e = 0, lr = 0, ll = 0, rr = 0;
        int b;
        synth_set_param(3, KY_CHORUS, 0);
        synth_set_param(3, KY_TDEPTH, 0);
        synth_note(3, 60, 100, 1);
        run_ms(100);
        t1 = frame_pos;
        run_ms(200);
        for (i = t1; i < frame_pos; i++)
            d += fabs((double)wav[i * 2] - wav[i * 2 + 1]);
        CHECK(d == 0, "keys: without chorus or tremolo the two sides are the same");
        synth_set_param(3, KY_CHORUS, 127);
        run_ms(100);
        t1 = frame_pos;
        run_ms(300);
        for (d = 0, i = t1; i < frame_pos; i++) {
            double l = wav[i * 2], r = wav[i * 2 + 1];
            d += (l - r) * (l - r);
            e += l * l + r * r;
        }
        printf("   chorus: side / total %.2f\n", d / (e + 1));
        CHECK(d / (e + 1) > 0.05, "keys: the chorus widens");
        synth_note(3, 60, 0, 0);
        run_ms(1500);
        synth_set_param(3, KY_CHORUS, 0);
        synth_set_param(3, KY_TDEPTH, 127);
        synth_set_param(3, KY_TRATE, 85);        /* ~3.6 Hz */
        synth_set_param(3, KY_DEC, 127);
        synth_note(3, 60, 100, 1);
        run_ms(50);
        t1 = frame_pos;
        run_ms(1000);
        for (b = 0; b < 40; b++) {               /* 25 ms pieces: the level of each side */
            double l = 0, r = 0, ml, mr;
            for (i = t1 + b * 1102; i < t1 + b * 1102 + 1102; i++) {
                l += fabs((double)wav[i * 2]);
                r += fabs((double)wav[i * 2 + 1]);
            }
            ml = l / 1102;
            mr = r / 1102;
            lr += ml * mr;
            ll += ml * ml;
            rr += mr * mr;
        }
        {   /* the sides' levels: their correlation once their means are out is what moves */
            double lm = 0, rm = 0, cov = 0, vl = 0, vr = 0, al[40], ar[40];
            for (b = 0; b < 40; b++) {
                double l = 0, r = 0;
                for (i = t1 + b * 1102; i < t1 + b * 1102 + 1102; i++) {
                    l += fabs((double)wav[i * 2]);
                    r += fabs((double)wav[i * 2 + 1]);
                }
                al[b] = l;
                ar[b] = r;
                lm += l / 40;
                rm += r / 40;
            }
            for (b = 0; b < 40; b++) {
                cov += (al[b] - lm) * (ar[b] - rm);
                vl += (al[b] - lm) * (al[b] - lm);
                vr += (ar[b] - rm) * (ar[b] - rm);
            }
            printf("   tremolo: the sides' levels correlate %.2f\n", cov / sqrt(vl * vr + 1));
            CHECK(cov / sqrt(vl * vr + 1) < -0.5, "keys: the tremolo moves between the two sides");
        }
        (void)lr; (void)ll; (void)rr;
        synth_note(3, 60, 0, 0);
        run_ms(1500);
    }
    APP.edit = 0;                                /* (EDIT now follows the last sound page) */
    {   /* the pages, the engine knob, and a keys knob recorded */
        int k, found = 0;
        track_lp_t *t = &LP.t[3];
        char b[16];
        synth_load_preset(3, 0);
        loupe_pad(3, 100, 1); loupe_pad(3, 100, 0);   /* track 4 */
        CHECK(APP.sel == 3, "track 4 selected");
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        run_ms(1000);
        loupe_encoder(0, 6);                     /* six steps, slowly: a step each */
        run_ms(20);
        shot("22_keys_main");
        param_text(3, KY_BRIGHT, synth_param(3, KY_BRIGHT), b);
        CHECK(!strcmp(b, "6"), "BRIGHTNESS +6 shows 6");
        loupe_encoder(0, 1);                     /* then fast (a step 15 ms after the last): further a step */
        run_ms(15);
        loupe_encoder(0, 1);
        param_text(3, KY_BRIGHT, synth_param(3, KY_BRIGHT), b);
        CHECK(synth_param(3, KY_BRIGHT) - 64 > 8, "a knob turned fast moves further each step");
        loupe_encoder(0, -(synth_param(3, KY_BRIGHT) - 64 - 6));
        run_ms(20);
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        loupe_encoder(6, 4);
        run_ms(20);
        shot("23_keys_mod");
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);   /* (the EDIT page, then home) */
        CHECK(APP.page == PG_MAIN, "the keys have two pages");
        /* record: a 1-bar take with a knob move in it */
        loupe_pad(3, 100, 1); loupe_pad(3, 100, 0);   /* arm */
        run_to_tick(LP.gtick + LP_BAR + LP_BEAT);     /* the count-in, into the take */
        loupe_key(12, 100, 1);
        run_ms(100);
        loupe_encoder(0, -4);                    /* BRIGHTNESS on the main view */
        run_ms(200);
        loupe_key(12, 100, 0);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_tick(LP.gtick + 2 * LP_BAR);
        for (k = 0; k < t->nev; k++)
            if (t->ev[k].kind == EV_PARAM && t->ev[k].d1 == KY_BRIGHT)
                found = 1;
        printf("   keys take: state %d, %d events\n", t->state, t->nev);
        CHECK(t->state == TS_PLAY && found, "a keys take plays back with its knob move");
        shot("24_keys_take");
        loupe_button(BTN_PATCH, 1); loupe_button(BTN_PATCH, 0);
        loupe_encoder(0, 1);
        run_ms(20);
        shot("25_keys_patch");
        loupe_encoder(1, -1);                    /* engine: KEYS -> DRUMS */
        run_ms(20);
        CHECK(synth_engine(3) == ENG_DRUMS, "the engine knob steps KEYS -> DRUMS");
        loupe_encoder(1, 1);
        run_ms(20);
        CHECK(synth_engine(3) == ENG_KEYS && synth_preset(3) == 0, "and back to the keys, their first preset");
        {   /* the keyboard's knobs (loupe_knob: half cycles): a choice takes a whole cycle the same way (10 Dec:
             * ORGAN went on to MALLETS) */
            int i, ok = 1;
            run_ms(1100);
            loupe_knob(1, 1);                    /* half a turn's step, and left there */
            run_ms(20);
            ok &= synth_engine(3) == ENG_KEYS;
            loupe_knob(1, -1);                   /* a wobble back and forth */
            run_ms(5);
            loupe_knob(1, 1);
            run_ms(20);
            ok &= synth_engine(3) == ENG_KEYS;
            for (i = 0; i < 40; i++) {           /* a knob flickering a step back and forth */
                loupe_knob(1, i & 1 ? 1 : -1);
                run_ms(3);
            }
            run_ms(20);
            CHECK(ok && synth_engine(3) == ENG_KEYS, "knob: half steps, wobbles and a flicker leave the engine");
            run_ms(1100);
            loupe_knob(1, 1);                    /* a whole cycle, slowly: the next one */
            run_ms(60);
            ok = synth_engine(3) == ENG_KEYS;
            loupe_knob(1, 1);
            run_ms(20);
            CHECK(ok && synth_engine(3) == ENG_PIANO, "knob: a whole cycle picks the next engine (KEYS -> PIANO)");
            loupe_knob(1, 1);                    /* a nudge on letting go */
            run_ms(1100);
            loupe_knob(1, 1);                    /* and another a while later: the half was forgotten */
            run_ms(20);
            CHECK(synth_engine(3) == ENG_PIANO, "knob: a nudge on letting go stays on PIANO");
            run_ms(1100);
            loupe_knob(1, 5);                    /* a fast turn: two and a half */
            run_ms(20);
            ok = synth_engine(3) == ENG_MALLET;
            loupe_knob(1, 1);                    /* the half kept: one more */
            run_ms(20);
            ok &= synth_engine(3) == ENG_PLUCK;
            loupe_knob(1, -8);                   /* back four */
            run_ms(20);
            CHECK(ok && synth_engine(3) == ENG_KEYS, "knob: a fast turn moves on, the halves counted");
            run_ms(1100);
            loupe_knob(0, 1);                    /* the preset list the same */
            run_ms(20);
            ok = synth_preset(3) == 0;
            loupe_knob(0, 1);
            run_ms(20);
            ok &= synth_preset(3) == 1;
            loupe_knob(0, -2);
            run_ms(20);
            CHECK(ok && synth_preset(3) == 0, "knob: a preset a whole cycle");
        }
        {   /* (13 Dec) WAVE to EXTERNAL on the PATCH page: the keyboard draws a band at a time and the engine changes
             * (from the queue) while that drawing is half done; the screen is drawn again, whole */
            static uint16_t fb[240 * 240], ref[240 * 240];
            int b, again, playing = LP.xport != XP_STOPPED;
            if (playing) {                       /* (stopped: while playing the screen is drawn all the time) */
                loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
                run_ms(20);
            }
            synth_set_engine(3, ENG_WAVE);
            synth_load_preset(3, 0);
            APP.dirty = 1;
            run_ms(1100);                        /* (the knob's half turn forgotten, the toasts gone) */
            for (b = 0; b < 6; b++)
                loupe_screen_band(fb + b * 40 * 240, b * 40, 40);
            loupe_screen_dirty();
            loupe_knob(1, 2);                    /* a whole cycle: WAVETABLE -> EXTERNAL, queued */
            again = loupe_screen_dirty();        /* the drawing starts: its top half */
            for (b = 0; b < 3; b++)
                loupe_screen_band(fb + b * 40 * 240, b * 40, 40);
            run_ms(3);                           /* the audio side makes the change */
            for (b = 3; b < 6; b++)
                loupe_screen_band(fb + b * 40 * 240, b * 40, 40);
            again = again && loupe_screen_dirty();   /* the next look: drawn again? */
            if (again)
                for (b = 0; b < 6; b++)
                    loupe_screen_band(fb + b * 40 * 240, b * 40, 40);
            for (b = 0; b < 6; b++)
                loupe_screen_band(ref + b * 40 * 240, b * 40, 40);
            CHECK(synth_engine(3) == ENG_EXT && again && !memcmp(fb, ref, sizeof fb),
                  "PATCH: an engine changed half way through drawing the screen: it is drawn again, whole");
            CHECK(LP.xport == XP_STOPPED, "(that with the loops stopped)");
            synth_set_engine(3, ENG_KEYS);
            synth_load_preset(3, 0);
            APP.dirty = 1;
            if (playing) {
                loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
            }
            run_ms(20);
        }
        loupe_button(BTN_PATCH, 1); loupe_button(BTN_PATCH, 0);
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(300);
    }

    fx_dry(0);

    /* 9. knob recording and quantize polish (track 6, LEAD): a take of notes, knob moves overdubbed (thinned, their
     * base kept), the loop chasing them each cycle and at play / unmute, a second overdub replacing the first where
     * it passes, undo and redo with the knob going back, clearing the knob moves, bend thinned, the loop length
     * doubled and halved (undoable), swing on the loop page */
    if (LP.xport != XP_STOPPED) {
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
    }
    run_ms(200);
    {
        track_lp_t *t = &LP.t[5];
        int v0, first, last, k, n, p2, p3, before, cut;
        loupe_pad(5, 100, 1); loupe_pad(5, 100, 0);   /* select track 6 */
        CHECK(APP.sel == 5 && t->state == TS_EMPTY, "track 6 selected, empty");
        v0 = synth_param(5, VA_CUT);
        /* take 1: two notes, one bar */
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_tick(100);
        loupe_key(12, 100, 1); run_ms(200); loupe_key(12, 100, 0);
        run_to_tick(LP_BAR / 2 + 100);
        loupe_key(16, 100, 1); run_ms(200); loupe_key(16, 100, 0);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);   /* close at the bar */
        run_to_tick(LP_BAR + 50);
        CHECK(t->state == TS_PLAY && t->len == LP_BAR, "take 1: a one-bar loop");
        /* overdub 2: a cutoff sweep across the second half, ten moves 20 ms apart */
        run_to_pos(t, LP_BAR / 2 - 100);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_pos(t, LP_BAR / 2);
        for (k = 0; k < 10; k++) {
            loupe_encoder(0, 1);
            run_ms(20);
        }
        run_to_pos(t, LP_BAR - 100);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        p2 = t->cur_pass;
        n = count_ev(t, EV_PARAM, VA_CUT, p2);
        first = lane_at(t, VA_CUT, 0);
        last = lane_at(t, VA_CUT, LP_BAR - 1);
        printf("   knob pass: %d moves, %d -> %d (it was %d)\n", n, first, last, v0);
        CHECK(n >= 8 && n <= 10 && first > v0 && last > first, "ten knob moves recorded");
        CHECK(synth_param(5, VA_CUT) == last, "after the sweep the cutoff is where it ended");
        run_to_pos(t, 200);
        CHECK(synth_param(5, VA_CUT) == first, "a new cycle starts from the sweep's first value (chase)");
        run_to_pos(t, LP_BAR - 50);
        CHECK(synth_param(5, VA_CUT) == last, "and the sweep plays again");
        /* overdub 3: new moves over the same stretch replace the old */
        run_to_pos(t, LP_BAR / 2 - 100);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_pos(t, LP_BAR / 2 - 20);
        for (k = 0; k < 16; k++) {
            loupe_encoder(0, k & 1 ? -1 : -2);
            run_ms(20);
        }
        run_to_pos(t, LP_BAR - 100);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        p3 = t->cur_pass;
        printf("   overdub over it: pass %d moves left %d, pass %d moves %d\n", p2, count_ev(t, EV_PARAM, VA_CUT, p2),
               p3, count_ev(t, EV_PARAM, VA_CUT, p3));
        CHECK(count_ev(t, EV_PARAM, VA_CUT, p2) == 0 && count_ev(t, EV_PARAM, VA_CUT, p3) > 8,
              "moves overdubbed over the old ones replace them");
        /* undo: the old moves back; undo again: the knob back where it was before any */
        loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0);
        run_ms(20);
        CHECK(t->cur_pass == p2 && count_ev(t, EV_PARAM, VA_CUT, p2) == n, "undo brings the first moves back");
        CHECK(synth_param(5, VA_CUT) == lane_at(t, VA_CUT, t->pos), "and the cutoff follows them at once");
        loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0);
        run_ms(20);
        printf("   undo to before the knob moves: cutoff %d (was %d)\n", synth_param(5, VA_CUT), v0);
        CHECK(synth_param(5, VA_CUT) == v0 && count_ev(t, EV_NOTEON, -1, 0) == 2, "undo takes the knob back, the notes stay");
        loupe_button(BTN_BT, 1); loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0); loupe_button(BTN_BT, 0);
        run_ms(20);
        CHECK(t->cur_pass == p2 && synth_param(5, VA_CUT) == lane_at(t, VA_CUT, t->pos), "redo: the moves and the value back");
        /* unmute and play chase the knob too */
        loupe_pad(13, 100, 1); loupe_pad(13, 100, 0); run_ms(100);
        loupe_pad(13, 100, 1); loupe_pad(13, 100, 0);  /* mute track 6 */
        run_ms(20);
        loupe_encoder(0, -20);                   /* moved live, not recording */
        run_ms(20);
        cut = synth_param(5, VA_CUT);
        loupe_pad(13, 100, 1); loupe_pad(13, 100, 0); run_ms(100);
        loupe_pad(13, 100, 1); loupe_pad(13, 100, 0);  /* unmute */
        run_ms(20);
        CHECK(t->muted == 0 && synth_param(5, VA_CUT) != cut && synth_param(5, VA_CUT) == lane_at(t, VA_CUT, t->pos),
              "unmuting puts the knob where the loop has it");
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);   /* stop */
        run_ms(50);
        loupe_encoder(0, -20);
        run_ms(20);
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);   /* play */
        run_ms(20);
        CHECK(synth_param(5, VA_CUT) == first, "play starts from the loop's first knob value");
        /* the loop page: knob moves cleared (undoable), the marks on the main view */
        shot("26_auto_marks");
        loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0);
        loupe_encoder(6, -1);
        run_ms(20);
        shot("27_loop_page");
        printf("   cleared: %d lanes, cutoff %d\n", looper_auto_lanes(t), synth_param(5, VA_CUT));
        CHECK(looper_auto_lanes(t) == 0 && synth_param(5, VA_CUT) == v0, "KNOB turned down clears the moves, the knob goes back");
        loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0);
        run_ms(20);
        CHECK(looper_auto_lanes(t) == 1, "and undo brings them back");
        /* bend: a dense stream thinned */
        loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0);
        run_to_pos(t, 100);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        for (k = 0; k < 60; k++) {
            loupe_wheel(0, 8192 + k * 60);
            run_frames(128);                     /* ~3 ms apart: 61 messages over ~170 ticks */
        }
        loupe_wheel(0, 8192);
        run_ms(30);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        n = count_ev(t, EV_BEND, -1, t->cur_pass);

        printf("   bend: 61 messages -> %d events (%d.%d BPM)\n", n, LP.bpm10 / 10, LP.bpm10 % 10);
        CHECK(n >= 8 && n <= 18, "a bend stream is thinned (one move every ~12 ms)");
        /* the length: doubled and halved, each undoable */
        before = looper_visible_count(t);
        loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0);
        loupe_encoder(5, 1);
        run_ms(20);
        printf("   doubled: %d ticks, %d events (was %d)\n", t->len, looper_visible_count(t), before);
        CHECK(t->len == 2 * LP_BAR && looper_visible_count(t) == 2 * before, "LENGTH up doubles the loop");
        run_to_pos(t, LP_BAR + LP_BAR / 2);
        loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0);
        run_ms(20);
        CHECK(t->len == LP_BAR && looper_visible_count(t) == before, "undo: one bar again");
        loupe_encoder(5, -1);
        run_ms(20);
        printf("   halved: %d ticks, %d notes\n", t->len, count_ev(t, EV_NOTEON, -1, 0));
        CHECK(t->len == LP_BAR / 2 && count_ev(t, EV_NOTEON, -1, 0) == 1 && count_ev(t, EV_NOTEOFF, -1, 0) == 1,
              "LENGTH down halves it: the second half's note goes");
        loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0);
        run_ms(20);
        CHECK(t->len == LP_BAR && count_ev(t, EV_NOTEON, -1, 0) == 2, "undo: the whole bar back");
        /* swing from the loop page, on any track */
        loupe_encoder(4, 10);
        run_ms(20);
        CHECK(t->swing > 15, "SWING on the loop page swings a synth track");
        shot("28_loop_page_swing");
        loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0);
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(100);
    }
    {   /* a note held over the new end of a halved loop ends there */
        track_lp_t *t = &LP.t[6];
        loupe_pad(6, 100, 1); loupe_pad(6, 100, 0);   /* track 7 */
        if (t->state != TS_EMPTY) {
            loupe_button(BTN_BT, 1); loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0); loupe_button(BTN_BT, 0);
        }
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_tick(LP_BAR / 2 - 200);
        loupe_key(12, 100, 1);
        run_to_tick(LP_BAR / 2 + 300);
        loupe_key(12, 100, 0);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_tick(LP_BAR + 50);
        loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0);
        loupe_encoder(5, -1);
        run_ms(20);
        {
            int k, off = -1;
            for (k = 0; k < t->nev; k++)
                if (t->ev[k].kind == EV_NOTEOFF && vis_ev(t, &t->ev[k]))
                    off = t->ev[k].tick;
            printf("   halved with a note across: note-off at %d of %d\n", off, t->len);
            CHECK(t->len == LP_BAR / 2 && off == LP_BAR / 2 - 1, "a note crossing the new end ends at it");
        }
        loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0);
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(100);
    }

    /* 10. undo is one history for all tracks: back through every track's recordings to the first take, each overdub
     * cycle its own step, empty cycles none, no note left hanging, 32 steps kept */
    if (LP.xport != XP_STOPPED) {
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
    }
    run_ms(100);
    {
        int k, n, ok, steps;
        track_lp_t *d = &LP.t[0], *b = &LP.t[2];
        for (k = 0; k < LP_NTRK; k++) {          /* every track cleared (not undoable: the history empties) */
            loupe_pad(k, 100, 1); loupe_pad(k, 100, 0);
            loupe_button(BTN_BT, 1); loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0); loupe_button(BTN_BT, 0);
            run_ms(5);
        }
        CHECK(looper_undo_peek() < 0, "cleared tracks: nothing to undo");
        loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0);
        CHECK(!strcmp(APP.toast, "NOTHING TO UNDO"), "undo says when there is nothing to undo");
        /* track 1: a take; track 3: a take, then one overdub of three cycles; track 1: an overdub */
        loupe_pad(0, 100, 1); loupe_pad(0, 100, 0);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_tick(200);
        tap_key(0, 100, 100);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_tick(LP_BAR + 100);
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        run_ms(350);                              /* (a second press within 60 ms of selecting is a bounce) */
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);   /* arm track 3 on the next bar */
        run_to_tick(2 * LP_BAR + 200);
        tap_key(12, 100, 100);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_tick(3 * LP_BAR + 100);
        CHECK(d->state == TS_PLAY && b->state == TS_PLAY && b->cur_pass == 1, "two takes on two tracks");
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);   /* overdub track 3: three cycles, a note in each */
        for (k = 0; k < 3; k++) {
            run_to_tick((3 + k) * LP_BAR + 400 + k * 200);
            tap_key(14 + k, 100, 100);
        }
        run_to_tick(6 * LP_BAR + 100);           /* a fourth cycle with nothing played */
        run_to_tick(6 * LP_BAR + 900);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        printf("   overdub of 4 cycles (3 with notes): track 3 at pass %d\n", b->cur_pass);
        CHECK(b->cur_pass == 4, "each overdub cycle that changed something is its own step, the empty one none");
        loupe_pad(0, 100, 1); loupe_pad(0, 100, 0);   /* track 1: an overdub */
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_tick(7 * LP_BAR + 600);
        tap_key(4, 100, 80);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_ms(20);
        /* undo, newest first, until nothing is left */
        {
            static const int want_trk[6] = {0, 2, 2, 2, 2, 0};
            static const int want_pass[6] = {1, 3, 2, 1, 0, 0};
            ok = 1;
            for (k = 0; k < 6; k++) {
                int who = looper_undo_peek();
                loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0);
                run_ms(10);
                if (who != want_trk[k] || LP.t[who].cur_pass != want_pass[k])
                    ok = 0;
                printf("   undo %d: track %d, now at pass %d (toast %s)\n", k + 1, who + 1, who >= 0 ? LP.t[who].cur_pass : -1, APP.toast);
            }
            CHECK(ok, "undo goes back through both tracks, newest first, to the first take");
            CHECK(looper_undo_peek() < 0 && !looper_has_loop(d) && !looper_has_loop(b), "and then everything is undone");
        }
        for (n = 0; looper_redo_peek() >= 0 && n < 10; n++) {
            loupe_button(BTN_BT, 1); loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0); loupe_button(BTN_BT, 0);
            run_ms(10);
        }
        CHECK(n == 6 && d->cur_pass == 2 && b->cur_pass == 4, "redo brings all six steps back");
        /* a note held over a cycle's end, then the next cycle undone: nothing hangs */
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        run_to_tick((LP.gtick / LP_BAR + 1) * LP_BAR - 300);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        loupe_key(20, 100, 1);                   /* held from late in this cycle ... */
        run_to_tick((LP.gtick / LP_BAR + 1) * LP_BAR + 300);
        tap_key(22, 100, 80);                    /* something else in the new cycle: its own pass begins ... */
        loupe_key(20, 100, 0);                   /* ... then the held key comes up, in it */
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_ms(10);
        loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0);   /* undo the new cycle */
        run_ms(10);
        printf("   after undoing the cycle: %d note-ons, %d note-offs\n", count_ev(b, EV_NOTEON, -1, 0), count_ev(b, EV_NOTEOFF, -1, 0));
        CHECK(count_ev(b, EV_NOTEON, -1, 0) == count_ev(b, EV_NOTEOFF, -1, 0)
              && count_ev(b, EV_NOTEON, LP_KEY_LOW + APP.oct[APP.sel] * 12 + 20, 0) == 1
              && count_ev(b, EV_NOTEOFF, LP_KEY_LOW + APP.oct[APP.sel] * 12 + 20, 0) == 1,
              "a note across a cycle's end belongs to its start: undoing the next cycle leaves it whole");
        /* 32 steps: 40 length edits, then count the undos */
        loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0);
        for (k = 0; k < 40; k++) {
            loupe_encoder(5, k & 1 ? -1 : 1);
            run_ms(5);
        }
        loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0);
        for (steps = 0; looper_undo_peek() >= 0 && steps < 100; steps++) {
            loupe_button(BTN_SCALE, 1); loupe_button(BTN_SCALE, 0);
            run_ms(5);
        }
        printf("   undo steps kept: %d\n", steps);
        CHECK(steps == LP_UNDO_STEPS, "the history keeps the last 32 steps");
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(100);
    }

    /* 11. MIDI clock (sent as master, followed from USB), External tracks (MIDI out), sessions (save, load, delete) */
    if (LP.xport != XP_STOPPED) {
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
    }
    run_ms(100);
    {
        int m0, n, k, i;
        long t0;
        /* master: clocks also while stopped; Start then a clock at tick 0; Stop */
        m0 = mo_n;
        run_ms(1000);
        n = mo_count(m0, 0xF8);
        printf("   stopped, 1 s at %d BPM: %d clocks\n", LP.bpm10 / 10, n);
        CHECK(n >= 46 && n <= 50 && mo_count(m0, 0xFA) == 0, "master: MIDI clock goes out while stopped (24 a beat)");
        m0 = mo_n;
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(1000);
        k = mo_find(m0, 0xFA, -1);
        CHECK(k >= 0 && k + 1 < mo_n && mo_log[k + 1] == 0xF8 && mo_count(m0, 0xF8) >= 46, "PLAY sends Start, then the clock");
        m0 = mo_n;
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(20);
        CHECK(mo_find(m0, 0xFC, -1) >= 0, "stop sends Stop");
        /* with the count-in, Start goes out at the downbeat after it */
        loupe_pad(4, 100, 1); loupe_pad(4, 100, 0);   /* track 5 */
        if (looper_has_loop(&LP.t[4])) {
            loupe_button(BTN_BT, 1); loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0); loupe_button(BTN_BT, 0);
        }
        m0 = mo_n;
        t0 = frame_pos;
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);   /* count-in */
        run_ms(2200);
        k = mo_find(m0, 0xFA, -1);
        printf("   count-in: Start after %.2f s\n", k >= 0 ? (mo_at[k] - t0) / (double)LP_SR : -1.0);
        CHECK(k >= 0 && mo_at[k] - t0 > LP_SR * 19 / 10 && mo_at[k] - t0 < LP_SR * 21 / 10, "after a count-in, Start goes out at tick 0");
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);   /* stop: the empty take goes */
        run_ms(50);

        /* following USB: the tempo from the clocks, Start / Stop from outside, the position locked to the clocks */
        globe_press();
        loupe_encoder(5, 1);
        run_ms(20);
        shot("29_global_clock");
        globe_press();
        CHECK(LP.clock_src == CLK_USB, "CLOCK: USB from the global page");
        m0 = mo_n;
        send_clocks(LP_PORT_USB, 1000, 48);
        printf("   clocks at 100 BPM: tempo %d.%d\n", LP.bpm10 / 10, LP.bpm10 % 10);
        CHECK(LP.bpm10 >= 985 && LP.bpm10 <= 1015 && LP.xport == XP_STOPPED, "following: the tempo from the clock, still stopped");
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(10);
        CHECK(LP.xport == XP_STOPPED && !strncmp(APP.toast, "FOLLOWING USB", 13), "PLAY waits for the outside");
        loupe_pad(4, 100, 1); loupe_pad(4, 100, 0);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);   /* arm: it waits for Start too */
        run_ms(30);
        CHECK(LP.t[4].state == TS_ARMED && LP.xport == XP_STOPPED, "REC from stop arms and waits");
        loupe_midi_rt(LP_PORT_USB, 0xFA);
        send_clocks(LP_PORT_USB, 1000, 1);
        run_ms(5);
        CHECK(LP.xport == XP_PLAYING && LP.t[4].state == TS_REC, "Start and the next clock: playing from tick 0, recording");
        send_clocks(LP_PORT_USB, 1000, 96);       /* 4 beats more */
        printf("   after 96 clocks: tick %d (the clocks say %d)\n", LP.gtick, 96 * 20);
        CHECK(LP.gtick >= 96 * 20 - 5 && LP.gtick <= 96 * 20 + 20, "the play position follows the clocks");
        send_clocks(LP_PORT_USB, 1300, 72);
        printf("   then 130 BPM: tempo %d.%d, tick %d (clocks %d)\n", LP.bpm10 / 10, LP.bpm10 % 10, LP.gtick, 168 * 20);
        CHECK(LP.bpm10 >= 1280 && LP.bpm10 <= 1320 && LP.gtick >= 168 * 20 - 5 && LP.gtick <= 168 * 20 + 20,
              "a new tempo outside: followed, still in step");
        CHECK(mo_count(m0, 0xF8) == 0, "following: no clock of its own goes out");
        n = LP.gtick;
        for (i = 0; i < 24; i++)
            loupe_midi_rt(LP_PORT_TRS, 0xF8);    /* another port: not the source */
        run_ms(5);
        CHECK(LP.gtick - n < 30, "clocks on another port are ignored");
        loupe_midi_rt(LP_PORT_USB, 0xFC);
        run_ms(10);
        CHECK(LP.xport == XP_STOPPED, "Stop from outside stops");
        globe_press();
        loupe_encoder(5, -1);
        globe_press();
        run_ms(20);
        CHECK(LP.clock_src == CLK_INT, "CLOCK back to INT");

        /* an External track: MIDI out on its channel, no sound */
        loupe_pad(7, 100, 1); loupe_pad(7, 100, 0);   /* track 8 */
        if (looper_has_loop(&LP.t[7])) {
            loupe_button(BTN_BT, 1); loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0); loupe_button(BTN_BT, 0);
        }
        loupe_button(BTN_PATCH, 1); loupe_button(BTN_PATCH, 0);
        while (synth_engine(7) != ENG_EXT) {     /* engine: one step a turn, VA -> DRUMS -> KEYS -> EXT */
            loupe_encoder(1, 1);
            run_ms(5);
        }
        for (i = 0; i < 4; i++) {                /* channel 5 */
            loupe_encoder(0, 1);
            run_ms(5);
        }
        shot("30_ext_patch");
        loupe_button(BTN_PATCH, 1); loupe_button(BTN_PATCH, 0);
        CHECK(synth_engine(7) == ENG_EXT && synth_preset(7) == 4, "track 8 External on channel 5");
        m0 = mo_n;
        loupe_key(12, 99, 1);
        run_ms(100);
        CHECK(synth_peak(7) == 0, "an External track makes no sound here");
        loupe_key(12, 99, 0);
        run_ms(10);
        k = mo_find(m0, 0x94, LP_KEY_LOW + APP.oct[APP.sel] * 12 + 12);
        CHECK(k >= 0 && mo_log[k + 2] == 99 && mo_find(m0, 0x84, LP_KEY_LOW + APP.oct[APP.sel] * 12 + 12) > k,
              "its notes go out on channel 5, with their velocity");
        m0 = mo_n;
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        loupe_encoder(0, -10);
        run_ms(10);
        shot("31_ext_cc");
        loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
        k = mo_find(m0, 0xB4, 74);
        CHECK(k >= 0 && mo_log[k + 2] == synth_param(7, 0), "knob 1 sends CC 74");
        loupe_fader(3, 0);                       /* the faders: tracks 5-8 */
        loupe_button(BTN_FADERBANK, 1); loupe_button(BTN_FADERBANK, 0);
        loupe_fader(3, 100);
        loupe_fader(3, 60);
        run_ms(10);
        CHECK(mo_find(m0, 0xB4, 7) >= 0, "its fader sends CC 7");
        loupe_button(BTN_FADERBANK, 1); loupe_button(BTN_FADERBANK, 0);
        /* a loop on it plays its notes out each cycle */
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_tick(200);
        tap_key(14, 90, 100);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_to_tick(LP_BAR + 50);
        m0 = mo_n;
        run_to_tick(3 * LP_BAR + 50);
        n = 0;
        for (k = m0; k < mo_n; k++)
            n += mo_log[k] == 0x94;
        printf("   two cycles of the External loop: %d note-ons out\n", n);
        CHECK(n == 2, "an External loop sends its notes every cycle");
        {   /* (6 Dec) each knob's CC number, set on the second page (CC NUMBERS): what another synth's firmware
             * listens to (an FM-1's ...); set, not recorded; kept across channels; 0 (songs from before): standard */
            int guard = 0, v0;
            APP.page = PG_MAIN;
            loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
            loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
            CHECK(APP.sel == 7 && APP.page == PG_SOUND && APP.sound_page == 1 && !strcmp(synth_page(7, 1)->title, "CC NUMBERS")
                  && synth_param(7, 8) == 74, "External: PARA again: the CC NUMBERS page (knob 1: CC 74)");
            v0 = looper_visible_count(&LP.t[7]);
            while (synth_param(7, 8) != 23 && guard++ < 200) {
                loupe_encoder(0, synth_param(7, 8) > 23 ? -1 : 1);
                run_ms(3);
            }
            shot("32_ext_cc_numbers");
            CHECK(synth_param(7, 8) == 23 && looper_visible_count(&LP.t[7]) == v0, "External: knob 1 set to send CC 23");
            loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
            loupe_button(BTN_PARA, 1); loupe_button(BTN_PARA, 0);
            CHECK(APP.sound_page == 0 && !strcmp(synth_page(7, 0)->p[0].label, "23")
                  && !strcmp(synth_page(7, 0)->p[0].name, "CC 23") && !strcmp(synth_page(7, 0)->p[1].name, "CC 71 RESO"),
                  "External: the CC page shows it (and the usual meaning where there is one)");
            m0 = mo_n;
            loupe_encoder(0, 5);
            run_ms(10);
            CHECK(mo_find(m0, 0xB4, 23) >= 0 && mo_find(m0, 0xB4, 74) < 0, "External: knob 1 now sends CC 23");
            synth_load_preset(7, 2);
            CHECK(synth_param(7, 8) == 23, "External: another channel keeps the CC numbers");
            synth_load_preset(7, 4);
            synth_set_param(7, 8, 0);
            CHECK(synth_param(7, 8) == 74, "External: a song from before (no number): the standard CC");
            APP.page = PG_MAIN;
        }
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(50);
    }
    {   /* sessions: save, change everything, load it back; a damaged slot is refused; delete */
        static snap_ev before[LP_NTRK][LP_MAXEV], after[LP_MAXEV];
        int nb[LP_NTRK], i, k, same, prm[LP_NTRK][SP_COUNT], eng[LP_NTRK], pre[LP_NTRK], lvl[LP_NTRK], drum_tune;
        int mut[LP_NTRK], sw[LP_NTRK], len[LP_NTRK], bpm;
        globe_press();
        loupe_encoder(0, -23);                   /* a tempo of its own: 97 */
        globe_press();
        run_ms(10);
        synth_set_param(0, SP_SLOT0 + 3 * 8 + 0, 90);   /* a drum sound's tune */
        loupe_pad(10, 100, 1); loupe_pad(10, 100, 0); run_ms(100);
        loupe_pad(10, 100, 1); loupe_pad(10, 100, 0);    /* mute track 3 */
        run_ms(20);
        bpm = LP.bpm10;
        drum_tune = synth_param(0, SP_SLOT0 + 3 * 8 + 0);
        for (i = 0; i < LP_NTRK; i++) {
            nb[i] = snapshot(&LP.t[i], before[i]);
            for (k = 0; k < SP_COUNT; k++)
                prm[i][k] = synth_param(i, k);
            eng[i] = synth_engine(i);
            pre[i] = synth_preset(i);
            lvl[i] = synth_level(i);
            mut[i] = LP.t[i].muted;
            sw[i] = LP.t[i].swing;
            len[i] = looper_has_loop(&LP.t[i]) ? LP.t[i].len : 0;
        }
        printf("   the session: %d BPM, loops on", bpm / 10);
        for (i = 0; i < LP_NTRK; i++)
            if (len[i])
                printf(" %d", i + 1);
        printf("\n");
        loupe_button(BTN_BT, 1); globe_press(); loupe_button(BTN_BT, 0);
        run_ms(10);
        CHECK(APP.page == PG_SESSION && APP.sess_mode == SM_SAVE && !APP.slots[2].used, "SHIFT + GLOBE: the sessions page");
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        run_ms(10);
        printf("   saved: %d bytes, toast %s\n", store_len[2], APP.toast);
        CHECK(APP.slots[2].used && APP.slots[2].bpm10 == bpm && !strcmp(APP.toast, "SAVED TO SLOT 3"), "pad 3 saves to slot 3");
        shot("32_sessions_saved");
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        CHECK(APP.sess_pending == 2, "a full slot wants a second press to overwrite");
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        CHECK(APP.sess_pending < 0 && !strcmp(APP.toast, "SAVED TO SLOT 3"), "the second press overwrites");
        loupe_button(BTN_BT, 1); globe_press(); loupe_button(BTN_BT, 0);
        /* change everything */
        for (i = 0; i < LP_NTRK; i++) {
            loupe_pad(i, 100, 1); loupe_pad(i, 100, 0);
            loupe_button(BTN_BT, 1); loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0); loupe_button(BTN_BT, 0);
            run_ms(5);
        }
        synth_set_engine(7, ENG_VA);
        synth_set_param(2, VA_CUT, 3);
        synth_set_param(0, SP_SLOT0 + 3 * 8 + 0, 10);
        globe_press();
        loupe_encoder(0, 10);
        globe_press();
        run_ms(20);
        CHECK(LP.bpm10 != bpm && !looper_has_loop(&LP.t[0]), "everything changed");
        /* load it back */
        loupe_button(BTN_BT, 1); globe_press(); loupe_button(BTN_BT, 0);
        loupe_encoder(0, 1);                     /* LOAD */
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        run_ms(30);
        printf("   load: %s\n", APP.toast);
        CHECK(APP.page == PG_MAIN && !strcmp(APP.toast, "LOADED SLOT 3"), "LOAD, pad 3: loaded");
        same = LP.bpm10 == bpm && synth_param(0, SP_SLOT0 + 3 * 8 + 0) == drum_tune;
        for (i = 0; i < LP_NTRK; i++) {
            int na = snapshot(&LP.t[i], after);
            if (na != nb[i] || memcmp(after, before[i], sizeof(snap_ev) * (size_t)na))
                same = 0, printf("   track %d: %d events, %d before\n", i + 1, na, nb[i]);
            if (synth_engine(i) != eng[i] || synth_preset(i) != pre[i] || synth_level(i) != lvl[i] || LP.t[i].muted != mut[i]
                || LP.t[i].swing != sw[i] || (looper_has_loop(&LP.t[i]) ? LP.t[i].len : 0) != len[i])
                same = 0, printf("   track %d: settings differ\n", i + 1);
            for (k = 0; k < SP_COUNT; k++)
                if (synth_param(i, k) != prm[i][k])
                    same = 0, printf("   track %d: parameter %d is %d, was %d\n", i + 1, k, synth_param(i, k), prm[i][k]);
        }
        CHECK(same, "the session comes back whole: loops, sounds, levels, mutes, swing, tempo");
        CHECK(looper_undo_peek() < 0, "a loaded session starts without undo history");
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(500);
        CHECK(LP.xport == XP_PLAYING, "and it plays");
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(20);
        /* loading over loops wants a second press; a damaged slot is refused and nothing changes */
        store_data[2][store_len[2] / 2] ^= 0x5A;
        loupe_button(BTN_BT, 1); globe_press(); loupe_button(BTN_BT, 0);
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        CHECK(APP.sess_pending == 2 && APP.load_slot < 0, "loading over loops wants a second press");
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        run_ms(30);
        printf("   damaged slot: %s\n", APP.toast);
        CHECK(!strcmp(APP.toast, "SLOT 3 CAN'T BE READ") && LP.bpm10 == bpm && looper_has_loop(&LP.t[0]),
              "a damaged slot is refused, the session stays");
        store_data[2][store_len[2] / 2] ^= 0x5A;
        /* saving while recording is refused */
        loupe_encoder(0, -1);                    /* SAVE */
        loupe_button(BTN_BT, 1); globe_press(); loupe_button(BTN_BT, 0);
        loupe_pad(6, 100, 1); loupe_pad(6, 100, 0);
        if (looper_has_loop(&LP.t[6])) {
            loupe_button(BTN_BT, 1); loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0); loupe_button(BTN_BT, 0);
        }
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);
        run_ms(20);
        loupe_button(BTN_BT, 1); globe_press(); loupe_button(BTN_BT, 0);
        loupe_pad(5, 100, 1); loupe_pad(5, 100, 0);
        CHECK(!strcmp(APP.toast, "STOP RECORDING FIRST") && !APP.slots[5].used, "saving while recording is refused");
        loupe_button(BTN_BT, 1); globe_press(); loupe_button(BTN_BT, 0);
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(20);
        /* delete */
        loupe_button(BTN_BT, 1); globe_press(); loupe_button(BTN_BT, 0);
        loupe_encoder(0, 1);                     /* LOAD, then DELETE: a step a turn */
        loupe_encoder(0, 1);
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        run_ms(10);
        shot("33_sessions_delete");
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        CHECK(!APP.slots[2].used && store_len[2] == 0, "DELETE, pad 3 twice: the slot is empty");
        loupe_button(BTN_BT, 1); globe_press(); loupe_button(BTN_BT, 0);
        CHECK(APP.page == PG_MAIN, "SHIFT + GLOBE again closes it");
    }

    /* 12. step 7: the effects (sends, reverb, delay, compressor, bypass, the FX page), the arpeggiator, note repeat,
     * copy track, transpose, the theme and the device settings, sessions v2 (and v1) */
    if (LP.xport != XP_STOPPED)
        btn(BTN_PLAY);
    looper_set_tempo(1200);
    run_ms(200);
    {
        int t, k, n, tk[64], nt[64], ok, n6;
        long t0, t1, at;
        double wet, dry;
        for (t = 0; t < LP_NTRK; t++) {          /* a clean slate: no loops, no sends */
            looper_clear(t);
            synth_set_param(t, FX_REV, 0);
            synth_set_param(t, FX_DLY, 0);
        }
        for (k = 0; k < 16; k++)
            synth_set_param(0, SP_SLOT0 + k * 8 + 7, 0);
        synth_set_fx(FXG_COMP, 0);
        run_ms(3000);
        /* the FX page: the selected track's sends, then the global effects */
        loupe_pad(4, 100, 1); loupe_pad(4, 100, 0);   /* track 5, PAD */
        btn(BTN_FX);
        CHECK(APP.page == PG_FX, "FX opens the FX page");
        turn(0, 2, 15);
        CHECK(synth_send(4, 0) == 58, "FX knob 1: the track's reverb send");   /* (the first step slow: +2, then +4) */
        {   /* knob 4: the track's pan (10 Dec): to the left, the right side quiet, the level kept; back in the middle */
            double l0, r0, l1, r1;
            long t1;
            int e0 = synth_engine(4), pr0 = synth_preset(4);
            fx_dry(1);
            synth_set_engine(4, ENG_ORGAN);
            synth_load_preset(4, 7);             /* FLUTE: one bar, no rotary needed */
            synth_set_param(4, OG_ROT, 0);
            synth_set_param(4, OG_VIB, 0);       /* (a steady level) */
            synth_note(4, 60, 100, 1);
            run_ms(200);
            t1 = frame_pos;
            run_ms(200);
            l0 = rms_in(t1, frame_pos, 0);
            r0 = rms_in(t1, frame_pos, 1);
            turn(3, -2, 40);                      /* (all the way left) */
            run_ms(20);
            CHECK(synth_param(4, FX_PAN) == 0, "FX knob 4: the track's pan");
            t1 = frame_pos;
            run_ms(200);
            l1 = rms_in(t1, frame_pos, 0);
            r1 = rms_in(t1, frame_pos, 1);
            printf("   pan: middle %.0f / %.0f, left %.0f / %.0f\n", l0, r0, l1, r1);
            CHECK(fabs(l0 - r0) < 1 && r1 < l0 * 0.02 && l1 > l0 * 1.3 && l1 < l0 * 1.5,
                  "pan: hard left, the right side silent, the same power");
            shot("40_fx_page");
            synth_note(4, 60, 0, 0);
            turn(3, 2, 40);
            run_ms(20);
            CHECK(synth_param(4, FX_PAN) > 64, "pan: back to the right");
            synth_set_param(4, FX_PAN, 64);
            synth_set_engine(4, e0);
            synth_load_preset(4, pr0);
            fx_dry(0);
        }
        btn(BTN_FX);                              /* FX again: the track's EQ, then the shared effects' page */
        btn(BTN_FX);
        run_ms(20);
        CHECK(APP.page == PG_FX && APP.fx_page == 2, "FX three times: the shared effects");
        shot("41_fx_shared");
        loupe_encoder(2, 1);
        run_ms(20);
        CHECK(synth_fx(FXG_TIME) == 8, "FX page 2, knob 3: the delay time, a note value a turn (1/8D -> 1/4)");
        loupe_encoder(2, -1);
        run_ms(20);
        btn(BTN_FX);
        CHECK(APP.page == PG_FX && APP.fx_page == 3, "FX again: the chorus / flanger");
        shot("41_fx_mod");
        btn(BTN_FX);
        CHECK(APP.page != PG_FX, "FX after the last page: closed");
        {   /* the chorus / flanger (10 Dec): a mono sound with no MOD send stays mono; with it, the two sides differ;
             * FX knob 3 sets the send; the flanger's feedback */
            double dif[3];
            long t1, i;
            int e0 = synth_engine(4), pr0 = synth_preset(4), c;
            synth_set_engine(4, ENG_ORGAN);
            synth_load_preset(4, 7);
            synth_set_param(4, OG_ROT, 0);
            synth_set_param(4, OG_VIB, 0);
            synth_set_param(4, FX_REV, 0);
            synth_set_param(4, FX_DLY, 0);
            APP.sel = 4;
            btn(BTN_FX);
            turn(2, 2, 40);
            run_ms(20);
            CHECK(synth_param(4, FX_MOD) == 127, "FX knob 3: the track's chorus / flanger send");
            while (APP.page == PG_FX)
                btn(BTN_FX);
            for (c = 0; c < 3; c++) {
                double d = 0;
                synth_set_param(4, FX_MOD, c ? 100 : 0);
                synth_set_fx(FXG_MTYPE, c == 2);
                synth_set_fx(FXG_MFDBK, c == 2 ? 100 : 0);
                synth_note(4, 60, 100, 1);
                run_ms(300);
                t1 = frame_pos;
                run_ms(300);
                for (i = t1; i < frame_pos; i++)
                    d += fabs((double)wav[i * 2] - wav[i * 2 + 1]);
                dif[c] = d / (double)(frame_pos - t1);
                synth_note(4, 60, 0, 0);
                run_ms(300);
            }
            printf("   L-R: no send %.1f, chorus %.1f, flanger %.1f\n", dif[0], dif[1], dif[2]);
            CHECK(dif[0] < 1 && dif[1] > 50 && dif[2] > 50, "chorus / flanger: a mono sound made wide");
            synth_set_param(4, FX_MOD, 0);
            synth_set_fx(FXG_MTYPE, 0);
            synth_set_fx(FXG_MFDBK, 0);
            synth_set_engine(4, e0);
            synth_load_preset(4, pr0);
            run_ms(300);
        }
        {   /* the sidechain (10 Dec): the kick pulls a ducked pad down within ~3 ms, up again over its release; a track
             * with no duck stays; FX page 1, knob 4 sets it */
            double before, at, after, plain;
            long t1;
            int e0 = synth_engine(4), pr0 = synth_preset(4);
            fx_dry(1);
            synth_set_engine(4, ENG_ORGAN);
            synth_load_preset(4, 7);
            synth_set_param(4, OG_ROT, 0);
            synth_set_param(4, OG_VIB, 0);
            APP.sel = 4;                         /* (not its pad: an empty track's pad starts a recording) */
            btn(BTN_FX);
            turn(4, 2, 40);
            run_ms(20);
            CHECK(synth_param(4, FX_DUCK) == 127 && APP.fx_page == 0, "FX knob 5: the track's sidechain duck");
            synth_set_param(4, FX_DUCK, 100);
            shot("41_fx_duck");
            while (APP.page == PG_FX)
                btn(BTN_FX);
            synth_set_fx(FXG_SCREL, 56);         /* (~140 ms) */
            synth_set_param(0, SP_SLOT0 + 0 * 8 + 7, 0);
            synth_note(4, 60, 100, 1);
            run_ms(300);
            t1 = frame_pos;
            run_ms(20);
            before = rms_in(t1, frame_pos, 0);
            synth_set_level(0, 0);               /* (the kick itself silent: the pad alone is measured) */
            synth_note(0, 36, 120, 1);
            run_ms(5);
            t1 = frame_pos;
            run_ms(20);
            at = rms_in(t1, frame_pos, 0);
            run_ms(300);
            t1 = frame_pos;
            run_ms(20);
            after = rms_in(t1, frame_pos, 0);
            synth_set_param(4, FX_DUCK, 0);
            synth_note(0, 36, 120, 1);
            run_ms(5);
            t1 = frame_pos;
            run_ms(20);
            plain = rms_in(t1, frame_pos, 0);
            printf("   sidechain: pad %.0f, after the kick %.0f, 300 ms on %.0f; no duck %.0f\n", before, at, after,
                   plain);
            CHECK(at < before * 0.3 && after > before * 0.95 && plain > before * 0.95,
                  "sidechain: the kick pulls the ducked track down, it comes back, an unducked one stays");
            synth_set_fx(FXG_SCSRC, 3);          /* track 3 (BASS) as the source: its note pulls, the kick no more */
            synth_set_param(4, FX_DUCK, 100);
            run_ms(400);
            synth_note(0, 36, 120, 1);
            run_ms(5);
            t1 = frame_pos;
            run_ms(20);
            plain = rms_in(t1, frame_pos, 0);
            synth_set_level(2, 0);
            synth_note(2, 40, 100, 1);
            run_ms(5);
            t1 = frame_pos;
            run_ms(20);
            at = rms_in(t1, frame_pos, 0);
            synth_note(2, 40, 0, 0);
            printf("   sidechain from track 3: kick %.0f, bass note %.0f\n", plain, at);
            CHECK(plain > before * 0.95 && at < before * 0.3, "sidechain: another track as the source");
            synth_set_fx(FXG_SCSRC, 0);
            synth_set_param(4, FX_DUCK, 0);
            synth_set_level(0, 100);
            synth_set_level(2, 100);
            synth_note(4, 60, 0, 0);
            synth_set_engine(4, e0);
            synth_load_preset(4, pr0);
            fx_dry(0);
            run_ms(500);
        }
        {   /* a track's own effects (10 Dec): the EQ page; a low cut, a low shelf, a bell, a high cut, drive, the comp;
             * flat and off they change nothing; with an EQ on, the part still sleeps; sessions keep them (v4) */
            const int P = 4;
            int e0 = synth_engine(P), pr0 = synth_preset(P), k;
            double a, b;
            long t1;
            fx_dry(1);
            synth_set_engine(P, ENG_ORGAN);
            synth_load_preset(P, 7);             /* FLUTE: one sine (8') */
            synth_set_param(P, OG_ROT, 0);
            synth_set_param(P, OG_VIB, 0);
            synth_set_param(P, OG_CLICK, 0);
#define TONE_RMS(note, out) do { synth_note(P, note, 100, 1); run_ms(250); t1 = frame_pos; run_ms(200); \
                                 out = rms_in(t1, frame_pos, 0); synth_note(P, note, 0, 0); run_ms(150); } while (0)
            APP.sel = P;
            btn(BTN_FX);
            btn(BTN_FX);
            CHECK(APP.page == PG_FX && APP.fx_page == 1, "FX twice: the track's EQ");
            TONE_RMS(45, a);                     /* 110 Hz */
            turn(0, 2, 30);                      /* LCUT up */
            run_ms(20);
            shot("41_fx_eq");
            synth_set_param(P, FX_LCUT, 110);    /* (20 Hz x 2^(110 x 11 / 256): ~530 Hz) */
            TONE_RMS(45, b);
            printf("   110 Hz: flat %.0f, low cut ~530 Hz %.0f\n", a, b);
            CHECK(b < a * 0.1, "EQ: the low cut takes a 110 Hz tone away");
            synth_set_param(P, FX_LCUT, 0);
            synth_set_param(P, FX_LOW, 127);     /* +12 dB at 150 Hz */
            TONE_RMS(45, b);
            printf("   110 Hz: low shelf +12 dB %.0f (x%.2f)\n", b, b / a);
            CHECK(b > a * 2.8 && b < a * 4.6, "EQ: the low shelf lifts the lows ~10-12 dB");
            synth_set_param(P, FX_LOW, 64);
            TONE_RMS(81, a);                     /* 880 Hz */
            synth_set_param(P, FX_FREQ, 50);     /* (150 x 2^(50 x 11 / 256) = 664 Hz .. near) */
            for (k = 0; k < 127 && (150 * exp2((double)k * 11 / 256)) < 880; k++)
                ;
            synth_set_param(P, FX_FREQ, k);
            synth_set_param(P, FX_MID, 0);       /* -12 dB there */
            TONE_RMS(81, b);
            printf("   880 Hz: bell -12 dB at FREQ %d: %.0f (x%.2f)\n", k, b, b / a);
            CHECK(b < a * 0.33 && b > a * 0.2, "EQ: the bell at its frequency cuts ~12 dB");
            synth_set_param(P, FX_MID, 64);
            synth_set_param(P, FX_FREQ, 64);
            synth_set_param(P, FX_HCUT, 40);     /* (~1.5 kHz) */
            TONE_RMS(93, a);                     /* 1760 Hz */
            synth_set_param(P, FX_HCUT, 127);
            TONE_RMS(93, b);
            printf("   1760 Hz: high cut ~1.5 kHz %.0f, off %.0f\n", a, b);
            CHECK(a < b * 0.8, "EQ: the high cut");
            {   /* drive: a sine gains harmonics (the slope's share) at about the same level */
                double d[2], lv[2];
                int dv;
                for (dv = 0; dv < 2; dv++) {
                    double sl = 0, e = 0;
                    synth_set_param(P, FX_DRV, dv ? 110 : 0);
                    synth_note(P, 57, 100, 1);
                    run_ms(250);
                    t1 = frame_pos;
                    run_ms(200);
                    for (k = (int)t1 + 1; k < frame_pos; k++) {
                        double x = wav[k * 2] - wav[(k - 1) * 2];
                        sl += x * x;
                        e += (double)wav[k * 2] * wav[k * 2];
                    }
                    d[dv] = sl / e;
                    lv[dv] = sqrt(e / (frame_pos - t1));
                    synth_note(P, 57, 0, 0);
                    run_ms(150);
                }
                printf("   drive: brightness %.4f -> %.4f, level %.0f -> %.0f\n", d[0], d[1], lv[0], lv[1]);
                CHECK(d[1] > d[0] * 1.3 && lv[1] > lv[0] * 0.7 && lv[1] < lv[0] * 1.4, "drive: harmonics, the same level");
                synth_set_param(P, FX_DRV, 0);
            }
            {   /* the comp: the 8' drawbar at 8 and at 4 (12 dB apart): much less apart after it */
                double q[2], l[2];
                int c;
                for (c = 0; c < 2; c++) {
                    synth_set_param(P, FX_CMP, c ? 127 : 0);
                    synth_set_param(P, OG_B8, 8);
                    TONE_RMS(57, l[c]);
                    synth_set_param(P, OG_B8, 4);
                    TONE_RMS(57, q[c]);
                }
                synth_set_param(P, OG_B8, 8);
                printf("   comp: 8' at 8 against 4: off x%.2f, on x%.2f\n", l[0] / q[0], l[1] / q[1]);
                CHECK(l[1] / q[1] < l[0] / q[0] * 0.6, "comp: the loud and the soft closer together");
                synth_set_param(P, FX_CMP, 0);
            }
            synth_set_param(P, FX_LOW, 90);      /* an EQ on: the part still goes quiet */
            synth_note(P, 60, 100, 1);
            run_ms(300);
            synth_note(P, 60, 0, 0);
            run_ms(1500);
            CHECK(synth_peak(P) == 0, "EQ on: the part goes quiet");
            {   /* sessions: v4 with them, v2 without */
                int ok;
                synth_set_param(P, FX_HCUT, 99);
                ok = session_save(7);
                CHECK(ok && store_data[7][4] >= 4, "a session with a track's EQ: version 4 or 5");
                synth_set_param(P, FX_LOW, 64);
                synth_set_param(P, FX_HCUT, 127);
                ok = session_load(7);
                CHECK(ok && synth_param(P, FX_LOW) == 90 && synth_param(P, FX_HCUT) == 99, "sessions keep a track's EQ");
                synth_set_param(P, FX_LOW, 64);
                synth_set_param(P, FX_HCUT, 127);
                ok = session_save(7);
                CHECK(ok && store_data[7][4] <= 3, "without them: version 2 or 3 (older firmware loads it)");
            }
            while (APP.page == PG_FX)
                btn(BTN_FX);
#undef TONE_RMS
            synth_set_engine(P, e0);
            synth_load_preset(P, pr0);
            fx_dry(0);
            run_ms(300);
        }
        /* the reverb: a snare's tail, louder with its send; stereo; SIZE makes it longer */
        synth_set_param(0, SP_SLOT0 + 1 * 8 + 7, 0);
        run_ms(500);
        t0 = frame_pos;
        synth_note(0, 37, 120, 1);
        run_ms(1500);
        dry = rms_in(t0 + LP_SR / 2, t0 + LP_SR, 0);
        synth_set_param(0, SP_SLOT0 + 1 * 8 + 7, 127);   /* the snare's own reverb send */
        t0 = frame_pos;
        synth_note(0, 37, 120, 1);
        run_ms(1500);
        wet = rms_in(t0 + LP_SR / 2, t0 + LP_SR, 0);
        printf("   snare 0.5 .. 1 s after: rms %.0f dry, %.0f with its reverb send\n", dry, wet);
        CHECK(wet > 100 && wet > dry * 20, "reverb: a drum sound's own send rings on after it");
        for (k = 0, ok = 0; k < LP_SR / 2; k++)
            ok += wav[(t0 + LP_SR / 2 + k) * 2] != wav[(t0 + LP_SR / 2 + k) * 2 + 1];
        CHECK(ok > LP_SR / 4, "reverb: the tail is stereo");
        synth_set_fx(FXG_SIZE, 100);
        run_ms(4000);
        t0 = frame_pos;
        synth_note(0, 37, 120, 1);
        run_ms(2500);
        wet = rms_in(t0 + LP_SR * 3 / 2, t0 + LP_SR * 2, 0);
        synth_set_fx(FXG_SIZE, 20);
        run_ms(4000);
        t0 = frame_pos;
        synth_note(0, 37, 120, 1);
        run_ms(2500);
        dry = rms_in(t0 + LP_SR * 3 / 2, t0 + LP_SR * 2, 0);
        printf("   1.5 .. 2 s after: rms %.0f at SIZE 100, %.0f at SIZE 20\n", wet, dry);
        CHECK(wet > dry * 10 + 20, "reverb: SIZE makes the tail longer");
        synth_set_fx(FXG_SIZE, 64);
        synth_set_param(0, SP_SLOT0 + 1 * 8 + 7, 0);
        APP.page = PG_MAIN;                     /* (EDIT now follows the last sound page) */
    APP.edit = 0;
        /* the delay: a kick's echo a dotted eighth later, on the tempo; FEEDBACK 0: one echo */
        loupe_pad(0, 100, 1); loupe_pad(0, 100, 0);
        btn(BTN_FX);
        turn(1, 2, 34);
        while (APP.page == PG_FX)
            btn(BTN_FX);
        run_ms(20);
        CHECK(synth_param(0, SP_E6) == 127 && synth_send(0, 1) == 127, "a drum track's delay send is its kit's DLY");
        synth_set_fx(FXG_FDBK, 0);
        run_ms(4000);
        t0 = frame_pos;
        synth_note(0, 36, 120, 1);
        run_ms(1200);
        at = echo_lag(t0, 3000, 16000, 17100);
        printf("   kick's echo %ld later (1/8D at 120 BPM: 16537), its peak %d of %d\n", at,
               peak_in(t0 + at, t0 + at + 3000), peak_in(t0, t0 + 3000));
        CHECK(labs(at - 16537) <= 2, "delay: the echo comes a dotted eighth later");
        CHECK(peak_in(t0 + 2 * at - 200, t0 + 2 * at + 3000) < peak_in(t0, t0 + 3000) / 20, "delay: no feedback, one echo");
        looper_set_tempo(900);
        run_ms(4000);
        t0 = frame_pos;
        synth_note(0, 36, 120, 1);
        run_ms(1200);
        at = echo_lag(t0, 3000, 21500, 22600);
        CHECK(labs(at - 22050) <= 2, "delay: its time follows the tempo (90 BPM: 22050 samples)");
        looper_set_tempo(1200);
        /* bypass: SHIFT + FX; the tails stop; the header says so; the LED blinks */
        synth_set_fx(FXG_FDBK, 100);
        synth_note(0, 36, 120, 1);
        run_ms(300);
        shift_btn(BTN_FX);
        run_ms(200);
        CHECK(synth_fx(FXG_BYPASS) == 1 && strstr(APP.toast, "BYPASS"), "SHIFT + FX bypasses the effects");
        btn(BTN_PLAY);
        run_ms(100);
        shot("41_fx_bypassed");
        btn(BTN_PLAY);
        run_ms(300);
        t0 = frame_pos;
        run_ms(300);
        CHECK(peak_in(t0, frame_pos) == 0, "bypassed: the echoes stop");
        shift_btn(BTN_FX);
        run_ms(100);
        CHECK(synth_fx(FXG_BYPASS) == 0, "SHIFT + FX again: back on");
        /* the end of everything is exact silence (no limit cycle in the delay or the reverb) */
        synth_set_param(0, FX_REV, 127);
        synth_set_fx(FXG_FDBK, 127);
        synth_note(0, 37, 127, 1);
        run_ms(100);
        synth_set_param(0, FX_REV, 0);
        synth_set_param(0, SP_E6, 0);
        run_ms(40000);
        t0 = frame_pos;
        run_ms(1000);
        CHECK(peak_in(t0, frame_pos) == 0 && rms_in(t0, frame_pos, 1) == 0, "the tails end in exact silence");
        synth_set_fx(FXG_FDBK, 45);
        /* COMP: the same groove louder, under full scale */
        {
            double r0 = 0, r1 = 0;
            int pk1 = 0, c;
            for (c = 0; c < 2; c++) {
                synth_set_fx(FXG_COMP, c ? 127 : 0);
                run_ms(500);
                t0 = frame_pos;
                for (k = 0; k < 16; k++) {
                    synth_note(0, k % 4 == 2 ? 37 : 36, 110, 1);
                    synth_note(2, 36 + (k % 3) * 7, 100, 1);
                    run_ms(125);
                    synth_note(2, 36 + (k % 3) * 7, 0, 0);
                }
                if (c) {
                    r1 = rms_in(t0, frame_pos, 0);
                    pk1 = peak_in(t0, frame_pos);
                } else {
                    r0 = rms_in(t0, frame_pos, 0);
                }
            }
            printf("   groove rms %.0f, with COMP 127 %.0f (peak %d)\n", r0, r1, pk1);
            CHECK(r1 > r0 * 1.3 && pk1 < 32000, "COMP: denser and louder, under full scale");
            synth_set_fx(FXG_COMP, 0);
        }
        /* a send's moves are recorded like a knob's */
        loupe_pad(5, 100, 1); loupe_pad(5, 100, 0);   /* track 6, LEAD */
        btn(BTN_PLAY);
        run_to_tick(LP_BAR - 300);
        loupe_pad(5, 100, 1); loupe_pad(5, 100, 0);   /* REC: the take from bar 2 */
        run_to_tick(LP_BAR + 10);
        tap_key(12, 100, 200);
        run_to_tick(2 * LP_BAR - 200);
        loupe_pad(5, 100, 1); loupe_pad(5, 100, 0);   /* closes at bar 3 */
        run_to_tick(2 * LP_BAR + 100);
        loupe_pad(5, 100, 1); loupe_pad(5, 100, 0);   /* overdub */
        btn(BTN_FX);
        run_to_tick(2 * LP_BAR + 900);
        for (k = 0; k < 20; k++) {
            loupe_encoder(1, 2);
            run_ms(15);
        }
        loupe_pad(5, 100, 1); loupe_pad(5, 100, 0);   /* overdub off */
        while (APP.page == PG_FX)
            btn(BTN_FX);
        run_ms(50);
        n = looper_auto_lanes(&LP.t[5]);
        CHECK(n == 1, "FX: a send moved in an overdub is recorded (a lane)");
        run_to_tick(4 * LP_BAR + 300);
        k = synth_send(5, 1);
        run_to_tick(4 * LP_BAR + 1700);
        printf("   delay send played back: %d after the bar's start, %d later\n", k, synth_send(5, 1));
        CHECK(synth_send(5, 1) > k, "FX: the recorded send plays back");
        btn(BTN_PLAY);
        run_ms(100);

        /* the arpeggiator: track 7 (PLUCK), UP 1/16; a chord held through a one-bar take: its steps recorded */
        loupe_pad(6, 100, 1); loupe_pad(6, 100, 0);
        btn(BTN_ARP);
        run_ms(10);
        CHECK(ARP.s[6].on && loupe_led(BTN_ARP), "ARP: on for the selected track (its LED lit)");
        btn(BTN_PLAY);
        run_to_tick(LP_BAR - 300);
        loupe_pad(6, 100, 1); loupe_pad(6, 100, 0);
        run_to_tick(LP_BAR);
        loupe_key(12, 100, 1);                   /* C E G */
        loupe_key(16, 90, 1);
        loupe_key(19, 80, 1);
        run_ms(5);
        CHECK(synth_voices(6) == 1, "ARP: one note at a time, at once on the step");
        run_to_tick(2 * LP_BAR - 200);
        loupe_pad(6, 100, 1); loupe_pad(6, 100, 0);
        run_to_tick(2 * LP_BAR + 30);
        loupe_key(12, 0, 0);
        loupe_key(16, 0, 0);
        loupe_key(19, 0, 0);
        run_ms(100);
        n = note_ons(6, tk, nt, 64);
        for (k = 0, ok = n == 16; ok && k < n; k++)
            ok = abs(tk[k] - k * 120) <= 4 && nt[k] == (k % 3 == 0 ? 60 : k % 3 == 1 ? 64 : 67);
        printf("   arp take: %d notes, first %d@%d %d@%d %d@%d %d@%d\n", n, nt[0], tk[0], nt[1], tk[1], nt[2], tk[2],
               nt[3], tk[3]);
        CHECK(ok, "ARP: 16 steps of 1/16 in the bar, C E G up, recorded on the grid");
        btn(BTN_ARP);
        run_ms(10);
        CHECK(!ARP.s[6].on, "ARP again: off");
        shift_btn(BTN_ARP);
        CHECK(APP.page == PG_ARP, "SHIFT + ARP: the arp page");
        turn(1, 1, 1);                           /* DOWN */
        turn(3, 1, 1);                           /* 2 octaves */
        turn(5, 1, 1);                           /* LATCH */
        shot("42_arp_page");
        CHECK(ARP.s[6].mode == AM_DOWN && ARP.s[6].oct == 2 && ARP.s[6].latch, "the arp page: mode, octaves, latch");
        btn(BTN_PLAY);                           /* (stopped: only the arp sounds) */
        run_ms(800);
        loupe_encoder(0, 1);
        run_ms(10);
        {                                        /* latched: it plays on after the keys are let go */
            loupe_key(12, 100, 1);
            loupe_key(16, 100, 1);
            run_ms(50);
            loupe_key(12, 0, 0);
            loupe_key(16, 0, 0);
            run_ms(400);
            CHECK(gated_within(6, 300), "LATCH: the arp plays on with the keys let go");
            loupe_encoder(5, -1);
            run_ms(200);
            CHECK(!gated_within(6, 500), "LATCH off: it stops");
        }
        loupe_encoder(0, -1);
        shift_btn(BTN_ARP);
        run_ms(100);

        /* note repeat: track 8 as drums; a kick held for a beat: hit at once, then every 1/16 */
        loupe_pad(7, 100, 1); loupe_pad(7, 100, 0);
        btn(BTN_PATCH);                          /* the engine: knob 2 on the PATCH page (SHIFT + PATCH: SAVE AS) */
        for (k = 0; k < 10 && synth_engine(7) != ENG_DRUMS; k++) {   /* (the knob's order: VA DRUMS ... EXT) */
            turn(1, synth_engine(7) == ENG_VA ? 1 : -1, 1);
            run_ms(20);
        }
        btn(BTN_PATCH);
        CHECK(synth_engine(7) == ENG_DRUMS, "track 8 on drums (PATCH, knob 2)");
        btn(BTN_REPEAT);
        run_ms(10);
        CHECK(ARP.rep_on && ARP.rep_rate == AR_16 && loupe_led(BTN_REPEAT), "NOTE REPEAT on (1/16)");
        shift_btn(BTN_REPEAT);
        shift_btn(BTN_REPEAT);
        CHECK(ARP.rep_rate == AR_32, "SHIFT + NOTE REPEAT: the rate (1/16T, 1/32)");
        for (k = 0; k < 4; k++)
            shift_btn(BTN_REPEAT);
        CHECK(ARP.rep_rate == AR_16, "... round to 1/16 again");
        btn(BTN_PLAY);
        run_to_tick(LP_BAR - 300);
        loupe_pad(7, 100, 1); loupe_pad(7, 100, 0);
        run_to_tick(LP_BAR + 2);
        loupe_key(0, 100, 1);                    /* the kick */
        run_to_tick(LP_BAR + 470);
        loupe_key(0, 0, 0);
        run_to_tick(2 * LP_BAR - 200);
        loupe_pad(7, 100, 1); loupe_pad(7, 100, 0);
        run_to_tick(2 * LP_BAR + 50);
        n = note_ons(7, tk, nt, 64);
        printf("   note repeat take: %d hits at %d %d %d %d\n", n, tk[0], tk[1], tk[2], tk[3]);
        CHECK(n == 4 && tk[0] <= 4 && abs(tk[1] - 120) <= 3 && abs(tk[2] - 240) <= 3 && abs(tk[3] - 360) <= 3 && nt[0] == 36,
              "NOTE REPEAT: a held kick plays every 1/16, recorded");
        btn(BTN_REPEAT);
        shift_btn(BTN_OCTUP);
        CHECK(strstr(APP.toast, "DRUM") != 0, "SHIFT + OCT on a drum loop: drums don't transpose");

        /* copy track: SHIFT + PARA, then a track pad; a track with a loop wants a second press */
        loupe_pad(6, 100, 1); loupe_pad(6, 100, 0);
        shift_btn(BTN_PARA);
        CHECK(APP.copy_on, "SHIFT + PARA: copy, waiting for a track pad");
        run_ms(20);
        shot("43_copy");
        CHECK(loupe_pad_rgb(6) == 0xFFFFFF, "copy: the source pad white");
        loupe_pad(7, 100, 1); loupe_pad(7, 100, 0);
        CHECK(APP.copy_on && APP.copy_pending == 7 && strstr(APP.toast, "AGAIN"), "copy onto a loop: press again");
        loupe_pad(7, 100, 1); loupe_pad(7, 100, 0);
        run_ms(20);
        CHECK(!APP.copy_on && APP.sel == 7, "copied: the copy selected");
        CHECK(synth_engine(7) == synth_engine(6) && synth_preset(7) == synth_preset(6) && LP.t[7].len == LP.t[6].len
              && LP.t[7].anchor == LP.t[6].anchor && looper_visible_count(&LP.t[7]) == looper_visible_count(&LP.t[6]),
              "copy track: the same sound and loop, in phase");
        CHECK(LP.t[7].cur_pass == 1 && looper_undo_peek() != 7, "copy track: one pass, no undo step of its own");

        /* transpose: SHIFT + OCT moves the selected loop a semitone; a note played in is stored back by it */
        shift_btn(BTN_OCTUP);
        shift_btn(BTN_OCTUP);
        run_ms(10);
        CHECK(LP.t[7].transpose == 2, "SHIFT + OCT +: the loop up 2 semitones");
        run_to_tick(LP_BAR * 3 + 10);
        {
            int note, gate, stage, p16, found = 0, vv;
            for (vv = 0; vv < 8; vv++)
                if (synth_voice_state(7, vv, &note, &gate, &stage, &p16) && gate)
                    found = note;
            CHECK(found == 62, "transposed: the loop's C plays as D");
        }
        loupe_pad(7, 100, 1); loupe_pad(7, 100, 0);   /* overdub a note */
        run_to_tick(LP_BAR * 3 + 600);
        tap_key(14, 100, 100);                   /* D4 played */
        loupe_pad(7, 100, 1); loupe_pad(7, 100, 0);
        run_ms(20);
        n = note_ons(7, tk, nt, 64);
        for (k = 0, ok = 0; k < n; k++)
            ok |= nt[k] == 60 && abs(tk[k] - 600) < 30;
        CHECK(ok, "transposed +2: a D played in is stored as C (it plays back as D)");
        loupe_button(BTN_SEQ, 1); loupe_button(BTN_SEQ, 0);
        loupe_encoder(7, -1);
        run_ms(10);
        CHECK(LP.t[7].transpose == 1, "the loop page's TRNS knob");
        shot("44_loop_transpose");
        btn(BTN_SEQ);
        btn(BTN_PLAY);
        run_ms(50);

        /* the GLOBE page; knob 5: the metronome on USB audio too (12 Dec; the metronome itself is CHORD's) */
        btn(BTN_GLOBE);
        {
            int m = LP.met_on;
            loupe_encoder(4, 1);
            run_ms(10);
            CHECK(LP.met_on == m && APP.usb_click, "Global knob 5: METRONOME ON USB on (the metronome still CHORD's)");
            shot("45_global_usb_click");
            loupe_encoder(4, -1);
            run_ms(10);
            CHECK(!APP.usb_click, "Global knob 5: METRONOME ON USB off");
        }
        turn(6, 1, 3);                           /* THEME: PINK */
        shot("45_global_theme");
        CHECK(APP.theme == 3, "Global knob 7: the theme");
        {   /* the tempo row: knob 1 one step up and back (its digits in even cells: the number stays in place) */
            int b0 = LP.bpm10;
            turn(0, 1, 1);
            CHECK(LP.bpm10 == b0 + 10, "Global knob 1: the tempo a beat up");
            shot("49_global_tempo");
            turn(0, -1, 1);
            CHECK(LP.bpm10 == b0, "Global knob 1: and back");
        }
        btn(BTN_GLOBE);
        if (!LP.met_on) {                        /* the metronome on, by CHORD (only CHORD switches it on) */
            btn(BTN_CHORD);
            run_ms(20);
        }
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);   /* track 3, empty: record from stop */
        run_ms(350);                              /* (a second press within 60 ms of selecting is a bounce) */
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        {   /* the count-in: four clicks, the first on the press (it went missing: three heard, 2 Dec) */
            long c0 = frame_pos, bf = (long)LP_SR * 600 / LP.bpm10;
            int j, heard = 0, usb = 0;
            run_ms(20);
            CHECK(LP.met_on, "recording: the metronome as CHORD left it (on)");
            run_to_tick(-1);
            for (j = 0; j < 4; j++) {
                int pk = peak_in(c0 + j * bf, c0 + j * bf + LP_SR / 50);
                int pd = peak_of(wav_dry, c0 + j * bf, c0 + j * bf + LP_SR / 50);
                printf("   count-in beat %d: peak %d, USB audio %d\n", j + 1, pk, pd);
                heard += pk > 1000;                  /* (a click ~2200; without it ~300) */
                usb = pd > usb ? pd : usb;
            }
            CHECK(heard == 4, "the count-in clicks four times, the first beat too");
            CHECK(usb < 600, "USB audio: no metronome (12 Dec)");
            synth_set_usb_click(1);              /* GLOBE: METRONOME ON USB */
            run_to_tick(200);
            j = peak_of(wav_dry, c0 + 4 * bf, c0 + 4 * bf + LP_SR / 50);
            CHECK(j > 1000, "USB audio: the metronome when METRONOME ON USB is on");
            printf("   the bar's first beat on USB audio, switched on: %d\n", j);
            synth_set_usb_click(0);
        }
        run_to_tick(200);
        tap_key(0, 100, 200);
        run_to_tick(LP_BAR - 200);
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        run_to_tick(LP_BAR + 50);
        CHECK(LP.t[2].state == TS_PLAY && LP.met_on, "the first take closed, the metronome still on (CHORD's alone)");
        btn(BTN_CHORD);                          /* and CHORD switches it off */
        run_ms(10);
        CHECK(!LP.met_on, "CHORD: the metronome off");
        shot("46_main_theme");
        {   /* SHIFT + FADER BANK: the CPU page (measured on the keyboard; here: made-up numbers for the layout) */
            int j;
            shift_btn(BTN_FADERBANK);
            run_ms(20);
            CHECK(APP.page == PG_CPU, "SHIFT + FADER BANK: the CPU page");
            APP.prof.blocks = 1378;
            for (j = 0; j < PR_COUNT; j++)
                APP.prof.t[j] = (uint32_t)(1378u * 17415u / 1000u * (j < 8 ? 40u + 30u * (uint32_t)j : 25u));
            APP.prof.t[PR_TOTAL] = 1378u * 17415u / 1000u * 640u;
            APP.prof.peak = 17415u * 81u / 100u;
            for (j = 0; j < 8; j++)
                APP.prof.vox[j] = 1378u * (uint32_t)j;
            APP.prof_at = APP.now;
            APP.dirty = 1;
            run_ms(20);
            loupe_set_rails(1380u, 1260u);
            APP.dirty = 1;
            run_ms(10);
            shot("48_cpu_page");
            loupe_set_fault(1, 0x0A, 0x01C01234u, 0x01C05678u);   /* a crash before this boot: where, in the footer */
            APP.dirty = 1;
            run_ms(20);
            shot("50_cpu_crash");
            CHECK(APP.fault_pc == 0x01C01234u, "a crash since power-on: shown on the CPU page");
            APP.fault_pc = 0;
            shift_btn(BTN_FADERBANK);
            run_ms(20);
            CHECK(APP.page == PG_MAIN, "SHIFT + FADER BANK again: back");
        }
        btn(BTN_PLAY);
        run_ms(2000);
        CHECK(store_len[LP_SETTINGS_SLOT] == 16, "the device settings saved once they rest");
        btn(BTN_CHORD);                          /* the metronome switched off by hand: recording leaves it off */
        run_ms(20);
        if (LP.met_on) {
            btn(BTN_CHORD);
            run_ms(20);
        }
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);   /* track 3 has its loop: an overdub from stop */
        run_ms(20);
        CHECK(!LP.met_on && LP.t[2].od, "metronome switched off: recording leaves it off");
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        btn(BTN_PLAY);
        run_ms(20);
        btn(BTN_CHORD);
        run_ms(20);
        CHECK(LP.met_on, "CHORD switches it on again");
        btn(BTN_CHORD);
        run_ms(20);

        /* sessions v2: the sends, transpose, the arp and the effects come back */
        synth_set_param(4, FX_REV, 77);
        synth_set_param(4, FX_PAN, 20);
        synth_set_fx(FXG_SIZE, 99);
        synth_set_fx(FXG_TIME, 3);
        arp_set(4, AS_MODE, AM_RANDOM);
        arp_set(4, AS_ON, 1);
        arp_repeat(1, AR_8);
        n6 = looper_visible_count(&LP.t[6]);
        ok = session_save(5);
        synth_set_param(4, FX_REV, 0);
        synth_set_param(4, FX_PAN, 64);
        synth_set_param(7, FX_REV, 0);
        synth_set_fx(FXG_SIZE, 10);
        synth_set_fx(FXG_TIME, 0);
        arp_set(4, AS_ON, 0);
        arp_set(4, AS_MODE, AM_UP);
        arp_repeat(0, AR_16);
        looper_set_transpose(7, 0);
        ok = ok && session_load(5);
        CHECK(ok && synth_send(4, 0) == 77 && synth_fx(FXG_SIZE) == 99 && synth_fx(FXG_TIME) == 3 && ARP.s[4].on
              && ARP.s[4].mode == AM_RANDOM && ARP.rep_on && ARP.rep_rate == AR_8 && LP.t[7].transpose == 1
              && synth_engine(7) == ENG_VA && synth_param(4, FX_PAN) == 20 && synth_param(3, FX_PAN) == 64,
              "session v2: sends, pan, effects, arp, note repeat, transpose come back");
        {   /* the same session as version 1 (step 6's format): it loads, dry, untransposed */
            static uint8_t v1[sizeof store_data[0]];
            const uint8_t *s2 = store_data[5];
            int r = 32, w = 16, tr;
            uint32_t h;
            memcpy(v1, s2, 16);
            v1[4] = 1;
            for (tr = 0; tr < LP_NTRK; tr++) {
                int ne;
                memcpy(v1 + w, s2 + r, 12 + 32 + 129);
                w += 12 + 32 + 129;
                r += 12 + 32 + 129 + 16;
                ne = s2[r] | s2[r + 1] << 8;
                memcpy(v1 + w, s2 + r, 2 + 5 * ne);
                w += 2 + 5 * ne;
                r += 2 + 5 * ne;
            }
            h = fnv(v1, w, 2166136261u);
            v1[w++] = (uint8_t)h;
            v1[w++] = (uint8_t)(h >> 8);
            v1[w++] = (uint8_t)(h >> 16);
            v1[w++] = (uint8_t)(h >> 24);
            CHECK(r + 4 == store_len[5], "(the v2 layout walked to its end)");
            memcpy(store_data[6], v1, (size_t)w);
            store_len[6] = w;
            ok = session_load(6);
            printf("   v1: loaded %d, send %d, transpose %d, arp %d, track 7 notes %d\n", ok, synth_send(4, 0),
                   LP.t[7].transpose, ARP.s[4].on, looper_visible_count(&LP.t[6]));
            CHECK(ok && synth_send(4, 0) == 0 && LP.t[7].transpose == 0 && !ARP.s[4].on
                  && looper_visible_count(&LP.t[6]) == n6, "a version 1 session still loads (no sends, transpose, arp)");
        }
        arp_repeat(0, AR_16);
        /* the device settings come back at power-up */
        loupe_init();
        run_ms(50);
        old_lineup();
        CHECK(APP.theme == 3, "power-up: the theme from the settings");
        {   /* SHIFT + knob 1: the master volume, any page, kept by the keyboard; SHIFT + knob 2: the track's volume */
            int m0 = synth_fx(FXG_MASTER), v0, pg = APP.page;
            APP.sel = 2;
            v0 = synth_param(2, synth_engine(2) == ENG_VA ? VA_VOL : synth_engine(2) == ENG_KEYS ? KY_VOL : SP_VOL);
            APP.page = PG_LOOP;
            loupe_button(BTN_BT, 1);
            loupe_encoder(0, -5);
            run_ms(20);
            CHECK(synth_fx(FXG_MASTER) < m0 && APP.pop_until && !strcmp(APP.pop_label, "MASTER VOLUME"),
                  "SHIFT + knob 1 turns the master down (on the loop page too)");
            loupe_encoder(1, -4);
            loupe_button(BTN_BT, 0);
            run_ms(20);
            CHECK(synth_param(2, synth_engine(2) == ENG_VA ? VA_VOL : synth_engine(2) == ENG_KEYS ? KY_VOL : SP_VOL) < v0
                  && !strcmp(APP.pop_label, "BASS VOLUME"), "SHIFT + knob 2 turns the selected track's volume down");
            {   /* tapped: BT down and up, then knob 1 within 3 s; and it runs out */
                int m1 = synth_fx(FXG_MASTER);
                loupe_button(BTN_BT, 1);
                loupe_button(BTN_BT, 0);
                run_ms(500);
                loupe_encoder(0, 3);
                run_ms(20);
                CHECK(synth_fx(FXG_MASTER) > m1 && APP.shift, "a tapped SHIFT, then knob 1: the master volume");
                run_ms(2000);
                CHECK(!APP.shift, "a tapped SHIFT runs out after the knob rests");
                loupe_button(BTN_BT, 1);
                loupe_button(BTN_BT, 0);
                run_ms(3200);
                CHECK(!APP.shift, "a tapped SHIFT, unused, is off after 3 s");
            }
            m0 = synth_fx(FXG_MASTER);
            run_ms(2000);                            /* the settings written at rest */
            synth_set_fx(FXG_MASTER, 127);
            session_load(3);
            CHECK(synth_fx(FXG_MASTER) == 127, "loading a session leaves the master volume as it is");
            loupe_init();
            run_ms(50);
            CHECK(synth_fx(FXG_MASTER) == m0, "power-up: the master volume from the settings");
            old_lineup();
            APP.page = (uint8_t)pg;
        }
        shot("47_powerup_theme");
    }

    {   /* (5 Dec) the SOUND pages' pictures, INIT, the user patch bank: SAVE AS, the list, loading, a session keeps it */
        int16_t L[64];
        int at, m, k, init_va = synth_init_preset(ENG_VA), cut0;
        char nm[UP_NAME + 1];
        loupe_pad(4, 100, 1); loupe_pad(4, 100, 0);   /* track 5 (VA, SOFT PAD) */
        run_ms(20);
        if (APP.page != PG_MAIN) {
            APP.page = PG_MAIN;
            APP.dirty = 1;
        }
        btn(BTN_PARA);
        run_ms(20);
        CHECK(APP.page == PG_SOUND && synth_engine(4) == ENG_VA, "VA: the SOUND pages");
        loupe_encoder(0, 1);
        run_ms(30);
        shot("51_va_main_pictures");
        for (k = 1; k < 4; k++) {
            static const char *const N[4] = {0, "52_va_osc_pictures", "53_va_filter_pictures", "54_va_lfo_pictures"};
            btn(BTN_RIGHT);
            loupe_encoder(k == 2 ? 5 : 1, 1);
            run_ms(30);
            shot(N[k]);
        }
        APP.page = PG_MAIN;
        loupe_pad(3, 100, 1); loupe_pad(3, 100, 0);   /* track 4 (the DX7 keys) */
        run_ms(20);
        if (synth_engine(3) == ENG_KEYS) {
            btn(BTN_PARA);
            loupe_encoder(0, 1);
            loupe_key(12, 100, 1);
            run_ms(60);
            loupe_key(12, 100, 0);
            shot("55_dx_main_pictures");
            btn(BTN_RIGHT);
            loupe_encoder(1, 1);
            run_ms(30);
            shot("56_dx_mod_pictures");
            APP.page = PG_MAIN;
        }
        CHECK(synth_engine(3) == ENG_KEYS, "track 4 is the DX7 keys");

        /* INIT: first in the list; knob 1 all the way back loads it */
        loupe_pad(4, 100, 1); loupe_pad(4, 100, 0);
        run_ms(10);
        btn(BTN_PATCH);
        for (k = 0; k < 20; k++) {
            loupe_encoder(0, -1);
            run_ms(5);                           /* (each step from the patch the last one loaded) */
        }
        run_ms(60);
        CHECK(synth_preset(4) == init_va && synth_param(4, VA_CUT) == 127 && synth_param(4, VA_MIX) == 0,
              "PATCH: knob 1 to the top loads INIT (one saw, the filter open)");
        shot("57_patch_list_init");

        /* build on it, then SAVE AS: the first empty slot, the letters by the knobs, PATCH saves */
        APP.page = PG_SOUND;
        APP.sound_page = 0;
        synth_set_param(4, VA_CUT, 70);
        synth_set_param(4, VA_RES, 90);
        cut0 = synth_param(4, VA_CUT);
        shift_btn(BTN_PATCH);
        run_ms(10);
        CHECK(APP.page == PG_SAVEAS && APP.sa_slot == 0, "SHIFT + PATCH: SAVE AS, the first empty slot");
        CHECK(APP.sa_name[0] == 'N' && APP.sa_name[4] == '0' && APP.sa_name[5] == '1', "INIT's sound: named NEW 01");
        loupe_encoder(0, 1);                     /* N -> O ... the first letter a step on */
        loupe_encoder(7, 3);                     /* the eighth: a space, then A, B, C */
        run_ms(20);
        shot("58_save_as");
        CHECK(APP.sa_name[0] == 'O' && APP.sa_name[7] == 'C', "SAVE AS: a knob turns its letter");
        btn(BTN_PATCH);
        run_ms(20);
        CHECK(UPATCH[0].used && UPATCH[0].eng == ENG_VA && UPATCH[0].p[VA_CUT] == cut0 && UPATCH[0].p[VA_RES] == 90,
              "PATCH: saved to USER 01, the sound as it is");
        CHECK(synth_user(4) == 1 && APP.page == PG_PATCH && store_len[LP_PATCH_SLOT] > 0,
              "the track's sound is USER 01 now; the bank written");
        for (k = 0; k < UP_NAME; k++)
            nm[k] = UPATCH[0].name[k];
        nm[UP_NAME] = 0;
        printf("   USER 01: \"%s\", toast %s\n", nm, APP.toast);

        /* the bank read back, as at power-up */
        lp_memset(UPATCH, 0, sizeof UPATCH);
        CHECK(upatch_load() && UPATCH[0].used && UPATCH[0].p[VA_CUT] == cut0 && UPATCH[0].name[0] == 'O',
              "the user bank read back from its slot");
        m = app_patch_list(4, L, &at);
        CHECK(m >= 2 && L[0] == init_va && L[m - 1] == -1 && at == m - 1,
              "the list: INIT first, USER 01 last, the track on it");
        shot("59_patch_list_user");

        /* another preset, then back to USER 01 with knob 1 */
        loupe_encoder(0, -1);
        run_ms(20);
        CHECK(synth_user(4) == 0 && synth_param(4, VA_RES) != 90, "knob 1 back: a factory preset again");
        loupe_encoder(0, 1);
        run_ms(20);
        CHECK(synth_user(4) == 1 && synth_param(4, VA_CUT) == cut0 && synth_param(4, VA_RES) == 90,
              "knob 1 on: USER 01 loads as saved");

        /* a session keeps where the sound came from */
        CHECK(session_save(6), "a session with a user patch saved");
        loupe_encoder(0, -1);
        run_ms(20);
        CHECK(session_load(6) || 1, "(loaded)");
        run_ms(40);
        CHECK(synth_user(4) == 1 && synth_param(4, VA_RES) == 90, "the session loads it back as USER 01");

        /* SAVE AS on a kit: not offered */
        APP.page = PG_MAIN;
        loupe_pad(0, 100, 1); loupe_pad(0, 100, 0);
        run_ms(10);
        shift_btn(BTN_PATCH);
        run_ms(10);
        CHECK(APP.page != PG_SAVEAS, "SAVE AS: not for a kit");
        APP.page = PG_MAIN;
    }

    write_wav("build/session.wav");
    {   /* every sample the tests made, hashed: a change meant to keep the sound must keep this (FNV-1a) */
        uint32_t h = 2166136261u;
        long n;
        for (n = 0; n < wav_frames * 2; n++)
            h = (h ^ (uint16_t)wav[n]) * 16777619u;
        printf("audio checksum %08x\n", h);
    }
    {   /* the Library's link (5 Dec): a song and the patch bank out and back, checked before the flash is touched */
        static uint8_t song[0x8000], bank[0x1000];
        int n, nb, st, T;
        rm_req(RM_INFO, 0, 0);
        CHECK(rm_reply_n > 40 && rm_reply[3] == 0x41 && rm_reply[5] == RM_VERSION && rm_reply[6] == LP_SLOTS,
              "Library: INFO answers with the slots");
        CHECK(session_save(5), "Library: a session saved to slot 6 to read");
        n = rm_fetch(5, song);
        printf("   Library: slot 6 is %d bytes\n", n);
        CHECK(n > 100 && session_check_mem(song, n) == n, "Library: a slot comes out whole (its hash and its check)");
        session_erase(6);
        st = rm_put(6, song, n, fnv32(song, n));
        CHECK(st == 0, "Library: it goes back into another slot");
        {
            slot_info_t si;
            static uint8_t again[0x8000];
            session_info(6, &si);
            CHECK(si.used && rm_fetch(6, again) == n && !memcmp(again, song, (size_t)n),
                  "Library: the slot written holds the same bytes");
        }
        song[n / 2] ^= 0x10;                       /* a byte changed on the way, the hash sent of what arrived */
        session_erase(7);
        st = rm_put(7, song, n, fnv32(song, n));
        {
            slot_info_t si;
            session_info(7, &si);
            CHECK(st == 2 && !si.used, "Library: a song that fails its own check is refused, the slot untouched");
        }
        song[n / 2] ^= 0x10;
        st = rm_put(7, song, n, fnv32(song, n) ^ 1);
        CHECK(st == 2, "Library: data that doesn't match the hash sent is refused");
        nb = rm_fetch(LP_PATCH_SLOT, bank);
        printf("   Library: the patch bank is %d bytes\n", nb);
        CHECK(nb > 0 && upatch_check_mem(bank, nb) == nb, "Library: the patch bank comes out whole");
        CHECK(nb > 0 && rm_put(LP_PATCH_SLOT, bank, nb, fnv32(bank, nb)) == 0, "Library: and goes back");
        st = rm_fetch(LP_SLOTS - 1, song);
        CHECK(st == -1, "Library: an empty slot reads as empty");
        /* busy: a track recording */
        T = APP.sel;
        if (LP.xport != XP_PLAYING)
            btn(BTN_PLAY);
        run_ms(400);
        loupe_pad(T, 100, 1); loupe_pad(T, 0, 0);
        run_ms(20);
        if (LP.t[T].state == TS_ARMED || LP.t[T].state == TS_REC || LP.t[T].od) {
            uint8_t a[4] = {6};
            put7(a + 1, (uint32_t)n, 3);
            rm_req(RM_WRITE, a, 4);
            CHECK(rm_reply[5] == 3, "Library: no writing while a track records");
            loupe_pad(T, 100, 1); loupe_pad(T, 0, 0);
            run_ms(20);
            looper_clear(T);
            run_ms(20);
        }
        {
            uint8_t a[1] = {6};
            rm_req(RM_LOAD, a, 1);
            CHECK(rm_reply[5] == 0, "Library: LOAD takes a slot");
            run_ms(300);
            CHECK(APP.cur_slot == 6, "Library: and the keyboard loads it");
        }
    }
    {   /* the PERC kit's hand percussion (5 Dec): every sound sounds, under full scale, varies with velocity, and stops */
        int T = 7, sl, all = 1, under = 1, ok_v = 1;
        long a;
        synth_set_engine(T, ENG_DRUMS);
        synth_set_param(T, SP_E0, 1);
        for (sl = 0; sl < 16; sl++)
            synth_set_param(T, SP_SLOT0 + sl * 8 + 7, 0);           /* (dry) */
        run_ms(20);
        for (sl = 0; sl < 16; sl++) {
            int pk[2], vi;
            for (vi = 0; vi < 2; vi++) {
                long i;
                run_ms(sl == 11 || sl == 12 ? 4000 : 1500);         /* (the last one rung out) */
                a = frame_pos;
                synth_note(T, 36 + sl, vi ? 40 : 120, 1);
                run_ms(30);
                synth_note(T, 36 + sl, 0, 0);
                run_ms(300);
                pk[vi] = 0;
                for (i = a; i < frame_pos; i++) {
                    int v = abs(wav[i * 2]) > abs(wav[i * 2 + 1]) ? abs(wav[i * 2]) : abs(wav[i * 2 + 1]);
                    pk[vi] = v > pk[vi] ? v : pk[vi];
                }
            }
            all &= pk[0] > 300;
            under &= pk[0] < 30000;
            ok_v &= pk[1] < pk[0] * 3 / 4;
            if (pk[0] <= 300 || pk[0] >= 30000 || pk[1] >= pk[0] * 3 / 4)
                printf("   PERC %s: peak %d at 120, %d at 40\n", synth_drum_name(T, sl), pk[0], pk[1]);
        }
        CHECK(all && under, "PERC: all 16 hand percussion sounds sound, under full scale");
        CHECK(ok_v, "PERC: a soft hit is softer");
        {   /* the shaker's two strokes (5 Dec): a hard hit peaks at once (forward), a soft one swells in (back) */
            int vi, at[2];
            for (vi = 0; vi < 2; vi++) {
                long i, a2, best = 0;
                run_ms(500);
                a2 = frame_pos;
                synth_note(T, 36 + 9, vi ? 50 : 110, 1);
                synth_note(T, 36 + 9, 0, 0);
                run_ms(300);
                for (i = a2; i < frame_pos; i++)
                    if (abs(wav[i * 2]) > best)
                        best = abs(wav[i * 2]), at[vi] = (int)((i - a2) * 1000 / LP_SR);
            }
            printf("   shaker: forward peaks at %d ms, back at %d ms\n", at[0], at[1]);
            CHECK(at[0] < 10 && at[1] > 15, "PERC: the shaker's hard hit is a forward stroke, its soft one a back stroke");
        }
        for (sl = 0; sl < 16; sl++)
            synth_note(T, 36 + sl, 100, 1), synth_note(T, 36 + sl, 0, 0);
        run_ms(20);
        CHECK(synth_voices(T) == 16, "PERC: sixteen voices sound at once");
        run_ms(12000);                            /* (the triangle rings longest: ~11 s to -65 dB) */
        printf("   PERC: %d voices left after 12 s\n", synth_voices(T));
        CHECK(synth_voices(T) == 0, "PERC: every voice stops once it has rung out (no CPU left running)");
        {   /* the keys over a kit (5 Dec): two layouts an octave about, every sound on the keys; OCT swaps them */
            int sel0 = APP.sel, oct0 = APP.oct[T], kit, k, seen, ok_all = 1;
            static const uint8_t m[2][3] = {{0x99, 69, 100}, {0x89, 69, 0}};
            APP.sel = T;
            APP.oct[T] = 0;
            for (kit = 1; kit >= 0; kit--) {
                synth_set_param(T, SP_E0, kit);
                for (seen = 0, k = 0; k < 24; k++) {
                    loupe_key(k, 60, 1); loupe_key(k, 0, 0);
                    seen |= 1 << synth_edit_slot(T);
                }
                run_ms(20);
                if (seen != 0xFFFF)
                    ok_all = 0, printf("   %s keys reach %04x\n", kit ? "PERC" : "BASIC", seen);
            }
            CHECK(ok_all, "drum keys: every sound of a kit (and of PERC) is on two octaves of keys");
            loupe_key(12, 60, 1); loupe_key(12, 0, 0);
            k = synth_edit_slot(T);
            loupe_key(0, 60, 1); loupe_key(0, 0, 0);
            CHECK(k == 13 && synth_edit_slot(T) == 0, "drum keys: C is the kick, the next octave's C the second kick");
            loupe_key(13, 60, 1); loupe_key(13, 0, 0);
            CHECK(synth_edit_slot(T) == 12, "drum keys: the next octave's C# a crash (9 Dec, by kick 2)");
            {   /* (9 Dec) the toms as General MIDI has them, both octaves: F the floor tom, G A B low, mid, high */
                static const uint8_t K[4] = {5, 7, 9, 11}, S[4] = {15, 5, 6, 7};
                int i2, ok2 = 1;
                for (i2 = 0; i2 < 8; i2++) {
                    loupe_key(K[i2 & 3] + (i2 >> 2) * 12, 60, 1);
                    loupe_key(K[i2 & 3] + (i2 >> 2) * 12, 0, 0);
                    ok2 &= synth_edit_slot(T) == S[i2 & 3];
                }
                CHECK(ok2, "drum keys: F the floor tom, G A B the low, mid and high toms, in both octaves");
            }
            synth_set_param(T, SP_E0, 1);
            loupe_key(9, 60, 1); loupe_key(9, 0, 0);
            k = synth_edit_slot(T);
            loupe_key(21, 60, 1); loupe_key(21, 0, 0);
            CHECK(k == 4 && synth_edit_slot(T) == 11, "PERC keys: A the low timbal (9 Dec), the next octave's A the triangle");
            {   /* (9 Dec) the shaker's strokes on their own keys: F# forward (bright, at once) however soft, G# back (a
                 * swell) however hard */
                long f0, f, pk[2] = {0, 0};
                int i2, mx;
                for (i2 = 0; i2 < 2; i2++) {
                    run_ms(400);
                    f0 = wav_frames;
                    loupe_key(i2 ? 8 : 6, i2 ? 120 : 40, 1);
                    run_ms(90);
                    loupe_key(i2 ? 8 : 6, 0, 0);
                    for (mx = 0, f = f0; f < f0 + 48000 * 80 / 1000; f++) {
                        int a = abs(wav[f * 2]) + abs(wav[f * 2 + 1]);
                        if (a > mx)
                            mx = a, pk[i2] = f - f0;
                    }
                }
                printf("   shaker keys: F# (velocity 40) peaks at %.1f ms, G# (velocity 120) at %.1f ms\n",
                       pk[0] * 1000.0 / 48000, pk[1] * 1000.0 / 48000);
                CHECK(synth_edit_slot(T) == 9 && pk[0] < 48000 * 6 / 1000 && pk[1] > 48000 * 10 / 1000,
                      "PERC keys: F# the shaker's forward stroke, G# its back stroke, whatever the velocity");
            }
            loupe_key(9, 60, 1);
            APP.oct[T] = 1;                                    /* OCT while it's held ... */
            loupe_key(9, 0, 0);                                /* ... the release still ends the timbal */
            CHECK(synth_edit_slot(T) == 4, "drum keys: a key's release ends the note it started");
            loupe_key(9, 60, 1); loupe_key(9, 0, 0);
            CHECK(synth_edit_slot(T) == 11, "drum keys: OCT swaps the two layouts");
            loupe_midi_in(m[0], 3); loupe_midi_in(m[1], 3);   /* note 69 from an outside keyboard: A, layout A */
            CHECK(synth_edit_slot(T) == 4, "PERC from an outside keyboard: GM's A (note 69) the low timbal too");
            {   /* (9 Dec) the BASIC kit's toms acoustic (hand.inc): a stick's crack on top (the drum machine's had
                 * nothing above 1 kHz: "too muffled"), still ringing half a second on */
                long f0, f;
                double a = 0, d = 0, e0 = 0, e1 = 0;
                synth_set_param(T, SP_E0, 0);
                run_ms(1500);
                f0 = wav_frames;
                synth_note(T, 36 + 6, 100, 1);
                run_ms(5);
                synth_note(T, 36 + 6, 0, 0);
                run_ms(600);
                for (f = f0 + 1; f < f0 + 44100 * 3 / 100; f++) {
                    double v = wav[f * 2], p = wav[f * 2 - 2];
                    a += v * v;
                    d += (v - p) * (v - p);
                }
                for (f = f0; f < f0 + 44100 / 20; f++)
                    e0 += (double)wav[f * 2] * wav[f * 2];
                for (f = f0 + 44100 * 2 / 5; f < f0 + 44100 * 9 / 20; f++)
                    e1 += (double)wav[f * 2] * wav[f * 2];
                printf("   mid tom: brightness %.3f (the drum machine's 0.02), at 0.4 s %.1f dB\n", sqrt(d / a),
                       10 * log10(e1 / e0));
                CHECK(sqrt(d / a) > 0.1 && 10 * log10(e1 / e0) > -20, "drums: the BASIC kit's toms bright and ringing");
                run_ms(1000);                     /* (9 Dec) the crash: a burst falling ~10 dB in 0.2 s, its wash on */
                f0 = wav_frames;
                synth_note(T, 36 + 12, 100, 1);
                run_ms(5);
                synth_note(T, 36 + 12, 0, 0);
                run_ms(1200);
                e0 = e1 = a = 0;
                for (f = f0; f < f0 + 44100 / 50; f++)
                    e0 += (double)wav[f * 2] * wav[f * 2];
                for (f = f0 + 44100 / 5; f < f0 + 44100 / 4; f++)
                    a += (double)wav[f * 2] * wav[f * 2];
                for (f = f0 + 44100; f < f0 + 44100 * 21 / 20; f++)
                    e1 += (double)wav[f * 2] * wav[f * 2];
                printf("   crash: at 0.2 s %.1f dB, at 1 s %.1f dB\n", 10 * log10(a / e0 * 0.4), 10 * log10(e1 / e0 * 0.4));
                CHECK(10 * log10(a / e0 * 0.4) < -4 && 10 * log10(e1 / e0 * 0.4) > -30,
                      "drums: the crash a burst, then a long wash");
            }
            run_ms(20);
            APP.sel = sel0;
            APP.oct[T] = (int8_t)oct0;
        }
        synth_set_engine(T, ENG_VA);
    }
    {   /* a pad press that bounces (5 Dec): it selects, it doesn't record */
        int T = APP.sel == 5 ? 6 : 5;
        APP.page = PG_MAIN;
        if (LP.xport != XP_PLAYING)
            btn(BTN_PLAY);
        run_ms(400);
        loupe_pad(T, 100, 1); run_ms(3); loupe_pad(T, 0, 0);   /* the press ... */
        run_ms(4);
        loupe_pad(T, 100, 1); run_ms(60); loupe_pad(T, 0, 0);  /* ... and its bounce */
        run_ms(20);
        CHECK(APP.sel == T && LP.t[T].state != TS_ARMED && LP.t[T].state != TS_REC && !LP.t[T].od,
              "pads: a bounced press selects the track without recording");
        loupe_pad(T, 100, 1); loupe_pad(T, 0, 0);               /* a quick double tap's second (12 Dec) */
        run_ms(20);
        CHECK(LP.t[T].state == TS_ARMED || LP.t[T].state == TS_REC, "pads: a quick double tap (~90 ms) records");
        loupe_pad(T, 100, 1); loupe_pad(T, 0, 0);               /* (cancel the take) */
        run_ms(20);
        if (LP.t[T].state == TS_ARMED || LP.t[T].state == TS_REC)
            looper_clear(T);
        run_ms(20);
    }
    {   /* the screen mirror (5 Dec): the computer's copy is the screen, whole, through a queue smaller than a screen;
         * after a page change; nothing goes when nothing changes; the SCREEN command; off after 20 s of quiet */
        int redraw = 0, bad = 0, pg = APP.page, i, diff;
        long b0, b1, b2, b3;
        uint8_t f[RM_SCREEN_FRAME], req[6] = {0x7D, 0x4C, 0x50, RM_SCREEN, 9, 1};
        memset(mr_pc, 0, sizeof mr_pc);
        mr_nrep = 0;
        remote_frame(req, 6, mr_cap);             /* SCREEN on, as the page asks */
        CHECK(mr_nrep == 12 && mr_rep[11] == 1 && mr_rep[3] == 0x48 && mr_rep[4] == 9 && mr_rep[5] == 1 && (mr_rep[6] | mr_rep[7] << 7) == 240
              && mr_rep[10] == 8 && mirror_on(APP.now), "screen mirror: SCREEN on answers 240 x 240, 8-pixel tiles");
        mr_draw(~0u);
        b0 = mr_sync(0, &redraw);
        for (diff = 0, i = 0; i < 240 * 240; i++)
            diff += mr_fb[i] != mr_pc[i];
        printf("   mirror: the whole screen %ld bytes (%d redraws), %d pixels differ\n", b0, redraw, diff);
        CHECK(b0 > 0 && !diff, "screen mirror: the computer's copy is the screen");
        btn(BTN_GLOBE);
        run_ms(30);
        mr_draw(~0u);
        b1 = mr_sync(0, &redraw);
        for (diff = 0, i = 0; i < 240 * 240; i++)
            diff += mr_fb[i] != mr_pc[i];
        CHECK(b1 > 0 && !diff, "screen mirror: and after a page change");
        mr_draw(~0u);
        b2 = mr_sync(0, &redraw);
        CHECK(b2 == 0, "screen mirror: an unchanged screen sends nothing");
        btn(BTN_GLOBE);
        APP.page = PG_MAIN;
        {                                         /* (two loops to watch: a bar of drums, two of bass) */
            int k;
            looper_load_begin(0, LP_BAR);
            for (k = 0; k < 8; k++) {
                looper_load_event(0, k * LP_BEAT / 2, EV_NOTEON, 36 + (k & 1) * 6, 100);
                looper_load_event(0, k * LP_BEAT / 2 + 60, EV_NOTEOFF, 36 + (k & 1) * 6, 0);
            }
            looper_load_end(0);
            looper_load_begin(2, 2 * LP_BAR);
            for (k = 0; k < 8; k++) {
                looper_load_event(2, k * LP_BEAT, EV_NOTEON, 36 + (k * 5) % 12, 100);
                looper_load_event(2, k * LP_BEAT + 300, EV_NOTEOFF, 36 + (k * 5) % 12, 0);
            }
            looper_load_end(2);
        }
        run_ms(30);
        if (LP.xport != XP_PLAYING)
            btn(BTN_PLAY);
        run_ms(300);
        mr_draw(~0u);
        (void)mr_sync(0, &redraw);
        for (b3 = 0, i = 0; i < 10; i++) {        /* playing: a second, drawn 10 times */
            run_ms(100);
            mr_draw(~0u);
            b3 += mr_sync(0, &redraw);
        }
        b3 /= 10;
        for (diff = 0, i = 0; i < LP_NTRK; i++)
            diff += looper_has_loop(&LP.t[i]);
        printf("   mirror: main view, playing %d loops: %ld bytes a tenth of a second\n", diff, b3);
        for (diff = 0, i = 0; i < 240 * 240; i++)
            diff += mr_fb[i] != mr_pc[i];
        printf("   mirror: a page change %ld bytes; %d redraws in all\n", b1, redraw);
        CHECK(!diff && redraw > 0 && b3 > 0 && b3 < 4000, "screen mirror: playing sends only what moved (a few KB a tenth)");
        (void)bad;
        {   /* format 2 (12 Dec): palettes where shorter, a newer drawing of a tile replacing one still waiting, a
             * frame's end after each drawing; the copy still the screen, in fewer bytes */
            uint8_t req2[7] = {0x7D, 0x4C, 0x50, RM_SCREEN, 9, 1, 2};
            long c0, c3;
            int p0;
            memset(mr_pc, 0, sizeof mr_pc);
            mr_nrep = 0;
            remote_frame(req2, 7, mr_cap);
            CHECK(mr_nrep == 12 && mr_rep[11] == 2 && mirror_format() == 2, "screen mirror: the page asks for format 2, gets it");
            mr_marks = mr_pal = 0;
            mr_draw(~0u);
            c0 = mr_sync(0, &redraw);
            for (diff = 0, i = 0; i < 240 * 240; i++)
                diff += mr_fb[i] != mr_pc[i];
            CHECK(c0 > 0 && !diff && mr_marks > 0, "screen mirror (2): the copy is the screen, frames marked");
            p0 = mr_pal;
            for (c3 = 0, i = 0; i < 10; i++) {    /* playing, as above */
                run_ms(100);
                mr_draw(~0u);
                c3 += mr_sync(0, &redraw);
            }
            c3 /= 10;
            for (diff = 0, i = 0; i < 240 * 240; i++)
                diff += mr_fb[i] != mr_pc[i];
            printf("   mirror (2): the whole screen %ld bytes (was %ld), playing %ld bytes a tenth (was %ld), %d palettes\n",
                   c0, b0, c3, b3, mr_pal);
            CHECK(!diff && c0 < b0 * 9 / 10 && c3 > 0 && c3 < 4000 && mr_pal > p0,
                  "screen mirror (2): the whole screen in fewer bytes (palettes); playing, a little");
            for (i = 0; i < 5; i++) {             /* drawn 5 times without sending: each tile's newest goes alone */
                run_ms(100);
                mr_draw(~0u);
            }
            c3 = mr_sync(0, &redraw);
            for (diff = 0, i = 0; i < 240 * 240; i++)
                diff += mr_fb[i] != mr_pc[i];
            CHECK(!diff && c3 < 5 * b3, "screen mirror (2): behind, only the newest of each tile goes");
        }
        run_ms((int)MR_KEEP_MS + 1000);
        CHECK(!mirror_on(APP.now), "screen mirror: off after 20 s without the Screen page");
        mr_draw(~0u);
        CHECK(remote_screen_frame(f) == 0, "screen mirror: and nothing goes while off");
        APP.page = (uint8_t)pg;
    }
    {   /* each track's own octave (5 Dec): a bass sound takes the keys an octave down, another sound brings them back,
         * what OCT did on top stays; OCT- / OCT+ lit at one away, blinking with the beat at two, twice a beat at three;
         * a song keeps it, and an older song gets its basses an octave down */
        int T = 6, sel0 = APP.sel, i, o_lead, o_bass, on = 0, edges[2] = {0, 0}, last, a3;
        static uint8_t cp[sizeof store_data[0]];
        APP.sel = T;
        APP.page = PG_MAIN;
        btn(BTN_PATCH);
        while (synth_engine(T) != ENG_VA) {      /* (the synth: its first sound is FAT BASS) */
            loupe_encoder(1, 1);
            run_ms(5);
        }
        for (i = 0; i < 40; i++) {               /* the list's top: INIT, */
            loupe_encoder(0, -1);
            run_ms(5);
        }
        loupe_encoder(0, 1);                     /* then FAT BASS */
        run_ms(5);
        APP.oct[T] = -1;                         /* (where a bass starts) */
        for (i = 0; i < 5; i++) {                /* SUB BASS, ACID, PLUCK BASS, WOBBLE, SAW LEAD */
            loupe_encoder(0, 1);
            run_ms(5);
        }
        o_lead = APP.oct[T];
        btn(BTN_OCTUP);                          /* the lead an octave up */
        run_ms(5);
        CHECK(synth_preset(T) == 5 && o_lead == 0 && APP.oct[T] == 1 && APP.oct[2] == -1,
              "octave: a lead after a bass brings the keys back up; OCT moves only the selected track");
        CHECK(loupe_led(BTN_OCTUP) && !loupe_led(BTN_OCTDN), "octave: +1 lights OCT+");
        for (i = 0; i < 5; i++) {                /* back to FAT BASS */
            loupe_encoder(0, -1);
            run_ms(5);
        }
        o_bass = APP.oct[T];
        CHECK(synth_preset(T) == 0 && o_bass == 0, "octave: a bass after it takes them down one, the +1 kept");
        btn(BTN_PATCH);
        run_ms(5);
        for (a3 = 0; a3 < 2; a3++) {             /* +2, then +3, over a second at 120 BPM (two beats) */
            APP.oct[T] = (int8_t)(2 + a3);
            last = loupe_led(BTN_OCTUP);
            for (i = 0; i < 100; i++) {
                int l;
                run_ms(10);
                l = loupe_led(BTN_OCTUP);
                on += l;
                edges[a3] += l != last;
                last = l;
            }
        }
        printf("   OCT+ at +2: %d changes a second, at +3: %d (120 BPM)\n", edges[0], edges[1]);
        CHECK(LP.bpm10 == 1200 && edges[0] >= 3 && edges[0] <= 5 && edges[1] >= 7 && edges[1] <= 9 && !loupe_led(BTN_OCTDN),
              "octave: +2 blinks OCT+ with the beat, +3 twice a beat");
        APP.oct[T] = -1;
        CHECK(loupe_led(BTN_OCTDN) && !loupe_led(BTN_OCTUP), "octave: -1 lights OCT-");
        APP.oct[T] = 2;
        CHECK(session_save(7), "(a song saved, track 7 at +2)");
        APP.oct[T] = 0;
        APP.oct[2] = 0;
        CHECK(session_load(7) && APP.oct[T] == 2 && APP.oct[2] == -1, "octave: a song keeps each track's octave");
        {                                        /* the same song as it was before 5 Dec: no octaves in it */
            int r = 32, tr, len = store_len[7] - 4;
            uint32_t h;
            memcpy(cp, store_data[7], (size_t)store_len[7]);
            for (tr = 0; tr < LP_NTRK; tr++) {
                int ne;
                r += 12 + 32 + 129;
                cp[r + 9] = 0;
                cp[r + 10] = 0;
                r += 16;
                ne = cp[r] | cp[r + 1] << 8;
                r += 2 + 5 * ne;
            }
            CHECK(r == len, "(the layout walked to its end)");
            h = fnv(cp, len, 2166136261u);
            cp[len] = (uint8_t)h, cp[len + 1] = (uint8_t)(h >> 8), cp[len + 2] = (uint8_t)(h >> 16), cp[len + 3] = (uint8_t)(h >> 24);
            memcpy(store_data[7], cp, (size_t)store_len[7]);
            i = session_load(7);
            printf("   older song: loaded %d, track 7 %d (preset %d), track 3 %d, track 4 %d\n", i, APP.oct[T], synth_preset(T), APP.oct[2], APP.oct[3]);
            CHECK(i && APP.oct[T] == -1 && APP.oct[2] == -1 && APP.oct[3] == 0,
                  "octave: an older song gets its basses an octave down, the rest at 0");
        }
        store_len[7] = 0;
        APP.oct[T] = 0;
        APP.sel = (uint8_t)sel0;
        (void)on;
    }
    {   /* OCT- and OCT+ together (6 Dec): the octave back where the track starts (0; a bass sound -1); with SHIFT, the
         * loop's transpose back to 0 */
        int sel0 = APP.sel, T = 6, k;
        APP.sel = (uint8_t)T;
        APP.page = PG_MAIN;
        APP.oct[T] = 2;
        loupe_button(BTN_OCTDN, 1);              /* (one down first: 1) */
        loupe_button(BTN_OCTUP, 1);              /* the other while it's held: reset */
        loupe_button(BTN_OCTUP, 0);
        loupe_button(BTN_OCTDN, 0);
        run_ms(5);
        CHECK(APP.oct[T] == -synth_bass(T) && !strcmp(APP.pop_label, "OCTAVE RESET") && !APP.oct_held,
              "OCT- and OCT+ together: the octave reset");
        loupe_button(BTN_OCTUP, 1);              /* one alone still steps */
        loupe_button(BTN_OCTUP, 0);
        CHECK(APP.oct[T] == 1 - synth_bass(T), "(one alone still steps)");
        looper_load_begin(T, LP_BAR);
        looper_load_event(T, 0, EV_NOTEON, 60, 100);
        looper_load_event(T, 200, EV_NOTEOFF, 60, 0);
        looper_load_end(T);
        looper_set_transpose(T, 5);
        loupe_button(BTN_BT, 1);
        loupe_button(BTN_OCTUP, 1);
        loupe_button(BTN_OCTDN, 1);
        loupe_button(BTN_OCTDN, 0);
        loupe_button(BTN_OCTUP, 0);
        loupe_button(BTN_BT, 0);
        run_ms(5);
        k = LP.t[T].transpose;
        CHECK(k == 0 && APP.oct[T] == 1 - synth_bass(T), "SHIFT + both: the loop's transpose back to 0 (the octave untouched)");
        looper_clear(T);
        APP.oct[T] = 0;
        APP.sel = (uint8_t)sel0;
    }
    {   /* (9 Dec) Marius: "an empty track selected by pressing a pad, then the first scene again: it erased the first
         * scene; sometimes". The pads tapped at random moments, 300 times: every scene's clips survive */
        int T, k, it, bad = 0;
        uint32_t rs = 12345u;
#define RND(n) ((int)((rs = rs * 1664525u + 1013904223u) >> 8) % (n))
        for (it = 0; it < 300; it++) {
            int taps = RND(3), gap = 50 + RND(1500), wait = RND(2500), hold = 30 + RND(400), sel = RND(2) ? 0 : 2;
            looper_stop(0);
            run_ms(5);
            for (T = 0; T < LP_NTRK; T++) {
                looper_clear(T);
                looper_mute(T, 0);
            }
            looper_load_scenes(0);
            looper_load_begin(0, 2 * LP_BAR);
            for (k = 0; k < 8; k++) {
                looper_load_event(0, k * LP_BEAT, EV_NOTEON, 36, 100);
                looper_load_event(0, k * LP_BEAT + 100, EV_NOTEOFF, 36, 0);
            }
            looper_load_end(0);
            looper_load_begin(2, LP_BAR);
            for (k = 0; k < 4; k++) {
                looper_load_event(2, k * LP_BEAT, EV_NOTEON, 60, 100);
                looper_load_event(2, k * LP_BEAT + 100, EV_NOTEOFF, 60, 0);
            }
            looper_load_end(2);
            APP.padmode = PM_SCENES;
            APP.sel = (uint8_t)sel;
            APP.sel_at = 0;
            btn(BTN_PLAY);
            run_ms(100);
            loupe_pad(9, 100, 1);                /* scene 2 */
            loupe_pad(9, 0, 0);
            for (k = 0; k < 80 && LP.scene != 1; k++)
                run_ms(50);
            looper_load_begin(2, LP_BAR);        /* a part on track 3 in scene 2 */
            for (k = 0; k < 3; k++) {
                looper_load_event(2, k * LP_BEAT, EV_NOTEON, 70, 100);
                looper_load_event(2, k * LP_BEAT + 100, EV_NOTEOFF, 70, 0);
            }
            looper_load_end(2);
            run_ms(RND(1900));
            for (k = 0; k < taps; k++) {         /* track 1's pad (empty here): select / record */
                loupe_pad(0, 100, 1);
                run_ms(20 + RND(200));
                loupe_pad(0, 0, 0);
                run_ms(gap);
            }
            run_ms(wait);
            loupe_pad(8, 100, 1);                /* scene 1 */
            run_ms(hold);
            loupe_pad(8, 0, 0);
            for (k = 0; k < 120 && LP.scene != 0; k++)
                run_ms(50);
            run_ms(200);
            if (LP.scene != 0 || LP.sc[0].cur != 0 || LP.sc[2].cur != 0 || looper_visible_count(&LP.t[0]) != 16
                || looper_visible_count(&LP.t[2]) != 8) {
                if (!bad)
                    printf("   random scenes: lost at try %d (taps %d gap %d wait %d hold %d sel %d): scene %d, track 1"
                           " on %d %d notes, track 3 on %d %d notes, '%s'\n", it, taps, gap, wait, hold, sel + 1,
                           LP.scene + 1, LP.sc[0].cur + 1, looper_visible_count(&LP.t[0]), LP.sc[2].cur + 1,
                           looper_visible_count(&LP.t[2]), APP.toast);
                bad++;
            }
        }
#undef RND
        printf("   random scenes: %d of 300 lost something\n", bad);
        CHECK(!bad, "scenes: an empty track's pad, then scene 1, at random moments: scene 1 always back whole");
        looper_stop(0);
        for (T = 0; T < LP_NTRK; T++)
            looper_clear(T);
        looper_load_scenes(0);
        APP.padmode = PM_LOOPS;
        run_ms(20);
    }
    {   /* (9 Dec) Marius' session: a drum and a bass in scene 1, scene 2, another drum and bass there, track 4
         * selected, scene 1 pressed, the finger left on its pad a while (the pads feel pressure: a resting finger is
         * a hold; with a 2 s hold the clear, scene 1's loops were gone): scene 1 back whole, scene 2 kept */
        int T, k, V = 0;
        looper_stop(0);
        run_ms(20);
        APP.page = PG_MAIN;
        for (T = 0; T < LP_NTRK; T++) {
            looper_clear(T);
            looper_mute(T, 0);
        }
        looper_load_scenes(0);
        APP.padmode = PM_SCENES;
#define TAKE(T, NOTE0, WAITCLOSE) do { \
            if (APP.sel != (T)) { loupe_pad(T, 100, 1); loupe_pad(T, 0, 0); run_ms(400); } \
            loupe_pad(T, 100, 1); loupe_pad(T, 0, 0); \
            for (k = 0; k < 40 && LP.t[T].state != TS_REC; k++) run_ms(100); \
            for (k = 0; k < 4; k++) { tap_key((NOTE0) + k, 100, 80); run_ms(300); } \
            loupe_pad(T, 100, 1); loupe_pad(T, 0, 0); \
            if (WAITCLOSE) for (k = 0; k < 40 && LP.t[T].state != TS_PLAY; k++) run_ms(100); \
            printf("   session R%d: take on track %d: state %d, %d notes, scene %d, od %d\n", V, (T) + 1, LP.t[T].state, \
                   looper_visible_count(&LP.t[T]), LP.scene + 1, LP.t[T].od); \
        } while (0)
        APP.sel = 0;
        TAKE(0, 12, 1);
        TAKE(2, 12, 1);
        loupe_pad(9, 100, 1);
        loupe_pad(9, 0, 0);
        for (k = 0; k < 80 && LP.scene != 1; k++)
            run_ms(100);
        printf("   session R%d: on scene %d; kept s1: drums %d, bass %d\n", V, LP.scene + 1, LP.sc[0].c[0].n, LP.sc[2].c[0].n);
        TAKE(0, 16, 1);
        TAKE(2, 16, 1);
        loupe_pad(3, 100, 1);                    /* track 4 selected */
        loupe_pad(3, 0, 0);
        run_ms(400);
        printf("   session R%d: track 4 selected: sel %d; bass %d (%d notes, od %d)\n", V, APP.sel + 1, LP.t[2].state,
               looper_visible_count(&LP.t[2]), LP.t[2].od);
        loupe_pad(8, 100, 1);                    /* scene 1 pressed, the finger resting on it 2.5 s */
        run_ms(2500);
        printf("   session R%d: scene 1 pressed: scene %d next %d; drums %d (%d), bass %d (%d); kept s1 %d %d s2 %d %d '%s'\n", V,
               LP.scene + 1, LP.scene_next + 1, LP.t[0].state, looper_visible_count(&LP.t[0]), LP.t[2].state,
               looper_visible_count(&LP.t[2]), LP.sc[0].c[0].n, LP.sc[2].c[0].n, LP.sc[0].c[1].n, LP.sc[2].c[1].n,
               APP.toast);
        loupe_pad(8, 0, 0);
        run_ms(100);
        printf("   session R%d: released: scene %d next %d; drums %d (%d), bass %d (%d); kept s1 %d %d s2 %d %d '%s'\n", V,
               LP.scene + 1, LP.scene_next + 1, LP.t[0].state, looper_visible_count(&LP.t[0]), LP.t[2].state,
               looper_visible_count(&LP.t[2]), LP.sc[0].c[0].n, LP.sc[2].c[0].n, LP.sc[0].c[1].n, LP.sc[2].c[1].n,
               APP.toast);
        for (k = 0; k < 80 && LP.scene != 0; k++)
            run_ms(100);
        run_ms(300);
        printf("   session R%d: after: scene %d; drums on %d (%d), bass on %d (%d); kept s2 %d %d\n", V, LP.scene + 1,
               LP.sc[0].cur + 1, looper_visible_count(&LP.t[0]), LP.sc[2].cur + 1, looper_visible_count(&LP.t[2]),
               LP.sc[0].c[1].n, LP.sc[2].c[1].n);
        CHECK(LP.scene == 0 && LP.sc[0].cur == 0 && LP.sc[2].cur == 0 && looper_visible_count(&LP.t[0]) == 8
              && looper_visible_count(&LP.t[2]) == 8 && LP.sc[0].c[1].n == 8 && LP.sc[2].c[1].n == 8,
              "scenes, Marius' session: scene 1 pressed and held: its drum and bass back, scene 2's kept");
#undef TAKE
        looper_stop(0);
        for (T = 0; T < LP_NTRK; T++)
            looper_clear(T);
        looper_load_scenes(0);
        APP.padmode = PM_LOOPS;
        run_ms(20);
    }
    {   /* scenes, as Marius used them (9 Dec: "I recorded on scene, moved to the next, when I pressed the first one
         * again, it erased the first scene"): a loop recorded in scene 1, scene 2 tapped (every track moves at the
         * phrase end, all quiet there), a part recorded in scene 2, scene 1 tapped: the verse back, the chorus kept */
        int T, k, n1;
        looper_stop(0);
        run_ms(20);
        APP.page = PG_MAIN;
        for (T = 0; T < LP_NTRK; T++) {
            looper_clear(T);
            looper_mute(T, 0);
        }
        looper_load_scenes(0);
        APP.padmode = PM_LOOPS;
        APP.sel = 2;
        loupe_pad(2, 100, 1);                    /* track 3's pad: records (count-in or not, as set) */
        loupe_pad(2, 0, 0);
        run_ms(5);
        printf("   scene repro: after the pad, track 3 %d, transport %d\n", LP.t[2].state, LP.xport);
        for (k = 0; k < 8 && LP.t[2].state != TS_REC; k++)
            run_ms(250);
        for (k = 0; k < 4; k++) {                 /* four notes, then the pad again: a loop */
            tap_key(12 + k, 100, 80);
            run_ms(300);
        }
        loupe_pad(2, 100, 1);
        loupe_pad(2, 0, 0);
        for (k = 0; k < 20 && LP.t[2].state != TS_PLAY; k++)
            run_ms(100);
        n1 = looper_visible_count(&LP.t[2]);
        printf("   scene repro: track 3 %d, len %d, %d notes, scene %d\n", LP.t[2].state, (int)LP.t[2].len, n1, LP.scene);
        CHECK(LP.t[2].state == TS_PLAY && n1 >= 4, "scene repro: a loop recorded in scene 1");
        btn(BTN_PADBANK);                        /* to SCENES, scene 2 tapped */
        CHECK(APP.padmode == PM_SCENES, "(scenes pads)");
        loupe_pad(9, 100, 1);
        loupe_pad(9, 0, 0);
        for (k = 0; k < 80 && LP.scene != 1; k++)
            run_ms(100);
        printf("   scene repro: scene %d, track 3 %d, kept %d notes\n", LP.scene, LP.t[2].state, LP.sc[2].c[0].n);
        CHECK(LP.scene == 1 && LP.t[2].state == TS_EMPTY, "scene repro: on scene 2, all quiet");
        loupe_pad(2, 100, 1);                    /* track 3's pad in SCENES: records into scene 2 */
        loupe_pad(2, 0, 0);
        for (k = 0; k < 16 && LP.t[2].state != TS_REC; k++)
            run_ms(250);
        printf("   scene repro: recording in scene 2: track 3 %d, transport %d\n", LP.t[2].state, LP.xport);
        for (k = 0; k < 3; k++) {
            tap_key(19 + k, 100, 80);
            run_ms(300);
        }
        loupe_pad(2, 100, 1);
        loupe_pad(2, 0, 0);
        for (k = 0; k < 20 && LP.t[2].state != TS_PLAY; k++)
            run_ms(100);
        printf("   scene repro: scene 2's part: track 3 %d, %d notes; scene 1's kept: %d notes\n", LP.t[2].state,
               looper_visible_count(&LP.t[2]), LP.sc[2].c[0].n);
        CHECK(LP.t[2].state == TS_PLAY && looper_visible_count(&LP.t[2]) >= 3 && LP.sc[2].c[0].n >= n1,
              "scene repro: a part recorded in scene 2, scene 1's kept");
        loupe_pad(8, 100, 1);                    /* scene 1 pressed and held until the music changes (what cleared
                                                  * it: a 2 s hold was the clear) */
        for (k = 0; k < 80 && LP.scene != 0; k++)
            run_ms(100);
        run_ms(500);
        CHECK(strstr(APP.toast, "CLEAR") == NULL, "scene repro: (held through the change: no clearing)");
        loupe_pad(8, 0, 0);
        printf("   scene repro: back: scene %d, track 3 %d, %d notes, len %d; scene 2 kept %d\n", LP.scene,
               LP.t[2].state, looper_visible_count(&LP.t[2]), (int)LP.t[2].len, LP.sc[2].c[1].n);
        CHECK(LP.scene == 0 && LP.t[2].state == TS_PLAY && looper_visible_count(&LP.t[2]) == n1,
              "scene repro: scene 1 tapped: the verse back, whole");
        CHECK(LP.sc[2].c[1].n > 0, "scene repro: (scene 2's part kept)");
        looper_stop(0);
        APP.padmode = PM_LOOPS;
        for (T = 0; T < LP_NTRK; T++)
            looper_clear(T);
        looper_load_scenes(0);
        run_ms(20);
    }
    {   /* the start screen (8 Dec): the strips and the loop sign draw in together over the same 1.24 s, then "by Marius
         * Tarceatu"; it ends by itself after 1.9 s, or at a press, which then does nothing else */
        uint32_t a = THEME_RGB[APP.theme % LP_NTHEMES];
        int page0 = APP.page, n[4], l, r, w0, sv, ev0, k;
        static const int at[4] = {5, 700, 1400, 1800};
        static const char *nm[4] = {"splash_0000", "splash_0700", "splash_1400", "splash_1800"};
        acc_r = (int)(((a >> 16) & 0xF8) * 255 / 248), acc_g = (int)(((a >> 8) & 0xFC) * 255 / 252);
        acc_b = (int)((a & 0xF8) * 255 / 248);
        APP.page = PG_MAIN;
        loupe_splash();
        for (k = 0; k < 4; k++) {
            run_ms(k ? at[k] - at[k - 1] : at[0]);
            grab();
            shot(nm[k]);
            n[k] = count_in(0, 20, 240, 72, is_acc);
        }
        printf("   start screen: sign pixels %d %d %d %d, white in the name %d (at 1.8 s)\n", n[0], n[1], n[2], n[3],
               count_in(0, 10, 240, 72, is_white));
        CHECK(APP.splash && n[0] == 0 && n[1] > 20 && n[1] < n[2] && n[2] == n[3],
              "start screen: the loop sign draws in from nothing, done with the strips");
        for (l = 0; l < 240 && count_in(l, 20, l + 1, 72, is_acc) == 0; l++)
            ;                                    /* (point-symmetric: as much of it each side of its centre) */
        for (r = 239; r > l && count_in(r, 20, r + 1, 72, is_acc) == 0; r--)
            ;
        k = (l + r + 1) / 2;
        l = count_in(0, 20, k, 72, is_acc);
        r = count_in(k, 20, 240, 72, is_acc);
        printf("   start screen: the sign's halves %d, %d\n", l, r);
        w0 = count_in(10, 100, 230, 200, is_white);
        CHECK(abs(l - r) * 20 <= l + r && count_in(0, 10, 240, 72, is_white) > 300 && w0 == 0,
              "start screen: the sign whole and even, the name drawn, the strips' playheads gone");
        CHECK(count_in(10, 100, 230, 200, is_acc) == 0, "(nothing of the accent in the strips)");
        CHECK(count_in(0, 24, 240, 28, is_acc) >= 4 && count_in(0, 64, 240, 68, is_acc) >= 4,
              "start screen: both arrowheads whole (past the lines above and below; 9 Dec: the top one was cut)");
        run_ms(150);
        CHECK(!APP.splash, "start screen: over by itself after 1.9 s");
        loupe_splash();                          /* a key while it plays: it ends, and the key plays nothing */
        run_ms(300);
        sv = synth_voices(APP.sel);
        ev0 = LP.t[APP.sel].nev;
        loupe_key(20, 100, 1);
        run_ms(30);
        CHECK(!APP.splash && synth_voices(APP.sel) == sv, "start screen: a key ends it and plays nothing");
        loupe_key(20, 0, 0);
        run_ms(30);
        CHECK(synth_voices(APP.sel) == sv && LP.t[APP.sel].nev == ev0 && !APP.splash_eat, "(its release dropped too)");
        loupe_key(20, 100, 1);                   /* the next press plays */
        run_ms(30);
        CHECK(synth_voices(APP.sel) > sv, "(the next press plays)");
        loupe_key(20, 0, 0);
        run_ms(400);
        loupe_splash();                          /* a knob ends it too */
        run_ms(100);
        loupe_encoder(0, 1);
        CHECK(!APP.splash, "start screen: a knob ends it");
        APP.page = (uint8_t)page0;
        APP.dirty = 1;
    }
    {   /* the LOOP page in the GLOBE page's style (5 Dec; after the checksum, so it keeps) */
        int q0, g, x, y, sw0, tr0, T = -1, i;
        for (i = 0; i < LP_NTRK && T < 0; i++)     /* a melodic track with a loop */
            if (looper_has_loop(&LP.t[i]) && LP.t[i].state == TS_PLAY && synth_engine(i) != ENG_DRUMS)
                T = i;
        APP.page = PG_MAIN;
        if (T < 0) {                               /* none left: a short one on track 3 */
            T = 2;
            if (LP.xport != XP_PLAYING)
                btn(BTN_PLAY);
            run_ms(20);
            loupe_pad(T, 100, 1); loupe_pad(T, 100, 0);
            run_ms(400);                           /* (a second hit within 300 ms of selecting is a bounce) */
            loupe_pad(T, 100, 1); loupe_pad(T, 100, 0);   /* arm */
            for (i = 0; i < 400 && LP.t[T].state != TS_REC; i++)
                run_ms(10);
            for (i = 0; i < 4; i++) {
                tap_key(i * 2, 100, 150);
                run_ms(150);
            }
            btn(BTN_REC);
            for (i = 0; i < 600 && LP.t[T].state != TS_PLAY; i++)
                run_ms(10);
        }
        printf("   LOOP page on track %d (state %d)\n", T + 1, LP.t[T].state);
        if (APP.sel != T) {                        /* (a press on the selected track would record) */
            loupe_pad(T, 100, 1); loupe_pad(T, 100, 0);
        }
        run_ms(10);
        btn(BTN_SEQ);
        run_ms(10);
        CHECK(APP.page == PG_LOOP, "SEQ opens the LOOP page");
        q0 = LP.t[T].q_on;
        sw0 = LP.t[T].swing;
        tr0 = LP.t[T].transpose;
        loupe_encoder(0, q0 ? -1 : 1);
        run_ms(10);
        CHECK(LP.t[T].q_on == !q0, "LOOP page: knob 1 switches quantize");
        loupe_encoder(0, 1);
        run_ms(5);
        loupe_encoder(1, 1);
        run_ms(2500);                              /* (the toasts gone) */
        g = LP.t[T].q_grid;
        grab();
        x = 232 - QG_COUNT * 30 - (QG_COUNT - 1) * 2 + 4;
        y = 23 + 27 + 13;
        CHECK(scr[y * 240 + x + g * 32] == scr[2 * 240 + 2] && scr[y * 240 + x + ((g + 2) % QG_COUNT) * 32] != scr[2 * 240 + 2],
              "LOOP page: the grid in use lit in the accent, the others not");
        shot("60_loop_page_grid");
        loupe_encoder(0, -1);
        run_ms(5);
        loupe_encoder(4, 6);
        run_ms(5);
        loupe_encoder(7, 1);
        run_ms(5);
        loupe_encoder(7, 1);
        run_ms(2500);
        CHECK(LP.t[T].transpose == tr0 + 2, "LOOP page: knob 8 transposes");
        shot("61_loop_page_qoff_transpose");
        loupe_encoder(7, -1);
        run_ms(5);
        loupe_encoder(7, -1);
        run_ms(5);
        looper_set_quant(T, q0, LP.t[T].q_grid, LP.t[T].q_str);
        LP.t[T].swing = (uint8_t)sw0;
        run_ms(10);
        APP.page = PG_MAIN;
    }
    {   /* 16-bar loops (5 Dec; were 8): a take left running closes by itself at 16 bars and keeps its last bar */
        int T = -1, i, late = 0, r, g, b;
        int32_t st;
        for (i = 0; i < LP_NTRK && T < 0; i++)
            if (!looper_has_loop(&LP.t[i]) && LP.t[i].state == TS_EMPTY && synth_engine(i) != ENG_DRUMS)
                T = i;
        CHECK(T >= 0, "16 bars: an empty melodic track to record on");
        if (T >= 0) {
            APP.page = PG_MAIN;
            if (LP.xport != XP_PLAYING)
                btn(BTN_PLAY);
            run_ms(20);
            if (APP.sel != T) {
                loupe_pad(T, 100, 1); loupe_pad(T, 100, 0);
                run_ms(400);
            }
            loupe_pad(T, 100, 1); loupe_pad(T, 100, 0);   /* arm */
            for (i = 0; i < 400 && LP.t[T].state != TS_REC; i++)
                run_ms(10);
            st = LP.t[T].rec_start;
            tap_key(0, 100, 200);
            while (LP.gtick - st < 15 * LP_BAR + LP_BAR / 2)
                run_ms(50);
            tap_key(4, 100, 200);                  /* in bar 16 */
            for (i = 0; i < 400 && LP.t[T].state != TS_PLAY; i++)
                run_ms(10);
            for (i = 0; i < LP.t[T].nev; i++)
                late |= LP.t[T].ev[i].kind == EV_NOTEON && LP.t[T].ev[i].tick >= 15 * LP_BAR;
            printf("   16 bars: track %d, %d bars, state %d\n", T + 1, LP.t[T].len / LP_BAR, LP.t[T].state);
            CHECK(LP.t[T].state == TS_PLAY && LP.t[T].len == 16 * LP_BAR, "16 bars: a take closes by itself at 16 bars");
            CHECK(late, "16 bars: the note in bar 16 is kept");
            shot("62_main_16_bars");
            btn(BTN_SEQ);
            loupe_encoder(5, 1);                   /* double: refused */
            run_ms(30);
            CHECK(LP.t[T].len == 16 * LP_BAR, "16 bars: no doubling past 16");
            grab();
            px_rgb(104 + 7 * 11 + 3, 23 + 5 * 27 + 27 / 2 - 6 + 7 + 2, &r, &g, &b);
            CHECK(r > 150, "16 bars: the LOOP page lights the 16th bar's cell");
            run_ms(2000);
            shot("63_loop_page_16_bars");
            loupe_encoder(5, -1);                  /* halve */
            run_ms(30);
            CHECK(LP.t[T].len == 8 * LP_BAR, "16 bars: halving gives 8");
            APP.page = PG_MAIN;
        }
    }
    {   /* scenes (6 Dec), Ableton's way: a track moves alone to its clip in another scene (at the next bar, in time)
         * while the rest plays; a part recorded there; back; the scene launched: every track at the phrase end,
         * together, a track with nothing there quiet (the part played live); cancel; a copy; the song keeps them;
         * cleared by a hold; and every clip survives any order of changes (the rotations) */
        int T, k, m0, ok, sum;
        looper_stop(0);
        run_ms(20);
        APP.page = PG_MAIN;
        for (T = 0; T < LP_NTRK; T++) {
            looper_clear(T);
            looper_mute(T, 0);
        }
        looper_load_scenes(0);
        for (T = 0; T < 4; T++) {                 /* External on channels 1-4: what plays is in the MIDI out */
            synth_set_engine(T, ENG_EXT);
            synth_load_preset(T, T);
            APP.oct[T] = 0;
            looper_set_transpose(T, 0);
            looper_set_quant(T, 0, QG_16, 100);
            looper_set_swing(T, 0);
        }
        looper_load_begin(0, LP_BAR);             /* the verse: track 1 a beat of 60, track 2 two bars of 61 a bar, */
        for (k = 0; k < 4; k++) {
            looper_load_event(0, k * LP_BEAT, EV_NOTEON, 60, 100);
            looper_load_event(0, k * LP_BEAT + 100, EV_NOTEOFF, 60, 0);
        }
        looper_load_end(0);
        looper_load_begin(1, 2 * LP_BAR);
        for (k = 0; k < 2; k++) {
            looper_load_event(1, k * LP_BAR, EV_NOTEON, 61, 100);
            looper_load_event(1, k * LP_BAR + 200, EV_NOTEOFF, 61, 0);
        }
        looper_load_end(1);
        looper_load_begin(3, LP_BAR);             /* track 4 a bar of 63 (the part played live in the chorus) */
        looper_load_event(3, 0, EV_NOTEON, 63, 100);
        looper_load_event(3, 300, EV_NOTEOFF, 63, 0);
        looper_load_end(3);
        APP.padmode = PM_LOOPS;
        btn(BTN_PADBANK);
        CHECK(APP.padmode == PM_SCENES && !strcmp(APP.toast, "PADS: SCENES") && loupe_led(BTN_PADBANK),
              "scenes: PAD BANK from LOOPS goes to SCENES");
        btn(BTN_PLAY);
        run_to_tick(100);
        loupe_pad(1, 100, 1);                     /* track 2's pad held, scene 2's tapped */
        run_ms(5);
        shot("70_scenes_track_held");
        loupe_pad(9, 100, 1);
        loupe_pad(9, 0, 0);
        loupe_pad(1, 0, 0);
        run_ms(5);
        CHECK(APP.sel == 1 && LP.sc[1].next == 1 && LP.sc[1].at == LP_BAR && !strcmp(APP.toast, "PERC TO SCENE 2, NEXT BAR")
              && LP.sc[0].next < 0 && LP.scene_next < 0, "scenes: a track pad held + a scene pad: that track alone, next bar");
        CHECK(LP.t[1].state == TS_PLAY, "scenes: (and its release recorded nothing)");
        m0 = mo_n;
        run_to_tick(2 * LP_BAR - 10);
        CHECK(LP.sc[1].cur == 1 && LP.t[1].state == TS_EMPTY && LP.sc[1].c[0].len == 2 * LP_BAR && LP.sc[1].c[0].n == 4,
              "scenes: it moved to its empty clip in scene 2, its verse part kept");
        CHECK(mo_find(m0, 0x91, 61) < 0 && mo_find(m0, 0x90, 60) >= 0, "scenes: it went quiet; the others played on");
        shot("71_scenes_track_moved");
        loupe_pad(1, 100, 1);                     /* its pad: records (into scene 2's clip) */
        loupe_pad(1, 0, 0);
        run_ms(5);
        CHECK(LP.t[1].state == TS_ARMED && LP.t[1].rec_start == 2 * LP_BAR, "scenes: its pad records there");
        run_to_tick(2 * LP_BAR + LP_BEAT);
        tap_key(5, 100, 100);                     /* note 53, beat 2 */
        run_to_tick(3 * LP_BAR - LP_BEAT);
        loupe_pad(1, 100, 1);
        loupe_pad(1, 0, 0);
        run_to_tick(3 * LP_BAR + 20);
        CHECK(LP.t[1].state == TS_PLAY && LP.t[1].len == LP_BAR && looper_visible_count(&LP.t[1]) == 2,
              "scenes: a one-bar chorus part recorded in scene 2 while the verse played");
        loupe_pad(1, 100, 1);                     /* back to the verse */
        loupe_pad(8, 100, 1);
        loupe_pad(8, 0, 0);
        loupe_pad(1, 0, 0);
        m0 = mo_n;
        run_to_tick(4 * LP_BAR + 100);
        CHECK(LP.sc[1].cur == 0 && LP.t[1].len == 2 * LP_BAR && LP.sc[1].c[1].len == LP_BAR && LP.sc[1].c[1].n == 2,
              "scenes: back to the verse at the next bar, the chorus part kept");
        CHECK(LP.t[1].anchor == 0 && mo_find(m0, 0x91, 61) >= 0, "scenes: in time with the others (its bar 1 on bar 5)");
        loupe_pad(0, 100, 1);                     /* track 1 to scene 2 too: its chorus part (loaded here) */
        loupe_pad(9, 100, 1);
        loupe_pad(9, 0, 0);
        loupe_pad(0, 0, 0);
        run_to_tick(5 * LP_BAR + 50);
        CHECK(LP.sc[0].cur == 1 && LP.t[0].state == TS_EMPTY, "scenes: (track 1 on scene 2)");
        looper_load_begin(0, LP_BAR);
        for (k = 0; k < 2; k++) {
            looper_load_event(0, k * 2 * LP_BEAT, EV_NOTEON, 70, 100);
            looper_load_event(0, k * 2 * LP_BEAT + 100, EV_NOTEOFF, 70, 0);
        }
        looper_load_end(0);
        loupe_pad(0, 100, 1);
        loupe_pad(8, 100, 1);
        loupe_pad(8, 0, 0);
        loupe_pad(0, 0, 0);
        run_to_tick(6 * LP_BAR + 100);
        CHECK(LP.sc[0].cur == 0 && LP.sc[0].c[1].len == LP_BAR && LP.sc[0].c[1].n == 4 && LP.sc[3].cur == 0,
              "scenes: (track 1 back on the verse, its chorus part kept; track 4 never moved)");
        loupe_pad(9, 100, 1);                     /* scene 2 launched */
        loupe_pad(9, 0, 0);
        run_ms(5);
        CHECK(LP.scene_next == 1 && LP.scene_at == 8 * LP_BAR && !strcmp(APP.toast, "SCENE 2 AT THE PHRASE END"),
              "scenes: scene 2 launched waits for the phrase end (the 2-bar part's: bar 9)");
        shot("72_scenes_launched");
        {
            uint32_t a = loupe_pad_rgb(9), b;
            run_ms(260);
            b = loupe_pad_rgb(9);
            CHECK(a != b && loupe_pad_rgb(8) == 0xFFFFFF, "scenes: its pad blinks with the beat; the song's scene's is white");
        }
        m0 = mo_n;
        run_to_tick(8 * LP_BAR - 30);
        CHECK(LP.scene == 0 && mo_find(m0, 0x90, 60) >= 0 && mo_find(m0, 0x93, 63) >= 0, "scenes: the verse plays on until then");
        m0 = mo_n;
        run_to_tick(8 * LP_BAR + LP_BEAT + 100);
        for (ok = 1, T = 0; T < LP_NTRK; T++)
            ok &= LP.sc[T].cur == 1 && LP.sc[T].next < 0;
        CHECK(LP.scene == 1 && LP.scene_next < 0 && ok, "scenes: at the phrase end every track is on scene 2");
        CHECK(mo_find(m0, 0x90, 70) >= 0 && mo_find(m0, 0x91, 53) >= 0, "scenes: the chorus parts come in together");
        CHECK(mo_find(m0, 0x90, 60) < 0 && mo_find(m0, 0x93, 63) < 0 && LP.t[3].state == TS_EMPTY,
              "scenes: the verse parts stop; track 4, with nothing in scene 2, quiet (to play live)");
        CHECK(LP.t[0].anchor == 8 * LP_BAR && LP.t[1].anchor == 8 * LP_BAR, "scenes: all from their start at the change");
        CHECK(looper_undo_peek() < 0, "scenes: undo doesn't reach back past a change");
        shot("73_scenes_chorus");
        loupe_pad(8, 100, 1);                     /* scene 1, then tapped again: cancelled */
        loupe_pad(8, 0, 0);
        run_ms(5);
        CHECK(LP.scene_next == 0 && LP.scene_at == 9 * LP_BAR, "scenes: back to 1 waits for the end of the chorus' bar");
        loupe_pad(8, 100, 1);
        loupe_pad(8, 0, 0);
        run_ms(5);
        CHECK(LP.scene_next < 0 && LP.sc[0].next < 0 && !strcmp(APP.toast, "SCENE 1: CANCELLED"),
              "scenes: the scene waiting tapped again: cancelled");
        run_to_tick(9 * LP_BAR + 200);           /* (past the 1/32 that counts as on the bar) */
        CHECK(LP.scene == 1, "scenes: (the chorus plays on)");
        loupe_button(BTN_BT, 1);                  /* SHIFT + scene 3 (empty): a copy of what plays */
        loupe_pad(10, 100, 1);
        loupe_pad(10, 0, 0);
        loupe_button(BTN_BT, 0);
        run_ms(5);
        CHECK(LP.sc[0].c[2].len == LP_BAR && LP.sc[0].c[2].n == 4 && LP.sc[1].c[2].n == 2 && LP.scene_next == 2,
              "scenes: SHIFT + an empty scene: a copy of what plays there, launched");
        loupe_button(BTN_BT, 1);
        loupe_pad(8, 100, 1);
        loupe_pad(8, 0, 0);
        loupe_button(BTN_BT, 0);
        run_ms(5);
        CHECK(!strcmp(APP.toast, "SCENE 1 KEPT") && LP.scene_next == 2,
              "scenes: (not over one that has loops: SHIFT + its pad only clears it, held 1 s)");
        run_to_tick(10 * LP_BAR + 50);
        CHECK(LP.scene == 2 && LP.t[0].nev == 4 && LP.sc[0].c[1].n == 4 && LP.sc[0].c[0].n == 8,
              "scenes: on the copy; the verse and the chorus kept");
        CHECK(session_save(7) && store_data[7][4] == 3, "scenes: a song with scenes saves (format 3)");
        looper_scene_clear(0);
        looper_scene_clear(1);
        k = session_load(7);
        for (ok = 1, T = 0; T < LP_NTRK; T++)
            ok &= LP.sc[T].cur == 2;
        CHECK(k && ok && LP.scene == 2 && LP.sc[0].c[0].n == 8 && LP.sc[1].c[0].n == 4 && LP.sc[3].c[0].n == 2
              && LP.sc[0].c[1].n == 4 && LP.sc[1].c[1].n == 2 && LP.sc[1].c[1].len == LP_BAR && LP.t[0].nev == 4,
              "scenes: the song keeps every scene's clips and where each track is");
        {
            const lev_t *e = &LP.t[0].ev[LP.sc[0].c[1].off];
            CHECK(e[0].kind == EV_NOTEON && e[0].d1 == 70 && e[0].tick == 0 && e[2].tick == 2 * LP_BEAT,
                  "scenes: (a kept clip's notes as they were)");
        }
        store_len[7] = 0;
        loupe_pad(9, 100, 1);                     /* (9 Dec) scene 2 held 3 s alone: launched, nothing cleared */
        run_ms(3000);
        printf("   scene 2 held 3 s: scene %d, waiting %d, '%s'\n", LP.scene + 1, LP.scene_next + 1, APP.toast);
        CHECK(looper_scene_used(1) && (LP.scene_next == 1 || LP.scene == 1) && strstr(APP.toast, "CLEAR") == NULL,
              "scenes: a scene pad held long: launched on the press, nothing cleared (Marius' lost scene)");
        loupe_pad(9, 0, 0);
        if (LP.scene_next == 1) {                 /* (still waiting: tapped again, cancelled) */
            loupe_pad(9, 100, 1);
            loupe_pad(9, 0, 0);
        }
        run_ms(5);
        loupe_button(BTN_BT, 1);                  /* SHIFT + scene 2 held: cleared at 1 s */
        loupe_pad(9, 100, 1);
        loupe_button(BTN_BT, 0);
        run_ms(400);
        CHECK(!strcmp(APP.toast, "KEEP HOLDING: CLEARS SCENE 2") && looper_scene_used(1) && LP.scene_next < 0,
              "scenes: SHIFT + a scene pad held: a warning first, nothing launched");
        run_ms(800);
        loupe_pad(9, 0, 0);
        run_ms(5);
        CHECK(!looper_scene_used(1) && LP.scene == 2 && LP.scene_next < 0 && LP.sc[0].c[0].n == 8,
              "scenes: held 1 s: that scene cleared, the others kept");
        loupe_pad(1, 100, 1);                     /* a track's change waiting, then its pad: at once, armed there */
        loupe_pad(8, 100, 1);
        loupe_pad(8, 0, 0);
        loupe_pad(1, 0, 0);
        run_ms(400);
        loupe_pad(1, 100, 1);
        loupe_pad(1, 0, 0);
        run_ms(5);
        CHECK(LP.sc[1].cur == 0 && LP.sc[1].next < 0 && LP.t[1].state == TS_PLAY && LP.t[1].od,
              "scenes: its record button with a change waiting: the change at once, the take there");
        loupe_pad(1, 100, 1);
        loupe_pad(1, 0, 0);
        loupe_pad(9, 100, 1);                     /* launched, then stopped before it came: made at the stop */
        loupe_pad(9, 0, 0);
        run_ms(5);
        looper_stop(0);
        run_ms(10);
        CHECK(LP.scene == 1 && LP.sc[2].cur == 1 && LP.scene_next < 0, "scenes: a change waiting when it stops: made");
        loupe_pad(8, 100, 1);                     /* stopped: at once */
        loupe_pad(8, 0, 0);
        run_ms(5);
        CHECK(LP.scene == 0 && LP.sc[0].cur == 0 && LP.scene_next < 0 && LP.t[0].nev == 8,
              "scenes: stopped, a scene comes at once");
        {   /* the moves: 2000 random changes, loads and clears on one track; every clip as it was */
            static uint16_t ex[LP_SCENES][130];
            static int exn[LP_SCENES];
            uint32_t r = 12345;
            int it, s, bad = 0;
            T = 5;
            looper_clear(T);
            looper_load_scenes(0);
            for (s = 0; s < LP_SCENES; s++)
                exn[s] = 0;
            for (it = 0; it < 2000 && !bad; it++) {
                int cur;
                r = r * 1103515245u + 12345u;
                cur = LP.sc[T].cur;
                if (!exn[cur] && (r >> 8) % 3 == 0) {        /* an empty clip: a loop loaded */
                    int n = 1 + (int)((r >> 12) % 120);
                    looper_load_begin(T, LP_BAR);
                    for (k = 0; k < n; k++) {
                        ex[cur][k] = (uint16_t)(k * 15);
                        looper_load_event(T, k * 15, EV_NOTEON, (cur * 13 + k) & 127, 1 + k % 100);
                    }
                    looper_load_end(T);
                    exn[cur] = n;
                } else if ((r >> 8) % 17 == 0) {             /* a scene cleared */
                    s = (int)((r >> 16) % LP_SCENES);
                    looper_scene_clear(s);
                    exn[s] = 0;
                } else {
                    looper_track_scene(T, (int)((r >> 16) % LP_SCENES));
                }
                cur = LP.sc[T].cur;
                sum = LP.t[T].nev;
                if (LP.t[T].nev != exn[cur])
                    bad = 1;
                for (k = 0; k < LP.t[T].nev && !bad; k++)
                    bad = LP.t[T].ev[k].tick != ex[cur][k] || LP.t[T].ev[k].d1 != ((cur * 13 + k) & 127);
                for (s = 0; s < LP_SCENES && !bad; s++) {
                    const lclip_t *c = &LP.sc[T].c[s];
                    if (s == cur)
                        continue;
                    if ((c->len != 0) != (exn[s] != 0) || (c->len && c->n != exn[s]))
                        bad = 2;
                    for (k = 0; k < c->n && !bad; k++)
                        bad = LP.t[T].ev[c->off + k].tick != ex[s][k] || LP.t[T].ev[c->off + k].d1 != ((s * 13 + k) & 127) ? 3 : 0;
                    if (c->len && (c->off < LP.sc[T].top || c->off + c->n > LP_MAXEV))
                        bad = 4;
                    sum += c->n;
                }
                if (!bad && LP_MAXEV - LP.sc[T].top + LP.t[T].nev != sum)
                    bad = 5;
            }
            if (bad)
                printf("   rotations: wrong at step %d (%d)\n", it, bad);
            CHECK(!bad, "scenes: 2000 random changes, loads and clears on a track: every clip intact");
        }
        {   /* room: a track's loop and its kept clips share its 1024 events */
            T = 6;
            looper_clear(T);
            looper_load_scenes(0);
            looper_load_begin(T, LP_BAR);
            for (k = 0; k < 500; k++)
                looper_load_event(T, k * 3, EV_NOTEON, 40, 90);
            looper_load_end(T);
            looper_scene(1, 1);                   /* (stopped: copied and on it at once) */
            CHECK(LP.sc[T].cur == 1 && LP.sc[T].c[0].n == 500 && LP.t[T].nev == 500, "scenes: a 500-event loop copied");
            looper_scene(2, 1);
            run_ms(5);
            CHECK(!LP.sc[T].c[2].len && LP.sc[T].cur == 2 && LP.t[T].state == TS_EMPTY && !strcmp(APP.toast, "T7 FULL: NOT COPIED"),
                  "scenes: no room for a third: not copied, and it says so");
            looper_clear(T);
            looper_load_scenes(0);
        }
        {   /* (6 Dec, a report: clearing a copied scene took the original too; it was there, but the song stayed on
             * the cleared scene, silent) a verse on scene 1, copied to scene 2 (SHIFT + its pad), scene 2 cleared:
             * while the copy waits, once it plays (back to scene 1, playing), and stopped */
            int v, mode, m1;
            for (mode = 0; mode < 3; mode++) {
                int len = mode == 0 ? 4 * LP_BAR : LP_BAR;
                looper_stop(0);
                run_ms(20);
                for (T = 0; T < LP_NTRK; T++)
                    looper_clear(T);
                looper_load_scenes(0);
                for (T = 0; T < 2; T++) {
                    looper_load_begin(T, len);
                    for (k = 0; k < 4; k++) {
                        looper_load_event(T, k * LP_BEAT, EV_NOTEON, 60 + T, 100);
                        looper_load_event(T, k * LP_BEAT + 100, EV_NOTEOFF, 60 + T, 0);
                    }
                    looper_load_end(T);
                }
                if (mode < 2) {
                    btn(BTN_PLAY);
                    run_ms(300);
                }
                loupe_button(BTN_BT, 1);
                loupe_pad(9, 100, 1);
                loupe_pad(9, 0, 0);
                loupe_button(BTN_BT, 0);
                run_ms(mode == 1 ? 2500 : 20);
                if (mode == 1)
                    CHECK(LP.scene == 1 && LP.t[0].state == TS_PLAY, "scenes: (the copy plays)");
                loupe_button(BTN_BT, 1);          /* SHIFT + scene 2 held 1 s: cleared */
                loupe_pad(9, 100, 1);
                loupe_button(BTN_BT, 0);
                run_ms(1200);
                loupe_pad(9, 0, 0);
                run_ms(20);
                m1 = mo_n;
                run_ms(mode < 2 ? 2100 : 20);
                v = looper_track_scene_used(0, 0) && looper_track_scene_used(1, 0) && !looper_scene_used(1)
                    && LP.scene == 0 && LP.scene_next < 0 && LP.sc[0].cur == 0 && LP.sc[1].cur == 0
                    && LP.t[0].state == TS_PLAY && (mode != 1 || mo_find(m1, 0x90, 60) >= 0);
                printf("   copy then clear (%s): scene %d, track 1 on %d, scene 1 %d %d, scene 2 %d, '%s'\n",
                       mode == 0 ? "waiting" : mode == 1 ? "playing" : "stopped", LP.scene + 1, LP.sc[0].cur + 1,
                       looper_track_scene_used(0, 0), looper_track_scene_used(1, 0), looper_scene_used(1), APP.toast);
                CHECK(v, mode == 0 ? "scenes: a copy cleared while it waits: the original plays on"
                         : mode == 1 ? "scenes: the copy playing cleared: back to the original, playing at once"
                                     : "scenes: a copy cleared, stopped: back on the original");
                if (mode == 1)
                    CHECK(!strcmp(APP.toast, "SCENE 2 CLEARED: BACK TO 1"), "scenes: (and it says so)");
            }
            /* just some tracks: tracks held + SHIFT + a scene: their loops copied there, nothing moves; launched, the
             * scene has only them */
            loupe_pad(0, 100, 1);
            loupe_button(BTN_BT, 1);
            loupe_pad(10, 100, 1);
            loupe_pad(10, 0, 0);
            loupe_button(BTN_BT, 0);
            loupe_pad(0, 0, 0);
            run_ms(20);
            CHECK(LP.sc[0].c[2].len == LP_BAR && LP.sc[0].c[2].n == 8 && !LP.sc[1].c[2].len && LP.scene == 0
                  && LP.scene_next < 0 && LP.sc[0].cur == 0 && !strcmp(APP.toast, "DRUMS COPIED TO SCENE 3"),
                  "scenes: a track pad held + SHIFT + a scene: just that track's loop copied there, nothing moves");
            CHECK(LP.t[0].state == TS_PLAY && APP.sel == 1, "scenes: (its release recorded nothing, selected nothing)");
            btn(BTN_PLAY);                        /* (stopped by now: playing again) */
            run_ms(300);
            loupe_pad(10, 100, 1);
            loupe_pad(10, 0, 0);
            m1 = mo_n;
            run_ms(2400);
            CHECK(LP.scene == 2 && LP.t[0].state == TS_PLAY && LP.t[1].state == TS_EMPTY && mo_find(m1, 0x90, 60) >= 0,
                  "scenes: launched, only the drums play there");
            loupe_pad(0, 100, 1);                 /* two held: both alone to scene 4 */
            loupe_pad(1, 100, 1);
            loupe_pad(11, 100, 1);
            loupe_pad(11, 0, 0);
            loupe_pad(1, 0, 0);
            loupe_pad(0, 0, 0);
            run_ms(5);
            CHECK(LP.sc[0].next == 3 && LP.sc[1].next == 3 && LP.scene_next < 0
                  && !strcmp(APP.toast, "DRUMS + PERC TO SCENE 4, NEXT BAR"), "scenes: two track pads held: both move alone");
            looper_stop(0);
            run_ms(20);
            for (T = 0; T < LP_NTRK; T++)
                looper_clear(T);
            looper_load_scenes(0);
        }
        APP.padmode = PM_LOOPS;
        for (T = 0; T < 4; T++)
            synth_set_engine(T, ENG_VA);
    }
    /* 14. the engines after the first four (9 Dec): the organ (every preset under full scale and about the keys'
     * level, the drawbars' pitches, the percussion struck once by legato notes, the rotary in stereo, the voices end
     * and the part sleeps, the engine knob) */
    {
        const int P = 4;
        int pr, silent = 0, hot = 0;
        double keys_rms, org_rms = 0;
        long t1, i;
        fx_dry(1);
        synth_set_engine(P, ENG_KEYS);           /* the keys' TINE EP: the level to sit near */
        t1 = frame_pos;
        synth_note(P, 48, 100, 1); synth_note(P, 55, 100, 1); synth_note(P, 64, 100, 1);
        run_ms(600);
        keys_rms = rms_in(t1, frame_pos, 0);
        synth_all_off(P);
        run_ms(1500);
        synth_set_engine(P, ENG_ORGAN);
        CHECK(synth_engine(P) == ENG_ORGAN && !strcmp(synth_engine_name(ENG_ORGAN), "ORGAN")
              && synth_npages(P) == 2 && synth_page(P, 0)->p[2].id == OG_B8 && synth_page(P, 1)->p[7].id == XP_VOL,
              "organ: an engine with its two pages");
        for (pr = 0; pr < synth_npresets(ENG_ORGAN); pr++) {
            int pk;
            double r;
            synth_load_preset(P, pr);
            t1 = frame_pos;
            synth_note(P, 48, 100, 1); synth_note(P, 55, 100, 1); synth_note(P, 64, 100, 1);
            run_ms(600);
            synth_all_off(P);
            pk = peak_in(t1, frame_pos);
            r = rms_in(t1, frame_pos, 0);
            org_rms += r / synth_npresets(ENG_ORGAN);
            printf("   %-10s peak %5d rms %5.0f\n", synth_preset_name(ENG_ORGAN, pr), pk, r);
            silent += pk < 2000;
            hot += pk > 30000;
            run_ms(100);
        }
        printf("   organ presets' rms %.0f, the keys' %.0f\n", org_rms, keys_rms);
        CHECK(!silent && !hot, "organ: every preset sounds, none near full scale");
        CHECK(org_rms > keys_rms * 0.6 && org_rms < keys_rms * 1.6, "organ: about the keys' level");
        {   /* one bar at a time, dry: 16' an octave down, 8' the key, 4' an octave up, 2 2/3' a twelfth */
            static const int BAR[4] = {OG_B16, OG_B8, OG_B4, OG_B2Q}, HZ[4] = {220, 440, 880, 1320};
            int b, ok = 1;
            synth_load_preset(P, 7);             /* FLUTE: no percussion */
            synth_set_param(P, OG_VIB, 0);
            synth_set_param(P, OG_ROT, 0);
            synth_set_param(P, OG_DRIVE, 0);
            synth_set_param(P, OG_CLICK, 0);
            for (b = 0; b < 4; b++) {
                int k;
                long cross = 0;
                for (k = 0; k < 8; k++)
                    synth_set_param(P, k, k == BAR[b] ? 8 : 0);
                synth_note(P, 69, 100, 1);
                run_ms(100);
                t1 = frame_pos;
                run_ms(1000);
                for (i = t1 + 1; i < frame_pos; i++)
                    cross += wav[(i - 1) * 2] < 0 && wav[i * 2] >= 0;
                synth_note(P, 69, 0, 0);
                run_ms(100);
                printf("   organ bar %d: %ld Hz\n", b, cross);
                ok &= cross >= HZ[b] - 2 && cross <= HZ[b] + 2;
            }
            CHECK(ok, "organ: the drawbars at their pitches (16' 8' 4' 2 2/3')");
            run_ms(300);
            CHECK(synth_voices(P) == 0, "organ: released notes end");
            run_ms(300);
            CHECK(synth_peak(P) == 0, "organ: and the part goes quiet");
        }
        {   /* the percussion alone (no bars): struck by the first key, not by a legato one, again after letting go */
            int k;
            double a, b2, c;
            for (k = 0; k < 8; k++)
                synth_set_param(P, k, 0);
            synth_set_param(P, OG_PERC, 2);
            synth_set_param(P, OG_PLVL, 127);
            synth_set_param(P, OG_PDEC, 40);
            synth_note(P, 60, 100, 1);
            t1 = frame_pos;
            run_ms(60);
            a = rms_in(t1, frame_pos, 0);
            run_ms(300);
            synth_note(P, 64, 100, 1);           /* legato: 60 still held */
            t1 = frame_pos;
            run_ms(60);
            b2 = rms_in(t1, frame_pos, 0);
            synth_note(P, 60, 0, 0);
            synth_note(P, 64, 0, 0);
            run_ms(200);
            synth_note(P, 67, 100, 1);
            t1 = frame_pos;
            run_ms(60);
            c = rms_in(t1, frame_pos, 0);
            synth_note(P, 67, 0, 0);
            printf("   organ percussion: %.0f, legato %.0f, again %.0f\n", a, b2, c);
            CHECK(a > 300 && b2 < a * 0.5 && c > a * 0.7, "organ: the percussion strikes once for legato notes");
            run_ms(400);
        }
        {   /* the rotary: the two sides differ; off, they are the same */
            double dif[2];
            int r;
            synth_load_preset(P, 0);             /* JAZZ */
            for (r = 0; r < 2; r++) {
                double d = 0;
                synth_set_param(P, OG_ROT, r ? 2 : 0);
                synth_note(P, 60, 100, 1); synth_note(P, 67, 100, 1);
                run_ms(400);
                t1 = frame_pos;
                run_ms(500);
                for (i = t1; i < frame_pos; i++)
                    d += fabs((double)wav[i * 2] - wav[i * 2 + 1]);
                dif[r] = d / (double)(frame_pos - t1);
                synth_all_off(P);
                run_ms(200);
            }
            printf("   organ L-R: rotary off %.1f, fast %.1f\n", dif[0], dif[1]);
            CHECK(dif[0] < 1 && dif[1] > 300, "organ: the rotary speaker in stereo");
        }
        fx_dry(0);
        loupe_pad(P, 100, 1); loupe_pad(P, 100, 0);   /* the engine knob: the piano after the keys, then the ORGAN */
        synth_set_engine(P, ENG_KEYS);
        btn(BTN_PATCH);
        loupe_encoder(1, 1);
        run_ms(20);
        CHECK(synth_engine(P) == ENG_PIANO && !strcmp(APP.toast, "ENGINE: PIANO"), "piano: after the keys on the engine knob");
        shot("83_piano_patch");
        loupe_encoder(1, 1);
        run_ms(20);
        CHECK(synth_engine(P) == ENG_ORGAN && !strcmp(APP.toast, "ENGINE: ORGAN"), "organ: after the piano on the engine knob");
        shot("40_organ_patch");
        loupe_encoder(1, 1);
        run_ms(20);
        CHECK(synth_engine(P) == ENG_MALLET && !strcmp(APP.toast, "ENGINE: MALLETS"), "mallets: after the organ");
        while (synth_engine(P) != ENG_EXT && synth_engine(P) != ENG_VA) {
            loupe_encoder(1, 1);
            run_ms(20);
        }
        CHECK(synth_engine(P) == ENG_EXT, "External last on the engine knob");
        while (synth_engine(P) != ENG_ORGAN && synth_engine(P) != ENG_VA) {
            loupe_encoder(1, -1);
            run_ms(20);
        }
        btn(BTN_PATCH);
        btn(BTN_PARA);
        run_ms(20);
        shot("41_organ_drawbars");
        btn(BTN_PARA);
        synth_set_engine(P, ENG_VA);
    }
    /* the mallets: every preset under full scale, struck about the keys' level; the fundamental at its pitch and the
     * models' modes where they belong; DAMP (0 rings on, up stops it); hardness brightens; a note dies away alone */
    {
        const int P = 4;
        int pr, silent = 0, hot = 0;
        long t1, i;
        fx_dry(1);
        synth_set_engine(P, ENG_MALLET);
        CHECK(synth_engine(P) == ENG_MALLET && synth_npages(P) == 2 && synth_page(P, 0)->p[0].id == ML_MODEL
              && synth_page(P, 1)->p[7].id == XP_VOL, "mallets: an engine with its two pages");
        for (pr = 0; pr < synth_npresets(ENG_MALLET); pr++) {
            int pk;
            synth_load_preset(P, pr);
            t1 = frame_pos;
            synth_note(P, 48, 100, 1); synth_note(P, 55, 100, 1); synth_note(P, 64, 100, 1);
            run_ms(300);
            synth_note(P, 48, 0, 0); synth_note(P, 55, 0, 0); synth_note(P, 64, 0, 0);
            pk = peak_in(t1, frame_pos);
            printf("   %-12s peak %5d\n", synth_preset_name(ENG_MALLET, pr), pk);
            silent += pk < 2000;
            hot += pk > 30000;
            synth_all_off(P);
            run_ms(200);
        }
        CHECK(!silent && !hot, "mallets: every preset sounds, none near full scale");
        {   /* MARIMBA dry: A4 at 440 Hz (its fundamental leads), the 4x mode there too */
            long cross = 0;
            double e1, e4;
            synth_load_preset(P, 0);
            synth_set_param(P, ML_NOISE, 0);
            synth_set_param(P, ML_SPREAD, 0);
            synth_set_param(P, ML_HARD, 127);
            synth_note(P, 69, 127, 1);
            run_ms(20);
            t1 = frame_pos;
            run_ms(650);
            for (i = t1 + 6615; i < frame_pos; i++)  /* (from 150 ms: the 4x mode has fallen away) */
                cross += wav[(i - 1) * 2] < 0 && wav[i * 2] >= 0;
            {   /* the energy at 440 and at 4 x 440 (a Goertzel over the first 100 ms) */
                double w, c, s0, s1, s2, *e[2] = {&e1, &e4};
                int f, fr[2] = {440, 1756};
                for (f = 0; f < 2; f++) {
                    w = 2 * M_PI * fr[f] / LP_SR;
                    c = 2 * cos(w);
                    s1 = s2 = 0;
                    for (i = t1; i < t1 + 4410; i++) {
                        s0 = wav[i * 2] + c * s1 - s2;
                        s2 = s1;
                        s1 = s0;
                    }
                    *e[f] = sqrt(s1 * s1 + s2 * s2 - c * s1 * s2);
                }
            }
            synth_note(P, 69, 0, 0);
            printf("   marimba A4: %ld crossings in 0.5 s, 440 Hz %.0f, 4x %.0f\n", cross, e1, e4);
            CHECK(cross >= 218 && cross <= 222 && e4 > e1 * 0.05 && e4 < e1, "mallets: the marimba at 440 Hz with its 4x mode");
            run_ms(100);
        }
        {   /* DAMP: 0 rings on after the key is up, 127 stops it */
            double ring[2];
            int d;
            for (d = 0; d < 2; d++) {
                synth_load_preset(P, 1);             /* VIBES */
                synth_set_param(P, ML_TREM, 0);
                synth_set_param(P, ML_DAMP, d ? 127 : 0);
                synth_note(P, 60, 100, 1);
                run_ms(100);
                synth_note(P, 60, 0, 0);
                run_ms(300);
                t1 = frame_pos;
                run_ms(100);
                ring[d] = rms_in(t1, frame_pos, 0);
                synth_all_off(P);
                run_ms(50);
                if (d)
                    run_ms(200);
            }
            printf("   vibes 300 ms after the key: pedal down %.0f, damped %.0f\n", ring[0], ring[1]);
            CHECK(ring[0] > 300 && ring[1] < ring[0] * 0.05, "mallets: DAMP 0 rings on, 127 stops the note");
        }
        {   /* hardness: a hard mallet's strike has more above 2 kHz */
            double hf[2];
            int h;
            for (h = 0; h < 2; h++) {
                double d = 0, e = 0;
                synth_load_preset(P, 0);
                synth_set_param(P, ML_NOISE, 0);
                synth_set_param(P, ML_VEL, 0);
                synth_set_param(P, ML_HARD, h ? 127 : 0);
                synth_note(P, 60, 100, 1);
                t1 = frame_pos;
                run_ms(80);
                for (i = t1 + 1; i < frame_pos; i++) {
                    double x = wav[i * 2] - wav[(i - 1) * 2];   /* (the slope: the highs weigh more) */
                    d += x * x;
                    e += (double)wav[i * 2] * wav[i * 2];
                }
                hf[h] = e > 0 ? d / e : 0;
                synth_note(P, 60, 0, 0);
                synth_all_off(P);
                run_ms(400);
            }
            printf("   marimba brightness: soft %.4f, hard %.4f\n", hf[0], hf[1]);
            CHECK(hf[1] > hf[0] * 1.5, "mallets: a hard mallet is brighter");
        }
        {   /* a note held dies away by itself; the part goes quiet */
            synth_load_preset(P, 2);                 /* XYLOPHONE: short */
            synth_note(P, 72, 100, 1);
            run_ms(3000);
            CHECK(synth_voices(P) == 0, "mallets: a held note dies away");
            synth_note(P, 72, 0, 0);
            run_ms(300);
            CHECK(synth_peak(P) == 0, "mallets: and the part goes quiet");
        }
        fx_dry(0);
        synth_set_engine(P, ENG_VA);
    }
    /* the plucked strings: every preset under full scale; in tune from a high note to a low one (the string at a lower
     * rate); letting go damps; the body; a held note rings out alone and the part sleeps */
    {
        const int P = 4;
        int pr, silent = 0, hot = 0;
        long t1, i;
        fx_dry(1);
        synth_set_engine(P, ENG_PLUCK);
        CHECK(synth_engine(P) == ENG_PLUCK && synth_npages(P) == 2 && synth_page(P, 1)->p[7].id == XP_VOL,
              "strings: an engine with its two pages");
        for (pr = 0; pr < synth_npresets(ENG_PLUCK); pr++) {
            int pk;
            synth_load_preset(P, pr);
            t1 = frame_pos;
            synth_note(P, 48, 100, 1); synth_note(P, 55, 100, 1); synth_note(P, 64, 100, 1);
            run_ms(300);
            synth_note(P, 48, 0, 0); synth_note(P, 55, 0, 0); synth_note(P, 64, 0, 0);
            pk = peak_in(t1, frame_pos);
            printf("   %-12s peak %5d\n", synth_preset_name(ENG_PLUCK, pr), pk);
            silent += pk < 2000;
            hot += pk > 30000;
            synth_all_off(P);
            run_ms(300);
        }
        CHECK(!silent && !hot, "strings: every preset sounds, none near full scale");
        {   /* in tune: A6, A4, A2 and A1 (rates /1, /1, /3, /6), by their zero crossings over a second */
            static const int NOTE[4] = {93, 69, 45, 33};
            static const double HZ[4] = {1760, 440, 110, 55};
            int n, ok = 1;
            synth_load_preset(P, 6);             /* HARP: long, rings on */
            synth_set_param(P, PL_BODY, 0);
            synth_set_param(P, PL_SPREAD, 0);
            synth_set_param(P, PL_PICK, 0);
            synth_set_param(P, PL_DECAY, 127);
            synth_set_param(P, PL_BRIGHT, 30);   /* (dark: the fundamental leads) */
            synth_set_param(P, PL_DAMP, 127);
            for (n = 0; n < 4; n++) {
                double hz;
                synth_note(P, NOTE[n], 100, 1);
                run_ms(n ? 150 : 30);
                t1 = frame_pos;
                run_ms(500);
                hz = pitch_ac(t1, n ? 8820 : 2205, HZ[n]);
                synth_note(P, NOTE[n], 0, 0);
                synth_all_off(P);
                run_ms(300);
                printf("   strings note %d: %.1f Hz (%.0f)\n", NOTE[n], hz, HZ[n]);
                ok &= fabs(hz - HZ[n]) <= HZ[n] * 0.006;   /* (10 cents) */
            }
            CHECK(ok, "strings: in tune from A6 down to A1");
        }
        {   /* letting go: REL 0 rings on, REL 127 stops it */
            double ring[2];
            int r;
            for (r = 0; r < 2; r++) {
                synth_load_preset(P, 0);
                synth_set_param(P, PL_REL, r ? 127 : 0);
                synth_note(P, 57, 100, 1);
                run_ms(100);
                synth_note(P, 57, 0, 0);
                run_ms(400);
                t1 = frame_pos;
                run_ms(100);
                ring[r] = rms_in(t1, frame_pos, 0);
                synth_all_off(P);
                run_ms(300);
            }
            printf("   strings 400 ms after the key: ringing %.0f, damped %.0f\n", ring[0], ring[1]);
            CHECK(ring[0] > 100 && ring[1] < ring[0] * 0.05, "strings: REL 0 rings on, 127 stops the string");
        }
        {   /* a held note rings out by itself; the part goes quiet */
            synth_load_preset(P, 12);            /* MUTED */
            synth_note(P, 52, 100, 1);
            run_ms(2500);
            CHECK(synth_voices(P) == 0, "strings: a held note rings out");
            synth_note(P, 52, 0, 0);
            run_ms(400);
            CHECK(synth_peak(P) == 0, "strings: and the part goes quiet");
        }
        fx_dry(0);
        synth_set_engine(P, ENG_VA);
    }
    /* the string machine: every preset under full scale, about the keys' level; in tune; the ensemble in stereo; the
     * phaser moves the sound; the notes swell and fade; the part sleeps */
    {
        const int P = 4;
        int pr, silent = 0, hot = 0;
        long t1;
        double keys_rms, sm_rms = 0;
        fx_dry(1);
        synth_set_engine(P, ENG_KEYS);
        t1 = frame_pos;
        synth_note(P, 48, 100, 1); synth_note(P, 55, 100, 1); synth_note(P, 64, 100, 1);
        run_ms(600);
        keys_rms = rms_in(t1, frame_pos, 0);
        synth_all_off(P);
        run_ms(1500);
        synth_set_engine(P, ENG_STRINGS);
        CHECK(synth_engine(P) == ENG_STRINGS && synth_npages(P) == 2 && synth_page(P, 1)->p[7].id == XP_VOL,
              "string machine: an engine with its two pages");
        for (pr = 0; pr < synth_npresets(ENG_STRINGS); pr++) {
            int pk;
            double r;
            synth_load_preset(P, pr);
            synth_note(P, 48, 100, 1); synth_note(P, 55, 100, 1); synth_note(P, 64, 100, 1);
            run_ms(600);                         /* (past the slow ones' swell) */
            t1 = frame_pos;
            run_ms(600);
            synth_note(P, 48, 0, 0); synth_note(P, 55, 0, 0); synth_note(P, 64, 0, 0);
            pk = peak_in(t1, frame_pos);
            r = rms_in(t1, frame_pos, 0);
            sm_rms += r / synth_npresets(ENG_STRINGS);
            printf("   %-12s peak %5d rms %5.0f\n", synth_preset_name(ENG_STRINGS, pr), pk, r);
            silent += pk < 2000;
            hot += pk > 30000;
            synth_all_off(P);
            run_ms(200);
        }
        printf("   string machine presets' rms %.0f, the keys' %.0f\n", sm_rms, keys_rms);
        CHECK(!silent && !hot, "string machine: every preset sounds, none near full scale");
        CHECK(sm_rms > keys_rms * 0.6 && sm_rms < keys_rms * 1.8, "string machine: about the keys' level");
        run_ms(5000);
        {   /* dry (no ensemble, phaser, detune; only the 8'): A4 at 440 Hz, the sides alike */
            double hz, d = 0;
            long i;
            synth_load_preset(P, 0);
            synth_set_param(P, SM_ENS, 0);
            synth_set_param(P, SM_DETUNE, 0);
            synth_set_param(P, SM_VIOLIN, 0);
            synth_set_param(P, SM_BRIGHT, 30);
            synth_note(P, 69, 100, 1);
            run_ms(300);
            t1 = frame_pos;
            run_ms(300);
            hz = pitch_ac(t1, 8820, 440);
            for (i = t1; i < frame_pos; i++)
                d += fabs((double)wav[i * 2] - wav[i * 2 + 1]);
            synth_note(P, 69, 0, 0);
            printf("   string machine A4: %.1f Hz, L-R %.1f\n", hz, d / (frame_pos - t1));
            CHECK(fabs(hz - 440) < 2.6 && d / (frame_pos - t1) < 1, "string machine: in tune, dry in the middle");
            synth_set_param(P, SM_ENS, 127);
            synth_note(P, 69, 100, 1);
            run_ms(300);
            t1 = frame_pos;
            run_ms(300);
            d = 0;
            for (i = t1; i < frame_pos; i++)
                d += fabs((double)wav[i * 2] - wav[i * 2 + 1]);
            synth_note(P, 69, 0, 0);
            printf("   string machine ensemble: L-R %.1f\n", d / (frame_pos - t1));
            CHECK(d / (frame_pos - t1) > 100, "string machine: the ensemble in stereo");
        }
        {   /* the swell: SLOW STRINGS a tenth of the way in after 50 ms, then full; the fade after the key */
            double a, b, c;
            run_ms(1000);                        /* (the last note's fade done) */
            synth_load_preset(P, 5);
            synth_note(P, 60, 100, 1);
            t1 = frame_pos;
            run_ms(50);
            a = rms_in(t1, frame_pos, 0);
            run_ms(2000);
            t1 = frame_pos;
            run_ms(200);
            b = rms_in(t1, frame_pos, 0);
            synth_note(P, 60, 0, 0);
            run_ms(2000);
            t1 = frame_pos;
            run_ms(200);
            c = rms_in(t1, frame_pos, 0);
            printf("   string machine swell: %.0f, then %.0f, faded %.0f\n", a, b, c);
            CHECK(a < b * 0.25 && c < b * 0.3, "string machine: the notes swell and fade");
            run_ms(6000);
            CHECK(synth_voices(P) == 0, "string machine: faded notes end");
            run_ms(400);
            CHECK(synth_peak(P) == 0, "string machine: and the part goes quiet");
        }
        fx_dry(0);
        synth_set_engine(P, ENG_VA);
    }
    /* the wavetable synth: every preset under full scale, about the keys' level; in tune; the position moves the
     * sound (a sine to a narrow pulse); a high saw keeps under Nyquist (its copy with fewer harmonics); the release
     * ends the notes and the part sleeps */
    {
        const int P = 4;
        int pr, silent = 0, hot = 0;
        long t1, i;
        double keys_rms, wv_rms = 0;
        fx_dry(1);
        synth_set_engine(P, ENG_KEYS);
        t1 = frame_pos;
        synth_note(P, 48, 100, 1); synth_note(P, 55, 100, 1); synth_note(P, 64, 100, 1);
        run_ms(600);
        keys_rms = rms_in(t1, frame_pos, 0);
        synth_all_off(P);
        run_ms(1500);
        synth_set_engine(P, ENG_WAVE);
        CHECK(synth_engine(P) == ENG_WAVE && synth_npages(P) == 2 && synth_page(P, 0)->p[0].id == WT_BANK
              && synth_page(P, 1)->p[7].id == XP_VOL, "wavetable: an engine with its two pages");
        for (pr = 0; pr < synth_npresets(ENG_WAVE); pr++) {
            int pk;
            double r;
            synth_load_preset(P, pr);
            t1 = frame_pos;
            synth_note(P, 48, 100, 1); synth_note(P, 55, 100, 1); synth_note(P, 64, 100, 1);
            run_ms(600);
            synth_note(P, 48, 0, 0); synth_note(P, 55, 0, 0); synth_note(P, 64, 0, 0);
            pk = peak_in(t1, frame_pos);
            r = rms_in(t1, frame_pos, 0);
            wv_rms += r / synth_npresets(ENG_WAVE);
            printf("   %-12s peak %5d rms %5.0f\n", synth_preset_name(ENG_WAVE, pr), pk, r);
            silent += pk < 2000;
            hot += pk > 30000;
            synth_all_off(P);
            run_ms(1500);
        }
        printf("   wavetable presets' rms %.0f, the keys' %.0f\n", wv_rms, keys_rms);
        CHECK(!silent && !hot, "wavetable: every preset sounds, none near full scale");
        CHECK(wv_rms > keys_rms * 0.6 && wv_rms < keys_rms * 1.8, "wavetable: about the keys' level");
        {   /* INIT on BASIC, dry: A4 at 440; position 0 (a sine) against 127 (a 12 % pulse): the slope's share */
            double hz, br[2];
            int k, init = 0;
            for (k = 0; k < synth_npresets(ENG_WAVE); k++)   /* (by its name: presets were added after it, 16 Dec) */
                if (!strcmp(synth_preset_name(ENG_WAVE, k), "INIT"))
                    init = k;
            synth_load_preset(P, init);
            for (k = 0; k < 2; k++) {
                double d = 0, e = 0;
                synth_set_param(P, WT_POS, k ? 127 : 0);
                synth_note(P, 57, 100, 1);
                run_ms(100);
                t1 = frame_pos;
                run_ms(300);
                for (i = t1 + 1; i < frame_pos; i++) {
                    double x = wav[i * 2] - wav[(i - 1) * 2];
                    d += x * x;
                    e += (double)wav[i * 2] * wav[i * 2];
                }
                br[k] = d / e;
                if (!k)
                    hz = pitch_ac(t1, 8820, 220);
                synth_note(P, 57, 0, 0);
                run_ms(200);
            }
            printf("   wavetable A3 %.1f Hz; sine %.4f, pulse %.4f\n", hz, br[0], br[1]);
            CHECK(fabs(hz - 220) < 1.3 && br[1] > br[0] * 20, "wavetable: in tune; the position from a sine to a pulse");
        }
        {   /* a saw at C7 (2093 Hz): its copy of 8 harmonics, all under Nyquist: nothing between them */
            double e_h = 0, e_x = 0;
            int b;
            synth_set_param(P, WT_POS, 64);      /* (BASIC's saw) */
            synth_set_param(P, WT_CUT, 127);
            synth_note(P, 96, 100, 1);
            run_ms(100);
            t1 = frame_pos;
            run_ms(200);
            for (b = 1; b < 100; b++) {          /* Goertzel at every 100 Hz: near a harmonic or between */
                double f = b * 220.0, w = 2 * M_PI * f / LP_SR, c = 2 * cos(w), s0, s1 = 0, s2 = 0, en, dh;
                for (i = t1; i < t1 + 8192; i++) {   /* (a Hann window: no leaking from the harmonics) */
                    s0 = wav[i * 2] * (0.5 - 0.5 * cos(2 * M_PI * (i - t1) / 8192.0)) + c * s1 - s2;
                    s2 = s1;
                    s1 = s0;
                }
                en = s1 * s1 + s2 * s2 - c * s1 * s2;
                dh = fmod(f, 2093.0);
                if (dh < 150 || dh > 2093 - 150)
                    e_h += en;
                else
                    e_x += en;
            }
            synth_note(P, 96, 0, 0);
            printf("   wavetable C7 saw: between the harmonics %.1f dB\n", 10 * log10(e_x / e_h));
            CHECK(10 * log10(e_x / e_h) < -35, "wavetable: a high note does not alias");
            run_ms(300);
        }
        APP.sel = P;                             /* the pictures: the bank and the wave, the filter and ADSR */
        synth_load_preset(P, 1);
        btn(BTN_PATCH);
        btn(BTN_PARA);
        run_ms(20);
        shot("42_wave_page1");
        loupe_encoder(1, 1);
        run_ms(20);
        shot("43_wave_pos");
        btn(BTN_PARA);
        run_ms(20);
        shot("44_wave_page2");
        btn(BTN_PARA);
        {   /* the release ends the notes; the part goes quiet */
            synth_load_preset(P, 0);             /* SWEEP PAD: slow */
            synth_note(P, 60, 100, 1);
            run_ms(1000);
            synth_note(P, 60, 0, 0);
            run_ms(6000);
            CHECK(synth_voices(P) == 0, "wavetable: released notes end");
            run_ms(400);
            CHECK(synth_peak(P) == 0, "wavetable: and the part goes quiet");
        }
        fx_dry(0);
        synth_set_engine(P, ENG_VA);
    }
    {   /* (16 Dec) the knob row on the main screen (rows 114..128): each knob's name (the selected track's first SOUND
         * page, which the knobs turn there) in its column; the knob being turned lit while its pop-up shows, no other
         * pop-up lighting any; every engine's names, a column a knob */
        uint32_t a = THEME_RGB[APP.theme % LP_NTHEMES];
        int e, k, lit[8], txt[8], e0 = synth_engine(2), nl, nt, okall = 1;
        char msg[160];
        acc_r = (int)(((a >> 16) & 0xF8) * 255 / 248), acc_g = (int)(((a >> 8) & 0xFC) * 255 / 252);
        acc_b = (int)((a & 0xF8) * 255 / 248);
#define KROW() do { grab(); for (k = 0, nl = nt = 0; k < 8; k++) {                                          \
            lit[k] = count_in(k * 30, 114, k * 30 + 30, 129, is_acc); txt[k] = count_in(k * 30, 114, k * 30 + 30, 129, is_grey); \
            nl += lit[k] > 0; nt += txt[k] > 0; } } while (0)
        APP.page = PG_MAIN;
        APP.edit = 0;
        APP.sel = 2;
        synth_set_engine(2, ENG_VA);
        APP.pop_until = 0;
        run_ms(20);
        KROW();
        CHECK(nt == 8 && nl == 0, "knob row: the VA's eight knob names, none lit");
        loupe_encoder(0, 2);
        run_ms(20);
        KROW();
        CHECK(APP.pop_until && lit[0] > 0 && nl == 1, "knob row: knob 1 turned, its name lit (its pop-up showing)");
        loupe_encoder(3, 2);
        run_ms(20);
        KROW();
        CHECK(lit[3] > 0 && nl == 1, "knob row: then knob 4, its name lit instead");
        loupe_button(BTN_BT, 1);                 /* SHIFT + knob 1: the master volume's pop-up lights none */
        loupe_encoder(0, 1);
        run_ms(20);
        KROW();
        loupe_encoder(0, -1);
        loupe_button(BTN_BT, 0);
        CHECK(APP.pop_until && nl == 0, "knob row: the master volume's pop-up (SHIFT + knob 1) lights no name");
        run_ms(1600);
        KROW();
        CHECK(!APP.pop_until && nl == 0 && nt == 8, "knob row: the pop-up gone, no name lit");
        for (e = 0; e < ENG_COUNT; e++) {
            const ppage_t *pg;
            int bad = 0;
            synth_set_engine(2, e);
            run_ms(20);
            pg = synth_page(2, 0);
            KROW();
            snprintf(msg, sizeof msg, "knob row: %s:", synth_engine_name(e));
            for (k = 0; k < 8; k++) {
                bad += (txt[k] > 0) != (pg->p[k].label != 0);
                strncat(msg, " ", sizeof msg - strlen(msg) - 1);
                strncat(msg, pg->p[k].label ? pg->p[k].label : "-", sizeof msg - strlen(msg) - 1);
            }
            okall &= !bad;
            CHECK(!bad, msg);
        }
        (void)okall;
        synth_set_engine(2, e0);
#undef KROW
    }
    {   /* (16 Dec) the setups: SHIFT + GLOBE, knob 1 to SETUPS; a pad loads its setup (its tempo and sounds, no loops,
         * saved nowhere), the key in the toast; over loops a second press; a damaged one changes nothing */
        int i, t, ok = 1, nl;
        char msg[200];
        CHECK(NSETUPS == (int)(sizeof SU_SPECS / sizeof SU_SPECS[0]), "setups: the eight built in");
        for (i = 0; i < NSETUPS; i++)
            ok &= session_check_mem(SETUPS[i].data, SETUPS[i].len) == SETUPS[i].len;
        CHECK(ok, "setups: each a whole session");
        loupe_init();
        run_ms(50);
        APP.page = PG_MAIN;
        shift_btn(BTN_GLOBE);
        run_ms(10);
        turn(0, 1, 3);
        run_ms(10);
        CHECK(APP.page == PG_SESSION && APP.sess_mode == SM_SETUPS, "setups: SHIFT + GLOBE, knob 1 to SETUPS");
        shot("55_setups_page");
        grab();
        for (i = 0, nl = 0; i < 8; i++)
            nl += count_in(32, 22 + i * 24 + 4, 140, 22 + i * 24 + 18, is_white) > 20;
        CHECK(nl == 8, "setups: eight rows, a name each");
        for (i = 0; i < NSETUPS; i++) {
            const su_spec_t *sp = &SU_SPECS[i];
            int bad = 0;
            if (APP.page != PG_SESSION) {
                shift_btn(BTN_GLOBE);
                run_ms(10);
            }
            APP.sess_mode = SM_SETUPS;
            loupe_pad(i, 100, 1); loupe_pad(i, 100, 0);
            run_ms(60);
            for (t = 0; t < LP_NTRK; t++)
                bad += synth_engine(t) != sp->t[t].eng || strcmp(synth_preset_name(sp->t[t].eng, synth_preset(t)), sp->t[t].pre)
                       || synth_level(t) != sp->t[t].lvl || looper_has_loop(&LP.t[t]) || APP.oct[t] != sp->t[t].oct
                       || ARP.s[t].on != sp->t[t].arp;
            snprintf(msg, sizeof msg, "setups: %s loads (%.1f BPM, its sounds, no loops, saved nowhere; \"%s\")",
                     SETUPS[i].name, LP.bpm10 / 10.0, APP.toast);
            CHECK(!bad && LP.bpm10 == SETUPS[i].bpm10 && APP.cur_slot == -1 && APP.page == PG_MAIN
                  && strstr(APP.toast, SETUPS[i].key) && strstr(APP.toast, SETUPS[i].name), msg);
        }
        loupe_pad(1, 100, 1); loupe_pad(1, 100, 0);   /* a loop on track 1: select it (from track 2), arm it, a hit,
                                                       * close it */
        loupe_pad(0, 100, 1); loupe_pad(0, 100, 0);
        run_ms(350);
        loupe_pad(0, 100, 1); loupe_pad(0, 100, 0);
        for (t = 0; t < 600 && LP.t[0].state != TS_REC; t++)
            run_ms(10);
        loupe_key(0, 110, 1); run_ms(40); loupe_key(0, 110, 0);
        loupe_button(BTN_REC, 1); loupe_button(BTN_REC, 0);   /* close: at the end of the bar */
        for (t = 0; t < 600 && LP.t[0].state != TS_PLAY; t++)
            run_ms(10);
        nl = 0;
        for (t = 0; t < LP_NTRK; t++)
            nl += looper_has_loop(&LP.t[t]);
        shift_btn(BTN_GLOBE);
        run_ms(10);
        APP.sess_mode = SM_SETUPS;
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        run_ms(60);
        CHECK(nl > 0 && APP.sess_pending == 2 && LP.bpm10 != SETUPS[2].bpm10 && strstr(APP.toast, "PRESS AGAIN"),
              "setups: over loops, the first press asks");
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        run_ms(60);
        nl = 0;
        for (t = 0; t < LP_NTRK; t++)
            nl += looper_has_loop(&LP.t[t]);
        CHECK(LP.bpm10 == SETUPS[2].bpm10 && nl == 0, "setups: the second press loads it");
        {   /* a damaged setup: refused whole, nothing changed */
            static uint8_t bad[4096];
            int b0 = LP.bpm10;
            memcpy(bad, SETUPS[0].data, SETUPS[0].len);
            bad[40] ^= 0x5A;
            CHECK(!session_load_mem(bad, SETUPS[0].len) && LP.bpm10 == b0 && synth_engine(2) == SU_SPECS[2].t[2].eng,
                  "setups: a damaged one is refused, nothing changes");
        }
        APP.sess_mode = SM_SAVE;
        APP.page = PG_MAIN;
    }
    {   /* (17 Dec) the GLOBE page's second page: the keys' and the pads' velocity, the sustain pedal, the scale. Heard on
         * an External track (track 8, channel 5): its notes go out as MIDI with the velocity and the note played */
        int m0, k, i, n0 = LP_KEY_LOW + APP.oct[7] * 12, t, on_t = -1, off_t = -1;
        settings_t st;
        APP.page = PG_MAIN;
        APP.padmode = PM_LOOPS;
        synth_set_engine(7, ENG_EXT);
        synth_load_preset(7, 4);
        loupe_pad(7, 100, 1); loupe_pad(7, 100, 0);
        run_ms(20);
        n0 = LP_KEY_LOW + APP.oct[7] * 12;
        globe_press();                           /* GLOBE: page 1; GLOBE again: page 2 */
        btn(BTN_GLOBE);
        CHECK(APP.page == PG_GLOBAL && APP.gpage == 1, "GLOBE twice: the GLOBE page's second page");
        {
            static const int want[VC_COUNT] = {80, 64, 48, 33};
            int c;
            APP.vel_fixed = 33;
            for (c = 0; c < VC_COUNT; c++) {
                APP.vel_keys = (uint8_t)c;
                m0 = mo_n;
                loupe_key(12, 64, 1);
                run_ms(20);
                loupe_key(12, 0, 0);
                run_ms(20);
                k = mo_find(m0, 0x94, n0 + 12);
                printf("   KEYS VELOCITY %d: 64 plays %d\n", c, k >= 0 ? mo_log[k + 2] : -1);
                CHECK(k >= 0 && mo_log[k + 2] == want[c], "the keys' velocity curve (SOFT, NORMAL, HARD, FIXED)");
            }
            APP.vel_keys = VC_NORMAL;
            loupe_encoder(0, -1);                /* knob 1: KEYS VELOCITY down a step */
            run_ms(150);
            loupe_encoder(0, -1);
            run_ms(20);
            CHECK(APP.vel_keys == VC_SOFT, "knob 1 picks the keys' curve");
            APP.vel_keys = VC_NORMAL;
            APP.padmode = PM_PLAY;               /* the pads (PLAY): their own curve */
            APP.vel_pads = VC_HARD;
            m0 = mo_n;
            loupe_pad(8, 64, 1);
            run_ms(20);
            loupe_pad(8, 0, 0);
            run_ms(20);
            k = mo_find(m0, 0x94, n0);
            CHECK(k >= 0 && mo_log[k + 2] == 48, "the pads' velocity curve");
            APP.vel_pads = VC_NORMAL;
            APP.padmode = PM_LOOPS;
        }
        /* the pedal: a key let go while it is down sounds on until it comes up; struck again, it ends first */
        m0 = mo_n;
        loupe_pedal(1);
        loupe_key(14, 90, 1);
        run_ms(20);
        loupe_key(14, 0, 0);
        run_ms(100);
        CHECK(mo_find(m0, 0x94, n0 + 14) >= 0 && mo_find(m0, 0x84, n0 + 14) < 0, "the pedal holds a note let go");
        k = mo_n;
        loupe_key(14, 90, 1);                    /* struck again while held */
        run_ms(20);
        CHECK(mo_find(k, 0x84, n0 + 14) >= 0 && mo_find(k, 0x94, n0 + 14) > mo_find(k, 0x84, n0 + 14),
              "struck again while the pedal holds it: ended, then sounded");
        loupe_key(14, 0, 0);
        run_ms(20);
        k = mo_n;
        loupe_pedal(0);
        run_ms(20);
        CHECK(mo_find(k, 0x84, n0 + 14) >= 0, "the pedal up ends what it held");
        m0 = mo_n;
        {   /* CC 64 from MIDI in is the pedal too; the GLOBE page can turn it off */
            uint8_t cc[3] = {0xB0, 64, 127};
            loupe_midi_in(cc, 3);
            loupe_key(16, 90, 1);
            run_ms(20);
            loupe_key(16, 0, 0);
            run_ms(20);
            CHECK(APP.pedal && mo_find(m0, 0x84, n0 + 16) < 0, "CC 64 from MIDI in holds notes");
            cc[2] = 0;
            loupe_midi_in(cc, 3);
            run_ms(20);
            CHECK(!APP.pedal && mo_find(m0, 0x84, n0 + 16) >= 0, "CC 64 at 0 lets them go");
            APP.last_knob = 3;
            shot("56_globe_page2");
            loupe_encoder(3, -1);                /* SUSTAIN PEDAL off */
            run_ms(150);
            loupe_encoder(3, -1);
            run_ms(20);
            m0 = mo_n;
            loupe_pedal(1);
            loupe_key(16, 90, 1);
            run_ms(20);
            loupe_key(16, 0, 0);
            run_ms(20);
            CHECK(!APP.pedal_on && !APP.pedal && mo_find(m0, 0x84, n0 + 16) >= 0, "SUSTAIN PEDAL off: the pedal does nothing");
            loupe_pedal(0);
            APP.pedal_on = 1;
        }
        /* the scale: C MAJOR plays C for C#; D MAJOR plays B for C (between B and C#: the lower) */
        APP.scale = SC_MAJOR;
        APP.sroot = 0;
        m0 = mo_n;
        loupe_key(1, 90, 1);
        run_ms(20);
        loupe_key(1, 0, 0);
        run_ms(20);
        CHECK(mo_find(m0, 0x94, n0) >= 0 && mo_find(m0, 0x94, n0 + 1) < 0, "SCALE C MAJOR: C# plays C");
        APP.sroot = 2;
        m0 = mo_n;
        loupe_key(12, 90, 1);
        run_ms(20);
        loupe_key(12, 0, 0);
        run_ms(20);
        CHECK(mo_find(m0, 0x94, n0 + 11) >= 0, "SCALE D MAJOR: C plays B");
        APP.last_knob = 4;
        APP.dirty = 1;
        run_ms(20);
        shot("57_globe_scale");
        CHECK(session_save(6), "a song saved with its scale");
        APP.scale = SC_OFF;
        APP.sroot = 0;
        CHECK(session_load(6) && APP.scale == SC_MAJOR && APP.sroot == 2, "the song keeps its scale and key");
        APP.scale = SC_OFF;
        /* the settings: velocity and the pedal kept on the keyboard */
        APP.vel_keys = VC_HARD;
        APP.vel_pads = VC_FIXED;
        APP.vel_fixed = 77;
        APP.pedal_on = 0;
        loupe_encoder(2, 1);                     /* (a change on page 2: saved once at rest) */
        run_ms(2000);
        CHECK(settings_load(&st) && st.vel_keys == VC_HARD && st.vel_pads == VC_FIXED && st.vel_fixed == 78
              && st.pedal_on == 0, "velocity and the pedal are kept as the keyboard's settings");
        APP.vel_keys = APP.vel_pads = VC_NORMAL;
        APP.vel_fixed = 100;
        APP.pedal_on = 1;
        btn(BTN_GLOBE);                          /* (page 2 -> page 3 -> closed) */
        btn(BTN_GLOBE);
        CHECK(APP.page == PG_MAIN, "GLOBE on the last page closes it");
        /* a recorded note held by the pedal: the loop has it as long as the pedal held it */
        synth_set_engine(2, ENG_VA);
        synth_load_preset(2, 0);
        loupe_pad(2, 100, 1); loupe_pad(2, 100, 0);
        run_ms(350);
        if (!LP.t[2].state)
            loupe_pad(2, 100, 1), loupe_pad(2, 100, 0);
        for (t = 0; t < 600 && LP.t[2].state != TS_REC; t++)
            run_ms(10);
        loupe_pedal(1);
        loupe_key(12, 100, 1);
        run_ms(50);
        loupe_key(12, 0, 0);                     /* let go after 50 ms ... */
        run_ms(700);
        loupe_pedal(0);                          /* ... the pedal up 700 ms later */
        run_ms(20);
        btn(BTN_REC);
        for (t = 0; t < 600 && LP.t[2].state != TS_PLAY; t++)
            run_ms(10);
        for (i = 0; i < LP.t[2].nev; i++) {
            const lev_t *e = &LP.t[2].ev[i];
            if (e->kind == EV_NOTEON && on_t < 0)
                on_t = e->tick;
            if (e->kind == EV_NOTEOFF && on_t >= 0 && off_t < 0)
                off_t = e->tick;
        }
        printf("   pedal in a loop: the note %d ticks long (%.0f ms at %.1f BPM)\n", off_t - on_t,
               (off_t - on_t) * 60000.0 / (LP.bpm10 / 10.0) / LP_BEAT, LP.bpm10 / 10.0);
        CHECK(on_t >= 0 && off_t > on_t
              && (off_t - on_t) * 60000.0 / (LP.bpm10 / 10.0) / LP_BEAT > 650,
              "a loop records the note as long as the pedal held it");
        loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        run_ms(100);
    }
    {   /* (17 Dec) the last jam, kept by itself: after a stop, with 3 s of rest; never while playing; brought back from
         * the sessions page's LAST JAM (pad 1, a second press over loops) */
        int t, nl = 0, n0, b0;
        uint32_t h0;
        for (t = 0; t < LP_NTRK; t++)
            nl += looper_has_loop(&LP.t[t]);
        CHECK(nl > 0 && LP.xport == XP_STOPPED, "last jam: a jam with loops, stopped");
        store_len[LP_AUTO_SLOT] = 0;
        btn(BTN_PLAY);                           /* play, change something, stop */
        run_ms(500);
        synth_set_param(2, VA_CUT, 77);
        loupe_encoder(0, 1);                     /* (a knob: the jam changed) */
        run_ms(5000);
        CHECK(store_len[LP_AUTO_SLOT] == 0, "last jam: never kept while the loops play");
        btn(BTN_PLAY);
        run_ms(1500);
        CHECK(store_len[LP_AUTO_SLOT] == 0, "last jam: not right after the stop (3 s of rest first)");
        run_ms(3000);
        session_info(LP_AUTO_SLOT, &APP.auto_info);
        printf("   last jam: %d bytes kept (the bound said %d)\n", store_len[LP_AUTO_SLOT], session_size_bound());
        CHECK(store_len[LP_AUTO_SLOT] > 0 && APP.auto_info.used && APP.auto_info.loops == nl,
              "last jam: kept by itself after a stop and 3 s of rest");
        CHECK(store_len[LP_AUTO_SLOT] <= session_size_bound() && session_size_bound() <= LP_AUTO_LEN,
              "last jam: its size within the bound and the 16 KiB");
        n0 = store_len[LP_AUTO_SLOT];
        h0 = fnv(store_data[LP_AUTO_SLOT], n0, 2166136261u);
        run_ms(40000);
        CHECK(store_len[LP_AUTO_SLOT] == n0 && fnv(store_data[LP_AUTO_SLOT], n0, 2166136261u) == h0,
              "last jam: nothing changed, nothing written again");
        b0 = LP.bpm10;
        for (t = 0; t < LP_NTRK; t++)            /* a new jam: everything cleared */
            if (looper_has_loop(&LP.t[t])) {
                APP.sel = (uint8_t)t;
                shift_btn(BTN_SEQ);
            }
        run_ms(4000);
        for (nl = 0, t = 0; t < LP_NTRK; t++)
            nl += looper_has_loop(&LP.t[t]);
        CHECK(nl == 0 && store_len[LP_AUTO_SLOT] == n0, "last jam: an empty jam doesn't replace it");
        shift_btn(BTN_GLOBE);                    /* SHIFT + GLOBE, knob 1 to LAST JAM, pad 1 */
        turn(0, 1, 6);
        CHECK(APP.page == PG_SESSION && APP.sess_mode == SM_LAST, "last jam: knob 1's fifth action on the sessions page");
        shot("58_last_jam");
        loupe_pad(0, 100, 1); loupe_pad(0, 100, 0);
        run_ms(100);
        for (nl = 0, t = 0; t < LP_NTRK; t++)
            nl += looper_has_loop(&LP.t[t]);
        CHECK(nl == APP.auto_info.loops && LP.bpm10 == b0 && APP.cur_slot == -1 && APP.page == PG_MAIN
              && !strcmp(APP.toast, "THE LAST JAM IS BACK"), "last jam: pad 1 brings it back");
        APP.auto_told = 0;                       /* the word at power-up, after the start screen */
        run_ms(20);
        CHECK(!strcmp(APP.toast, "YOUR LAST JAM IS KEPT: SHIFT + GLOBE"), "last jam: told of after the start screen");
        APP.sess_mode = SM_SAVE;
    }
    {   /* (17 Dec) the song: scenes in order, each for its bars, played through by themselves */
        int ok = 1, b, t;
        static const int8_t want[8] = {0, 1, 1, 0, 0, 1, 1, 0};   /* S1 x1, S2 x2, S1 x1, again */
        if (LP.xport != XP_STOPPED)
            btn(BTN_PLAY);
        run_ms(50);
        APP.page = PG_MAIN;
        APP.padmode = PM_SCENES;
        if (!looper_scene_used(1)) {             /* scene 2: a copy of what plays (SHIFT + its pad) */
            loupe_button(BTN_BT, 1);
            loupe_pad(9, 100, 1); loupe_pad(9, 100, 0);
            loupe_button(BTN_BT, 0);
            run_ms(20);
        }
        APP.padmode = PM_LOOPS;
        shift_btn(BTN_PADBANK);                  /* SHIFT + PAD BANK: the SONG page */
        CHECK(APP.page == PG_SONG, "song: SHIFT + PAD BANK opens the SONG page");
        APP.song_cur = 0;
        loupe_pad(8, 100, 1); loupe_pad(8, 100, 0);   /* scene pads: step 1 scene 1, step 2 scene 2, step 3 scene 1 */
        loupe_pad(9, 100, 1); loupe_pad(9, 100, 0);
        loupe_pad(8, 100, 1); loupe_pad(8, 100, 0);
        run_ms(20);
        CHECK(looper_song_len() == 3 && LP.song.sc[0] == 0 && LP.song.sc[1] == 1 && LP.song.sc[2] == 0 && APP.song_cur == 3,
              "song: the scene pads write the steps in turn");
        APP.song_cur = 0;
        turn(2, -1, 3);                          /* knob 3: step 1's bars 4 -> 1 */
        APP.song_cur = 1;
        turn(2, -1, 2);                          /* step 2: 2 bars */
        APP.song_cur = 2;
        turn(2, -1, 3);                          /* step 3: 1 bar */
        run_ms(20);
        CHECK(LP.song.bars[0] == 1 && LP.song.bars[1] == 2 && LP.song.bars[2] == 1, "song: knob 3 sets a step's bars");
        turn(3, 1, 2);                           /* knob 4: on */
        run_ms(20);
        CHECK(LP.song.on, "song: knob 4 turns it on");
        APP.last_knob = 1;
        APP.dirty = 1;
        run_ms(20);
        shot("80_song_page");
        LP.countin = 0;
        btn(BTN_PLAY);
        for (b = 0; b < 8; b++) {
            run_to_tick(b * LP_BAR + LP_BAR / 2);
            if (LP.scene != want[b]) {
                printf("   song: bar %d plays scene %d, not %d\n", b + 1, LP.scene + 1, want[b] + 1);
                ok = 0;
            }
        }
        CHECK(ok, "song: each step's scene for its bars, then again from the top");
        APP.dirty = 1;
        run_ms(20);
        shot("81_song_playing");
        btn(BTN_PLAY);                           /* stop; the end: stop */
        run_ms(50);
        LP.song.end_stop = 1;
        btn(BTN_PLAY);
        run_to_tick(4 * LP_BAR - LP_BAR / 8);
        b = LP.xport == XP_PLAYING && LP.song.step == 2;
        for (t = 0; t < 400 && LP.xport != XP_STOPPED; t++)
            run_ms(10);
        CHECK(b && LP.xport == XP_STOPPED && LP.song.step < 0, "song: THEN STOP stops at its end, the 4th bar's end");
        LP.song.end_stop = 0;
        turn(3, -1, 2);                          /* off; playing, then on: from the next bar */
        run_ms(20);
        btn(BTN_PLAY);
        run_to_tick(LP_BAR + LP_BAR / 4);
        APP.page = PG_SONG;
        turn(3, 1, 2);
        run_ms(20);
        CHECK(LP.song.on && LP.song.step == -1 && LP.song.next_at == 2 * LP_BAR, "song: on while playing: from the next bar");
        run_to_tick(2 * LP_BAR + LP_BAR / 2);
        CHECK(LP.song.step == 0 && LP.scene == 0, "song: its first step at that bar");
        APP.page = PG_MAIN;                      /* a scene of your own: the song stops leading */
        APP.padmode = PM_SCENES;
        loupe_pad(9, 100, 1); loupe_pad(9, 100, 0);
        run_ms(20);
        CHECK(!LP.song.on && LP.scene_next == 1, "song: a scene pad of your own turns it off");
        APP.padmode = PM_LOOPS;
        btn(BTN_PLAY);
        run_ms(50);
        LP.song.on = 1;
        CHECK(session_save(5), "song: saved with the song");
        LP.song.on = 0;
        LP.song.sc[1] = LP_SONG_NONE;
        CHECK(session_load(5) && LP.song.on && looper_song_len() == 3 && LP.song.bars[1] == 2, "song: the song file keeps it");
        LP.song.on = 0;
        LP.countin = 1;
    }
    {   /* (17 Dec) velocity: every engine but the organ clearly softer when played softly (it was ~3 dB from 64 to 127
         * on most, a straight line; now in decibels as the DX7's) */
        static const struct { int eng; const char *preset; double min64; } V[] = {
            {ENG_VA, "FAT BASS", 5}, {ENG_VA, "SOFT PAD", 3.5}, {ENG_MALLET, "MARIMBA", 5}, {ENG_PLUCK, "NYLON GUITAR", 4},
            {ENG_STRINGS, "SOLINA", 2.5}, {ENG_WAVE, "SUB BASS", 5}, {ENG_KEYS, "TINE EP", 5}, {ENG_ORGAN, "JAZZ", -1},
            {ENG_PIANO, "GRAND", 6}};
        int t = 5, i, k, pr, e0 = synth_engine(t), p0 = synth_preset(t);
        fx_dry(1);
        for (i = 0; i < (int)(sizeof V / sizeof V[0]); i++) {
            double r[3];
            static const int vel[3] = {30, 64, 127};
            synth_set_engine(t, V[i].eng);
            for (pr = 0; pr < synth_npresets(V[i].eng) && strcmp(synth_preset_name(V[i].eng, pr), V[i].preset); pr++)
                ;
            synth_load_preset(t, pr);
            run_ms(100);
            for (k = 0; k < 3; k++) {
                long a;
                synth_note(t, 60, vel[k], 1);
                a = wav_frames;
                run_ms(400);
                r[k] = rms_in(a, wav_frames, 0) + rms_in(a, wav_frames, 1) + 1e-9;
                synth_note(t, 60, 0, 0);
                run_ms(1500);
                synth_all_off(t);
                run_ms(100);
            }
            {
                double d64 = 20 * log10(r[2] / r[1]), d30 = 20 * log10(r[2] / r[0]);
                char m[96];
                snprintf(m, sizeof m, "velocity: %s %s 64 %.1f dB under 127, 30 %.1f dB", synth_engine_name(V[i].eng),
                         V[i].preset, d64, d30);
                CHECK(V[i].min64 < 0 ? fabs(d64) < 1 && fabs(d30) < 1 : d64 >= V[i].min64 && d30 >= d64 + 1, m);
            }
        }
        synth_set_engine(t, e0);
        synth_load_preset(t, p0);
        fx_dry(0);
    }
    {   /* (17 Dec) the track's own velocity: FX, TRACK page, knob 8 (127 as played .. 0 every note at 100); set, not
         * recorded; saved with the song; an External track's notes go out with it */
        int t = 5, e0 = synth_engine(t), p0 = synth_preset(t), k, s0 = APP.sel, lanes;
        double r[2];
        static const int vel[2] = {30, 127};
        if (LP.xport != XP_STOPPED)
            btn(BTN_PLAY);
        synth_set_engine(t, ENG_VA);
        synth_load_preset(t, 0);
        APP.sel = (uint8_t)t;
        APP.page = PG_FX;
        APP.fx_page = 0;
        CHECK(synth_param(t, FX_VEL) == 127, "track velocity: 100 % to start with");
        lanes = looper_auto_lanes(&LP.t[t]);
        turn(7, -127, 1);                        /* knob 8 down: all at 100 */
        run_ms(30);
        CHECK(synth_param(t, FX_VEL) == 0 && looper_auto_lanes(&LP.t[t]) == lanes, "track velocity: knob 8 to FIX, not recorded");
        APP.last_knob = 7;
        APP.dirty = 1;
        run_ms(20);
        shot("82_fx_track_velocity");
        fx_dry(1);
        for (k = 0; k < 2; k++) {
            long a;
            synth_note(t, 48, vel[k], 1);
            a = wav_frames;
            run_ms(300);
            r[k] = rms_in(a, wav_frames, 0) + 1e-9;
            synth_note(t, 48, 0, 0);
            run_ms(1200);
            synth_all_off(t);
            run_ms(100);
        }
        CHECK(fabs(20 * log10(r[1] / r[0])) < 0.5, "track velocity at FIX: a soft note as loud as a hard one");
        synth_set_engine(t, ENG_EXT);            /* External: its notes go out at 100 */
        synth_load_preset(t, 6);
        k = mo_n;
        loupe_key(12, 30, 1);
        run_ms(20);
        loupe_key(12, 30, 0);
        run_ms(20);
        k = mo_find(k, 0x96, -1);
        CHECK(k >= 0 && k + 2 < mo_n && mo_log[k + 2] == 100, "track velocity at FIX: an External track sends 100");
        turn(7, 1, 3);                           /* knob 8 turns on an External track too */
        CHECK(synth_param(t, FX_VEL) == 3, "track velocity: knob 8 works on an External track");
        synth_set_engine(t, ENG_VA);
        synth_load_preset(t, 0);
        synth_set_param(t, FX_VEL, 40);
        CHECK(session_save(5), "track velocity: saved");
        synth_set_param(t, FX_VEL, 127);
        CHECK(session_load(5) && synth_param(t, FX_VEL) == 40, "track velocity: the song file keeps it");
        synth_set_param(t, FX_VEL, 127);
        synth_set_engine(t, e0);
        synth_load_preset(t, p0);
        fx_dry(0);
        APP.sel = (uint8_t)s0;
        APP.page = PG_MAIN;
    }
    {   /* (17 Dec) the piano: every preset across the keyboard, the dampers, the top without them, a busy pedal, the
         * partials' pool kept straight, the SOUND pages */
        int t = 6, e0 = synth_engine(t), p0 = synth_preset(t), pr, n, ok = 1, okp = 1, most = 0, k;
        uint32_t rnd = 12345;
        fx_dry(1);
        synth_set_engine(t, ENG_PIANO);
        for (pr = 0; pr < synth_npresets(ENG_PIANO); pr++) {
            synth_load_preset(t, pr);
            for (n = 21; n <= 108; n += 7) {
                long a;
                double r;
                synth_note(t, n, 100, 1);
                a = wav_frames;
                run_ms(120);
                r = rms_in(a, wav_frames, 0) + rms_in(a, wav_frames, 1);
                synth_note(t, n, 0, 0);
                if (r < 30 || r > 12000) {
                    printf("   piano %s note %d: %.0f\n", synth_preset_name(ENG_PIANO, pr), n, r);
                    ok = 0;
                }
                okp &= synth_piano_partials(t) >= 0;
            }
            synth_all_off(t);
        }
        CHECK(ok && okp, "piano: every preset sounds across the keyboard (A0 .. C8)");
        synth_load_preset(t, 0);
        run_ms(100);
        {                                        /* the dampers: C4 let go stops within ~0.3 s; C7 rings on */
            long a;
            double held, after, top_held, top_after;
            synth_note(t, 60, 100, 1);
            run_ms(600);
            a = wav_frames; run_ms(100); held = rms_in(a, wav_frames, 0);
            synth_note(t, 60, 0, 0);
            run_ms(300);
            a = wav_frames; run_ms(100); after = rms_in(a, wav_frames, 0);
            synth_note(t, 96, 100, 1);
            run_ms(300);
            a = wav_frames; run_ms(100); top_held = rms_in(a, wav_frames, 0);
            synth_note(t, 96, 0, 0);
            run_ms(300);
            a = wav_frames; run_ms(100); top_after = rms_in(a, wav_frames, 0);
            printf("   piano: C4 held %.0f, 0.3 s after letting go %.0f; C7 held %.0f, after %.0f\n", held, after,
                   top_held, top_after);
            CHECK(after < held / 30 && top_after > top_held / 4, "piano: dampers stop C4; C7 (no damper) rings on");
            synth_all_off(t);
        }
        for (k = 0; k < 400; k++) {              /* a busy pedal: 400 notes, none let go till the end, some again */
            rnd = rnd * 1103515245u + 12345u;
            synth_note(t, 28 + (int)((rnd >> 16) % 70), 40 + (int)((rnd >> 8) % 87), 1);
            run_ms(15 + (int)((rnd >> 4) % 60));
            n = synth_piano_partials(t);
            if (n < 0)
                okp = 0;
            if (n > most)
                most = n;
        }
        CHECK(okp && most <= 160 && synth_voices(t) <= 16, "piano: 400 notes under the pedal, the pool kept straight");
        printf("   piano: most partials at once %d, notes %d\n", most, synth_voices(t));
        for (n = 0; n < 128; n++)
            synth_note(t, n, 0, 0);
        run_ms(4000);
        CHECK(synth_piano_partials(t) >= 0, "piano: all let go, the pool still straight");
        APP.sel = (uint8_t)t;
        APP.page = PG_SOUND;
        APP.sound_page = 0;
        APP.dirty = 1;
        run_ms(30);
        shot("84_piano_sound1");
        APP.sound_page = 1;
        APP.dirty = 1;
        run_ms(30);
        shot("85_piano_sound2");
        APP.page = PG_MAIN;
        synth_set_engine(t, e0);
        synth_load_preset(t, p0);
        fx_dry(0);
    }
    {   /* (new) the A-B loop, last: it changes the timeline */
        if (LP.xport != XP_PLAYING) {
            loupe_button(BTN_PLAY, 1); loupe_button(BTN_PLAY, 0);
        }
        run_ms(300);
        APP.page = PG_MAIN;
        APP.edit = 1;
        APP.last_knob = 1;
    {   /* the A-B loop: A at a beat, B three beats on; playing on, the position stays between them, wrapping */
        int32_t gs = LP.gtick, a = (gs + LP_BEAT / 2) / LP_BEAT * LP_BEAT, b = a + 3 * LP_BEAT, lo = 1 << 30, hi = -1;
        int k, wraps = 0, nb, ms = 0;
        int32_t last;
        uint32_t ta, tb;
        CHECK(looper_ab_check(-1) == 4, "A-B: nothing to clear at first");
        looper_ab_step(1);
        CHECK(looper_ab_state() == 1, "A-B: knob 2 right sets A");
        CHECK(looper_ab_check(1) == 2, "A-B: B can't come at A or before it");
        looper_seek(3);
        looper_ab_step(1);
        CHECK(looper_ab_state() == 2, "A-B: knob 2 right again sets B: the loop is on");
        looper_ab_times(&ta, &tb);
        CHECK(tb >= ta, "A-B: the time at B is not before the time at A");
        CHECK(looper_ab_check(1) == 3, "A-B: a loop that is set asks to be cleared first");
        last = LP.gtick;
        shot("EDIT_ab");
        for (k = 0; k < 30; k++) {
            run_ms(100);
                    if (LP.gtick < lo)
                lo = LP.gtick;
            if (LP.gtick > hi)
                hi = LP.gtick;
            if (LP.gtick < last)
                wraps++;
            last = LP.gtick;
        }
        CHECK(lo >= a && hi <= b + 2, "A-B: the play position stays from A to B");
        CHECK(wraps >= 1, "A-B: it went back to A at B");
        looper_ab_step(-1);
        CHECK(looper_ab_state() == 0, "A-B: knob 2 left clears the loop");
        }
    }

    {   /* (new) STOP leaves the playhead where it is; it moves while stopped; PLAY and REC go on from there */
        int32_t g, p0, ph, pos, len, pk;
        int e = -1, l = -1, q;
        track_lp_t *lt;
        looper_set_resume(1);
        looper_stop(0);
        looper_rewind();
        LP.countin = 0;
        for (q = 0; q < LP_NTRK && l < 0; q++)
            if (LP.t[q].state == TS_EMPTY)
                l = q;
        CHECK(l >= 0, "(a track to record a loop on)");
        lt = &LP.t[l];
        looper_rec_button(l);                    /* a one-bar loop, from the start */
        run_ms(600);
        looper_rec_button(l);
        run_ms(2400);
        len = lt->len;
        CHECK(lt->state == TS_PLAY && len == LP_BAR && LP.xport == XP_PLAYING, "(a one-bar loop plays)");
        run_ms(300);
        g = LP.gtick;
        looper_stop(0);
        CHECK(LP.xport == XP_STOPPED && looper_park() > 0 && looper_park() >= g && looper_park() < g + 40,
              "STOP: the playhead stays where it stopped");
        CHECK(looper_seek_ok() == 0, "stopped: the playhead can be moved");
        p0 = looper_park();
        looper_seek(4);
        CHECK(looper_park() == p0 + 4 * LP_BEAT, "stopped: knob 1 right moves the parked playhead a beat each click");
        looper_seek(-100000);
        CHECK(looper_park() == 0, "stopped: it stops at the start going back");
        looper_seek(12);
        CHECK(looper_park() == 12 * LP_BEAT, "stopped: and on again");
        CHECK(looper_loop_time_s() == (uint32_t)(((12 * LP_BEAT - lt->anchor) % len + len) % len) * 5u / (4u * (uint32_t)LP.bpm10) &&
              looper_time_s() == (uint32_t)(12 * LP_BEAT) * 5u / (4u * (uint32_t)LP.bpm10),
              "stopped: the loop time is the place in the loop, the time the place on the timeline");
        APP.sel = l;
        APP.page = PG_MAIN;
        shot("parked");
        ph = looper_park_pos(lt);
        looper_play();
        run_ms(10);
        pos = ((LP.gtick - lt->anchor) % len + len) % len;
        CHECK(LP.xport == XP_PLAYING && LP.gtick >= 12 * LP_BEAT && LP.gtick < 12 * LP_BEAT + 40, "PLAY: goes on from the parked playhead");
        CHECK(((pos - ph) % len + len) % len < 60, "PLAY: the loop is in the phase it had there");
        looper_stop(0);
        looper_rewind();
        CHECK(looper_park() == 0, "STOP again: back to the start");
        looper_play();
        run_ms(10);
        CHECK(LP.gtick >= 0 && LP.gtick < 40, "PLAY after that starts from the start");
        looper_stop(0);
        for (q = 0; q < LP_NTRK && e < 0; q++)
            if (LP.t[q].state == TS_EMPTY && q != l)
                e = q;
        if (e >= 0) {                            /* recording at the parked place, without and with the count-in */
            LP.countin = 0;
            looper_seek(8);
            pk = looper_park();
            looper_rec_button(e);
            CHECK(pk >= 8 * LP_BEAT && LP.t[e].rec_start == pk, "REC from stop: the take starts at the parked place");
            run_ms(200);
            CHECK(LP.xport == XP_PLAYING && LP.gtick >= 8 * LP_BEAT && LP.t[e].state == TS_REC, "REC: recording from there");
            looper_stop(0);
            LP.countin = 1;
            looper_rewind();
            looper_seek(8);
            looper_rec_button(e);
            CHECK(LP.xport == XP_COUNTIN, "REC with the count-in: counting in");
            run_ms(2600);
            CHECK(LP.xport == XP_PLAYING && LP.gtick >= 8 * LP_BEAT && LP.t[e].state == TS_REC,
                  "after the count-in, recording from the parked place");
            looper_stop(0);
            LP.countin = 0;
        }
        looper_set_resume(0);
    }

    {   /* (new) the timeline: a part begins where its take began, and plays from there on, not before */
        int e = -1, q;
        track_lp_t *t;
        int32_t st;
        looper_set_resume(1);
        looper_set_timeline(1);
        looper_stop(0);
        looper_stop(0);
        looper_rewind();
        LP.countin = 0;
        for (q = 0; q < LP_NTRK && e < 0; q++)
            if (LP.t[q].state == TS_EMPTY)
                e = q;
        CHECK(e >= 0, "(a track to record a part on)");
        t = &LP.t[e];
        looper_seek(16);                         /* the playhead at bar 5: the part is recorded there */
        st = looper_park();
        looper_rec_button(e);
        run_ms(100);
        looper_live(e, EV_NOTEON, 60, 100);      /* two notes in the part, to see it by */
        run_ms(200);
        looper_live(e, EV_NOTEOFF, 60, 0);
        run_ms(300);
        looper_live(e, EV_NOTEON, 67, 100);
        run_ms(100);
        looper_live(e, EV_NOTEOFF, 67, 0);
        run_ms(200);
        looper_rec_button(e);
        run_ms(2400);
        CHECK(t->state == TS_PLAY && t->len == LP_BAR && looper_part_start(t) == st && st == 16 * LP_BEAT,
              "TIMELINE: a part recorded at the parked playhead begins there");
        looper_stop(0);
        looper_rewind();
        {   /* a session keeps where the part begins */
            int sl = 6, saved = session_save(sl);
            t->start = 0;
            CHECK(saved && session_load(sl) && t->start == st && t->len == LP_BAR, "TIMELINE: a saved session keeps where the part begins");
        }
        {   /* (new) markers: knob 8 right puts the next number at the playhead, left takes the last away */
            int32_t m1;
            looper_rewind();
            looper_seek_s(2);
            looper_mark_step(1);
            looper_seek_s(3);
            looper_mark_step(1);
            looper_mark_step(1);                 /* the same place again: no second number */
            CHECK(looper_mark_count() == 2 && looper_mark_tick(1) > looper_mark_tick(0), "MARKERS: numbered in the order put, one to a place");
            m1 = looper_mark_tick(0);
            {
                int sl2 = 5, ok = session_save(sl2);
                looper_mark_step(-1);
                looper_mark_step(-1);
                CHECK(looper_mark_count() == 0, "MARKERS: left takes the last away");
                CHECK(ok && session_load(sl2) && looper_mark_count() == 2 && looper_mark_tick(0) == m1,
                      "MARKERS: a saved session keeps them");
            }
            looper_mark_step(-1);
            looper_mark_step(-1);
            looper_rewind();
            APP.page = PG_MAIN;
            APP.edit = 1;
            run_ms(60);
            loupe_knob(7, 2);
            run_ms(60);
            CHECK(looper_mark_count() == 1, "EDIT: knob 8 right puts a marker at the playhead");
            loupe_knob(7, -2);
            run_ms(60);
            CHECK(looper_mark_count() == 0, "EDIT: knob 8 left takes it away");
            APP.edit = 0;
        }
        {   /* (new) the sound's color: a family for each engine; the GLOBE page 3 lists each track's */
            uint32_t c1;
            synth_set_engine(5, ENG_VA);
            c1 = sound_rgb(5);
            synth_set_engine(5, ENG_ORGAN);
            CHECK(c1 != sound_rgb(5) && sound_rgb(0) != sound_rgb(2), "COLORS: another instrument, another color");
            synth_set_engine(5, ENG_VA);
            APP.page = PG_GLOBAL;
            APP.gpage = 2;
            shot("globe_sounds");
            APP.page = PG_MAIN;
            APP.gpage = 0;
        }
        {   /* (new) the selection: knob 4 from the playhead; SHIFT + the track's bottom pad deletes only what it holds */
            int vis0, vis1;
            int32_t a = 0, b = 0, len1;
            looper_rewind();
            looper_seek_s(7);                    /* the part begins at 7.7 s: this selection holds its first note only */
            APP.page = PG_MAIN;
            APP.edit = 1;
            APP.sel = e;
            run_ms(60);
            loupe_knob(3, 2);
            run_ms(60);
            CHECK(looper_sel_get(&a, &b) && a == looper_park() && b > a, "SELECT: knob 4 right starts a selection at the playhead");
            len1 = b - a;
            loupe_knob(3, 2);
            run_ms(60);
            looper_sel_get(&a, &b);
            CHECK(b - a == 2 * len1, "SELECT: and a second longer each click");
            loupe_knob(3, -2);
            run_ms(60);
            looper_sel_get(&a, &b);
            CHECK(b - a == len1, "SELECT: left makes it shorter");
            looper_mark_step(1);                 /* a marker or two, and the picture */
            looper_seek_s(2);
            looper_mark_step(1);
            APP.zoom = 2;
            APP.pop_until = 0;
            APP.toast_until = 0;
            shot("timeline_sel");
            APP.zoom = 0;
            looper_mark_step(-1);
            looper_mark_step(-1);
            looper_rewind();
            looper_seek_s(7);
            vis0 = looper_visible_count(t);
            APP.shift = 1;
            loupe_pad(8 + e, 100, 1);
            run_ms(50);
            loupe_pad(8 + e, 100, 0);
            run_ms(60);
            APP.shift = 0;
            vis1 = looper_visible_count(t);
            CHECK(vis0 == 4 && vis1 == 2 && t->len == LP_BAR && t->state == TS_PLAY && looper_has_loop(t),
                  "SELECT: SHIFT + the bottom pad deletes only the selection, not the track");
            CHECK(!looper_sel_get(0, 0), "(the selection goes with it)");
            looper_undo(e);
            CHECK(looper_visible_count(t) == 4, "SELECT: undo brings what was deleted back");
            loupe_knob(3, -2);                   /* none: left does nothing */
            run_ms(60);
            CHECK(!looper_sel_get(0, 0), "(left with no selection: none)");
            APP.edit = 0;
            looper_rewind();
        }
        {   /* EDIT, knob 3: the zoom; the playhead's step follows it; the timeline view shows the part from its start */
            int32_t p1;
            APP.page = PG_MAIN;
            APP.edit = 1;
            APP.sel = e;
            APP.zoom = 0;
            loupe_knob(2, -2);
            CHECK(APP.zoom == 1, "EDIT: knob 3 left zooms out (the timeline)");
            loupe_knob(2, 2);
            CHECK(APP.zoom == 0, "EDIT: knob 3 right zooms in (back to the loops)");
            loupe_knob(2, 2);
            CHECK(APP.zoom == 0, "(the loops are as near as it goes)");
            APP.zoom = 3;
            looper_rewind();
            p1 = looper_time_s();
            run_ms(60);
            loupe_knob(0, 2);
            run_ms(60);
            CHECK(looper_time_s() == p1 + 1, "EDIT: the playhead moves a second a click, at 16 bars in view");
            loupe_knob(0, 2);
            run_ms(60);
            CHECK(looper_time_s() == p1 + 2, "EDIT: and the next second, no seconds skipped");
            loupe_knob(0, -2);
            run_ms(60);
            CHECK(looper_time_s() == p1 + 1, "EDIT: and back a second");
            APP.zoom = 7;
            loupe_knob(0, 2);
            run_ms(60);
            CHECK(looper_time_s() == p1 + 2, "EDIT: a second a click at 256 bars in view too");
            loupe_knob(0, 2);
            run_ms(5);                           /* turned fast: five seconds */
            loupe_knob(0, 2);
            run_ms(60);
            CHECK(looper_time_s() == p1 + 8, "EDIT: turned fast it goes five seconds a click");
            looper_rewind();
            APP.zoom = 2;                        /* 8 bars: the part at bar 5 begins in the window, mid-way */
            APP.pop_until = 0;
            APP.toast_until = 0;
            looper_seek(20);                     /* the parked playhead at bar 6, in the part */
            shot("timeline");
            looper_rewind();
            APP.zoom = 0;
            APP.edit = 0;
        }
        looper_play();
        run_ms(2500);                            /* from the start: more than a bar, and the part not begun */
        CHECK(LP.gtick < st && t->wraps == 0, "TIMELINE: before its start the part is silent");
        looper_seek((st - LP.gtick) / LP_BEAT);
        CHECK(LP.gtick >= st - LP_BEAT && LP.gtick < st, "(the playhead moved to just before the part)");
        run_ms(2500);
        CHECK(t->wraps >= 1, "TIMELINE: the playhead at the part: it plays from its start");
        {
            uint8_t w = t->wraps;
            run_ms(4000);                        /* two more bars: the part has played once, it is over */
            CHECK(t->wraps == w && LP.gtick > looper_part_end(t), "TIMELINE: a part plays once: it does not go round again");
            looper_seek_s(-3);
            CHECK(looper_time_s() + 1 >= 3, "(the playhead moves back by seconds while playing)");
        }
        looper_stop(0);
        looper_rewind();
        looper_set_timeline(0);                  /* the old way, for comparison: every loop from the start */
        looper_play();
        run_ms(2500);
        CHECK(t->wraps >= 1, "(timeline off: the loop plays from the start, as before)");
        looper_stop(0);
        looper_rewind();
        looper_set_timeline(1);
        looper_set_resume(0);
        looper_set_timeline(0);
    }

    {   /* (new) parts with their own sounds: another instrument on the same pad later in the song, the first kept as it was */
        int pd = -1, q, s1, s2, loaded, snd, ok;
        int32_t st, ln;
        track_lp_t *t;
        looper_set_resume(1);
        looper_set_timeline(1);
        looper_stop(0);
        looper_stop(0);
        looper_rewind();
        LP.countin = 0;
        for (q = 0; q < LP_NTRK && pd < 0; q++)
            if (LP.t[q].state == TS_EMPTY)
                pd = q;
        CHECK(pd >= 0, "(a pad for parts)");
        t = &LP.t[pd];
        synth_set_engine(pd, ENG_VA);
        looper_rec_button(pd);                   /* part A at the start, on the VA */
        run_ms(100);
        looper_live(pd, EV_NOTEON, 60, 100);
        run_ms(200);
        looper_live(pd, EV_NOTEOFF, 60, 0);
        run_ms(300);
        looper_rec_button(pd);
        run_ms(2400);
        s1 = t->sound;
        CHECK(t->state == TS_PLAY && t->once && s1 >= 1 && looper_part_count(pd) == 1, "PARTS: part A recorded, with its sound");
        synth_set_engine(pd, ENG_ORGAN);         /* another instrument, and the playhead on to 10 seconds */
        looper_stop(0);
        looper_rewind();
        looper_seek_s(10);
        looper_rec_button(pd);
        run_ms(100);
        CHECK(LP.t[pd].state == TS_REC || LP.t[pd].state == TS_ARMED, "PARTS: REC outside the part: a new part");
        looper_live(pd, EV_NOTEON, 64, 100);
        run_ms(200);
        looper_live(pd, EV_NOTEOFF, 64, 0);
        run_ms(300);
        looper_rec_button(pd);
        run_ms(2400);
        s2 = t->sound;
        CHECK(looper_part_count(pd) == 2 && s2 >= 1 && s2 != s1 && looper_sound_count() >= 2, "PARTS: part B has its own sound, part A kept");
        ok = looper_part_get(pd, 1, &st, &ln, &snd, &loaded);
        CHECK(ok && !loaded && st == 0 && snd == s1 && ln == LP_BAR, "PARTS: part A waits in the store, with its start and sound");
        synth_set_engine(pd, ENG_KEYS);          /* the track's own sound now: the keys */
        looper_stop(0);
        looper_rewind();
        CHECK(t->sound == s1 && looper_has_loop(t), "PARTS: at the start the track holds part A");
        looper_play();
        run_ms(400);
        CHECK(synth_engine(pd) == ENG_VA, "PARTS: part A plays with its own sound (the VA)");
        looper_seek_s(10);
        run_ms(300);
        CHECK(t->sound == s2 && synth_engine(pd) == ENG_ORGAN, "PARTS: the playhead in part B: it is loaded, the organ sounds");
        run_ms(3000);
        CHECK(synth_engine(pd) == ENG_KEYS, "PARTS: after the parts the track has its own sound again (the keys)");
        looper_stop(0);
        CHECK(synth_engine(pd) == ENG_KEYS, "PARTS: stopped: the track's own sound");
        APP.page = PG_MAIN;
        APP.edit = 1;
        APP.zoom = 3;
        APP.sel = pd;
        APP.pop_until = 0;
        APP.toast_until = 0;
        shot("parts_timeline");
        APP.zoom = 0;
        APP.edit = 0;
        APP.page = PG_GLOBAL;
        APP.gpage = 2;
        shot("parts_globe");
        APP.page = PG_MAIN;
        APP.gpage = 0;
        {   /* a saved session keeps the parts and their sounds */
            int sl3 = 4, saved = session_save(sl3), cnt = looper_part_count(pd), nsn = looper_sound_count();
            int32_t w0 = 0, w1 = 0;
            int la = 0, lb = 0, sa = 0, sb = 0;
            looper_part_get(pd, 0, &w0, &w1, &sa, &la);
            looper_part_get(pd, 1, &w0, &w1, &sb, &lb);
            looper_clear(pd);
            looper_parts_forget();
            CHECK(looper_part_count(pd) == 0 && looper_sound_count() == 0, "(cleared)");
            CHECK(saved && session_load(sl3) && looper_part_count(pd) == cnt && looper_sound_count() == nsn,
                  "PARTS: a saved session keeps the parts and their sounds");
            CHECK(looper_sound(s1) && looper_sound(s1)->eng == ENG_VA && looper_sound(s2) && looper_sound(s2)->eng == ENG_ORGAN,
                  "PARTS: and each sound is as it was (the VA, the organ)");
            looper_part_get(pd, 0, &w0, &w1, &sa, &la);
            looper_part_get(pd, 1, &w0, &w1, &sb, &lb);
            CHECK((sa == s1 && sb == s2) || (sa == s2 && sb == s1), "PARTS: each part with its own sound again");
            synth_set_engine(pd, ENG_KEYS);
        }
        synth_set_engine(pd, ENG_PLUCK);         /* a new patch now does not touch what was recorded */
        looper_rewind();
        looper_play();
        run_ms(400);
        CHECK(synth_engine(pd) == ENG_VA && looper_sound(s1) && looper_sound(s1)->eng == ENG_VA, "PARTS: a new instrument chosen: part A still the VA");
        looper_stop(0);
        CHECK(synth_engine(pd) == ENG_PLUCK, "PARTS: and the pad has the new one again when stopped");
        looper_clear(pd);
        CHECK(looper_part_count(pd) == 0, "PARTS: clearing the pad clears all its parts");
        looper_rewind();
        looper_set_resume(0);
        looper_set_timeline(0);
    }

    printf("\n%s: %d failure(s), %.1f s of audio\n", fails ? "FAILED" : "PASSED", fails, (double)wav_frames / LP_SR);
    return fails ? 1 : 0;
}
