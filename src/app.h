/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the control side's state (app.c), read by the UI (ui.c). */
#ifndef LOUPE_APP_H
#define LOUPE_APP_H
#include "loupe.h"
#include "session.h"
#include "synth.h"

enum { PG_MAIN, PG_SOUND, PG_LOOP, PG_GLOBAL, PG_PATCH, PG_FX, PG_SESSION, PG_ARP, PG_CPU, PG_SAVEAS, PG_SONG };   /* PG_CPU: SHIFT + FADER BANK;
                                                                                        * PG_SAVEAS: SHIFT + PATCH */
enum { SM_SAVE, SM_LOAD, SM_DELETE, SM_SETUPS, SM_LAST };   /* (SM_LAST, 17 Dec: the last jam) */
enum { VC_SOFT, VC_NORMAL, VC_HARD, VC_FIXED, VC_COUNT };   /* (17 Dec) velocity curves */
enum { SC_OFF, SC_MAJOR, SC_MINOR, SC_DORIAN, SC_MIXO, SC_HARM, SC_PENTA, SC_PENTAM, SC_BLUES, SC_COUNT };   /* scales */   /* the sessions page's action (SETUPS: 16 Dec) */

typedef struct {
    uint8_t sel;                 /* selected track */
    uint8_t shift;               /* SHIFT on: BT held, or tapped (then on for 3 s, or until a button uses it) */
    uint8_t shift_held, shift_used;
    uint32_t shift_until;        /* (a tapped SHIFT's end) */
    uint8_t knob_speed;          /* the step a knob turn makes now: 1 slow .. 8 fast (loupe_encoder) */
    synth_prof_t prof;           /* the CPU page: the last second's measure (synth_prof_take) */
    uint32_t prof_at;
    uint8_t page, sound_page;
    uint8_t fx_page;                             /* the FX pages: the track's, its EQ, the shared effects, the chorus /
                                                  * flanger (FX_PAGES) */
    uint8_t padmode;             /* PM_*: what the pads do (PAD BANK) */
    int8_t hold_trk;             /* SCENES: the track pad held last (its clips on the scene pads), -1 none */
    uint8_t hold_mask;           /* the track pads held (bits): a scene pad then moves those tracks alone, or with
                                  * SHIFT copies their loops there */
    uint8_t hold_used;           /* (bits: held while a scene pad acted: their release does nothing else) */
    uint8_t fbank;               /* faders: 0 tracks 1-4, 1 tracks 5-8 */
    uint8_t oct_held;            /* OCT- (1) and OCT+ (2) held: both together reset the octave (SHIFT: transpose) */
    int8_t oct[LP_NTRK];         /* each track's octave on the keys (OCT); a bass sound starts at -1 and the octave
                                  * follows the sound: a bass patch picked takes it down one, another sound back up */
    uint8_t met_level;
    uint8_t last_knob;           /* the knob last turned (the large readout) */
    uint32_t now;
    uint32_t sel_at;             /* when the selected track was selected (a pad's second hit soon after: no record) */
    uint32_t pop_until;          /* the knob pop-up on the main view */
    char pop_label[20], pop_value[16];
    int16_t pop_frac;            /* 0..256: its bar, -1 none */
    int8_t pop_knob;             /* the knob whose parameter it shows (the knob row lights it), -1 any other */
    uint32_t toast_until;
    char toast[40];
    uint8_t fader_pick[LP_NFADERS];
    uint32_t pad_down[LP_NPADS];
    uint8_t pad_long[LP_NPADS];
    uint32_t taps[4];
    uint8_t ntaps;
    uint8_t dirty;
    uint8_t splash;              /* the start screen is on (loupe_splash) */
    uint8_t splash_eat;          /* the press that ended it (SPL_EAT_*, +1): its release is dropped too */
    uint8_t splash_eat_i;
    uint32_t splash_t0;          /* when it started (APP.now; 0: at the next loupe_control) */
    int32_t splash_ms;           /* how far in it is */
    uint8_t sess_mode;           /* SM_*: what a top pad does on the sessions page */
    int8_t sa_slot;              /* SAVE AS: the user slot (0..UP_N-1), */
    uint8_t sa_back;             /* the page to go back to, */
    char sa_name[UP_NAME + 1];   /* the name, a letter a knob */
    int8_t sess_pending;         /* the slot waiting for its second press (-1 none), until sess_until */
    uint32_t sess_until;
    int8_t load_slot;            /* the slot to load once the audio is held (-1 none) */
    int8_t load_setup;           /* (16 Dec) the setup to load once the audio is held (-1 none) */
    uint8_t setup_page;          /* the sessions page's SETUPS: which eight (< >) */
    int8_t cur_slot;             /* the slot last saved or loaded (-1 none) */
    slot_info_t slots[LP_SLOTS];
    uint8_t theme;               /* the accent colour (THEME_*), a device setting */
    uint8_t usb_click;           /* the metronome on USB audio too (GLOBE knob 5; a device setting; 12 Dec) */
    uint8_t zoom;                /* (new) EDIT, knob 3: 0 the loops as before, 1..7 the timeline, more bars in view the higher */
    uint8_t edit;                /* (new) EDIT: the main screen stays, its eight knobs edit the loops (PARA after the last sound page) */
    uint8_t gpage;               /* (17 Dec) the GLOBE page shown: 0 the first, 1 the second (GLOBE again) */
    uint8_t vel_keys, vel_pads;  /* the keys' and the pads' velocity curve (VC_*; device settings) */
    uint8_t vel_fixed;           /* the velocity of VC_FIXED, 1..127 */
    uint8_t pedal_on;            /* the sustain pedal used (a device setting) */
    uint8_t pedal;               /* it is down now (and used) */
    uint8_t scale, sroot;        /* the scale the keys keep to (SC_*, SC_OFF none) and its root 0..11 (C..B): the
                                  * song's, kept with it */
    slot_info_t auto_info;       /* (17 Dec) the last jam (LP_AUTO_SLOT), kept by itself when the loops stop */
    uint8_t song_cur;            /* (17 Dec) the SONG page's step in hand (SHIFT + PAD BANK) */
    uint32_t input_at, stop_at, auto_at;   /* the last input; when the loops stopped; the last jam's last save */
    uint8_t auto_big, auto_told, was_playing;   /* the jam too big to keep (told once); the last jam told of at
                                                 * power-up; the transport was running (stop_at) */
    uint8_t copy_on;             /* copy track: waiting for the destination's pad (until copy_until) */
    int8_t copy_pending;         /* the destination waiting for its second press (it has a loop), -1 none */
    uint32_t copy_until;
    uint32_t settings_at;        /* the device settings changed: saved once they rest (0 none) */
    uint8_t load;                /* the audio's CPU share (%) the platform measured, 0 unknown */
    uint32_t fault_pc, fault_rets;   /* the last crash since power-on (loupe_set_fault): 0 none */
    uint8_t fault_core, fault_vec;
    uint16_t vdd_mv;                 /* the cores' supply (loupe_set_rails): 0 unknown */
    uint8_t usb_khz;             /* the USB audio the computer is reading: 44 or 48 (kHz), 0 none */
} app_t;

