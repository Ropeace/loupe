/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the looper engine (see looper.h for the model). Audio context only, except the queries. */
#include "looper.h"

looper_t LP LP_BIG;

const uint16_t QG_TICKS[QG_COUNT] = {240, 120, 60, 160, 80};
const char *const QG_NAME[QG_COUNT] = {"1/8", "1/16", "1/32", "1/8T", "1/16T"};

#define OPEN 0x7fffffff
#define LATE_GRACE 60            /* a press up to 1/32 note after a boundary still counts as on it */
#define PREROLL (LP_BEAT / 2)    /* notes up to half a beat before a take starts land on its first tick */
#define THIN 12                  /* automation: a move this close (ticks, ~12 ms) after the lane's last takes its place */
#define TOUCH_GAP (LP_BEAT / 2)  /* moves further apart than this are separate touches (each replaces its stretch) */
#define LANE_BYTES ((LN_COUNT + 7) / 8)

static uint32_t tick_inc;        /* ticks a block, Q16 */
static int32_t marks[LP_MARKS];  /* (new) the markers on the timeline (ticks), in the order they were put */
static uint8_t nmarks;
static uint8_t sel_on;           /* (new) the selection (ticks), from the playhead */
static int32_t sel_a, sel_b;
static uint8_t ab_state;         /* (new) the A-B loop: 0 off, 1 A set, 2 on */
static int32_t ab_a, ab_b;       /* its points, ticks (whole beats) */
static uint32_t ab_a_s, ab_b_s;  /* and the time at each, seconds, for the screen */
static int32_t park;             /* (new) where the playhead stands while stopped: STOP leaves it there, PLAY goes on from it */
static uint8_t timeline_on = 1;  /* (new) parts begin where they were recorded */
static uint8_t resume_on = 1;    /* (new) 0: STOP rewinds to the start, as before (the tests use it) */
static int32_t count_jump;       /* (new) a count-in before a take that starts at the parked place: the jump at its end */
static int16_t hdelta[LP_NTRK][128];   /* quantize shift of each held note's note-on (for its note-off) */
static uint8_t fresh_until[LP_NTRK];   /* cycle at which fresh_pass stops mattering */
static uint8_t cursor_dirty[LP_NTRK];
static uint16_t ridx[LP_MAXEV];        /* scratch: raw-order index list (rebuild) */
static uint8_t hpass[LP_NTRK][128];    /* the pass of each held note's note-on (its note-off goes in it) */
static uint8_t pmap[LP_NTRK][128];     /* transposed playback: a stored note's note sounding + 1 (its note-off goes there) */
static uint8_t lmap[LP_NTRK][128];     /* transposed recording: a played note's stored note + 1 */
static int32_t clk_est;                /* following: blocks a clock, Q8, smoothed (0: no interval yet) */
static int32_t clk_n;                  /* following: clocks since the start (the loops are at clk_n x 20 ticks) */
static uint32_t clk_frac;              /* master, stopped: toward the next clock, ticks Q16 */
static uint8_t clk_start;              /* master: Start and the clock at tick 0 go out with the next block */

static void scene_changes(int32_t g0, int32_t g1, int32_t *from);
static void switch_now(int i);
static void clip_switch(int i, int s, int32_t anchor, int32_t at);
static void song_start(void);
static void song_schedule(void);
static void song_tick(int32_t g1);

/* the undo history: hist[0 .. hn) can be undone (the newest last), hist[hn .. hn + hr) redone */
static struct { uint8_t trk, pass; } hist[LP_UNDO_STEPS];
static uint8_t hn, hr;

