/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the sound host. Felucca-Engines' DSP (MIT) is compiled into this file as its README describes: the host's
 * definitions, the tables, the engine header, dsp.c; then Loupe's engines on it (va.inc, drums.inc). */
#include "synth.h"
#include "looper.h"              /* the tempo (the delay's time) */

#define NVOICE 8                 /* VA voices a part (unison takes 2..4 a note); tuned on the hardware later */
#define NPART LP_NTRK
#include "fe_tables.h"
#include "../third_party/felucca-engines/src/felucca_engine.h"
typedef struct track {
    int16_t p[SP_COUNT];         /* the part's parameters: VA_* or the drum kit's SP_* */
} track_t;
static track_t trk[NPART];
#include "../third_party/felucca-engines/src/dsp.c"

/* synth.o's own memset, inlined and a word at a time: on the keyboard the render runs from RAM, and a call from there
 * to app.c's lp_memset (flash) does not reach (tools/build_fw.py hot_sections); the render clears several blocks a
 * part each time, so the byte loop was slow too */
static inline __attribute__((always_inline)) void *sy_memset(void *d, int c, uint32_t n)
{
    uint8_t *p = (uint8_t *)d;
    if (!(((uintptr_t)p | n) & 3u)) {
        uint32_t w = (uint8_t)c * 0x01010101u, *q = (uint32_t *)d;
        for (n >>= 2; n; n--)
            *q++ = w;
        return d;
    }
    while (n--)
        *p++ = (uint8_t)c;
    return d;
}
#define lp_memset sy_memset
static inline __attribute__((always_inline)) void *sy_memcpy(void *d, const void *s, uint32_t n)   /* (the same) */
{
    uint8_t *p = (uint8_t *)d;
    const uint8_t *q = (const uint8_t *)s;
    while (n--)
        *p++ = *q++;
    return d;
}
#define lp_memcpy sy_memcpy

static uint32_t voice_clock;     /* note-ons, all parts: a voice's age (VA and KEYS) */

/* the CPU measure (synth.h): TIMER4 read straight (a call out of the RAM code would not reach the platform's) */
#ifdef LOUPE_FIRMWARE
#define PROF_NOW() (*(volatile uint32_t *)0x10804u)   /* TIMER4's count, 24 MHz (skiff/hal/fm1_time.h) */
#define PROF_LIVE 1
#else
#define PROF_NOW() 0u
#define PROF_LIVE 0                                     /* (no clock: the parts' costs stay at their seeds) */
#endif
static synth_prof_t prof;
static volatile uint8_t prof_clear;

/* ------------------------------------------------------------------ parts --- */
typedef struct {
    uint8_t eng, preset, level, mute_live;
    uint8_t user;                /* 1 + the user patch (UP_N slots, session.h) the sound was loaded from; 0: a preset */
    int32_t bend16;              /* pitch bend, 1/16 semitone */
    int32_t press;               /* channel pressure 0..127: opens the VA's filter */
    int32_t mod;                 /* mod wheel 0..127: more of the VA's LFO */
    int32_t peak;
    uint8_t send[2];             /* FX_REV, FX_DLY (a drum kit's delay send: its SP_E6) */
    uint8_t pan;                 /* FX_PAN: 0 left .. 64 the middle .. 127 right (10 Dec) */
    uint8_t duck;                /* FX_DUCK: how far the sidechain pulls it down (10 Dec) */
    uint8_t msend;               /* FX_MOD: its send into the chorus / flanger (10 Dec) */
    uint8_t ins[8];              /* FX_LOW .. FX_CMP: its own effects (trackfx.inc) */
    uint8_t ins_on;              /* any of them away from neutral */
    uint8_t vamt;                /* FX_VEL: how much it follows velocity, 127 all .. 0 every note at 100 (17 Dec) */
    int32_t glast;               /* its gain into the mix at the last block's end (each block ramps from it) */
    uint8_t qeng;                /* the engine the quiet count is for */
    uint16_t quiet;              /* blocks in a row with no voice and an all-zero output (PART_REST: asleep) */
} part_t;

static part_t part[NPART];
static const uint8_t TF_NEUTRAL[8] = {64, 64, 64, 64, 0, 127, 0, 0};   /* a track's own effects, flat and off: LOW MID
                                                                     * FREQ HIGH LCUT HCUT DRIVE COMP (trackfx.inc) */

/* the sidechain (10 Dec): its source's note (synth_note) pulls every track with a DUCK down, ~2 ms down, then back up
 * along an S-curve over its release: the pump. Worked out once a block before the parts render (sc_step); a part
 * ramps its gain across each block from where the last one ended (render_part) */
static volatile uint8_t sc_trig;
static uint8_t sc_att;
static int32_t sc_r1, sc_x;                  /* the pull at this block's end (Q15); the release's way along (Q16) */
#include "drums.inc"
static uint8_t click_usb;                        /* (fx_master: the click on the dry output, USB audio, too) */
#include "fx.inc"
#include "modfx.inc"
static int32_t click_amp, click_k, click_level = 90;
static uint32_t click_ph, click_inc;

static const ppage_t PAGE_KIT = {"KIT", {
    {"KIT", "KIT", SP_E0, 0, KIT_COUNT - 1, PF_ENUM, N_DRUMKIT},
    {"TUNE", "KIT TUNE", SP_E1, 0, 127, PF_SEMI, 0},
    {"DCAY", "KIT DECAY", SP_E2, 0, 127, PF_BIP, 0},
    {"CRSH", "CRUSH", SP_E3, 0, 127, PF_PCT, 0},
    {"COMP", "COMPRESSOR", SP_E4, 0, 127, PF_PCT, 0},
    {"SWNG", "SWING", SP_E5, 0, 127, PF_PCT, 0},
    {"LVL", "KIT LEVEL", SP_VOL, 0, 127, PF_PCT, 0},
    {"DLY", "DELAY SEND", SP_E6, 0, 127, PF_PCT, 0},
}};
static ppage_t page_sound[NPART];        /* the drum SOUND page, built for the sound being edited */

/* ------------------------------------------------------------- helpers --- */
static int32_t blocks_of_ms(int32_t ms)
{
    int32_t b = ms * (LP_SR / 100) / (LP_BLOCK * 10);
    return b < 1 ? 1 : b;
}

static int32_t half_life_k(int32_t blocks)   /* Q16 multiplier a block: halves after `blocks` */
{
    int32_t k;
    if (blocks <= 1)
        return 32768;
    k = 65536 - 45426 / blocks;
    return k < 0 ? 0 : k;
}

static int32_t time_ms(int32_t x)            /* 0..127 -> 1 ms .. ~4 s */
{
    return 1 + x * x / 4;
}

static uint32_t hz_inc(int32_t hz) { return (uint32_t)hz * 97391u; }   /* 2^32 / 44100 */

/* (17 Dec) velocity to level, one curve for every engine: in decibels like the DX7's, so a light touch is clearly
 * softer (a straight line from 0 to 1, as the engines had, leaves 64 .. 127 only ~3 dB apart). At amt 127 the gain
 * is (v / 127)^1.5: 100 about -3 dB, 64 -9, 30 -19; a smaller amt scales the decibels (64: -4.5 dB at amt 64), 0
 * none. VEL_L2: 1.5 log2(127 / v), Q12 */