enum { PM_LOOPS, PM_PLAY, PM_SCENES };   /* the pads: the tracks (select, record, mute); the sound; the tracks
                                          * and the 8 scenes (6 Dec) */

#define LP_NTHEMES 8
extern const char *const THEME_NAME[LP_NTHEMES];
extern const uint32_t THEME_RGB[LP_NTHEMES];

extern app_t APP;

extern const char *const TRACK_NAME[LP_NTRK];
/* the FX pages' knobs (10 Dec): a track parameter (FX_REV, FX_DLY, FX_PAN, FX_DUCK: recorded like its knobs) or a
   shared setting (FXG_*); an empty one has no label */
typedef struct {
    const char *label, *name;
    uint8_t track, id;
} fxknob_t;
#define FX_NPAGES 4
extern const fxknob_t FX_PAGES[FX_NPAGES][8];
extern const char *const FX_PAGE_NAME[FX_NPAGES];
int fx_knob_value(int t, const fxknob_t *d);
extern const uint32_t TRACK_RGB[LP_NTRK];

void app_audio_block(void);      /* audio context, once a block, before the synth renders it */
#define SPLASH_MS 1900            /* the start screen's length (ui.c splash_draw) */
void ui_draw(void);              /* the whole scene, clipped to the current band */
void param_text(int part, int id, int v, char *out);   /* a parameter's value as shown */
void fx_text(int k, int v, char *out, int big);        /* an effect's value: FXG_*, or -1 - (id - FX_REV) a track's
                                                         * (-1 reverb send, -2 delay send, -3 pan, -4 duck) */
void fmt_int(char *out, int v);
void fmt_mss(char *out, uint32_t sec);
uint32_t sound_rgb(int trk);                     /* (new) a track's color: from its sound (engine and patch) */
uint32_t part_rgb(int trk, int sound);           /* (new) a part's: from the sound it was recorded with (0: the track's own) */
int app_zoom_bars(int z);                        /* (new) the bars a timeline view shows (z 1..7), 0 for the loop view */           /* (new) m:ss, h:mm:ss from an hour */
int app_has_trs_in(void);
int app_recording(void);                         /* (the Library, remote.c) a track arming, recording or overdubbing */
void app_slot_written(int s);                    /* a slot (or the patch bank: -1) written from the computer */
int app_request_load(int s);                     /* load a slot as the SESSION page does; 0 if it can't now */
int app_patch_list(int t, int16_t *L, int *at);   /* the PATCH page's list (app.c), the track's place in it */        /* a TRS MIDI IN to follow (not the SMK-37: its jack is MIDI OUT) */

/* (16 Dec) the setups: songs ready to play, built in (setups/, tools/gen_setups.py -> src/setups_data.h): a session
 * each (tempo, sounds, levels, effects; their loops, if any), its name and key, loaded from the sessions page */
typedef struct {
    const char *name;            /* "WHAT IS LOVE" */
    const char *key;             /* "G MINOR" */
    const char *key_short;       /* "Gm" */
    const uint8_t *data;         /* the session (a slot's bytes, as the Library saves them) */
    uint16_t len, bpm10;
} setup_t;
extern const setup_t SETUPS[];
extern const int NSETUPS;

#endif
