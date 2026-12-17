/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the piano (included by synth.c after wave.inc; 17 Dec, a sound check). Modelled, not sampled, Loupe's own
 * code: a note is its strings' partials, each a sine at its own frequency fading at its own rate, set going by the
 * hammer. What the model keeps of a real piano:
 *
 *   the strings   stiff, so each partial sits a little above k x the note, more so up high (tools/gen_piano.py: B);
 *                 the tuning stretched as a tuner sets one (STRETCH: how much of both)
 *   the hammer    felt: harder the faster it comes (velocity), so a soft note is dark and a hard one bright (HARD
 *                 its felt, VEL how much velocity matters); it strikes an eighth or so along the string, so the
 *                 partials near 8, 16, ... are weak (STRIKE moves it)
 *   the decay     each note's fall is two: a quick one, then the long aftersound (PROMPT how much is quick); the
 *                 low partials' strings a hair apart, so they beat (UNISON); higher partials fade faster (BRIGHT:
 *                 less so); DECAY the whole length
 *   the dampers   letting go stops the note (DAMP how fast; the bass slower); the top notes have none, as on a
 *                 piano, and ring on
 *   the board     how well the soundboard sends each pitch out: the deep bass's fundamental is weak, as on a real one
 *   the knock     the hammer's thump and the action's noise (KNOCK)
 *   the lid       open (127) or closing: the highs softened (LID); TONE tilts the whole sound darker or brighter
 *
 * A track's notes share a pool of PN_POOL partials (its engine memory, as every engine's): a note takes up to PARTS,
 * fewer when soft (the quiet ones aren't started); partials that have faded give their place back, and a new note
 * in a full pool takes the quietest. The render runs from flash through a pointer and calls only inline helpers. */

#include "piano_tables.h"

static const ppage_t PAGES_PIANO[2] = {
    {"HAMMER", {
        {"HARD", "HAMMER FELT", PN_HARD, 0, 127, PF_PCT, 0},
        {"STRK", "STRIKE POINT", PN_STRIKE, 0, 127, PF_PCT, 0},
        {"DEC", "DECAY", PN_DECAY, 0, 127, PF_PCT, 0},
        {"DAMP", "DAMPERS", PN_DAMP, 0, 127, PF_PCT, 0},
        {"UNIS", "UNISON DETUNE", PN_UNISON, 0, 127, PF_PCT, 0},
        {"BRIT", "BRIGHT DECAY", PN_BRIGHT, 0, 127, PF_PCT, 0},
        {"KNCK", "KNOCK", PN_KNOCK, 0, 127, PF_PCT, 0},
        {"VEL", "VELOCITY", PN_VEL, 0, 127, PF_PCT, 0},
    }},
    {"STRINGS", {
        {"STRT", "STRETCH", PN_STRETCH, 0, 127, PF_PCT, 0},
        {"PRMT", "PROMPT DECAY", PN_PROMPT, 0, 127, PF_PCT, 0},
        {"SPRD", "STEREO SPREAD", PN_SPREAD, 0, 127, PF_PCT, 0},
        {"PART", "PARTIALS", PN_PARTS, 0, 127, PF_PCT, 0},
        {"TONE", "TONE", PN_TONE, 0, 127, PF_BIP, 0},
        {"LID", "LID (CLOSED .. OPEN)", PN_LID, 0, 127, PF_PCT, 0},
        {"TUNE", "TUNE", PN_TUNE, 0, 48, PF_ST, 0},
        {"VOL", "VOLUME", PN_VOL, 0, 127, PF_PCT, 0},
    }},
};

/*                               HARD STRK DEC DAMP UNIS BRIT KNCK VEL  STRT PRMT SPRD PART TONE LID TUNE VOL */
static const xpreset_t PIANO_PRESETS[] = {
    {"GRAND",         {64, 64, 64, 80, 30, 64, 50, 110,      64, 90, 64, 127, 64, 127, 24, 100}},
    {"MELLOW GRAND",  {30, 70, 70, 74, 28, 50, 36, 104,      64, 96, 64, 127, 46, 127, 24, 112}},
    {"BRIGHT GRAND",  {100, 54, 60, 84, 32, 80, 60, 112,     70, 86, 64, 127, 84, 127, 24, 88}},
    {"UPRIGHT",       {72, 60, 44, 70, 52, 52, 70, 108,      100, 94, 40, 110, 56, 104, 24, 100}},
    {"HONKY TONK",    {96, 56, 40, 76, 104, 70, 64, 100,     90, 80, 50, 100, 70, 112, 24, 92}},
};
#define PIANO_NPRESET ((int)(sizeof PIANO_PRESETS / sizeof PIANO_PRESETS[0]))

#define PN_POOL 160              /* partials a track (the most it plays at once: its cost) */
#define PN_NV 16                 /* notes a track (the partials are the real limit) */
#define PN_NONE 0xFF
#define PN_TWINS 8               /* partials 1 .. 8: a beating, quickly falling twin beside each (18 Dec: was 5) */
#define PN_AMIN 1000             /* a partial quieter than this (Q23 of a sine: ~ -78 dB) gives its place back */
#define PN_ROOM 40               /* partials kept free (or fading out) for the next notes */
typedef struct {
    uint32_t ph, inc;
    int32_t a;                   /* its amplitude, Q23 of a sine (Q15 << 8) */
    uint16_t k;                  /* its fall a block, Q16 */
    uint8_t next, rsv;           /* the next of its note's (or of the free ones); rsv: fading out to make room */
} pnp_t;
typedef struct {
    int32_t lvl;                 /* its partials' amplitudes summed at the last block (the quietest is stolen) */
    uint32_t age;
    int16_t gl, gr;              /* its place in the stereo field (Q14) */
    uint8_t note, gate, live, head;
    int16_t att, atts;           /* the felt's contact: the strike rises over ~1 ms (hard) .. 4 ms (soft), Q15 */
} pnv_t;
typedef struct {
    pnp_t q[PN_POOL];
    pnv_t v[PN_NV];
    uint8_t free, nfree, nfading, rsv;
    int32_t pa[PN_KMAX + 1];     /* a note's start: its partials' levels and steps (here, not on the stack) */
    uint32_t pinc[PN_KMAX + 1];
    int32_t nz, nenv, nlp, nlp2, nk, ns, nthump;   /* the knock: noise, its envelope, two low-passes, ... */
    uint32_t clock;
} piano_part_t;

static piano_part_t *piano_of(int p);    /* synth.c: the part's engine memory */

/* 2^(c8 / 9600): c8 in 1/8 cents, Q30 (64 bits: up to many octaves) */
static inline __attribute__((always_inline)) uint64_t pn_exp2(int32_t c8)
{
    int32_t o = c8 >= 0 ? c8 / 9600 : -((-c8 + 9599) / 9600);
    int64_t z = (int64_t)((c8 - o * 9600) * 77527);           /* (frac / 9600) x ln 2, Q30 */
    int64_t r = 213044;                                         /* 1/5040 */
    r = ((r * z) >> 30) + 1491308;                              /* 1/720 */
    r = ((r * z) >> 30) + 8947849;                              /* 1/120 */
    r = ((r * z) >> 30) + 44739243;                             /* 1/24 */
    r = ((r * z) >> 30) + 178956971;                            /* 1/6 */
    r = ((r * z) >> 30) + 536870912;                            /* 1/2 */
    r = ((r * z) >> 30) + 1073741824;
    r = ((r * z) >> 30) + 1073741824;
    return o >= 0 ? (uint64_t)r << (o > 20 ? 20 : o) : (uint64_t)r >> (-o > 40 ? 40 : -o);
}

/* a table's value between its points: t[i] at x = i x step */
static inline __attribute__((always_inline)) int32_t pn_lerp(const uint16_t *t, int n, int32_t x, int32_t step)
{
    int32_t i, f;
    if (x <= 0)
        return t[0];
    i = x / step;
    if (i >= n - 1)
        return t[n - 1];
    f = x - i * step;
    return t[i] + (t[i + 1] - t[i]) * f / step;
}

/* a fall of sig (per second, Q16) as a factor a block, Q16: e^-x, x = sig / (blocks a second) (no 64-bit division:
 * the keyboard's code has none) */
static inline __attribute__((always_inline)) uint32_t pn_fall(int32_t sig)
{
    int32_t x = sig / (LP_SR / LP_BLOCK);        /* Q16 a block */
    int64_t k;
    if (x >= 40000)
        return 16384u;
    k = 65536 - x + (((int64_t)x * x) >> 17) - (int32_t)((((int64_t)x * x * x) >> 32) / 6);
    return k < 16384 ? 16384u : k > 65535 ? 65535u : (uint32_t)k;
}

static void piano_reset(int p)
{
    piano_part_t *pp = piano_of(p);
    int i;
    lp_memset(pp, 0, sizeof *pp);
    for (i = 0; i < PN_POOL; i++)
        pp->q[i].next = (uint8_t)(i + 1 < PN_POOL ? i + 1 : PN_NONE);
    pp->free = 0;
    pp->nfree = PN_POOL;
    for (i = 0; i < PN_NV; i++)
        pp->v[i].head = PN_NONE;
    pp->nz = 0x2545F491;
}

static void pn_release_list(piano_part_t *pp, uint8_t h)
{
    while (h != PN_NONE) {
        uint8_t nx = pp->q[h].next;
        if (pp->q[h].rsv)
            pp->nfading--;
        pp->q[h].next = pp->free;
        pp->free = h;
        pp->nfree++;
        h = nx;
    }
}

/* make room: give back every partial quieter than a threshold, raised until `need` are free (or nothing's quiet) */
#ifdef PN_STATS
int pn_stat_trims, pn_stat_steals, pn_stat_short, pn_stat_maxth;
#endif
static void pn_trim(piano_part_t *pp, int need)
{
    int32_t th = PN_AMIN * 4;
    int j;
#ifdef PN_STATS
    pn_stat_trims++;
#endif
    while (pp->nfree < need && th <= PN_AMIN * 64) {
        for (j = 0; j < PN_NV; j++) {
            pnv_t *v = &pp->v[j];
            uint8_t h = v->head, prev = PN_NONE;
            if (!v->live)
                continue;
            while (h != PN_NONE) {
                uint8_t nx = pp->q[h].next;
                if (pp->q[h].a < th) {
                    if (pp->q[h].rsv)
                        pp->nfading--;
                    if (prev == PN_NONE)
                        v->head = nx;
                    else
                        pp->q[prev].next = nx;
                    pp->q[h].next = pp->free;
                    pp->free = h;
                    pp->nfree++;
                } else {
                    prev = h;
                }
                h = nx;
            }
            if (v->head == PN_NONE)
                v->live = 0;
        }
        th <<= 2;
    }
#ifdef PN_STATS
    if ((th >> 2) > pn_stat_maxth)
        pn_stat_maxth = th >> 2;
#endif
}

static void piano_note(int p, int note, int vel, int on)
{
    piano_part_t *pp = piano_of(p);
    const int16_t *m = trk[p].p;
    pnv_t *v;
    int j, k, best = -1, kmax, ni, h_q8, n_tw;
    int32_t vg, str8, fc8, fca8, beta, tune8, unis8, tone, base_a, prompt, dec_q8, brt_q8, pitch0;
    uint32_t inc0, lim, lastp = PN_NONE;
    note = lp_clamp(note, 0, 127);
    if (!on) {                                   /* the dampers (none from F6 up) */
        int32_t sd, tdm;
        if (note >= 89)
            return;
        tdm = (int32_t)((2000 * pn_exp2(-(m[PN_DAMP] * 9600 * 464 / 100) / 127)) >> 30);   /* 2 s .. 80 ms */
        sd = 452722688 / (tdm > 40 ? tdm : 40);  /* 6.908 / T60, Q16 */
        if (note < 48)
            sd = sd / 3;                         /* (the bass's dampers take longer) */
        for (j = 0; j < PN_NV; j++) {
            uint8_t h;
            v = &pp->v[j];
            if (!v->live || v->note != note)    /* (a note struck again: its earlier strike too) */
                continue;
            v->gate = 0;
            for (h = v->head; h != PN_NONE; h = pp->q[h].next) {
                pnp_t *q = &pp->q[h];
                int32_t f = (int32_t)(((uint64_t)q->inc * LP_SR) >> 32);   /* Hz: the felt stops high partials sooner */
                int64_t sdf = (int64_t)sd + (int64_t)(sd / 2000) * f;
                uint32_t kd = pn_fall(sdf > 0x7FFFFFFF ? 0x7FFFFFFF : (int32_t)sdf);
                if (kd < q->k)
                    q->k = (uint16_t)kd;
            }
        }
        return;
    }
    for (j = 0; j < PN_NV; j++) {                /* struck again while it rings: the hammer stops half of it */
        uint8_t h;
        v = &pp->v[j];
        if (!v->live || v->note != note)
            continue;
        v->gate = 0;
        for (h = v->head; h != PN_NONE; h = pp->q[h].next)
            pp->q[h].a >>= 1;
    }
    for (j = 0; j < PN_NV; j++)                  /* a free note, else the quietest */
        if (!pp->v[j].live) {
            best = j;
            break;
        }
    if (best < 0) {
        int32_t lo = 0x7FFFFFFF;
        for (j = 0; j < PN_NV; j++)
            if (pp->v[j].lvl < lo) {
                lo = pp->v[j].lvl;
                best = j;
            }
        pn_release_list(pp, pp->v[best].head);
#ifdef PN_STATS
        pn_stat_steals++;
#endif
    }
    v = &pp->v[best];
    v->head = PN_NONE;
    v->note = (uint8_t)note;
    v->gate = 1;
    v->live = 0;                                 /* (live once its partials are in: pn_trim leaves it alone till then) */
    v->lvl = 0;
    v->age = ++pp->clock;
    {                                            /* its place: low notes left, high right (the player's side) */
        int32_t sp = m[PN_SPREAD], pan = 0x20000000 + (note - 64) * sp / 127 * (0x14000000 / 64);
        v->gr = (int16_t)((sine_i((uint32_t)pan) * 23170) >> 15);
        v->gl = (int16_t)((sine_i((uint32_t)pan + 0x40000000u) * 23170) >> 15);
    }
    ni = lp_clamp(note, PN_LO, PN_HI) - PN_LO;
    vel = lp_clamp(vel, 1, 127);
    v->att = 0;
    v->atts = (int16_t)(32767 * 726 / (1000 + (127 - vel) * 3000 / 127));
    vg = vel_gain(vel, m[PN_VEL]);
    h_q8 = lp_clamp(vel * 2 * (32 + m[PN_HARD]) / 96, 0, 400);   /* the felt's hardness at this speed */
    tune8 = (m[PN_TUNE] - 24) * 800;
    str8 = PN_STR8[ni] * m[PN_STRETCH] / 64;
    pitch0 = note * 800 + str8 + tune8;          /* the note, 1/8 cents above MIDI 0 */
    /* the felt's corner: its contact lasts a millisecond or two, so the partials above the first few fall away fast,
     * more so when soft (18 Dec: was 2 .. 12 x the note, a pick more than a hammer: it sounded like the guitar) */
    fc8 = pitch0 + 5760 + h_q8 * 9600 * 14 / 2560;    /* 1.5 x the note (soft) .. 2.5 (medium) .. 4 (hard) ... */
    fca8 = 44281 - 3840 + h_q8 * 9600 * 16 / 2560;   /* ... and in the bass, 150 Hz .. 600 Hz */
    if (fc8 < fca8)
        fc8 = fca8;
    beta = (int32_t)(0x80000000u / (uint32_t)(65 + m[PN_STRIKE] * 50 / 127) * 10u);   /* pi / (6.5 .. 11.5) */
    unis8 = m[PN_UNISON] * m[PN_UNISON] * 192 / 16129;   /* 0 .. 24 cents (in 1/8 cents) */
    tone = m[PN_TONE] - 64;
    prompt = m[PN_PROMPT] * 32767 / 127;
    dec_q8 = (int32_t)(pn_exp2((64 - m[PN_DECAY]) * 9600 * 2 / 64) >> 22);   /* 1/4 .. 4 x the fall, Q8 */
    brt_q8 = (int32_t)(pn_exp2((64 - m[PN_BRIGHT]) * 9600 * 2 / 64) >> 22);
    kmax = 12 + m[PN_PARTS] * (PN_KMAX - 12) / 127;
    base_a = (int32_t)(((int64_t)vg * (m[PN_VOL] + 16) * 90) >> 14);   /* the loudest partial's level, Q15-ish */
    inc0 = xe_pinc(note * 16);
    lim = (uint32_t)(((uint64_t)19000 << 32) / LP_SR);   /* partials above ~19 kHz: none */
    n_tw = 0;
    {
        int32_t *pa = pp->pa, peak = 0, floor_a;
        uint32_t *pinc = pp->pinc;
        int kn = 0;
        for (k = 1; k <= kmax; k++) {            /* each partial's pitch and level ... */
            int32_t c8 = str8 + tune8 + PN_INH8[ni][k - 1] * m[PN_STRETCH] / 64, p8, a, board, ham, comb, tl;
            uint64_t inc = ((uint64_t)inc0 * (uint32_t)k * pn_exp2(c8)) >> 30;
            if (inc >= lim)
                break;
            p8 = note * 800 + c8 + PN_LOGK8[k];
            board = pn_lerp(PN_BOARD, 136, p8, 800);
            ham = pn_lerp(PN_HAM, 121, p8 - fc8 + 48000, 800);
            comb = sine_i((uint32_t)beta * (uint32_t)k);
            comb = 18022 + (((comb < 0 ? -comb : comb) * 14745) >> 15);   /* (the hammer is wide: a shallow dip) */
            tl = (int32_t)(pn_exp2(tone * (p8 - 57600) / 128) >> 15);   /* TONE: +-3 dB an octave about 1 kHz, Q15 */
            if (m[PN_LID] < 127)                 /* LID: closing it, a gentle low-pass from ~20 down to ~2 kHz */
                tl = (int32_t)(((int64_t)tl * pn_lerp(PN_HAM, 121, p8 - (95 + m[PN_LID] * 40 / 127) * 800 + 48000, 800)
) >> 15);
            a = (int32_t)(((int64_t)base_a * board) >> 15);
            a = (int32_t)(((int64_t)a * ham) >> 15);
            a = (int32_t)(((int64_t)a * comb) >> 15);
            a = (int32_t)(((int64_t)a * PN_TILT[k]) >> 15);
            a = (int32_t)(((int64_t)a * (tl > 131072 ? 131072 : tl)) >> 15);
            pa[k] = a;
            pinc[k] = (uint32_t)inc;
            if (a > peak)
                peak = a;
            kn = k;
        }
        floor_a = peak / 200 > 12 ? peak / 200 : 12;   /* ... and only those within ~46 dB of its loudest start */
        for (k = 1; k <= kn; k++) {
            int32_t a = pa[k];
            uint32_t inc = pinc[k];
            int32_t f, sig, sigf;
            int tw;
            if (a < floor_a)
                continue;
            f = (int32_t)(((uint64_t)inc * LP_SR) >> 32);
            sigf = (((f * f / 1000) * 26) >> 4) * brt_q8 >> 4;   /* the higher, the faster: b3 f^2 (b3 ~ 4e-7) */
            sig = (int32_t)(PN_SIG0[ni] * dec_q8 >> 8);
            for (tw = 0; tw < (k <= PN_TWINS && prompt ? 2 : 1); tw++) {
                pnp_t *q;
                uint8_t h;
                int32_t at = a;
                if (!pp->nfree)
                    pn_trim(pp, 4);
                if (!pp->nfree) {
#ifdef PN_STATS
                    pn_stat_short++;
#endif
                    break;
                }
                h = pp->free;
                q = &pp->q[h];
                pp->free = q->next;
                pp->nfree--;
                q->rsv = 0;
                if (k <= PN_TWINS && prompt) {
                    if (!tw) {                   /* the aftersound: slow */
                        at = (int32_t)(((int64_t)a * (32767 - prompt)) >> 15);
                        q->k = (uint16_t)pn_fall(sig + sigf);
                        q->inc = inc;
                    } else {                     /* the prompt sound: quick, a little off (they beat) */
                        at = (int32_t)(((int64_t)a * prompt) >> 15);
                        q->k = (uint16_t)pn_fall(sig * 4 + sigf);
                        q->inc = (uint32_t)(((uint64_t)inc * pn_exp2(k & 1 ? unis8 : -unis8)) >> 30);
                        n_tw++;
                    }
                } else {
                    q->k = (uint16_t)(pn_fall(sig * 8 / 5 + sigf));   /* (the upper partials: one fall, between) */
                    q->inc = inc;
                }
                q->a = at << 8;
                v->lvl += at;
                q->ph = 0;
                q->next = PN_NONE;
                if (lastp == PN_NONE)
                    v->head = h;
                else
                    pp->q[lastp].next = h;
                lastp = h;
            }
        }
    }
    if (v->head == PN_NONE)
        return;
    v->live = 1;
    {                                            /* the knock: the hammer's thump and the action */
        int32_t kn = (int32_t)(((int64_t)vg * m[PN_KNOCK]) >> 7) * 3 / 4;
        if (kn > pp->nenv)
            pp->nenv = kn;
        pp->nk = 2 + vel / 24;                   /* a felt's thud, a little brighter when hard (not a pick's click) */
        pp->ns = note < 48 ? 9 : note < 72 ? 8 : 7;
        pp->nthump = note < 60 ? 24 - (note - 21) / 2 : 4;
    }
}

static void piano_all_off(int p)
{
    piano_reset(p);
}

static int piano_voices(int p)
{
    piano_part_t *pp = piano_of(p);
    int j, n = 0;
    for (j = 0; j < PN_NV; j++)
        n += pp->v[j].live;
    return n;
}

static void piano_render(int p, int32_t *L, int32_t *R)
{
    piano_part_t *pp = piano_of(p);
    int32_t vb[LP_BLOCK], i, j;
    for (j = 0; j < PN_NV; j++) {
        pnv_t *v = &pp->v[j];
        uint8_t h, prev = PN_NONE;
        int32_t lvl = 0, gl, gr;
        if (!v->live)
            continue;
        lp_memset(vb, 0, sizeof vb);
        h = v->head;
        while (h != PN_NONE) {
            pnp_t *q = &pp->q[h];
            uint8_t nx = q->next;
            int32_t a0 = q->a, a1 = (int32_t)(((int64_t)a0 * q->k) >> 16), da, amp;
            uint32_t ph, inc;
            if (a1 < PN_AMIN || (a1 >> 8) < (v->lvl >> 10)) {   /* faded (or ~60 dB under its note): its place back */
                if (q->rsv)
                    pp->nfading--;
                if (prev == PN_NONE)
                    v->head = nx;
                else
                    pp->q[prev].next = nx;
                q->next = pp->free;
                pp->free = h;
                pp->nfree++;
                h = nx;
                continue;
            }
            q->a = a1;
            lvl += a1 >> 8;
            da = (a1 - a0) >> 5;
            amp = a0;
            ph = q->ph;
            inc = q->inc;
            for (i = 0; i < LP_BLOCK; i++) {
                amp += da;
                vb[i] += (sine_i(ph) * (amp >> 8)) >> 15;
                ph += inc;
            }
            q->ph = ph;
            prev = h;
            h = nx;
        }
        v->lvl = lvl;
        if (v->head == PN_NONE) {
            v->live = 0;
            continue;
        }
        if (v->att < 32767) {                    /* the strike's rise */
            int32_t a0 = v->att, a1 = a0 + v->atts > 32767 ? 32767 : a0 + v->atts;
            v->att = (int16_t)a1;
            for (i = 0; i < LP_BLOCK; i++)
                vb[i] = (int32_t)(((int64_t)vb[i] * (a0 + (((a1 - a0) * i) >> 5))) >> 15);
        }
        gl = v->gl;
        gr = v->gr;
        for (i = 0; i < LP_BLOCK; i++) {
            L[i] += ((vb[i] >> 2) * gl) >> 12;
            R[i] += ((vb[i] >> 2) * gr) >> 12;
        }
    }
    if (pp->nfree + pp->nfading < PN_ROOM) {    /* room for the next notes: the quietest few fade out in ~10 ms */
        uint8_t pick[6];
        int32_t pa[6], np = 0, x, y;
        for (j = 0; j < PN_NV; j++) {
            uint8_t h;
            if (!pp->v[j].live)
                continue;
            for (h = pp->v[j].head; h != PN_NONE; h = pp->q[h].next) {
                int32_t a = pp->q[h].a;
                if (pp->q[h].rsv)
                    continue;
                if (np < 6) {
                    pick[np] = h;
                    pa[np++] = a;
                } else {
                    for (x = 0, y = 1; y < 6; y++)   /* the loudest of the six picked gives way */
                        if (pa[y] > pa[x])
                            x = y;
                    if (a < pa[x]) {
                        pick[x] = h;
                        pa[x] = a;
                    }
                }
            }
        }
        for (x = 0; x < np && pp->nfree + pp->nfading < PN_ROOM; x++) {
            pp->q[pick[x]].rsv = 1;
            pp->q[pick[x]].k = 40000;            /* (-4.3 dB a block) */
            pp->nfading++;
        }
    }
    if (pp->nenv) {                              /* the knock: noise, a bright part and a low thump */
        int32_t e = pp->nenv, lp = pp->nlp, lp2 = pp->nlp2, kk = pp->nk, s = pp->ns, th = pp->nthump;
        for (i = 0; i < LP_BLOCK && e; i++) {
            int32_t nn = (int32_t)noise32(&pp->nz) >> 17, o;
            lp += ((nn - lp) * kk) >> 5;
            lp2 += ((lp - lp2) * 1) >> 6;        /* (~110 Hz) */
            o = (int32_t)(((int64_t)(lp + lp2 * th) * e) >> 17);
            L[i] += o;
            R[i] += o;
            e -= (e >> s) + 1;
            if (e < 0)
                e = 0;
        }
        pp->nenv = e;
        pp->nlp = e ? lp : 0;
        pp->nlp2 = e ? lp2 : 0;
    }
}
