/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe; the delay and reverb: Leo Kuroshita, below) */
/* Loupe: the effects, included in synth.c after Felucca-Engines' dsp.c (mulq15, clamp, osc_sine, CTL, FS). Every
 * part sends into two shared buses (its FX_REV and FX_DLY; a drum sound has its own reverb send as well), a tempo
 * delay and a hall reverb; their wet comes back into the mix, and the mix goes through the master: its level, a
 * compressor (COMP), the metronome's click, a peak limiter and the soft clip.
 *
 * The delay and the reverb are Felucca's (firmware/src/fx.c, GPL-3.0-only, Copyright (C) 2026 Leo Kuroshita
 * (@kurogedelic), Hügelton Instruments): the delay with its low-passed feedback, and HALL, an 8-line feedback delay
 * network at half the rate, ported as they are; their notes below are Felucca's. Loupe's: the delay's time in the
 * looper's note values (the tempo, led or followed), a crossfade when it changes, a low cut in its feedback; the
 * reverb's SIZE and TONE knobs; the compressor, the limiter's threshold and the bypass (SHIFT + FX).
 *
 * Memory: the delay's line 128 KB (1.49 s), the reverb's ~11 KB. Audio context. */

/* ------------------------------------------------------------- settings --- */
static uint8_t fxg[FXG_COUNT] = {64, 72, 7, 45, 0, 100, 0, 0, 56, 0, 40, 64, 0};   /* SIZE TONE TIME FDBK COMP MASTER
                                                         * BYPASS SCSRC SCREL MTYPE MRATE MDEPTH MFDBK */

/* the master volume's gain (Q12): squared, so the knob's travel is even to the ear and 0 is silence; 127 is 0.32
 * (-10 dB), the default 100 0.20 (it was 400 + 24 x: 0 still let a tenth through, and the output was ~12 dB hotter;
 * 2600 at 127 was still too loud on the keyboard, 2 Dec) */
static inline int32_t master_q(void)
{
    int32_t m = fxg[FXG_MASTER];
    return m * m * 1300 / (127 * 127);
}

/* the delay's TIME: the looper's note values, in ticks (dotted: x 1.5, T: x 2/3) */
static const uint16_t DTIME_TICKS[FX_NTIMES] = {60, 80, 120, 160, 180, 240, 320, 360, 480, 720, 960};
const char *const FX_TIME_NAME[FX_NTIMES] = {"1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D",
                                             "1/4", "1/4D", "1/2"};

/* -------------------------------------------------------------- delay --- */
#define DLY_LEN 65536u           /* 1.49 s: a time too long at a slow tempo halves until it fits (on the beat still) */
#define DLY_XF 1024              /* a new time fades in over this many samples (23 ms): no click, no pitch sweep */
#define DLY_COL 15000            /* the feedback's low-pass (Q15): each repeat a little darker, ~3.4 kHz */
static int16_t dly_buf[DLY_LEN] LP_BIG;
static struct {
    uint32_t w;
    int32_t dl, dl_new, xf;      /* the time (samples); the one it fades to while xf runs 1 .. DLY_XF */
    int32_t lp, hp, he;          /* the feedback's low-pass, its low cut (~110 Hz) and that step's remainder */
} dly;

static int32_t delay_samples(void)
{
    int32_t t = DTIME_TICKS[fxg[FXG_TIME] % FX_NTIMES], bpm10 = LP.bpm10 >= 100 ? LP.bpm10 : 1200, s;
    s = t * 55125 / bpm10;                        /* a tick: 44100 x 60 / (480 x BPM) samples (fits 32 bits) */
    while (s >= (int32_t)DLY_LEN && t > 60) {
        t >>= 1;
        s >>= 1;
    }
    return lp_clamp(s, 16, DLY_LEN - 1);
}

/* resting: a bus whose send and output have been exactly 0 long enough (the delay: its whole line; the reverb:
 * its longest line and the diffusers, with room) holds only zeros, so it skips its work until a send arrives */
