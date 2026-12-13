/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the drum engine (included by synth.c after dsp.c).
 *
 * The voices are Felucca's (third_party/felucca-drums/drum_voice.c, Leo Kuroshita, GPL-3.0): damped sines, noise
 * through SVFs, the six-square metal source, voiced by ear, in Felucca's own designs and eight model kits.
 * Loupe adds the kit layer: 16 sounds a kit (one a pad), each its own voice (struck again, it restarts from where
 * it was, without a click), with eight parameters of its own (the spec's drum SOUND page: TUNE DECAY TONE the
 * type's extra DRIVE LEVEL PAN REVERB), and the kit's (KIT page: KIT TUNE DECAY CRUSH COMP SWING LEVEL DELAY).
 * The kit renders in stereo (PAN), then its bus: crush, then a compressor. */
#include "../third_party/felucca-drums/drum_voice.c"
#include "hand.inc"                               /* the PERC kit's hand percussion (5 Dec) */
/* the hand voices' code stays in flash (the render's RAM is full): the render reaches it through these, which the
 * build's RAM set doesn't follow (tools/build_fw.py hot_sections: "or call them through a pointer") */
static void (*volatile const hand_setup_p)(hand_t *, const dv_param_t *) = hand_setup;
static void (*volatile const hand_run_p)(hand_t *, int32_t *, uint32_t) = hand_run;

#define NSLOT 16
enum { DS_TUNE, DS_DECAY, DS_TONE, DS_EXTRA, DS_DRIVE, DS_LEVEL, DS_PAN, DS_REVERB, DS_COUNT };
#define DSLOT_ID(slot, k) (SP_SLOT0 + (slot) * DS_COUNT + (k))

typedef struct {
    uint8_t type;                /* a dv type: Felucca's own (DVT_*) or a model kit's lane (DV_KTYPE) */
    int8_t semis;                /* pitch from the design */
    int8_t dec, tone, extra;     /* offsets from the design */
    uint8_t pan;                 /* the default pan, 64 = centre */
    const char *name;
} dslot_t;

/* the kits: 16 sounds each, in the pads' order. The slots keep a role across kits (0 kick, 1 snare, 2 clap, 3 closed
 * hat, 4 open hat, 5-7 toms, 8 rim, 9 bell, 10 clave, 11 shaker, 12 crash, 13 kick 2, 14 snare 2, 15 the floor tom
 * (9 Dec; a conga before)), so the keys' drum layout (app.c DRUM_KEYS) plays the same role in any kit; PERC fills them
 * with hand percussion */
enum { KIT_BASIC, KIT_PERC, KIT_80, KIT_77, KIT_66, KIT_55, KIT_10, KIT_DEEP, KIT_TIGHT, KIT_COUNT };
static const char *const N_DRUMKIT[KIT_COUNT] = {"BASIC", "PERC", "80", "77", "66", "55", "10", "DEEP", "TIGHT"};
static const uint8_t KIT_MODEL[KIT_COUNT] = {0, 0, 1, 5, 3, 4, 2, 6, 7};   /* drum_voice.c DV_KIT: 80 10 66 55 77 DEEP TIGHT */

static const dslot_t KIT_OWN[NSLOT] = {
    {DVT_PUNCH, 0, 0, 0, 0, 64, "KICK"},
    {DVT_SNARE, 0, 0, 0, 0, 64, "SNARE"},
    {DVT_CLAP, 0, 0, 0, 0, 60, "CLAP"},
    {DVT_HATC, 0, 0, 0, 0, 74, "CL HAT"},
    {DVT_HATO, 0, 0, 0, 0, 74, "OP HAT"},
    {HT_TOM, -5, 10, 0, 0, 50, "LO TOM"},        /* (9 Dec: hand.inc's acoustic toms; the low one rings longer) */
    {HT_TOM, 0, 0, 0, 0, 62, "MID TOM"},
    {HT_TOM, 5, -8, 0, 0, 76, "HI TOM"},
    {DVT_RIM, 0, 0, 0, 0, 58, "RIM"},
    {DVT_BELL, 0, 0, 0, 0, 70, "COWBELL"},
    {DVT_CLAVE, 0, 0, 0, 0, 56, "CLAVE"},
    {DVT_HATC, 7, 30, 40, -30, 80, "SHAKER"},
    {HT_CRASH, 0, 0, 0, 0, 52, "CRASH"},          /* (9 Dec: hand.inc's crash, every kit's) */
    {DVT_ROUND, 0, 0, 0, 0, 64, "KICK 2"},
    {DVT_SNARE, 4, -20, 20, 30, 66, "SNARE 2"},
    {HT_TOM, -9, 16, 0, 0, 40, "FLOOR TOM"},      /* (9 Dec, F on the keys: deeper, longer; a model kit: its tom) */
};
static const dslot_t KIT_HAND[NSLOT] = {      /* (5 Dec: hand.inc's acoustic models; the same sounds, in the same places) */
    {HT_CONGA, -2, 0, 0, 0, 52, "CONGA LO"},
    {HT_CONGA, 3, -6, 4, 0, 76, "CONGA HI"},
    {HT_BONGO, -3, 0, 0, 0, 58, "BONGO LO"},
    {HT_BONGO, 3, -4, 4, 0, 70, "BONGO HI"},
    {HT_TIMBAL, 0, 0, 0, 0, 48, "TIMBAL LO"},
    {HT_TIMBAL, 5, -4, 4, 0, 80, "TIMBAL HI"},
    {HT_COWBELL, 0, 0, 0, 0, 66, "COWBELL"},
    {HT_CLAVE, 0, 0, 0, 0, 60, "CLAVE"},
    {HT_WOOD, 0, 0, 0, 0, 68, "WOODBLOCK"},
    {HT_SHAKER, 0, 0, 0, 0, 84, "SHAKER"},
    {HT_TAMB, 0, 0, 0, 0, 44, "TAMBOURINE"},
    {HT_TRIANGLE, 0, 0, 0, 0, 90, "TRIANGLE"},
    {HT_SPLASH, 0, 0, 0, 0, 40, "SPLASH"},
    {HT_AGOGO, 0, 0, 0, 0, 56, "AGOGO LO"},
    {HT_AGOGO, 5, 0, 0, 0, 72, "AGOGO HI"},
    {HT_CLAP, 0, 0, 0, 0, 64, "CLAP"},
};

static inline __attribute__((always_inline)) dslot_t kit_slot(int kit, int s)   /* (inlined: the RAM set) */
{
    dslot_t d;
    int m;
    kit = lp_clamp(kit, 0, KIT_COUNT - 1);
    s &= NSLOT - 1;
    if (kit == KIT_BASIC)
        return KIT_OWN[s];
    if (kit == KIT_PERC)
        return KIT_HAND[s];
    m = KIT_MODEL[kit];                          /* a model kit: its eight lanes, Felucca's own sounds for the rest */
    d = KIT_OWN[s];
    switch (s) {
    case 0: d.type = DV_KTYPE(m, DV_KICK); break;
    case 1: d.type = DV_KTYPE(m, DV_SNARE); break;
    case 2: d.type = DV_KTYPE(m, DV_CLAP); break;
    case 3: d.type = DV_KTYPE(m, DV_HATC); break;
    case 4: d.type = DV_KTYPE(m, DV_HATO); break;
    case 5: case 6: case 7: d.type = DV_KTYPE(m, DV_TOM); break;
    case 8: d.type = DV_KTYPE(m, DV_RIM); break;
    case 9:
        d.type = DV_KTYPE(m, DV_BELL);
        if (dv_run_type(d.type) == DVT_CYM)
            d.name = "CYMBAL";                   /* (10, 77 and DEEP have a cymbal on that lane) */
        break;
    case 14: d.type = DV_KTYPE(m, DV_SNARE); d.semis = 3; d.dec = -15; d.tone = 0; d.extra = 0; break;
    case 15: d.type = DV_KTYPE(m, DV_TOM); break;   /* (the floor tom: the model's tom, down 9 semitones) */
    default: break;
    }
    return d;
}

/* the extra parameter's name, by what the sound plays (a hand type: its own) */
static const char *slot_extra(int run, int full);
static const char *slot_extra_of(uint32_t type, int full)
{
    return HAND_TYPE(type) ? hand_extra(type, full) : slot_extra((int)dv_run_type(type), full);
}
static const char *slot_extra(int run, int full)
{
    switch (run) {
    case DVT_PUNCH: case DVT_ROUND: return full ? "SNAP" : "SNAP";
    case DVT_SNARE: return full ? "SNAPPY" : "SNAP";
    case DVT_CLAP: return full ? "SPREAD" : "SPRD";
    case DVT_HATC: case DVT_HATO: return full ? "SIZZLE" : "SIZZ";
    case DVT_TOM: case DVT_CONGA: return full ? "BEND" : "BEND";
    case DVT_RIM: case DVT_CLAVE: return full ? "CRACK" : "CRCK";
    default: return full ? "STRIKE" : "STRK";
    }
}

typedef struct {
    dv_param_t key;              /* what the coefficients were set up with (type 0xFF: none yet) */
    union {
        struct {                 /* a drum machine voice */
            dv_coef_t c;
            dv_voice_t v;
            dv_metal_t mb;
        };
        hand_t h;                /* a hand percussion one (the PERC kit) */
    };
    uint8_t ut;                  /* what the union holds: 0 the drum machine's voice, else the hand type */
    int16_t dk[2];               /* the re-strike declick (as Felucca's drum_declick) */
    int32_t velg;                /* the hit's level from its velocity, Q15 */
    int8_t vtone, vdec, vsiz;    /* the hats: the hit's velocity on TONE, DECAY and SIZZLE (drum_hit) */
} dlane_t;

typedef struct {
    uint8_t sp[NSLOT][DS_COUNT]; /* each sound's parameters, 0..127 */
    dlane_t L[NSLOT];
    uint8_t edit;                /* the sound the SOUND page shows */
    int32_t comp_g;              /* the compressor's gain, Q15 */
    int32_t hold_l, hold_r;      /* crush: the held sample */
    uint8_t hold_n;
} dpart_t;

static dpart_t dpart[NPART] LP_BIG;

static void drum_reset_sounds(int p)
{
    dpart_t *d = &dpart[p];
    int s;
    for (s = 0; s < NSLOT; s++) {
        dslot_t def = kit_slot(trk[p].p[SP_E0], s);
        d->sp[s][DS_TUNE] = 64;
        d->sp[s][DS_DECAY] = 64;
        d->sp[s][DS_TONE] = 64;
        d->sp[s][DS_EXTRA] = 64;
        d->sp[s][DS_DRIVE] = 0;
        d->sp[s][DS_LEVEL] = 100;
        d->sp[s][DS_PAN] = def.pan;
        d->sp[s][DS_REVERB] = (uint8_t)(HAND_TYPE(def.type) ? 12                   /* hand percussion: a room */
                                        : s == 1 || s == 2 || s == 14 ? 22 : (s >= 5 && s <= 7) || s == 15 ? 12 : 0);   /* snares, clap, toms */
        d->L[s].key.type = 0xFF;
    }
}

static void drum_init_part(int p)
{
    lp_memset(&dpart[p], 0, sizeof dpart[p]);
    dpart[p].comp_g = 32768;
    drum_reset_sounds(p);
}

/* a hit: the sound's own voice, from where it was (a closed hat chokes the open ones) */
static void drum_hit(int p, int s, int vel)
{
    dpart_t *d = &dpart[p];
    dslot_t def = kit_slot(trk[p].p[SP_E0], s);
    uint32_t run = dv_run_type(def.type);
    dlane_t *L = &d->L[s & (NSLOT - 1)];
    int k;
    if (HAND_TYPE(def.type)) {                    /* a hand percussion sound: it rings on, struck again */
        if (L->ut != def.type) {
            lp_memset(&L->h, 0, sizeof L->h);
            L->ut = def.type;
            L->key.type = 0xFF;
        }
        L->velg = 9000 + vel * 186;
        L->vtone = L->vdec = L->vsiz = 0;
        hand_hit(&L->h, vel);
        return;
    }
    if (L->ut) {                                  /* (it held a hand voice: the kit changed) */
        L->ut = 0;
        dv_init(&L->v, run);
        L->key.type = 0xFF;
    }
    if (L->v.type != run) {
        dv_init(&L->v, run);
        L->key.type = 0xFF;
    }
    L->velg = 9000 + vel * 186;                   /* 0.27 .. 1.0 */
    if (run == DVT_HATC || run == DVT_HATO) {     /* the hats (and the shaker, the tambourine: hats too): a harder
                                                   * hit brighter, longer, more sizzle; a soft one darker, shorter,
                                                   * duller, as a stick lands (from velocity 90: 127 about +2.5
                                                   * semitones and +15 %, 30 about -4 semitones and -25 %) */
        int u = lp_clamp(vel, 1, 127) - 90;
        L->vtone = (int8_t)(u * 24 / 64);
        L->vdec = (int8_t)(u * 12 / 64);
        L->vsiz = (int8_t)(u * 30 / 64);
    } else
        L->vtone = L->vdec = L->vsiz = 0;
    dv_trigger(&L->v);
    if (run == DVT_HATC)
        for (k = 0; k < NSLOT; k++)
            if (k != s && !d->L[k].ut && d->L[k].v.live && d->L[k].v.type == DVT_HATO)
                dv_choke(&d->L[k].v);
}

/* the kit's sounds still sounding (a hand voice or a drum machine's) */
static int drum_voices(int p)
{
    const dpart_t *d = &dpart[p];
    int k, n = 0;
    for (k = 0; k < NSLOT; k++)
        n += d->L[k].ut ? d->L[k].h.live || d->L[k].h.trig : d->L[k].v.live || d->L[k].v.trig;
    return n;
}

static int drum_render(int p, int32_t *outL, int32_t *outR, int32_t *rev)
{
    dpart_t *d = &dpart[p];
    const int16_t *kp = trk[p].p;
    int s, i, sent = 0;
    int32_t y[CTL], mb[CTL], pk = 0;
    for (s = 0; s < NSLOT; s++) {
        dlane_t *L = &d->L[s];
        const uint8_t *sp = d->sp[s];
        dslot_t def;
        dv_param_t k;
        int32_t gl, gr, drv;
        int again;
        uint32_t ph;
        def = kit_slot(kp[SP_E0], s);
        if (HAND_TYPE(def.type)) {               /* a hand percussion sound (hand.inc) */
            if (L->ut != def.type || (!L->h.live && !L->h.trig))
                continue;
            k.type = def.type;
            k.decay = (uint8_t)lp_clamp(64 + def.dec + sp[DS_DECAY] - 64 + kp[SP_E2] - 64, 0, 127);
            k.tone = (uint8_t)lp_clamp(64 + def.tone + sp[DS_TONE] - 64, 0, 127);
            k.extra = (uint8_t)lp_clamp(64 + def.extra + sp[DS_EXTRA] - 64, 0, 127);
            k.level = sp[DS_LEVEL];
            k.accent = 0;
            k.tune = (int16_t)(def.semis * 16 + (sp[DS_TUNE] - 64) * 3 + (kp[SP_E1] - 64) * 3);
            if (k.type != L->key.type || k.decay != L->key.decay || k.tone != L->key.tone || k.extra != L->key.extra
                || k.level != L->key.level || k.tune != L->key.tune) {
                hand_setup_p(&L->h, &k);
                L->key = k;
            }
            hand_run_p(&L->h, y, CTL);
            L->dk[0] = L->dk[1] = 0;
            goto out;
        }
        if (L->ut) {                             /* (it held a hand voice: the kit changed) */
            L->ut = 0;
            dv_init(&L->v, dv_run_type(def.type));
            L->key.type = 0xFF;
            continue;
        }
        if (!L->v.live && !L->v.trig)
            continue;
        dv_default(&k, def.type);
        k.decay = (uint8_t)lp_clamp(k.decay + def.dec + sp[DS_DECAY] - 64 + kp[SP_E2] - 64 + L->vdec, 0, 127);
        k.tone = (uint8_t)lp_clamp(k.tone + def.tone + sp[DS_TONE] - 64 + L->vtone, 0, 127);
        k.extra = (uint8_t)lp_clamp(k.extra + def.extra + sp[DS_EXTRA] - 64 + L->vsiz, 0, 127);
        k.level = sp[DS_LEVEL];
        k.tune = (int16_t)(def.semis * 16 + (sp[DS_TUNE] - 64) * 3 + (kp[SP_E1] - 64) * 3);
        if (k.type != L->key.type || k.decay != L->key.decay || k.tone != L->key.tone || k.extra != L->key.extra
            || k.level != L->key.level || k.tune != L->key.tune) {
            dv_setup(&L->c, &k);                  /* a parameter moved */
            L->key = k;
            if (dv_uses_metal(L->c.type))
                dv_metal_tune(&L->mb, &L->c);
        }
        if (dv_uses_metal(L->c.type))
            dv_metal_run(&L->mb, mb, CTL);
        again = L->v.trig && L->v.live;
        dv_run(&L->c, &L->v, mb, y, CTL);
        {                                         /* struck again while it rang: the step falls away (Felucca 2.1.1) */
            int32_t dc = again ? L->dk[0] * 2 - y[0] : L->dk[1] * 2;
            for (i = 0; dc && i < CTL; i++) {
                y[i] += dc;
                dc -= (dc >> 5) + (dc > 0);
            }
            L->dk[0] = (int16_t)lp_clamp(y[CTL - 1] >> 1, -32768, 32767);
            L->dk[1] = (int16_t)lp_clamp(dc >> 1, -32768, 32767);
        }
    out:
        drv = sp[DS_DRIVE];
        ph = (uint32_t)sp[DS_PAN] * (0x40000000u / 127u);   /* constant power: 0 .. 90 degrees */
        gr = (sine_i(ph) * 46341) >> 15;                    /* x sqrt 2: the centre at unity */
        gl = (sine_i(ph + 0x40000000u) * 46341) >> 15;
        for (i = 0; i < CTL; i++) {
            int32_t v = (y[i] * L->velg) >> 15;
            if (drv) {                                       /* DRIVE: x1 .. x5 into the soft clip */
                v = softclip((v * (128 + drv * 4)) >> 7);
            }
            outL[i] += (v * gl) >> 15;
            outR[i] += (v * gr) >> 15;
        }
        if (sp[DS_REVERB]) {                     /* the sound's own reverb send (before the bus: CRUSH, COMP) */
            int32_t rs = sp[DS_REVERB];
            for (i = 0; i < CTL; i++) {
                int32_t v = (y[i] * L->velg) >> 15;
                rev[i] += ((v >> 1) * rs) >> 6;
            }
            sent = 1;
        }
    }
    /* the bus: CRUSH (bits and rate), then COMP */
    if (kp[SP_E3] > 4) {
        int c = kp[SP_E3], hold = 1 + c * 7 / 127, shift = c * 11 / 127;
        for (i = 0; i < CTL; i++) {
            if (d->hold_n == 0) {
                d->hold_l = (outL[i] >> shift) << shift;
                d->hold_r = (outR[i] >> shift) << shift;
                d->hold_n = (uint8_t)hold;
            }
            d->hold_n--;
            outL[i] = d->hold_l;
            outR[i] = d->hold_r;
        }
    }
    if (kp[SP_E4]) {                             /* a peak compressor a block: 4:1 over a threshold COMP lowers */
        int32_t thr = 22000 - kp[SP_E4] * 140, target, g0 = d->comp_g, g1;
        for (i = 0; i < CTL; i++) {
            int32_t a = outL[i] < 0 ? -outL[i] : outL[i], b = outR[i] < 0 ? -outR[i] : outR[i];
            if (a > pk) pk = a;
            if (b > pk) pk = b;
        }
        if (pk > 400000)
            pk = 400000;                         /* (32-bit math below) */
        target = pk > thr ? (int32_t)(((uint32_t)(thr + (pk - thr) / 4) << 15) / (uint32_t)pk) : 32768;
        g1 = target < g0 ? target : g0 + ((32768 - g0) >> 7) + 1;   /* instant attack, ~100 ms release */
        if (g1 > 32768)
            g1 = 32768;
        d->comp_g = g1;
        {
            int32_t makeup = 32768 + kp[SP_E4] * 200;               /* up to about +4.5 dB */
            for (i = 0; i < CTL; i++) {
                int32_t g = g0 + ((g1 - g0) * i) / CTL;
                g = (int32_t)(((int64_t)g * makeup) >> 15);
                outL[i] = (int32_t)(((int64_t)outL[i] * g) >> 15);
                outR[i] = (int32_t)(((int64_t)outR[i] * g) >> 15);
            }
        }
    } else {
        d->comp_g = 32768;
    }
    return sent;
}