static const uint16_t VEL_L2[128] = {
    42938, 42938, 36794, 33200, 30650, 28673, 27056, 25690, 24506, 23462, 22529, 21684,
    20912, 20203, 19546, 18935, 18362, 17825, 17318, 16839, 16385, 15952, 15540, 15146,
    14768, 14407, 14059, 13724, 13402, 13091, 12791, 12500, 12218, 11946, 11681, 11424,
    11174, 10932, 10695, 10465, 10241, 10022, 9808, 9600, 9396, 9197, 9002, 8811,
    8624, 8442, 8263, 8087, 7915, 7746, 7580, 7418, 7258, 7101, 6947, 6796,
    6647, 6500, 6356, 6214, 6074, 5937, 5802, 5668, 5537, 5408, 5280, 5154,
    5030, 4908, 4788, 4669, 4551, 4435, 4321, 4208, 4097, 3986, 3878, 3770,
    3664, 3559, 3456, 3353, 3252, 3152, 3053, 2955, 2858, 2762, 2667, 2573,
    2480, 2389, 2298, 2208, 2119, 2030, 1943, 1857, 1771, 1686, 1602, 1519,
    1436, 1355, 1274, 1194, 1114, 1035, 957, 880, 803, 727, 652, 577,
    503, 429, 356, 284, 212, 141, 70, 0,
};
static int32_t vel_gain(int vel, int amt)        /* Q15 (32768: as loud as 127) */
{
    /* 2^-x as fx.inc's exp2_neg, its own copy: notes start inside the render (its code in RAM), the reverb's gains
     * outside it (in flash), and the build keeps a function to one side */
    uint32_t x = ((uint32_t)VEL_L2[lp_clamp(vel, 0, 127)] * (uint32_t)lp_clamp(amt, 0, 127) / 127u) << 4;
    uint32_t i = x >> 16, u = 32768u - ((x & 0xFFFFu) >> 1), p = 2579u;
    p = ((p * u) >> 15) + 7409u;
    p = ((p * u) >> 15) + 22780u;
    p = ((p * u) >> 15) + 32768u;
    return i < 15u ? (int32_t)(p >> (i + 1u)) : 0;
}

#include "va.inc"
#ifndef FELUCCA_CPU2
#define FELUCCA_CPU2 1           /* fm6_core.c: its two buses on the caller's stack, each core its own (two parts may
                                  * render at once, one a core) */
#endif
#include "keys.inc"

/* ------------------------------------------- the engines after the first four (9 Dec) --- */
/* each its own .inc: the part's state in eng_mem, two pages of eight knobs whose ids are their order (as the VA's;
 * XP_VOL the last), presets of the sixteen, and the same few functions (XENG below). Their render runs from flash (the
 * RAM for the render is full): render_part reaches it, and their voice count, through pointers, and it calls only
 * inline helpers (tools/build_fw.py hot_sections) */
#define XP_COUNT 16
typedef struct {
    const char *name;
    uint8_t knob[XP_COUNT];
} xpreset_t;
typedef char xp_vol_is_sp_vol[XP_VOL == SP_VOL && XP_VOL == KY_VOL ? 1 : -1];   /* (render_part's fader, app.c's) */

static inline __attribute__((always_inline)) uint32_t xe_pinc(int32_t p16)   /* pitch_inc(), inlined */
{
    uint32_t i = (uint32_t)clamp(p16, 0, 2047) + 64u, o = (i * 21846u) >> 22;
    return PITCH_OCT[i - o * 192u] >> (10u - o);
}
static inline __attribute__((always_inline)) int32_t xe_halfk(int32_t ms)    /* half_life_k(blocks_of_ms()), inlined */
{
    int32_t b = ms * (LP_SR / 100) / (LP_BLOCK * 10);
    return b <= 1 ? 32768 : 65536 - 45426 / b;
}
#include "organ.inc"
#include "mallet.inc"
#include "pluck.inc"
#include "strings.inc"
#include "wave.inc"
#include "piano.inc"

/* a part plays one engine at a time: the VA's and the keys' state share its memory */
static union {
    va_part_t va;
    keys_part_t keys;
    organ_part_t organ;
    mallet_part_t mallet;
    pluck_part_t pluck;
    strings_part_t strings;
    wave_part_t wave;
    piano_part_t piano;
} eng_mem[NPART] LP_BIG;
typedef char eng_mem_no_bigger[sizeof(organ_part_t) <= sizeof(keys_part_t)
                               && sizeof(mallet_part_t) <= sizeof(keys_part_t)
                               && sizeof(pluck_part_t) <= sizeof(keys_part_t)
                               && sizeof(strings_part_t) <= sizeof(keys_part_t)
                               && sizeof(wave_part_t) <= sizeof(keys_part_t)
                               && sizeof(piano_part_t) <= sizeof(keys_part_t) ? 1 : -1];   /* (no RAM added) */
static inline __attribute__((always_inline)) va_part_t *va_of(int p) { return &eng_mem[p].va; }
static inline __attribute__((always_inline)) keys_part_t *keys_of(int p) { return &eng_mem[p].keys; }
static inline __attribute__((always_inline)) organ_part_t *organ_of(int p) { return &eng_mem[p].organ; }
static inline __attribute__((always_inline)) mallet_part_t *mallet_of(int p) { return &eng_mem[p].mallet; }
static inline __attribute__((always_inline)) pluck_part_t *pluck_of(int p) { return &eng_mem[p].pluck; }
static inline __attribute__((always_inline)) strings_part_t *strings_of(int p) { return &eng_mem[p].strings; }
static inline __attribute__((always_inline)) wave_part_t *wave_of(int p) { return &eng_mem[p].wave; }
static inline __attribute__((always_inline)) piano_part_t *piano_of(int p) { return &eng_mem[p].piano; }

typedef struct {
    const char *name;            /* the header's ("ORGAN") */
    const ppage_t *pages;        /* two */
    const xpreset_t *presets;
    uint8_t npre;
    uint8_t cost;                /* a voice's cost to start from, tenths of a percent of a block (cost_seed) */
    void (*reset)(int p);
    void (*note)(int p, int note, int vel, int on);
    void (*all_off)(int p);
    int (*voices)(int p);
} xeng_t;
static const xeng_t XENG[ENG_COUNT - ENG_X0] = {
    {"ORGAN", PAGES_ORGAN, ORGAN_PRESETS, ORGAN_NPRESET, 15, organ_reset, organ_note, organ_all_off, organ_voices},
    {"MALLET", PAGES_MALLET, MALLET_PRESETS, MALLET_NPRESET, 15, mallet_reset, mallet_note, mallet_all_off,
     mallet_voices},
    {"PLUCK", PAGES_PLUCK, PLUCK_PRESETS, PLUCK_NPRESET, 10, pluck_reset, pluck_note, pluck_all_off, pluck_voices},
    {"STRINGS", PAGES_STRINGS, STRINGS_PRESETS, STRINGS_NPRESET, 15, strings_reset, strings_note, strings_all_off,
     strings_voices},
    {"WAVE", PAGES_WAVE, WAVE_PRESETS, WAVE_NPRESET, 10, wave_reset, wave_note, wave_all_off, wave_voices},
    {"PIANO", PAGES_PIANO, PIANO_PRESETS, PIANO_NPRESET, 40, piano_reset, piano_note, piano_all_off, piano_voices},
};
#define XE(e) (&XENG[(e) - ENG_X0])
/* (the render's way in: the pointers' targets stay in flash) */
static void (*volatile const XRENDER[ENG_COUNT - ENG_X0])(int, int32_t *, int32_t *) = {
    organ_render, mallet_render, pluck_render, strings_render, wave_render, piano_render};
static int (*volatile const XVOICES[ENG_COUNT - ENG_X0])(int) = {organ_voices, mallet_voices, pluck_voices, strings_voices,
                                                                  wave_voices, piano_voices};

int synth_wave_view(int p, int pos, int n, int8_t *out)
{
    const int16_t (*bank)[WT_LEN];
    int i, fi, ff;
    if (p < 0 || p >= NPART || part[p].eng != ENG_WAVE || n <= 1)
        return 0;
    bank = WT_DATA[lp_clamp(trk[p].p[WT_BANK], 0, WT_NB - 1)];
    pos = lp_clamp(pos, 0, 127) * 7;
    fi = pos / 127;
    ff = (pos - fi * 127) * 256 / 127;
    if (fi >= 7) {
        fi = 6;
        ff = 256;
    }
    for (i = 0; i < n; i++) {
        int k = i * 256 / n, a = bank[fi][k], b = bank[fi + 1][k];
        out[i] = (int8_t)lp_clamp((a + ((b - a) * ff >> 8)) / 258, -127, 127);
    }
    return 1;
}

static void eng_reset(int p)
{
    lp_memset(&eng_mem[p], 0, sizeof eng_mem[p]);
    if (part[p].eng >= ENG_X0)
        XE(part[p].eng)->reset(p);
    else if (part[p].eng == ENG_KEYS)
        keys_reset(p);
    else
        va_reset(p);
}

