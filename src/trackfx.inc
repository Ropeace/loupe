/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: each track's own effects (included by synth.c before render_part; 10 Dec), between its sound and its fader:
 *
 *   LCUT   a low cut (12 dB/oct): off, or 20 Hz .. ~1 kHz
 *   LOW    a low shelf at ~150 Hz, +-12 dB
 *   MID    a bell, +-12 dB, at FREQ (150 Hz .. 8 kHz)
 *   HIGH   a high shelf at ~5 kHz, +-12 dB
 *   HCUT   a high cut (12 dB/oct): ~500 Hz .. 15 kHz, or off
 *   DRIVE  saturation: a soft clip, then back to the level that went in (harmonics, not loudness)
 *   COMP   a compressor in one knob: the threshold down to -30 dB at 4:1, the level made up after
 *
 * Each filter is a state-variable filter (trapezoidal: steady at low frequencies in whole numbers), the shelves and the
 * bell its outputs mixed back with the input. Nothing runs that sits at its neutral setting, and a track with all of
 * them neutral costs nothing. When the two sides are the same (most sounds), they are worked out once. The code runs
 * from flash: render_part calls it through a pointer (tools/build_fw.py hot_sections). */

enum { TF_LCUT, TF_LOW, TF_MID, TF_HIGH, TF_HCUT, TF_NF };   /* the filters */
typedef struct {
    int32_t a1, a2, a3, k;       /* Q16 */
    int32_t A;                   /* a shelf's or the bell's gain - 1 (Q12); 0: not used */
} tf_coef_t;
typedef struct {
    uint8_t key[8];              /* the settings the coefficients were made for */
    uint8_t on;                  /* which filters run (bits) */
    tf_coef_t c[TF_NF];
    int32_t s[2][TF_NF][2];      /* each side's filter states */
    int32_t env, cg;             /* the compressor: its level follower, its gain at the last block's end (Q15) */
    int32_t dg;                  /* the drive's level after (Q12) at the last block's end */
    int32_t red;                 /* its pull now, 0..255 (the screen) */
} tfx_t;
static tfx_t tfx[NPART] LP_BIG;

/* tan(pi f / fs), Q16, for f up to ~15 kHz (its series to x^7: within 0.5 % below 10 kHz) */
static int32_t tf_g(int32_t hz)
{
    int32_t x = (lp_clamp(hz, 10, 15000) * 4781) >> 10;   /* pi f / 44100, Q16 */
    int32_t x2 = (int32_t)(((int64_t)x * x) >> 16), x3 = (int32_t)(((int64_t)x * x2) >> 16);
    int32_t x5 = (int32_t)(((int64_t)x3 * x2) >> 16), x7 = (int32_t)(((int64_t)x5 * x2) >> 16);
    return x + x3 / 3 + x5 * 2 / 15 + x7 * 17 / 315;
}

static void tf_svf(tf_coef_t *c, int32_t hz, int32_t k)
{
    int32_t g = tf_g(hz), d = 65536 + (int32_t)(((int64_t)g * (g + k)) >> 16);
    c->k = k;
    c->a1 = (int32_t)(0xFFFFFFFFu / (uint32_t)d);   /* 1 / d (Q16): d >= 1.0 */
    c->a2 = (int32_t)(((int64_t)g * c->a1) >> 16);
    c->a3 = (int32_t)(((int64_t)g * c->a2) >> 16);
}

/* the settings to coefficients, when they change */
static void tf_setup(int p, const uint8_t *v)
{
    tfx_t *t = &tfx[p];
    tf_coef_t *c = t->c;
    int i;
    for (i = 0; i < 8 && t->key[i] == v[i]; i++)
        ;
    if (i == 8)
        return;
    lp_memcpy(t->key, v, 8);
    t->on = 0;
    if (v[4]) {                                  /* LCUT: 20 Hz x 2^(0 .. 5.6) */
        tf_svf(&c[TF_LCUT], (20 * xe_exp2q8(v[4] * 11)) >> 8, 92682);   /* (k = sqrt 2: Butterworth) */
        t->on |= 1u << TF_LCUT;
    }
    if (v[0] != 64) {                            /* LOW: +-12 dB at 150 Hz */
        tf_svf(&c[TF_LOW], 150, 92682);
        c[TF_LOW].A = (xe_exp2q8((v[0] - 64) * 8) << 4) - 4096;
        t->on |= 1u << TF_LOW;
    }
    if (v[1] != 64) {                            /* MID: +-12 dB at 150 Hz x 2^(0 .. 5.7), Q 1 */
        tf_svf(&c[TF_MID], (150 * xe_exp2q8(v[2] * 11)) >> 8, 65536);
        c[TF_MID].A = (xe_exp2q8((v[1] - 64) * 8) << 4) - 4096;
        t->on |= 1u << TF_MID;
    }
    if (v[3] != 64) {                            /* HIGH: +-12 dB above 5 kHz */
        tf_svf(&c[TF_HIGH], 5000, 92682);
        c[TF_HIGH].A = (xe_exp2q8((v[3] - 64) * 8) << 4) - 4096;
        t->on |= 1u << TF_HIGH;
    }
    if (v[5] < 127) {                            /* HCUT: 500 Hz x 2^(0 .. 5) */
        tf_svf(&c[TF_HCUT], (500 * xe_exp2q8(v[5] * 10)) >> 8, 92682);
        t->on |= 1u << TF_HCUT;
    }
}

