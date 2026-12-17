/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the sound. Eight parts (one per track), each an engine with its voices, a level and a mute.
 * Engines: VA (va.inc: Loupe's two-oscillator synth on Felucca-Engines' DSP), DRUMS (drums.inc: Felucca's drum
 * voices in Loupe's 16-sound kits) and KEYS (keys.inc: 6-operator FM, msfa as Felucca ported it, with Loupe's
 * electric-piano bank, a filter, tremolo and chorus), ORGAN (organ.inc: drawbars, percussion, click, the scanner
 * vibrato, a rotary speaker), MALLET (mallet.inc: struck bars, tines and bells), PLUCK (pluck.inc: plucked strings), STRINGS
 * (strings.inc: a string machine), WAVE (wave.inc: a wavetable synth). EXT (External) plays no sound: the track's notes, knobs (as
 * CCs), bend, pressure and fader (CC 7) go out as MIDI on its channel (its "preset"). Every sounding part sends into
 * a tempo delay and a hall reverb, then the master (fx.inc). Audio context, except the parameter tables. The mix is
 * stereo. */
#ifndef LOUPE_SYNTH_H
#define LOUPE_SYNTH_H
#include "loupe.h"

enum { ENG_VA, ENG_DRUMS, ENG_KEYS, ENG_EXT,  /* (sessions keep the number: new engines go after) */
       ENG_ORGAN,                /* organ.inc: drawbars, percussion, click, scanner vibrato, rotary speaker (9 Dec) */
       ENG_MALLET,               /* mallet.inc: struck bars, tines and bells: modes at a model's ratios (9 Dec) */
       ENG_PLUCK,                /* pluck.inc: plucked strings, on the Karplus-Strong idea (9 Dec) */
       ENG_STRINGS,              /* strings.inc: a 1970s string machine: registers, ensemble, phaser (9 Dec) */
       ENG_WAVE,                 /* wave.inc: a wavetable synth: 8 banks of 8 waves, a filter, an ADSR (10 Dec) */
       ENG_PIANO,                /* piano.inc: a modelled piano: partials, hammer, dampers (17 Dec, a sound check) */
       ENG_COUNT };
#define ENG_X0 ENG_ORGAN         /* the engines from here on share one shape (synth.c: XENG) */
#define XP_VOL 15                /* their VOLUME: the second page's last knob (= SP_VOL, KY_VOL) */

/* a part's parameters (what the knobs edit and the looper records as EV_PARAM): ids 0..31 are the part's own,
 * what they mean is the engine's (below); 64.. are a drum sound's */
enum {
    SP_E0, SP_E1, SP_E2, SP_E3, SP_E4, SP_E5, SP_E6, SP_E7,   /* drums: the kit's (E0 KIT, E1 TUNE, E2 DECAY, */
    SP_ATK, SP_DEC, SP_SUS, SP_REL, SP_FENV, SP_FTYPE, SP_GLIDE, SP_VOL,  /* E3 CRUSH, E4 COMP, E5 SWING, E6 DELAY, */
    SP_COUNT = 32,                                            /* SP_VOL LEVEL) */
    SP_SLOT0 = 64                /* drums: sound s's parameter k is SP_SLOT0 + s * 8 + k (TUNE DECAY TONE EXTRA DRIVE
                                  * LEVEL PAN REVERB) */
};

/* the VA's parameters: page n's knob k is n * 8 + k (the screen's order: MAIN, OSC, FILTER, LFO) */
enum {
    VA_CUT, VA_RES, VA_FENV, VA_DRIVE, VA_ATK, VA_DEC, VA_SUS, VA_REL,
    VA_W1, VA_W2, VA_TUNE, VA_DETUNE, VA_MIX, VA_PW, VA_NOISE, VA_SYNC,
    VA_FTYPE, VA_KTRK, VA_VELF, VA_GLIDE, VA_FA, VA_FD, VA_FS, VA_FR,
    VA_LRATE, VA_LDEPTH, VA_LSHAPE, VA_LDEST, VA_UNISON, VA_SPREAD, VA_MODE, VA_VOL,
    VA_COUNT
};
enum { VW_SAW, VW_SQR, VW_TRI, VW_SIN, VW_COUNT };                 /* VA_W1, VA_W2 */
enum { VF_LP12, VF_LP24, VF_BP, VF_HP, VF_COUNT };                 /* VA_FTYPE */
enum { VL_SIN, VL_TRI, VL_SAW, VL_SQR, VL_SH, VL_COUNT };         /* VA_LSHAPE */
enum { VD_PITCH, VD_OSC2, VD_FILTER, VD_PW, VD_AMP, VD_COUNT };    /* VA_LDEST */
enum { VM_POLY, VM_MONO, VM_LEGATO, VM_COUNT };                    /* VA_MODE */
#define VA_TUNE0 24              /* VA_TUNE: 0..48, OSC 2 from -24 to +24 semitones */

