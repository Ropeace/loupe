/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: plucked strings (included by synth.c after mallet.inc; 9 Dec). Loupe's own code on the Karplus-Strong idea
 * (a delay line as long as the note's period, fed back through a gentle low-pass: a burst of noise in it rings as a
 * string does):
 *
 *   BRIGHT   the pluck: the noise in the string, dark (a thumb) to bright (a pick); velocity adds to it
 *   POS      where the string is plucked: near the bridge (thin, nasal) to the middle (round, hollow)
 *   DECAY    how long it rings; DAMP how fast its highs fade while it does; KTRK the high strings shorter
 *   REL      what letting go of the key does: 0 lets it ring (a harp), up to a finger on the string
 *   BODY     a guitar's body: two resonances (~110 and ~240 Hz) under the string
 *   BUZZ     a sitar's bridge: the string's swing limited on one side, a buzz in its tone
 *   PICK     the pick's own click at the start
 *   DRIVE    an amplifier, from clean through crunch to high gain (two stages), and its cabinet; TONE a low-pass after
 *   SPREAD   the notes across the stereo field; DETUNE each note a few cents off its neighbour (a chord shimmers)
 *   TUNE     the whole instrument in semitones (a bass an octave down)
 *
 * The part's memory is small for strings (192 samples a voice): a note longer than that runs its string at a half,
 * a third ... of the rate (up to an eighth: down to C1), read back between its samples. The render runs from flash
 * through a pointer and calls only inline helpers (as the organ's). */

static const ppage_t PAGES_PLUCK[2] = {
    {"STRING", {
        {"BRT", "BRIGHTNESS", PL_BRIGHT, 0, 127, PF_PCT, 0},
        {"POS", "PLUCK POSITION", PL_POS, 0, 127, PF_PCT, 0},
        {"DCAY", "DECAY", PL_DECAY, 0, 127, PF_BIP, 0},
        {"DAMP", "DAMPING", PL_DAMP, 0, 127, PF_PCT, 0},
        {"REL", "RELEASE DAMP", PL_REL, 0, 127, PF_PCT, 0},
        {"BODY", "BODY", PL_BODY, 0, 127, PF_PCT, 0},
        {"BUZZ", "BUZZ", PL_BUZZ, 0, 127, PF_PCT, 0},
        {"VEL", "VELOCITY", PL_VEL, 0, 127, PF_PCT, 0},
    }},
    {"MORE", {
        {"SPRD", "STEREO SPREAD", PL_SPREAD, 0, 127, PF_PCT, 0},
        {"DRV", "DRIVE", PL_DRIVE, 0, 127, PF_PCT, 0},
        {"TONE", "TONE", PL_TONE, 0, 127, PF_PCT, 0},
        {"DTN", "DETUNE", PL_DETUNE, 0, 127, PF_PCT, 0},
        {"KTRK", "KEY TRACK", PL_KTRK, 0, 127, PF_PCT, 0},
        {"PICK", "PICK NOISE", PL_PICK, 0, 127, PF_PCT, 0},
        {"TUNE", "TUNE", PL_TUNE, 0, 48, PF_ST, 0},
        {"VOL", "VOLUME", PL_VOL, 0, 127, PF_PCT, 0},
    }},
};

/*                              BRT POS DCAY DAMP REL BODY BUZZ VEL  SPRD DRV TONE DTN KTRK PICK TUNE VOL */
static const xpreset_t PLUCK_PRESETS[] = {
    {"NYLON GUITAR",  {48, 48, 70, 80, 88, 96, 0, 80,              40, 0, 84, 0, 40, 4, 24, 84}},
    {"STEEL GUITAR",  {100, 20, 86, 30, 88, 56, 0, 80,             50, 0, 124, 6, 40, 34, 24, 96}},
    {"ELECTRIC",      {88, 10, 82, 44, 92, 0, 0, 70,               30, 26, 110, 0, 30, 26, 24, 88}},
    {"CRUNCH",        {90, 16, 92, 40, 94, 0, 0, 60,               30, 64, 84, 0, 30, 24, 24, 40}},
    {"FINGER BASS",   {36, 50, 74, 92, 94, 20, 0, 70,              0, 12, 64, 0, 20, 4, 12, 88}},
    {"PICK BASS",     {112, 10, 64, 50, 96, 0, 0, 70,              0, 44, 112, 0, 20, 70, 12, 66}},
    {"HARP",          {40, 64, 104, 70, 0, 36, 0, 80,              100, 0, 100, 0, 50, 2, 24, 72}},
    {"KOTO",          {110, 8, 64, 40, 80, 40, 50, 80,             40, 0, 116, 0, 40, 40, 24, 98}},
    {"SITAR",         {110, 8, 104, 18, 70, 30, 120, 70,           20, 0, 120, 0, 30, 30, 24, 112}},
    {"BANJO",         {127, 6, 34, 24, 90, 76, 0, 80,              30, 0, 127, 0, 40, 56, 24, 108}},
    {"HARPSICHORD",   {127, 4, 72, 18, 108, 24, 0, 10,             60, 0, 127, 12, 40, 44, 24, 82}},
    {"PIZZICATO",     {32, 54, 24, 96, 92, 84, 0, 90,              70, 0, 84, 4, 40, 0, 24, 104}},
    {"MUTED",         {64, 22, 8, 96, 100, 30, 0, 70,              30, 30, 84, 0, 20, 20, 24, 116}},
    /* (10 Dec) high gain: one side, as an amplifier is miked */
    {"DISTORTION",    {104, 14, 92, 44, 112, 0, 0, 40,             0, 104, 116, 0, 30, 30, 24, 30}},
    {"LEAD",          {76, 34, 127, 30, 100, 0, 0, 50,             0, 124, 72, 0, 10, 12, 24, 30}},
    {"METAL",         {110, 10, 96, 44, 110, 0, 0, 40,             0, 127, 116, 0, 30, 36, 12, 30}},
    {"12-STRING",     {104, 18, 88, 30, 88, 50, 0, 80,             110, 0, 124, 110, 40, 30, 24, 90}},
    {"JAZZ GUITAR",   {54, 52, 80, 70, 94, 0, 0, 70,               20, 22, 56, 0, 30, 6, 24, 100}},
    {"DULCIMER",      {120, 14, 84, 20, 0, 40, 0, 90,              80, 0, 120, 90, 50, 24, 24, 90}},
    {"UKULELE",       {70, 40, 56, 60, 90, 80, 0, 80,              40, 0, 100, 0, 40, 10, 36, 100}},
};
#define PLUCK_NPRESET ((int)(sizeof PLUCK_PRESETS / sizeof PLUCK_PRESETS[0]))

#define PL_N 192                 /* a voice's string, samples (at its rate) */
typedef struct {
    int32_t lt, pk, is, hl, cl, cb, cp;   /* the amplifier's filters (pl_amp) */
} amp_t;
typedef struct {
    int16_t buf[PL_N];
    uint16_t w;                  /* the next sample written */
    uint8_t D, ph;               /* the string's rate: 44.1 kHz / D; the output samples since its last step */
    uint8_t note, gate, live, quiet;   /* quiet: blocks in a row near silence */
    int16_t last;                /* the loop filter's last input */
    int16_t ax, ay;              /* the fraction of a sample's delay (an allpass): its last input and output */
    int16_t y0, y1;              /* the string's last two outputs (read back between them when D > 1) */
    int16_t gl, gr;              /* the note's place in the stereo field (Q13) */
    int16_t det;                 /* DETUNE: its offset, 1/16 semitone x 1/8 */
    uint16_t b;                  /* the loop filter: the last input's share (Q8) */
    int32_t g, grel;             /* the loop's gain a pass (Q16), playing and let go */
    int32_t P;                   /* its period as struck (its string's samples, Q8) */
    uint32_t age;
} pvoice_t;
typedef struct {
    pvoice_t v[NVOICE];
    int32_t nz;
    int32_t pick, plp;           /* the pick's click: its envelope and low-pass */
    int32_t b1l, b1b, b2l, b2b;  /* the body's two resonances (low, band) */
    int32_t dcx[2], dcy[2];      /* the DC blockers (L, R) */
    int32_t tl[2];               /* TONE's low-pass */
    amp_t amp[2];                /* the amplifier and its cabinet */
} pluck_part_t;

static pluck_part_t *pluck_of(int p);    /* synth.c: the part's engine memory */

/* the amplifier (10 Dec): the lows thinned before the gain (a tight distortion, not a muddy one), a first stage
 * clipping a little unevenly (its even harmonics), a ~6 kHz smoothing, a second stage, then a cabinet: below
 * ~80 Hz out, a resonant low-pass at ~3.5 kHz, another at ~6 kHz. g: the drive (Q5), g2 the second stage's (Q5), mk
 * the level after (Q8). Each low-pass with a small coefficient settles at exactly its input. (Its aliasing, measured
 * on LEAD: -54 dB up to E5, -40 dB at E6) */
static inline __attribute__((always_inline)) int32_t pl_amp(amp_t *a, int32_t x, int32_t g, int32_t g2, int32_t mk)
{
    int32_t st, u, v;
    st = ((x - a->lt) * 1167) >> 15;                    /* ~250 Hz */
    a->lt = st ? a->lt + st : x;
    u = x - (a->lt * 3 >> 2);
    st = ((u - a->pk) * 120) >> 8;                      /* ~4.5 kHz: a pickup's and an input's roll-off */
    a->pk = st ? a->pk + st : u;
    u = (int32_t)(((int64_t)(a->pk >> 3) * g) >> 5);
    v = softclip(u + 6000) - softclip(6000);            /* (the bias: uneven) */
    a->is += ((v - a->is) * 147) >> 8;                  /* ~6 kHz */
    v = softclip((a->is * g2) >> 5);
    st = ((v - a->hl) * 374) >> 15;                     /* ~80 Hz, taken out */
    a->hl = st ? a->hl + st : v;
    v -= a->hl;
    a->cl += (16155 * a->cb) >> 15;                     /* the cabinet: ~3.5 kHz, Q ~1.3 (Chamberlin) */
    u = v - a->cl - ((25206 * a->cb) >> 15);
    a->cb += (16155 * u) >> 15;
    a->cp += ((a->cl - a->cp) * 147) >> 8;              /* ~6 kHz */
    return (int32_t)(((int64_t)a->cp * mk) >> 8);
}

static void pluck_reset(int p)
{
    pluck_part_t *pp = pluck_of(p);
    lp_memset(pp, 0, sizeof *pp);
    pp->nz = 0x1B873593;
}

/* the note's period in its string's samples (Q8), from its phase increment at 44.1 kHz */
static inline __attribute__((always_inline)) int32_t pl_period(uint32_t inc, int D)
{
    uint32_t q = (inc >> 8) * (uint32_t)D;
    return q ? (int32_t)(0xFFFFFFFFu / q) : PL_N << 8;
}

/* the loop's gain a pass for a half-life of h samples of a period of P (Q8): 2^-(P/h), to second order (Q16) */
static inline __attribute__((always_inline)) int32_t pl_gain(int32_t P, int32_t h)
{
    int32_t x = h > 0 ? (int32_t)(((uint32_t)P << 8) / (uint32_t)h) : 65536, a;   /* P/h, Q16 */
    if (x > 65536)
        x = 65536;
    a = (int32_t)(((int64_t)x * 45426) >> 16);                                    /* x ln 2 */
    a = 65536 - a + (int32_t)(((int64_t)a * a) >> 17);
    return a < 0 ? 0 : a > 65500 ? 65500 : a;
}

static void pluck_note(int p, int note, int vel, int on)
{
    pluck_part_t *pp = pluck_of(p);
    const int16_t *m = trk[p].p;
    pvoice_t *v;
    int k, best = -1, D, n, len, M;
    uint32_t inc;
    int32_t P, br, amp, lp, h, rel, kt;
    static const uint8_t DS[6] = {1, 2, 3, 4, 6, 8};
    note = lp_clamp(note, 0, 127);
    if (!on) {
        for (k = 0; k < NVOICE; k++) {
            v = &pp->v[k];
            if (v->live && v->gate && v->note == note) {
                v->gate = 0;
                if (v->grel < v->g)
                    v->g = v->grel;
            }
        }
        return;
    }
    for (k = 0; k < NVOICE && best < 0; k++)     /* the same note again: its string, plucked again */
        if (pp->v[k].live && pp->v[k].note == note)
            best = k;
    for (k = 0; k < NVOICE && best < 0; k++)
        if (!pp->v[k].live)
            best = k;
    if (best < 0) {                              /* steal: released longest ago, then the oldest */
        best = 0;
        for (k = 1; k < NVOICE; k++) {
            int ar = !pp->v[k].gate, bb = !pp->v[best].gate;
            if ((ar && !bb) || (ar == bb && pp->v[k].age < pp->v[best].age))
                best = k;
        }
    }
    v = &pp->v[best];
    vel = lp_clamp(vel, 1, 127);
    v->det = (int16_t)(((k = (int)(voice_clock & 3)) == 0 ? 0 : k == 1 ? 1 : k == 2 ? -1 : 2) * m[PL_DETUNE] / 8);
    inc = xe_pinc(note * 16 + (m[PL_TUNE] - 24) * 16 + v->det / 8);
    for (k = 0; k < 5 && pl_period(inc, DS[k]) > (PL_N - 6) << 8; k++)
        ;
    D = DS[k];
    P = pl_period(inc, D);
    if (P > (PL_N - 6) << 8)
        P = (PL_N - 6) << 8;
    lp_memset(v->buf, 0, sizeof v->buf);
    v->D = (uint8_t)D;
    v->P = P;
    v->ph = 0;
    v->last = v->y0 = v->y1 = v->ax = v->ay = 0;
    v->quiet = 0;
    /* the pluck: noise through a low-pass (BRIGHT and velocity), a comb for the position, into one period */
    br = lp_clamp(m[PL_BRIGHT] + (vel - 64) * m[PL_VEL] / 127, 0, 127);
    amp = (14000 * vel_gain(vel, m[PL_VEL] * 3 / 2)) >> 15;   /* (17 Dec: in decibels, vel_gain; half as much again,
                                                  * as a soft pluck's darker burst rings longer and makes up much of it) */
    len = (P >> 8) + 2;
    lp = 0;
    for (n = 0; n < len; n++) {
        int32_t x = (int32_t)noise32(&pp->nz) >> 17;   /* +-16384 */
        lp += ((x - lp) * (8 + br * 2)) >> 8;           /* (3 % .. 100 % a sample) */
        v->buf[n] = (int16_t)lp;
    }
    M = len * (6 + m[PL_POS] * 44 / 127) / 100;       /* 6 % (the bridge) .. 50 % (the middle) */
    if (M < 1)
        M = 1;
    for (n = len - 1; n >= M; n--)
        v->buf[n] = (int16_t)clamp(v->buf[n] - v->buf[n - M], -32767, 32767);
    {   /* to its loudness: the burst's mean level (not its peak: the loop soon takes the highs) at amp / 2.5 */
        uint32_t e = 0, r = 1;
        int32_t sc;
        for (n = 0; n < len; n++) {
            int32_t a = v->buf[n] < 0 ? -v->buf[n] : v->buf[n];
            e += (uint32_t)a;
        }
        r = e / (uint32_t)len + 1;
        sc = (int32_t)(((uint32_t)amp << 6) / (r * 5 / 2));   /* Q6 */
        for (n = 0; n < len; n++)
            v->buf[n] = (int16_t)clamp((v->buf[n] * sc) >> 6, -16383, 16383);
    }
    v->w = (uint16_t)len;
    /* the loop: DAMP sets the low-pass (the last input's share 0.08 .. 0.5), DECAY and KTRK the gain */
    v->b = (uint16_t)(20 + m[PL_DAMP] * 108 / 127);
    kt = xe_exp2q8(-(note - 60) * m[PL_KTRK] * 21 / 127);
    h = (int32_t)(1000 * xe_exp2q8((m[PL_DECAY] - 64) * 14) >> 8) * kt >> 8;  /* ms: ~0.09 .. 11 s at middle C */
    h = lp_clamp(h, 20, 20000) * 44 / D;               /* samples at its rate */
    v->g = pl_gain(P, h);
    rel = m[PL_REL] ? lp_clamp(400 * xe_exp2q8((64 - m[PL_REL]) * 12) >> 8, 15, 20000) * 44 / D : h;   /* ~50 ms .. 3 s */
    v->grel = pl_gain(P, rel);
    {   /* the place */
        int32_t pan = lp_clamp(64 + (note - 60) * m[PL_SPREAD] / 48, 0, 127);
        v->gl = (int16_t)(sine_i((uint32_t)(127 - pan) << 23) >> 2);
        v->gr = (int16_t)(sine_i((uint32_t)pan << 23) >> 2);
    }
    v->note = (uint8_t)note;
    v->gate = 1;
    v->live = 1;
    v->age = ++voice_clock;
    {   /* the pick's click */
        int32_t c = m[PL_PICK] * vel * 2;
        if (c > pp->pick)
            pp->pick = c;
    }
}

static void pluck_all_off(int p)
{
    pluck_part_t *pp = pluck_of(p);
    int k;
    for (k = 0; k < NVOICE; k++) {
        pvoice_t *v = &pp->v[k];
        int32_t g = v->D ? pl_gain(v->P, 4410 / v->D) : 0;   /* (everything off: halving in 0.1 s, ringing or not) */
        v->gate = 0;
        if (v->g > g)
            v->g = g;
        if (v->grel > g)
            v->grel = g;
    }
}

static int pluck_voices(int p)
{
    pluck_part_t *pp = pluck_of(p);
    int k, n = 0;
    for (k = 0; k < NVOICE; k++)
        n += pp->v[k].live;
    return n;
}

static void pluck_render(int p, int32_t *L, int32_t *R)
{
    static const uint16_t RCP[9] = {0, 256, 128, 85, 64, 51, 43, 37, 32};   /* 256 / D */
    pluck_part_t *pp = pluck_of(p);
    const int16_t *m = trk[p].p;
    const part_t *pt = &part[p];
    int32_t i, k, c, any = 0;
    int32_t buzz = m[PL_BUZZ] ? 16384 - m[PL_BUZZ] * 100 : 99999;
    int32_t *out[2] = {L, R};
    for (k = 0; k < NVOICE; k++) {                          /* the strings, each to its place (into L and R) */
        pvoice_t *v = &pp->v[k];
        int32_t P, d, dn, df, ac, g = v->g, b, last = v->last, y0 = v->y0, y1 = v->y1, pk = 0, rc, gl, gr;
        int32_t ax = v->ax, ay = v->ay;
        uint32_t w = v->w, ph = v->ph, D = v->D;
        if (!v->live)
            continue;
        P = pl_period(xe_pinc(v->note * 16 + pt->bend16 + (m[PL_TUNE] - 24) * 16 + v->det / 8), (int)D);
        b = v->b * clamp(P, 2560, 32768) >> 15;            /* (less of it for short strings: under 128 samples) */
        d = clamp(P - b, 384, (PL_N - 4) << 8);           /* (the filter's own delay: b/256 of a sample) */
        df = ((d - 26) & 255) + 26;                        /* the fraction, 0.1 .. 1.1 of a sample: an allpass */
        dn = (d - df) >> 8;
        ac = (256 - df) * 32768 / (256 + df);              /* its coefficient (Q15; negative past a sample) */
        rc = RCP[D];
        gl = v->gl;
        gr = v->gr;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t s, as;
            if (ph == 0) {                                 /* the string's step */
                int32_t at = (int32_t)w - dn, x, y;
                if (at < 0)
                    at += PL_N;
                x = v->buf[at];
                y = ac * (x - ay);                         /* (the allpass: the fraction, the highs kept; */
                y = ax + (y < 0 ? -(-y >> 15) : y >> 15);  /* rounded toward 0, not to stay ringing) */
                ax = x;
                ay = y;
                x = y;
                y = (x * (256 - b) + last * b) >> 8;
                last = x;
                y = y < 0 ? -((-y * g) >> 16) : (y * g) >> 16;   /* (toward 0: a string at rest is at 0) */
                if (y > buzz)                              /* the sitar's bridge */
                    y = buzz + ((y - buzz) >> 3);
                v->buf[w] = (int16_t)y;
                w = w + 1u == PL_N ? 0 : w + 1u;
                y0 = y1;
                y1 = y;
            }
            s = D == 1 ? y1 : y0 + (((y1 - y0) * (int32_t)(ph * rc)) >> 8);   /* (between the steps) */
            as = s < 0 ? -s : s;
            pk = as > pk ? as : pk;
            L[i] += (s * gl) >> 13;
            R[i] += (s * gr) >> 13;
            ph = ph + 1u == D ? 0 : ph + 1u;
        }
        v->w = (uint16_t)w;
        v->ph = (uint8_t)ph;
        v->last = (int16_t)last;
        v->ax = (int16_t)ax;
        v->ay = (int16_t)clamp(ay, -32767, 32767);
        v->y0 = (int16_t)y0;
        v->y1 = (int16_t)y1;
        if (!v->gate && pk < 64 && v->g > 32768)          /* (let go and nearly still: out in a few ms, not a */
            v->g = 32768;                                  /* tail the amplifier would make loud) */
        if (pk < (m[PL_DRIVE] > 40 ? 2 : 16)) {            /* a string at rest (-66 dB; driven, -84): it ends */
            if (++v->quiet > 4)
                v->live = 0;
        } else
            v->quiet = 0;
        any |= v->live;
    }
    if (pp->pick) {                                         /* the pick's click, ~1 ms */
        int32_t e = pp->pick, lp = pp->plp;
        for (i = 0; i < LP_BLOCK && e; i++) {
            int32_t nn = (int32_t)noise32(&pp->nz) >> 17, s;
            lp += (nn - lp) >> 1;
            s = (lp * e) >> 16;
            L[i] += s;
            R[i] += s;
            e -= (e >> 5) + 1;
            if (e < 0)
                e = 0;
        }
        pp->pick = e;
        pp->plp = e ? lp : 0;
    }
    if (m[PL_BODY]) {   /* the body: resonances at ~110 and ~240 Hz (Chamberlin, Q ~6) under the strings, centred;
                         * x16 inside (a small step would round to nothing: a filter stuck off 0) */
        int32_t l1 = pp->b1l, b1 = pp->b1b, l2 = pp->b2l, b2 = pp->b2b, gb = m[PL_BODY] * 40;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t x = (L[i] + R[i]) * 2, h1, h2, y;
            l1 += (int32_t)(((int64_t)513 * b1) >> 15);
            h1 = x - l1 - (int32_t)(((int64_t)5461 * b1) >> 15);
            b1 += (int32_t)(((int64_t)513 * h1) >> 15);
            l2 += (int32_t)(((int64_t)1119 * b2) >> 15);
            h2 = x - l2 - (int32_t)(((int64_t)5461 * b2) >> 15);
            b2 += (int32_t)(((int64_t)1119 * h2) >> 15);
            y = (int32_t)(((int64_t)(b1 + b2) * gb) >> 17);
            L[i] += y;
            R[i] += y;
        }
        if (!any && b1 > -512 && b1 < 512 && b2 > -512 && b2 < 512 && l1 > -512 && l1 < 512 && l2 > -512 && l2 < 512)
            l1 = b1 = l2 = b2 = 0;                          /* (settled: to exactly 0) */
        pp->b1l = l1;
        pp->b1b = b1;
        pp->b2l = l2;
        pp->b2b = b2;
    }
    for (c = 0; c < (m[PL_SPREAD] ? 2 : 1); c++) {   /* each side (one when they are the same): level, the DC
                                                    * blocker (settles at exactly 0), the amplifier, the tone */
        amp_t *a = &pp->amp[c];
        int32_t *o = out[c], x1 = pp->dcx[c], y = pp->dcy[c], drv = m[PL_DRIVE], tl = pp->tl[c];
        int32_t tk = 16 + m[PL_TONE] * 240 / 127;
        int32_t g = 32 * xe_exp2q8(drv * 15) >> 8;     /* 1x .. ~175x (Q5) */
        int32_t g2 = 32 + drv / 2;                      /* the second stage: 1x .. 3x (Q5) */
        int32_t mk = 410 + 1677722 / (g * g);          /* x8 at 1x (as loud as clean), x2 by 4x, x1.6 at full */
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t x = o[i] * 5, sv;                       /* (x5: about the keys' level) */
            y += (x - x1) * 16 - (y >> 10) - (y > 0);
            x1 = x;
            sv = y >> 4;
            if (drv)
                sv = pl_amp(a, sv, g, g2, mk);
            if (tk < 256) {
                int32_t st = ((sv - tl) * tk) >> 8;
                tl = st ? tl + st : sv;
                sv = tl;
            }
            o[i] = sv;
        }
        pp->dcx[c] = x1;
        pp->dcy[c] = y;
        pp->tl[c] = tl;
        if (!drv || (!any && !pp->pick && a->cl > -8 && a->cl < 8 && a->cb > -8 && a->cb < 8))
            lp_memset(a, 0, sizeof *a);                 /* (off, or settled: to exactly 0) */
    }
    if (!m[PL_SPREAD])
        for (i = 0; i < LP_BLOCK; i++)
            R[i] = L[i];
}
