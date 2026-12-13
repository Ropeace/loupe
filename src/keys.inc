/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the DX7 keys (included by synth.c after va.inc).
 *
 * Six-operator FM: msfa (Dexed's core, Google Inc. and Pascal Gauthier, Apache-2.0) as Felucca ported it to integer
 * C (third_party/felucca-fm6/fm6_core.c: the envelopes, the 32 algorithms, feedback, the patch's LFO and pitch
 * envelope). Around it, Loupe's: a bank of its own electric pianos and keys (tools/gen_keys_patches.py), macros over
 * the patch (brightness, hardness, the envelope times, detune), a low-pass with its envelope, velocity and key
 * tracking, drive, a stereo tremolo (the two sides in turn, as a suitcase piano's) and a stereo chorus.
 *
 * The patch through the macros is rebuilt when a knob that shapes it moves (once a block, cheap when none did);
 * brightness and pressure act on the modulators' level as the note plays. The operator envelopes are the voice's
 * amplitude and end it: no ADSR of the host's. */
#include "fm6_tables.h"
#include "../third_party/felucca-fm6/fm6_core.c"
#include "keys_patches.h"

static const ppage_t PAGES_KEYS[2] = {
    {"MAIN", {
        {"BRT", "BRIGHTNESS", KY_BRIGHT, 0, 127, PF_BIP, 0},
        {"HARD", "HARDNESS", KY_HARD, 0, 127, PF_BIP, 0},
        {"CUT", "CUTOFF", KY_CUT, 0, 127, PF_CUT, 0},
        {"RES", "RESONANCE", KY_RES, 0, 127, PF_PCT, 0},
        {"ATK", "ATTACK", KY_ATK, 0, 127, PF_BIP, 0},
        {"DEC", "DECAY", KY_DEC, 0, 127, PF_BIP, 0},
        {"REL", "RELEASE", KY_REL, 0, 127, PF_BIP, 0},
        {"DTN", "DETUNE", KY_DETUNE, 0, 127, PF_PCT, 0},
    }},
    {"MOD", {
        {"RATE", "TREMOLO RATE", KY_TRATE, 0, 127, PF_HZ, 0},
        {"TREM", "TREMOLO", KY_TDEPTH, 0, 127, PF_PCT, 0},
        {"ENV", "FILTER ENV", KY_FENV, 0, 127, PF_BIP, 0},
        {"VEL", "VELOCITY", KY_VELF, 0, 127, PF_PCT, 0},
        {"KEY", "KEY TRACK", KY_KTRK, 0, 127, PF_PCT, 0},
        {"DRV", "DRIVE", KY_DRIVE, 0, 127, PF_PCT, 0},
        {"CHOR", "CHORUS", KY_CHORUS, 0, 127, PF_PCT, 0},
        {"VOL", "VOLUME", KY_VOL, 0, 127, PF_PCT, 0},
    }},
};

#define KEYS_CH 512              /* the chorus's delay line: 11.6 ms of the part's (mono) sum */
#define KEYS_GAIN 26000          /* a carrier at full -> about the VA's level (Q15) */

typedef struct {
    fm6_note_t n[NVOICE];
    uint8_t note[NVOICE], vel[NVOICE], gate[NVOICE], live[NVOICE];
    uint32_t age[NVOICE];
    int32_t fenv[NVOICE];        /* the filter envelope: 1.0 at the strike, falling (Q15) */
    int32_t ic1[NVOICE], ic2[NVOICE];
    uint8_t p[FP_SIZE];          /* the preset's patch through the macros */
    int16_t mac[KY_COUNT];       /* the knobs it was made with */
    uint8_t ok, alg, fb, rsv;
    int32_t dt[6];               /* DETUNE: each carrier's pitch offset, Q24 log2 */
    fm6_lfo_t lfo;               /* the patch's LFO */
    uint32_t tph, cph;           /* the tremolo's and the chorus's phase */
    int32_t tl, tr;              /* the tremolo's gains at the end of the last block (Q15) */
    int32_t dcx, dcy;            /* the DC blocker (FM puts sidebands at 0 Hz) */
    int32_t cd[2];               /* the chorus taps' delays at the end of the last block (samples, Q8) */
    int16_t cbuf[KEYS_CH];
    uint16_t cw;
} keys_part_t;

static keys_part_t *keys_of(int p);  /* synth.c: the part's engine memory */

static void keys_reset(int p)
{
    keys_part_t *kp = keys_of(p);
    lp_memset(kp, 0, sizeof *kp);
    kp->tl = kp->tr = 32767;
    kp->cd[0] = kp->cd[1] = 309 << 8;
}

/* the patch through HARD, ATK, DEC, REL and DETUNE (the knobs that change the patch itself) */
static inline __attribute__((always_inline)) void keys_make(int p)   /* (inlined: tools/build_fw.py's RAM set) */
{
    static const uint8_t SHAPES[] = {KY_HARD, KY_ATK, KY_DEC, KY_REL, KY_DETUNE};
    static const int8_t SPREAD[6] = {0, 1, -1, 2, -2, 3};
    keys_part_t *kp = keys_of(p);
    const int16_t *m = trk[p].p;
    int32_t hard = m[KY_HARD] - 64, atk = m[KY_ATK] - 64, dec = m[KY_DEC] - 64, rel = m[KY_REL] - 64, step;
    uint32_t k, j, car, n = 0;
    if (kp->ok) {
        for (k = 0; k < sizeof SHAPES && kp->mac[SHAPES[k]] == m[SHAPES[k]]; k++)
            ;
        if (k == sizeof SHAPES)
            return;
    }
    for (k = 0; k < sizeof SHAPES; k++)
        kp->mac[SHAPES[k]] = m[SHAPES[k]];
    lp_memcpy(kp->p, KEYS_PRESETS[lp_clamp(part[p].preset, 0, KEYS_NPRESET - 1)].patch, FP_SIZE);
    kp->alg = kp->p[FP_ALG] & 31u;
    kp->fb = kp->p[FP_FB] & 7u;
    car = fm6_carriers(kp->alg);
    step = m[KY_DETUNE] * (4 * 13981) / 127;     /* up to 4 cents a step (1 cent = 13981) */
    for (k = 0; k < 6u; k++) {
        uint32_t ki = 5u - k;                    /* OP1 first: the carriers spread in their order */
        uint8_t *op = kp->p + ki * FP_OP;
        op[FP_R1] = (uint8_t)clamp(op[FP_R1] - atk * 40 / 64, 0, 99);     /* + slower */
        for (j = 1; j < 3u; j++)
            op[FP_R1 + j] = (uint8_t)clamp(op[FP_R1 + j] - dec * 30 / 64, 0, 99);
        op[FP_R1 + 3] = (uint8_t)clamp(op[FP_R1 + 3] - rel * 40 / 64, 0, 99);
        kp->dt[ki] = 0;
        if ((car >> ki) & 1u) {
            kp->dt[ki] = SPREAD[n++] * step;
        } else {                                 /* HARD: + more velocity in the bite, and it dies sooner */
            op[FP_KVS] = (uint8_t)clamp(op[FP_KVS] + hard / 16, 0, 7);
            op[FP_R1 + 1] = (uint8_t)clamp(op[FP_R1 + 1] + hard * 20 / 64, 0, 99);
        }
    }
    fm6_lfo_reset(&kp->lfo, kp->p);
    kp->ok = 1;
}

static void keys_note(int p, int note, int vel, int on)
{
    keys_part_t *kp = keys_of(p);
    int k, best = -1;
    keys_make(p);
    note = lp_clamp(note, 0, 127);
    if (!on) {
        for (k = 0; k < NVOICE; k++)
            if (kp->live[k] && kp->gate[k] && kp->note[k] == note) {
                kp->gate[k] = 0;
                fm6_note_key(&kp->n[k], kp->p, 0);
            }
        return;
    }
    for (k = 0; k < NVOICE && best < 0; k++)     /* the same note again: its voice */
        if (kp->live[k] && kp->note[k] == note)
            best = k;
    for (k = 0; k < NVOICE && best < 0; k++)
        if (!kp->live[k])
            best = k;
    if (best < 0) {                              /* steal: released longest ago, then the oldest */
        best = 0;
        for (k = 1; k < NVOICE; k++) {
            int ar = !kp->gate[k], br = !kp->gate[best];
            if ((ar && !br) || (ar == br && kp->age[k] < kp->age[best]))
                best = k;
        }
    }
    k = best;
    if (!kp->live[k])
        kp->ic1[k] = kp->ic2[k] = 0;
    fm6_note_init(&kp->n[k], kp->p, note + kp->p[FP_TRNSP] - 24, vel, !kp->live[k]);
    fm6_lfo_key(&kp->lfo);
    kp->note[k] = (uint8_t)note;
    kp->vel[k] = (uint8_t)vel;
    kp->gate[k] = 1;
    kp->live[k] = 1;
    kp->age[k] = ++voice_clock;
    kp->fenv[k] = 32767;
}

static void keys_all_off(int p)
{
    keys_part_t *kp = keys_of(p);
    int k;
    for (k = 0; k < NVOICE; k++)
        if (kp->live[k] && kp->gate[k]) {
            kp->gate[k] = 0;
            fm6_note_key(&kp->n[k], kp->p, 0);
        }
}

static int keys_voices(int p)
{
    keys_part_t *kp = keys_of(p);
    int k, n = 0;
    for (k = 0; k < NVOICE; k++)
        n += kp->live[k];
    return n;
}

static __attribute__((noinline)) void keys_render(int p, int32_t *L, int32_t *R)   /* (its own: readable in the build log) */
{
    keys_part_t *kp = keys_of(p);
    const int16_t *m = trk[p].p;
    const part_t *pt = &part[p];
    int32_t mono[LP_BLOCK], bus[LP_BLOCK], lv, ld, modlvl, fk, drv, i, k;
    keys_make(p);
    lv = fm6_lfo_sample(&kp->lfo);
    ld = fm6_lfo_delay(&kp->lfo);
    modlvl = ((m[KY_BRIGHT] - 64) * 16 + pt->press * 3) * 65536;   /* +-1024 microsteps (+-24 dB); pressure brightens */
    fk = half_life_k(blocks_of_ms(time_ms(lp_clamp(78 + (m[KY_DEC] - 64) / 2, 0, 127))) / 3 + 1);
    drv = m[KY_DRIVE];
    lp_memset(mono, 0, sizeof mono);
    for (k = 0; k < NVOICE; k++) {
        fm6_note_t *n = &kp->n[k];
        int32_t lf, cut, filt;
        tsvf_t c;
        if (!kp->live[k])
            continue;
        if (fm6_note_done(n, kp->p, kp->alg)) {
            kp->live[k] = 0;
            continue;
        }
        lf = fm6_note_logfreq(kp->note[k] * 16 + pt->bend16 + (kp->p[FP_TRNSP] - 24) * 16, 0);
        kp->fenv[k] = (int32_t)(((int64_t)kp->fenv[k] * fk) >> 16);
        if (!fm6_note_compute(n, kp->p, bus, lv, ld, lf, kp->alg, kp->fb, kp->dt, modlvl))
            continue;                            /* every carrier below the threshold this block */
        cut = (m[KY_CUT] << 8) + (((m[KY_FENV] - 64) * kp->fenv[k]) >> 15) * 512
            + (kp->note[k] * 16 - 60 * 16) * m[KY_KTRK] * 187 / 1270 + (kp->vel[k] - 64) * m[KY_VELF] * 113 / 128;
        filt = cut < (127 << 8) || m[KY_RES];    /* open and without resonance: no filter */
        if (filt)
            tsvf_coef(&c, cut, m[KY_RES]);
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t s = bus[i] >> 10;            /* Q24 -> a carrier at full is 16384 */
            if (drv)                             /* 1x .. 4x into a soft clip */
                s = softclip(((s >> 2) * ((32768 + drv * 774) >> 2)) >> 11);
            if (filt)
                s = soft_knee(tsvf_lp(&c, s, &kp->ic1[k], &kp->ic2[k]), 24000);
            mono[i] += s;
        }
    }
    {   /* level, DC blocker (-3 dB at 7 Hz; kept x16 and nudged down above 0, so it settles at exactly 0) */
        int32_t x1 = kp->dcx, y1 = kp->dcy;
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t x = (mono[i] * (KEYS_GAIN >> 4)) >> 11;
            y1 += (x - x1) * 16 - (y1 >> 10) - (y1 > 0);
            x1 = x;
            mono[i] = y1 >> 4;
        }
        kp->dcx = x1;
        kp->dcy = y1;
    }
    {   /* chorus and tremolo: mono in, stereo out */
        int32_t c = m[KY_CHORUS], wet = c * 155, dry = 32767 - wet / 2;     /* wet up to 0.6 */
        int32_t depth = 22 + c * 132 / 127;      /* 0.5 .. 3.5 ms either side of 7 ms, samples */
        int32_t d0[2], d1[2], t0l = kp->tl, t0r = kp->tr, tl, tr, td, lfo, ch;
        uint32_t cw = kp->cw;
        td = lp_clamp(m[KY_TDEPTH] + pt->mod * 64 / 127, 0, 127);       /* the mod wheel brings in more */
        kp->tph += pitch_inc((uint32_t)(124 + m[KY_TRATE] * 1772 / 127)) >> 3;   /* VA LFO's map: 0.05 .. 30 Hz */
        lfo = sine_i(kp->tph);
        tl = 32767 - (((td * 258) * ((32768 + lfo) >> 1)) >> 15);
        tr = 32767 - (((td * 258) * ((32768 - lfo) >> 1)) >> 15);
        kp->tl = tl;
        kp->tr = tr;
        kp->cph += 4170000u;                     /* 0.67 Hz a block */
        d0[0] = kp->cd[0];
        d0[1] = kp->cd[1];
        d1[0] = (309 << 8) + depth * sine_i(kp->cph) / 128;
        d1[1] = (309 << 8) - depth * sine_i(kp->cph) / 128;
        kp->cd[0] = d1[0];
        kp->cd[1] = d1[1];
        for (i = 0; i < LP_BLOCK; i++) {
            int32_t x = mono[i], l = x, r = x, gl, gr;
            kp->cbuf[cw] = (int16_t)lp_clamp(x >> 2, -32768, 32767);
            if (c) {
                int32_t y[2];
                for (ch = 0; ch < 2; ch++) {     /* a tap between two samples, linear */
                    int32_t d = d0[ch] + (((d1[ch] - d0[ch]) * i) >> 5), fr = d & 255;
                    uint32_t at = (cw - (uint32_t)(d >> 8)) & (KEYS_CH - 1u);
                    int32_t a = kp->cbuf[at], b = kp->cbuf[(at - 1u) & (KEYS_CH - 1u)];
                    y[ch] = (a + (((b - a) * fr) >> 8)) * 4;
                }
                l = (int32_t)(((int64_t)x * dry + (int64_t)y[0] * wet) >> 15);   /* a chord exceeds 16 bits */
                r = (int32_t)(((int64_t)x * dry + (int64_t)y[1] * wet) >> 15);
            }
            cw = (cw + 1u) & (KEYS_CH - 1u);
            gl = t0l + (((tl - t0l) * i) >> 5);
            gr = t0r + (((tr - t0r) * i) >> 5);
            L[i] += (int32_t)(((int64_t)l * gl) >> 15);
            R[i] += (int32_t)(((int64_t)r * gr) >> 15);
        }
        kp->cw = (uint16_t)cw;
    }
}