/* the keys' parameters: macros over the preset's FM patch, a filter, tremolo and chorus (MAIN, MOD). The ones
 * marked +- are 64 for the patch as it is */
enum {
    KY_BRIGHT,                   /* +- the modulators' level: the FM index */
    KY_HARD,                     /* +- the modulators' velocity response and how fast their bite dies */
    KY_CUT, KY_RES,              /* the low-pass (127: open) */
    KY_ATK, KY_DEC, KY_REL,      /* +- the operators' envelope rates */
    KY_DETUNE,                   /* the carriers spread apart in pitch */
    KY_TRATE, KY_TDEPTH,         /* stereo tremolo (the two sides in turn) */
    KY_FENV,                     /* +- a decaying filter envelope */
    KY_VELF, KY_KTRK,            /* velocity and the key to the cutoff */
    KY_DRIVE, KY_CHORUS, KY_VOL,
    KY_COUNT
};

/* the organ's: the drawbars (0..8: 16' 5 1/3' 8' 4' 2 2/3' 2' 1 3/5' 1', the last with 1 1/3'), then the ORGAN page */
enum {
    OG_B16, OG_B5, OG_B8, OG_B4, OG_B2Q, OG_B2, OG_B1T, OG_B1,
    OG_PERC,                     /* OFF, 2ND, 3RD: a decaying 4' or 2 2/3', struck with the first key down */
    OG_PLVL, OG_PDEC,            /* its level and decay */
    OG_CLICK,                    /* the key contacts' click */
    OG_VIB,                      /* OFF, V1-V3 (vibrato), C1-C3 (chorus): the scanner */
    OG_ROT,                      /* OFF, SLOW, FAST: the rotary speaker (the mod wheel up: fast) */
    OG_DRIVE, OG_VOL,
    OG_COUNT
};
/* the mallets': MALLET page, MORE page */
enum {
    ML_MODEL,                    /* marimba, vibes, xylophone, glockenspiel, kalimba, steel pan, bell, celesta */
    ML_HARD, ML_DECAY, ML_DAMP,  /* the mallet's hardness; the decay (+-); letting go of the key: 0 rings on */
    ML_TONE, ML_RESO, ML_NOISE, ML_VEL,   /* the upper modes' time (+-); the tube; the strike's noise; velocity */
    ML_TRATE, ML_TREM,           /* the vibraphone's motor */
    ML_SPREAD, ML_WARBLE, ML_STRETCH, ML_KTRK,   /* notes across the stereo; a beat; the ratios (+-); high notes shorter */
    ML_TUNE, ML_VOL,             /* TUNE: 0..48, 24 = as played */
    ML_COUNT
};
/* the plucked strings': STRING page, MORE page */
enum {
    PL_BRIGHT, PL_POS,           /* the pluck: its brightness; where (0 the bridge .. 127 the middle) */
    PL_DECAY, PL_DAMP, PL_REL,   /* how long it rings (+-); how fast its highs fade; letting go (0 rings on) */
    PL_BODY, PL_BUZZ, PL_VEL,    /* a guitar's body; a sitar's bridge; velocity */
    PL_SPREAD, PL_DRIVE, PL_TONE, PL_DETUNE, PL_KTRK, PL_PICK,
    PL_TUNE, PL_VOL,             /* TUNE: 0..48, 24 = as played */
    PL_COUNT
};
/* the string machine's: STRINGS page, MORE page */
enum {
    SM_VIOLIN, SM_VIOLA, SM_CELLO,   /* the registers' levels: 4', 8', 16' */
    SM_BRIGHT, SM_ATK, SM_REL,   /* a low-pass; each note's swell and fade */
    SM_ENS, SM_VEL,              /* the ensemble's amount; velocity */
    SM_ERATE,                    /* its speed (+-) */
    SM_PHASE, SM_PRATE, SM_PFDBK,    /* the phaser */
    SM_DETUNE, SM_WIDTH,
    SM_TUNE, SM_VOL,             /* TUNE: 0..48, 24 = as played */
    SM_COUNT
};
/* the wavetable synth's: WAVE page, FILTER/AMP page */
enum {
    WT_BANK, WT_POS,             /* the bank (8); the position in it */
    WT_PENV, WT_PLFO, WT_RATE,   /* the envelope's (+-) and the LFO's sweep of it; the LFO's rate */
    WT_DTUN, WT_OSCB, WT_SUB,    /* osc B: its detune and level; a sine an octave down */
    WT_CUT, WT_RES, WT_FENV,     /* the low-pass; the envelope's sweep of it (+-) */
    WT_ATK, WT_DEC, WT_SUS, WT_REL, WT_VOL,
    WT_COUNT
};
/* the piano's: HAMMER page, STRINGS page */
enum {
    PN_HARD, PN_STRIKE, PN_DECAY, PN_DAMP, PN_UNISON, PN_BRIGHT, PN_KNOCK, PN_VEL,
    PN_STRETCH, PN_PROMPT, PN_SPREAD, PN_PARTS, PN_TONE, PN_LID, PN_TUNE, PN_VOL,
    PN_COUNT
};