#define DLY_REST (DLY_LEN / CTL + 2u)
#define HL_REST ((743u + 131u + 307u) / HL_NC + 8u)
static uint16_t dly_quiet, hl_quiet;

/* the send in, the repeats added to wet; 1: something was in the line's tap or went into it */
static int fx_delay(const int32_t *in, int32_t *wet)
{
    int32_t any = 0;
    int32_t want = delay_samples(), fb = fxg[FXG_FDBK] * 240, i;   /* feedback 0 .. 0.93 */
    if (!dly.dl)
        dly.dl = want;
    if (!dly.xf && want != dly.dl) {
        dly.dl_new = want;
        dly.xf = 1;
    }
    for (i = 0; i < CTL; i++) {
        int32_t x = dly_buf[(dly.w - (uint32_t)dly.dl) & (DLY_LEN - 1u)], v;
        if (dly.xf) {
            int32_t y = dly_buf[(dly.w - (uint32_t)dly.dl_new) & (DLY_LEN - 1u)];
            x += ((y - x) * dly.xf) >> 10;
            if (++dly.xf > DLY_XF) {
                dly.dl = dly.dl_new;
                dly.xf = 0;
            }
        }
        dly.lp += mulq15(x - dly.lp, DLY_COL);
        v = dly.lp - dly.hp + dly.he;            /* the low cut, its step's remainder kept (no offset held) */
        dly.he = v & 63;
        dly.hp += v >> 6;
        v = clamp((clamp(in[i], -262143, 262143) >> 1) + mulq15(dly.lp - dly.hp, fb), -32768, 32767);
        dly_buf[dly.w & (DLY_LEN - 1u)] = (int16_t)v;
        any |= v | x;
        dly.w++;
        wet[i] += x * 2;
    }
    return any != 0;
}

/* -------------------------------------------------------------- reverb --- */
/* HALL (Felucca 1.2): a smooth, dense, stereo reverb. Every echo goes round 8 lines that all feed each other, and
 * they run at half the rate (22.05 kHz: the same memory holds twice the time, so twice the resonances, at half the
 * work; the tail stops near 10 kHz, as a hall's air does). The send (every other sample of it, low-passed 1 2 1)
 * -> a low cut (~110 Hz: no boom in a long tail) -> 2 allpass diffusers (a drum's click smeared into a burst) ->
 * into the 8 lines (mutually prime lengths, 21 .. 34 ms). Lines 1, 2, 4, 7 are read through slow sines (+-HL_MOD
 * samples, between samples; 0.37 or 0.74 Hz, each in its own phase): the resonances drift instead of ringing.
 * Lines 0, 3, 5, 6, read at their ends, go through a one-pole low-pass (TONE: the mixing takes every echo through
 * them); every line through its gain (from its length: all decay alike; RT60 0.5 s at SIZE 0, 2 s at 60, 4 s at
 * 90, 9 s at 127); then the 8 x 8 mixing: a conference matrix (Paley, order 8: every line feeds the 7 others, +-1
 * each, none itself: no flutter at a line's own length), with the send added. Stereo: left lines 0 3 4 -7, right
 * 1 2 5 6; the wet gets left + right (both sides), rev_side left - right (added to the left, taken from the
 * right). Back to 44.1 kHz between samples. Rounding: a loud line's gain rounds to the nearest (the tail decays as
 * it should), a quiet one's towards zero (it ends in exact silence: no limit cycle), and the low-passes keep their
 * steps' remainders (no offset). */
#define HL_NL 8u                         /* lines */
#define HL_NAP 2u                        /* diffusers */
#define HL_NC (CTL / 2u)                 /* a block at half the rate */
#define HL_MOD 8                         /* the taps' swing, samples (read 2 .. 18 samples short of the end) */
#define HL_LPM 0x69u                     /* the lines with a low-pass */
#define HL_KD(d) (32767 - (d) * 180)     /* its coefficient (Q15) for damping d: none at 0 .. ~1 kHz at 127 */
#define HL_LOUD 32                       /* a line this loud (two samples' sum) rounds its gain to the nearest */
#define HL_IN 10320                      /* the send into the lines (Q15): 4 x Felucca's (Loupe's mix runs ~12 dB
                                          * lower: the lines keep their range, the tail its length) */
