/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the organ (included by synth.c after keys.inc; 9 Dec). A tonewheel organ's sound, Loupe's own code:
 *
 *   drawbars    eight knobs, 0..8 as on the real thing (3 dB a step): 16' 5 1/3' 8' 4' 2 2/3' 2' 1 3/5' 1' (the 1'
 *               bar also draws 1 1/3'). The bars make one cycle of the 16' pitch as a table (256 points), rebuilt
 *               when one moves; a voice reads it at its note's pitch. The top notes read a second and a third table
 *               with the highest bars folded down an octave, as the tonewheels run out (and nothing aliases)
 *   percussion  a 4' (2ND) or 2 2/3' (3RD) sine that decays, struck by the first key down with none held: a run of
 *               legato notes strikes it once, as on the real thing; its level and decay
 *   click       the key contacts: a short burst of noise when a key goes down (less on release), and a faster
 *               start to the note
 *   vibrato     the scanner: a delay swept at 6.9 Hz, V1-V3 (vibrato) or C1-C3 (the same mixed with the dry: chorus)
 *   drive       the speaker cabinet's amplifier: a soft clip
 *   rotary      the cabinet: a crossover at 800 Hz, the horn (a swept delay and its loudness, two microphones on
 *               either side) and the drum (its loudness), each spinning up and down at its own pace; SLOW or FAST,
 *               the mod wheel up for fast
 *
 * The render runs from flash (the RAM for the render is full): synth.c calls it through a pointer, and it calls only
 * inline helpers (tools/build_fw.py hot_sections). */

static const char *const N_OG_PERC[3] = {"OFF", "2ND", "3RD"};
static const char *const N_OG_VIB[7] = {"OFF", "V1", "V2", "V3", "C1", "C2", "C3"};
static const char *const N_OG_ROT[3] = {"OFF", "SLOW", "FAST"};

static const ppage_t PAGES_ORGAN[2] = {
    {"DRAWBARS", {
        {"16'", "16' DRAWBAR", OG_B16, 0, 8, PF_INT, 0},
        {"5.3'", "5 1/3' DRAWBAR", OG_B5, 0, 8, PF_INT, 0},
        {"8'", "8' DRAWBAR", OG_B8, 0, 8, PF_INT, 0},
        {"4'", "4' DRAWBAR", OG_B4, 0, 8, PF_INT, 0},
        {"2.6'", "2 2/3' DRAWBAR", OG_B2Q, 0, 8, PF_INT, 0},
        {"2'", "2' DRAWBAR", OG_B2, 0, 8, PF_INT, 0},
        {"1.6'", "1 3/5' DRAWBAR", OG_B1T, 0, 8, PF_INT, 0},
        {"1'", "1' + 1 1/3'", OG_B1, 0, 8, PF_INT, 0},
    }},
    {"ORGAN", {
        {"PERC", "PERCUSSION", OG_PERC, 0, 2, PF_ENUM, N_OG_PERC},
        {"PLVL", "PERC LEVEL", OG_PLVL, 0, 127, PF_PCT, 0},
        {"PDEC", "PERC DECAY", OG_PDEC, 0, 127, PF_PCT, 0},
        {"CLIK", "KEY CLICK", OG_CLICK, 0, 127, PF_PCT, 0},
        {"VIB", "VIBRATO", OG_VIB, 0, 6, PF_ENUM, N_OG_VIB},
        {"ROT", "ROTARY", OG_ROT, 0, 2, PF_ENUM, N_OG_ROT},
        {"DRV", "DRIVE", OG_DRIVE, 0, 127, PF_PCT, 0},
        {"VOL", "VOLUME", OG_VOL, 0, 127, PF_PCT, 0},
    }},
};

/*                         16' 5'  8'  4'  2.6 2'  1.6 1'  PERC PLVL PDEC CLIK VIB ROT DRV VOL */
static const xpreset_t ORGAN_PRESETS[] = {
    {"JAZZ",        {8, 8, 8, 0, 0, 0, 0, 0,                     2, 100, 24, 56, 6, 1, 16, 70}},
    {"GOSPEL",      {8, 8, 8, 8, 0, 0, 0, 6,                     0, 0, 40, 70, 6, 2, 44, 50}},
    {"ROCK",        {8, 8, 8, 6, 0, 0, 0, 0,                     0, 0, 40, 100, 3, 1, 120, 46}},
    {"FULL",        {8, 8, 8, 8, 8, 8, 8, 8,                     0, 0, 40, 40, 6, 2, 30, 46}},
    {"BALLAD",      {0, 0, 8, 8, 4, 0, 0, 0,                     0, 0, 40, 0, 5, 0, 0, 127}},
    {"SOUL",        {8, 0, 8, 8, 0, 0, 0, 0,                     1, 90, 90, 50, 3, 0, 24, 32}},
    {"CHURCH",      {8, 4, 8, 6, 4, 5, 3, 4,                     0, 0, 40, 0, 0, 0, 0, 86}},
    {"FLUTE",       {0, 0, 8, 0, 0, 0, 0, 0,                     0, 0, 40, 20, 2, 0, 0, 127}},
    {"BRIGHT",      {8, 0, 0, 0, 0, 0, 0, 8,                     2, 72, 20, 70, 6, 2, 24, 76}},
    {"PERCUSSIVE",  {0, 0, 8, 0, 0, 0, 0, 0,                     2, 127, 10, 100, 0, 0, 10, 74}},
    {"COMBO",       {0, 0, 8, 8, 8, 8, 8, 0,                     0, 0, 40, 0, 3, 0, 30, 32}},
};
#define ORGAN_NPRESET ((int)(sizeof ORGAN_PRESETS / sizeof ORGAN_PRESETS[0]))

#define OG_TL 256                /* a table: one cycle of the 16' pitch */
#define OG_VB 128                /* the scanner's line (2.9 ms) */
#define OG_HB 64                 /* the horn's line (1.45 ms) */
#define OG_HSLOW 80835           /* the rotors' speeds, phase a sample: horn 0.83 Hz / 6.75 Hz, drum 0.67 / 5.8 Hz */
#define OG_HFAST 657389
#define OG_DSLOW 65252
#define OG_DFAST 564868

typedef struct {
    int16_t tab[3][OG_TL];       /* the drawbars' cycle: all bars; the top bars folded an octave; folded twice */
    uint32_t ph[NVOICE], age[NVOICE];
    int32_t amp[NVOICE];         /* a key's contact: 0 .. 32767, a ramp of a block or a few */
    uint8_t note[NVOICE], gate[NVOICE], live[NVOICE], rsv[NVOICE];
    uint8_t bars[8], ok, rsv2[3];/* the bars the tables were made with */
    int32_t perc;                /* the percussion's envelope (Q15) */
    int32_t click, nz, clp;      /* the click: its envelope (Q15), the noise, its low-pass */
    uint32_t vph, hph, dph;      /* the scanner's, the horn's and the drum's phase */
    int32_t hspd, dspd;          /* the rotors' speeds now */
    int32_t xlo;                 /* the crossover's low-pass */
    int32_t vd, hc, dc;          /* at the last block's end: the scanner's delay (Q8), the horn's and the drum's angle
                                  * (their cosine, Q15) */
    int16_t vbuf[OG_VB], hbuf[OG_HB];
    uint16_t vw, hw;
} organ_part_t;

static organ_part_t *organ_of(int p);   /* synth.c: the part's engine memory */

static void organ_reset(int p)
{
    organ_part_t *o = organ_of(p);
    lp_memset(o, 0, sizeof *o);
    o->nz = 0x2545F491;
    o->hspd = OG_HSLOW;
    o->dspd = OG_DSLOW;
    o->vd = 48 << 8;
    o->hc = o->dc = 32767;
}

/* the tables from the bars (3 dB a step, 8 = 4096 a harmonic: a full organ's cycle peaks near 28000) */
static void organ_tables(organ_part_t *o, const int16_t *m)
{
    static const int16_t G[9] = {0, 2920, 4125, 5827, 8231, 11627, 16423, 23198, 32767};
    static const uint8_t H[9] = {1, 3, 2, 4, 6, 8, 10, 12, 16};    /* 16' 5 1/3' 8' 4' 2 2/3' 2' 1 3/5' 1 1/3' 1' */
    int k, t, i, j;
    for (k = 0; k < 8 && o->ok && o->bars[k] == m[k]; k++)
        ;
    if (k == 8 && o->ok)
        return;
    for (k = 0; k < 8; k++)
        o->bars[k] = (uint8_t)clamp(m[k], 0, 8);
    for (t = 0; t < 3; t++) {
        int32_t g[9];
        uint32_t h[9];
        int n = 0, lim = 16 >> t;
        for (j = 0; j < 9; j++) {
            uint32_t hh = H[j];
            int32_t gg = G[o->bars[j < 8 ? j : 7]];
            while ((int)hh > lim && !(hh & 1u))   /* the top tonewheels: an octave down */
                hh >>= 1;
            if (!gg || (int)hh > lim)
                continue;
            g[n] = gg;
            h[n++] = hh * 4u;
        }
        for (i = 0; i < OG_TL; i++) {
            int32_t acc = 0;
            for (j = 0; j < n; j++)
                acc += (SINE[((uint32_t)i * h[j]) & 1023u] * g[j]) >> 18;
            o->tab[t][i] = (int16_t)clamp(acc, -32767, 32767);
        }
    }
    o->ok = 1;
}

static void organ_note(int p, int note, int vel, int on)
{
    organ_part_t *o = organ_of(p);
    int32_t ck = trk[p].p[OG_CLICK] * 258;
    int k, best = -1, held = 0;
    (void)vel;                                   /* (an organ's keys know no velocity) */
    note = lp_clamp(note, 0, 127);
    if (!on) {
        for (k = 0; k < NVOICE; k++)
            if (o->live[k] && o->gate[k] && o->note[k] == note) {
                o->gate[k] = 0;
                if (o->click < ck / 3)
                    o->click = ck / 3;
            }
        return;
    }
    for (k = 0; k < NVOICE; k++)
        held |= o->live[k] && o->gate[k];
    for (k = 0; k < NVOICE && best < 0; k++)     /* the same note again: its voice */
        if (o->live[k] && o->note[k] == note)
            best = k;
    for (k = 0; k < NVOICE && best < 0; k++)
        if (!o->live[k])
            best = k;
    if (best < 0) {                              /* steal: released longest ago, then the oldest */
        best = 0;
        for (k = 1; k < NVOICE; k++) {
            int ar = !o->gate[k], br = !o->gate[best];
            if ((ar && !br) || (ar == br && o->age[k] < o->age[best]))
                best = k;
        }
    }
    k = best;
    if (!o->live[k]) {                           /* the wheels turn all the time: a key catches one anywhere */
        o->ph[k] = noise32(&o->nz);
        o->amp[k] = 0;
    }
    if (!held)
        o->perc = 32767;                         /* struck by the first key down (single trigger) */
    o->note[k] = (uint8_t)note;
    o->gate[k] = 1;
    o->live[k] = 1;
    o->age[k] = ++voice_clock;
    if (o->click < ck)
        o->click = ck;
}

static void organ_all_off(int p)
{
    organ_part_t *o = organ_of(p);
    int k;
    for (k = 0; k < NVOICE; k++)
        o->gate[k] = 0;
}

static int organ_voices(int p)
{
    organ_part_t *o = organ_of(p);
    int k, n = 0;
    for (k = 0; k < NVOICE; k++)
        n += o->live[k];
    return n;
}

/* a tap between two samples of a line (d: samples, Q8) */
static inline __attribute__((always_inline)) int32_t og_tap(const int16_t *b, uint32_t mask, uint32_t w, int32_t d)
{
    uint32_t at = (w - (uint32_t)(d >> 8)) & mask;
    int32_t a = b[at], c = b[(at - 1u) & mask];
    return a + (((c - a) * (d & 255)) >> 8);
}

static void organ_render(int p, int32_t *L, int32_t *R)
{
    static const uint8_t VDEPTH[4] = {0, 12, 20, 32};         /* the scanner's sweep, samples either side */
    organ_part_t *o = organ_of(p);
    const int16_t *m = trk[p].p;
    const part_t *pt = &part[p];
    int32_t mono[LP_BLOCK], i, k;
    int32_t pon = m[OG_PERC] > 0, pmul = m[OG_PERC] == 1 ? 4 : 6, p0 = o->perc, p1, pg;
    int32_t att = m[OG_CLICK] >= 64 ? 32767 : 12000, rel = 5000;
    organ_tables(o, m);
    lp_memset(mono, 0, sizeof mono);
    /* the percussion: 30 ms .. 600 ms to half; its level up to ~1.5 bars at 8 */
    p1 = (int32_t)(((int64_t)p0 * xe_halfk(30 + m[OG_PDEC] * 570 / 127)) >> 16);
    o->perc = p1;
    pg = m[OG_PLVL] * 48;                        /* Q15 of a sine at 32767: up to ~6100 */
    p0 = (p0 * pg) >> 15;
    p1 = (p1 * pg) >> 15;
    for (k = 0; k < NVOICE; k++) {
        const int16_t *T;
        uint32_t ph, inc;
        int32_t a0, a1, n;
        if (!o->live[k])
            continue;
        a0 = o->amp[k];
        a1 = o->gate[k] ? (a0 + att > 32767 ? 32767 : a0 + att) : (a0 - rel < 0 ? 0 : a0 - rel);
        o->amp[k] = a1;
        if (!a0 && !a1) {
            o->live[k] = 0;
            continue;
        }
        n = o->note[k];
        T = o->tab[n < 99 ? 0 : n < 111 ? 1 : 2];
        inc = xe_pinc(n * 16 + pt->bend16 - 192);   /* 16': an octave under the key */
        ph = o->ph[k];
        for (i = 0; i < LP_BLOCK; i++) {
            uint32_t ix = ph >> 24;
            int32_t s0 = T[ix], s = s0 + (((T[(ix + 1u) & (OG_TL - 1)] - s0) * (int32_t)((ph >> 10) & 0x3FFFu)) >> 14);
            if (pon)
                s += (sine_i(ph * (uint32_t)pmul) * (p0 + (((p1 - p0) * i) >> 5))) >> 15;
            mono[i] += (s * (a0 + (((a1 - a0) * i) >> 5))) >> 14;   /* (x2: about the keys' level) */
            ph += inc;
        }
        o->ph[k] = ph;
        if (!o->gate[k] && !a1)
            o->live[k] = 0;
    }
    if (o->click) {                              /* the click: noise, a little dulled, falling in ~1.5 ms */
        int32_t c = o->click, lp = o->clp;
        for (i = 0; i < LP_BLOCK && c; i++) {
            int32_t nn = (int32_t)noise32(&o->nz) >> 17;
            lp += (nn - lp) >> 1;
            mono[i] += (lp * c) >> 15;
            c -= (c >> 6) + 1;
            if (c < 0)
                c = 0;
        }
        o->click = c;
        o->clp = c ? lp : 0;
    }
    {   /* the scanner: always fed, read when on */
        int32_t v = m[OG_VIB], d0 = o->vd, d1;
        uint32_t w = o->vw;
        o->vph += 21503933u;                    /* 6.9 Hz */
        d1 = (48 << 8) + ((VDEPTH[v > 3 ? v - 3 : v] * sine_i(o->vph)) >> 7);
        o->vd = d1;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t x = mono[i];
            o->vbuf[w] = (int16_t)clamp(x >> 4, -32768, 32767);
            if (v) {
                int32_t y = og_tap(o->vbuf, OG_VB - 1u, w, d0 + (((d1 - d0) * i) >> 5)) * 16;
                mono[i] = v > 3 ? (x + y) >> 1 : y;
            }
            w = (w + 1u) & (OG_VB - 1u);
        }
        o->vw = (uint16_t)w;
    }
    if (m[OG_DRIVE]) {                           /* the amplifier: 1x .. 16x into a soft clip */
        int32_t g = 32 + m[OG_DRIVE] * 480 / 127, mk = 1966080 / (g + 88);   /* (x1 at 1x; 3.2x small, 0.8 at 16x) */
        for (i = 0; i < LP_BLOCK; i++)
            mono[i] = (softclip(((mono[i] >> 3) * g) >> 5) * mk) >> 11;
    }
    if (!m[OG_ROT]) {
        for (i = 0; i < LP_BLOCK; i++) {
            L[i] += mono[i];
            R[i] += mono[i];
        }
        return;
    }
    {   /* the rotary speaker */
        int32_t fast = m[OG_ROT] == 2 || pt->mod >= 64;
        int32_t th = fast ? OG_HFAST : OG_HSLOW, td = fast ? OG_DFAST : OG_DSLOW;
        int32_t hc0 = o->hc, dc0 = o->dc, hc1, dc1, lo = o->xlo;
        uint32_t w = o->hw;
        o->hspd += (int32_t)(((int64_t)(th - o->hspd) * (th > o->hspd ? 106 : 53)) >> 16);   /* 0.45 s up, 0.9 down */
        o->dspd += (int32_t)(((int64_t)(td - o->dspd) * (td > o->dspd ? 19 : 12)) >> 16);    /* 2.5 s up, 4 down */
        o->hph += (uint32_t)o->hspd * LP_BLOCK;
        o->dph += (uint32_t)o->dspd * LP_BLOCK;
        hc1 = sine_i(o->hph + 0x40000000u);
        dc1 = sine_i(o->dph + 0x40000000u);
        o->hc = hc1;
        o->dc = dc1;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t x = mono[i], d = x - lo, st = (d * 7) >> 6;      /* (crossover: ~0.108, 800 Hz) */
            int32_t hc = hc0 + (((hc1 - hc0) * i) >> 5), dc = dc0 + (((dc1 - dc0) * i) >> 5), hi, hl, hr;
            lo = st ? lo + st : x;                                   /* (settles at exactly the input) */
            hi = x - lo;
            o->hbuf[w] = (int16_t)clamp(hi >> 4, -32768, 32767);
            hl = og_tap(o->hbuf, OG_HB - 1u, w, (24 << 8) - ((19 * hc) >> 7)) * 16;   /* the horn: 19 samples either way */
            hr = og_tap(o->hbuf, OG_HB - 1u, w, (24 << 8) + ((19 * hc) >> 7)) * 16;
            L[i] += (int32_t)(((int64_t)hl * (21300 + ((hc * 11468) >> 15))) >> 15)    /* 0.3 .. 1.0 */
                  + (int32_t)(((int64_t)lo * (24576 + ((dc * 8192) >> 15))) >> 15);    /* 0.5 .. 1.0 */
            R[i] += (int32_t)(((int64_t)hr * (21300 - ((hc * 11468) >> 15))) >> 15)
                  + (int32_t)(((int64_t)lo * (24576 - ((dc * 8192) >> 15))) >> 15);
            w = (w + 1u) & (OG_HB - 1u);
        }
        o->hw = (uint16_t)w;
        o->xlo = lo;
    }
}