/* --------------------------------------------------------------- setup --- */
/* ---------------------------------------------------------------- External --- */
/* a track that plays another instrument: MIDI out on its channel. Its eight knobs send these CCs */
static const uint8_t EXT_CC[8] = {74, 71, 73, 75, 72, 91, 93, 10};
static const char *const N_EXT_CH[16] = {"CH 1", "CH 2", "CH 3", "CH 4", "CH 5", "CH 6", "CH 7", "CH 8",
                                         "CH 9", "CH 10", "CH 11", "CH 12", "CH 13", "CH 14", "CH 15", "CH 16"};

static uint8_t ext_held[NPART][16];    /* the notes it has sent a note-on for, a bit each */

static int ext_ch(int p) { return part[p].preset & 15; }

/* knob k's CC (6 Dec): the number set on the CC NUMBERS page (parameters 8-15; 0, as in songs from before: the
 * standard one), so an instrument with its own CC map (an FM-1's firmware ...) gets what it listens to */
static int ext_cc(int p, int k)
{
    int c = trk[p].p[8 + (k & 7)];
    return c >= 1 && c <= 119 ? c : EXT_CC[k & 7];
}

static void ext_num(char *b, int v)              /* (a number, 0-999) */
{
    int n = 0;
    if (v >= 100)
        b[n++] = (char)('0' + v / 100);
    if (v >= 10)
        b[n++] = (char)('0' + v / 10 % 10);
    b[n++] = (char)('0' + v % 10);
    b[n] = 0;
}

/* the two pages: CC (the knobs, labelled with their CC numbers; the usual meaning where it is a usual one) and CC
 * NUMBERS (each knob's number, 1-119; set, not recorded) */
static const ppage_t *ext_page(int p, int n)
{
    static ppage_t pg[NPART][2];
    static char lab[NPART][8][4], nm[NPART][8][24];
    static const char *const KL[8] = {"K1", "K2", "K3", "K4", "K5", "K6", "K7", "K8"};
    static const char *const KN[8] = {"KNOB 1 SENDS CC", "KNOB 2 SENDS CC", "KNOB 3 SENDS CC", "KNOB 4 SENDS CC",
                                      "KNOB 5 SENDS CC", "KNOB 6 SENDS CC", "KNOB 7 SENDS CC", "KNOB 8 SENDS CC"};
    static const struct { uint8_t cc; const char *what; } USUAL[] = {
        {1, " MOD"}, {5, " PORTA"}, {7, " VOLUME"}, {10, " PAN"}, {11, " EXPR"}, {71, " RESO"},
        {72, " RELEASE"}, {73, " ATTACK"}, {74, " CUTOFF"}, {75, " DECAY"}, {91, " REVERB"}, {93, " CHORUS"}};
    ppage_t *g = &pg[p & (NPART - 1)][n & 1];
    int k, u;
    g->title = n ? "CC NUMBERS" : "CC";
    for (k = 0; k < 8; k++) {
        pdesc_t *d = &g->p[k];
        int c = ext_cc(p, k);
        d->fmt = PF_INT;
        d->names = 0;
        if (n) {
            d->label = KL[k];
            d->name = KN[k];
            d->id = (uint8_t)(8 + k);
            d->min = 1;
            d->max = 119;
            continue;
        }
        ext_num(lab[p & (NPART - 1)][k], c);
        nm[p & (NPART - 1)][k][0] = 'C';
        nm[p & (NPART - 1)][k][1] = 'C';
        nm[p & (NPART - 1)][k][2] = ' ';
        ext_num(&nm[p & (NPART - 1)][k][3], c);
        for (u = 0; u < (int)(sizeof USUAL / sizeof USUAL[0]); u++)
            if (USUAL[u].cc == c) {
                char *e = nm[p & (NPART - 1)][k];
                int w = 0, j = 0;
                while (e[w])
                    w++;
                while (USUAL[u].what[j] && w < 23)
                    e[w++] = USUAL[u].what[j++];
                e[w] = 0;
            }
        d->label = lab[p & (NPART - 1)][k];
        d->name = nm[p & (NPART - 1)][k];
        d->id = (uint8_t)k;
        d->min = 0;
        d->max = 127;
    }
    return g;
}

static void ext_off(int p)
{
    int n;
    for (n = 0; n < 128; n++)
        if (ext_held[p][n >> 3] & (1u << (n & 7)))
            midi_send(0x80 | ext_ch(p), n, 0);
    lp_memset(ext_held[p], 0, sizeof ext_held[p]);
}

int synth_npresets(int eng)
{
    if (eng >= ENG_X0 && eng < ENG_COUNT)
        return XE(eng)->npre;
    return eng == ENG_VA ? VA_NPRESET : eng == ENG_KEYS ? KEYS_NPRESET : eng == ENG_EXT ? 16 : KIT_COUNT;
}
const char *synth_engine_name(int eng)
{
    if (eng >= ENG_X0 && eng < ENG_COUNT)
        return XE(eng)->name;
    return eng == ENG_VA ? "VA" : eng == ENG_KEYS ? "KEYS" : eng == ENG_EXT ? "EXT" : "DRUMS";
}
const char *synth_preset_name(int eng, int pr)
{
    if (eng == ENG_VA)
        return VA_PRESETS[lp_clamp(pr, 0, VA_NPRESET - 1)].name;
    if (eng == ENG_KEYS)
        return KEYS_PRESETS[lp_clamp(pr, 0, KEYS_NPRESET - 1)].name;
    if (eng == ENG_EXT)
        return N_EXT_CH[pr & 15];
    if (eng >= ENG_X0 && eng < ENG_COUNT)
        return XE(eng)->presets[lp_clamp(pr, 0, XE(eng)->npre - 1)].name;
    return N_DRUMKIT[lp_clamp(pr, 0, KIT_COUNT - 1)];
}
int synth_engine(int p) { return part[p].eng; }
int synth_preset(int p) { return part[p].preset; }
int synth_user(int p) { return part[p].user; }
void synth_set_user(int p, int u) { part[p].user = (uint8_t)u; }
int synth_nparams(int eng) { return eng == ENG_VA ? VA_COUNT : eng == ENG_KEYS ? KY_COUNT : 0; }

/* INIT (5 Dec): the last preset of the VA's and the DX7 keys' tables (the sessions' preset numbers unchanged), listed
 * first on the PATCH page; -1 for a kit or a MIDI channel */
int synth_init_preset(int eng) { return eng == ENG_VA || eng == ENG_KEYS ? synth_npresets(eng) - 1 : -1; }

/* a user patch (OP_UPATCH: audio context): its engine, the preset it was built on, then its parameters as saved */
void synth_load_user(int p, int eng, int base, const uint8_t *prm, int slot)
{
    int k, n = synth_nparams(eng);
    if (part[p].eng != eng)
        synth_set_engine(p, eng);
    synth_load_preset(p, base);
    for (k = 0; k < n; k++)
        synth_set_param(p, k, prm[k]);
    part[p].user = (uint8_t)(slot + 1);
}
int synth_send(int p, int which)
{
    return which && part[p].eng == ENG_DRUMS ? trk[p].p[SP_E6] : part[p].send[which & 1];
}
int synth_param(int p, int id)
{
    if (id == FX_REV || id == FX_DLY)
        return synth_send(p, id - FX_REV);
    if (id == FX_PAN)
        return part[p].pan;
    if (id == FX_DUCK)
        return part[p].duck;
    if (id == FX_MOD)
        return part[p].msend;
    if (id == FX_VEL)
        return part[p].vamt;
    if (id >= FX_LOW && id <= FX_LAST)
        return part[p].ins[id - FX_LOW];
    if (id >= SP_SLOT0)
        return dpart[p].sp[((id - SP_SLOT0) / DS_COUNT) & (NSLOT - 1)][(id - SP_SLOT0) % DS_COUNT];
    return id >= 0 && id < SP_COUNT ? trk[p].p[id] : 0;
}
int synth_level(int p) { return part[p].level; }
int synth_peak(int p) { return part[p].peak; }

int synth_npages(int p) { return part[p].eng == ENG_VA ? 4 : 2; }
int synth_bass(int p) { return part[p].eng == ENG_VA && part[p].preset <= VP_WOBBLE; }