#define HL_OUT 9                         /* the outputs' gain, / 2 (Felucca's 4 x 9 / 8: the wet ~13 dB up) */
static const uint16_t HL_LEN[HL_NL] = {467, 509, 547, 593, 631, 673, 709, 743};   /* (+1 each: the mirror) */
static const uint16_t HL_AP[HL_NAP] = {131, 307};
static const int16_t HL_APG[HL_NAP] = {11469, 10240};               /* Q14: 0.7, 0.625 */
static int16_t hl_line[467 + 509 + 547 + 593 + 631 + 673 + 709 + 743 + HL_NL] LP_BIG;
static int16_t hl_apb[131 + 307] LP_BIG;
_Static_assert(CTL % 2u == 0u && HL_NC + 2u * HL_MOD + 2u < 467u && HL_NC <= 131u, "HALL: one wrap a block at most");
static struct {
    uint16_t i[HL_NL], d[HL_NAP];        /* the lines' write indices, the diffusers' */
    int32_t lp[HL_NL], le[HL_NL];        /* the low-passes and their steps' remainders */
    int32_t x, m, s, hp, he;             /* the send's last sample, its low cut and that step's remainder; the
                                          * last mid and side out (half rate) */
    int16_t g[HL_NL], sz;                /* the lines' gains / sqrt(7) (Q14), for SIZE sz - 1 (0: none yet) */
    uint32_t ph;                         /* the taps' drift */
    int32_t sd[CTL];                     /* the block's left minus right */
    int32_t bx[HL_NC], l[HL_NC], r[HL_NC];   /* the block at half the rate: the diffused send, left, right */
    int16_t y[HL_NL][HL_NC];             /* the lines' ends, then what goes back into them */
} hl LP_BIG;

/* m / 2^sh rounded towards zero (a product that feeds back must not floor: a loop of floors holds an offset and a
 * little noise for ever) */
static inline int32_t sh_tz(int32_t m, uint32_t sh) { return (m + ((m >> 31) & ((1 << sh) - 1))) >> sh; }
/* 2^-x, x Q16 (0 .. 16): Q15 (32768 at x = 0). 2^-x = 2^u / 2^(i + 1), u = 1 - frac(x); 2^u by a cubic (1e-4) */
static uint32_t exp2_neg(uint32_t x)
{
    uint32_t i = x >> 16, u = 32768u - ((x & 0xFFFFu) >> 1), p = 2579u;
    p = ((p * u) >> 15) + 7409u;
    p = ((p * u) >> 15) + 22780u;
    p = ((p * u) >> 15) + 32768u;
    return i < 15u ? p >> (i + 1u) : 0u;
}
/* the lines' gains for SIZE s: RT60 = 0.5 s * 2^(s / 30); a line of D samples (22.05 kHz) loses 60 dB in
 * RT60 * 22050 / D passes: g = 2^(-D * 59.2 / 65536 * 2^(-s / 30)), at most 0.99, over sqrt(7) (the matrix's rows
 * have 7 entries of +-1: / sqrt(7) makes it orthogonal) */
static void hall_gains(int32_t s)
{
    uint32_t q = exp2_neg((uint32_t)s * 65536u / 30u), k, g;
    for (k = 0; k < HL_NL; k++) {
        g = exp2_neg((HL_LEN[k] * 59u * q) >> 15);
        hl.g[k] = (int16_t)(((g > 32440u ? 32440u : g) * 6193u) >> 15);
    }
    hl.sz = (int16_t)(s + 1);
}

