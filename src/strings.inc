/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the string machine (included by synth.c after pluck.inc; 9 Dec). The 1970s string ensemble's sound,
 * Loupe's own code:
 *
 *   registers  three sawtooths a note, 16' (cello), 8' (viola), 4' (violin), each with its own level
 *   BRIGHT     a low-pass on them all (12 dB); ATK and REL the notes' swell and fade (each note its own)
 *   ENSEMBLE   what made those machines: three delays swept by two slow and fast waves a third of a turn apart,
 *              summed into the two sides; ERATE its speed, WIDTH how far apart the sides are
 *   phaser     four allpass stages swept by a slow wave, mixed with the dry (the sound of a famous 1976 album):
 *              its depth, rate and feedback
 *   DETUNE     each note a little off the others, as an old machine drifts
 *   TUNE       the whole instrument in semitones
 *
 * The render runs from flash, called through a pointer, and calls only inline helpers (as the organ's). */

static const ppage_t PAGES_STRINGS[2] = {
    {"STRINGS", {
        {"VLN", "VIOLIN 4'", SM_VIOLIN, 0, 127, PF_PCT, 0},
        {"VLA", "VIOLA 8'", SM_VIOLA, 0, 127, PF_PCT, 0},
        {"CELL", "CELLO 16'", SM_CELLO, 0, 127, PF_PCT, 0},
        {"BRT", "BRIGHTNESS", SM_BRIGHT, 0, 127, PF_PCT, 0},
        {"ATK", "ATTACK", SM_ATK, 0, 127, PF_PCT, 0},
        {"REL", "RELEASE", SM_REL, 0, 127, PF_PCT, 0},
        {"ENS", "ENSEMBLE", SM_ENS, 0, 127, PF_PCT, 0},
        {"VEL", "VELOCITY", SM_VEL, 0, 127, PF_PCT, 0},
    }},
    {"MORE", {
        {"ERAT", "ENSEMBLE RATE", SM_ERATE, 0, 127, PF_BIP, 0},
        {"PHAS", "PHASER", SM_PHASE, 0, 127, PF_PCT, 0},
        {"PRAT", "PHASER RATE", SM_PRATE, 0, 127, PF_PCT, 0},
        {"PFB", "PHASER FEEDBACK", SM_PFDBK, 0, 127, PF_PCT, 0},
        {"DTN", "DETUNE", SM_DETUNE, 0, 127, PF_PCT, 0},
        {"WIDE", "WIDTH", SM_WIDTH, 0, 127, PF_PCT, 0},
        {"TUNE", "TUNE", SM_TUNE, 0, 48, PF_ST, 0},
        {"VOL", "VOLUME", SM_VOL, 0, 127, PF_PCT, 0},
    }},
};

/*                               VLN VLA CELL BRT ATK REL ENS VEL  ERAT PHAS PRAT PFB DTN WIDE TUNE VOL */
static const xpreset_t STRINGS_PRESETS[] = {
    {"SOLINA",        {100, 90, 0, 84, 34, 56, 112, 50,            64, 0, 30, 40, 18, 70, 24, 70}},
    {"ENSEMBLE",      {50, 100, 90, 56, 56, 80, 127, 50,           36, 0, 30, 40, 26, 110, 24, 60}},
    {"OXYGENE",       {100, 100, 30, 100, 46, 90, 120, 40,         64, 127, 16, 110, 20, 100, 24, 56}},
    {"VIOLINS",       {127, 0, 0, 120, 18, 46, 64, 70,             80, 0, 30, 40, 10, 56, 24, 72}},
    {"CELLOS",        {0, 30, 127, 34, 44, 64, 70, 60,             52, 0, 30, 40, 12, 36, 24, 78}},
    {"SLOW STRINGS",  {80, 90, 50, 64, 118, 116, 116, 40,          56, 0, 30, 40, 22, 96, 24, 90}},
    {"80S POP",       {100, 60, 30, 116, 0, 18, 96, 70,            72, 64, 90, 60, 10, 70, 24, 84}},
    {"DARK PAD",      {0, 60, 110, 18, 96, 124, 127, 40,           44, 80, 8, 80, 34, 120, 24, 72}},
    {"DRIFT",         {90, 90, 40, 76, 24, 60, 0, 50,              64, 0, 30, 40, 64, 64, 24, 50}},
    {"OCTAVES",       {120, 0, 120, 92, 30, 60, 100, 50,           64, 0, 30, 40, 16, 80, 24, 62}},
    {"VIBRATO",       {100, 80, 20, 80, 20, 50, 127, 60,           127, 0, 30, 40, 10, 64, 24, 66}},
};
#define STRINGS_NPRESET ((int)(sizeof STRINGS_PRESETS / sizeof STRINGS_PRESETS[0]))

#define SM_EB 1024               /* the ensemble's line (23 ms) */
typedef struct {
    uint32_t ph[3];              /* 16', 8', 4' */
    int32_t env;                 /* Q15 */
    int16_t det;                 /* DETUNE: its offset (1/16 semitone, / 8) */
    uint8_t note, gate, live, vel;
    uint16_t velg;               /* (17 Dec) the velocity's level, Q15 (vel_gain) */
    uint32_t age;
} svoice_t;
typedef struct {
    svoice_t v[NVOICE];
    int16_t ebuf[SM_EB];
    uint16_t ew, quiet;
    uint32_t sph, fph, pph;      /* the ensemble's slow and fast waves, the phaser's */
    int32_t ed[3];               /* the ensemble's delays at the last block's end (Q8) */
    int32_t pa;                  /* the phaser's coefficient then (Q15) */
    int32_t lp1, lp2;            /* BRIGHT's two low-passes */
    int32_t ax[4], ay[4], pfb;   /* the phaser's stages; its feedback */
} strings_part_t;

static strings_part_t *strings_of(int p);   /* synth.c: the part's engine memory */

static void strings_reset(int p)
{
    strings_part_t *sp = strings_of(p);
    int k;
    lp_memset(sp, 0, sizeof *sp);
    for (k = 0; k < 3; k++)
        sp->ed[k] = 353 << 8;
    sp->pa = 30000;
}

static void strings_note(int p, int note, int vel, int on)
{
    strings_part_t *sp = strings_of(p);
    svoice_t *v;
    int k, best = -1;
    note = lp_clamp(note, 0, 127);
    if (!on) {
        for (k = 0; k < NVOICE; k++)
            if (sp->v[k].live && sp->v[k].gate && sp->v[k].note == note)
                sp->v[k].gate = 0;
        return;
    }
    for (k = 0; k < NVOICE && best < 0; k++)     /* the same note again: its voice */
        if (sp->v[k].live && sp->v[k].note == note)
            best = k;
    for (k = 0; k < NVOICE && best < 0; k++)
        if (!sp->v[k].live)
            best = k;
    if (best < 0) {                              /* steal: released longest ago, then the oldest */
        best = 0;
        for (k = 1; k < NVOICE; k++) {
            int ar = !sp->v[k].gate, bb = !sp->v[best].gate;
            if ((ar && !bb) || (ar == bb && sp->v[k].age < sp->v[best].age))
                best = k;
        }
    }
    v = &sp->v[best];
    if (!v->live) {                              /* (a divide-down machine's notes are never in step) */
        v->env = 0;
        for (k = 0; k < 3; k++)
            v->ph[k] = (uint32_t)(voice_clock * 2654435761u) + (uint32_t)k * 1431655765u;
    }
    {
        static const int8_t DS[8] = {0, 3, -2, 5, -4, 1, -5, 2};
        v->det = (int16_t)(DS[voice_clock & 7] * trk[p].p[SM_DETUNE] / 16);
    }
    v->note = (uint8_t)note;
    v->vel = (uint8_t)lp_clamp(vel, 1, 127);
    v->velg = (uint16_t)vel_gain(v->vel, trk[p].p[SM_VEL]);
    v->gate = 1;
    v->live = 1;
    v->age = ++voice_clock;
    sp->quiet = 0;
}

static void strings_all_off(int p)
{
    strings_part_t *sp = strings_of(p);
    int k;
    for (k = 0; k < NVOICE; k++)
        sp->v[k].gate = 0;
}

static int strings_voices(int p)
{
    strings_part_t *sp = strings_of(p);
    int k, n = 0;
    for (k = 0; k < NVOICE; k++)
        n += sp->v[k].live;
    return n;
}

static void strings_render(int p, int32_t *L, int32_t *R)
{
    strings_part_t *sp = strings_of(p);
    const int16_t *m = trk[p].p;
    const part_t *pt = &part[p];
    int32_t mono[LP_BLOCK], i, k, anyv = 0;
    int32_t g4 = m[SM_VIOLIN] * 258, g8 = m[SM_VIOLA] * 258, g16 = m[SM_CELLO] * 258;
    int32_t ka = 65536 - xe_halfk((3 * xe_exp2q8(m[SM_ATK] * 20) >> 8) * 2 / 7);   /* full in 3 ms .. 3 s */
    int32_t kr = 65536 - xe_halfk((20 * xe_exp2q8(m[SM_REL] * 16) >> 8) / 6);       /* -36 dB in 20 ms .. 5 s */
    lp_memset(mono, 0, sizeof mono);
    for (k = 0; k < NVOICE; k++) {
        svoice_t *v = &sp->v[k];
        uint32_t i16, i8, i4, p16, p8, p4;
        int32_t e0, e1, lv;
        if (!v->live)
            continue;
        e0 = v->env;
        if (v->gate) {
            e1 = e0 + (int32_t)(((int64_t)(36000 - e0) * ka) >> 16) + 1;   /* (toward a little over 1: it gets there) */
            if (e1 > 32767)
                e1 = 32767;
        } else {
            e1 = e0 - (int32_t)(((int64_t)e0 * kr) >> 16) - 1;
            if (e1 <= 0) {
                v->live = 0;
                v->env = 0;
                continue;
            }
        }
        v->env = e1;
        anyv = 1;
        lv = v->velg;                            /* (velocity: as much as VEL says; 17 Dec: in decibels, vel_gain) */
        e0 = (e0 * (lv >> 1)) >> 14;
        e1 = (e1 * (lv >> 1)) >> 14;
        i8 = xe_pinc(v->note * 16 + pt->bend16 + (m[SM_TUNE] - 24) * 16 + v->det / 8);
        i16 = i8 >> 1;
        i4 = i8 << 1;
        p16 = v->ph[0];
        p8 = v->ph[1];
        p4 = v->ph[2];
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t s = 0;
            if (g16)
                s += (osc_saw(p16, i16) * g16) >> 15;
            if (g8)
                s += (osc_saw(p8, i8) * g8) >> 15;
            if (g4 && i4 < 0x7FFFFFFFu)
                s += (osc_saw(p4, i4) * g4) >> 15;
            mono[i] += (s * ((e0 + (((e1 - e0) * i) >> 5)) >> 1)) >> 14;
            p16 += i16;
            p8 += i8;
            p4 += i4;
        }
        v->ph[0] = p16;
        v->ph[1] = p8;
        v->ph[2] = p4;
    }
    {   /* BRIGHT: two one-pole low-passes, ~500 Hz .. open (each settles at exactly its input) */
        int32_t kk = 12 + m[SM_BRIGHT] * 244 / 127, a = sp->lp1, b = sp->lp2;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t st = ((mono[i] - a) * kk) >> 8;
            a = st ? a + st : mono[i];
            st = ((a - b) * kk) >> 8;
            b = st ? b + st : a;
            mono[i] = b;
        }
        sp->lp1 = a;
        sp->lp2 = b;
    }
    if (m[SM_PHASE]) {  /* the phaser: four first-order allpasses swept ~200 Hz .. 2 kHz, mixed with the dry */
        int32_t a0 = sp->pa, a1, w, fb = m[SM_PFDBK] * 180, mix = m[SM_PHASE] * 129, y = sp->pfb, j;
        sp->pph += (uint32_t)(97391u * 32u) * (uint32_t)(5 + m[SM_PRATE] * 95 / 127) / 100u;   /* 0.05 .. 1 Hz */
        w = 934 * xe_exp2q8((sine_i(sp->pph) + 32768) * 425 >> 15) >> 8;   /* 2 pi f / fs (Q15): 0.028 .. 0.28 */
        a1 = 32768 - w;
        sp->pa = a1;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t a = a0 + (((a1 - a0) * i) >> 5), x = mono[i] + (int32_t)(((int64_t)y * fb) >> 15);
            for (j = 0; j < 4; j++) {            /* y = a (x - y1) + x1 */
                int32_t o = sp->ax[j] + (int32_t)(((int64_t)a * (x - sp->ay[j])) >> 15);
                sp->ax[j] = x;
                sp->ay[j] = o;
                x = o;
            }
            y = x;
            mono[i] += (int32_t)(((int64_t)(y - mono[i]) * mix) >> 16);   /* (full: half and half, the notches) */
        }
        sp->pfb = y;
    }
    {   /* the ensemble: three taps of one line, each swept by a slow and a fast wave, a third of a turn apart */
        int32_t e = m[SM_ENS] * 258, wd = m[SM_WIDTH] * 258, d0[3], d1[3], t;
        uint32_t w = sp->ew, rate = (uint32_t)xe_exp2q8((m[SM_ERATE] - 64) * 4);   /* 0.5x .. 2x (Q8) */
        sp->sph += (1963403u >> 8) * rate;       /* 0.63 Hz (a block's phase: f x 2^32 x 32 / 44100) */
        sp->fph += (19634032u >> 8) * rate;      /* 6.3 Hz */
        for (t = 0; t < 3; t++) {
            uint32_t off = (uint32_t)t * 1431655765u;
            d0[t] = sp->ed[t];
            d1[t] = (353 << 8) + (sine_i(sp->sph + off) * 3 >> 1) + (sine_i(sp->fph + off) * 9 >> 6);  /* 8 ms, +-4.4, +-0.4 */
            d1[t] = clamp(d1[t], 8 << 8, (SM_EB - 4) << 8);
            sp->ed[t] = d1[t];
        }
        for (t = 0; t < 3; t++) {                /* (the sweeps a sample on: d0 + (d1 - d0) i / 32, by adding) */
            d1[t] -= d0[t];
            d0[t] <<= 5;
        }
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t x = mono[i], y[3], mo, l, r;
            sp->ebuf[w] = (int16_t)clamp(x >> 4, -32768, 32767);
            for (t = 0; t < 3; t++) {
                int32_t d = d0[t] >> 5, fr = d & 255;
                uint32_t at = (w - (uint32_t)(d >> 8)) & (SM_EB - 1u);
                int32_t a = sp->ebuf[at], c = sp->ebuf[(at - 1u) & (SM_EB - 1u)];
                y[t] = (a + (((c - a) * fr) >> 8)) * 16;
                d0[t] += d1[t];
            }
            mo = (int32_t)(((int64_t)(y[0] + y[1] + y[2]) * 21845) >> 16);   /* (/ 3, no divide) the middle, and the
                                                                            * outer taps' difference to the sides */
            l = (int32_t)(((int64_t)(y[0] - y[2]) * wd) >> 17);
            r = mo - l;
            l = mo + l;
            L[i] += x + (int32_t)(((int64_t)(l - x) * e) >> 15);
            R[i] += x + (int32_t)(((int64_t)(r - x) * e) >> 15);
            w = (w + 1u) & (SM_EB - 1u);
        }
        sp->ew = (uint16_t)w;
    }
    if (anyv)
        sp->quiet = 0;
    else if (sp->quiet < 64 && ++sp->quiet == 64) {   /* everything faded (the line flushed): the filters to 0 */
        lp_memset(sp->ax, 0, sizeof sp->ax);
        lp_memset(sp->ay, 0, sizeof sp->ay);
        sp->pfb = sp->lp1 = sp->lp2 = 0;
    }
}