int synth_kit_hand(int p) { return part[p].eng == ENG_DRUMS && trk[p].p[SP_E0] == KIT_PERC; }

int synth_piano_partials(int p)
{
    piano_part_t *pp;
    int j, n = 0, fr = 0, fading = 0;
    uint8_t h;
    if (p < 0 || p >= NPART || part[p].eng != ENG_PIANO)
        return 0;
    pp = piano_of(p);
    for (j = 0; j < PN_NV; j++)
        if (pp->v[j].live)
            for (h = pp->v[j].head; h != PN_NONE && n <= PN_POOL; h = pp->q[h].next) {
                n++;
                fading += pp->q[h].rsv;
            }
    for (h = pp->free; h != PN_NONE && fr <= PN_POOL; h = pp->q[h].next)
        fr++;
    return n + fr == PN_POOL && fr == pp->nfree && fading == pp->nfading ? n : -1;
}

int synth_voices(int p)
{
    if (part[p].eng >= ENG_X0)
        return XE(part[p].eng)->voices(p);
    return part[p].eng == ENG_VA ? va_voices(p) : part[p].eng == ENG_KEYS ? keys_voices(p)
         : part[p].eng == ENG_DRUMS ? drum_voices(p) : 0;
}
int synth_voice_state(int p, int k, int *note, int *gate, int *stage, int *pitch16)
{
    const va_voice_t *v = &va_of(p)->v[k % NVOICE];
    *note = v->note;
    *gate = v->gate;
    *stage = v->stage;
    *pitch16 = v->pcur >> 8;
    return v->active;
}

/* the drum SOUND page: the eight parameters of the sound being edited (its extra named by what it plays) */
static const ppage_t *drum_sound_page(int p)
{
    static const char *const LBL[DS_COUNT] = {"TUNE", "DCAY", "TONE", 0, "DRV", "LVL", "PAN", "REV"};
    static const char *const NAME[DS_COUNT] = {"TUNE", "DECAY", "TONE", 0, "DRIVE", "LEVEL", "PAN", "REVERB SEND"};
    static const uint8_t FMT[DS_COUNT] = {PF_SEMI, PF_BIP, PF_BIP, PF_BIP, PF_PCT, PF_PCT, PF_PAN, PF_PCT};
    ppage_t *pg = &page_sound[p];
    int s = dpart[p].edit, k;
    uint32_t ty = kit_slot(trk[p].p[SP_E0], s).type;
    pg->title = "SOUND";
    for (k = 0; k < DS_COUNT; k++) {
        pdesc_t *d = &pg->p[k];
        d->label = LBL[k] ? LBL[k] : slot_extra_of(ty, 0);
        d->name = NAME[k] ? NAME[k] : slot_extra_of(ty, 1);
        d->id = (uint8_t)DSLOT_ID(s, k);
        d->min = 0;
        d->max = 127;
        d->fmt = FMT[k];
        d->names = 0;
    }
    return pg;
}

const ppage_t *synth_page(int p, int n)
{
    if (part[p].eng == ENG_VA)
        return &PAGES_VA[lp_clamp(n, 0, 3)];
    if (part[p].eng == ENG_KEYS)
        return &PAGES_KEYS[lp_clamp(n, 0, 1)];
    if (part[p].eng == ENG_EXT)
        return ext_page(p, n);
    if (part[p].eng >= ENG_X0)
        return &XE(part[p].eng)->pages[lp_clamp(n, 0, 1)];
    return n ? &PAGE_KIT : drum_sound_page(p);
}

const char *synth_drum_name(int p, int slot) { return kit_slot(trk[p].p[SP_E0], slot).name; }
void synth_set_edit_slot(int p, int slot) { dpart[p].edit = (uint8_t)(slot & (NSLOT - 1)); }
int synth_edit_slot(int p) { return dpart[p].edit; }

void synth_all_off(int p)
{
    if (part[p].eng == ENG_VA)
        va_all_off(p);
    else if (part[p].eng == ENG_KEYS)
        keys_all_off(p);
    else if (part[p].eng == ENG_EXT)
        ext_off(p);
    else if (part[p].eng >= ENG_X0)
        XE(part[p].eng)->all_off(p);
}

void synth_set_engine(int p, int eng)
{
    if (part[p].eng == ENG_EXT)
        ext_off(p);                                  /* nothing left sounding outside */
    part[p].eng = (uint8_t)lp_clamp(eng, 0, ENG_COUNT - 1);
    eng_reset(p);
    synth_load_preset(p, 0);
    if (part[p].eng == ENG_EXT) {                    /* (a new External track: the standard CC numbers) */
        int k;
        for (k = 0; k < 8; k++)
            trk[p].p[8 + k] = EXT_CC[k];
    }
}

void synth_load_preset(int p, int pr)
{
    track_t *t = &trk[p];
    part_t *pt = &part[p];
    pr = lp_clamp(pr, 0, synth_npresets(pt->eng) - 1);
    if (pt->eng == ENG_EXT)
        ext_off(p);
    pt->preset = (uint8_t)pr;
    pt->user = 0;
    if (pt->eng == ENG_EXT) {                        /* another channel: its CC numbers stay */
        int16_t keep[8];
        lp_memcpy(keep, &t->p[8], sizeof keep);
        lp_memset(t->p, 0, sizeof t->p);
        lp_memcpy(&t->p[8], keep, sizeof keep);
    } else {
        lp_memset(t->p, 0, sizeof t->p);
    }
    if (pt->eng == ENG_VA) {                         /* (VA and KEYS start at half their presets' volume: they sat
                                                      * ~6 dB over the drums on the keyboard, 2 Dec; the balance
                                                      * among presets stays, and SHIFT + knob 2 has room to go up) */
        va_load_preset(p, pr);
        t->p[VA_VOL] = (int16_t)(t->p[VA_VOL] / 2);
    } else if (pt->eng == ENG_KEYS) {
        keys_load_preset(p, pr);
        t->p[KY_VOL] = (int16_t)(t->p[KY_VOL] / 2);
    } else if (pt->eng >= ENG_X0) {                  /* (their presets: the knobs as they sound) */
        int k;
        XE(pt->eng)->all_off(p);
        for (k = 0; k < XP_COUNT; k++)
            t->p[k] = XE(pt->eng)->presets[pr].knob[k];
    } else if (pt->eng == ENG_EXT) {                 /* another channel: what sounds on the old one stops */
        static const uint8_t def[8] = {64, 64, 64, 64, 64, 0, 0, 64};
        int k;
        for (k = 0; k < 8; k++)
            t->p[k] = def[k];
    } else {
        t->p[SP_E0] = (int16_t)pr;                   /* the kit */
        t->p[SP_E1] = t->p[SP_E2] = 64;
        t->p[SP_VOL] = 100;
        drum_init_part(p);
    }
}

void synth_copy(int s, int d)
{
    int k;
    if (s == d)
        return;
    synth_all_off(d);
    part[d].eng = part[s].eng;
    eng_reset(d);
    synth_load_preset(d, part[s].preset);
    lp_memcpy(trk[d].p, trk[s].p, sizeof trk[d].p);
    lp_memcpy(dpart[d].sp, dpart[s].sp, sizeof dpart[d].sp);
    dpart[d].edit = dpart[s].edit;
    for (k = 0; k < NSLOT; k++)
        dpart[d].L[k].key.type = 0xFF;               /* the drum voices set up again from the copied values */
    part[d].send[0] = part[s].send[0];
    part[d].send[1] = part[s].send[1];
    part[d].pan = part[s].pan;
    part[d].duck = part[s].duck;
    part[d].msend = part[s].msend;
    part[d].vamt = part[s].vamt;
    lp_memcpy(part[d].ins, part[s].ins, sizeof part[d].ins);
    part[d].ins_on = part[s].ins_on;
    part[d].level = part[s].level;
}

