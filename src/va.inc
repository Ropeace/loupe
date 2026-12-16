/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the VA synth (included by synth.c after dsp.c, the parts and the time helpers).
 *
 * (16 Dec) Modelled on an early-80s 8-voice analog polysynth (the Jupiter-8's architecture and character):
 * per voice two oscillators (saw, square with pulse width, triangle, sine; OSC 2 also noise), OSC 2 tuned in
 * semitones and detuned in cents, hard sync of OSC 2 to OSC 1, cross-mod (OSC 2 bends OSC 1's pitch: metallic,
 * bell-like), drive, a filter with resonance and its own ADSR, the amp ADSR, and drift: each voice a little apart
 * in tuning and cutoff, its pitch wandering slowly, as the analog voices of such a synth do. The 24 dB low-pass is a
 * 4-pole ladder (four one-pole stages, the output fed back to the input through its saturation, solved without a
 * delay): its resonance thins the bass and at the top it sings by itself, as that synth's OTA filter does. 12 dB
 * low-pass, band-pass and high-pass: the SVF. Per part: an LFO (sine, triangle, saw, square, sample and hold), or
 * the filter envelope (ENV: a pitch envelope, a sync sweep on OSC 2, envelope PWM), to pitch, OSC 2's pitch, the
 * filter, the pulse width or the amp; unison (2 to 4 voices a note, detuned and spread across the stereo field);
 * poly, mono or legato, with glide.
 *
 * Built on Felucca-Engines' DSP (MIT, third_party/felucca-engines): the band-limited oscillators (polyBLEP), the
 * state-variable filter (A. Simper's trapezoidal SVF; band-pass and high-pass as ANALOG taps them), the soft clip
 * and the tables. Hard sync: OSC 2 restarts where OSC 1 wraps, its step rounded with a polyBLEP of that step's
 * height (half on the sample before, half on the one after) for any OSC 2 wave. The ladder: the trapezoidal
 * one-pole (V. Zavalishin's TPT) four times, the feedback solved for the linear filter, the tanh on the input.
 *
 * Every parameter is 0..127 (the looper records them in a byte): VA_TUNE 0..48 (VA_TUNE0 = 0 semitones), the
 * enums from 0. */

static const char *const N_VWAVE[VW_COUNT] = {"SAW", "SQR", "TRI", "SIN", "NOISE"};
static const char *const N_VFTYPE[VF_COUNT] = {"LP12", "LP24", "BP", "HP"};
static const char *const N_VLSHAPE[VL_COUNT] = {"SINE", "TRI", "SAW", "SQUARE", "S&H", "ENV"};
static const char *const N_VLDEST[VD_COUNT] = {"PITCH", "OSC 2", "FILTER", "PW", "AMP"};
static const char *const N_VUNI[4] = {"OFF", "2X", "3X", "4X"};
static const char *const N_VMODE[VM_COUNT] = {"POLY", "MONO", "LEGATO"};
static const char *const N_ONOFF[2] = {"OFF", "ON"};

/* the four pages, as the spec has them: the knobs left to right */
static const ppage_t PAGES_VA[4] = {
    {"MAIN", {
        {"CUT", "CUTOFF", VA_CUT, 0, 127, PF_CUT, 0},
        {"RES", "RESONANCE", VA_RES, 0, 127, PF_PCT, 0},
        {"ENV", "FILTER ENV", VA_FENV, 0, 127, PF_BIP, 0},
        {"DRV", "DRIVE", VA_DRIVE, 0, 127, PF_PCT, 0},
        {"ATK", "ATTACK", VA_ATK, 0, 127, PF_TIME, 0},
        {"DEC", "DECAY", VA_DEC, 0, 127, PF_TIME, 0},
        {"SUS", "SUSTAIN", VA_SUS, 0, 127, PF_PCT, 0},
        {"REL", "RELEASE", VA_REL, 0, 127, PF_TIME, 0},
    }},
    {"OSC", {
        {"OSC1", "OSC 1 WAVE", VA_W1, 0, VW_SIN, PF_ENUM, N_VWAVE},
        {"OSC2", "OSC 2 WAVE", VA_W2, 0, VW_COUNT - 1, PF_ENUM, N_VWAVE},
        {"TUNE", "OSC 2 TUNE", VA_TUNE, 0, 2 * VA_TUNE0, PF_ST, 0},
        {"DTN", "DETUNE", VA_DETUNE, 0, 127, PF_CENT, 0},
        {"MIX", "OSC 2 LEVEL", VA_MIX, 0, 127, PF_PCT, 0},
        {"PW", "PULSE WIDTH", VA_PW, 0, 127, PF_PCT, 0},
        {"XMOD", "CROSS MOD", VA_XMOD, 0, 127, PF_PCT, 0},
        {"SYNC", "HARD SYNC", VA_SYNC, 0, 1, PF_ENUM, N_ONOFF},
    }},
    {"FILTER", {
        {"TYPE", "FILTER TYPE", VA_FTYPE, 0, VF_COUNT - 1, PF_ENUM, N_VFTYPE},
        {"KEY", "KEY TRACK", VA_KTRK, 0, 127, PF_PCT, 0},
        {"VEL", "VELOCITY", VA_VELF, 0, 127, PF_PCT, 0},
        {"GLID", "GLIDE", VA_GLIDE, 0, 127, PF_TIME, 0},
        {"F.A", "FILTER ATTACK", VA_FA, 0, 127, PF_TIME, 0},
        {"F.D", "FILTER DECAY", VA_FD, 0, 127, PF_TIME, 0},
        {"F.S", "FILTER SUSTAIN", VA_FS, 0, 127, PF_PCT, 0},
        {"F.R", "FILTER RELEASE", VA_FR, 0, 127, PF_TIME, 0},
    }},
    {"LFO", {
        {"RATE", "LFO RATE", VA_LRATE, 0, 127, PF_HZ, 0},
        {"DPTH", "LFO DEPTH", VA_LDEPTH, 0, 127, PF_PCT, 0},
        {"SHPE", "LFO SHAPE", VA_LSHAPE, 0, VL_COUNT - 1, PF_ENUM, N_VLSHAPE},
        {"DEST", "LFO TARGET", VA_LDEST, 0, VD_COUNT - 1, PF_ENUM, N_VLDEST},
        {"UNI", "UNISON", VA_UNISON, 0, 3, PF_ENUM, N_VUNI},
        {"SPRD", "SPREAD", VA_SPREAD, 0, 127, PF_PCT, 0},
        {"MODE", "VOICE MODE", VA_MODE, 0, VM_COUNT - 1, PF_ENUM, N_VMODE},
        {"VOL", "VOLUME", VA_VOL, 0, 127, PF_PCT, 0},
    }},
};

/* ---------------------------------------------------------------- presets --- */
/* the values in page order (= the ids): MAIN, OSC, FILTER, LFO */
typedef struct {
    const char *name;
    uint8_t v[VA_COUNT];
} va_preset_t;

static const va_preset_t VA_PRESETS[] = {
    /*            CUT RES ENV DRV ATK DEC SUS REL   OSC1 OSC2 TUNE DTN MIX  PW XMOD SYNC
     *            TYPE KEY VEL GLID F.A F.D F.S F.R  RATE DPTH SHPE DEST UNI SPRD MODE VOL */
    {"FAT BASS", { 42,  30, 84, 25,  0, 45, 100, 14,   0,  1, 12,  8, 55,  0,  0, 0,
                    1,  50, 45,  0,  0, 42, 15, 20,  93,  0, 0, 0, 0,  0, 1, 100}},
    {"SUB BASS", { 64,   0, 64, 20,  2, 50, 115, 14,   3,  2, 24,  0, 30,  0,  0, 0,
                    0,  30, 20,  0,  0, 50, 100, 20, 93,  0, 0, 0, 0,  0, 1,  80}},
    {"ACID",     { 36, 108, 100, 45, 0, 40,  80, 12,   0,  0, 24,  0,  0,  0,  0, 0,
                    1,  40, 70, 22,  0, 36,  0, 14,  93,  0, 0, 0, 0,  0, 2,  78}},
    {"PLUCK BASS", { 38, 45, 100, 15, 0, 52,  0, 22,   1,  0, 24,  6, 45, 25,  0, 0,
                    1,  64, 60,  0,  0, 34,  0, 22,  93,  0, 0, 0, 0,  0, 1, 120}},
    {"WOBBLE",   { 40,  75, 64, 55,  0, 60, 120, 18,   0,  1, 12, 10, 50,  0,  0, 0,
                    1,  30,  0, 10,  0, 60, 100, 20, 73, 75, 0, 2, 0,  0, 1,  80}},
    {"SAW LEAD", { 82,  28, 76, 20,  2, 60, 110, 30,   0,  0, 24, 22, 64,  0,  0, 0,
                    0,  64, 30, 28,  0, 55, 70, 30,  93,  0, 0, 0, 1, 45, 2,  85}},
    {"SYNC LEAD", { 96, 20, 70, 30,  0, 60, 105, 28,   0,  0, 36,  0, 105, 0,  0, 1,
                    0,  64, 20, 20,  0, 50, 80, 28,  40, 80, 1, 1, 0,  0, 2,  72}},
    {"HYPER LEAD", { 100, 10, 64, 10, 4, 70, 115, 45,  0,  0, 36, 14, 45,  0,  0, 0,
                    0,  40, 20, 15,  0, 60, 100, 40, 93,  0, 0, 0, 3, 90, 2,  76}},
    {"SOFT PAD", { 62,  12, 72,  0, 75, 90, 110, 70,   0,  0, 24, 16, 64,  0,  4, 0,
                    0,  40, 10,  0, 85, 90, 100, 90, 36, 20, 1, 2, 1, 60, 0,  90}},
    {"WARM PAD", { 70,  10, 64,  0, 70, 80, 115, 64,   1,  1, 24, 10, 60, 30,  0, 0,
                    0,  40, 15,  0, 70, 80, 110, 85, 45, 70, 1, 3, 0,  0, 0,  85}},
    {"STRINGS",  { 84,   5, 66,  0, 60, 80, 118, 60,   0,  0, 24, 24, 64,  0,  0, 0,
                    0,  50, 15,  0, 60, 80, 115, 80, 92, 10, 0, 0, 1, 70, 0, 100}},
    {"SOFT KEYS", { 88,  5, 76,  0,  1, 80,  35, 52,   3,  2, 36,  6, 30,  0,  0, 0,
                    0,  64, 50,  0,  0, 65, 40, 50,  80,  0, 0, 4, 0,  0, 0,  80}},
    {"PLUCK",    { 48,  30, 106, 0,  0, 70,   0, 45,   0,  1, 24,  8, 50, 12,  0, 0,
                    0,  64, 55,  0,  0, 44,  0, 40,  93,  0, 0, 0, 0,  0, 0, 110}},
    {"GLASS",    { 110,  0, 64,  0,  0, 90,   0, 60,   3,  3, 48, 28, 40,  0,  0, 0,
                    0,  30, 20,  0,  0, 80,  0, 80,  70,  0, 0, 0, 1, 50, 0,  75}},
    {"BRASS",    { 46,  15, 96, 10, 22, 70,  95, 35,   0,  0, 24, 12, 64,  0,  0, 0,
                    1,  64, 40,  0, 26, 62, 55, 35,  92,  8, 0, 0, 1, 35, 0,  85}},
    {"CHORD STAB", { 66, 35, 90, 15,  0, 48,  0, 28,   0,  0, 31,  8, 55,  0,  0, 0,
                    0,  50, 40,  0,  0, 40,  0, 28,  93,  0, 0, 0, 0,  0, 0, 100}},
    /* INIT (5 Dec): one plain saw, the filter open, an organ's envelope; nothing moving. Last in the table, so the
     * sessions' preset numbers keep their sounds; the PATCH page lists it first (synth_init_preset) */
    {"INIT",     { 127,  0, 64,  0,  0, 64, 127, 20,   0,  0, 24,  0,  0,  0,  0, 0,
                    1,   0,  0,  0,  0, 64, 127, 20,  93,  0, 0, 0, 0,  0, 0, 100}},
    /* (16 Dec) the new engine's own, after INIT (the sessions' preset numbers keep their names): what an early-80s
     * analog poly is known for. ENV in the LFO's SHAPE: the filter envelope moves the target instead */
    {"SYNC SWEEP", { 100, 10, 64, 20, 0, 70, 110, 30,  0,  0, 24,  0, 127,  0,  0, 1,
                    1,  60, 30, 20,  0, 55, 20, 30,  93, 110, 5, 1, 0,  0, 2,  80}},
    {"XMOD BELL", { 110,  0, 70,  0,  0, 72,   0, 60,   3,  3, 39,  0,  0,  0, 65, 0,
                    0,  64, 40,  0,  0, 60,  0, 50,  93,  0, 0, 0, 0,  0, 0,  63}},
    {"XMOD BASS", { 48,  35, 90, 30,  0, 50,  90, 14,   0,  1, 12,  0, 30,  0, 40, 0,
                    1,  40, 50,  0,  0, 40, 20, 18,  93,  0, 0, 0, 0,  0, 1, 105}},
    {"PWM STRINGS", { 80, 8, 66,  0, 55, 80, 118, 60,   1,  1, 24, 30, 64, 30,  0, 0,
                    0,  50, 20,  0, 50, 80, 110, 70, 60, 70, 0, 3, 1, 50, 0,  85}},
    {"RESO SWEEP", { 30, 112, 110, 15, 10, 90, 110, 50, 0,  0, 24, 40, 64,  0,  0, 0,
                    1,  80, 30,  0, 70, 90, 40, 60,  40, 25, 1, 2, 0,  0, 0,  66}},
    {"NOISE WIND", { 60, 105, 64,  0, 70, 90, 120, 80,  3,  4, 24,  0, 127, 0,  0, 0,
                    1, 100,  0,  0,  0, 64, 127, 20, 30, 90, 0, 2, 0,  0, 0,  90}},
    {"POLY SYNTH", { 50,  25, 96, 10,  0, 70,  60, 40,   0,  1, 36, 20, 45, 20,  0, 0,
                    1,  64, 60,  0,  0, 55, 40, 40,  93,  0, 0, 0, 1, 40, 0, 122}},
    {"PITCH PING", { 90,  30, 80, 20,  0, 45,   0, 30,   3,  2, 24,  0, 30,  0,  0, 0,
                    1,  64, 40,  0,  0, 30,  0, 20,  93, 100, 5, 0, 0,  0, 0, 110}},
};
enum { VA_NPRESET = (int)(sizeof VA_PRESETS / sizeof VA_PRESETS[0]) };
enum { VP_INIT = 16 };                         /* (16 Dec: no longer the last; the PATCH page lists it first) */
enum { VP_FAT_BASS = 0, VP_WOBBLE = 4 /* (the basses: 0 to here) */, VP_SAW_LEAD = 5, VP_SOFT_PAD = 8, VP_STRINGS = 10, VP_SOFT_KEYS = 11, VP_PLUCK = 12 };

/* ------------------------------------------------------------------ state --- */
typedef struct {
    uint8_t note, vel, gate, active;
    uint8_t stage, fstage;       /* the amp and the filter envelope: 0 off, 1 attack, 2 decay / sustain, 3 release */
    uint8_t uni, nuni;           /* the voice's place in its unison group, the group's size */
    uint8_t skip;                /* sync just restarted OSC 2: its own edge at 0 is not there this sample */
    int32_t env, fenv;           /* Q24 */
    int32_t pitch, pcur;         /* the note, and where the glide is: 1/16 semitone << 8 */
    uint32_t ph1, ph2;
    int32_t ic1, ic2, ic3, ic4;  /* the filter's state (the SVF: ic1, ic2; the ladder: its four stages) */
    int32_t nst, pend;           /* the noise; the second half of a sync step, for the next sample */
    int32_t amp;                 /* the amplitude at the end of the last block, Q15 */
    int32_t wv;                  /* (16 Dec) the drift's slow wander, 1/32768 cent x ~2.4 (cents_inc's fine x 2^14) */
    uint32_t age;
} va_voice_t;

typedef struct {
    va_voice_t v[NVOICE];
    uint32_t lph;                /* the LFO's phase, its value this block (Q15), the held S&H value */
    int32_t lfo, sh, seed;
    int32_t last;                /* the last note played (where a poly glide starts), 1/16 semitone << 8; -1 none */
    int32_t dcx[2], dcy[2];      /* the DC blocker (a synced saw leans to one side), left and right */
    uint8_t held[12], nheld;     /* mono: the keys held, the latest last */
} va_part_t;

static va_part_t *va_of(int p);    /* synth.c: the part's engine memory */

/* unison: where each voice of a group sits (Q12, -1 .. 1: detune and pan), and the group's gain (1 / sqrt n) */
static const int16_t UPOS[4][4] = {{0}, {-4096, 4096}, {-4096, 0, 4096}, {-4096, -1365, 1365, 4096}};
static const int16_t UGAIN[4] = {32767, 23170, 18919, 16384};

static void va_reset(int p)
{
    lp_memset(&(*va_of(p)), 0, sizeof (*va_of(p)));
    (*va_of(p)).last = -1;
    (*va_of(p)).seed = (int32_t)(0x2545F491u + (uint32_t)p * 0x9E3779B9u);
}

static int va_unison(int p) { return 1 + lp_clamp(trk[p].p[VA_UNISON], 0, 3); }

/* ------------------------------------------------------------------ notes --- */
/* start (or restart) a voice; from: the pitch its glide starts at (-1 none). A voice still sounding goes on from
 * where its envelopes are (no click); a silent one starts clean */
static void va_voice_on(int p, va_voice_t *v, int note, int vel, int32_t from, int uni, int nuni)
{
    int sounding = v->active && v->stage != 0;
    v->note = (uint8_t)note;
    v->vel = (uint8_t)vel;
    v->gate = 1;
    v->pitch = note << 12;
    v->pcur = trk[p].p[VA_GLIDE] && from >= 0 ? from : v->pitch;
    v->uni = (uint8_t)uni;
    v->nuni = (uint8_t)nuni;
    v->stage = v->fstage = 1;
    v->age = ++voice_clock;
    if (!sounding) {
        v->env = v->fenv = v->amp = 0;
        v->ic1 = v->ic2 = v->ic3 = v->ic4 = 0;
        v->pend = 0;
        v->skip = 0;
        v->ph1 = nuni > 1 ? noise32(&(*va_of(p)).seed) : 0;     /* unison voices start apart, a single one in phase */
        v->ph2 = v->ph1 + 0x40000000u;
        if (!v->nst)
            v->nst = (int32_t)(0x1234567u + v->age * 2654435761u);
    }
    v->active = 1;
}

static void held_remove(va_part_t *vp, int note)
{
    int i, j = 0;
    for (i = 0; i < vp->nheld; i++)
        if (vp->held[i] != note)
            vp->held[j++] = vp->held[i];
    vp->nheld = (uint8_t)j;
}

static void held_push(va_part_t *vp, int note)
{
    held_remove(vp, note);
    if (vp->nheld == sizeof vp->held) {          /* full: the oldest goes */
        lp_memcpy(vp->held, vp->held + 1, sizeof vp->held - 1);
        vp->nheld--;
    }
    vp->held[vp->nheld++] = (uint8_t)note;
}

/* poly: a group of `unison` voices a note; the same note again takes its group, then a free group, then the
 * group released longest ago, then the oldest */
static void va_poly_on(int p, int note, int vel)
{
    va_part_t *vp = &(*va_of(p));
    int u = va_unison(p), ng = NVOICE / u, g, k, best = -1;
    for (g = 0; g < ng && best < 0; g++)
        if (vp->v[g * u].active && vp->v[g * u].note == note && vp->v[g * u].nuni == u)
            best = g;
    for (g = 0; g < ng && best < 0; g++) {
        int busy = 0;
        for (k = 0; k < u; k++)
            busy |= vp->v[g * u + k].active;
        if (!busy)
            best = g;
    }
    if (best < 0) {
        int brel = 0;
        uint32_t bage = 0;
        for (g = 0; g < ng; g++) {
            int rel = 1;
            uint32_t age = 0;
            for (k = 0; k < u; k++) {
                const va_voice_t *v = &vp->v[g * u + k];
                if (v->active && v->gate)
                    rel = 0;
                if (v->age > age)
                    age = v->age;
            }
            if (best < 0 || (rel && !brel) || (rel == brel && age < bage)) {
                best = g;
                brel = rel;
                bage = age;
            }
        }
    }
    for (k = 0; k < u; k++) {
        va_voice_t *v = &vp->v[best * u + k];
        va_voice_on(p, v, note, vel, v->active ? v->pcur : vp->last, k, u);
    }
    vp->last = note << 12;
}

/* mono and legato: one group, the latest key held sounds. MONO starts the envelopes again on every key, LEGATO
 * only when no other key is held */
static void va_mono_on(int p, int note, int vel)
{
    va_part_t *vp = &(*va_of(p));
    int u = va_unison(p), k;
    int legato = trk[p].p[VA_MODE] == VM_LEGATO && vp->nheld > 0 && vp->v[0].active && vp->v[0].gate;
    held_push(vp, note);
    for (k = 0; k < u; k++) {
        va_voice_t *v = &vp->v[k];
        if (legato && v->active && v->gate && v->nuni == u) {
            v->note = (uint8_t)note;
            v->pitch = note << 12;
            if (!trk[p].p[VA_GLIDE])
                v->pcur = v->pitch;
        } else {
            va_voice_on(p, v, note, vel, v->active ? v->pcur : vp->last, k, u);
        }
    }
    vp->last = note << 12;
}

static void va_note_off(int p, int note)
{
    va_part_t *vp = &(*va_of(p));
    int k;
    if (trk[p].p[VA_MODE] != VM_POLY) {
        int top = vp->nheld && vp->held[vp->nheld - 1] == note;
        held_remove(vp, note);
        if (top && vp->nheld) {                  /* back to the key still held: the pitch moves, the envelopes go on */
            int n = vp->held[vp->nheld - 1];
            for (k = 0; k < NVOICE; k++) {
                va_voice_t *v = &vp->v[k];
                if (v->active && v->gate && v->note == note) {
                    v->note = (uint8_t)n;
                    v->pitch = n << 12;
                    if (!trk[p].p[VA_GLIDE])
                        v->pcur = v->pitch;
                }
            }
            vp->last = n << 12;
            return;
        }
    }
    for (k = 0; k < NVOICE; k++) {
        va_voice_t *v = &vp->v[k];
        if (v->active && v->gate && v->note == note) {
            v->gate = 0;
            v->stage = 3;
            v->fstage = 3;
        }
    }
}

static void va_note(int p, int note, int vel, int on)
{
    note = lp_clamp(note, 0, 127);
    if (!on)
        va_note_off(p, note);
    else if (trk[p].p[VA_MODE] == VM_POLY)
        va_poly_on(p, note, vel);
    else
        va_mono_on(p, note, vel);
}

static void va_all_off(int p)
{
    int k;
    for (k = 0; k < NVOICE; k++) {
        va_voice_t *v = &(*va_of(p)).v[k];
        if (v->active) {
            v->gate = 0;
            v->stage = 3;
            v->fstage = 3;
        }
    }
    (*va_of(p)).nheld = 0;
}

static int va_voices(int p)
{
    int k, n = 0;
    for (k = 0; k < NVOICE; k++)
        n += (*va_of(p)).v[k].active;
    return n;
}

/* ------------------------------------------------------------- envelopes --- */
/* an ADSR at the block rate: a linear attack, exponential decay and release (the time is to 1/8). Returns Q15 */
static int32_t adsr_tick(uint8_t *st, int32_t *e, int32_t a, int32_t d, int32_t s, int32_t r)
{
    int32_t sus = s * 132104;                    /* 127 -> 1 << 24 */
    switch (*st) {
    case 1:
        *e += (1 << 24) / blocks_of_ms(time_ms(a));
        if (*e >= 1 << 24) {
            *e = 1 << 24;
            *st = 2;
        }
        break;
    case 2:
        *e = sus + (int32_t)(((int64_t)(*e - sus) * half_life_k(blocks_of_ms(time_ms(d)) / 3 + 1)) >> 16);
        break;
    case 3:
        *e = (int32_t)(((int64_t)*e * half_life_k(blocks_of_ms(time_ms(r)) / 3 + 1)) >> 16);
        if (*e < (1 << 24) / 4000) {             /* -72 dB: done */
            *e = 0;
            *st = 0;
        }
        break;
    default:
        break;
    }
    return *e >> 9;
}

/* ------------------------------------------------------------------ sound --- */
typedef struct {                 /* a voice's block: what the sample loop needs */
    uint32_t inc1, inc2, pw;
    int32_t m1, m2, xm, drv, fk;
    uint32_t w1, w2, sync, ft;
    tsvf_t c2;                   /* the SVF (LP12, BP, HP) */
    int32_t lg, lom, lg4, linv, lk, lc;   /* the ladder (LP24): a stage's G and 1 - G, G^4 (Q14), 1 / (1 + k G^4)
                                           * (Q13), k and the output's gain (Q12) */
    int32_t a0, a1, gl, gr;      /* the amplitude ramp (Q15), the pan gains (Q13) */
} va_blk_t;

/* (16 Dec) the drift: each voice's own small offsets (the voice's place in the part, the part's number turning the
 * table), OSC 1 and OSC 2 in cents and the cutoff in 1/256 of its steps (a step: ~0.9 semitone) */
static const int8_t DRIFT1[8] = {2, -1, 1, -2, 0, 2, -2, 1};
static const int8_t DRIFT2[8] = {-1, 2, -2, 0, 2, -1, 1, -2};
static const int8_t DRIFTC[8] = {40, -60, 10, 70, -30, -80, 55, -15};

/* the cutoff (0..127 << 8) as the trapezoid's g, Q12: tsvf_coef_k's table and its interpolation */
static inline int32_t va_g12(int32_t cut)
{
    int32_t i, g;
    cut = clamp(cut, 0, 127 << 8);
    i = cut >> 8;
    g = SVF_G[i];
    if (i < 127)
        g += ((SVF_G[i + 1] - g) * (cut & 255)) >> 8;
    return g;
}

/* (16 Dec) the ladder, a sample: x the input (a quarter of full scale), s1..s4 the stages' states. The output with
 * its feedback is solved for the linear filter (no sample's delay: the cutoff and the resonance stay where the knobs
 * say up to the top), the input then goes through the tanh (half scale at tanh's knee, as the SVF's input sat), and
 * the four stages run on it. Signals stay within +-150000 and the coefficients Q14, so the products fit 32 bits */
static inline FE_HOT int32_t va_ladder(const va_blk_t *b, int32_t x, int32_t *s1, int32_t *s2, int32_t *s3, int32_t *s4)
{
    int32_t G = b->lg, t, y, u, v;
    t = ((G * *s1) >> 14) + *s2;
    t = ((G * t) >> 14) + *s3;
    t = ((G * t) >> 14) + *s4;
    y = ((((b->lg4 * x) >> 14) + ((b->lom * t) >> 14)) * b->linv) >> 13;
    u = softclip((x - ((b->lk * y) >> 12)) * 2) >> 1;
    v = (G * (u - *s1)) >> 14;
    y = v + *s1;
    *s1 = y + v;
    v = (G * (y - *s2)) >> 14;
    y = v + *s2;
    *s2 = y + v;
    v = (G * (y - *s3)) >> 14;
    y = v + *s3;
    *s3 = y + v;
    v = (G * (y - *s4)) >> 14;
    y = v + *s4;
    *s4 = clamp(y + v, -150000, 150000);
    return y;
}

/* an oscillator; edge0 = 0 leaves out the band-limiting of its edge at phase 0 (sync has just made that step) */
static inline int32_t va_osc(uint32_t w, uint32_t ph, uint32_t inc, uint32_t pw, uint32_t edge0)
{
    switch (w) {
    case VW_SQR: return ((edge0 ? osc_saw(ph, inc) : (int32_t)(ph >> 16) - 32768) - osc_saw(ph + pw, inc)) >> 1;
    case VW_TRI: return osc_tri(ph);
    case VW_SIN: return osc_sine(ph);
    default: return edge0 ? osc_saw(ph, inc) : (int32_t)(ph >> 16) - 32768;
    }
}

/* the same wave without band-limiting: the height of a sync step */
static inline int32_t va_naive(uint32_t w, uint32_t ph, uint32_t pw)
{
    switch (w) {
    case VW_SQR: return ((int32_t)(ph >> 16) - (int32_t)((ph + pw) >> 16)) >> 1;
    case VW_TRI: return osc_tri(ph);
    case VW_SIN: return osc_sine(ph);
    default: return (int32_t)(ph >> 16) - 32768;
    }
}

/* the SVF's band-pass (1) or high-pass (2) output (Felucca-Engines ANALOG's analog_tap): k the damping, Q12 */
static inline int32_t va_tap(const tsvf_t *c, int32_t k, int32_t in, int32_t *ic1, int32_t *ic2, uint32_t ft)
{
    int32_t v3 = in - *ic2;
    int32_t v1 = (c->a1 * *ic1 + c->a2 * v3) >> 13;
    int32_t v2 = *ic2 + ((c->a2 * *ic1 + c->a3 * v3) >> 13);
    *ic1 = clamp(2 * v1 - *ic1, -150000, 150000);
    *ic2 = clamp(2 * v2 - *ic2, -150000, 150000);
    return ft == 1u ? v1 : in - ((k * v1) >> 12) - v2;
}

/* the fast path, in three passes over the block (the oscillators, the filter, the level and pan), each with its
 * choices made once and only a few values live, so they stay in registers: the single loop decided the waves, the
 * filter, noise and drive again each sample and reloaded the block's settings around each output store (its machine
 * code, 4 Dec). Bit for bit the single loop's sound; sync (and the sample after it) keeps the single loop */
static __attribute__((noinline)) void va_osc_pass(uint32_t w, uint32_t *php, uint32_t inc, uint32_t pw, int32_t g, int32_t *s,
                                                  int add, int32_t *nst)   /* (one copy for both oscillators)*/
{
    uint32_t ph = *php, i;
    switch (w) {
    case VW_NOISE: {                             /* (OSC 2's: its phase still runs, for when the wave changes) */
        int32_t n = *nst;
        for (i = 0; i < LP_BLOCK; i++, ph += inc) {
            int32_t x = mulq15((int32_t)(noise32(&n) >> 17) - 16384, g * 2);
            s[i] = add ? s[i] + x : x;
        }
        *nst = n;
        break;
    }
    case VW_SQR:
        for (i = 0; i < LP_BLOCK; i++, ph += inc) {
            int32_t x = mulq15((osc_saw(ph, inc) - osc_saw(ph + pw, inc)) >> 1, g);
            s[i] = add ? s[i] + x : x;
        }
        break;
    case VW_TRI:
        for (i = 0; i < LP_BLOCK; i++, ph += inc) {
            int32_t x = mulq15(osc_tri(ph), g);
            s[i] = add ? s[i] + x : x;
        }
        break;
    case VW_SIN:
        for (i = 0; i < LP_BLOCK; i++, ph += inc) {
            int32_t x = mulq15(osc_sine(ph), g);
            s[i] = add ? s[i] + x : x;
        }
        break;
    default:
        for (i = 0; i < LP_BLOCK; i++, ph += inc) {
            int32_t x = mulq15(osc_saw(ph, inc), g);
            s[i] = add ? s[i] + x : x;
        }
        break;
    }
    *php = ph;
}

static __attribute__((noinline)) void va_voice_fast(va_voice_t *v, const va_blk_t *b, int32_t *L, int32_t *R)
{
    int32_t s[LP_BLOCK], ic1 = v->ic1, ic2 = v->ic2, i;
    va_osc_pass(b->w1, &v->ph1, b->inc1, b->pw, b->m1, s, 0, &v->nst);
    va_osc_pass(b->w2, &v->ph2, b->inc2, b->pw, b->m2, s, 1, &v->nst);
    if (b->drv) {
        int32_t k = (32768 + b->drv * 512) >> 2;
        for (i = 0; i < LP_BLOCK; i++)
            s[i] = softclip(((s[i] >> 2) * k) >> 11);
    }
    {
        const tsvf_t c2 = b->c2;
        switch (b->ft) {
        case VF_LP24: {
            int32_t ic3 = v->ic3, ic4 = v->ic4;
            for (i = 0; i < LP_BLOCK; i++)
                s[i] = soft_knee((va_ladder(b, s[i] >> 2, &ic1, &ic2, &ic3, &ic4) * b->lc) >> 11, 16000) * 2;
            v->ic3 = ic3;
            v->ic4 = ic4;
            break;
        }
        case VF_BP: {
            int32_t fk = b->fk;
            for (i = 0; i < LP_BLOCK; i++)
                s[i] = soft_knee(va_tap(&c2, fk, s[i] >> 1, &ic1, &ic2, 1), 16000) * 2;
            break;
        }
        case VF_HP: {
            int32_t fk = b->fk;
            for (i = 0; i < LP_BLOCK; i++)
                s[i] = soft_knee(va_tap(&c2, fk, s[i] >> 1, &ic1, &ic2, 2), 16000) * 2;
            break;
        }
        default:
            for (i = 0; i < LP_BLOCK; i++)
                s[i] = soft_knee(tsvf_lp(&c2, s[i] >> 1, &ic1, &ic2), 16000) * 2;
            break;
        }
    }
    v->ic1 = ic1;
    v->ic2 = ic2;
    {   /* the level and the pan in one gain a side, ramped over the block: two products a sample, not four (the
         * roundings differ by a part in 2^15 of the level: below hearing, not bit for bit) */
        int32_t kl = (VOICE_FS * 2 * b->gl) >> 13, kr = (VOICE_FS * 2 * b->gr) >> 13;   /* Q15, up to ~2.1 */
        int32_t l0 = (b->a0 * kl) >> 15, r0 = (b->a0 * kr) >> 15;
        int32_t dl = ((b->a1 * kl) >> 15) - l0, dr = ((b->a1 * kr) >> 15) - r0;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t gl = l0 + ((dl * i) >> 5), gr = r0 + ((dr * i) >> 5);
            L[i] += (int32_t)(((int64_t)s[i] * gl) >> 15);
            R[i] += (int32_t)(((int64_t)s[i] * gr) >> 15);
        }
    }
}

static __attribute__((noinline)) void va_voice_run(va_voice_t *v, const va_blk_t *b, int32_t *L, int32_t *R)
{   /* (its own function: one call a voice a block; its machine code readable in the build log) */
    if (!b->sync && !b->xm && !v->skip && !v->pend) {
        va_voice_fast(v, b, L, R);
        return;
    }
    uint32_t ph1 = v->ph1, ph2 = v->ph2, skip = v->skip, i;
    int32_t ic1 = v->ic1, ic2 = v->ic2, ic3 = v->ic3, ic4 = v->ic4, nst = v->nst, pend = v->pend;
    for (i = 0; i < LP_BLOCK; i++) {
        int32_t o2 = b->w2 == VW_NOISE ? (int32_t)(noise32(&nst) >> 16) - 32768 : va_osc(b->w2, ph2, b->inc2, b->pw, !skip);
        uint32_t inc1 = b->inc1;
        int32_t a, s, y, amp, o;
        if (b->xm) {                             /* cross-mod: OSC 2 moves OSC 1's frequency (down to 0, not through it) */
            int64_t ni = (int64_t)inc1 + (((int64_t)inc1 * ((o2 * b->xm) >> 15)) >> 15);
            inc1 = ni < 0 ? 0u : ni > 0x7FFFFFFF ? 0x7FFFFFFFu : (uint32_t)ni;
        }
        a = va_osc(b->w1, ph1, inc1, b->pw, 1);
        o2 += pend;
        skip = 0;
        pend = 0;
        if (b->sync && ph1 > 0xFFFFFFFFu - inc1) {   /* OSC 1 wraps before the next sample: OSC 2 restarts there */
            int32_t tau = (int32_t)((0u - ph1) / ((inc1 >> 15) | 1u)), h;   /* how far into the step, Q15 */
            uint32_t u;
            if (tau > 32767)
                tau = 32767;
            u = 32768u - (uint32_t)tau;
            h = (va_naive(b->w2, 0, b->pw) - va_naive(b->w2, ph2 + (b->inc2 >> 15) * (uint32_t)tau, b->pw)) >> 1;
            o2 += (h * (int32_t)((u * u) >> 15)) >> 15;          /* the step's first half, before it */
            pend = -((h * ((tau * tau) >> 15)) >> 15);             /* its second half, the sample after */
            ph2 = (b->inc2 >> 15) * u;
            skip = 1;
        } else {
            ph2 += b->inc2;
        }
        ph1 += inc1;
        s = mulq15(a, b->m1) + mulq15(o2, b->m2);
        if (b->drv)
            s = softclip(((s >> 2) * ((32768 + b->drv * 512) >> 2)) >> 11);   /* 1x .. 3x into a soft clip */
        switch (b->ft) {
        case VF_LP24: y = (va_ladder(b, s >> 2, &ic1, &ic2, &ic3, &ic4) * b->lc) >> 11; break;
        case VF_BP: y = va_tap(&b->c2, b->fk, s >> 1, &ic1, &ic2, 1); break;
        case VF_HP: y = va_tap(&b->c2, b->fk, s >> 1, &ic1, &ic2, 2); break;
        default: y = tsvf_lp(&b->c2, s >> 1, &ic1, &ic2); break;
        }
        y = soft_knee(y, 16000) * 2;             /* linear to half scale, then only resonant peaks saturate */
        amp = b->a0 + (((b->a1 - b->a0) * (int32_t)i) >> 5);
        o = mulq15(mulq15(y, amp), VOICE_FS) * 2;
        L[i] += (o * b->gl) >> 13;
        R[i] += (o * b->gr) >> 13;
    }
    v->ph1 = ph1;
    v->ph2 = ph2;
    v->skip = (uint8_t)skip;
    v->ic1 = ic1;
    v->ic2 = ic2;
    v->ic3 = ic3;
    v->ic4 = ic4;
    v->nst = nst;
    v->pend = pend;
}

/* the part's LFO, once a block: 0..127 -> 0.05 .. 30 Hz (the pitch table, 2^-8 of MIDI notes 7.8 .. 118.5) */
static void va_lfo(int p)
{
    va_part_t *vp = &(*va_of(p));
    const int16_t *pp = trk[p].p;
    uint32_t old = vp->lph;
    vp->lph += pitch_inc((uint32_t)(124 + pp[VA_LRATE] * 1772 / 127)) >> 3;   /* /256 a sample, x32 a block */
    if (vp->lph < old)
        vp->sh = (int32_t)(noise32(&vp->seed) >> 16) - 32768;
    switch (pp[VA_LSHAPE]) {
    case VL_TRI: vp->lfo = osc_tri(vp->lph); break;
    case VL_SAW: vp->lfo = 32767 - (int32_t)(vp->lph >> 16); break;
    case VL_SQR: vp->lfo = vp->lph < 0x80000000u ? 32767 : -32767; break;
    case VL_SH: vp->lfo = vp->sh; break;
    case VL_ENV: vp->lfo = 0; break;             /* (each voice's own filter envelope instead: va_render) */
    default: vp->lfo = sine_i(vp->lph); break;
    }
}

static void va_render(int p, int32_t *L, int32_t *R)
{
    const int16_t *pp = trk[p].p;
    const part_t *pt = &part[p];
    va_part_t *vp = &(*va_of(p));
    va_blk_t b;
    int32_t depth, dest, dct, maxct, gk, cut0, k, xm, envsrc, kq;
    va_lfo(p);
    depth = lp_clamp(pp[VA_LDEPTH] + pt->mod * 32 / 127, 0, 127);   /* the mod wheel brings in more of the LFO */
    dest = pp[VA_LDEST];
    envsrc = pp[VA_LSHAPE] == VL_ENV;            /* (16 Dec) the filter envelope as the source, each voice its own */
    b.w1 = (uint32_t)lp_clamp(pp[VA_W1], 0, VW_SIN);
    b.w2 = (uint32_t)pp[VA_W2];
    b.sync = (uint32_t)pp[VA_SYNC];
    b.ft = (uint32_t)pp[VA_FTYPE];
    b.m2 = pp[VA_MIX] * 258;
    b.m1 = 32767 - b.m2;
    xm = pp[VA_XMOD];
    b.xm = xm * xm * 65534 / 16129;              /* (16 Dec) cross-mod: OSC 1's frequency swings by up to 2x OSC 2 */
    b.drv = pp[VA_DRIVE];
    b.fk = 8192 - pp[VA_RES] * 7600 / 127;
    kq = pp[VA_RES] * 139;                       /* the ladder's feedback, Q12: 0 .. 4.31 (it sings by itself from 4) */
    b.lk = kq;
    b.lc = 4096 + kq / 2;                        /* the resonance takes the bass away: half of it given back */
    dct = pp[VA_DETUNE] * pp[VA_DETUNE] * 50 / 16129;             /* cents */
    maxct = pp[VA_SPREAD] * 30 / 127;                             /* unison: the outer voices +- this many cents */
    gk = half_life_k(blocks_of_ms(time_ms(pp[VA_GLIDE])) / 3 + 1);
    cut0 = (pp[VA_CUT] << 8) + pt->press * 48;
    for (k = 0; k < NVOICE; k++) {
        va_voice_t *v = &vp->v[k];
        int32_t a, fe, p16, uct, pos, cut, pan, mod, lpitch = 0, lcut = 0, lamp = 32767, pw16, dr, fine;
        uint32_t ang;
        if (!v->active)
            continue;
        a = adsr_tick(&v->stage, &v->env, pp[VA_ATK], pp[VA_DEC], pp[VA_SUS], pp[VA_REL]);
        if (!v->stage || (v->stage == 2 && !pp[VA_SUS] && v->env < (1 << 24) / 4000)) {
            v->active = 0;                       /* released, or decayed away with no sustain */
            v->stage = 0;
            v->amp = 0;
            continue;
        }
        fe = adsr_tick(&v->fstage, &v->fenv, pp[VA_FA], pp[VA_FD], pp[VA_FS], pp[VA_FR]);
        /* the modulation: the part's LFO (-1 .. 1), or this voice's filter envelope (0 .. 1, it only goes up).
         * lpitch in cents: PITCH a cubic curve, the vibrato range (5 .. 50 cents) across DPTH 20 .. 47, an octave
         * at 127; OSC 2 a squared one (sync sweeps), to an octave, the envelope to two */
        mod = envsrc ? fe : vp->lfo;
        if (dest == VD_PITCH)
            lpitch = (mod * (depth * depth * depth / 1707) + 16384) >> 15;
        else if (dest == VD_OSC2)
            lpitch = (mod * (1 + envsrc) * (depth * depth * 1200 / 16129) + 16384) >> 15;
        else if (dest == VD_FILTER)
            lcut = (mod * depth * 113) >> 15;                          /* up to 4 octaves of cutoff */
        else if (dest == VD_AMP)
            lamp = 32767 - (((depth * 258) * (envsrc ? fe : (mod + 32768) >> 1)) >> 15);
        pw16 = 0x8000 + pp[VA_PW] * 0xE0;                              /* 50 % .. ~7 % */
        if (dest == VD_PW)
            pw16 += ((mod * depth) >> 15) * 0xC0;
        b.pw = (uint32_t)lp_clamp(pw16, 0x0A00, 0xF600) << 16;
        if (v->pcur != v->pitch) {               /* glide */
            int32_t d = v->pitch - v->pcur;
            if (!pp[VA_GLIDE] || (d < 16 && d > -16))
                v->pcur = v->pitch;
            else                                 /* rounded away from 0: the tail arrives */
                v->pcur += (int32_t)(((int64_t)d * (65536 - gk) + (d > 0 ? 65535 : -65535)) >> 16);
        }
        /* (16 Dec) the drift: a slow random wander (a leaky walk, ~1.5 s, about +-1 cent), and the voice's own
         * offsets */
        v->wv += (int32_t)(noise32(&vp->seed) >> 20) - 2048 - (v->wv >> 11);
        dr = (k + p * 3) & 7;
        fine = v->wv >> 14;
        p16 = (v->pcur >> 8) + pt->bend16;
        pos = UPOS[(v->nuni - 1) & 3][v->uni & 3];
        uct = (pos * maxct) >> 12;
        b.inc1 = cents_inc(p16, uct + DRIFT1[dr] + (dest == VD_PITCH ? lpitch : 0), fine);
        b.inc2 = cents_inc(p16 + (pp[VA_TUNE] - VA_TUNE0) * 16, uct + DRIFT2[dr] + dct + lpitch, fine);   /* lpitch: PITCH
                                                                                                       * or OSC 2 */
        cut = cut0 + lcut + DRIFTC[dr] + (((pp[VA_FENV] - 64) * fe) >> 15) * 512   /* the filter envelope: +- 9 octaves */
            + ((v->pcur >> 8) - 60 * 16) * pp[VA_KTRK] * 187 / 1270             /* key track: 100 % follows the note */
            + (v->vel - 64) * pp[VA_VELF] * 113 / 128;                          /* velocity: +- 2 octaves */
        if (b.ft == VF_LP24) {                   /* the ladder: G = g / (1 + g) a stage, and its feedback solved */
            int32_t g = va_g12(cut), G = (g << 14) / (4096 + g), G2 = (G * G) >> 14, G4 = (G2 * G2) >> 14;
            b.lg = G;
            b.lom = 16384 - G;
            b.lg4 = G4;
            b.linv = (1 << 27) / (16384 + ((kq * G4) >> 12));
        } else {
            tsvf_coef(&b.c2, cut, pp[VA_RES]);
        }
        a = (a * (11500 + v->vel * 167)) >> 15;  /* velocity: 0.35 .. 1.0 */
        a = (a * UGAIN[(v->nuni - 1) & 3]) >> 15;
        a = (a * lamp) >> 15;
        b.a0 = v->amp;
        b.a1 = a;
        v->amp = a;
        pan = (pos * pp[VA_SPREAD]) / 141;       /* -> -3700 .. 3700 of 4096: the outer voices near the sides */
        ang = 0x20000000u + (uint32_t)(pan * 131072);   /* pi/4 +- pi/4 x pan */
        b.gr = (sine_i(ang) * 23170) >> 16;            /* x sqrt 2, Q13: 1.0 each side in the middle */
        b.gl = (sine_i(ang + 0x40000000u) * 23170) >> 16;
        va_voice_run(v, &b, L, R);
    }
    {   /* DC blocker, -3 dB at 7 Hz (-0.2 dB at 32 Hz): y = x - x[-1] + y[-1] (1 - 1/1024); y kept x16, and
         * nudged down while above 0, so what is left decays to exactly 0 on both sides */
        int32_t *io[2] = {L, R}, c, i;
        for (c = 0; c < 2; c++) {
            int32_t x1 = vp->dcx[c], y1 = vp->dcy[c];
            for (i = 0; i < LP_BLOCK; i++) {
                int32_t x = io[c][i];
                y1 += (x - x1) * 16 - (y1 >> 10) - (y1 > 0);
                x1 = x;
                io[c][i] = y1 >> 4;
            }
            vp->dcx[c] = x1;
            vp->dcy[c] = y1;
        }
    }
}

static void va_load_preset(int p, int pr)
{
    int k;
    for (k = 0; k < VA_COUNT; k++)
        trk[p].p[k] = VA_PRESETS[pr].v[k];
}
