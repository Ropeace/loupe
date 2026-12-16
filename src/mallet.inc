/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the mallets (included by synth.c after organ.inc; 9 Dec). Struck bars, tines and bells, Loupe's own code:
 * each note is a few modes (decaying sines at the model's ratios to the note: a marimba's 1 : 4 : 10, a free bar's
 * 1 : 2.76 : 5.40 : 8.93, a bell's hum, prime, tierce and nominal ...), struck together:
 *
 *   MODEL    marimba, vibes, xylophone, glockenspiel, kalimba, steel pan, bell, celesta: the modes' ratios, levels
 *            and decays
 *   HARD     the mallet: a soft one strikes the upper modes less and takes a few ms to strike, a hard one at once
 *            (velocity adds to it, as much as VEL says)
 *   DECAY    every mode's time; TONE the upper modes' time against the fundamental's; KTRK shorter high notes
 *   DAMP     what letting go of the key does: 0 lets the note ring (a vibraphone's pedal down), up to a quick stop
 *   RESO     the tube under a bar: the fundamental louder and longer
 *   NOISE    the strike's own sound: a short burst of noise, brighter for a hard mallet
 *   motor    a vibraphone's tremolo: its rate and depth
 *   SPREAD   the notes across the stereo field, low to the left
 *   WARBLE   a second partial beside the fundamental, a few cents off: the slow beat of a bell or a pan
 *   STRETCH  the modes' ratios pulled in or out: from a bar into something stranger
 *   TUNE     the whole instrument in semitones (a glockenspiel sounds two octaves above the keys)
 *
 * The render runs from flash, called through a pointer, and calls only inline helpers (as the organ's). */

enum { MM_MARIMBA, MM_VIBES, MM_XYLO, MM_GLOCK, MM_KALIMBA, MM_PAN, MM_BELL, MM_CELESTA, MM_COUNT };
static const char *const N_MALLET_MODEL[MM_COUNT] = {"MARIMBA", "VIBES", "XYLO", "GLOCK", "KALIMBA", "STEELPAN",
                                                     "BELL", "CELESTA"};

static const ppage_t PAGES_MALLET[2] = {
    {"MALLET", {
        {"MODL", "MODEL", ML_MODEL, 0, MM_COUNT - 1, PF_ENUM, N_MALLET_MODEL},
        {"HARD", "HARDNESS", ML_HARD, 0, 127, PF_PCT, 0},
        {"DCAY", "DECAY", ML_DECAY, 0, 127, PF_BIP, 0},
        {"DAMP", "DAMPING", ML_DAMP, 0, 127, PF_PCT, 0},
        {"TONE", "TONE", ML_TONE, 0, 127, PF_BIP, 0},
        {"RESO", "RESONATOR", ML_RESO, 0, 127, PF_PCT, 0},
        {"NOIS", "STRIKE NOISE", ML_NOISE, 0, 127, PF_PCT, 0},
        {"VEL", "VELOCITY", ML_VEL, 0, 127, PF_PCT, 0},
    }},
    {"MORE", {
        {"RATE", "MOTOR RATE", ML_TRATE, 0, 127, PF_PCT, 0},
        {"TREM", "MOTOR DEPTH", ML_TREM, 0, 127, PF_PCT, 0},
        {"SPRD", "STEREO SPREAD", ML_SPREAD, 0, 127, PF_PCT, 0},
        {"WARB", "WARBLE", ML_WARBLE, 0, 127, PF_PCT, 0},
        {"STRC", "STRETCH", ML_STRETCH, 0, 127, PF_BIP, 0},
        {"KTRK", "KEY TRACK", ML_KTRK, 0, 127, PF_PCT, 0},
        {"TUNE", "TUNE", ML_TUNE, 0, 48, PF_ST, 0},
        {"VOL", "VOLUME", ML_VOL, 0, 127, PF_PCT, 0},
    }},
};

/*                            MODL         HARD DCAY DAMP TONE RESO NOIS VEL  RATE TREM SPRD WARB STRC KTRK TUNE VOL */
static const xpreset_t MALLET_PRESETS[] = {
    {"MARIMBA",       {MM_MARIMBA, 50, 60, 80, 56, 96, 24, 90,     40, 0, 50, 0, 64, 60, 24, 66}},
    {"VIBES",         {MM_VIBES, 64, 80, 20, 70, 60, 14, 80,       56, 60, 50, 6, 64, 40, 24, 70}},
    {"XYLOPHONE",     {MM_XYLO, 120, 40, 90, 80, 30, 64, 100,      40, 0, 50, 0, 64, 70, 36, 108}},
    {"GLOCK",         {MM_GLOCK, 110, 84, 40, 90, 0, 20, 90,       40, 0, 40, 10, 64, 40, 48, 56}},
    {"KALIMBA",       {MM_KALIMBA, 96, 60, 70, 74, 10, 80, 90,     40, 0, 50, 36, 64, 50, 24, 84}},
    {"STEEL PAN",     {MM_PAN, 64, 70, 70, 60, 10, 10, 90,         40, 0, 50, 64, 64, 40, 24, 70}},
    {"BELLS",         {MM_BELL, 96, 100, 20, 70, 0, 20, 80,        40, 0, 70, 70, 64, 30, 12, 32}},
    {"CELESTA",       {MM_CELESTA, 40, 70, 70, 40, 60, 4, 80,      40, 0, 40, 6, 64, 50, 36, 70}},
    {"SOFT MARIMBA",  {MM_MARIMBA, 16, 76, 80, 56, 110, 10, 70,    40, 0, 40, 0, 64, 60, 12, 60}},
    {"MUSIC BOX",     {MM_CELESTA, 124, 50, 60, 96, 0, 50, 60,     40, 0, 30, 24, 72, 40, 48, 76}},
    {"GAMELAN",       {MM_PAN, 100, 90, 40, 80, 0, 30, 90,         40, 0, 60, 90, 90, 30, 24, 60}},
    {"MOTOR VIBES",   {MM_VIBES, 70, 84, 10, 64, 70, 10, 80,       100, 110, 60, 0, 64, 40, 24, 68}},
    {"LOG DRUM",      {MM_MARIMBA, 110, 10, 100, 40, 20, 100, 90,  40, 0, 40, 0, 64, 60, 12, 127}},
    {"CRYSTAL",       {MM_GLOCK, 80, 110, 20, 100, 0, 10, 80,      40, 0, 80, 40, 100, 30, 36, 64}},
};
#define MALLET_NPRESET ((int)(sizeof MALLET_PRESETS / sizeof MALLET_PRESETS[0]))

typedef struct {
    uint16_t r[4];               /* the modes' ratios to the note, Q12 (0: none) */
    uint8_t g[4];                /* their levels, 255 full */
    uint8_t rel[4];              /* their time against the model's, 255 = 1 */
    uint16_t ms;                 /* the fundamental's half-life at middle C, ms */
} mmodel_t;
static const mmodel_t MMODEL[MM_COUNT] = {
    {{4096, 16343, 40755, 0}, {255, 70, 22, 0}, {255, 60, 25, 0}, 260},          /* marimba: 1 3.99 9.95 */
    {{4096, 16384, 40960, 0}, {255, 50, 14, 0}, {255, 110, 50, 0}, 1400},        /* vibes: 1 4 10, long */
    {{4096, 12288, 24576, 40550}, {255, 150, 60, 25}, {255, 140, 90, 60}, 120},  /* xylophone: 1 3 6 9.9, short */
    {{4096, 11288, 22135, 36590}, {255, 120, 70, 35}, {255, 200, 150, 110}, 900}, /* glockenspiel: a free bar */
    {{4096, 24289, 53248, 0}, {255, 60, 20, 0}, {255, 50, 25, 0}, 500},          /* kalimba: 1 5.93 13 */
    {{4096, 8192, 12288, 16466}, {255, 160, 90, 40}, {255, 180, 140, 110}, 450}, /* steel pan: 1 2 3 4.02 */
    {{2048, 4096, 4874, 8192}, {150, 255, 170, 200}, {255, 200, 170, 120}, 1800},/* bell: hum, prime, tierce, nominal */
    {{4096, 12288, 22528, 0}, {255, 40, 12, 0}, {255, 70, 30, 0}, 700},          /* celesta: 1 3 5.5 */
};

#define ML_NM 5                  /* modes a voice: the model's four, and the warble's beside the strongest */
typedef struct {
    uint32_t ph[ML_NM];
    int32_t a[ML_NM];            /* the modes' amplitudes (Q15 of a sine) */
    int32_t k[ML_NM];            /* their fall a block (Q16) */
    uint32_t r[ML_NM];           /* their ratios to the note (Q12; the warble's a little off its partner's) */
    int32_t att;                 /* the mallet's contact: 0 .. 32767 */
    int32_t atts;                /* its step a block */
    int16_t gl, gr;              /* the note's place in the stereo field (Q14) */
    uint8_t note, gate, live, rsv;
    uint32_t age;
} mvoice_t;
typedef struct {
    mvoice_t v[NVOICE];
    int32_t nz, nenv, nlp, nk;   /* the strike noise: its state, envelope, low-pass, colour */
    uint32_t tph;                /* the motor's phase */
    int32_t tg;                  /* its gain at the last block's end (Q15) */
} mallet_part_t;

static mallet_part_t *mallet_of(int p);  /* synth.c: the part's engine memory */

static void mallet_reset(int p)
{
    mallet_part_t *mp = mallet_of(p);
    lp_memset(mp, 0, sizeof *mp);
    mp->nz = 0x6C078965;
    mp->tg = 32767;
}

static inline __attribute__((always_inline)) int32_t xe_exp2q8(int32_t q8)   /* 2^(q8 / 256), Q8 (to ~6 %) */
{
    int32_t i = q8 >> 8, f = q8 & 255, r = 256 + f;
    return i >= 0 ? r << (i > 12 ? 12 : i) : r >> (-i > 16 ? 16 : -i);
}

static void mallet_note(int p, int note, int vel, int on)
{
    mallet_part_t *mp = mallet_of(p);
    const int16_t *m = trk[p].p;
    const mmodel_t *md = &MMODEL[lp_clamp(m[ML_MODEL], 0, MM_COUNT - 1)];
    mvoice_t *v;
    int k, best = -1;
    int32_t amp, hard, h, hm, dec, kt, tone, reso, st, top = 0, topg = 0;
    note = lp_clamp(note, 0, 127);
    if (!on) {
        int32_t dk;
        if (!m[ML_DAMP])
            return;                              /* the pedal down: it rings on */
        dk = xe_halfk(lp_clamp(30 * xe_exp2q8((127 - m[ML_DAMP]) * 16) >> 8, 20, 30000));
        for (k = 0; k < NVOICE; k++) {
            v = &mp->v[k];
            if (v->live && v->gate && v->note == note) {
                int j;
                v->gate = 0;
                for (j = 0; j < ML_NM; j++)
                    if (v->k[j] > dk)
                        v->k[j] = dk;
            }
        }
        return;
    }
    for (k = 0; k < NVOICE && best < 0; k++)     /* the same note again: its voice, struck again */
        if (mp->v[k].live && mp->v[k].note == note)
            best = k;
    for (k = 0; k < NVOICE && best < 0; k++)
        if (!mp->v[k].live)
            best = k;
    if (best < 0) {                              /* steal: released longest ago, then the oldest */
        best = 0;
        for (k = 1; k < NVOICE; k++) {
            int ar = !mp->v[k].gate, br = !mp->v[best].gate;
            if ((ar && !br) || (ar == br && mp->v[k].age < mp->v[best].age))
                best = k;
        }
    }
    v = &mp->v[best];
    if (!v->live) {
        lp_memset(v, 0, sizeof *v);
        for (k = 0; k < ML_NM; k++)
            v->ph[k] = noise32(&mp->nz) >> 2;    /* (the modes not in step: a softer start) */
    }
    vel = lp_clamp(vel, 1, 127);
    amp = (16384 * vel_gain(vel, m[ML_VEL])) >> 15;   /* the modes share 1.0 at most (17 Dec: velocity in decibels) */
    hard = lp_clamp(m[ML_HARD] + (vel - 64) * m[ML_VEL] / 127, 0, 127);
    h = 8192 + hard * 297;                       /* 0.25 .. 1.4: each upper mode that much more of the last */
    dec = xe_exp2q8((m[ML_DECAY] - 64) * 8);     /* 0.25x .. 4x */
    kt = xe_exp2q8(-(note - 60) * m[ML_KTRK] * 21 / 127);   /* up to an octave shorter an octave up */
    tone = xe_exp2q8((m[ML_TONE] - 64) * 8);
    reso = m[ML_RESO];
    st = m[ML_STRETCH] - 64;
    hm = 32768;
    for (k = 0; k < 4; k++) {
        int32_t g, ms, a;
        uint32_t r = md->r[k];
        if (k)
            hm = (int32_t)(((int64_t)hm * h) >> 15);   /* (mode k: h^k) */
        if (!r) {
            v->a[k] = 0;
            v->r[k] = 0;
            continue;
        }
        if (r != 4096)                           /* STRETCH: the distance from the note x 0.5 .. 1.5 */
            r = (uint32_t)lp_clamp(4096 + (((int32_t)r - 4096) * (128 + st)) / 128, 512, 131071);
        g = md->g[k] * (k ? hm >> 7 : 256) >> 8;  /* (255 x Q8) */
        if (k == 0 || r == 4096)
            g = g * (128 + reso * 77 / 127) >> 7;  /* the tube: up to 1.6x */
        ms = (int32_t)md->ms * md->rel[k] / 255 * dec >> 8;
        ms = ms * kt >> 8;
        if (k && r != 4096)
            ms = lp_clamp(ms * tone >> 8, 5, md->ms * 3 / 2 * dec >> 8);
        if (k == 0 || r == 4096)
            ms = ms * (128 + reso * 192 / 127) >> 7;   /* and up to 2.5x as long */
        a = amp * g / 255;
        v->a[k] = v->a[k] > a ? v->a[k] : a;
        v->k[k] = xe_halfk(lp_clamp(ms, 5, 30000));
        v->r[k] = r;
        if (a > topg) {
            topg = a;
            top = k;
        }
    }
    {   /* the warble: beside the strongest mode, 0.2 % off (a beat of ~1 Hz at A4), up to 0.6 of it */
        int32_t a = v->a[top] * m[ML_WARBLE] / 212;
        v->r[4] = v->r[top] + (v->r[top] >> 9);
        v->k[4] = v->k[top];
        v->a[4] = v->a[4] > a ? v->a[4] : a;
    }
    v->atts = hard >= 100 ? 32767 : 6000 + hard * 230;   /* soft: ~4 ms to strike, hard: a block (0.7 ms) */
    {   /* the place: low notes left */
        int32_t pan = lp_clamp(64 + (note - 60) * m[ML_SPREAD] / 48, 0, 127);
        v->gl = (int16_t)(sine_i((uint32_t)(127 - pan) << 23) >> 2);   /* (a quarter sine: constant power; Q13) */
        v->gr = (int16_t)(sine_i((uint32_t)pan << 23) >> 2);
    }
    v->note = (uint8_t)note;
    v->gate = 1;
    v->live = 1;
    v->age = ++voice_clock;
    {   /* the strike's noise */
        int32_t n = m[ML_NOISE] * vel * 2;
        if (n > mp->nenv)
            mp->nenv = n;
        mp->nk = 4 + hard / 6;                   /* its low-pass (/32): brighter for harder */
    }
}

/* everything off (stop, a new preset ...): every note damped, at least to ~150 ms, even with the pedal down */
static void mallet_all_off(int p)
{
    mallet_part_t *mp = mallet_of(p);
    int32_t dk = xe_halfk(150);
    int k, j;
    for (k = 0; k < NVOICE; k++) {
        mvoice_t *v = &mp->v[k];
        if (v->gate)
            mallet_note(p, v->note, 0, 0);
        for (j = 0; j < ML_NM; j++)
            if (v->k[j] > dk)
                v->k[j] = dk;
    }
}

static int mallet_voices(int p)
{
    mallet_part_t *mp = mallet_of(p);
    int k, n = 0;
    for (k = 0; k < NVOICE; k++)
        n += mp->v[k].live;
    return n;
}

static void mallet_render(int p, int32_t *L, int32_t *R)
{
    mallet_part_t *mp = mallet_of(p);
    const int16_t *m = trk[p].p;
    const part_t *pt = &part[p];
    int32_t vb[LP_BLOCK], i, k, j;
    for (k = 0; k < NVOICE; k++) {
        mvoice_t *v = &mp->v[k];
        uint32_t base;
        int32_t any = 0, at0, at1, gl, gr;
        if (!v->live)
            continue;
        lp_memset(vb, 0, sizeof vb);
        base = xe_pinc(v->note * 16 + pt->bend16 + (m[ML_TUNE] - 24) * 16);
        for (j = 0; j < ML_NM; j++) {
            uint32_t inc, ph = v->ph[j];
            int32_t a0 = v->a[j], a1;
            if (a0 < 4 || !v->r[j]) {
                v->a[j] = 0;
                continue;
            }
            inc = (uint32_t)(((uint64_t)base * v->r[j]) >> 12);
            if ((uint64_t)base * v->r[j] >= ((uint64_t)1900000000u << 12)) {   /* above ~19.5 kHz: gone */
                v->a[j] = 0;
                continue;
            }
            a1 = (int32_t)(((int64_t)a0 * v->k[j]) >> 16);
            v->a[j] = a1;
            any = 1;
            for (i = 0; i < LP_BLOCK; i++) {
                vb[i] += (sine_i(ph) * (a0 + (((a1 - a0) * i) >> 5))) >> 15;
                ph += inc;
            }
            v->ph[j] = ph;
        }
        if (!any) {
            v->live = 0;
            continue;
        }
        at0 = v->att;
        at1 = at0 + v->atts > 32767 ? 32767 : at0 + v->atts;
        v->att = at1;
        gl = v->gl;
        gr = v->gr;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t s = vb[i];
            if (at0 < 32767)
                s = (int32_t)(((int64_t)s * (at0 + (((at1 - at0) * i) >> 5))) >> 15);
            L[i] += (s * gl) >> 12;              /* (x2 with the pan's -3 dB: about the keys' level) */
            R[i] += (s * gr) >> 12;
        }
    }
    if (mp->nenv) {                              /* the strike's noise, falling in ~3 ms */
        int32_t e = mp->nenv, lp = mp->nlp, kk = mp->nk;
        for (i = 0; i < LP_BLOCK && e; i++) {
            int32_t nn = (int32_t)noise32(&mp->nz) >> 17, s;
            lp += ((nn - lp) * kk) >> 5;
            s = (lp * e) >> 15;
            L[i] += s;
            R[i] += s;
            e -= (e >> 7) + 1;
            if (e < 0)
                e = 0;
        }
        mp->nenv = e;
        mp->nlp = e ? lp : 0;
    }
    if (m[ML_TREM]) {                            /* the motor: 1 .. 10 Hz */
        int32_t t0 = mp->tg, t1;
        mp->tph += (uint32_t)(97391 * 32) * (uint32_t)(10 + m[ML_TRATE] * 90 / 127) / 10u;
        t1 = 32767 - (((m[ML_TREM] * 200) * ((32768 + sine_i(mp->tph)) >> 1)) >> 15);
        mp->tg = t1;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t g = t0 + (((t1 - t0) * i) >> 5);
            L[i] = (int32_t)(((int64_t)L[i] * g) >> 15);
            R[i] = (int32_t)(((int64_t)R[i] * g) >> 15);
        }
    } else
        mp->tg = 32767;
}
