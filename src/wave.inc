/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the wavetable synth (included by synth.c after strings.inc; 10 Dec). Loupe's own code and waves
 * (tools/gen_waves.py):
 *
 *   BANK     eight banks of eight waves: BASIC, PULSE, SYNC, FM, VOCAL, RESO, ORGAN, DIGITAL
 *   POS      where in the bank: between two waves, the sound is a blend of both; the envelope (PENV, +-), the LFO
 *            (PLFO at RATE) and the mod wheel move it while a note plays
 *   OSC B    a second oscillator on the same wave, DTUN cents off (up to ~50): a thicker sound; SUB a sine an
 *            octave down
 *   filter   a low-pass (CUT, RES), opened by the envelope (FENV, +-) and a little by the key
 *   ADSR     one envelope for the level, the position and the filter
 *
 * Each wave is kept for five octaves (fewer harmonics higher up): a note reads the copy whose harmonics stay under
 * ~19 kHz, so nothing aliases. The render runs from flash through a pointer and calls only inline helpers (as the
 * organ's). */

#include "wave_tables.h"

static const ppage_t PAGES_WAVE[2] = {
    {"WAVE", {
        {"BANK", "WAVE BANK", WT_BANK, 0, WT_NB - 1, PF_ENUM, WT_BANK_NAMES},
        {"POS", "WAVE POSITION", WT_POS, 0, 127, PF_PCT, 0},
        {"PENV", "ENV > POSITION", WT_PENV, 0, 127, PF_BIP, 0},
        {"PLFO", "LFO > POSITION", WT_PLFO, 0, 127, PF_PCT, 0},
        {"RATE", "LFO RATE", WT_RATE, 0, 127, PF_PCT, 0},
        {"DTUN", "OSC B DETUNE", WT_DTUN, 0, 127, PF_PCT, 0},
        {"OSCB", "OSC B LEVEL", WT_OSCB, 0, 127, PF_PCT, 0},
        {"SUB", "SUB OSC", WT_SUB, 0, 127, PF_PCT, 0},
    }},
    {"FILTER/AMP", {
        {"CUT", "CUTOFF", WT_CUT, 0, 127, PF_PCT, 0},
        {"RES", "RESONANCE", WT_RES, 0, 127, PF_PCT, 0},
        {"FENV", "ENV > CUTOFF", WT_FENV, 0, 127, PF_BIP, 0},
        {"ATK", "ATTACK", WT_ATK, 0, 127, PF_PCT, 0},
        {"DEC", "DECAY", WT_DEC, 0, 127, PF_PCT, 0},
        {"SUS", "SUSTAIN", WT_SUS, 0, 127, PF_PCT, 0},
        {"REL", "RELEASE", WT_REL, 0, 127, PF_PCT, 0},
        {"VOL", "VOLUME", WT_VOL, 0, 127, PF_PCT, 0},
    }},
};

enum { WB_BASIC, WB_PULSE, WB_SYNC, WB_FM, WB_VOCAL, WB_RESO, WB_ORGAN, WB_DIGITAL };
/*                               BANK        POS PENV PLFO RATE DTUN OSCB SUB  CUT RES FENV ATK DEC SUS REL VOL */
static const xpreset_t WAVE_PRESETS[] = {
    {"SWEEP PAD",    {WB_RESO, 10, 100, 24, 20, 30, 100, 0,       100, 20, 72, 70, 90, 90, 84, 64}},
    {"VOX",          {WB_VOCAL, 0, 64, 100, 50, 20, 90, 0,        110, 10, 64, 30, 64, 110, 60, 70}},
    {"SYNC LEAD",    {WB_SYNC, 16, 110, 0, 40, 12, 70, 20,        112, 30, 72, 2, 56, 70, 36, 80}},
    {"FM KEYS",      {WB_FM, 10, 104, 0, 40, 8, 50, 0,            120, 0, 64, 0, 70, 30, 50, 112}},
    {"PWM STRINGS",  {WB_PULSE, 30, 64, 60, 28, 36, 110, 0,       92, 10, 70, 60, 80, 100, 76, 56}},
    {"DIGI BELL",    {WB_DIGITAL, 20, 100, 0, 40, 16, 60, 0,      120, 0, 64, 0, 76, 0, 76, 127}},
    {"WAVE BASS",    {WB_BASIC, 70, 48, 0, 40, 6, 60, 100,        52, 50, 92, 0, 50, 60, 24, 72}},
    {"ORGAN WAVE",   {WB_ORGAN, 40, 64, 20, 50, 10, 60, 0,        120, 0, 64, 4, 64, 127, 30, 64}},
    {"GROWL",        {WB_FM, 40, 64, 100, 74, 20, 80, 60,         80, 50, 70, 2, 64, 100, 30, 56}},
    {"INIT",         {WB_BASIC, 64, 64, 0, 40, 0, 0, 0,           127, 0, 64, 0, 64, 127, 20, 72}},
    {"CHOIR",        {WB_VOCAL, 30, 64, 60, 10, 24, 100, 0,       96, 0, 64, 90, 80, 110, 90, 58}},
    {"RESO PLUCK",   {WB_RESO, 0, 120, 0, 40, 10, 40, 0,          110, 40, 90, 0, 74, 0, 60, 127}},
    {"DIGI HARP",    {WB_DIGITAL, 60, 40, 0, 40, 20, 80, 0,       127, 0, 64, 0, 86, 0, 84, 88}},
    {"SUB BASS",     {WB_BASIC, 0, 64, 0, 40, 0, 0, 100,          127, 0, 64, 0, 64, 127, 16, 52}},
    {"PULSE BASS",   {WB_PULSE, 60, 30, 0, 40, 8, 60, 70,         40, 96, 110, 0, 56, 30, 30, 127}},
};
#define WAVE_NPRESET ((int)(sizeof WAVE_PRESETS / sizeof WAVE_PRESETS[0]))

typedef struct {
    uint32_t pa, pb, ps;         /* osc A's, B's and the sub's phase */
    int32_t env;                 /* Q15 */
    int32_t ic1, ic2;            /* the filter */
    uint8_t stage, note, gate, live;   /* stage: 0 attack, 1 decay, 2 sustain, 3 release */
    uint8_t vel, side;           /* side: the voice a little left (0) or right (1) */
    uint16_t velg;               /* (17 Dec) the velocity's level, Q15 (vel_gain) */
    uint32_t age;
} wvoice_t;
typedef struct {
    wvoice_t v[NVOICE];
    uint32_t lph;                /* the LFO */
} wave_part_t;

static wave_part_t *wave_of(int p);     /* synth.c: the part's engine memory */

static void wave_reset(int p)
{
    lp_memset(wave_of(p), 0, sizeof *wave_of(p));
}

static void wave_note(int p, int note, int vel, int on)
{
    wave_part_t *wp = wave_of(p);
    wvoice_t *v;
    int k, best = -1;
    note = lp_clamp(note, 0, 127);
    if (!on) {
        for (k = 0; k < NVOICE; k++)
            if (wp->v[k].live && wp->v[k].gate && wp->v[k].note == note) {
                wp->v[k].gate = 0;
                wp->v[k].stage = 3;
            }
        return;
    }
    for (k = 0; k < NVOICE && best < 0; k++)     /* the same note again: its voice */
        if (wp->v[k].live && wp->v[k].note == note)
            best = k;
    for (k = 0; k < NVOICE && best < 0; k++)
        if (!wp->v[k].live)
            best = k;
    if (best < 0) {                              /* steal: released longest ago, then the oldest */
        best = 0;
        for (k = 1; k < NVOICE; k++) {
            int ar = !wp->v[k].gate, bb = !wp->v[best].gate;
            if ((ar && !bb) || (ar == bb && wp->v[k].age < wp->v[best].age))
                best = k;
        }
    }
    v = &wp->v[best];
    if (!v->live) {
        lp_memset(v, 0, sizeof *v);
        v->pb = (uint32_t)voice_clock * 2654435761u;   /* (B not in step with A) */
        v->side = (uint8_t)(voice_clock & 1);
    }
    v->note = (uint8_t)note;
    v->vel = (uint8_t)lp_clamp(vel, 1, 127);
    v->velg = (uint16_t)vel_gain(v->vel, 100);   /* (17 Dec) 64: about -7 dB, 30: -15 */
    v->gate = 1;
    v->live = 1;
    v->stage = 0;
    v->age = ++voice_clock;
}

static void wave_all_off(int p)
{
    wave_part_t *wp = wave_of(p);
    int k;
    for (k = 0; k < NVOICE; k++)
        if (wp->v[k].gate) {
            wp->v[k].gate = 0;
            wp->v[k].stage = 3;
        }
}

static int wave_voices(int p)
{
    wave_part_t *wp = wave_of(p);
    int k, n = 0;
    for (k = 0; k < NVOICE; k++)
        n += wp->v[k].live;
    return n;
}

/* the filter's coefficients: tsvf_coef_k, inlined (cut 0..127 << 8, k damping Q12) */
static inline __attribute__((always_inline)) void wt_coef(tsvf_t *c, int32_t cut, int32_t k)
{
    int32_t i, g, den;
    cut = clamp(cut, 0, 127 << 8);
    i = cut >> 8;
    g = SVF_G[i];
    if (i < 127)
        g += ((SVF_G[i + 1] - g) * (cut & 255)) >> 8;
    den = 4096 + ((g * (g + k)) >> 12);
    c->a1 = (int32_t)((4096u << 13) / (uint32_t)den);
    c->a2 = (c->a1 * g) >> 12;
    c->a3 = (c->a2 * g) >> 12;
}

/* one wave's copy at a phase: lv its octave's copy (0..4), between two points */
static inline __attribute__((always_inline)) int32_t wt_read(const int16_t *w, uint32_t ph, int lv)
{
    static const uint16_t OFF[5] = {0, 256, 384, 448, 480};
    static const uint8_t BITS[5] = {8, 7, 6, 5, 5};
    const int16_t *t = w + OFF[lv];
    uint32_t b = BITS[lv], n = 1u << b, i = ph >> (32 - b), fr = (ph >> (18 - b)) & 0x3FFFu;
    int32_t a = t[i], c = t[(i + 1u) & (n - 1u)];
    return a + (((c - a) * (int32_t)fr) >> 14);
}

static void wave_render(int p, int32_t *L, int32_t *R)
{
    wave_part_t *wp = wave_of(p);
    const int16_t *m = trk[p].p;
    const part_t *pt = &part[p];
    int32_t i, k, lfo;
    int32_t atk = 23777 / ((xe_exp2q8(m[WT_ATK] * 26) >> 8) + 1);    /* (linear: 1 ms .. ~8 s to full) */
    int32_t kd = 65536 - xe_halfk(((5 * xe_exp2q8(m[WT_DEC] * 21)) >> 8) / 6);   /* -36 dB in 5 ms .. ~8 s */
    int32_t kr = 65536 - xe_halfk(((5 * xe_exp2q8(m[WT_REL] * 21)) >> 8) / 6);
    int32_t sus = m[WT_SUS] * 258, gb = m[WT_OSCB] * 258, gs = m[WT_SUB] * 258;
    const int16_t (*bank)[WT_LEN] = WT_DATA[lp_clamp(m[WT_BANK], 0, WT_NB - 1)];
    wp->lph += (97391u * 32u / 100u) * (uint32_t)(5 + (m[WT_RATE] * m[WT_RATE] * 2000) / 16129);   /* 0.05 .. 20 Hz */
    lfo = sine_i(wp->lph);
    for (k = 0; k < NVOICE; k++) {
        wvoice_t *v = &wp->v[k];
        int32_t e0, e1, pos, fi, ff, cut, lv, p16, gl, gr, vg;
        uint32_t ia, ib, is, pa, pb, ps;
        const int16_t *w0, *w1;
        tsvf_t f;
        if (!v->live)
            continue;
        e0 = v->env;                             /* the envelope at this block's end */
        switch (v->stage) {
        case 0:
            e1 = e0 + atk;
            if (e1 >= 32767) {
                e1 = 32767;
                v->stage = 1;
            }
            break;
        case 1:
        case 2:
            e1 = sus + (int32_t)(((int64_t)(e0 - sus) * (65536 - kd)) >> 16);
            if (e1 - sus < 64 && e1 - sus > -64)
                e1 = sus;
            break;
        default:
            e1 = e0 - (int32_t)(((int64_t)e0 * kr) >> 16) - 2;
            break;
        }
        if (e1 <= 0 && v->stage == 3) {
            v->live = 0;
            v->env = 0;
            continue;
        }
        if (e1 < 0)
            e1 = 0;
        v->env = e1;
        /* the position (Q8 of 0..127): the knob, the envelope, the LFO, the mod wheel */
        pos = (m[WT_POS] << 8) + ((m[WT_PENV] - 64) * e1 >> 6) + ((lfo * m[WT_PLFO]) >> 8) + (pt->mod << 7);
        pos = clamp(pos, 0, 127 << 8);
        fi = pos * 7 / (127 << 8);               /* between wave fi and fi + 1 */
        ff = (pos * 7 - fi * (127 << 8)) / 127;  /* (Q8) */
        if (fi >= 7) {
            fi = 6;
            ff = 256;
        }
        w0 = bank[fi];
        w1 = bank[fi + 1];
        p16 = v->note * 16 + pt->bend16;
        lv = clamp((p16 - 995 + 191) / 192, 0, 4);   /* the copy: 64 harmonics up to D4, an octave fewer each 12 */
        ia = xe_pinc(p16);
        ib = xe_pinc(p16 + m[WT_DTUN] / 16);
        is = ia >> 1;
        /* the filter: the knob, the envelope, the key (half) */
        cut = (m[WT_CUT] << 8) + ((m[WT_FENV] - 64) * e1 >> 6) + ((v->note - 60) * 128)
            + (v->vel - 64) * 24;                /* (17 Dec) velocity: harder a little brighter (127: + half an octave) */
        wt_coef(&f, cut, 8192 - m[WT_RES] * 7600 / 127);
        vg = v->velg;                            /* velocity (17 Dec: vel_gain; was 0.5 .. 1 straight) */
        e0 = (e0 * (vg >> 1)) >> 14;
        e1 = (e1 * (vg >> 1)) >> 14;
        gl = v->side ? 2600 : 3100;              /* (a little apart; Q12) */
        gr = v->side ? 3100 : 2600;
        pa = v->pa;
        pb = v->pb;
        ps = v->ps;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t a0 = wt_read(w0, pa, lv), a1 = wt_read(w1, pa, lv), s, y;
            s = a0 + (((a1 - a0) * ff) >> 8);
            if (gb) {
                int32_t b0 = wt_read(w0, pb, lv), b1 = wt_read(w1, pb, lv);
                s += ((b0 + (((b1 - b0) * ff) >> 8)) * gb) >> 15;
            }
            if (gs)
                s += (sine_i(ps) * gs) >> 16;
            y = tsvf_lp(&f, s >> 1, &v->ic1, &v->ic2);
            y = (int32_t)(((int64_t)y * (e0 + (((e1 - e0) * i) >> 5))) >> 15);
            L[i] += (y * gl) >> 10;              /* (x4: about the keys' level) */
            R[i] += (y * gr) >> 10;
            pa += ia;
            pb += ib;
            ps += is;
        }
        v->pa = pa;
        v->pb = pb;
        v->ps = ps;
    }
}