/* an allpass diffuser over x[0 .. n) from q (its next samples, no wrap): its state rounded towards zero */
static inline void hall_ap(int16_t *q, int32_t g, int32_t *x, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        int32_t y = q[i], v = x[i] + sh_tz(y * g, 14);
        q[i] = (int16_t)clamp(v, -32768, 32767);
        x[i] = y - ((v * g + 8192) >> 14);
    }
}
/* a line's end over y[0 .. n) from b (no wrap; b[n] is still the line's: its mirror at the end): between b[i] and
 * b[i + 1], f / 256 of the way, times its gain g (Q14); rounded to the nearest while the line is loud (lo 0), towards
 * zero once it is quiet (lo 1: the tail then ends in exact silence) */
static inline void hall_end(const int16_t *b, int32_t f, int16_t *y, uint32_t n, int32_t g, int lo)
{
    uint32_t i;
    if (lo)
        for (i = 0; i < n; i++)
            y[i] = (int16_t)sh_tz((b[i] + (((b[i + 1u] - b[i]) * f + 128) >> 8)) * g, 14);
    else
        for (i = 0; i < n; i++)
            y[i] = (int16_t)(((b[i] + (((b[i + 1u] - b[i]) * f + 128) >> 8)) * g + 8192) >> 14);
}
/* a line's end through the low-pass (kd, Q15; the state *lp and its step's remainder *le), times its gain */
static inline void hall_end_lp(const int16_t *b, int16_t *y, uint32_t n, int32_t g, int lo, int32_t *lp, int32_t *le,
                               int32_t kd)
{
    uint32_t i;
    int32_t l = *lp, r = *le, e;
    if (lo)
        for (i = 0; i < n; i++) {
            e = (b[i] - l) * kd + r, r = e & 32767, l += e >> 15;
            y[i] = (int16_t)sh_tz(l * g, 14);
        }
    else
        for (i = 0; i < n; i++) {
            e = (b[i] - l) * kd + r, r = e & 32767, l += e >> 15;
            y[i] = (int16_t)((l * g + 8192) >> 14);
        }
    *lp = l;
    *le = r;
}
/* the block's HL_NC samples of a circular buffer of len from index d in at most two runs, no wrap inside them */
#define HL_RUNS(d, len, k, s, body)                                                         \
    for (s = 0; s < HL_NC; s += k) {                                                        \
        k = (len) - (d) < HL_NC - s ? (len) - (d) : HL_NC - s;                              \
        body;                                                                               \
        d = (d) + k >= (len) ? 0u : (d) + k;                                                \
    }