void synth_set_param(int p, int id, int v)
{
    if (id == FX_REV || (id == FX_DLY && part[p].eng != ENG_DRUMS)) {
        part[p].send[id - FX_REV] = (uint8_t)lp_clamp(v, 0, 127);
        return;
    }
    if (id == FX_PAN) {
        part[p].pan = (uint8_t)lp_clamp(v, 0, 127);
        return;
    }
    if (id == FX_DUCK) {
        part[p].duck = (uint8_t)lp_clamp(v, 0, 127);
        return;
    }
    if (id == FX_MOD) {
        part[p].msend = (uint8_t)lp_clamp(v, 0, 127);
        return;
    }
    if (id == FX_VEL) {
        part[p].vamt = (uint8_t)lp_clamp(v, 0, 127);
        return;
    }
    if (id >= FX_LOW && id <= FX_LAST) {
        int k;
        part[p].ins[id - FX_LOW] = (uint8_t)lp_clamp(v, 0, 127);
        part[p].ins_on = 0;
        for (k = 0; k < 8; k++)
            part[p].ins_on |= part[p].ins[k] != TF_NEUTRAL[k];
        return;
    }
    if (id == FX_DLY)
        id = SP_E6;                                  /* a kit's delay send is its DLY knob */
    if (id >= SP_SLOT0) {                            /* a drum sound's parameter */
        int s = ((id - SP_SLOT0) / DS_COUNT) & (NSLOT - 1), k = (id - SP_SLOT0) % DS_COUNT;
        dpart[p].sp[s][k] = (uint8_t)lp_clamp(v, 0, 127);
        return;
    }
    if (id < 0 || id >= SP_COUNT)
        return;
    if (part[p].eng == ENG_EXT) {                    /* a knob: its CC, when it changes */
        if (id < 8) {
            v = lp_clamp(v, 0, 127);
            if (v != trk[p].p[id])
                midi_send(0xB0 | ext_ch(p), ext_cc(p, id), v);
            trk[p].p[id] = (int16_t)v;
        } else if (id < 16) {                        /* a knob's CC number (0: the standard one) */
            trk[p].p[id] = (int16_t)(v >= 1 && v <= 119 ? v : EXT_CC[id - 8]);
        }
        return;
    }
    if (part[p].eng == ENG_VA || part[p].eng == ENG_KEYS || part[p].eng >= ENG_X0) {   /* ids: their pages' order */
        const pdesc_t *d;
        if ((part[p].eng == ENG_KEYS && id >= KY_COUNT) || (part[p].eng >= ENG_X0 && id >= XP_COUNT))
            return;
        d = part[p].eng == ENG_VA ? &PAGES_VA[id >> 3].p[id & 7] : part[p].eng == ENG_KEYS
          ? &PAGES_KEYS[id >> 3].p[id & 7] : &XE(part[p].eng)->pages[id >> 3].p[id & 7];
        trk[p].p[id] = (int16_t)lp_clamp(v, d->min, d->max);
        return;
    }
    if (id == SP_E0) {                        /* another kit: its sounds' parameters from their design */
        v = lp_clamp(v, 0, KIT_COUNT - 1);
        if (v != trk[p].p[SP_E0]) {
            trk[p].p[SP_E0] = (int16_t)v;
            part[p].preset = (uint8_t)v;
            drum_reset_sounds(p);
        }
        return;
    }
    trk[p].p[id] = (int16_t)lp_clamp(v, 0, 127);
}

void synth_set_level(int p, int v)
{
    v = lp_clamp(v, 0, 127);
    if (part[p].eng == ENG_EXT && v != part[p].level)
        midi_send(0xB0 | ext_ch(p), 7, v);          /* the fader: CC 7 volume */
    part[p].level = (uint8_t)v;
}
void synth_set_mute_live(int p, int on) { part[p].mute_live = (uint8_t)(on != 0); }
void synth_set_click_level(int v) { click_level = lp_clamp(v, 0, 127); }
void synth_set_usb_click(int on) { click_usb = (uint8_t)(on != 0); }
void synth_bend(int p, int v14)
{
    v14 = lp_clamp(v14, 0, 16383);
    part[p].bend16 = ((v14 - 8192) * 32) / 8192;     /* +-2 semitones */
    if (part[p].eng == ENG_EXT)
        midi_send(0xE0 | ext_ch(p), v14 & 127, v14 >> 7);
}
void synth_press(int p, int v)
{
    part[p].press = lp_clamp(v, 0, 127);
    if (part[p].eng == ENG_EXT)
        midi_send(0xD0 | ext_ch(p), part[p].press, 0);
}

void synth_init(void)
{
    /* (13 Dec) a track an engine to start with: the kits, the VA's bass, the DX7's piano, the string machine's pad,
     * the wavetable's lead, the plucked engine's guitar, the organ (was: VA on five) */
    static const uint8_t def_eng[NPART] = {ENG_DRUMS, ENG_DRUMS, ENG_VA, ENG_KEYS, ENG_STRINGS, ENG_WAVE, ENG_PLUCK,
                                           ENG_ORGAN};
    static const uint8_t def_pre[NPART] = {KIT_BASIC, KIT_PERC, VP_FAT_BASS, 0 /* TINE EP */, 0 /* SOLINA */,
                                           2 /* SYNC LEAD */, 2 /* ELECTRIC */, 0 /* JAZZ */};
    static const uint8_t def_send[NPART][2] = {{0, 0}, {12, 0}, {0, 0}, {28, 0}, {36, 0}, {24, 30}, {18, 24}, {20, 0}};
    static const uint8_t def_fx[FXG_COUNT] = {64, 72, 7, 45, 0, 100, 0, 0, 56, 0, 40, 64, 0};   /* 2.2 s, a little dark,
                                     * 1/8D, 35 %; the sidechain: the kick, ~150 ms; a chorus at ~1 Hz, half deep */
    int p;
    lp_memset(trk, 0, sizeof trk);
    lp_memset(part, 0, sizeof part);
    for (p = 0; p < NPART; p++) {
        drum_init_part(p);
        part[p].eng = def_eng[p];
        eng_reset(p);
        synth_load_preset(p, def_pre[p]);
        part[p].level = 100;
        part[p].send[0] = def_send[p][0];
        part[p].send[1] = def_send[p][1];
        part[p].pan = 64;
        part[p].vamt = 127;
        lp_memcpy(part[p].ins, TF_NEUTRAL, sizeof part[p].ins);
    }
    lp_memcpy(fxg, def_fx, sizeof fxg);
    fx_reset();
    md_reset();
}

/* -------------------------------------------------------------- the API --- */
void synth_note(int p, int note, int vel, int on)
{
    if (on && vel > 0 && part[p].vamt < 127)         /* (17 Dec) the track's velocity: toward 100 as far as it says */
        vel = lp_clamp(100 + (vel - 100) * part[p].vamt / 127, 1, 127);
    if (on && vel > 0 && (fxg[FXG_SCSRC] ? fxg[FXG_SCSRC] == p + 1
                          : part[p].eng == ENG_DRUMS && ((note - 36) % NSLOT + NSLOT) % NSLOT == 0 && !synth_kit_hand(p)))
        sc_trig = 1;                                 /* the sidechain: its source played (the kick: a kit's first sound) */
    if (part[p].eng == ENG_EXT) {
        note &= 127;
        if (on) {
            midi_send(0x90 | ext_ch(p), note, lp_clamp(vel, 1, 127));
            ext_held[p][note >> 3] |= (uint8_t)(1u << (note & 7));
        } else if (ext_held[p][note >> 3] & (1u << (note & 7))) {
            midi_send(0x80 | ext_ch(p), note, 0);
            ext_held[p][note >> 3] &= (uint8_t)~(1u << (note & 7));
        }
        return;
    }
    if (part[p].eng == ENG_DRUMS) {
        if (on)
            drum_hit(p, ((note - 36) % NSLOT + NSLOT) % NSLOT, vel);
        return;
    }
    if (part[p].eng >= ENG_X0)
        XE(part[p].eng)->note(p, note, vel, on);
    else if (part[p].eng == ENG_KEYS)
        keys_note(p, note, vel, on);
    else
        va_note(p, note, vel, on);
}

void synth_mod(int p, int v)
{
    part[p].mod = lp_clamp(v, 0, 127);
    if (part[p].eng == ENG_EXT)
        midi_send(0xB0 | ext_ch(p), 1, part[p].mod);
}
void out_mod(int trk_i, int value) { synth_mod(trk_i, value); }

