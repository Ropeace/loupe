/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the PERC kit's hand percussion (5 Dec; included by drums.inc after drum_voice.c). The drum machine's voices
 * the kit used were far from the instruments; these are built after the instruments themselves:
 *  - STRUCK: congas, bongos, timbales, cowbell, agogos, clave, woodblock, triangle. Up to six decaying modes,
 *    two-pole resonators at the instrument's partials (a membrane's Bessel ratios, a bar's, a bell's), driven by the
 *    strike: a raised-cosine pulse, long for a soft hand (it reaches only the low modes: darker), short for a stick
 *    or a hard hit (brighter). A membrane's pitch starts a little high and settles (the skin stretched by the hit);
 *    the slap, the stick's click, a shell's ring come from a noise burst, through a band of their own or straight out.
 *  - BEADS: the shaker and the tambourine. Beads and jingles collide at random while the shake's energy dies away
 *    (Perry Cook's PhISEM): each collision a burst of noise, heard through the shell's or the jingles' resonances;
 *    the tambourine's skin is struck as well.
 *  - WASH: the splash, a cymbal: noise dying away through bands spread like a cymbal's partials, its crack on top.
 *  - CLAP: three pairs of hands a few milliseconds apart (as a few people clapping), through the bands of cupped hands.
 * Each hit varies a little (the strike's length, the slap, the timing), as a player's hits do, and a harder hit is
 * brighter as well as louder. TONE: the strike (STRUCK) or the bands (the others); EXTRA: the noise (STRUCK: the slap,
 * the click), the beads' number, the wash, the clap's spread; DECAY scales every decay.
 * Integer maths: resonators in Q28 (64-bit products), their coefficients from a Q29 sine and cosine and a Q30 pole
 * radius, worked out when a parameter moves; the membranes' pitch glide moves the first two modes a block at a time. */

enum { HT_CONGA = 0xC0, HT_BONGO, HT_TIMBAL, HT_COWBELL, HT_AGOGO, HT_CLAVE, HT_WOOD, HT_TRIANGLE, HT_SHAKER, HT_TAMB,
       HT_SPLASH, HT_CLAP, HT_TOM, HT_CRASH, HT_END };
#define HAND_TYPE(t) ((uint32_t)(t) - HT_CONGA < (uint32_t)(HT_END - HT_CONGA))
enum { HMOD_STRUCK, HMOD_BEADS, HMOD_WASH, HMOD_CLAP, HMOD_SAMPLE };
#include "crash_sample.h"                        /* (SAMPLE: the crash, modelled offline, tools/gen_crash.py) */
#define HM 6
#define H_ONE29 (1 << 29)
#define H_ONE30 (1 << 30)

typedef struct {
    uint8_t model, nm, mask;     /* the modes, and which take the noise (the others the strike) */
    uint16_t f0;                 /* the first mode, Hz */
    uint16_t ratio[HM];          /* each mode's frequency / f0, x 1000 */
    uint16_t tau[HM];            /* each mode's decay to 1/e, 0.1 ms */
    uint16_t amp[HM];            /* Q15 */
    uint16_t strike;             /* the strike pulse at TONE 64, us (0: none) */
    uint16_t noise, direct;      /* the noise into its modes, and straight out, at EXTRA 64 (Q15) */
    uint16_t ntau, ntau2;        /* the noise's decay (BEADS: the shake's energy; CLAP: a burst), and a second
                                  * (BEADS: a collision's sound; CLAP: the tail), 0.1 ms */
    uint16_t nobj;               /* BEADS: collisions a sample, in 1024ths, at EXTRA 64; CLAP: the hands' spacing, 0.1 ms */
    uint8_t glide, gtau;         /* a membrane's pitch at the hit above its rest (1/10 %), and how fast it settles (ms) */
    uint16_t out;                /* the output gain, Q12 */
    const char *extra, *extra_full;
    uint8_t strokes;             /* BEADS: two strokes by velocity (the shaker: forward hard, back soft) */
} hand_def_t;

/* the designs. The membranes' modes: 1, 1.59, 2.14, 2.30, 2.65, 2.92 (a stretched circular membrane), the
 * fundamental the longest by far; a band of noise above for the slap. Wood and metal: their measured partials,
 * roughly (cowbell, agogo: bell-like; triangle: a bent bar's 1, 2.76, 5.40, 8.93, each pair a little apart so it
 * shimmers; clave and woodblock: one strong mode and a few short ones) */
static const hand_def_t H_DEF[HT_END - HT_CONGA] = {
    /* CONGA: 196 Hz open tone, ~0.4 s, a hand's strike (1.8 ms), a slap band near 2.2 kHz */
    {HMOD_STRUCK, 6, 1u << 5, 196, {1000, 1590, 2140, 2300, 2650, 11000}, {1600, 700, 500, 400, 300, 5},
     {32767, 15000, 11000, 8000, 6000, 32767}, 1800, 9000, 1200, 70, 0, 0, 45, 35, 1450, "SLAP", "SLAP", 0},
    /* BONGO: 380 Hz, shorter and brighter, a quicker hand (0.9 ms), the slap near 2.9 kHz */
    {HMOD_STRUCK, 6, 1u << 5, 380, {1000, 1590, 2140, 2650, 2920, 7500}, {900, 400, 280, 220, 180, 4},
     {32767, 19000, 14000, 10000, 7000, 32767}, 900, 11000, 1500, 50, 0, 0, 60, 25, 1350, "SLAP", "SLAP", 0},
    /* TIMBAL: 330 Hz under a stick (0.3 ms), the steel shell ringing near 2.3 and 3.2 kHz */
    {HMOD_STRUCK, 6, 3u << 4, 330, {1000, 1590, 2140, 2650, 6900, 9700}, {2200, 1100, 750, 500, 2200, 1800},
     {32767, 22000, 16000, 11000, 9000, 7000}, 300, 7000, 2500, 60, 0, 0, 25, 20, 1150, "SHELL", "SHELL RING", 0},
    /* COWBELL: 680 Hz and its five partials, a stick, dry */
    {HMOD_STRUCK, 6, 0, 680, {1000, 1480, 2020, 2730, 3610, 4470}, {1300, 900, 600, 450, 320, 250},
     {32767, 26000, 18000, 13000, 8000, 5000}, 150, 0, 2500, 25, 0, 0, 0, 0, 1050, "CLICK", "CLICK", 0},
    /* AGOGO: a cone bell at 660 Hz, ringing, its partner a beat apart */
    {HMOD_STRUCK, 6, 0, 660, {1000, 1007, 2320, 3970, 5350, 6950}, {3500, 3200, 1500, 800, 500, 350},
     {26000, 13000, 16000, 10000, 6500, 3300}, 120, 0, 2000, 20, 0, 0, 0, 0, 1100, "CLICK", "CLICK", 0},
    /* CLAVE: rosewood at 2.45 kHz, one strong short mode */
    {HMOD_STRUCK, 3, 0, 2450, {1000, 2740, 5120}, {600, 220, 100}, {32767, 6500, 2600}, 120, 0, 2500, 15, 0, 0, 0, 0,
     1700, "CLICK", "CLICK", 0},
    /* WOODBLOCK: a hollow block at 1.15 kHz */
    {HMOD_STRUCK, 4, 0, 1150, {1000, 2120, 3360, 4900}, {450, 250, 150, 90}, {32767, 15000, 10000, 5000}, 180, 0,
     3000, 20, 0, 0, 0, 0, 1400, "CLICK", "CLICK", 0},
    /* TRIANGLE: a bent steel bar at 1.25 kHz, its modes in close pairs, seconds long, a metal beater */
    {HMOD_STRUCK, 6, 0, 1250, {1000, 1004, 2756, 2765, 5404, 8933}, {14000, 13000, 9500, 8500, 6000, 3500},
     {20000, 13000, 23000, 13000, 13000, 6500}, 60, 0, 1500, 10, 0, 0, 0, 0, 700, "CLICK", "CLICK", 0},
    /* SHAKER: beads in a shell, bands near 4.8 and 9 kHz, a shake ~60 ms; two strokes (velocity 75 and up: forward,
     * the beads hitting the far wall at once, bright and short; below: back, a swell as they roll, darker, longer) */
    {HMOD_BEADS, 2, 3u, 4800, {1000, 1900}, {4, 3}, {32767, 22000}, 0, 32767, 0, 600, 30, 60, 0, 0, 1150, "BEADS",
     "BEADS", 1},
    /* TAMBOURINE: jingles near 2.3, 5.6 and 8.1 kHz (bands ~30 Hz wide: rough, not whistling) rattling ~0.15 s.
     * (9 Dec: its skin, struck at 260 Hz, the 4th mode, left out: Marius heard it as a second, low sound) */
    {HMOD_BEADS, 3, 7u, 2300, {1000, 2435, 3522, 113}, {150, 120, 100, 700}, {14000, 26000, 22000, 6000}, 1500,
     16000, 0, 1500, 60, 45, 0, 0, 9000, "JINGL", "JINGLES", 0},
    /* SPLASH: a small cymbal, noise through bands from 3.1 kHz, ~0.5 s, its crack straight out */
    {HMOD_WASH, 6, 63u, 3100, {1000, 1390, 1810, 2320, 2870, 3550}, {40, 35, 30, 28, 25, 22},
     {32767, 30000, 27000, 24000, 21000, 18000}, 0, 20000, 6000, 5000, 0, 0, 0, 0, 3200, "WASH", "WASH", 0},
    /* CLAP: hands cupped, bands near 1.05, 2.2 and 3.6 kHz, three claps ~8 ms apart, a short tail */
    {HMOD_CLAP, 3, 7u, 1050, {1000, 2100, 3430}, {7, 6, 5}, {32767, 20000, 8000}, 0, 32767, 0, 45, 300, 80, 0,
     0, 3200, "SPRD", "SPREAD", 0},
    /* TOM (9 Dec, the BASIC kit's three: the drum machine's were "too muffled", nothing above 1 kHz): an open
     * 12-inch tom, 128 Hz, its batter head's modes ringing ~0.45 s (the overtones shorter), a stick's quick strike
     * (0.35 ms: every mode, bright), its crack a short band near 3.3 kHz and straight out, the head pulled ~11 %
     * sharp by the hit and settling in ~60 ms */
    {HMOD_STRUCK, 6, 1u << 5, 128, {1000, 1590, 2140, 2650, 5400, 26000}, {4500, 1600, 1000, 700, 180, 12},
     {32767, 20000, 15000, 11000, 9000, 32767}, 300, 30000, 32767, 55, 0, 0, 110, 60, 1150, "STICK", "STICK", 0},
    /* CRASH (9 Dec, every kit's: the drum machine's metal squares were "awful", and six resonances a sound made only
     * filtered hiss): a 16-inch crash modelled on the computer (thousands of beating partials, tools/gen_crash.py),
     * played as a recording. TUNE its speed, TONE how bright (a soft hit darker still), DECAY under the middle
     * shortens it */
    {HMOD_SAMPLE, 0, 0, 0, {0}, {0}, {0}, 0, 0, 0, 0, 0, 0, 0, 0, 2470, "-", "-", 0},
};

typedef struct {
    union {
        struct {
            int32_t a1[HM], a2[HM];                    /* the resonators: y = a1 y1 - a2 y2 + g x (Q28, Q28, Q15; y
                                                        * x 256) */
        };
        struct {                                       /* SAMPLE: the player */
            uint32_t sp_pos, sp_step;                  /* where between the two decoded samples (Q16), the step (Q16) */
            int32_t sp_dec, sp_pred, sp_idx;           /* decoded so far, the ADPCM predictor and step index */
            int32_t sp_prev, sp_cur;                   /* the decoded samples either side */
            int32_t sp_lp, sp_lpk;                     /* the low-pass (a soft hit, TONE): its state, coefficient Q15 */
            int32_t sp_fade, sp_fk;                    /* DECAY under the middle: the fade (Q15), its step a block (Q16) */
            int32_t sp_last;                           /* the last output (struck again: the step falls away) */
        };
    };
    int32_t g[HM], y1[HM], y2[HM];
    int32_t gc[2], gs[2], gr[2], gw[2];                /* STRUCK: the first two modes' cos, sin (Q29), radius (Q30),
                                                        * w (Q29), for the glide; CLAP: the 2nd and 3rd claps' times
                                                        * (gw, samples) and levels (gc, Q15) */
    int32_t env, env2, nk, nk2, ng, dg;                /* the noise's envelopes (Q15) and decays (Q15 a sample); the
                                                        * noise into the modes and straight out (Q15) */
    uint32_t rng, n, gl, kbg;                          /* gl: the glide left (Q16 of w), kbg its decay a block (Q16) */
    uint32_t pinc;                                     /* the strike's phase a sample (Q32 of the pulse) */
    uint16_t plen, len, pk;                            /* the strike at rest (samples), this hit's and its peak */
    uint16_t nobj, outg, glide;                        /* BEADS: collisions (1024ths); CLAP: spacing; out Q12; glide */
    uint8_t type, model, nm, mask, trig, live, vel, strokes;
} hand_t;

/* cos and sin of w (Q29 radians, 0 .. 1.8): their series in Q29, 14 terms deep (setup only) */
/* (no 64-bit division on the chip: each step's 1/D as a Q32 reciprocal) */
static int32_t h_series(int32_t w, const uint32_t *rd)
{
    int64_t x2 = ((int64_t)w * w) >> 29, t = H_ONE29;
    int i;
    for (i = 0; i < 7; i++)
        t = H_ONE29 - ((((x2 * t) >> 29) * (int64_t)rd[i]) >> 32);
    return (int32_t)t;
}
static int32_t h_cos(int32_t w)
{
    static const uint32_t R[7] = {23598721u, 32537631u, 47721859u, 76695845u, 143165577u, 357913941u, 2147483648u};
    return h_series(w, R);                       /* 2^32 / 182, 132, 90, 56, 30, 12, 2 */
}
static int32_t h_sin(int32_t w)
{
    static const uint32_t R[7] = {20452225u, 27531842u, 39045157u, 59652324u, 102261126u, 214748365u, 715827883u};
    return (int32_t)(((int64_t)h_series(w, R) * w) >> 29);   /* 2^32 / 210, 156, 110, 72, 42, 20, 6 */
}
/* the pole's radius for a decay to 1/e in tau (0.1 ms): e^(-1 / (tau fs)), Q30 */
static int32_t h_radius(uint32_t tau)
{
    int64_t x = (int64_t)(243478872u / (tau ? tau : 1u)), x2, x3, x4;   /* 1 / (tau fs), Q30: 10^4 2^30 / 44100 / tau */
    if (x > H_ONE30 / 2)
        x = H_ONE30 / 2;
    x2 = (x * x) >> 30;
    x3 = (x2 * x) >> 30;
    x4 = (x3 * x) >> 30;
    return (int32_t)(H_ONE30 - x + (x2 >> 1) - ((x3 * 715827883) >> 32) + ((x4 * 178956971) >> 32));   /* (/6, /24 as Q32) */
}
/* (the hand voices' own copies of drum_voice.c's dv_exp2, dv_k, dv_kb: those are the render's, in RAM, and code in
 * flash may not call what the render calls, tools/build_fw.py) */
static uint32_t h_exp2(uint32_t x)               /* 2^(x / 4096), 0 <= x < 16 * 4096, Q16 */
{
    uint32_t f = x & 4095u, m;
    m = 65536u + ((f * (45594u + ((f * (14851u + ((f * 5092u) >> 12))) >> 12))) >> 12);
    return m << (x >> 12);
}
static uint32_t h_k(uint32_t us)                 /* tau (us) -> a decay a sample, Q15 */
{
    uint32_t x = 743039u / (us | 1u);
    return x >= 32768u ? 0u : 32768u - x + ((x * x) >> 16);
}
static uint32_t h_kb(uint32_t us)                /* tau (us) -> a decay a block of CTL, Q16 */
{
    uint32_t x = 47554467u / (us | 1u), x2, x3, x4, k;
    if (x > 46000u)
        x = 46000u;
    x2 = (x * x) >> 16;
    x3 = (x2 * x) >> 16;
    x4 = (x3 * x) >> 16;
    k = 65536u - x + (x2 >> 1) - x3 / 6u + x4 / 24u;
    return k > 65535u ? 65535u : k;
}
/* 2^(e / 4096) in Q16 for -4 .. 11 octaves */
static uint32_t h_pow2(int32_t e)
{
    e = lp_clamp(e, -4 * 4096, 11 * 4096 - 1);
    return h_exp2((uint32_t)(e + 4 * 4096)) >> 4;
}

static const char *hand_extra(uint32_t type, int full)
{
    const hand_def_t *d = &H_DEF[(type - HT_CONGA) % (HT_END - HT_CONGA)];
    return full ? d->extra_full : d->extra;
}

/* the coefficients from the parameters (as a dv_param_t: TUNE in 1/16 semitone, DECAY TONE extra LEVEL 0..127) */
static __attribute__((noinline)) void hand_setup(hand_t *h, const dv_param_t *k)
{
    const hand_def_t *d = &H_DEF[(k->type - HT_CONGA) % (HT_END - HT_CONGA)];
    uint32_t pm = h_pow2(k->tune * 4096 / 192), dm = h_pow2((k->decay - 64) * 4096 / 32);
    uint32_t xm = h_pow2((k->extra - 64) * 4096 / 32), bm = d->model == HMOD_STRUCK ? 65536u : h_pow2((k->tone - 64) * 4096 / 64);
    int i;
    h->type = k->type;
    h->model = d->model;
    h->nm = d->nm;
    h->mask = d->mask;
    if (d->model == HMOD_SAMPLE) {               /* (set while it plays too: the coefficients only) */
        h->sp_step = pm;
        h->ng = (int32_t)lp_clamp((int32_t)((16000u * h_pow2((k->tone - 64) * 4096 / 32)) >> 16), 500, 30000);   /* Hz */
        h->sp_fk = dm >= 65536u ? 65536 : (int32_t)h_kb((uint32_t)(((uint64_t)1500000u * dm) >> 16));   /* 1.5 s x */
        h->nk2 = (int32_t)h_k(1500u);
        h->outg = (uint16_t)(d->out * k->level / 100u);
        return;
    }
    for (i = 0; i < d->nm; i++) {
        uint64_t fq8 = ((((uint64_t)((uint32_t)d->f0 * d->ratio[i]) * pm) >> 16) * 16777u) >> 16;   /* Hz, Q8
                                                  * (f0 x ratio is Hz x 1000: x 256 / 1000 as 16777 / 2^16) */
        int32_t w, c, s, r;
        uint32_t tau;
        if (h->mask >> i & 1)
            fq8 = (fq8 * bm) >> 16;              /* (the bands move with TONE) */
        if (fq8 > 12000u * 256u)
            fq8 = 12000u * 256u;
        w = (int32_t)((fq8 * 19581733u) >> 16);  /* 2 pi f / fs, Q29: (2 pi 2^29 / (44100 x 256)) x 2^16 */
        c = h_cos(w);
        s = h_sin(w);
        tau = (uint32_t)(((uint64_t)d->tau[i] * dm) >> 16);
        r = h_radius(tau ? tau : 1);
        h->a1[i] = (int32_t)(((int64_t)r * c) >> 30);
        h->a2[i] = (int32_t)(((int64_t)r * r) >> 32);
        if (h->mask >> i & 1)                    /* a band the noise sounds through: its peak gain amp x 4 */
            h->g[i] = (int32_t)lp_clamp((int32_t)(((int64_t)d->amp[i] * (((int64_t)(H_ONE30 - r) * s) >> 27)) >> 30), 0, 32767);
        else                                     /* a mode the strike rings: its ring amp high */
            h->g[i] = (int32_t)(((int64_t)d->amp[i] * s) >> 29);
        if (i < 2 && d->model == HMOD_STRUCK) {  /* (the glide's; CLAP and BEADS keep other things there) */
            h->gc[i] = c;
            h->gs[i] = s;
            h->gr[i] = r;
            h->gw[i] = w;
        }
    }
    for (; i < HM; i++)
        h->a1[i] = h->a2[i] = h->g[i] = 0;
    h->plen = (uint16_t)lp_clamp((int32_t)(((uint64_t)((uint32_t)d->strike * 441u / 10000u) * h_pow2(-(k->tone - 64) * 4096 / 32)) >> 16), d->strike ? 2 : 0, 600);
    h->ng = (int32_t)lp_clamp((int32_t)(((uint64_t)d->noise * xm) >> 16), 0, 32767);
    h->dg = (int32_t)lp_clamp((int32_t)(((uint64_t)d->direct * xm) >> 16), 0, 32767);
    if (d->model == HMOD_BEADS || d->model == HMOD_WASH)  /* (their EXTRA: the beads' number, the wash's length) */
        h->ng = d->noise, h->dg = d->direct;
    h->nk = (int32_t)h_k((uint32_t)(((uint64_t)d->ntau * 100u * (d->model == HMOD_WASH ? xm : 65536u) >> 16) * dm >> 16));
    h->nk2 = (int32_t)h_k((uint32_t)d->ntau2 * 100u);
    h->nobj = (uint16_t)lp_clamp((int32_t)(((uint64_t)d->nobj * (d->model == HMOD_CLAP || d->model == HMOD_BEADS ? xm : 65536u)) >> 16), 1, 1023);
    h->glide = d->glide;
    h->kbg = h_kb((uint32_t)d->gtau * 1000u);
    h->strokes = d->strokes;
    if (d->strokes) {                            /* the strokes: the shake's energy decay (us) and the upper band's gain */
        h->gr[0] = (int32_t)(((uint64_t)d->ntau * 100u * dm) >> 16);
        h->gs[1] = h->g[1];
    }
    h->outg = (uint16_t)(d->out * k->level / 100u);
}

static void hand_hit(hand_t *h, int vel)
{
    h->vel = (uint8_t)lp_clamp(vel, 1, 127);
    h->trig = 1;
}

/* a block of n samples (n <= CTL) into y, Q15. (In flash, run through the cache: the render's RAM is full; the render
 * reaches it, and hand_setup, through pointers, drums.inc) */
/* SAMPLE: the recording, IMA ADPCM */
static const int16_t IMA_STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
    118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767};
static const int8_t IMA_INDEX[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
static int32_t ima_next(hand_t *h)               /* the next sample (0 past the end) */
{
    int32_t k = h->sp_dec, code, step, diff;
    if (k >= CRASH_N)
        return 0;
    code = (CRASH_ADPCM[k >> 1] >> ((k & 1) << 2)) & 15;
    step = IMA_STEP[h->sp_idx];
    diff = step >> 3;
    if (code & 4)
        diff += step;
    if (code & 2)
        diff += step >> 1;
    if (code & 1)
        diff += step >> 2;
    h->sp_pred = lp_clamp(code & 8 ? h->sp_pred - diff : h->sp_pred + diff, -32768, 32767);
    h->sp_idx = lp_clamp(h->sp_idx + IMA_INDEX[code], 0, 88);
    h->sp_dec = k + 1;
    return h->sp_pred;
}
static __attribute__((noinline)) void hand_sample(hand_t *h, int32_t *y, uint32_t n)
{
    uint32_t i;
    if (h->trig) {                               /* from the top; the last sound's step falls away */
        /* the low-pass from TONE's frequency, lower the softer the hit (velocity 100: 0.7 x, 64: 0.38 x, 30: 0.15 x);
         * its coefficient 1 - e^-u, u = 2 pi fc / fs: e^-u = 2^(-u log2 e), h_pow2 (no division: the chip has none
         * in 64 bits) */
        int32_t vr = h->vel * 256 / 127, fc = h->ng * (vr * vr / 256 + vr) / 512, u = fc * 4669 / 1000;
        h->sp_lpk = lp_clamp(32768 - (int32_t)(h_pow2(-(u * 1803 / 10000)) >> 1), 1, 32767);
        h->sp_dec = h->sp_pred = h->sp_idx = 0;
        h->sp_pos = 0;
        h->sp_prev = ima_next(h);
        h->sp_cur = ima_next(h);
        h->sp_fade = 32767;
        h->env2 = h->live ? h->sp_last : 0;
        h->sp_lp = 0;
        h->trig = 0;
        h->live = 1;
    }
    if (!h->live) {
        for (i = 0; i < n; i++)
            y[i] = 0;
        return;
    }
    for (i = 0; i < n; i++) {
        int32_t v = h->sp_prev + (int32_t)(((int64_t)(h->sp_cur - h->sp_prev) * (int32_t)(h->sp_pos & 0xFFFFu)) >> 16);
        h->sp_pos += h->sp_step;
        while (h->sp_pos >= 0x10000u) {
            h->sp_pos -= 0x10000u;
            h->sp_prev = h->sp_cur;
            h->sp_cur = ima_next(h);
        }
        h->sp_lp += (int32_t)(((int64_t)(v - h->sp_lp) * h->sp_lpk) >> 15);
        v = (int32_t)(((int64_t)h->sp_lp * h->sp_fade) >> 15);
        v = (v * h->outg) >> 12;
        v += h->env2;
        h->env2 = (h->env2 * h->nk2) >> 15;
        h->sp_last = v;
        y[i] = v > 30000 ? 30000 + ((v - 30000) >> 3) : v < -30000 ? -30000 + ((v + 30000) >> 3) : v;
    }
    h->sp_fade = (int32_t)(((int64_t)h->sp_fade * h->sp_fk) >> 16);
    if ((h->sp_dec >= CRASH_N + 2 || h->sp_fade < 8) && h->env2 > -8 && h->env2 < 8) {   /* (the end) */
        h->live = 0;
        h->sp_last = 0;
    }
}

static __attribute__((noinline)) void hand_run(hand_t *h, int32_t *y, uint32_t n)
{
    if (h->model == HMOD_SAMPLE) {
        hand_sample(h, y, n);
        return;
    }
    uint32_t i, rng = h->rng, t = h->n;
    int m, nm = h->nm;
    int32_t env = h->env, env2 = h->env2;
    if (h->trig) {                               /* the hit: this one's strike, slap, glide, as a player varies */
        int hard = h->vel - 80;                  /* (from velocity 80: harder brighter, softer darker) */
        uint32_t len;
        rng = rng * 1664525u + 1013904223u;
        len = (uint32_t)h->plen * (uint32_t)lp_clamp(256 - hard - 12 + (int)(rng >> 27), 120, 420) >> 8;
        h->len = (uint16_t)(h->plen ? (len < 2 ? 2 : len) : 0);
        h->pk = (uint16_t)(h->len ? 65534u / h->len : 0);
        h->pinc = h->len ? 0xFFFFFFFFu / h->len : 0;
        rng = rng * 1664525u + 1013904223u;
        if (h->model == HMOD_BEADS && h->strokes) {   /* the shaker's two strokes */
            if (h->vel >= 75) {                  /* forward: the beads hit the far wall at once; bright, short */
                env2 = lp_clamp((14000 + h->vel * 145) * 2, 0, 60000);   /* the wall: the loudest moment first, */
                env = (14000 + h->vel * 145) / 2;   /* then the beads' scatter */
                h->nk = (int32_t)h_k((uint32_t)h->gr[0] * 3u / 8u);
                h->g[1] = h->gs[1];
                h->gw[0] = 0;
            } else {                             /* back: they roll, a swell ~20 ms; darker (the upper band down),
                                                  * longer */
                h->gw[0] = 760 + (int32_t)(rng >> 25);
                h->gc[1] = (4000 + h->vel * 150) / h->gw[0];
                env = env2 = 0;
                h->nk = (int32_t)h_k((uint32_t)h->gr[0] * 5u / 4u);
                h->g[1] = h->gs[1] / 3;
            }
        } else if (h->model == HMOD_BEADS) {
            env = 9000 + h->vel * 186;           /* the shake's energy */
            env2 = 0;
        } else if (h->model == HMOD_CLAP) {
            int sp = h->nobj * LP_SR / 10000;    /* the claps' spacing */
            env = 32767;
            env2 = 9000;
            h->gw[0] = sp + (int32_t)((rng >> 26) * (uint32_t)sp / 96u);
            h->gw[1] = h->gw[0] + sp - sp / 4 + (int32_t)((rng >> 20 & 63) * (uint32_t)sp / 128u);
            h->gc[0] = 20000 + (int32_t)(rng >> 18 & 8191);
            h->gc[1] = 14000 + (int32_t)(rng >> 8 & 8191);
        } else {
            env = lp_clamp(16000 + h->vel * 128 + (int32_t)(rng >> 22) - 512, 4000, 32767);   /* the slap / click */
        }
        if (h->model == HMOD_STRUCK && h->glide) /* the skin pulled tight by the hit: higher, settling */
            h->gl = (uint32_t)h->glide * 65536u / 1000u * (uint32_t)(40 + h->vel) / 104u * (uint32_t)(112 + (rng >> 28)) / 120u;
        t = 0;
        h->trig = 0;
        h->live = 1;
    }
    if (!h->live) {
        for (i = 0; i < n; i++)
            y[i] = 0;
        return;
    }
    if (h->gl) {                                 /* the glide: the first two modes, a block at a time (cos of w + dw
                                                  * to the second order around the rest's) */
        h->gl = (uint32_t)(((uint64_t)h->gl * h->kbg) >> 16);
        for (m = 0; m < 2 && m < nm; m++) {
            int64_t dw = ((int64_t)h->gw[m] * h->gl) >> 16, c;
            c = h->gc[m] - ((h->gs[m] * dw) >> 29) - ((h->gc[m] * ((dw * dw) >> 29)) >> 30);
            h->a1[m] = (int32_t)(((int64_t)h->gr[m] * c) >> 30);
        }
    }
    for (i = 0; i < n; i++, t++) {
        int32_t xs = 0, xn, nz, acc;
        rng = rng * 1664525u + 1013904223u;
        nz = (int32_t)rng >> 16;
        if (t < h->len)                          /* the strike: a raised cosine */
            xs = (h->pk * (32767 - sine_i(t * h->pinc + 0x40000000u))) >> 16;
        switch (h->model) {
        case HMOD_BEADS:                         /* a collision now and then, each louder the more energy is left */
            if ((rng >> 6 & 1023u) < h->nobj)
                env2 = lp_clamp(env2 + ((env * (int32_t)(rng >> 18 & 16383)) >> 14), 0, 60000);
            xn = (nz * env2) >> 15;
            env2 = (env2 * h->nk2) >> 15;
            if (h->strokes && (int32_t)t < h->gw[0])
                env += h->gc[1];                 /* (a back stroke's swell) */
            else
                env = (env * h->nk) >> 15;
            break;
        case HMOD_CLAP:                          /* the next pair of hands */
            if ((int32_t)t == h->gw[0])
                env = env > h->gc[0] ? env : h->gc[0];
            else if ((int32_t)t == h->gw[1])
                env = env > h->gc[1] ? env : h->gc[1];
            xn = (nz * (env + env2)) >> 15;
            env = (env * h->nk) >> 15;
            env2 = (env2 * h->nk2) >> 15;
            break;
        default:                                 /* the slap, the click, the wash */
            xn = (nz * env) >> 15;
            env = (env * h->nk) >> 15;
            break;
        }
        acc = (xn * h->dg) >> 15;
        xn = (xn * h->ng) >> 15;
        for (m = 0; m < nm; m++) {               /* (the states 256 times finer, rounded: an integer resonator's
                                                  * rounding otherwise keeps a small tone alive for ever) */
            int32_t x = (h->mask >> m & 1) ? xn : xs;
            int32_t v = (int32_t)((((int64_t)h->a1[m] * h->y1[m]) - ((int64_t)h->a2[m] * h->y2[m]) + (1 << 27)) >> 28)
                      + ((h->g[m] * x) >> 7);
            h->y2[m] = h->y1[m];
            h->y1[m] = v;
            acc += v >> 8;
        }
        acc = (acc * h->outg) >> 12;
        y[i] = acc > 30000 ? 30000 + ((acc - 30000) >> 3) : acc < -30000 ? -30000 + ((acc + 30000) >> 3) : acc;
    }
    h->rng = rng;
    h->n = t;
    h->env = env;
    h->env2 = env2;
    if (t > h->len + 64u && env < 8 && env2 < 8) {  /* rung out (-72 dB): stop */
        int32_t s = 0;
        for (m = 0; m < nm; m++)
            s += (h->y1[m] < 0 ? -h->y1[m] : h->y1[m]) + (h->y2[m] < 0 ? -h->y2[m] : h->y2[m]);
        if (s < 24 * 256) {
            h->live = 0;
            for (m = 0; m < HM; m++)
                h->y1[m] = h->y2[m] = 0;
        }
    }
}

_Static_assert(sizeof(hand_t) <= sizeof(dv_coef_t) + sizeof(dv_voice_t) + sizeof(dv_metal_t),
               "a hand voice fits the drum voice's place in a lane");
