/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the third shared effect (included by synth.c after fx.inc; 10 Dec): a chorus or a flanger, fed by each
 * track's MOD send (as the reverb and the delay are by theirs), its wet back into the mix in stereo.
 *
 *   CHORUS   two taps of one line around 12 ms, swept a quarter turn apart (the two sides): a wider, thicker sound
 *   FLANGER  two taps swept from 0.3 ms up to ~4 ms, a quarter turn apart, fed back: the jet sweep; with the dry
 *            in the mix the notches move
 *   RATE     the sweep: 0.05 .. 8 Hz;  DEPTH how far;  FDBK how much of the left tap goes back in (the flanger's
 *            edge; a chorus takes less)
 *
 * Memory: a line of 1024 (23 ms). Its code runs from flash: fx_buses calls it through a pointer. When nothing comes in,
 * it stops after its line has emptied (its feedback's tail included) */

#define MD_LEN 1024
static int16_t md_buf[MD_LEN] LP_BIG;
static struct {
    uint16_t w, quiet;
    uint32_t ph;                 /* the sweep */
    int32_t d0[2];               /* the taps' delays at the last block's end (Q8) */
    int32_t fb;                  /* the left tap's last sample (fed back) */
} md;

static void md_reset(void)
{
    lp_memset(md_buf, 0, sizeof md_buf);
    lp_memset(&md, 0, sizeof md);
}

static inline __attribute__((always_inline)) int32_t md_tap(uint32_t w, int32_t d)
{
    uint32_t at = (w - (uint32_t)(d >> 8)) & (MD_LEN - 1u);
    int32_t a = md_buf[at], c = md_buf[(at - 1u) & (MD_LEN - 1u)];
    return a + (((c - a) * (d & 255)) >> 8);
}

/* in: the MOD send's mono sum; adds the wet into wl / wr. Returns 1 while it sounds */
static int mod_fx(const int32_t *in, int32_t *wl, int32_t *wr)
{
    int32_t i, s, any = 0, fl = fxg[FXG_MTYPE] == 1, dep = fxg[FXG_MDEPTH], rate = fxg[FXG_MRATE];
    int32_t fbk = fxg[FXG_MFDBK] * (fl ? 230 : 100), d1[2], y = md.fb;   /* (feedback: up to 0.9, a chorus 0.4) */
    uint32_t w = md.w;
    for (i = 0; i < LP_BLOCK; i++)
        any |= in[i];
    if (!any) {
        if (md.quiet > MD_LEN / LP_BLOCK + 32)
            return 0;
        if (++md.quiet == MD_LEN / LP_BLOCK + 32) {   /* (emptied: from exactly 0 when it starts again) */
            lp_memset(md_buf, 0, sizeof md_buf);
            md.fb = 0;
            return 0;
        }
    } else {
        md.quiet = 0;
    }
    md.ph += (97391u * 32u / 100u) * (uint32_t)(5 + rate * rate * 795 / 16129);   /* 0.05 .. 8 Hz */
    for (s = 0; s < 2; s++) {
        int32_t sn = sine_i(md.ph + (uint32_t)s * 0x40000000u);
        if (fl)                                  /* 0.3 ms + up to ~4 ms (Q8) */
            d1[s] = (13 << 8) + (int32_t)(((int64_t)(sn + 32768) * dep * 176) >> 15);
        else                                     /* 12 ms +- up to 6 ms (Q8) */
            d1[s] = (529 << 8) + (int32_t)(((int64_t)sn * dep * 535) >> 15);
        d1[s] = clamp(d1[s], 2 << 8, (MD_LEN - 4) << 8);
    }
    if (!md.d0[0])
        md.d0[0] = d1[0], md.d0[1] = d1[1];
    for (i = 0; i < LP_BLOCK; i++) {
        int32_t dl = md.d0[0] + (((d1[0] - md.d0[0]) * i) >> 5), dr = md.d0[1] + (((d1[1] - md.d0[1]) * i) >> 5);
        int32_t x = in[i] + (int32_t)(((int64_t)y * fbk) >> 15), yr;
        md_buf[w] = (int16_t)clamp(x >> 3, -32767, 32767);
        y = md_tap(w, dl) * 8;
        yr = md_tap(w, dr) * 8;
        wl[i] += y;
        wr[i] += yr;
        w = (w + 1u) & (MD_LEN - 1u);
    }
    md.w = (uint16_t)w;
    md.fb = y;
    md.d0[0] = d1[0];
    md.d0[1] = d1[1];
    return 1;
}