/* the looper's outputs */
void out_note(int trk_i, int note, int vel, int on) { synth_note(trk_i, note, vel, on); }
void out_param(int trk_i, int id, int value) { synth_set_param(trk_i, id, value); }
void out_bend(int trk_i, int value14) { synth_bend(trk_i, value14); }
void out_press(int trk_i, int value) { synth_press(trk_i, value); }
void out_all_off(int trk_i) { synth_all_off(trk_i); }

/* (new) a part's sound as a value, to keep: everything synth_copy copies but the level (the fader is the mix's, not
 * the instrument's) */
typedef char snd_p_fits[sizeof(trk[0].p) == sizeof(((snd_t *)0)->p) ? 1 : -1];
typedef char snd_sp_fits[sizeof(dpart[0].sp) == sizeof(((snd_t *)0)->sp) ? 1 : -1];
void out_snap(int s, snd_t *o)
{
    lp_memset(o, 0, sizeof *o);                      /* (no stray padding: two snapshots of one sound are equal) */
    o->eng = part[s].eng;
    o->preset = part[s].preset;
    o->user = part[s].user;
    o->edit = dpart[s].edit;
    o->send[0] = part[s].send[0];
    o->send[1] = part[s].send[1];
    o->pan = part[s].pan;
    o->duck = part[s].duck;
    o->msend = part[s].msend;
    o->vamt = part[s].vamt;
    o->ins_on = part[s].ins_on;
    lp_memcpy(o->ins, part[s].ins, sizeof o->ins);
    lp_memcpy(o->p, trk[s].p, sizeof o->p);
    lp_memcpy(o->sp, dpart[s].sp, sizeof o->sp);
}

void out_unsnap(int d, const snd_t *o)
{
    int k;
    synth_all_off(d);
    part[d].eng = o->eng;
    eng_reset(d);
    synth_load_preset(d, o->preset);
    part[d].user = o->user;
    lp_memcpy(trk[d].p, o->p, sizeof trk[d].p);
    lp_memcpy(dpart[d].sp, o->sp, sizeof dpart[d].sp);
    dpart[d].edit = o->edit;
    for (k = 0; k < NSLOT; k++)
        dpart[d].L[k].key.type = 0xFF;               /* the drum voices set up again from the values */
    part[d].send[0] = o->send[0];
    part[d].send[1] = o->send[1];
    part[d].pan = o->pan;
    part[d].duck = o->duck;
    part[d].msend = o->msend;
    part[d].vamt = o->vamt;
    lp_memcpy(part[d].ins, o->ins, sizeof part[d].ins);
    part[d].ins_on = o->ins_on;
}
void out_click(int accent)
{
    click_amp = 65536;
    click_k = half_life_k(blocks_of_ms(14));
    click_inc = hz_inc(accent ? 1760 : 1175);
    click_ph = 0;
}


/* a part with no voice whose output has been exactly 0 for PART_REST blocks sleeps until a voice starts: its
 * DC blockers, the KEYS chorus's line (512 samples) and a kit's bus have settled to 0 by then, so skipping it
 * changes nothing that is heard (what an idle part cost: ~a third of the CPU with nothing playing) */
#define PART_REST 32
static int part_has_voice(int p)
{
    int k;
    if (part[p].eng == ENG_VA) {
        const va_part_t *vp = va_of(p);
        for (k = 0; k < NVOICE; k++)
            if (vp->v[k].active)
                return 1;
    } else if (part[p].eng == ENG_KEYS) {
        return keys_voices(p) != 0;
    } else if (part[p].eng >= ENG_X0) {
        return XVOICES[part[p].eng - ENG_X0](p) != 0;
    } else {
        const dpart_t *d = &dpart[p];
        for (k = 0; k < NSLOT; k++)
            if (d->L[k].ut ? d->L[k].h.live || d->L[k].h.trig : d->L[k].v.live || d->L[k].v.trig)
                return 1;
    }
    return 0;
}

/* what each part has cost of late, in the timer's ticks, smoothed over 8 blocks (written by the core that rendered it,
 * read by split_parts): its engine's work a voice (a kit: the whole kit) and its mixing. Seeded when a part's engine
 * starts from the CPU page (build 15, 4 Dec): a VA voice ~2.7 % of a block, a KEYS voice ~4.2 %, an awake kit ~3.7 %,
 * a part's mixing ~1 % */
static int32_t cost_voice[NPART], cost_mix[NPART];
static uint8_t cost_eng[NPART];                         /* the engine they are of, + 1 (0: not yet seeded) */
typedef char cost_q12_covers_nvoice[NVOICE <= 8 ? 1 : -1];   /* (render_part's table: 4096 / n up to 8 voices) */
#define COST_TICKS(tenths) ((int32_t)((tenths) * SYNTH_PROF_BLOCK_TICKS / 1000u))

static void cost_seed(int p)
{
    int e = part[p].eng;
    if (cost_eng[p] == e + 1)
        return;
    cost_eng[p] = (uint8_t)(e + 1);
    cost_voice[p] = e == ENG_VA ? COST_TICKS(27) : e == ENG_KEYS ? COST_TICKS(42)
                  : e >= ENG_X0 ? COST_TICKS(XENG[e - ENG_X0].cost) : COST_TICKS(37);
    cost_mix[p] = COST_TICKS(10);
}

/* one part's block into a mix (its sends into the mix's buses): either core's, two parts never share anything here
 * (each engine's state is its part's; fm6's buses on the stack) */
typedef struct {
    int32_t mixl[LP_BLOCK], mixr[LP_BLOCK], rev_in[LP_BLOCK], dly_in[LP_BLOCK], mod_in[LP_BLOCK];
    uint32_t t_mix, t_parts;     /* (the CPU measure: this mix's mixing and its parts' rendering) */
} mixctx_t;

int synth_sc_pull(void) { return sc_r1 >> 7; }

#include "trackfx.inc"
static void (*volatile const TRACKFX)(int, int32_t *, int32_t *) = track_fx;   /* (from RAM to flash) */
int synth_track_comp(int p) { return p >= 0 && p < NPART && part[p].ins[7] ? tfx[p].red : 0; }

static void sc_step(void)
{
    int32_t r = sc_r1;
    if (sc_trig) {
        sc_trig = 0;
        sc_att = 1;
    }
    if (sc_att) {                                /* down in 3 blocks */
        r += 11000;
        if (r >= 32767) {
            r = 32767;
            sc_att = 0;
            sc_x = 0;
        }
    } else if (r > 0) {                          /* up: an S-curve over the release */
        int32_t ms = (30 * xe_exp2q8(fxg[FXG_SCREL] * 10)) >> 8, s;   /* 30 ms x 2^(0..5) */
        sc_x += 47554 / (ms > 1 ? ms : 1);
        if (sc_x >= 65536) {
            r = 0;
        } else {
            int64_t x = sc_x, x2 = (x * x) >> 16;
            s = (int32_t)((x2 * (3 * 65536 - 2 * x)) >> 16);           /* smoothstep, Q16 */
            r = 32767 - (int32_t)(((int64_t)s * 32767) >> 16);
        }
    }
    sc_r1 = r;
}