#define HL_LFO ((uint32_t)(0.37 * CTL / FS * 4294967296.0))   /* the drift: 0.37 Hz (even lines), 0.74 Hz (odd) */
/* a block of the send -> the mid added to out, the side into hl.sd; 1: something still rings */
static int fx_reverb(const int32_t *rev_in, int32_t *out)
{
    int32_t any = 0;
    int16_t *b = hl_line, *a = hl_apb;
    uint32_t i, k, s, m, d;
    int32_t kd = HL_KD(127 - fxg[FXG_TONE]);
    int32_t xp = hl.x, hp = hl.hp, he = hl.he, mp = hl.m, sp = hl.s;
    if (hl.sz != fxg[FXG_SIZE] + 1)
        hall_gains(fxg[FXG_SIZE]);
    for (i = 0; i < HL_NC; i++) {
        int32_t x = (xp + 2 * rev_in[2u * i] + rev_in[2u * i + 1u]) >> 2, v;   /* every other sample, 1 2 1 */
        xp = rev_in[2u * i + 1u];
        x = mulq15(clamp(x, -131071, 131071), HL_IN);
        v = x - hp + he;                                /* the low cut, its step's remainder kept */
        he = v & 31;
        hp += v >> 5;
        hl.bx[i] = x - hp;
    }
    hl.x = xp, hl.hp = hp, hl.he = he;
    for (k = 0; k < HL_NAP; k++) {                      /* the diffusers */
        d = hl.d[k];
        HL_RUNS(d, HL_AP[k], m, s, hall_ap(a + d, HL_APG[k], hl.bx + s, m));
        hl.d[k] = (uint16_t)d;
        a += HL_AP[k];
    }
    hl.ph += HL_LFO;
    for (k = 0; k < HL_NL; k++) {                       /* the lines' ends */
        int32_t g = hl.g[k], f = 0, lo;
        if ((HL_LPM >> k) & 1u)
            d = hl.i[k];                                /* (low-passed: the line's end) */
        else {                                          /* (drifting: HL_MOD + 2 +- HL_MOD samples short of it) */
            uint32_t r = (uint32_t)(((HL_MOD + 2) << 8) +
                                    ((osc_sine(hl.ph * (1u + (k & 1u)) + k * 0x2C000000u) * HL_MOD) >> 7));
            f = (int32_t)(r & 255u);
            d = hl.i[k] + (r >> 8);
            d = d >= HL_LEN[k] ? d - HL_LEN[k] : d;
        }
        s = d + HL_LEN[k] / 2u;                         /* quiet? (two samples half a line apart) */
        s = s >= HL_LEN[k] ? s - HL_LEN[k] : s;
        lo = (b[d] < 0 ? -b[d] : b[d]) + (b[s] < 0 ? -b[s] : b[s]) < HL_LOUD;
        if ((HL_LPM >> k) & 1u) {
            HL_RUNS(d, HL_LEN[k], m, s, hall_end_lp(b + d, hl.y[k] + s, m, g, lo, &hl.lp[k], &hl.le[k], kd));
        } else {
            HL_RUNS(d, HL_LEN[k], m, s, hall_end(b + d, f, hl.y[k] + s, m, g, lo));
        }
        b += HL_LEN[k] + 1u;
    }
    for (i = 0; i < HL_NC; i++) {
        int32_t y0 = hl.y[0][i], y1 = hl.y[1][i], y2 = hl.y[2][i], y3 = hl.y[3][i];
        int32_t y4 = hl.y[4][i], y5 = hl.y[5][i], y6 = hl.y[6][i], y7 = hl.y[7][i], x = hl.bx[i];
        int32_t t, p0, p1, p2, p3, p4, p5, p6;
        hl.l[i] = y0 + y3 + y4 - y7;                    /* the outputs */
        hl.r[i] = y1 + y2 + y5 + y6;
        /* the matrix: C = [0 1; -1 Q], Q (7 x 7) = chi(j - i), the quadratic character mod 7 (+1 at distances
         * 1 2 4, -1 at 3 5 6): row 1 + i of Q y = 2 (the three at +1) - (the sum of the 7) + y_1+i */
        t = y1 + y2 + y3 + y4 + y5 + y6 + y7;
        p0 = y2 + y3 + y5, p1 = y3 + y4 + y6, p2 = y4 + y5 + y7, p3 = y5 + y6 + y1;
        p4 = y6 + y7 + y2, p5 = y7 + y1 + y3, p6 = y1 + y2 + y4;
        y0 += t;
        hl.y[0][i] = (int16_t)clamp(t + x, -32768, 32767);   /* (+ the send: signs spread over the rows) */
        hl.y[1][i] = (int16_t)clamp(2 * p0 + y1 - y0 + x, -32768, 32767);
        hl.y[2][i] = (int16_t)clamp(2 * p1 + y2 - y0 + x, -32768, 32767);
        hl.y[3][i] = (int16_t)clamp(2 * p2 + y3 - y0 + x, -32768, 32767);
        hl.y[4][i] = (int16_t)clamp(2 * p3 + y4 - y0 + x, -32768, 32767);
        hl.y[5][i] = (int16_t)clamp(2 * p4 + y5 - y0 + x, -32768, 32767);
        hl.y[6][i] = (int16_t)clamp(2 * p5 + y6 - y0 + x, -32768, 32767);
        hl.y[7][i] = (int16_t)clamp(2 * p6 + y7 - y0 - x, -32768, 32767);
        any |= x | hl.l[i] | hl.r[i] | hl.y[0][i] | hl.y[1][i] | hl.y[2][i] | hl.y[3][i] | hl.y[4][i] | hl.y[5][i]
               | hl.y[6][i] | hl.y[7][i];
    }
    b = hl_line;
    for (k = 0; k < HL_NL; k++) {                       /* back into the lines (and the mirror after a wrap) */
        d = hl.i[k];
        HL_RUNS(d, HL_LEN[k], m, s, for (i = 0; i < m; i++) b[d + i] = hl.y[k][s + i]; if (!d) b[HL_LEN[k]] = b[0]);
        hl.i[k] = (uint16_t)d;
        b += HL_LEN[k] + 1u;
    }
    for (i = 0; i < HL_NC; i++) {                       /* back to 44.1 kHz, between samples */
        int32_t mm = ((hl.l[i] + hl.r[i]) * HL_OUT) >> 1, ss = ((hl.l[i] - hl.r[i]) * HL_OUT) >> 1;
        out[2u * i] += (mp + mm) >> 1;
        out[2u * i + 1u] += mm;
        hl.sd[2u * i] = (sp + ss) >> 1;
        hl.sd[2u * i + 1u] = ss;
        mp = mm;
        sp = ss;
    }
    hl.m = mp, hl.s = sp;
    return any || mp || sp;
}