typedef struct {
    const char *label;           /* on the knob column (4 letters) */
    const char *name;            /* in the large readout */
    uint8_t id;                  /* SP_* */
    int16_t min, max;
    uint8_t fmt;                 /* PF_* */
    const char *const *names;    /* PF_ENUM */
} pdesc_t;
enum { PF_INT, PF_PCT, PF_BIP, PF_TIME, PF_CUT, PF_ENUM, PF_SEMI, PF_PAN,
       PF_ST,                    /* whole semitones, VA_TUNE0 = 0 */
       PF_CENT,                  /* the VA's detune: 0..127 -> 0..50 cents */
       PF_HZ };                  /* the VA's LFO rate: 0..127 -> 0.05..30 Hz */

typedef struct {
    const char *title;           /* "MAIN" */
    pdesc_t p[8];
} ppage_t;

void synth_init(void);
void synth_render(int16_t *lr, int frames);           /* interleaved stereo, frames a multiple of LP_BLOCK */
void synth_render_dry(int16_t *lr, int16_t *dry, int frames);   /* and dry: the same without the metronome (USB) */
void synth_set_usb_click(int on);                     /* the metronome on dry too (GLOBE: METRONOME ON USB) */

/* the CPU measure (the keyboard: TIMER4 ticks, 24 MHz; elsewhere all 0): each stage of the render summed over the
 * blocks since the last take, the voices each part had summed the same way; the UI's CPU page takes it every second */
enum { PR_PART0 = 0, PR_LOOP = 8, PR_MIX, PR_DLY, PR_REV, PR_MST, PR_TOTAL, PR_C1, PR_WAIT, PR_SCAN, PR_COUNT };
/* (PR_TOTAL: core 0's whole render, the key scan nesting in it too; PR_C1: core 1 rendering its parts; PR_WAIT: core 0
 * waiting for it; PR_SCAN: the key scan's interrupts inside the render (the platform: synth_prof_scan)) */
typedef struct {
    uint32_t blocks, peak;       /* blocks measured; the most one block took */
    uint32_t t[PR_COUNT];
    uint32_t vox[8];
} synth_prof_t;
#define SYNTH_PROF_BLOCK_TICKS 17415u   /* a block: 32 frames at 44.1 kHz = 725.6 us, in 24 MHz ticks */
void synth_prof_take(synth_prof_t *out);
void synth_prof_scan(uint32_t ticks);                 /* (the audio interrupt) the key scan's time inside a render */
void synth_set_second_core(int (*run)(void (*fn)(uint32_t), uint32_t arg), int (*wait)(void));
int synth_cores(void);
int synth_user(int p);                          /* 1 + the user patch the track's sound came from, 0: a preset */
void synth_set_user(int p, int u);
int synth_nparams(int eng);                     /* the parameters a user patch keeps: VA 32, DX7 keys 16, else 0 */
int synth_init_preset(int eng);                 /* INIT's preset number (VA, DX7 keys), else -1 */
void synth_load_user(int p, int eng, int base, const uint8_t *prm, int slot);   /* (audio context) */
void synth_keys_graph(int alg, uint8_t mod[6], uint8_t *car, int *fbop);
int synth_keys_view(int p, int *alg, uint8_t ol[6], uint8_t eg[8]);
/* the wavetable track's wave at a position (0..127) of its bank, n points of a cycle, -127..127 (the screen's
   picture); 0 if the track is not a wavetable */
