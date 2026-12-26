/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the looper engine. Eight MIDI loop tracks against one tempo.
 *
 * Time: a global tick counter (LP_PPQN a quarter note) runs while the transport plays; it is negative during the
 * count-in. Each track loops `len` ticks from its `anchor` (the global tick of its position 0), so tracks of
 * different lengths stay in sync. Loops start and close on boundaries (a beat, half a bar or a bar: `close_q`),
 * like clip launching in Ableton.
 *
 * Events keep the tick they were played at (`tick`) and the tick they play at (`etick`: `tick` moved by the
 * track's quantize, when on). The array is sorted by `etick`, so playback walks it with a cursor; quantize can be
 * changed at any time without losing the played timing.
 *
 * Passes: each recording pass has a number. An event is visible while born <= cur_pass and it is not dead
 * (dead == 0 or dead > cur_pass): undo steps cur_pass back, redo forward. Replace mode marks the older events it
 * records over as dead in its pass, so undo brings them back. Edits are passes too: doubling or halving the loop
 * (with the length it had, `lenh`) and clearing its knob moves. An overdub is a pass for each loop cycle it changes
 * something in (begun at its first change; in replace mode at once, as it erases); a note-off belongs to its
 * note-on's pass, so no undo leaves a note hanging. The cycles of one overdub are a session (sess_pass on).
 *
 * Undo is one history for all tracks: the last 32 passes, newest first (looper_undo_any); redo forward again until
 * something new is recorded.
 *
 * Automation: knob moves (PARAM, one lane per id), pitch bend, mod wheel and pressure are lanes. A move recorded in
 * an overdub replaces that lane's older moves for the stretch it covers (while the moves keep coming). The lanes
 * chase: each loop cycle starts from the lane's first value, and play, unmute, undo and redo set every lane to its
 * value at the play position. A lane no pass has any more goes back to where it was before its first move (`base`;
 * bend to the middle, mod and pressure to 0).
 *
 * Scenes (6 Dec), as Ableton's: each track has a clip a scene (8), and plays one of them; a scene launched moves every
 * track to its clip there at the end of the phrase (the longest loop playing comes round), all starting together;
 * one track can move alone (at the next bar, in time with the rest), to record a part for a scene while another
 * plays. A track's kept clips share its event array with the loop playing: they fill its top (ev[top ..]), the loop
 * the bottom, and a change is two rotations in place (no copy, no second buffer); a clip changing hands is flattened
 * (its visible events, pass 1), so the track's undo history ends there.
 *
 * Threading: everything here runs in the audio context (lp_block). The control side talks to it through
 * commands (looper_cmd_*), queued by app.c and applied at the start of a block. The UI only reads. */
#ifndef LOUPE_LOOPER_H
#define LOUPE_LOOPER_H
#include "loupe.h"

enum { EV_NOTEON, EV_NOTEOFF, EV_PARAM, EV_BEND, EV_PRESS, EV_MOD };
enum { LN_BEND = 256, LN_MOD, LN_PRESS, LN_COUNT };   /* automation lanes: PARAM ids 0..255, then these */

typedef struct {
    uint16_t tick, etick;        /* played at / plays at (0 .. len - 1) */
    uint8_t kind, d1, d2;        /* NOTEON/OFF: note, velocity; PARAM: id, value; BEND: lsb, msb; PRESS, MOD: value */
    uint8_t born, dead;          /* passes */
    uint8_t cyc;                 /* the loop cycle (low 8 bits) it would first play in: skipped then, it was heard live */
} lev_t;

enum { TS_EMPTY, TS_ARMED, TS_REC, TS_PLAY };   /* track state; TS_PLAY includes overdubbing (od) */
enum { CQ_BEAT, CQ_HALF, CQ_BAR };
enum { QG_8, QG_16, QG_32, QG_8T, QG_16T, QG_COUNT };
enum { XP_STOPPED, XP_COUNTIN, XP_PLAYING };

typedef struct {
    lev_t ev[LP_MAXEV];
    uint16_t nev;
    uint16_t len;                /* loop length in ticks, 0 = none */
    int32_t anchor;              /* global tick of position 0 */
    int32_t start;               /* (new) the tick the part begins at: it plays from there on (0: from the start) */
    uint8_t once;                /* (new) a part of the timeline: it plays once, from start to start + len (0: a loop, as before) */
    uint8_t sound;               /* (new) the sound the part was recorded with: 1 + its place in the song's sounds (0: the track's own) */
    int32_t rec_start;           /* TS_ARMED / TS_REC: global tick the take starts at */
    int32_t close_at;            /* TS_REC: the boundary it closes at (0x7fffffff = open) */
    uint8_t state, od;           /* od: overdubbing a playing loop */
    uint8_t cur_pass, max_pass, rec_pass, fresh_pass;
    uint8_t sess_pass;           /* overdubbing: the session's first pass (its cycles are passes from here on) */
    uint8_t pend;                /* overdubbing: this cycle's pass begins at its first change */
    uint8_t muted, replace;
    int8_t transpose;            /* semitones the loop's notes play at (-24..24); what is played in is stored back by it */
    uint8_t q_on, q_grid, q_str; /* quantize: on, grid (QG_*), strength 0..100 % */
    uint8_t swing;               /* 0..127: the off-beats of the grid (1/16 when quantize is off) late, up to a triplet */
    uint8_t wraps;               /* loop cycles played (low 8 bits) */
    uint16_t cursor;             /* next event to play */
    uint16_t pos;                /* last playback position (for the UI) */
    uint16_t full;               /* 1 once an event was dropped for lack of room */
    uint8_t held[16];            /* notes whose note-on is in the loop and whose key is still down (bitmap) */
    int16_t touch_tick[LN_COUNT];   /* automation: the tick of this pass's last event in each lane, -1 none */
    uint8_t base[256];           /* a PARAM lane's value before its first recorded move (has_base) */
    uint8_t has_base[32];
    struct { uint8_t pass; uint16_t from, to; } lenh[8];   /* length edits: the pass, the length before and after */
    uint8_t nlenh;
} track_lp_t;

#define LP_SCENES 8
typedef struct { int32_t start; uint16_t len, off, n; uint8_t sound, used; } lpart_t;   /* a waiting part (looper.c) */
typedef struct { uint16_t off, n, len; } lclip_t;   /* a kept clip: ev[off .. off + n) of its track, its length */
typedef struct {
    lclip_t c[LP_SCENES];        /* each scene's clip (len 0: none); the one of the scene playing unused (the loop) */
    uint16_t top;                /* the kept clips fill ev[top .. LP_MAXEV): the loop has ev[0 .. top) */
    uint8_t cur;                 /* the scene the track plays */
    int8_t next;                 /* the scene it moves to at `at` (-1 none) */
    uint8_t align;               /* (moving alone: in time with the loops playing; with a scene: from its start) */
    int32_t at;
} tscene_t;

/* (17 Dec) the song: scenes in order, each for a number of bars, played through by themselves while it is on. A
 * step's scene LP_SONG_NONE ends the song there; at its end it starts again from the top, or stops */
#define LP_SONG_STEPS 16
#define LP_SONG_NONE 8
typedef struct {
    uint8_t on;                  /* it plays the scenes */
    uint8_t end_stop;            /* at its end: 0 again from the top, 1 the loops stop */
    int8_t step;                 /* the step playing (-1: none yet; while playing, the first starts at next_at) */
    uint8_t sc[LP_SONG_STEPS];   /* each step's scene, 0..7 (LP_SONG_NONE: the song ends before it) */
    uint8_t bars[LP_SONG_STEPS]; /* and its bars, 1..64 */
    int32_t next_at;             /* the tick the next step starts */
} lsong_t;

typedef struct {
    track_lp_t t[LP_NTRK];
    tscene_t sc[LP_NTRK];
    lsong_t song;
    uint8_t scene;               /* the scene last launched (the song's) */
    uint8_t scene_prev;          /* the one before it (where clearing the song's scene goes back to) */
    int8_t scene_next;           /* launched, starting at scene_at (-1 none) */
    uint8_t scene_full;          /* tracks a scene copy found no room on (bits; the app tells, then clears) */
    int32_t scene_at;
    int32_t gtick;               /* global tick */
    uint32_t gfrac;              /* its fraction, Q16 */
    uint16_t bpm10;              /* tempo, BPM x 10 */
    uint8_t xport;               /* XP_* */
    uint8_t close_q;             /* CQ_* */
    uint8_t countin;             /* count-in before recording from stop: 1 bar */
    uint8_t met_on;              /* metronome clicks */
    int32_t stop_at;             /* stop at this global tick (end of bar), INT32_MIN = none */
    int32_t last_beat;           /* the last beat the metronome clicked */
    uint8_t clock_src;           /* CLK_INT: Loupe's own tempo, sent as MIDI clock; CLK_USB / CLK_TRS: followed */
    uint8_t ext_run;             /* following: 0 stopped, 1 started (the next clock is tick 0), 2 running */
    uint32_t blocks;             /* blocks played: the audio clock */
    uint32_t clk_at;             /* following: the block the last clock came in (0 none yet) */
} looper_t;

enum { CLK_INT, CLK_USB, CLK_TRS };

extern looper_t LP;

/* what the looper plays: the sound side implements these (synth.c) */
void out_note(int trk, int note, int vel, int on);
void out_param(int trk, int id, int value);
void out_bend(int trk, int value14);
void out_press(int trk, int value);
void out_mod(int trk, int value);
void out_all_off(int trk);

/* (new) a sound, whole: what a part of the timeline is played with (its instrument, patch and settings, not the level) */
typedef struct {
    uint8_t eng, preset, user, edit;
    uint8_t send[2], pan, duck, msend, ins[8], ins_on, vamt;
    int16_t p[32];               /* the part's parameters (SP_COUNT) */
    uint8_t sp[128];             /* a drum kit's sounds' parameters (NSLOT x DS_COUNT) */
} snd_t;
void out_snap(int trk, snd_t *s);                /* the track's sound now */
void out_unsnap(int trk, const snd_t *s);        /* the track sounds as s (what sounds ends) */
void out_click(int accent);

void looper_init(void);
void looper_block(void);                         /* advance one block (LP_BLOCK samples) and play what is due */

/* MIDI clock. As master (CLK_INT) the looper sends a clock every 20 ticks (24 a beat, also while stopped), Start at
 * tick 0 (after the count-in) and Stop. Following (CLK_USB / CLK_TRS), the tempo comes from the clocks' spacing,
 * Start (or Continue) starts the loops at the next clock with no count-in, Stop stops them, and the play position
 * stays locked to the clocks; PLAY and the tempo controls wait for the outside. */
void looper_set_clock(int src);                  /* stops the transport when it changes */
void looper_clock_in(int port, int byte);        /* a real-time byte (audio context) */
static inline int looper_following(void) { return LP.clock_src != CLK_INT; }

/* commands: audio context (app.c applies them from its queue) */
void looper_play(void);
void looper_stop(int at_bar_end);
void looper_rec_button(int trk);                /* arm / start / close / overdub on/off, by the track's state;
                                                 * starting one ends the others' recording (one take at a time) */
void looper_end_recording(int trk);             /* cancel an armed take, close a first take, stop an overdub */
void looper_live(int trk, int kind, int d1, int d2);   /* something played on the track: recorded if recording */
void looper_param(int trk, int id, int value, int old); /* a knob move (old: the value before it), recorded if recording */
int looper_set_length(int trk, int dir);        /* +1 doubles the loop, -1 halves it (an undoable pass); 1 = done */
int looper_clear_auto(int trk);                 /* drop the knob, wheel and pressure moves (an undoable pass) */
void looper_undo(int trk);                      /* the track's last pass (the history: looper_undo_any) */
void looper_redo(int trk);
int looper_undo_any(void);                      /* the newest step of any track: a first take being recorded is
                                                 * cancelled, else the history's last pass; the track, -1 none */
int looper_redo_any(void);
int looper_undo_peek(void);                     /* the track the next undo / redo acts on, -1 none (any context) */
int looper_redo_peek(void);
#define LP_UNDO_STEPS 32
void looper_clear(int trk);
void looper_mute(int trk, int on);
void looper_set_quant(int trk, int on, int grid, int strength);
void looper_set_swing(int trk, int swing);      /* 0..127 */
void looper_set_tempo(int bpm10);
void looper_set_transpose(int trk, int semis);  /* -24..24: what sounds moves at once (notes held end where they began) */
void looper_copy(int src, int dst);             /* dst becomes src's loop (as it sounds now, one pass, in phase with
                                                 * it) and settings; dst's own loop and history go (its other
                                                 * scenes' clips stay) */
/* scenes: launched, every track to its clip in scene s at the end of the phrase (at once while stopped; copy: s
 * empty gets the loops playing first, so it starts as the scene playing); a track alone to its clip in s at the next
 * bar (its own record button: at once); a scene cleared (the loops playing it emptied, the kept clips dropped) */
void looper_scene(int s, int copy);
void looper_scene_copy(int s, int tracks);      /* these tracks' loops (bits) kept as their clips in scene s (where
                                                 * they have none there); nothing moves */
void looper_scene_cancel(void);                 /* the changes waiting: none */
void looper_track_scene(int trk, int s);
void looper_scene_clear(int s);                /* (the song's scene: then back to the one before, at once) */
int looper_song_len(void);                      /* (17 Dec) the song's steps (to the first LP_SONG_NONE) */
void looper_song_on(int on);                    /* on: from its first step (at once when stopped, else at the next
                                                 * bar); off: what it had waiting dropped */
void looper_song_set(int step, int scene, int bars);   /* (a step written: heard from when it comes next) */
/* (new) the playhead: move the play position by whole beats (negative: back), the loops keeping their phase to one
 * another and to the grid. Stopped, it moves the place the next start goes on from. looper_seek_ok() says why it can't (0: it can): 1 counting in, 2 recording, 3 a scene, the
 * song or a stop waiting, 4 following an outside clock. Going back stops at the start (tick 0). */
/* (new) the A-B loop (EDIT, knob 2): turn right to set A, again for B; left clears it. looper_ab_check says why a step
 * can't be made: 1 not playing, 2 B must come after A, 3 set already, 4 nothing to clear */
int looper_ab_state(void);                       /* 0 off, 1 A set, 2 on */
void looper_ab_times(uint32_t *a, uint32_t *b);  /* the time at A and at B, seconds */
int looper_ab_check(int dir);
void looper_ab_step(int dir);
/* (new) the timeline: a part begins where its first take began and plays from there on, not before. 0 is the old way:
 * every loop from the start (the tests were written for it) */
void looper_set_timeline(int on);
int32_t looper_part_end(const track_lp_t *t);    /* where a part ends (a loop, or the timeline off: far on) */
void looper_seek_s(int secs);                    /* the playhead on (negative: back) to the whole second of the time shown, secs on */
int32_t looper_part_start(const track_lp_t *t);  /* where its part begins (0 with the timeline off) */
uint32_t looper_loop_time_s(void);               /* the place in the longest loop, in seconds: it wraps with the loop */
/* (new) parts: a track keeps one part loaded (the loop it plays and records on) and up to LP_PARTS waiting, each with
 * its own start, length and sound; the playhead entering a waiting part loads it, and the track takes its sound. The
 * song's sounds (LP_SOUNDS) are kept once each, however many parts use them */
#define LP_PARTS 4
#define LP_SOUNDS 12
#define LP_STORE 700             /* events the waiting parts keep, 5 bytes each */
int looper_part_count(int trk);                  /* parts of the track, the loaded one first */
int looper_part_get(int trk, int k, int32_t *start, int32_t *len, int *sound, int *loaded);   /* sound: 0 the track's own */
int looper_part_note(int trk, int k, int n, int32_t *tick, int *note);   /* the n-th note of part k: 1 when there is one */
int looper_sound_count(void);
const snd_t *looper_sound(int idx);              /* idx 1.. */
int looper_parts_full(void);                     /* a part could not be kept (no room): 1, then it clears */
void looper_parts_leave(void);                   /* every track back to its own sound (stop; a session load) */
void looper_parts_forget(void);                  /* no waiting parts, no sounds (a session load) */
int looper_part_wait_new(int trk, int32_t start, int len, int sound, int n);   /* a session's waiting part (then its n events) */
int looper_part_wait_put(const uint8_t *ev5);    /* the next event of it: tick (2), kind, d1, d2 */
int looper_sound_load(int idx, const snd_t *s);  /* a session's sound at idx (1..) */
int looper_part_wait_get(int trk, int k, int32_t *start, int *len, int *sound, int *n);   /* the k-th waiting part */
void looper_part_wait_ev(int trk, int k, int r, uint8_t *ev5);   /* its r-th event */

/* (new) markers on the timeline (EDIT, knob 8): turn right puts the next number at the playhead, left takes the last away */
#define LP_MARKS 100
int looper_mark_count(void);
int32_t looper_mark_tick(int i);                 /* marker i + 1's place (ticks) */
void looper_mark_step(int dir);
void looper_mark_load(int n, const int32_t *ticks);   /* a session's markers */
/* (new) the selection on the timeline (EDIT, knob 4): from the playhead, right makes it longer, left shorter; SHIFT + a
 * track's bottom pad then deletes only what the selection holds on that track (an undoable pass) */
int looper_sel_get(int32_t *a, int32_t *b);      /* 1 when there is one: from a to b (ticks) */
void looper_sel_step(int dir, int secs);
void looper_sel_clear(void);
int looper_delete_sel(int trk);                  /* 1 when something was deleted */
int32_t looper_park(void);                       /* (new) where the playhead stands while stopped (ticks) */
int32_t looper_park_pos(const track_lp_t *t);    /* ... and where that is in a loop */
void looper_rewind(void);                        /* STOP again: back to the start */
void looper_set_resume(int on);                  /* 0: STOP rewinds to the start (the old way) */
uint32_t looper_time_s(void);                    /* (new) seconds played since the start */
int looper_seek_ok(void);
void looper_seek(int beats);
uint32_t looper_tick_inc(void);                 /* ticks a block, Q16 (the tempo, led or followed) */

/* queries (any context) */
int looper_bar_beat(int *bar, int *beat);        /* 1-based; returns 0 while stopped */
int looper_track_bars(const track_lp_t *t);      /* length in bars, rounded up */
int looper_visible_count(const track_lp_t *t);
int looper_auto_lanes(const track_lp_t *t);      /* automation lanes with visible moves */
int looper_track_scene_used(int trk, int s);     /* the track has a loop in scene s (playing it or kept) */
int looper_scene_used(int s);                    /* any track has */
int looper_scenes_in_use(void);                  /* anything beyond scene 1 (a kept clip, a scene, a change) */

/* loading a session (the audio held): a track's loop from scratch, its events one by one (pass 1, no history) */
void looper_load_begin(int trk, int len);       /* len 0: an empty track */
void looper_load_event(int trk, int tick, int kind, int d1, int d2);
void looper_load_end(int trk);                  /* after its quantize settings are set */
void looper_load_scenes(int song);              /* no kept clips, every track on scene `song` (before the tracks) */
void looper_load_track_scene(int trk, int cur);
int looper_load_clip(int trk, int s, int len, int n);  /* a kept clip (after the track's loop): 0 if it can't be */
void looper_load_clip_event(int trk, int s, int k, int tick, int kind, int d1, int d2);
static inline int looper_is_auto(const lev_t *e) { return e->kind >= EV_PARAM; }
static inline int looper_has_loop(const track_lp_t *t) { return t->len && t->cur_pass; }
static inline int looper_recording(const track_lp_t *t) { return t->state == TS_REC || (t->state == TS_PLAY && t->od); }
extern const uint16_t QG_TICKS[QG_COUNT];
extern const char *const QG_NAME[QG_COUNT];

#endif