/* -------------------------------------------------------------- master --- */
/* COMP: one knob that drives the mix into a compressor: COMP raises the gain into it (up to x2.5, +8 dB) and its
 * ratio (2:1 .. 6:1) over a fixed threshold; the peak follower ~3 ms up, ~90 ms down (a block at a time), so it
 * breathes with the beat. What was quiet comes up, the hits are held: denser and louder. The gain glides across
 * the block. Then the click, then the limiter (it looks a block ahead) that holds the level under LIM_T, so a loud
 * mix gets quieter instead of crushed by the soft clip after it. */
#define COMP_THR 14000
#define LIM_T 24000
static int32_t comp_env, comp_g = 16384, comp_red;   /* comp_red: its pull before make-up (the meter) */
static int32_t lim_l[CTL], lim_r[CTL], lim_pk, lim_g = 32768;   /* the limiter's block in hand, its peak, its gain (Q15) */
static int32_t lim_c[CTL];                       /* (its metronome click, for the output without it: USB audio) */
static uint8_t lim_ck;
static int32_t fx_wet_g;         /* the bypass's fade: 0 (bypassed) .. 32768, a step a block */

static int32_t soft(int32_t x)
{
    int32_t ax = x < 0 ? -x : x, y, d;
    if (ax <= 24000)
        return x;
    d = ax - 24000 < 200000 ? ax - 24000 : 200000;   /* (32-bit math: the curve is flat out there) */
    y = 24000 + d * 8767 / (d + 8767);
    return x < 0 ? -y : y;
}

/* out: the output; dry (if not NULL): the same without the metronome's click (USB audio, 12 Dec: the click went into
 * OBS's recordings), as limited as out; ck: a click in this block */