static __attribute__((noinline)) void render_part(int p, mixctx_t *mx)
{
    int32_t bl[LP_BLOCK], br[LP_BLOCK], rv[LP_BLOCK];
    int i;
    uint32_t tp, tq, tfx = 0;
    part_t *pt = &part[p];
    int32_t g, g0, pk = 0, rs = synth_send(p, 0), ds = synth_send(p, 1), dr = 0, nv = 1;
    if (pt->eng == ENG_EXT) {                /* its sound is elsewhere */
        pt->peak = 0;
        return;
    }
    if (pt->qeng != pt->eng) {
        pt->qeng = pt->eng;
        pt->quiet = 0;
    }
    if (!part_has_voice(p)) {
        if (pt->quiet >= PART_REST) {        /* asleep */
            pt->peak = 0;
            return;
        }
    } else
        pt->quiet = 0;
    tp = PROF_NOW();
    lp_memset(bl, 0, sizeof bl);
    lp_memset(br, 0, sizeof br);
    if (pt->eng == ENG_VA) {
        const va_part_t *vp = va_of(p);
        for (nv = 0, i = 0; i < NVOICE; i++)
            nv += vp->v[i].active;
        prof.vox[p] += nv;
        va_render(p, bl, br);
    } else if (pt->eng == ENG_KEYS) {
        const keys_part_t *kp = keys_of(p);
        for (nv = 0, i = 0; i < NVOICE; i++)
            nv += kp->live[i];
        prof.vox[p] += nv;
        keys_render(p, bl, br);
    } else if (pt->eng >= ENG_X0) {
        nv = XVOICES[pt->eng - ENG_X0](p);
        prof.vox[p] += nv;
        XRENDER[pt->eng - ENG_X0](p, bl, br);
    } else {
        lp_memset(rv, 0, sizeof rv);
        dr = drum_render(p, bl, br, rv);     /* 1: a sound sent some to the reverb (its own REV) */
    }
    tq = PROF_NOW();
    prof.t[PR_PART0 + p] += tq - tp;
    cost_seed(p);
    if (PROF_LIVE && nv > 0 && nv <= NVOICE) {   /* a voice's share: 4096 / n, no divide (a call into flash) */
        static const uint16_t q12[9] = {0, 4096, 2048, 1365, 1024, 819, 683, 585, 512};
        int32_t per = (int32_t)(((tq - tp) * (uint32_t)q12[nv]) >> 12);
        cost_voice[p] += (per - cost_voice[p]) >> 3;
    }
    if (pt->ins_on) {                            /* its own effects, before its fader (the CPU page: the track's row) */
        TRACKFX(p, bl, br);
        tfx = PROF_NOW() - tq;
        prof.t[PR_PART0 + p] += tfx;
    }
    g = (pt->level * pt->level) * trk[p].p[pt->eng == ENG_VA ? VA_VOL : pt->eng == ENG_KEYS ? KY_VOL : SP_VOL] / 127;
    if (pt->mute_live)
        g = 0;
    if (pt->duck)                                /* the sidechain's pull, as much as its DUCK says */
        g = (int32_t)(((int64_t)g * (32768 - ((pt->duck * 258 * (sc_r1 >> 3)) >> 12))) >> 15);
    g0 = pt->glast;                              /* (the block ramps from the last one's gain: no steps) */
    pt->glast = g;
    {
        int32_t any = 0;
        for (i = 0; i < LP_BLOCK; i++)
            any |= bl[i] | br[i] | (dr ? rv[i] : 0);
        if (any)
            pt->quiet = 0;
        else if (pt->quiet < PART_REST)
            pt->quiet++;
        if (!any) {                          /* nothing to mix */
            pt->peak = pt->peak - (pt->peak >> 4) - 1;
            if (pt->peak < 0)
                pt->peak = 0;
            return;
        }
    }
    {   /* the fader into the mix; the sends after, each its own loop only when on (the same sums: no choice made a
         * sample; a part's block reused for the sends: bl/br hold the faded signal) */
        int32_t *ml = mx->mixl, *mr = mx->mixr, pl = 0, pr = 0, pw = 0, pn = pt->pan != 64;
        if (pn) {   /* the pan (10 Dec): the middle (L + R) / 2 placed at constant power, 1 and 1 at the centre (cos and
                     * sin x sqrt 2), the sides (L - R) / 2 narrowed as it goes out (a stereo sound pans whole) */
            int32_t q = lp_clamp(pt->pan, 1, 127) - 1;   /* 0 .. 126 */
            uint32_t a = (uint32_t)q * (0x40000000u / 126u);
            pl = (int32_t)(((int64_t)sine_i(a + 0x40000000u) * 46341) >> 15);   /* Q15 */
            pr = (int32_t)(((int64_t)sine_i(a) * 46341) >> 15);
            pw = 32768 - (q > 63 ? q - 63 : 63 - q) * 520;
        }
        /* (bl: then the middle for the sends. A block at a steady gain, most of them, without the ramp; a panned one
         * as one 2 x 2 of fader and pan: l = (L (pl + pw) + R (pl - pw)) g / 2, r = (L (pr - pw) + R (pr + pw)) g / 2) */
        if (g == g0 && !pn) {
            for (i = 0; i < LP_BLOCK; i++) {
                int32_t l = (int32_t)(((int64_t)bl[i] * g) >> 14), r = (int32_t)(((int64_t)br[i] * g) >> 14);
                int32_t al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
                if (al > pk)
                    pk = al;
                if (ar > pk)
                    pk = ar;
                ml[i] += l;
                mr[i] += r;
                bl[i] = ((l >> 1) + (r >> 1)) >> 1;
            }
        } else if (g == g0) {
            int32_t ca = (int32_t)(((int64_t)g * (pl + pw)) >> 14), cb = (int32_t)(((int64_t)g * (pl - pw)) >> 14);
            int32_t cc = (int32_t)(((int64_t)g * (pr - pw)) >> 14), cd = (int32_t)(((int64_t)g * (pr + pw)) >> 14);
            for (i = 0; i < LP_BLOCK; i++) {
                int32_t l = (int32_t)(((int64_t)bl[i] * ca + (int64_t)br[i] * cb) >> 16);
                int32_t r = (int32_t)(((int64_t)bl[i] * cc + (int64_t)br[i] * cd) >> 16);
                int32_t al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
                if (al > pk)
                    pk = al;
                if (ar > pk)
                    pk = ar;
                ml[i] += l;
                mr[i] += r;
                bl[i] = ((l >> 1) + (r >> 1)) >> 1;
            }
        } else {
            for (i = 0; i < LP_BLOCK; i++) {
                int32_t gi = g0 + (((g - g0) * i) >> 5);
                int32_t l = (int32_t)(((int64_t)bl[i] * gi) >> 14), r = (int32_t)(((int64_t)br[i] * gi) >> 14);
                if (pn) {
                    int32_t m = (l >> 1) + (r >> 1), sd = (int32_t)(((int64_t)((l >> 1) - (r >> 1)) * pw) >> 15);
                    l = (int32_t)(((int64_t)m * pl) >> 15) + sd;
                    r = (int32_t)(((int64_t)m * pr) >> 15) - sd;
                }
                int32_t al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
                if (al > pk)
                    pk = al;
                if (ar > pk)
                    pk = ar;
                ml[i] += l;
                mr[i] += r;
                bl[i] = ((l >> 1) + (r >> 1)) >> 1;
            }
        }
        if (rs || ds || pt->msend) {         /* the sends: after the fader, mono */
            int32_t *ri = mx->rev_in, *di = mx->dly_in, *mi = mx->mod_in, ms = pt->msend;
            for (i = 0; i < LP_BLOCK; i++) {
                int32_t m = bl[i];
                if (rs)
                    ri[i] += (m * rs) >> 6;
                if (ds)
                    di[i] += (m * ds) >> 6;
                if (ms)
                    mi[i] += (m * ms) >> 6;
            }
        }
        if (dr) {
            int32_t *ri = mx->rev_in;
            for (i = 0; i < LP_BLOCK; i++)
                ri[i] += (int32_t)(((int64_t)rv[i] * g) >> 14);
        }
    }
    pk >>= 6;
    if (pk > 255)
        pk = 255;
    pt->peak = pk > pt->peak ? pk : pt->peak - (pt->peak >> 4) - 1;
    if (pt->peak < 0)
        pt->peak = 0;
    {
        uint32_t tm = PROF_NOW() - tq;
        mx->t_mix += tm - tfx;                   /* (its own effects: in its row) */
        if (PROF_LIVE)
            cost_mix[p] += ((int32_t)tm - cost_mix[p]) >> 3;
    }
}

/* the second core (the keyboard's platform: synth_set_second_core): it renders the parts in its mask into c1ctx while
 * core 0 renders the rest; core 0 waits for it, then adds its mix. Without one (the host, the browser, a unit that
 * misread a job: fm1_cpu1.h), core 0 renders every part */
static int (*volatile c2_run)(void (*fn)(uint32_t), uint32_t arg);
static int (*c2_keep)(void (*fn)(uint32_t), uint32_t arg);  /* (the platform's: c2_run when the second core is on) */
static int (*c2_wait)(void);
static mixctx_t c1ctx;