int synth_wave_view(int p, int pos, int n, int8_t *out);
void synth_second_core_on(int on);            /* off: one core renders every part (the CPU page, knob 1) */                                /* 2 while the second core renders parts, else 1 */
void synth_set_engine(int part, int eng);
void synth_load_preset(int part, int preset);          /* resets the part's parameters */
void synth_copy(int src, int dst);                     /* dst sounds as src: engine, preset, parameters, sends, level */
int synth_engine(int part);
int synth_preset(int part);
int synth_npresets(int eng);
const char *synth_preset_name(int eng, int preset);
const char *synth_engine_name(int eng);
int synth_param(int part, int id);                    /* current value (UI) */
void synth_set_param(int part, int id, int v);       /* audio context */
void synth_note(int part, int note, int vel, int on);
void synth_all_off(int part);
void synth_bend(int part, int v14);
void synth_press(int part, int v);
void synth_mod(int part, int v);
void synth_set_level(int part, int v);               /* the fader: 0..127 */
int synth_level(int part);
void synth_set_mute_live(int part, int on);
void synth_set_click_level(int v);
int synth_npages(int part);
const ppage_t *synth_page(int part, int n);
int synth_peak(int part);                            /* decaying level meter 0..255 (UI) */
const char *synth_drum_name(int part, int slot);
void synth_set_edit_slot(int part, int slot);         /* the drum sound the SOUND page shows (UI) */
int synth_edit_slot(int part);
/* the effects (fx.inc): a part's two sends are parameters (recorded like its knobs); the rest is global */
enum { FX_REV = 32, FX_DLY = 33,                      /* the sends' ids (a drum kit's delay send is its SP_E6) */
       FX_PAN = 34,                                   /* the track's place in the stereo field: 0 left, 64, 127 right */
       FX_DUCK = 35,                                  /* how far the sidechain pulls the track down: 0 .. 127 (all) */
       /* the track's own effects (trackfx.inc, 10 Dec; neutral: 64 64 64 64 0 127 0 0) */
       FX_LOW = 36, FX_MID, FX_FREQ, FX_HIGH,         /* a low shelf, a bell at FREQ, a high shelf: +-12 dB, 64 flat */
       FX_LCUT, FX_HCUT,                              /* a low cut (0 off) and a high cut (127 off) */
       FX_DRV, FX_CMP,                                /* saturation, a one-knob compressor (0 off) */
       FX_LAST = FX_CMP,
       FX_MOD = 44,                                   /* the send into the chorus / flanger (modfx.inc) */
       FX_VEL = 45 };                                 /* (17 Dec) how much the track follows velocity: 127 as played,
                                                       * 0 every note at 100 (set, not recorded) */
enum { FXG_SIZE, FXG_TONE, FXG_TIME, FXG_FDBK, FXG_COMP, FXG_MASTER, FXG_BYPASS,
       FXG_SCSRC,                                     /* the sidechain's source: 0 the kick (a kit's first sound), */
                                                      /* 1..8 a track (any of its notes) */
       FXG_SCREL,                                     /* its release: 30 ms .. ~1 s (fx_text says how long) */
       FXG_MTYPE, FXG_MRATE, FXG_MDEPTH, FXG_MFDBK,   /* the chorus / flanger: 0 chorus, 1 flanger; its sweep */
       FXG_COUNT };
#define FX_NTIMES 11
extern const char *const FX_TIME_NAME[FX_NTIMES];     /* the delay's TIME values, FXG_TIME */
void synth_set_fx(int k, int v);                     /* audio context */
int synth_fx(int k);
int synth_fx_reduction(void);                        /* the compressor's pull now, 0..255 (UI) */
int synth_sc_pull(void);                             /* the sidechain's pull now, 0..255 (UI) */
int synth_track_comp(int part);                      /* the track compressor's pull now, 0..255 (UI) */
int synth_send(int part, int which);                 /* 0 reverb, 1 delay: 0..127 */
int synth_voices(int part);                          /* voices sounding (tests, UI) */
int synth_piano_partials(int part);                  /* (17 Dec) a piano track's partials playing; -1: its pool is
                                                      * inconsistent (tests) */
int synth_bass(int part);                            /* a bass sound (the synth's first five): its keys an octave down */
int synth_kit_hand(int part);                        /* a drum part on the PERC kit (its own key layout, app.c) */
/* a VA voice (tests): 1 if it sounds, its note, key held, amp envelope stage, pitch now (1/16 semitone) */
int synth_voice_state(int part, int k, int *note, int *gate, int *stage, int *pitch16);

#endif