static void fx_master(int32_t *l, int32_t *r, const int32_t *click, int16_t *out, int16_t *dry, int ck)
{
    int32_t mq = master_q(), a = fxg[FXG_BYPASS] ? 0 : fxg[FXG_COMP], g0 = comp_g, g1 = 16384, i, opk = 0;
    for (i = 0; i < CTL; i++) {
        l[i] = (int32_t)(((int64_t)l[i] * mq) >> 12);
        r[i] = (int32_t)(((int64_t)r[i] * mq) >> 12);
    }
    if (a || comp_env) {
        int32_t pk = 0, pre = 16384 + a * 193, rq = 32 + a * 64 / 127;   /* pre: Q14; rq: the ratio, Q4 */
        for (i = 0; i < CTL; i++) {
            int32_t al = l[i] < 0 ? -l[i] : l[i], ar = r[i] < 0 ? -r[i] : r[i];
            if (al > pk) pk = al;
            if (ar > pk) pk = ar;
        }
        pk = a ? (int32_t)(((int64_t)pk * pre) >> 14) : 0;
        if (pk > 1000000)
            pk = 1000000;
        comp_env += pk > comp_env ? (pk - comp_env) >> 2 : -(((comp_env - pk) >> 7) + 1);
        if (comp_env < 0)
            comp_env = 0;
        if (comp_env > COMP_THR && a)            /* (32-bit math: the level Q10 over the follower / 16) */
            g1 = (int32_t)(((uint32_t)(COMP_THR + (comp_env - COMP_THR) * 16 / rq) << 10) / ((uint32_t)comp_env >> 4));
        comp_red = 16384 - g1;
        g1 = (int32_t)(((int64_t)g1 * pre) >> 14);   /* the drive */
    }
    for (i = 0; i < CTL; i++) {
        int32_t g = g0 + (((g1 - g0) * i) >> 5), x = l[i], y = r[i], m;
        if (g != 16384) {
            x = (int32_t)(((int64_t)x * g) >> 14);
            y = (int32_t)(((int64_t)y * g) >> 14);
        }
        x += click[i];
        y += click[i];
        l[i] = x;
        r[i] = y;
        m = x < 0 ? -x : x;
        if (m > opk)
            opk = m;
        m = y < 0 ? -y : y;
        if (m > opk)
            opk = m;
    }
    {   /* the limiter, a block ahead: the block out now is the last one; its gain glides across it to what the
         * louder of it and this one allow (both ends under the limit, so every sample between is), or recovers
         * towards 1 (~90 ms). Nothing goes past LIM_T, the soft clip only guards; the cost: 32 samples (0.7 ms) */
        int32_t big = opk > lim_pk ? opk : lim_pk, gt = 32768, gn, lg0 = lim_g;
        if (big > LIM_T)
            gt = (int32_t)(((uint32_t)LIM_T << 15) / (uint32_t)big);   /* (fits 32 bits) */
        gn = gt < lg0 ? gt : lg0 + ((gt - lg0) >> 7) + 1;
        if (gn > gt)
            gn = gt;
        lim_g = gn;
        for (i = 0; i < CTL; i++) {
            int32_t g = lg0 + (((gn - lg0) * i) >> 5), x = lim_l[i], y = lim_r[i];
            if (g != 32768) {
                x = (int32_t)(((int64_t)x * g) >> 15);
                y = (int32_t)(((int64_t)y * g) >> 15);
            }
            out[2 * i] = (int16_t)lp_clamp(soft(x), -32768, 32767);
            out[2 * i + 1] = (int16_t)lp_clamp(soft(y), -32768, 32767);
            if (dry) {
                if (lim_ck && !click_usb) {      /* (the click taken out again, at the same gain) */
                    int32_t c = g != 32768 ? (int32_t)(((int64_t)lim_c[i] * g) >> 15) : lim_c[i];
                    dry[2 * i] = (int16_t)lp_clamp(soft(x - c), -32768, 32767);
                    dry[2 * i + 1] = (int16_t)lp_clamp(soft(y - c), -32768, 32767);
                } else {
                    dry[2 * i] = out[2 * i];
                    dry[2 * i + 1] = out[2 * i + 1];
                }
            }
            lim_l[i] = l[i];
            lim_r[i] = r[i];
            lim_c[i] = click[i];
        }
        lim_pk = opk;
        lim_ck = (uint8_t)ck;
    }
    comp_g = g1;
}

/* the buses for a block: the sends in, the wet added to the mix (both sides; the reverb's side + left, - right).
 * Bypassed, the sends and the wet fade out together (the tails stop, nothing builds up meanwhile) */
static int mod_fx(const int32_t *in, int32_t *wl, int32_t *wr);   /* modfx.inc (after this file) */
static int (*volatile const MODFX)(const int32_t *, int32_t *, int32_t *) = mod_fx;   /* (from RAM to flash) */