/* ------------------------------------------------------------------ helpers --- */
static int32_t floordiv(int32_t a, int32_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
static int32_t modp(int32_t a, int32_t b) { int32_t r = a % b; return r < 0 ? r + b : r; }

static int32_t quantum(void)
{
    return LP.close_q == CQ_BEAT ? LP_BEAT : LP.close_q == CQ_HALF ? LP_BAR / 2 : LP_BAR;
}

static int32_t tpos(const track_lp_t *t, int32_t g) { return modp(g - t->anchor, t->len); }
/* (new) the tick a part begins at */
static int32_t pstart(const track_lp_t *t) { return timeline_on && t->start > t->anchor ? t->start : t->anchor; }
/* (new) the tick a part ends at: a timeline part plays once, a loop goes on */
static int32_t pend(const track_lp_t *t) { return timeline_on && t->once ? t->start + t->len : 0x7fffffff; }

static inline int vis(const track_lp_t *t, const lev_t *e)
{
    return e->born <= t->cur_pass && (!e->dead || e->dead > t->cur_pass);
}

static void set_bit(uint8_t *b, int n, int on)
{
    if (on)
        b[n >> 3] |= (uint8_t)(1u << (n & 7));
    else
        b[n >> 3] &= (uint8_t)~(1u << (n & 7));
}
static int get_bit(const uint8_t *b, int n) { return (b[n >> 3] >> (n & 7)) & 1; }

/* ------------------------------------------------------------- automation --- */
static int lane_of(const lev_t *e)
{
    switch (e->kind) {
    case EV_PARAM: return e->d1;
    case EV_BEND: return LN_BEND;
    case EV_MOD: return LN_MOD;
    case EV_PRESS: return LN_PRESS;
    default: return -1;
    }
}
static int lane_val(const lev_t *e)
{
    return e->kind == EV_PARAM ? e->d2 : e->kind == EV_BEND ? e->d1 | e->d2 << 7 : e->d1;
}
static void out_lane(int i, int lane, int v)
{
    if (lane < 256)
        out_param(i, lane, v);
    else if (lane == LN_BEND)
        out_bend(i, v);
    else if (lane == LN_MOD)
        out_mod(i, v);
    else
        out_press(i, v);
}

static void lanes_present(const track_lp_t *t, uint8_t *bits)
{
    uint16_t k;
    lp_memset(bits, 0, LANE_BYTES);
    for (k = 0; k < t->nev; k++) {
        const lev_t *e = &t->ev[k];
        int ln = lane_of(e);
        if (ln >= 0 && vis(t, e))
            set_bit(bits, ln, 1);
    }
}

/* every lane to its value at position pos (the next to play): its last move before pos, else its first */
static int16_t cval[LN_COUNT];
static uint8_t cset[LN_COUNT];
static void chase(int i, int32_t pos)
{
    track_lp_t *t = &LP.t[i];
    uint16_t k;
    int ln;
    if (!t->len || t->muted)
        return;
    lp_memset(cset, 0, sizeof cset);
    for (k = 0; k < t->nev; k++) {                  /* in etick order */
        const lev_t *e = &t->ev[k];
        if ((ln = lane_of(e)) < 0 || !vis(t, e))
            continue;
        if (e->etick < pos || !cset[ln]) {
            cval[ln] = (int16_t)lane_val(e);
            cset[ln] = 1;
        }
    }
    for (ln = 0; ln < LN_COUNT; ln++)
        if (cset[ln])
            out_lane(i, ln, cval[ln]);
}

/* the lanes that were in `before` and no visible pass has now: back to where they were before any move */
static void restore_gone(int i, const uint8_t *before)
{
    track_lp_t *t = &LP.t[i];
    uint8_t now[LANE_BYTES];
    int ln;
    lanes_present(t, now);
    for (ln = 0; ln < LN_COUNT; ln++) {
        if (!get_bit(before, ln) || get_bit(now, ln))
            continue;
        if (ln >= 256)
            out_lane(i, ln, ln == LN_BEND ? 8192 : 0);
        else if (get_bit(t->has_base, ln))
            out_param(i, ln, t->base[ln]);
    }
}

static int32_t play_pos(const track_lp_t *t)
{
    return LP.xport == XP_PLAYING && t->len && LP.gtick >= pstart(t) ? tpos(t, LP.gtick) : 0;
}

static uint16_t lower_bound(const track_lp_t *t, int32_t etick)
{
    uint16_t lo = 0, hi = t->nev;
    while (lo < hi) {
        uint16_t mid = (uint16_t)((lo + hi) >> 1);
        if (t->ev[mid].etick < etick)
            lo = (uint16_t)(mid + 1);
        else
            hi = mid;
    }
    return lo;
}

static uint16_t upper_bound(const track_lp_t *t, int32_t etick)
{
    uint16_t lo = 0, hi = t->nev;
    while (lo < hi) {
        uint16_t mid = (uint16_t)((lo + hi) >> 1);
        if (t->ev[mid].etick <= etick)
            lo = (uint16_t)(mid + 1);
        else
            hi = mid;
    }
    return lo;
}

/* where a note plays: quantized (to the grid, by the strength), then swung: a note on an off-beat of the grid
 * (1/16 without quantize) moves late by up to a third of the grid (a triplet feel at 127) */
static int32_t qdelta(const track_lp_t *t, int32_t tick)
{
    int32_t g = t->q_on ? QG_TICKS[t->q_grid] : 120, n, d = 0, at;
    if (t->q_on) {
        n = (tick + g / 2) / g * g;
        d = (n - tick) * t->q_str / 100;
    }
    if (t->swing) {
        at = tick + d;
        n = (at + g / 2) / g;                      /* the nearest grid line */
        if ((n & 1) && (at - n * g < g / 4) && (n * g - at < g / 4))
            d += t->swing * g / (3 * 127);
    }
    return d;
}

/* ------------------------------------------------------------- history --- */
static void hist_drop_track(int i)
{
    uint8_t r, w = 0, nu = 0;
    for (r = 0; r < hn + hr; r++) {
        if (hist[r].trk == i)
            continue;
        if (r < hn)
            nu++;
        hist[w++] = hist[r];
    }
    hr = (uint8_t)(w - nu);
    hn = nu;
}

/* forget what redo could bring back on track i: the events born after cur_pass, the deaths after it, the length
 * edits after it */
static void purge(int i)
{
    track_lp_t *t = &LP.t[i];
    uint16_t r, w = 0;
    while (t->nlenh && t->lenh[t->nlenh - 1].pass > t->cur_pass)
        t->nlenh--;
    for (r = 0; r < t->nev; r++) {
        lev_t e = t->ev[r];
        if (e.born > t->cur_pass)
            continue;
        if (e.dead > t->cur_pass)
            e.dead = 0;
        t->ev[w++] = e;
    }
    t->nev = w;
    t->max_pass = t->cur_pass;
    cursor_dirty[i] = 1;
}

/* a new step: the redo steps go (and what they would have brought back); past 32 the oldest can't be undone */
static void hist_push(int i, int pass)
{
    uint8_t k;
    for (k = hn; k < hn + hr; k++)
        if (hist[k].trk != i)
            purge(hist[k].trk);
    hr = 0;
    if (hn == LP_UNDO_STEPS) {
        lp_memcpy(&hist[0], &hist[1], sizeof hist - sizeof hist[0]);
        hn--;
    }
    hist[hn].trk = (uint8_t)i;
    hist[hn].pass = (uint8_t)pass;
    hn++;
}

static void reset_track(int i)
{
    track_lp_t *t = &LP.t[i];
    uint8_t q_on = t->q_on, q_grid = t->q_grid, q_str = t->q_str, replace = t->replace, muted = t->muted;
    uint8_t swing = t->swing;
    /* everything but the events (the scenes' kept clips are at the array's top; nev 0 empties the loop) */
    lp_memset(&t->nev, 0, (uint32_t)(sizeof *t - (uint32_t)((char *)&t->nev - (char *)t)));
    t->swing = swing;
    t->q_on = q_on;
    t->q_grid = q_grid;
    t->q_str = q_str;
    t->replace = replace;
    t->muted = muted;
    t->close_at = OPEN;
    fresh_until[i] = 0;
    cursor_dirty[i] = 1;
    hist_drop_track(i);                              /* its passes are gone: so are their steps */
}

/* ------------------------------------------------------------------ passes --- */
/* a new pass (and undo step) on track i: the redo history goes; when the pass numbers run out the visible passes
 * become one (pass 1: their steps go). cont: another cycle of the overdub session (its first pass stays fresh) */
static void begin_pass(int i, int cont)
{
    track_lp_t *t = &LP.t[i];
    uint16_t r, w = 0;
    purge(i);
    if (t->cur_pass >= 250) {
        for (r = 0; r < t->nev; r++) {
            lev_t e = t->ev[r];
            if (e.dead)
                continue;
            e.born = 1;
            t->ev[w++] = e;
        }
        t->nev = w;
        t->cur_pass = 1;
        t->nlenh = 0;
        t->sess_pass = 2;
        lp_memset(hpass[i], 1, sizeof hpass[i]);
        hist_drop_track(i);
        cont = 0;
    }
    t->cur_pass++;
    t->max_pass = t->cur_pass;
    t->rec_pass = t->cur_pass;
    if (!cont)
        t->fresh_pass = t->cur_pass;
    fresh_until[i] = 0;
    for (r = 0; r < LN_COUNT; r++)
        t->touch_tick[r] = -1;
    cursor_dirty[i] = 1;
    hist_push(i, t->cur_pass);
}

/* overdubbing: this cycle's pass, begun at its first change (or at once in replace mode, which erases as it goes) */
static void need_pass(int i)
{
    track_lp_t *t = &LP.t[i];
    if (!t->pend)
        return;
    t->pend = 0;
    begin_pass(i, t->cur_pass >= t->sess_pass);
}

static void start_overdub(int i)
{
    track_lp_t *t = &LP.t[i];
    t->od = 1;
    t->sess_pass = (uint8_t)(t->cur_pass + 1);
    t->pend = 1;
    if (t->replace)
        need_pass(i);
}

/* quantize: recompute every event's etick from its played tick, then sort by etick (stable) */
static void rebuild(track_lp_t *t)
{
    int16_t last[128];
    uint16_t i, j, n = t->nev;
    for (i = 0; i < n; i++)
        ridx[i] = i;
    for (i = 1; i < n; i++) {                       /* raw order (the array is nearly in it already) */
        uint16_t v = ridx[i];
        j = i;
        while (j > 0 && t->ev[ridx[j - 1]].tick > t->ev[v].tick) {
            ridx[j] = ridx[j - 1];
            j--;
        }
        ridx[j] = v;
    }
    lp_memset(last, 0, sizeof last);
    for (i = 0; i < n; i++) {                       /* seed: a note-off before its note-on wraps from the end */
        lev_t *e = &t->ev[ridx[i]];
        if (e->kind == EV_NOTEON)
            last[e->d1 & 127] = (int16_t)qdelta(t, e->tick);
    }
    for (i = 0; i < n; i++) {
        lev_t *e = &t->ev[ridx[i]];
        int32_t d = 0;
        if (e->kind == EV_NOTEON) {
            d = qdelta(t, e->tick);
            last[e->d1 & 127] = (int16_t)d;
        } else if (e->kind == EV_NOTEOFF) {
            d = last[e->d1 & 127];
        }
        e->etick = (uint16_t)modp(e->tick + d, t->len);
    }
    for (i = 1; i < n; i++) {                       /* by etick, stable */
        lev_t v = t->ev[i];
        j = i;
        while (j > 0 && t->ev[j - 1].etick > v.etick) {
            t->ev[j] = t->ev[j - 1];
            j--;
        }
        t->ev[j] = v;
    }
}

/* ------------------------------------------------------------------- parts --- */
/* (22 Dec) A track keeps the part it plays and records on in its event array, as ever; the parts it has besides wait in a
 * store shared by all tracks (5 bytes an event) with their start, length and sound. The playhead entering a waiting
 * part swaps it in (the loaded one goes to the store); a part brings its sound, kept in a table of the song's sounds,
 * and when no part is on the track it has its own sound again. */
static lpart_t pt[LP_NTRK][LP_PARTS];
static uint16_t st_n;                                  /* events the store holds */
static uint16_t st_tick[LP_STORE];                     /* (RAM, not the pool: the build keeps 8 KiB of the pool free) */
static uint8_t st_kind[LP_STORE], st_d1[LP_STORE], st_d2[LP_STORE];
static snd_t snds[LP_SOUNDS];
static uint8_t nsnd;
static snd_t live[LP_NTRK];                            /* a track's own sound, kept while a part's is on it */
static uint8_t pad_cur[LP_NTRK];                       /* the sound it has now: 0 its own, else a part's (index + 1) */
static uint8_t parts_full_flag;
static int32_t head_tick(void);
static int32_t start_tick(void);

static int part_window(const track_lp_t *t, int32_t *a, int32_t *b)   /* the loaded part, when it is one of the timeline */
{
    if (!timeline_on || !t->once || !looper_has_loop(t))
        return 0;
    *a = t->start;
    *b = t->start + t->len;
    return 1;
}

static int snd_same(const snd_t *a, const snd_t *b)
{
    const uint8_t *p = (const uint8_t *)a, *q = (const uint8_t *)b;
    uint32_t k;
    for (k = 0; k < sizeof *a; k++)
        if (p[k] != q[k])
            return 0;
    return 1;
}

static int snd_add(const snd_t *s)                     /* its place + 1, 0: the table is full */
{
    int k;
    for (k = 0; k < nsnd; k++)
        if (snd_same(&snds[k], s))
            return k + 1;
    if (nsnd >= LP_SOUNDS)
        return 0;
    snds[nsnd] = *s;
    return ++nsnd;
}

static void sound_enter(int i, int s)                  /* the track sounds as part sound s (1..) */
{
    if (s < 1 || s > nsnd || pad_cur[i] == s)
        return;
    if (pad_cur[i])
        out_snap(i, &snds[pad_cur[i] - 1]);            /* what was tweaked on that part's sound stays with it */
    else
        out_snap(i, &live[i]);
    out_unsnap(i, &snds[s - 1]);
    pad_cur[i] = (uint8_t)s;
}

static void sound_leave(int i)                         /* the track's own sound again */
{
    if (!pad_cur[i])
        return;
    out_snap(i, &snds[pad_cur[i] - 1]);
    out_unsnap(i, &live[i]);
    pad_cur[i] = 0;
}

static void store_remove(int i, int j)                 /* a waiting part goes: the store closes over it */
{
    lpart_t p = pt[i][j];
    uint16_t k;
    int ti, tj;
    for (k = p.off; (uint32_t)k + p.n < st_n; k++) {
        st_tick[k] = st_tick[k + p.n];
        st_kind[k] = st_kind[k + p.n];
        st_d1[k] = st_d1[k + p.n];
        st_d2[k] = st_d2[k + p.n];
    }
    st_n = (uint16_t)(st_n - p.n);
    for (ti = 0; ti < LP_NTRK; ti++)
        for (tj = 0; tj < LP_PARTS; tj++)
            if (pt[ti][tj].used && pt[ti][tj].off > p.off)
                pt[ti][tj].off = (uint16_t)(pt[ti][tj].off - p.n);
    pt[i][j].used = 0;
}

static void parts_free_all(int i)
{
    int j;
    for (j = 0; j < LP_PARTS; j++)
        if (pt[i][j].used)
            store_remove(i, j);
}

/* the loaded part to the store, the track empty (1; 0: no room, or it is not a part of the timeline) */
static int part_out(int i)
{
    track_lp_t *t = &LP.t[i];
    int j;
    uint16_t n = 0, r;
    int8_t tr = t->transpose;
    if (!looper_has_loop(t))
        return 1;
    if (!timeline_on || !t->once)
        return 0;
    for (j = 0; j < LP_PARTS && pt[i][j].used; j++)
        ;
    if (j == LP_PARTS)
        return 0;
    for (r = 0; r < t->nev; r++)
        if (vis(t, &t->ev[r]))
            n++;
    if (n > LP_STORE - st_n)
        return 0;
    pt[i][j].start = t->start;
    pt[i][j].len = t->len;
    pt[i][j].off = st_n;
    pt[i][j].n = n;
    pt[i][j].sound = t->sound;
    pt[i][j].used = 1;
    for (r = 0; r < t->nev; r++) {
        const lev_t *e = &t->ev[r];
        if (!vis(t, e))
            continue;
        st_tick[st_n] = e->tick;
        st_kind[st_n] = e->kind;
        st_d1[st_n] = e->d1;
        st_d2[st_n] = e->d2;
        st_n++;
    }
    out_all_off(i);
    reset_track(i);                                  /* empty (its history ends: the part is as it sounds) */
    t->transpose = tr;
    return 1;
}

/* waiting part j is loaded (the loaded one must be empty) */
static int part_in(int i, int j)
{
    track_lp_t *t = &LP.t[i];
    lpart_t p = pt[i][j];
    uint16_t r;
    int8_t tr = t->transpose;
    if (looper_has_loop(t) || p.n > LP.sc[i].top)
        return 0;
    reset_track(i);
    t->transpose = tr;
    for (r = 0; r < p.n; r++) {
        lev_t *e = &t->ev[r];
        e->tick = e->etick = st_tick[p.off + r];
        e->kind = st_kind[p.off + r];
        e->d1 = st_d1[p.off + r];
        e->d2 = st_d2[p.off + r];
        e->born = 1;
        e->dead = 0;
        e->cyc = 0;
    }
    t->nev = p.n;
    t->len = p.len;
    t->start = p.start;
    t->once = 1;
    t->anchor = p.start;
    t->sound = p.sound;
    t->cur_pass = t->max_pass = t->rec_pass = 1;
    t->state = TS_PLAY;
    t->wraps = 0;
    fresh_until[i] = 0;
    rebuild(t);
    cursor_dirty[i] = 1;
    store_remove(i, j);
    return 1;
}

static int part_activate(int i, int j)                 /* the loaded part to the store, waiting part j in its place */
{
    if (!part_out(i)) {
        parts_full_flag = 1;
        return 0;
    }
    return part_in(i, j);
}

/* the part of track i that is on in [g0, g1) is the loaded one (a waiting part that is on is swapped in); its sound with
 * it (sound_too), or the track's own when none is on */
static void parts_sync(int i, int32_t g0, int32_t g1, int sound_too)
{
    track_lp_t *t = &LP.t[i];
    int32_t a, b;
    int j, best = -1, on;
    if (!timeline_on || t->state == TS_ARMED || t->state == TS_REC || t->od)
        return;
    on = part_window(t, &a, &b) && a < g1 && b > g0;
    if (!on) {
        for (j = 0; j < LP_PARTS; j++)
            if (pt[i][j].used && pt[i][j].start < g1 && pt[i][j].start + pt[i][j].len > g0 &&
                (best < 0 || pt[i][j].start < pt[i][best].start))
                best = j;
        if (best >= 0 && part_activate(i, best))
            on = 1;
    }
    if (!sound_too)
        return;
    if (on && t->sound)
        sound_enter(i, t->sound);
    else if (!on)
        sound_leave(i);
}

static void parts_at(int32_t T)                        /* the playhead at T: every track holds the part there */
{
    int i;
    for (i = 0; i < LP_NTRK; i++)
        parts_sync(i, T, T + 1, 0);
}

/* a REC press: at the playhead inside a part it goes on that part (with its sound); outside every part it is a new
 * part (the loaded one goes to the store), with the track's own sound. 0: no room for it */
static int parts_choose(int i)
{
    track_lp_t *t = &LP.t[i];
    int32_t T = LP.xport == XP_STOPPED || LP.gtick < 0 ? start_tick() : LP.gtick, a, b;
    int j;
    if (!timeline_on || t->state == TS_ARMED || t->state == TS_REC || t->od)
        return 1;
    if (looper_has_loop(t) && !t->once)
        return 1;                                      /* a loop from before the timeline: as ever */
    if (part_window(t, &a, &b) && T >= a && T < b) {
        sound_enter(i, t->sound);
        return 1;
    }
    for (j = 0; j < LP_PARTS; j++)
        if (pt[i][j].used && T >= pt[i][j].start && T < pt[i][j].start + pt[i][j].len) {
            if (!part_activate(i, j))
                return 0;
            sound_enter(i, t->sound);
            return 1;
        }
    if (looper_has_loop(t) && !part_out(i)) {
        parts_full_flag = 1;
        return 0;
    }
    sound_leave(i);                                    /* the new part has the track's own sound */
    return 1;
}

int looper_part_count(int trk)
{
    int j, n = looper_has_loop(&LP.t[trk]) ? 1 : 0;
    for (j = 0; j < LP_PARTS; j++)
        n += pt[trk][j].used;
    return n;
}

int looper_part_get(int trk, int k, int32_t *start, int32_t *len, int *sound, int *loaded)
{
    const track_lp_t *t = &LP.t[trk];
    int j;
    if (looper_has_loop(t)) {
        if (k == 0) {
            *start = t->once && timeline_on ? t->start : 0;
            *len = t->len;
            *sound = t->sound;
            *loaded = 1;
            return 1;
        }
        k--;
    }
    for (j = 0; j < LP_PARTS; j++)
        if (pt[trk][j].used && k-- == 0) {
            *start = pt[trk][j].start;
            *len = pt[trk][j].len;
            *sound = pt[trk][j].sound;
            *loaded = 0;
            return 1;
        }
    return 0;
}

int looper_part_wait_get(int trk, int k, int32_t *start, int *len, int *sound, int *n)
{
    int j, c = 0;
    for (j = 0; j < LP_PARTS; j++) {
        if (!pt[trk][j].used || c++ != k)
            continue;
        *start = pt[trk][j].start;
        *len = pt[trk][j].len;
        *sound = pt[trk][j].sound;
        *n = pt[trk][j].n;
        return 1;
    }
    return 0;
}

void looper_part_wait_ev(int trk, int k, int r, uint8_t *ev5)
{
    int j, c = 0, at;
    for (j = 0; j < LP_PARTS; j++) {
        if (!pt[trk][j].used || c++ != k)
            continue;
        at = pt[trk][j].off + r;
        ev5[0] = (uint8_t)(st_tick[at] & 255);
        ev5[1] = (uint8_t)(st_tick[at] >> 8);
        ev5[2] = st_kind[at];
        ev5[3] = st_d1[at];
        ev5[4] = st_d2[at];
        return;
    }
}

int looper_part_note(int trk, int k, int n, int32_t *tick, int *note)
{
    const track_lp_t *t = &LP.t[trk];
    int j, c = 0;
    uint16_t r;
    if (looper_has_loop(t)) {
        if (k == 0) {
            for (r = 0; r < t->nev; r++)
                if (vis(t, &t->ev[r]) && t->ev[r].kind == EV_NOTEON && c++ == n) {
                    *tick = t->ev[r].etick;
                    *note = t->ev[r].d1;
                    return 1;
                }
            return 0;
        }
        k--;
    }
    for (j = 0; j < LP_PARTS; j++)
        if (pt[trk][j].used && k-- == 0) {
            for (r = 0; r < pt[trk][j].n; r++)
                if (st_kind[pt[trk][j].off + r] == EV_NOTEON && c++ == n) {
                    *tick = st_tick[pt[trk][j].off + r];
                    *note = st_d1[pt[trk][j].off + r];
                    return 1;
                }
            return 0;
        }
    return 0;
}

int looper_sound_count(void) { return nsnd; }
const snd_t *looper_sound(int idx) { return idx >= 1 && idx <= nsnd ? &snds[idx - 1] : 0; }
int looper_parts_full(void)
{
    int f = parts_full_flag;
    parts_full_flag = 0;
    return f;
}

void looper_parts_leave(void)
{
    int i;
    for (i = 0; i < LP_NTRK; i++)
        sound_leave(i);
}

void looper_parts_forget(void)
{
    int i;
    for (i = 0; i < LP_NTRK; i++) {
        parts_free_all(i);
        pad_cur[i] = 0;
    }
    st_n = 0;
    nsnd = 0;
}

int looper_sound_load(int idx, const snd_t *s)
{
    if (idx < 1 || idx > LP_SOUNDS)
        return 0;
    snds[idx - 1] = *s;
    if (idx > nsnd)
        nsnd = (uint8_t)idx;
    return 1;
}

static int ld_j = -1, ld_trk, ld_left;                 /* the waiting part a session is loading */

int looper_part_wait_new(int trk, int32_t start, int len, int sound, int n)
{
    int j;
    if (trk < 0 || trk >= LP_NTRK || len <= 0 || len > LP_MAXLEN || n < 0 || n > LP_STORE - st_n)
        return 0;
    for (j = 0; j < LP_PARTS && pt[trk][j].used; j++)
        ;
    if (j == LP_PARTS)
        return 0;
    pt[trk][j].start = start;
    pt[trk][j].len = (uint16_t)len;
    pt[trk][j].sound = (uint8_t)sound;
    pt[trk][j].off = st_n;
    pt[trk][j].n = (uint16_t)n;
    pt[trk][j].used = 1;
    st_n = (uint16_t)(st_n + n);                     /* its events are put in the room it has now */
    ld_j = j;
    ld_trk = trk;
    ld_left = n;
    return 1;
}

int looper_part_wait_put(const uint8_t *ev5)
{
    int at;
    if (ld_j < 0 || ld_left <= 0)
        return 0;
    at = pt[ld_trk][ld_j].off + pt[ld_trk][ld_j].n - ld_left;
    st_tick[at] = (uint16_t)(ev5[0] | ev5[1] << 8);
    st_kind[at] = ev5[2];
    st_d1[at] = ev5[3];
    st_d2[at] = ev5[4];
    if (--ld_left == 0)
        ld_j = -1;
    return 1;
}

/* the first take closes: its length is known now */
static void finalize(int i)
{
    track_lp_t *t = &LP.t[i];
    uint16_t k;
    t->len = (uint16_t)(t->close_at - t->rec_start);
    t->anchor = t->close_at;                         /* position 0 = now (= rec_start + len, the same phase) */
    t->start = t->rec_start;                         /* (new) the part begins where the take began */
    if (timeline_on) {                               /* and plays once from there: it has just been heard */
        snd_t sn;
        t->once = 1;
        t->anchor = t->start;
        out_snap(i, &sn);                            /* its sound: the track's, now */
        t->sound = (uint8_t)snd_add(&sn);
    }
    for (k = 0; k < t->nev; k++) {
        lev_t *e = &t->ev[k];
        e->cyc = 0;
        if (e->tick >= t->len) {                     /* played after a late close: the next cycle's start, heard live */
            e->tick = (uint16_t)(e->tick - t->len);
            if (e->tick >= t->len)
                e->tick = (uint16_t)(t->len - 1);
            e->cyc = 1;
        }
    }
    rebuild(t);
    for (k = 0; k < t->nev; k++) {
        lev_t *e = &t->ev[k];
        if ((e->kind == EV_NOTEON || e->kind == EV_NOTEOFF) && e->tick > e->etick + t->len / 2)
            e->cyc = 1;                              /* quantized forward over the end: it would sound again now */
    }
    t->state = TS_PLAY;
    t->od = 0;
    t->close_at = OPEN;
    t->wraps = 1;
    fresh_until[i] = 3;
    t->cursor = 0;
    cursor_dirty[i] = 1;
    chase(i, 0);                                     /* the loop starts again from its first knob values */
}

/* ------------------------------------------------------------- recording --- */
static void rec_event(int i, int32_t p, int kind, int d1, int d2)
{
    track_lp_t *t = &LP.t[i];
    lev_t e;
    uint16_t at, k;
    if (t->nev >= LP.sc[i].top) {                    /* (the rest of the array keeps the other scenes' clips) */
        t->full = 1;
        return;
    }
    e.tick = (uint16_t)p;
    e.kind = (uint8_t)kind;
    e.d1 = (uint8_t)d1;
    e.d2 = (uint8_t)d2;
    e.born = kind == EV_NOTEOFF ? hpass[i][d1 & 127] : t->rec_pass;   /* a note-off goes with its note-on */
    e.dead = 0;
    e.cyc = 0;
    if (kind == EV_NOTEON)
        hpass[i][d1 & 127] = t->rec_pass;
    if (t->state == TS_REC || t->state == TS_ARMED) {   /* first take: in played order; quantized at the close */
        e.etick = e.tick;
        t->ev[t->nev++] = e;
        return;
    }
    {
        int32_t d = 0, diff;
        if (kind == EV_NOTEON) {
            d = qdelta(t, p);
            hdelta[i][d1 & 127] = (int16_t)d;
        } else if (kind == EV_NOTEOFF) {
            d = hdelta[i][d1 & 127];
        }
        e.etick = (uint16_t)modp(p + d, t->len);
        diff = (int32_t)e.etick - p;
        e.cyc = (uint8_t)(diff < -(int32_t)t->len / 2 ? t->wraps + 1 : t->wraps);
    }
    at = upper_bound(t, e.etick);
    for (k = t->nev; k > at; k--)
        t->ev[k] = t->ev[k - 1];
    t->ev[at] = e;
    t->nev++;
    cursor_dirty[i] = 1;
}

/* the position a live event records at, or -1 when the track isn't taking it */
static int32_t rec_pos(int i)
{
    track_lp_t *t = &LP.t[i];
    int32_t g = LP.gtick;
    if (LP.xport == XP_STOPPED)
        return -1;
    if (t->state == TS_ARMED)
        return t->rec_start - g <= PREROLL ? 0 : -1;
    if (t->state == TS_REC) {
        int32_t p = g - t->rec_start;
        return p < 0 ? 0 : p < LP_MAXLEN ? p : -1;
    }
    if (t->state == TS_PLAY && t->od) {
        if (g < t->anchor)
            return t->anchor - g <= PREROLL ? 0 : -1;
        if (g >= pend(t))                            /* (a part that has played: nothing to overdub) */
            return -1;
        return tpos(t, g);
    }
    return -1;
}

void looper_live(int i, int kind, int d1, int d2)
{
    track_lp_t *t = &LP.t[i];
    int32_t p = rec_pos(i);
    if (kind == EV_NOTEON) {                         /* stored at the pitch that plays back as it was heard */
        int n = lp_clamp(d1 - t->transpose, 0, 127);
        lmap[i][d1 & 127] = (uint8_t)(n + 1);
        d1 = n;
    } else if (kind == EV_NOTEOFF) {
        int n = lmap[i][d1 & 127] ? lmap[i][d1 & 127] - 1 : lp_clamp(d1 - t->transpose, 0, 127);
        lmap[i][d1 & 127] = 0;
        d1 = n;
    }
    if (kind == EV_NOTEOFF) {
        int held = get_bit(t->held, d1 & 127);
        if (!held)
            return;
        set_bit(t->held, d1 & 127, 0);
        if (p < 0) {                                  /* the take ended while the key was down: its note-off still goes in */
            if (!t->len || t->state != TS_PLAY || LP.xport == XP_STOPPED)
                return;
            p = tpos(t, LP.gtick);
        }
        rec_event(i, p, EV_NOTEOFF, d1, 0);
        return;
    }
    if (p < 0)
        return;
    if (t->state == TS_PLAY && t->od)
        need_pass(i);                                /* the cycle's first change begins its pass */
    if (kind == EV_NOTEON) {
        set_bit(t->held, d1 & 127, 1);
        rec_event(i, p, kind, d1, d2);
        return;
    }
    {   /* automation (knobs, bend, mod, pressure) */
        lev_t probe;
        int ln;
        int32_t last;
        uint16_t k;
        probe.kind = (uint8_t)kind;
        probe.d1 = (uint8_t)d1;
        ln = lane_of(&probe);
        last = t->touch_tick[ln];
        if (t->state == TS_PLAY) {                  /* a new move replaces the older passes' where it passes */
            int32_t from = last, span;
            if (from < 0 || modp(p - from, t->len) > TOUCH_GAP)
                from = p - 1;
            span = modp(p - from, t->len);
            for (k = 0; k < t->nev; k++) {
                lev_t *e = &t->ev[k];
                int32_t d;
                if (lane_of(e) != ln || e->born >= t->rec_pass || !vis(t, e))
                    continue;
                d = modp(e->etick - from, t->len);
                if (d > 0 && d <= span)
                    e->dead = t->rec_pass;
            }
        }
        if (last >= 0 && p >= last && p - last < THIN) {   /* thin the stream: the latest value at the first tick */
            for (k = t->nev; k > 0; k--) {
                lev_t *e = &t->ev[k - 1];
                if (e->born == t->rec_pass && e->tick == last && lane_of(e) == ln) {
                    e->d1 = (uint8_t)d1;
                    e->d2 = (uint8_t)d2;
                    return;
                }
            }
        }
        t->touch_tick[ln] = (int16_t)p;
    }
    rec_event(i, p, kind, d1, d2);
}

void looper_param(int i, int id, int value, int old)
{
    track_lp_t *t = &LP.t[i];
    id &= 255;
    if (rec_pos(i) >= 0 && t->state == TS_PLAY && t->od)
        need_pass(i);
    if (rec_pos(i) >= 0 && t->touch_tick[id] < 0) {    /* the lane's first move in this pass */
        uint16_t k;
        int older = 0;
        for (k = 0; k < t->nev && !older; k++) {
            const lev_t *e = &t->ev[k];
            older = e->kind == EV_PARAM && e->d1 == id && e->born < t->rec_pass && vis(t, e);
        }
        if (!older) {                                /* no moves under it: where undo takes the knob back to */
            t->base[id] = (uint8_t)old;
            set_bit(t->has_base, id, 1);
        }
    }
    looper_live(i, EV_PARAM, id, value);
}

/* notes still held when the transport stops get their note-off at the stop position */
static void close_held(int i)
{
    track_lp_t *t = &LP.t[i];
    int n;
    for (n = 0; n < 128; n++) {
        if (!get_bit(t->held, n))
            continue;
        set_bit(t->held, n, 0);
        if (t->state == TS_PLAY && t->len)
            rec_event(i, tpos(t, LP.gtick), EV_NOTEOFF, n, 0);
    }
}

/* ------------------------------------------------------------- playback --- */
static void fire(int i, const lev_t *e)
{
    int n = lp_clamp(e->d1 + LP.t[i].transpose, 0, 127);
    switch (e->kind) {
    case EV_NOTEON:
        pmap[i][e->d1 & 127] = (uint8_t)(n + 1);
        out_note(i, n, e->d2, 1);
        break;
    case EV_NOTEOFF:
        if (pmap[i][e->d1 & 127])
            n = pmap[i][e->d1 & 127] - 1;
        pmap[i][e->d1 & 127] = 0;
        out_note(i, n, 0, 0);
        break;
    case EV_PARAM: out_param(i, e->d1, e->d2); break;
    case EV_BEND: out_bend(i, e->d1 | e->d2 << 7); break;
    case EV_PRESS: out_press(i, e->d1); break;
    case EV_MOD: out_mod(i, e->d1); break;
    default: break;
    }
}

/* replace mode: erase the older passes where the playhead passes while recording (not the note-offs of notes begun
 * before the punch-in: those would hang). A note-on goes with its note-off. */
static void erase_range(int i, int32_t a, int32_t b)
{
    track_lp_t *t = &LP.t[i];
    uint16_t k = lower_bound(t, a);
    for (; k < t->nev && t->ev[k].etick < b; k++) {
        lev_t *e = &t->ev[k];
        uint16_t j, c;
        if (e->born >= t->sess_pass || !vis(t, e) || e->kind == EV_NOTEOFF)
            continue;                                /* this session's own takes stay; note-offs go with their notes */
        e->dead = t->rec_pass;
        if (e->kind != EV_NOTEON)
            continue;
        for (c = 1, j = (uint16_t)((k + 1) % t->nev); c < t->nev; c++, j = (uint16_t)((j + 1) % t->nev)) {
            lev_t *o = &t->ev[j];
            if (o->kind == EV_NOTEOFF && o->d1 == e->d1 && o->born == e->born && vis(t, o)) {
                o->dead = t->rec_pass;
                break;
            }
        }
    }
}

static void play_range(int i, int32_t a, int32_t b)   /* positions a .. b - 1 */
{
    track_lp_t *t = &LP.t[i];
    if (t->od && t->replace)
        erase_range(i, a, b);
    if (cursor_dirty[i] || (t->cursor < t->nev && t->ev[t->cursor].etick < a)
        || (t->cursor > 0 && t->ev[t->cursor - 1].etick >= a)) {
        t->cursor = lower_bound(t, a);
        cursor_dirty[i] = 0;
    }
    while (t->cursor < t->nev && t->ev[t->cursor].etick < b) {
        const lev_t *e = &t->ev[t->cursor++];
        if (!vis(t, e) || t->muted)
            continue;
        if (t->fresh_pass && e->born >= t->fresh_pass && e->cyc == t->wraps)
            continue;                                /* heard live in this cycle */
        fire(i, e);
    }
}

static void wrap(int i)
{
    track_lp_t *t = &LP.t[i];
    t->wraps++;
    t->cursor = 0;
    cursor_dirty[i] = 0;
    chase(i, 0);                                     /* each cycle from the lanes' first values */
    if (t->od) {                                     /* overdubbing: each cycle its own pass (undo step) */
        t->pend = 1;
        if (t->replace)
            need_pass(i);
    }
    if (fresh_until[i] && t->wraps == fresh_until[i] && !t->od) {
        t->fresh_pass = 0;
        fresh_until[i] = 0;
    }
}

static void play_track(int i, int32_t g0, int32_t g1)   /* global ticks g0 .. g1 - 1 */
{
    track_lp_t *t = &LP.t[i];
    int32_t p0, span;
    int ended = 0;
    if (!t->len || g1 <= pstart(t))
        return;
    if (g0 < pstart(t))                              /* (new) a part plays from its start on */
        g0 = pstart(t);
    if (g0 >= pend(t))                               /* (new) and once: to its end */
        return;
    if (g1 > pend(t)) {
        g1 = pend(t);
        ended = 1;
    }
    span = g1 - g0;
    p0 = tpos(t, g0);
    while (span > 0) {
        int32_t room = t->len - p0, n = span < room ? span : room;
        play_range(i, p0, p0 + n);
        span -= n;
        p0 += n;
        if (p0 >= t->len) {
            p0 = 0;
            wrap(i);
        }
    }
    t->pos = (uint16_t)p0;
    if (ended)                                       /* the part has played: what still sounds ends */
        out_all_off(i);
}

/* ------------------------------------------------------------ transport --- */
void looper_set_tempo(int bpm10)
{
    bpm10 = lp_clamp(bpm10, LP_BPM_MIN * 10, LP_BPM_MAX * 10);
    LP.bpm10 = (uint16_t)bpm10;
    /* bpm10 x LP_PPQN x LP_BLOCK x 65536 / (600 x LP_SR), in 32 bits: 1006632960 = 38 x 26460000 + 1152960 */
    _Static_assert(LP_PPQN * LP_BLOCK == 15360 && LP_SR == 44100, "tick_inc's constants");
    tick_inc = (uint32_t)bpm10 * 38u + (uint32_t)bpm10 * 1152960u / 26460000u;
}

uint32_t looper_tick_inc(void) { return tick_inc; }

void looper_set_transpose(int i, int semis)
{
    LP.t[i].transpose = (int8_t)lp_clamp(semis, -24, 24);
}

void looper_copy(int s, int d)
{
    track_lp_t *a = &LP.t[s], *b = &LP.t[d];
    uint16_t k;
    if (s == d)
        return;
    out_all_off(d);
    reset_track(d);
    parts_free_all(d);                               /* (22 Dec) the copy is the one part, with the sound it was copied with */
    pad_cur[d] = 0;
    b->q_on = a->q_on;
    b->q_grid = a->q_grid;
    b->q_str = a->q_str;
    b->swing = a->swing;
    b->replace = a->replace;
    b->muted = 0;
    if (!looper_has_loop(a) || a->state != TS_PLAY)
        return;
    b->transpose = a->transpose;
    b->len = a->len;
    b->anchor = a->anchor;                           /* in phase with the original */
    b->start = a->start;
    b->once = a->once;
    b->sound = a->sound;
    b->wraps = a->wraps;
    b->cur_pass = b->max_pass = b->rec_pass = 1;
    b->state = TS_PLAY;
    lp_memcpy(b->base, a->base, sizeof b->base);
    lp_memcpy(b->has_base, a->has_base, sizeof b->has_base);
    for (k = 0; k < a->nev; k++) {
        const lev_t *e = &a->ev[k];
        lev_t *c;
        if (!vis(a, e))
            continue;
        if (b->nev >= LP.sc[d].top) {
            b->full = 1;
            break;
        }
        c = &b->ev[b->nev++];
        *c = *e;
        c->born = 1;
        c->dead = 0;
        c->cyc = 0;
    }
    rebuild(b);
    cursor_dirty[d] = 1;
    chase(d, play_pos(b));
}

void looper_init(void)
{
    int i;
    lp_memset(&LP, 0, sizeof LP);
    for (i = 0; i < LP_NTRK; i++) {
        LP.t[i].q_grid = QG_16;
        LP.t[i].q_str = 100;
        LP.t[i].q_on = i < 2;                        /* drums and percussion quantized by default */
        reset_track(i);
    }
    hn = hr = 0;
    st_n = 0;
    nsnd = 0;
    lp_memset(pt, 0, sizeof pt);
    lp_memset(pad_cur, 0, sizeof pad_cur);
    looper_load_scenes(0);
    LP.close_q = CQ_BAR;
    LP.countin = 1;
    LP.stop_at = (int32_t)0x80000000;
    for (i = 0; i < LP_SONG_STEPS; i++) {        /* (17 Dec) the song: no steps, 4 bars each to start with */
        LP.song.sc[i] = LP_SONG_NONE;
        LP.song.bars[i] = 4;
    }
    LP.song.step = -1;
    ab_state = 0;
    nmarks = 0;
    sel_on = 0;
    park = 0;
    count_jump = 0;
    looper_set_tempo(1200);
}

/* (new) the seconds a number of ticks last, at this tempo (a beat is 60 / bpm seconds) */
static uint32_t ticks_s(int32_t t) { return t <= 0 || !LP.bpm10 ? 0 : (uint32_t)t * 5u / (4u * (uint32_t)LP.bpm10); }

/* (new) where a start begins: the parked place (with the song on: its first step, from the start) */
static int32_t start_tick(void) { return resume_on && park > 0 && !(LP.song.on && looper_song_len()) ? park : 0; }

static void start_transport(int countin)
{
    int i, song = LP.song.on && looper_song_len();
    int32_t from = start_tick();                 /* (new) the parked place, or the start */
    if (song)                                    /* (17 Dec) the song from its first step: its scene at once */
        song_start();
    clk_start = !countin && LP.clock_src == CLK_INT;   /* with a count-in, Start goes out as it reaches tick 0 */
    LP.gtick = countin ? -LP_BAR : from;
    count_jump = countin ? from : 0;             /* (the count-in is counted from the start; then it jumps to the place) */
    LP.gfrac = 0;
    parts_at(from);                                  /* (22 Dec) the part at the start is the loaded one */
    park = 0;
    LP.xport = countin ? XP_COUNTIN : XP_PLAYING;
    LP.last_beat = floordiv(LP.gtick, LP_BEAT) - 1;
    LP.stop_at = (int32_t)0x80000000;
    if (song)
        song_schedule();                         /* its second step's scene (or its end) waiting */
    for (i = 0; i < LP_NTRK; i++) {
        track_lp_t *t = &LP.t[i];
        if (timeline_on && t->once && t->len) {  /* (new) a part of the timeline: its position 0 is its start */
            t->anchor = t->start;
        } else if (from && t->len) {             /* from the parked place: every loop in the phase it stopped in */
            int32_t a = modp(t->anchor, t->len);
            t->anchor = a > from ? a - t->len : a;
        } else {
            t->anchor = 0;
        }
        t->wraps = 0;
        t->pos = 0;
        t->cursor = 0;
        t->fresh_pass = 0;
        fresh_until[i] = 0;
        cursor_dirty[i] = 1;
        if (t->state == TS_PLAY && (!timeline_on || (from >= t->start && from < pend(t))))   /* (a part not begun, or played, leaves the knobs) */
            chase(i, from && t->len ? modp(from - t->anchor, t->len) : 0);
    }
}

void looper_play(void)
{
    if (LP.xport == XP_STOPPED && !looper_following())
        start_transport(0);
}

void looper_stop(int at_bar_end)
{
    int i;
    if (LP.xport == XP_STOPPED)
        return;
    if (at_bar_end && LP.xport == XP_PLAYING) {
        LP.stop_at = (floordiv(LP.gtick, LP_BAR) + 1) * LP_BAR;
        return;
    }
    for (i = 0; i < LP_NTRK; i++) {
        track_lp_t *t = &LP.t[i];
        if (t->state == TS_ARMED || t->state == TS_REC) {
            reset_track(i);                          /* an unfinished first take is dropped */
        } else {
            uint8_t ln[LANE_BYTES];
            close_held(i);
            t->od = 0;
            lanes_present(t, ln);                    /* a loop's bend, mod and pressure don't hang after it */
            if (get_bit(ln, LN_BEND))
                out_bend(i, 8192);
            if (get_bit(ln, LN_MOD))
                out_mod(i, 0);
            if (get_bit(ln, LN_PRESS))
                out_press(i, 0);
        }
        out_all_off(i);
    }
    if (LP.clock_src == CLK_INT)
        midi_send(0xFC, 0, 0);                       /* master: Stop */
    clk_frac = 0;
    park = resume_on && LP.xport == XP_PLAYING && LP.gtick > 0 ? LP.gtick : 0;   /* (new) the playhead stays where it stopped */
    LP.xport = XP_STOPPED;
    LP.gtick = 0;
    LP.stop_at = (int32_t)0x80000000;
    LP.song.step = -1;
    looper_parts_leave();                            /* (22 Dec) every track its own sound again; the part under the playhead loaded */
    parts_at(park);
    for (i = 0; i < LP_NTRK; i++)                    /* scene changes still waiting: made (play starts there) */
        if (LP.sc[i].next >= 0)
            clip_switch(i, LP.sc[i].next, 0, 0);
    if (LP.scene_next >= 0) {
        if (LP.scene != LP.scene_next)
            LP.scene_prev = LP.scene;
        LP.scene = (uint8_t)LP.scene_next;
        LP.scene_next = -1;
    }
}

/* ------------------------------------------------------------ MIDI clock --- */
void looper_set_clock(int src)
{
    src = lp_clamp(src, CLK_INT, CLK_TRS);
    if (src == LP.clock_src)
        return;
    looper_stop(0);
    LP.clock_src = (uint8_t)src;
    LP.ext_run = 0;
    LP.clk_at = 0;
    clk_est = 0;
    if (src == CLK_INT)
        looper_set_tempo(LP.bpm10);                  /* back to its own tempo: the last one followed */
}

void looper_clock_in(int port, int byte)
{
    if (LP.clock_src == CLK_INT || port != (LP.clock_src == CLK_USB ? LP_PORT_USB : LP_PORT_TRS))
        return;
    switch (byte) {
    case 0xF8: {
        uint32_t iv = LP.blocks - LP.clk_at;
        if (LP.clk_at && iv > 0 && iv < 700) {      /* a running clock (under ~0.5 s apart): its tempo */
            int32_t q = (int32_t)(iv << 8);
            clk_est = clk_est ? clk_est + (q - clk_est) / 16 : q;
            tick_inc = 335544320u / (uint32_t)clk_est;              /* 20 ticks a clock -> ticks a block, Q16 */
            LP.bpm10 = (uint16_t)lp_clamp(8820000 / clk_est, LP_BPM_MIN * 10, LP_BPM_MAX * 10);
        }
        LP.clk_at = LP.blocks ? LP.blocks : 1;
        if (LP.ext_run == 1) {                       /* the first clock after Start is tick 0 */
            start_transport(0);
            clk_n = 0;
            LP.ext_run = 2;
        } else if (LP.ext_run == 2) {
            clk_n++;
        }
        break;
    }
    case 0xFA:                                       /* Start; Continue starts again too (no song position) */
    case 0xFB:
        if (LP.xport != XP_STOPPED)
            looper_stop(0);
        LP.ext_run = 1;
        break;
    case 0xFC:
        looper_stop(0);
        LP.ext_run = 0;
        break;
    default:
        break;
    }
}

/* end whatever the track is recording: an armed take is cancelled, a first take closes on the next boundary
 * (as its record button would), an overdub stops now */
void looper_end_recording(int i)
{
    track_lp_t *t = &LP.t[i];
    if (t->state == TS_ARMED) {
        reset_track(i);
    } else if (t->state == TS_REC) {
        if (t->close_at == OPEN)
            looper_rec_button(i);
    } else if (t->state == TS_PLAY && t->od) {
        t->od = 0;
        t->pend = 0;
        fresh_until[i] = (uint8_t)(t->wraps + 2);
    }
}

/* one keyboard, one take: starting a recording on a track ends the others' */
static void end_others(int i)
{
    int j;
    for (j = 0; j < LP_NTRK; j++)
        if (j != i)
            looper_end_recording(j);
}

void looper_rec_button(int i)
{
    track_lp_t *t = &LP.t[i];
    int32_t g = LP.gtick, q = quantum();
    int starting;
    if (LP.sc[i].next >= 0)                          /* a change waiting: now, the take is for where it goes */
        switch_now(i);
    if (!parts_choose(i))                            /* (22 Dec) the part under the playhead, or a new one */
        return;
    starting = t->state == TS_EMPTY || (t->state == TS_PLAY && !t->od) || !looper_has_loop(t);
    if (starting && t->state != TS_REC && t->state != TS_ARMED)
        end_others(i);
    if (!looper_has_loop(t) && t->state == TS_PLAY)
        reset_track(i);                              /* everything undone: a new first take */
    if (LP.xport == XP_STOPPED) {
        if (t->state == TS_EMPTY) {
            reset_track(i);
            begin_pass(i, 0);
            t->state = TS_ARMED;
            t->rec_start = start_tick();             /* (new) at the parked place, or the start */
        } else {
            start_overdub(i);
        }
        if (!looper_following())                     /* following: the outside's Start starts it, at tick 0 */
            start_transport(LP.countin);
        return;
    }
    switch (t->state) {
    case TS_EMPTY: {
        int32_t prev = floordiv(g, q) * q, next = prev + q;
        if (g < 0)
            prev = next = 0;                         /* during the count-in: at the downbeat */
        reset_track(i);
        begin_pass(i, 0);
        t->rec_start = (g >= 0 && g - prev <= LATE_GRACE) ? prev : (g == prev ? prev : next);
        t->state = t->rec_start <= g ? TS_REC : TS_ARMED;
        break;
    }
    case TS_ARMED:
        reset_track(i);                              /* cancel */
        break;
    case TS_REC: {
        int32_t prev = floordiv(g, q) * q;
        int32_t at = (g - prev <= LATE_GRACE && prev > t->rec_start) ? prev : prev + q;
        if (at <= t->rec_start)
            at = t->rec_start + q;
        if (at - t->rec_start > LP_MAXLEN)
            at = t->rec_start + LP_MAXLEN;
        t->close_at = at;
        break;
    }
    case TS_PLAY:
        if (!t->od) {
            start_overdub(i);
        } else {
            t->od = 0;
            t->pend = 0;
            fresh_until[i] = (uint8_t)(t->wraps + 2);
        }
        break;
    default:
        break;
    }
}

/* a length edit's pass undone or redone: its length back */
static void len_apply(int i, uint16_t len)
{
    track_lp_t *t = &LP.t[i];
    t->len = len;
    rebuild(t);
    cursor_dirty[i] = 1;
    lp_memset(t->held, 0, sizeof t->held);
    out_all_off(i);
}

void looper_undo(int i)
{
    track_lp_t *t = &LP.t[i];
    uint8_t before[LANE_BYTES];
    int k;
    if (t->state == TS_ARMED || t->state == TS_REC) {
        reset_track(i);
        out_all_off(i);
        return;
    }
    if (t->od) {
        t->od = 0;
        t->pend = 0;
        fresh_until[i] = (uint8_t)(t->wraps + 2);
    }
    if (t->cur_pass > 0) {
        lanes_present(t, before);
        t->cur_pass--;
        for (k = t->nlenh - 1; k >= 0; k--)
            if (t->lenh[k].pass == t->cur_pass + 1)
                len_apply(i, t->lenh[k].from);
        lp_memset(t->held, 0, sizeof t->held);
        out_all_off(i);
        cursor_dirty[i] = 1;
        restore_gone(i, before);
        chase(i, play_pos(t));
    }
}

void looper_redo(int i)
{
    track_lp_t *t = &LP.t[i];
    int k;
    if (t->state == TS_PLAY && !t->od && t->cur_pass < t->max_pass) {
        uint8_t before[LANE_BYTES];
        lanes_present(t, before);
        t->cur_pass++;
        for (k = 0; k < t->nlenh; k++)
            if (t->lenh[k].pass == t->cur_pass)
                len_apply(i, t->lenh[k].to);
        cursor_dirty[i] = 1;
        restore_gone(i, before);
        chase(i, play_pos(t));
    }
}

int looper_undo_peek(void)
{
    int i;
    for (i = 0; i < LP_NTRK; i++)
        if (LP.t[i].state == TS_ARMED || LP.t[i].state == TS_REC)
            return i;
    return hn ? hist[hn - 1].trk : -1;
}

int looper_redo_peek(void) { return hr ? hist[hn].trk : -1; }

int looper_undo_any(void)
{
    int i;
    for (i = 0; i < LP_NTRK; i++)                    /* a first take on its way is the newest thing: cancelled */
        if (LP.t[i].state == TS_ARMED || LP.t[i].state == TS_REC) {
            looper_undo(i);
            return i;
        }
    while (hn) {
        track_lp_t *t;
        i = hist[hn - 1].trk;
        t = &LP.t[i];
        if (t->cur_pass != hist[hn - 1].pass) {      /* out of step (never expected): the entry goes */
            hn--;
            lp_memcpy(&hist[hn], &hist[hn + 1], hr * sizeof hist[0]);
            continue;
        }
        looper_undo(i);
        hn--;
        hr++;
        return i;
    }
    return -1;
}

int looper_redo_any(void)
{
    int i;
    track_lp_t *t;
    if (!hr)
        return -1;
    i = hist[hn].trk;
    t = &LP.t[i];
    if (t->cur_pass + 1 != hist[hn].pass || t->od || t->state != TS_PLAY)
        return -1;
    looper_redo(i);
    hn++;
    hr--;
    return i;
}

void looper_clear(int i)
{
    track_lp_t *t = &LP.t[i];
    uint8_t before[LANE_BYTES];
    lanes_present(t, before);
    t->cur_pass = 0;                                 /* nothing visible: every lane goes back */
    restore_gone(i, before);
    reset_track(i);
    parts_free_all(i);                               /* (22 Dec) the whole track: every part */
    sound_leave(i);
    out_all_off(i);
}

void looper_mute(int i, int on)
{
    track_lp_t *t = &LP.t[i];
    t->muted = (uint8_t)(on != 0);
    if (on)
        out_all_off(i);
    else if (LP.xport == XP_PLAYING)
        chase(i, play_pos(t));                       /* back in: the knobs where the loop has them now */
}

/* ------------------------------------------------------------------ edits --- */
static void len_push(track_lp_t *t, uint16_t from, uint16_t to)
{
    if (t->nlenh == sizeof t->lenh / sizeof t->lenh[0]) {
        lp_memcpy(&t->lenh[0], &t->lenh[1], sizeof t->lenh - sizeof t->lenh[0]);
        t->nlenh--;
    }
    t->lenh[t->nlenh].pass = t->cur_pass;
    t->lenh[t->nlenh].from = from;
    t->lenh[t->nlenh].to = to;
    t->nlenh++;
}

static void add_event(track_lp_t *t, uint16_t tick, int kind, int d1, int d2)
{
    lev_t *e;
    if (t->nev >= LP.sc[t - LP.t].top) {
        t->full = 1;
        return;
    }
    e = &t->ev[t->nev++];
    e->tick = e->etick = tick;
    e->kind = (uint8_t)kind;
    e->d1 = (uint8_t)d1;
    e->d2 = (uint8_t)d2;
    e->born = t->cur_pass;
    e->dead = 0;
    e->cyc = 0;
}

/* halving: the second half goes; a note that starts in the first half and ends in the second ends at the new end.
 * Notes are paired in played order around the loop (a note-off before any note-on is the end of a note that wraps) */
static void halve(track_lp_t *t, uint16_t nl)
{
    int16_t open[128], wrapped[128];
    uint16_t n = t->nev, k, j;
    uint8_t ends[128], nends = 0;
    for (k = 0; k < n; k++)
        ridx[k] = k;
    for (k = 1; k < n; k++) {                        /* played order */
        uint16_t v = ridx[k];
        j = k;
        while (j > 0 && t->ev[ridx[j - 1]].tick > t->ev[v].tick) {
            ridx[j] = ridx[j - 1];
            j--;
        }
        ridx[j] = v;
    }
    for (k = 0; k < 128; k++)
        open[k] = wrapped[k] = -1;
    for (k = 0; k < n; k++) {
        lev_t *e = &t->ev[ridx[k]];
        int note = e->d1 & 127;
        if (!vis(t, e))
            continue;
        if (e->kind == EV_NOTEON) {
            if (open[note] >= 0 && t->ev[open[note]].tick >= nl)
                t->ev[open[note]].dead = t->cur_pass;   /* a note-on without its note-off */
            open[note] = (int16_t)ridx[k];
        } else if (e->kind == EV_NOTEOFF) {
            if (open[note] < 0) {
                wrapped[note] = (int16_t)ridx[k];
                continue;
            }
            if (t->ev[open[note]].tick >= nl) {      /* the note starts in the second half: it goes, with its end */
                t->ev[open[note]].dead = t->cur_pass;
                e->dead = t->cur_pass;
            } else if (e->tick >= nl) {              /* it ends in the second half: it ends at the new end */
                e->dead = t->cur_pass;
                if (nends < 128)
                    ends[nends++] = (uint8_t)note;
            }
            open[note] = -1;
        } else if (e->tick >= nl) {
            e->dead = t->cur_pass;                   /* a knob or wheel move in the second half */
        }
    }
    for (k = 0; k < 128; k++) {                      /* notes that wrap: their ends are at the start */
        if (open[k] < 0 || t->ev[open[k]].tick < nl)
            continue;
        t->ev[open[k]].dead = t->cur_pass;
        if (wrapped[k] >= 0)
            t->ev[wrapped[k]].dead = t->cur_pass;
    }
    for (k = 0; k < nends; k++)
        add_event(t, (uint16_t)(nl - 1), EV_NOTEOFF, ends[k], 0);
}

int looper_set_length(int i, int dir)
{
    track_lp_t *t = &LP.t[i];
    uint16_t len = t->len, nl, k, n0;
    if (t->state != TS_PLAY || !looper_has_loop(t))
        return 0;
    if (dir > 0 ? 2 * len > LP_MAXLEN : (len & 1u) || len / 2 < LP_BEAT)
        return 0;
    nl = (uint16_t)(dir > 0 ? 2 * len : len / 2);
    t->od = 0;
    t->pend = 0;
    begin_pass(i, 0);
    t->fresh_pass = 0;
    if (dir > 0) {                                   /* doubling: the loop again after itself */
        n0 = t->nev;
        for (k = 0; k < n0; k++) {
            lev_t e = t->ev[k];
            if (!vis(t, &e))
                continue;
            add_event(t, (uint16_t)(e.tick + len), e.kind, e.d1, e.d2);
        }
    } else {
        halve(t, nl);
    }
    len_push(t, len, nl);
    len_apply(i, nl);
    chase(i, play_pos(t));
    return 1;
}

int looper_clear_auto(int i)
{
    track_lp_t *t = &LP.t[i];
    uint8_t before[LANE_BYTES];
    uint16_t k;
    if (t->state != TS_PLAY || !looper_auto_lanes(t))
        return 0;
    lanes_present(t, before);
    t->od = 0;
    t->pend = 0;
    begin_pass(i, 0);
    t->fresh_pass = 0;
    for (k = 0; k < t->nev; k++) {
        lev_t *e = &t->ev[k];
        if (lane_of(e) >= 0 && vis(t, e))
            e->dead = t->cur_pass;
    }
    restore_gone(i, before);
    return 1;
}

void looper_set_swing(int i, int swing)
{
    track_lp_t *t = &LP.t[i];
    t->swing = (uint8_t)lp_clamp(swing, 0, 127);
    if (t->state == TS_PLAY && t->len) {
        rebuild(t);
        cursor_dirty[i] = 1;
    }
}

void looper_set_quant(int i, int on, int grid, int strength)
{
    track_lp_t *t = &LP.t[i];
    t->q_on = (uint8_t)(on != 0);
    t->q_grid = (uint8_t)lp_clamp(grid, 0, QG_COUNT - 1);
    t->q_str = (uint8_t)lp_clamp(strength, 0, 100);
    if (t->state == TS_PLAY && t->len) {
        rebuild(t);
        cursor_dirty[i] = 1;
        out_all_off(i);
    }
}

/* ---------------------------------------------------------------- block --- */
/* (new) the playhead: move the play position by `beats` whole beats. Everything that plays is a function of the global
 * tick, so moving that moves every loop together, by the same amount, and the metronome and bar count with it. A loop
 * whose anchor would then lie ahead of the tick gets it moved back by whole loop lengths (its phase is the same).
 * Refused while a take is recording (its start is a tick), while a scene, the song or a stop waits (they wait for a
 * tick) and while an outside clock leads. */
int looper_seek_ok(void)
{
    int i;
    if (LP.xport == XP_STOPPED)                      /* (new) stopped: the playhead moves, the next start is from there */
        return resume_on ? 0 : 1;
    if (LP.xport != XP_PLAYING || LP.gtick < 0)
        return 1;
    if (looper_following())
        return 4;
    for (i = 0; i < LP_NTRK; i++) {
        const track_lp_t *t = &LP.t[i];
        if (t->state == TS_ARMED || t->state == TS_REC || (t->state == TS_PLAY && t->od))
            return 2;
    }
    if (LP.scene_next >= 0 || LP.song.on || LP.stop_at != (int32_t)0x80000000)
        return 3;
    for (i = 0; i < LP_NTRK; i++)
        if (LP.sc[i].next >= 0)
            return 3;
    return 0;
}

/* the play position to tick g: every loop goes on from its place there (an anchor that would lie
 * ahead of g is moved back by whole loop lengths: the phase is the same), what sounded ends */
static void move_to(int32_t g)
{
    int i;
    LP.gtick = g;
    LP.last_beat = floordiv(g, LP_BEAT);             /* no click for the beat jumped to */
    for (i = 0; i < LP_NTRK; i++) {
        track_lp_t *t = &LP.t[i];
        if (!t->len)
            continue;
        if (t->anchor > g && !(timeline_on && t->once))   /* (a part stays at its start) */
            t->anchor -= ((t->anchor - g + t->len - 1) / t->len) * t->len;
        out_all_off(i);                              /* what was sounding ends; the notes of the new place begin */
        t->fresh_pass = 0;
        fresh_until[i] = 0;
        cursor_dirty[i] = 1;
        if (!timeline_on || (g >= t->start && g < pend(t)))   /* (a part not begun, or played, leaves the knobs) */
            chase(i, play_pos(t));                   /* the knobs where the loop has them there */
    }
}

void looper_seek(int beats)
{
    int32_t g;
    if (!beats || looper_seek_ok())
        return;
    if (LP.xport == XP_STOPPED) {                    /* (new) the parked place moves (never before the start) */
        park += (int32_t)beats * LP_BEAT;
        if (park < 0)
            park = 0;
        parts_at(park);
        return;
    }
    g = LP.gtick + (int32_t)beats * LP_BEAT;
    if (g < 0)
        g = 0;
    if (g == LP.gtick)
        return;
    move_to(g);
}

/* (new) the markers, and the selection */
static int32_t head_tick(void) { return LP.xport == XP_PLAYING ? (LP.gtick < 0 ? 0 : LP.gtick) : LP.xport == XP_STOPPED ? park : 0; }
static int32_t secs_ticks(int secs) { return (int32_t)(((uint32_t)secs * 4u * (uint32_t)LP.bpm10 + 4u) / 5u); }

int looper_mark_count(void) { return nmarks; }
int32_t looper_mark_tick(int i) { return i >= 0 && i < nmarks ? marks[i] : 0; }

void looper_mark_step(int dir)
{
    int i;
    int32_t g = head_tick();
    if (dir < 0) {
        if (nmarks)
            nmarks--;
        return;
    }
    if (nmarks >= LP_MARKS)
        return;
    for (i = 0; i < nmarks; i++)                     /* one place, one number */
        if (marks[i] == g)
            return;
    marks[nmarks++] = g;
}

void looper_mark_load(int n, const int32_t *ticks)
{
    int i;
    nmarks = 0;
    for (i = 0; i < n && i < LP_MARKS; i++)
        marks[nmarks++] = ticks[i] < 0 ? 0 : ticks[i];
}

int looper_sel_get(int32_t *a, int32_t *b)
{
    if (!sel_on)
        return 0;
    if (a)
        *a = sel_a;
    if (b)
        *b = sel_b;
    return 1;
}

void looper_sel_clear(void) { sel_on = 0; }

/* right: it starts at the playhead and grows `secs` seconds a click; left: it shortens, and is gone at its start */
void looper_sel_step(int dir, int secs)
{
    int32_t d = secs_ticks(secs);
    if (!sel_on) {
        if (dir < 0)
            return;
        sel_a = head_tick();
        sel_b = sel_a + d;
        sel_on = 1;
        return;
    }
    if (dir > 0) {
        sel_b += d;
    } else {
        sel_b -= d;
        if (sel_b <= sel_a)
            sel_on = 0;
    }
}

/* what the selection holds on track i is deleted: a pass of its own, so undo brings it back. A note goes with its
 * note-off; a note that begins before the selection stays whole */
int looper_delete_sel(int i)
{
    track_lp_t *t = &LP.t[i];
    uint8_t before[LANE_BYTES];
    int32_t ra = 0, rb = 0, pa = 0, span = sel_b - sel_a;
    uint16_t k, j;
    int n = 0, once = timeline_on && t->once;
    if (!sel_on || span <= 0)
        return 0;
    if (timeline_on) {                               /* (22 Dec) the selection is in a part that waits: it is loaded */
        int32_t a, b;
        int j;
        if (!(part_window(t, &a, &b) && sel_a < b && sel_b > a))
            for (j = 0; j < LP_PARTS; j++)
                if (pt[i][j].used && sel_a < pt[i][j].start + pt[i][j].len && sel_b > pt[i][j].start) {
                    part_activate(i, j);
                    break;
                }
    }
    if (!looper_has_loop(t))
        return 0;
    if (once) {                                      /* a part: its ticks from its start */
        ra = sel_a - t->start;
        rb = sel_b - t->start;
        if (ra < 0)
            ra = 0;
        if (rb > t->len)
            rb = t->len;
        if (ra >= rb)
            return 0;
    } else if (span >= t->len) {
        ra = 0;
        rb = t->len;
        once = 1;
    } else {
        pa = modp(sel_a - t->anchor, t->len);
    }
#define IN_SEL(tk) (once ? ((tk) >= ra && (tk) < rb) : modp((tk) - pa, t->len) < span)
    for (k = 0; k < t->nev; k++) {
        const lev_t *e = &t->ev[k];
        if (vis(t, e) && (e->kind == EV_NOTEON || looper_is_auto(e)) && IN_SEL(e->etick))
            n++;
    }
    if (!n)
        return 0;
    lanes_present(t, before);
    t->od = 0;
    t->pend = 0;
    begin_pass(i, 0);
    t->fresh_pass = 0;
    for (k = 0; k < t->nev; k++) {
        lev_t *e = &t->ev[k];
        if (!vis(t, e) || !IN_SEL(e->etick))
            continue;
        if (looper_is_auto(e)) {
            e->dead = t->cur_pass;
        } else if (e->kind == EV_NOTEON) {
            int best = -1;
            int32_t bd = 0;
            e->dead = t->cur_pass;
            for (j = 0; j < t->nev; j++) {           /* its note-off: the next one of that note */
                const lev_t *o = &t->ev[j];
                int32_t d;
                if (o->kind != EV_NOTEOFF || o->d1 != e->d1 || !vis(t, o))
                    continue;
                d = modp(o->etick - e->etick, t->len);
                if (best < 0 || d < bd) {
                    best = j;
                    bd = d;
                }
            }
            if (best >= 0)
                t->ev[best].dead = t->cur_pass;
        }
    }
#undef IN_SEL
    restore_gone(i, before);
    out_all_off(i);
    return 1;
}

/* (new) the playhead in seconds: on to the whole second of the time shown (so the time counts 1, 2, 3 ...), back likewise */
void looper_seek_s(int secs)
{
    int32_t cur, target;
    uint32_t g;
    if (!secs || looper_seek_ok())
        return;
    cur = LP.xport == XP_STOPPED ? park : LP.gtick;
    target = (int32_t)ticks_s(cur) + secs;
    if (target < 0)
        target = 0;
    g = ((uint32_t)target * 4u * (uint32_t)LP.bpm10 + 4u) / 5u;   /* the first tick of that second */
    if (LP.xport == XP_STOPPED) {
        park = (int32_t)g;
        parts_at(park);                              /* (22 Dec) the part there is the loaded one */
    } else if ((int32_t)g != LP.gtick) {
        move_to((int32_t)g);
    }
}

/* (new) the A-B loop: A and B are whole beats of the play position. While it is on and the play position reaches B, it
 * goes back to A (by B - A, so every loop keeps its phase). The time on the screen goes back with it. It doesn't wrap
 * while a take is recording, a scene, the song or a stop waits, or an outside clock leads: it plays on past B then. */
int looper_ab_state(void) { return ab_state; }

void looper_ab_times(uint32_t *a, uint32_t *b)
{
    *a = ab_a_s;
    *b = ab_b_s;
}

/* why a step can't be made (0: it can): 1 not playing, 2 B must come after A, 3 set already (turn left to clear),
 * 4 nothing to clear. dir > 0 sets the next point (A, then B), dir < 0 clears the loop */
int looper_ab_check(int dir)
{
    int32_t snap;
    if (dir < 0)
        return ab_state ? 0 : 4;
    if (ab_state == 2)
        return 3;
    if (LP.xport != XP_PLAYING || LP.gtick < 0)
        return 1;
    snap = floordiv(LP.gtick + LP_BEAT / 2, LP_BEAT) * LP_BEAT;      /* the nearest beat */
    if (ab_state == 1 && snap <= ab_a)
        return 2;
    return 0;
}

void looper_ab_step(int dir)
{
    int32_t snap;
    if (looper_ab_check(dir))
        return;
    if (dir < 0) {
        ab_state = 0;
        return;
    }
    snap = floordiv(LP.gtick + LP_BEAT / 2, LP_BEAT) * LP_BEAT;
    if (ab_state == 0) {
        ab_a = snap;
        ab_a_s = ticks_s(snap);
        ab_state = 1;
    } else {
        ab_b = snap;
        ab_b_s = ticks_s(snap);
        ab_state = 2;
    }
}

void looper_block(void)
{
    int32_t g0, g1, b, from[LP_NTRK];
    int i;
    LP.blocks++;
    if (LP.xport == XP_STOPPED) {
        if (LP.clock_src == CLK_INT) {               /* master, stopped: the clock keeps the tempo going out */
            clk_frac += tick_inc;
            while (clk_frac >= 20u << 16) {
                clk_frac -= 20u << 16;
                midi_send(0xF8, 0, 0);
            }
        }
        return;
    }
    if (ab_state == 2 && LP.gtick >= ab_b && !looper_seek_ok())   /* (new) the A-B loop: back to A */
        move_to(ab_a + modp(LP.gtick - ab_a, ab_b - ab_a));
    g0 = LP.gtick;
    LP.gfrac += tick_inc;
    LP.gtick += (int32_t)(LP.gfrac >> 16);
    LP.gfrac &= 0xFFFFu;
    if (LP.clock_src != CLK_INT && LP.ext_run == 2) {   /* following: between this clock and the next */
        int32_t lo = clk_n * 20, hi = lo + 19;
        if (LP.gtick < lo) {
            LP.gtick = lo;
            LP.gfrac = 0;
        } else if (LP.gtick > hi) {
            LP.gtick = hi;
            LP.gfrac = 0xFFFFu;
        }
    }
    g1 = LP.gtick;
    if (LP.clock_src == CLK_INT) {                   /* master: a clock every 20 ticks, Start at tick 0 */
        int32_t c = floordiv(g0, 20) + 1, e = floordiv(g1, 20);
        if (clk_start) {
            midi_send(0xFA, 0, 0);
            midi_send(0xF8, 0, 0);
            clk_start = 0;
        }
        for (; c <= e; c++) {
            if (c == 0)
                midi_send(0xFA, 0, 0);
            midi_send(0xF8, 0, 0);
        }
    }
    if (LP.xport == XP_COUNTIN && g1 >= 0) {
        LP.xport = XP_PLAYING;
        if (count_jump) {                            /* (new) counted in: on from the parked place */
            LP.gtick += count_jump;
            g0 += count_jump;
            g1 += count_jump;
            count_jump = 0;
        }
    }
    /* the metronome: every beat crossed (the count-in always) */
    b = floordiv(g1, LP_BEAT);
    if (b != LP.last_beat && g1 > g0) {
        int32_t at = b * LP_BEAT;
        if (at >= g0 && at <= g1) {                  /* (>=: the count-in's first beat is the transport's first tick;
                                                      * last_beat keeps a beat from clicking twice) */
            if (LP.met_on || at < 0)
                out_click(modp(b, 4) == 0);
        }
        LP.last_beat = b;
    }
    if (LP.stop_at != (int32_t)0x80000000 && g1 >= LP.stop_at) {
        looper_stop(0);
        return;
    }
    scene_changes(g0, g1, from);
    song_tick(g1);                               /* (17 Dec) the song: the step that just began waits for the next */
    for (i = 0; i < LP_NTRK; i++) {
        track_lp_t *t = &LP.t[i];
        parts_sync(i, from[i], g1, 1);               /* (22 Dec) the part that is on, with its sound */
        switch (t->state) {
        case TS_ARMED:
            if (g1 >= t->rec_start)
                t->state = TS_REC;
            break;
        case TS_REC:
            if (t->close_at == OPEN && g1 - t->rec_start >= LP_MAXLEN)
                t->close_at = t->rec_start + LP_MAXLEN;       /* the longest: it closes by itself */
            if (t->close_at != OPEN && g1 >= t->close_at) {
                finalize(i);
                play_track(i, t->anchor, g1);
            }
            break;
        case TS_PLAY:
            play_track(i, from[i], g1);
            break;
        default:
            break;
        }
    }
}

/* -------------------------------------------------------------- queries --- */
/* (new) the time played, in seconds, from the start (the playhead moves it, as it moves the position) */
/* the time of the playhead on the timeline (a part recorded at 3:00 is at 3:00) */
uint32_t looper_time_s(void)
{
    int32_t T = LP.xport == XP_PLAYING ? LP.gtick : LP.xport == XP_STOPPED ? park : 0;
    return ticks_s(T < 0 ? 0 : T);
}

/* the place in the longest loop, in seconds: it wraps with the loop (with the A-B loop on, the time from A to B) */
uint32_t looper_loop_time_s(void)
{
    int32_t T = LP.xport == XP_PLAYING ? LP.gtick : LP.xport == XP_STOPPED ? park : 0;
    const track_lp_t *m = 0;
    int i;
    if (T < 0)
        T = 0;
    if (!(ab_state == 2 && LP.xport == XP_PLAYING))
        for (i = 0; i < LP_NTRK; i++) {
            const track_lp_t *t = &LP.t[i];
            if (t->state == TS_PLAY && looper_has_loop(t) && (!m || t->len > m->len))
                m = t;
        }
    if (m)
        T = modp(T - m->anchor, m->len);
    return ticks_s(T);
}

void looper_set_timeline(int on) { timeline_on = on ? 1 : 0; }
int32_t looper_part_start(const track_lp_t *t) { return timeline_on ? t->start : 0; }
int32_t looper_part_end(const track_lp_t *t) { return pend(t); }

/* (new) the parked playhead: where STOP left it, and moved while stopped; PLAY goes on from there */
int32_t looper_park(void) { return park; }
int32_t looper_park_pos(const track_lp_t *t) { return t->len ? modp(park - t->anchor, t->len) : 0; }
void looper_rewind(void)
{
    park = 0;
    parts_at(0);
}
void looper_set_resume(int on)
{
    resume_on = on ? 1 : 0;
    if (!resume_on)
        park = 0;
}

int looper_bar_beat(int *bar, int *beat)
{
    int32_t g = LP.gtick;
    if (LP.xport == XP_STOPPED)
        return 0;
    *bar = (int)floordiv(g, LP_BAR) + 1;
    *beat = (int)(modp(g, LP_BAR) / LP_BEAT) + 1;
    return 1;
}

int looper_track_bars(const track_lp_t *t)
{
    return (t->len + LP_BAR - 1) / LP_BAR;
}

/* ---------------------------------------------------------------- loading --- */
void looper_load_begin(int i, int len)
{
    track_lp_t *t = &LP.t[i];
    reset_track(i);
    if (len >= LP_BEAT / 2 && len <= LP_MAXLEN) {
        t->len = (uint16_t)len;
        t->cur_pass = t->max_pass = t->rec_pass = 1;
        t->state = TS_PLAY;
    }
}

void looper_load_event(int i, int tick, int kind, int d1, int d2)
{
    track_lp_t *t = &LP.t[i];
    lev_t *e;
    if (t->state != TS_PLAY || t->nev >= LP.sc[i].top || tick < 0 || tick >= t->len || kind > EV_MOD)
        return;
    e = &t->ev[t->nev++];
    e->tick = e->etick = (uint16_t)tick;
    e->kind = (uint8_t)kind;
    e->d1 = (uint8_t)d1;
    e->d2 = (uint8_t)d2;
    e->born = 1;
    e->dead = 0;
    e->cyc = 0;
}

void looper_load_end(int i)
{
    track_lp_t *t = &LP.t[i];
    rebuild(t);
    cursor_dirty[i] = 1;
}

int looper_auto_lanes(const track_lp_t *t)
{
    uint8_t bits[LANE_BYTES];
    int n = 0, k;
    lanes_present(t, bits);
    for (k = 0; k < LN_COUNT; k++)
        n += get_bit(bits, k);
    return n;
}

int looper_visible_count(const track_lp_t *t)
{
    int n = 0;
    uint16_t k;
    for (k = 0; k < t->nev; k++)
        n += vis(t, &t->ev[k]);
    return n;
}

/* ---------------------------------------------------------------- scenes --- */
static void swap_ev(lev_t *a, lev_t *b)
{
    lev_t x = *a;
    *a = *b;
    *b = x;
}
static void rev_ev(lev_t *e, int a, int b)       /* e[a .. b) the other way round */
{
    for (b--; a < b; a++, b--)
        swap_ev(&e[a], &e[b]);
}
static void rot_ev(lev_t *e, int a, int b, int k)   /* e[a .. b) rotated left by k */
{
    if (k <= 0 || k >= b - a)
        return;
    rev_ev(e, a, a + k);
    rev_ev(e, a + k, b);
    rev_ev(e, a, b);
}
static void move_ev(lev_t *e, int to, int from, int n)   /* e[from .. from + n) to e[to ..] (they may overlap) */
{
    int k;
    if (to < from)
        for (k = 0; k < n; k++)
            e[to + k] = e[from + k];
    else if (to > from)
        for (k = n - 1; k >= 0; k--)
            e[to + k] = e[from + k];
}

/* the loop the song keeps time by: the longest playing (except one track), -1 none */
static int lead_track(int except)
{
    int i, best = -1;
    for (i = 0; i < LP_NTRK; i++) {
        const track_lp_t *t = &LP.t[i];
        if (i == except || t->state != TS_PLAY || !looper_has_loop(t))
            continue;
        if (best < 0 || t->len > LP.t[best].len)
            best = i;
    }
    return best;
}

/* the next boundary of a grid (period from anchor), or the one just past if only by a 1/32 (on it, played late) */
static int32_t boundary(int32_t period, int32_t anchor)
{
    int32_t g = LP.gtick, prev;
    if (g < 0)
        return 0;                                    /* the count-in: the downbeat */
    if (g < anchor)
        return anchor;
    prev = anchor + floordiv(g - anchor, period) * period;
    return g - prev <= LATE_GRACE ? prev : prev + period;
}

/* the notes the loop is sounding end; a bend, mod or pressure it moved goes back */
static void loop_release(int i)
{
    track_lp_t *t = &LP.t[i];
    uint8_t ln[LANE_BYTES];
    int n;
    for (n = 0; n < 128; n++)
        if (pmap[i][n]) {
            out_note(i, pmap[i][n] - 1, 0, 0);
            pmap[i][n] = 0;
        }
    lanes_present(t, ln);
    if (get_bit(ln, LN_BEND))
        out_bend(i, 8192);
    if (get_bit(ln, LN_MOD))
        out_mod(i, 0);
    if (get_bit(ln, LN_PRESS))
        out_press(i, 0);
}

/* track i to its clip in scene s, its position 0 at `anchor` (at: the tick it happens). What it played goes into the
 * scene it leaves, flattened: a first take on the way closes here (an armed one is dropped), an overdub stops */
static void clip_switch(int i, int s, int32_t anchor, int32_t at)
{
    track_lp_t *t = &LP.t[i];
    tscene_t *sc = &LP.sc[i];
    lev_t *ev = t->ev;
    lclip_t b;
    uint16_t na = 0, nb, top = sc->top, lena = 0, r;
    int8_t tr = t->transpose;
    int k;
    sc->next = -1;
    if (s < 0 || s >= LP_SCENES || s == sc->cur)
        return;
    if (t->state == TS_ARMED) {
        reset_track(i);
    } else if (t->state == TS_REC) {
        if (at > t->rec_start && at - t->rec_start <= LP_MAXLEN) {
            t->close_at = at;
            finalize(i);
        } else {
            reset_track(i);
        }
    }
    if (t->od) {
        close_held(i);
        t->od = 0;
        t->pend = 0;
    }
    loop_release(i);
    if (t->state == TS_PLAY && looper_has_loop(t)) {   /* the loop as it sounds, pass 1 */
        lena = t->len;
        for (r = 0; r < t->nev; r++) {
            lev_t e = ev[r];
            if (!vis(t, &e))
                continue;
            e.born = 1;
            e.dead = 0;
            e.cyc = 0;
            ev[na++] = e;
        }
    }
    b = sc->c[s];
    nb = b.len ? b.n : 0;
    /* [A gap S_pre B S_post] -> [B gap' A S_pre S_post], moving only events (never the gap): B to the stash's front,
     * then down after A, the two swapped, A up to the stash */
    if (nb) {
        rot_ev(ev, top, b.off + nb, b.off - top);    /* [B S_pre] */
        move_ev(ev, na, top, nb);                    /* [A B ...] */
        rot_ev(ev, 0, na + nb, na);                  /* [B A ...] */
        move_ev(ev, top + nb - na, nb, na);          /* [B ... A S_pre S_post] */
        for (k = 0; k < LP_SCENES; k++)
            if (k != s && sc->c[k].len && sc->c[k].off < b.off)
                sc->c[k].off = (uint16_t)(sc->c[k].off + nb);
    } else {
        move_ev(ev, top - na, 0, na);
    }
    sc->top = (uint16_t)(top + nb - na);
    sc->c[s].off = sc->c[s].n = sc->c[s].len = 0;
    if (lena) {
        sc->c[sc->cur].off = sc->top;
        sc->c[sc->cur].n = na;
        sc->c[sc->cur].len = lena;
    } else {
        sc->c[sc->cur].off = sc->c[sc->cur].n = sc->c[sc->cur].len = 0;
    }
    sc->cur = (uint8_t)s;
    reset_track(i);                                  /* (its history ends: the clips changed hands) */
    t->transpose = tr;
    if (b.len) {
        t->nev = nb;
        t->len = b.len;
        t->cur_pass = t->max_pass = t->rec_pass = 1;
        t->state = TS_PLAY;
        t->anchor = anchor;
        t->start = 0;                                /* (a scene's clip is a loop) */
        t->once = 0;
        rebuild(t);
        cursor_dirty[i] = 1;
        if (LP.xport != XP_STOPPED)
            chase(i, at >= anchor ? tpos(t, at) : 0);
    }
}

/* a track's waiting change, now (its record button: the take is for the scene it goes to) */
static void switch_now(int i)
{
    int L = lead_track(i);
    int32_t g = LP.xport == XP_STOPPED ? 0 : LP.gtick;
    clip_switch(i, LP.sc[i].next, L >= 0 && LP.xport != XP_STOPPED ? LP.t[L].anchor : g, g);
}

/* a kept copy of each track's loop (of these tracks: bits) as scene s's clip (where s has none): s then starts as
 * what plays */
static void scene_copy(int s, int tracks)
{
    int i;
    for (i = 0; i < LP_NTRK; i++) {
        track_lp_t *t = &LP.t[i];
        tscene_t *sc = &LP.sc[i];
        uint16_t n, k, w;
        if (!(tracks >> i & 1) || sc->cur == s || sc->c[s].len || t->state != TS_PLAY || !looper_has_loop(t))
            continue;
        n = (uint16_t)looper_visible_count(t);
        if (sc->top - t->nev < n) {
            LP.scene_full |= (uint8_t)(1u << i);     /* no room for a second copy on this track */
            continue;
        }
        w = (uint16_t)(sc->top - n);
        sc->c[s].off = w;
        sc->c[s].n = n;
        sc->c[s].len = t->len;
        for (k = 0; k < t->nev; k++) {
            lev_t e = t->ev[k];
            if (!vis(t, &e))
                continue;
            e.born = 1;
            e.dead = 0;
            e.cyc = 0;
            t->ev[w++] = e;
        }
        sc->top = (uint16_t)(sc->top - n);
    }
}

void looper_scene(int s, int copy)
{
    int i, l, moves = 0;
    int32_t at;
    if (s < 0 || s >= LP_SCENES)
        return;
    if (copy)
        scene_copy(s, 0xFF);
    if (LP.xport == XP_STOPPED) {                    /* stopped: at once (play starts every loop at 0) */
        for (i = 0; i < LP_NTRK; i++)
            clip_switch(i, s, 0, 0);
        if (LP.scene != s)
            LP.scene_prev = LP.scene;
        LP.scene = (uint8_t)s;
        LP.scene_next = -1;
        return;
    }
    l = lead_track(-1);
    at = l >= 0 ? boundary(LP.t[l].len, LP.t[l].anchor) : boundary(LP_BAR, 0);
    for (i = 0; i < LP_NTRK; i++) {
        tscene_t *sc = &LP.sc[i];
        if (sc->cur == s) {                          /* there already (a change of its own waiting: dropped) */
            sc->next = -1;
            continue;
        }
        sc->next = (int8_t)s;
        sc->at = at;
        sc->align = 0;
        moves++;
    }
    if (moves) {
        LP.scene_next = (int8_t)s;
        LP.scene_at = at;
    } else {
        if (LP.scene != s)
            LP.scene_prev = LP.scene;
        LP.scene = (uint8_t)s;
        LP.scene_next = -1;
    }
}

void looper_scene_copy(int s, int tracks)
{
    if (s >= 0 && s < LP_SCENES)
        scene_copy(s, tracks);
}

/* (17 Dec) the song. scene_at: every track to its clip in scene s at the tick at (as looper_scene does at the phrase
 * end); the song's scene number moves there too, even where no clip differs */
static void scene_at(int s, int32_t at)
{
    int i;
    for (i = 0; i < LP_NTRK; i++) {
        tscene_t *sc = &LP.sc[i];
        if (sc->cur == s) {
            sc->next = -1;
            continue;
        }
        sc->next = (int8_t)s;
        sc->at = at;
        sc->align = 0;
    }
    LP.scene_next = (int8_t)s;
    LP.scene_at = at;
}

int looper_song_len(void)
{
    int n = 0;
    while (n < LP_SONG_STEPS && LP.song.sc[n] < LP_SONG_NONE)
        n++;
    return n;
}

/* the step after the one playing, waiting at next_at: its scene (the song's end: its first, or the stop) */
static void song_schedule(void)
{
    lsong_t *sg = &LP.song;
    int n = looper_song_len(), nx = sg->step + 1;
    if (nx >= n) {
        if (sg->end_stop) {
            LP.stop_at = sg->next_at;
            return;
        }
        nx = 0;
    }
    scene_at(sg->sc[nx], sg->next_at);
}

/* a block: the next step starts at its tick */
static void song_tick(int32_t g1)
{
    lsong_t *sg = &LP.song;
    int n = looper_song_len(), nx;
    if (!sg->on || !n || LP.xport != XP_PLAYING || g1 < sg->next_at)
        return;
    nx = sg->step + 1;
    if (nx >= n)
        nx = 0;                                  /* (end_stop: the transport stopped there already) */
    sg->step = (int8_t)nx;
    sg->next_at += sg->bars[nx] * LP_BAR;
    song_schedule();
}

/* the song from its first step: at once when stopped (play starts it there), else at the next bar */
static void song_start(void)
{
    lsong_t *sg = &LP.song;
    if (!sg->on || !looper_song_len())
        return;
    if (LP.xport == XP_STOPPED) {
        looper_scene(sg->sc[0], 0);
        sg->step = 0;
        sg->next_at = sg->bars[0] * LP_BAR;      /* (play starts at tick 0, after a count-in too) */
        return;
    }
    sg->step = -1;
    sg->next_at = (floordiv(LP.gtick, LP_BAR) + 1) * LP_BAR;
    scene_at(sg->sc[0], sg->next_at);
}

void looper_song_on(int on)
{
    lsong_t *sg = &LP.song;
    if (!on && sg->on) {
        if (LP.xport == XP_PLAYING && LP.stop_at == sg->next_at)
            LP.stop_at = (int32_t)0x80000000;    /* (the song's own stop) */
        looper_scene_cancel();
    }
    sg->on = (uint8_t)(on != 0);
    if (sg->on)
        song_start();
}

void looper_song_set(int step, int scene, int bars)
{
    if (step < 0 || step >= LP_SONG_STEPS)
        return;
    LP.song.sc[step] = (uint8_t)lp_clamp(scene, 0, LP_SONG_NONE);
    LP.song.bars[step] = (uint8_t)lp_clamp(bars, 1, 64);
}

void looper_scene_cancel(void)
{
    int i;
    for (i = 0; i < LP_NTRK; i++)
        LP.sc[i].next = -1;
    LP.scene_next = -1;
}

void looper_track_scene(int i, int s)
{
    tscene_t *sc = &LP.sc[i];
    if (s < 0 || s >= LP_SCENES)
        return;
    if (s == sc->cur) {                              /* where it is: its waiting change goes */
        sc->next = -1;
        return;
    }
    if (LP.xport == XP_STOPPED) {
        clip_switch(i, s, 0, 0);
        return;
    }
    sc->next = (int8_t)s;
    sc->at = boundary(LP_BAR, 0);
    sc->align = 1;
}

/* a kept clip out of the array: the clips below it move up into its place */
static void drop_clip(int i, int s)
{
    tscene_t *sc = &LP.sc[i];
    lev_t *ev = LP.t[i].ev;
    lclip_t c = sc->c[s];
    int k, j;
    if (!c.len)
        return;
    for (j = c.off - 1; j >= (int)sc->top; j--)
        ev[j + c.n] = ev[j];
    for (k = 0; k < LP_SCENES; k++)
        if (k != s && sc->c[k].len && sc->c[k].off < c.off)
            sc->c[k].off = (uint16_t)(sc->c[k].off + c.n);
    sc->top = (uint16_t)(sc->top + c.n);
    sc->c[s].off = sc->c[s].n = sc->c[s].len = 0;
}

void looper_scene_clear(int s)
{
    int i, back;
    if (s < 0 || s >= LP_SCENES)
        return;
    for (i = 0; i < LP_NTRK; i++) {
        tscene_t *sc = &LP.sc[i];
        if (sc->cur == s)
            looper_clear(i);
        else
            drop_clip(i, s);
        if (sc->next == s)
            sc->next = -1;
    }
    if (LP.scene_next == s)
        LP.scene_next = -1;
    back = LP.scene_prev;
    if (s == LP.scene && back != s && looper_scene_used(back)) {
        /* the song's scene cleared: back to the one before at once, in time (with a loop still playing elsewhere,
         * or from the bar it's in), not silence */
        int l = lead_track(-1);
        int32_t g = LP.xport == XP_STOPPED ? 0 : LP.gtick < 0 ? 0 : LP.gtick;
        int32_t anchor = l >= 0 ? LP.t[l].anchor : floordiv(g, LP_BAR) * LP_BAR;
        for (i = 0; i < LP_NTRK; i++)
            if (LP.sc[i].cur == s)
                clip_switch(i, back, anchor, g);
        LP.scene_next = -1;
        LP.scene_prev = (uint8_t)s;
        LP.scene = (uint8_t)back;
    }
}

int looper_track_scene_used(int i, int s)
{
    const tscene_t *sc = &LP.sc[i];
    if (s < 0 || s >= LP_SCENES)
        return 0;
    return sc->cur == s ? looper_has_loop(&LP.t[i]) || LP.t[i].state == TS_REC : sc->c[s].len != 0;
}

int looper_scene_used(int s)
{
    int i;
    for (i = 0; i < LP_NTRK; i++)
        if (looper_track_scene_used(i, s))
            return 1;
    return 0;
}

int looper_scenes_in_use(void)
{
    int i, s;
    if (LP.scene || LP.scene_next >= 0)
        return 1;
    for (i = 0; i < LP_NTRK; i++) {
        if (LP.sc[i].cur || LP.sc[i].next >= 0)
            return 1;
        for (s = 0; s < LP_SCENES; s++)
            if (LP.sc[i].c[s].len)
                return 1;
    }
    return 0;
}

/* a block: the changes due in it, each track's at its tick (its loop played up to there first); the position 0 of
 * what comes in: the change (a scene) or the loops' (a track alone, in time) */
static void scene_changes(int32_t g0, int32_t g1, int32_t *from)
{
    int i;
    if (LP.scene_next >= 0 && g1 >= LP.scene_at) {
        if (LP.scene != LP.scene_next)
            LP.scene_prev = LP.scene;
        LP.scene = (uint8_t)LP.scene_next;
        LP.scene_next = -1;
    }
    for (i = 0; i < LP_NTRK; i++) {
        tscene_t *sc = &LP.sc[i];
        track_lp_t *t = &LP.t[i];
        int32_t at = sc->at, anchor = at;
        from[i] = g0;
        if (sc->next < 0 || g1 < at)
            continue;
        if (at > g0 && t->state == TS_PLAY)
            play_track(i, g0, at);
        if (sc->align) {
            int l = lead_track(i);
            if (l >= 0)
                anchor = LP.t[l].anchor;
        }
        clip_switch(i, sc->next, anchor, at);
        from[i] = at;                                /* (a change a 1/32 late: what it missed plays now) */
    }
}

void looper_load_scenes(int song)
{
    int i, s;
    for (i = 0; i < LP_NTRK; i++) {
        tscene_t *sc = &LP.sc[i];
        for (s = 0; s < LP_SCENES; s++)
            sc->c[s].off = sc->c[s].n = sc->c[s].len = 0;
        sc->top = LP_MAXEV;
        sc->cur = (uint8_t)lp_clamp(song, 0, LP_SCENES - 1);
        sc->next = -1;
        sc->align = 0;
        sc->at = 0;
    }
    LP.scene = LP.scene_prev = (uint8_t)lp_clamp(song, 0, LP_SCENES - 1);
    LP.scene_next = -1;
}

void looper_load_track_scene(int i, int cur)
{
    LP.sc[i].cur = (uint8_t)lp_clamp(cur, 0, LP_SCENES - 1);
}

int looper_load_clip(int i, int s, int len, int n)
{
    tscene_t *sc = &LP.sc[i];
    if (s < 0 || s >= LP_SCENES || s == sc->cur || sc->c[s].len || len < LP_BEAT / 2 || len > LP_MAXLEN || n < 0
        || n > sc->top - LP.t[i].nev)
        return 0;
    sc->top = (uint16_t)(sc->top - n);
    sc->c[s].off = sc->top;
    sc->c[s].n = (uint16_t)n;
    sc->c[s].len = (uint16_t)len;
    return 1;
}

void looper_load_clip_event(int i, int s, int k, int tick, int kind, int d1, int d2)
{
    const lclip_t *c = &LP.sc[i].c[s];
    lev_t *e;
    if (s < 0 || s >= LP_SCENES || !c->len || k < 0 || k >= c->n)
        return;
    e = &LP.t[i].ev[c->off + k];
    e->tick = e->etick = (uint16_t)(tick >= 0 && tick < c->len ? tick : 0);
    e->kind = (uint8_t)(kind <= EV_MOD ? kind : EV_PARAM);
    e->d1 = (uint8_t)d1;
    e->d2 = (uint8_t)d2;
    e->born = 1;
    e->dead = 0;
    e->cyc = 0;
}