static void keys_load_preset(int p, int pr)
{
    int k;
    keys_all_off(p);
    for (k = 0; k < KY_COUNT; k++)
        trk[p].p[k] = KEYS_PRESETS[pr].knob[k];
    keys_of(p)->ok = 0;                          /* the new patch on the next block */
}

/* ------------------------------------------------------- the SOUND page's view --- */
/* the patch's algorithm as a graph (the DX page's picture, 5 Dec): for operator i (0 = OP1) mod[i] holds the
 * operators that modulate it (bit j: OP j+1); car the carriers (bit i); fbop the operator fed back on (-1: none) */
void synth_keys_graph(int alg, uint8_t mod[6], uint8_t *car, int *fbop)
{
    const uint8_t *a = FM6_ALG[alg & 31];
    uint8_t bus[3] = {0, 0, 0};
    int k;
    for (k = 0; k < 6; k++)
        mod[k] = 0;
    *car = 0;
    *fbop = -1;
    for (k = 0; k < 6; k++) {                    /* the table's order: OP6 first */
        uint32_t f = a[k], in = (f >> 4) & 3u, out = f & 3u;
        int op = 5 - k;
        if (in)
            mod[op] |= bus[in];
        if (f & FM6_FBIN)
            *fbop = op;
        if (!out)
            *car |= (uint8_t)(1u << op);
        else
            bus[out] = (uint8_t)((f & FM6_OADD ? bus[out] : 0u) | (1u << op));
    }
}

/* what the track's DX7 patch is now (its macros applied, else the preset's): its algorithm (0..31), each operator's
 * output level (0..99, OP1 first) and OP1's envelope (R1..R4, L1..L4). 0: the track is not the keys */
int synth_keys_view(int p, int *alg, uint8_t ol[6], uint8_t eg[8])
{
    const uint8_t *pp;
    int k;
    if (part[p].eng != ENG_KEYS)
        return 0;
    pp = keys_of(p)->ok ? keys_of(p)->p : KEYS_PRESETS[part[p].preset % KEYS_NPRESET].patch;
    *alg = pp[134] & 31;
    for (k = 0; k < 6; k++)
        ol[k] = pp[(5 - k) * 21 + 16];
    for (k = 0; k < 8; k++)
        eg[k] = pp[5 * 21 + k];
    return 1;
}