static void fx_buses(int32_t *rev_in, int32_t *dly_in, int32_t *mod_in, int32_t *l, int32_t *r)
{
    int32_t wet[CTL], ml[CTL], mr[CTL], i, w0 = fx_wet_g, w1, mon;
    w1 = fxg[FXG_BYPASS] ? (w0 > 2048 ? w0 - 2048 : 0) : (w0 < 32768 - 2048 ? w0 + 2048 : 32768);
    fx_wet_g = w1;
    if (!w0 && !w1)
        return;                                  /* bypassed: the lines rest as they are */
    if (w0 != 32768 || w1 != 32768)
        for (i = 0; i < CTL; i++) {
            int32_t g = w0 + (((w1 - w0) * i) >> 5);
            rev_in[i] = (int32_t)(((int64_t)rev_in[i] * g) >> 15);
            dly_in[i] = (int32_t)(((int64_t)dly_in[i] * g) >> 15);
            mod_in[i] = (int32_t)(((int64_t)mod_in[i] * g) >> 15);
        }
    lp_memset(wet, 0, sizeof wet);
    lp_memset(ml, 0, sizeof ml);
    lp_memset(mr, 0, sizeof mr);
    mon = MODFX(mod_in, ml, mr);                 /* (the chorus / flanger: from flash) */
    {
        int32_t din = 0, rin = 0;
        for (i = 0; i < CTL; i++) {
            din |= dly_in[i];
            rin |= rev_in[i];
        }
        uint32_t t0 = PROF_NOW(), t1;
        if (din || dly_quiet < DLY_REST) {
            if (fx_delay(dly_in, wet))
                dly_quiet = 0;
            else
                dly_quiet++;
        }
        t1 = PROF_NOW();
        prof.t[PR_DLY] += t1 - t0;
        if (rin || hl_quiet < HL_REST) {
            if (fx_reverb(rev_in, wet))
                hl_quiet = 0;
            else
                hl_quiet++;
        } else
            lp_memset(hl.sd, 0, sizeof hl.sd);
        prof.t[PR_REV] += PROF_NOW() - t1;
    }
    for (i = 0; i < CTL; i++) {
        int32_t sd = hl.sd[i];
        if (w0 != 32768 || w1 != 32768) {
            int32_t g = w0 + (((w1 - w0) * i) >> 5);
            wet[i] = (int32_t)(((int64_t)wet[i] * g) >> 15);
            sd = (int32_t)(((int64_t)sd * g) >> 15);
        }
        l[i] += wet[i] + sd;
        r[i] += wet[i] - sd;
    }
    if (mon)
        for (i = 0; i < CTL; i++) {
            int32_t a = ml[i], b = mr[i];
            if (w0 != 32768 || w1 != 32768) {
                int32_t g = w0 + (((w1 - w0) * i) >> 5);
                a = (int32_t)(((int64_t)a * g) >> 15);
                b = (int32_t)(((int64_t)b * g) >> 15);
            }
            l[i] += a;
            r[i] += b;
        }
}

static void fx_reset(void)
{
    lp_memset(dly_buf, 0, sizeof dly_buf);
    lp_memset(&dly, 0, sizeof dly);
    lp_memset(hl_line, 0, sizeof hl_line);
    lp_memset(hl_apb, 0, sizeof hl_apb);
    lp_memset(&hl, 0, sizeof hl);
    comp_env = comp_red = 0;
    comp_g = 16384;
    lp_memset(lim_l, 0, sizeof lim_l);
    lp_memset(lim_r, 0, sizeof lim_r);
    lp_memset(lim_c, 0, sizeof lim_c);
    lim_ck = 0;
    lim_pk = 0;
    lim_g = 32768;
    fx_wet_g = fxg[FXG_BYPASS] ? 0 : 32768;
    dly_quiet = hl_quiet = 0;
}

void synth_set_fx(int k, int v)
{
    static const uint8_t MAX[FXG_COUNT] = {127, 127, FX_NTIMES - 1, 127, 127, 127, 1, 8, 127, 1, 127, 127, 127};
    if (k >= 0 && k < FXG_COUNT)
        fxg[k] = (uint8_t)lp_clamp(v, 0, MAX[k]);
}
int synth_fx(int k) { return k >= 0 && k < FXG_COUNT ? fxg[k] : 0; }
int synth_fx_reduction(void) { return lp_clamp(comp_red >> 6, 0, 255); }