void synth_set_second_core(int (*run)(void (*fn)(uint32_t), uint32_t arg), int (*wait)(void))
{
    c2_wait = wait;
    c2_keep = run;
    c2_run = run;
}

/* the second core off (one core renders every part) or on again (the CPU page's knob 1: a crash at 99 % with two cores,
 * 4 Dec, compared with one); a held core stays off */
void synth_second_core_on(int on)
{
    c2_run = on ? c2_keep : 0;
}

int synth_cores(void) { return c2_run ? 2 : 1; }

static void synth_c1_job(uint32_t mask)            /* (core 1; in RAM: tools/build_fw.py seeds it) */
{
    uint32_t t0 = PROF_NOW();
    int p;
    lp_memset(&c1ctx, 0, sizeof c1ctx);
    for (p = 0; p < NPART; p++)
        if ((mask >> p) & 1u)
            render_part(p, &c1ctx);
    c1ctx.t_parts = PROF_NOW() - t0;
}

/* which parts core 1 takes, so the two finish together: core 0's effects come after both have rendered, not beside
 * (a head start for core 0 left it waiting 4-8 %, the CPU page, 4 Dec). Each part weighed by what it has cost of late
 * (cost_voice: a voice, cost_mix: its mixing) times the voices it has now; the costliest first, each to the core with
 * less so far, then the one move or swap that narrows the gap most (one cost for every voice left core 0 waiting
 * 8.6 % once VA voices got cheaper than KEYS voices, build 15) */
static uint32_t split_parts(void)
{
    int32_t cost[NPART], load0 = 0, load1 = 0, gap, best;
    int p, q, k, bp = -1, bq = -1;
    uint32_t mask = 0, done = 0;
    for (p = 0; p < NPART; p++) {
        part_t *pt = &part[p];
        int n = 0;
        if (pt->eng == ENG_VA) {
            const va_part_t *vp = va_of(p);
            for (k = 0; k < NVOICE; k++)
                n += vp->v[k].active;
        } else if (pt->eng == ENG_KEYS) {
            const keys_part_t *kp = keys_of(p);
            for (k = 0; k < NVOICE; k++)
                n += kp->live[k];
        } else if (pt->eng >= ENG_X0) {
            n = XVOICES[pt->eng - ENG_X0](p);
        } else if (pt->eng == ENG_DRUMS && (pt->quiet < PART_REST || part_has_voice(p)))
            n = 1;
        cost_seed(p);
        cost[p] = n ? n * cost_voice[p] + cost_mix[p] + 1 : 0;
    }
    for (k = 0; k < NPART; k++) {
        int top = -1;
        for (p = 0; p < NPART; p++)
            if (!((done >> p) & 1u) && cost[p] && (top < 0 || cost[p] > cost[top]))
                top = p;
        if (top < 0)
            break;
        done |= 1u << top;
        if (load1 < load0) {
            mask |= 1u << top;
            load1 += cost[top];
        } else
            load0 += cost[top];
    }
    gap = load0 - load1;
    best = gap < 0 ? -gap : gap;
    for (p = 0; p < NPART; p++) {
        int32_t dp, g;
        if (!cost[p])
            continue;
        dp = (mask >> p) & 1u ? 2 * cost[p] : -2 * cost[p];      /* p to the other core: the gap moves by this */
        g = gap + dp;
        if ((g < 0 ? -g : g) < best) {
            best = g < 0 ? -g : g;
            bp = p;
            bq = -1;
        }
        for (q = p + 1; q < NPART; q++) {
            if (!cost[q] || ((mask >> q) & 1u) == ((mask >> p) & 1u))
                continue;
            g = gap + dp + ((mask >> q) & 1u ? 2 * cost[q] : -2 * cost[q]);
            if ((g < 0 ? -g : g) < best) {
                best = g < 0 ? -g : g;
                bp = p;
                bq = q;
            }
        }
    }
    if (bp >= 0)
        mask ^= 1u << bp;
    if (bq >= 0)
        mask ^= 1u << bq;
    return mask;
}

void synth_prof_scan(uint32_t ticks)
{
    prof.t[PR_SCAN] += ticks;
}

void synth_prof_take(synth_prof_t *out)
{
    *out = prof;                                     /* (a block may land between: a block's worth, no matter) */
    prof_clear = 1;
}

void synth_render(int16_t *lr, int frames) { synth_render_dry(lr, 0, frames); }

void synth_render_dry(int16_t *lr, int16_t *dry, int frames)
{
    mixctx_t m0;
    int32_t *mixl = m0.mixl, *mixr = m0.mixr, *rev_in = m0.rev_in, *dly_in = m0.dly_in, clk[LP_BLOCK];
    int f, p, i, ck;
    for (f = 0; f + LP_BLOCK <= frames; f += LP_BLOCK) {
        extern void app_audio_block(void);
        void (*volatile looper_block_fn)(void) = app_audio_block;   /* (a pointer: from RAM to flash, see app.c) */
        uint32_t tb = PROF_NOW(), tp, tq;
        if (prof_clear) {
            lp_memset(&prof, 0, sizeof prof);
            prof_clear = 0;
        }
        looper_block_fn();                           /* the looper and the queued commands, once a block */
        sc_step();
        tp = PROF_NOW();
        prof.t[PR_LOOP] += tp - tb;
        lp_memset(&m0, 0, sizeof m0);
        {   /* the parts: core 1 takes its share (split_parts), core 0 the rest, then waits and adds core 1's mix */
            int (*run)(void (*fn)(uint32_t), uint32_t arg) = c2_run;   /* (once: the CPU page may switch it) */
            uint32_t m1 = run ? split_parts() : 0, tw;
            int on1 = m1 && run(synth_c1_job, m1);
            if (!on1)
                m1 = 0;
            tp = PROF_NOW();
            for (p = 0; p < NPART; p++)
                if (!((m1 >> p) & 1u))
                    render_part(p, &m0);
            tq = PROF_NOW();
            m0.t_parts = tq - tp;
            if (on1) {
                if (c2_wait()) {                     /* it read a wrong job or stalled: it is held, its parts here */
                    c2_run = c2_keep = 0;
                    for (p = 0; p < NPART; p++)
                        if ((m1 >> p) & 1u)
                            render_part(p, &m0);
                } else {
                    for (i = 0; i < LP_BLOCK; i++) {
                        m0.mixl[i] += c1ctx.mixl[i];
                        m0.mixr[i] += c1ctx.mixr[i];
                        m0.rev_in[i] += c1ctx.rev_in[i];
                        m0.dly_in[i] += c1ctx.dly_in[i];
                        m0.mod_in[i] += c1ctx.mod_in[i];
                    }
                    prof.t[PR_C1] += c1ctx.t_parts;
                    prof.t[PR_MIX] += c1ctx.t_mix;
                }
                tw = PROF_NOW();
                prof.t[PR_WAIT] += tw - tq;
            }
            prof.t[PR_MIX] += m0.t_mix;
        }
        fx_buses(rev_in, dly_in, m0.mod_in, mixl, mixr);
        tp = PROF_NOW();
        lp_memset(clk, 0, sizeof clk);
        ck = click_amp > 64;
        if (ck) {                        /* the click: after the effects and the compressor */
            int32_t a0 = click_amp, a1;
            click_amp = (int32_t)(((int64_t)click_amp * click_k) >> 16);
            a1 = click_amp;
            for (i = 0; i < LP_BLOCK; i++) {
                int32_t a = a0 + ((a1 - a0) * i) / LP_BLOCK;
                click_ph += click_inc;
                clk[i] = (((osc_sine(click_ph) * a) >> 17) * click_level / 127) * master_q() >> 12;
            }
        }
        fx_master(mixl, mixr, clk, lr + f * 2, dry ? dry + f * 2 : 0, ck);
        tq = PROF_NOW();
        prof.t[PR_MST] += tq - tp;
        prof.t[PR_TOTAL] += tq - tb;
        if (tq - tb > prof.peak)
            prof.peak = tq - tb;
        prof.blocks++;
    }
}