/* one side's filters over a block, in place (quiet: its input all 0) */
static void tf_run(tfx_t *t, int side, int32_t *x, int quiet)
{
    int f, i;
    for (f = 0; f < TF_NF; f++) {
        const tf_coef_t *c = &t->c[f];
        int32_t ic1 = t->s[side][f][0], ic2 = t->s[side][f][1];
        if (!((t->on >> f) & 1u))
            continue;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t in = x[i], v3 = in - ic2, v1, v2;
            v1 = (int32_t)(((int64_t)c->a1 * ic1 + (int64_t)c->a2 * v3) >> 16);
            v2 = ic2 + (int32_t)(((int64_t)c->a2 * ic1 + (int64_t)c->a3 * v3) >> 16);
            ic1 = 2 * v1 - ic1;
            ic2 = 2 * v2 - ic2;
            if (f == TF_LCUT)                    /* the high-pass: what is left */
                x[i] = in - (int32_t)(((int64_t)c->k * v1) >> 16) - v2;
            else if (f == TF_HCUT)
                x[i] = v2;
            else if (f == TF_LOW)                /* the shelves and the bell: the input, and (A - 1) of a band */
                x[i] = in + (int32_t)(((int64_t)v2 * c->A) >> 12);
            else if (f == TF_HIGH)
                x[i] = in + (int32_t)(((int64_t)(in - (int32_t)(((int64_t)c->k * v1) >> 16) - v2) * c->A) >> 12);
            else
                x[i] = in + (int32_t)(((int64_t)v1 * c->A) >> 12);   /* (k = 1: the band at its peak is 1) */
        }
        if (quiet && ic1 > -64 && ic1 < 64 && ic2 > -64 && ic2 < 64)
            ic1 = ic2 = 0;                       /* (settled: to exactly 0, so the part can sleep) */
        t->s[side][f][0] = ic1;
        t->s[side][f][1] = ic2;
    }
}

static void track_fx(int p, int32_t *L, int32_t *R)
{
    tfx_t *t = &tfx[p];
    const uint8_t *v = part[p].ins;
    int i, mono = 1, ql = 1, qr = 1;
    tf_setup(p, v);
    for (i = 0; i < LP_BLOCK; i++) {
        mono &= L[i] == R[i];
        ql &= !L[i];
        qr &= !R[i];
    }
    if (t->on) {
        tf_run(t, 0, L, ql);
        if (mono)
            lp_memcpy(R, L, LP_BLOCK * sizeof *R);
        else
            tf_run(t, 1, R, qr);
    }
    if (v[6]) {   /* DRIVE: 1x .. ~30x into a soft clip, then back to the level that went in (the input's and the
                   * output's mean level a block, their ratio followed smoothly): it adds harmonics, not loudness */
        int32_t g = 32 * xe_exp2q8(v[6] * 10) >> 8, lg0 = t->dg ? t->dg : 4096, lg1;
        uint32_t ein = 0, eout = 0;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t a = L[i] < 0 ? -L[i] : L[i], y = softclip((int32_t)(((int64_t)(L[i] >> 1) * g) >> 5)) * 4;
            ein += (uint32_t)a >> 4;
            eout += (uint32_t)(y < 0 ? -y : y) >> 4;
            L[i] = y;
            if (!mono)
                R[i] = softclip((int32_t)(((int64_t)(R[i] >> 1) * g) >> 5)) * 4;
        }
        while (ein > 65535u || eout > 65535u) {
            ein >>= 1;
            eout >>= 1;
        }
        lg1 = eout ? (int32_t)((ein << 12) / eout) : lg0;   /* (Q12) */
        lg1 = lp_clamp(lg1, 256, 4096 * 4);
        lg1 = lg0 + ((lg1 - lg0) >> 3);                       /* (followed over ~8 blocks) */
        t->dg = lg1;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t gg = lg0 + (((lg1 - lg0) * i) >> 5);
            L[i] = (int32_t)(((int64_t)L[i] * gg) >> 12);
            R[i] = mono ? L[i] : (int32_t)(((int64_t)R[i] * gg) >> 12);
        }
    } else {
        t->dg = 0;
    }
    if (v[7]) {                                  /* COMP: the threshold 0 .. -30 dB at 4:1, made up ~half the way */
        int32_t pk = 0, thr = (32768 * xe_exp2q8(-v[7] * 10)) >> 8, g0 = t->cg ? t->cg : 32768, g1, mk;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t a = L[i] < 0 ? -L[i] : L[i], b = R[i] < 0 ? -R[i] : R[i];
            pk = a > pk ? a : pk;
            pk = b > pk ? b : pk;
        }
        if (pk > t->env)
            t->env += (pk - t->env) >> 1;        /* (up in a block or two) */
        else
            t->env -= (t->env >> 7) + (t->env > 0);   /* (down: ~100 ms) */
        if (t->env > thr) {                      /* (thr + (env - thr) / 4) / env, in 32 bits */
            uint32_t n = (uint32_t)(thr + ((t->env - thr) >> 2)), e = (uint32_t)t->env;
            while (e > 65535u) {
                n >>= 1;
                e >>= 1;
            }
            g1 = (int32_t)((n << 15) / (e ? e : 1));
        } else {
            g1 = 32768;
        }
        t->cg = g1;
        t->red = lp_clamp((32768 - g1) >> 7, 0, 255);
        mk = xe_exp2q8(v[7] * 5);                /* (Q8: up to ~+15 dB) */
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t gg = (int32_t)((((int64_t)(g0 + (((g1 - g0) * i) >> 5))) * mk) >> 8);
            L[i] = (int32_t)(((int64_t)L[i] * gg) >> 15);
            R[i] = mono ? L[i] : (int32_t)(((int64_t)R[i] * gg) >> 15);
        }
    } else {
        t->env = 0;
        t->cg = 0;
        t->red = 0;
    }
}
