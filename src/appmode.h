/* APP MODE: double-click BT and the knobs, faders, REC and PLAY drive the laptop app instead of the keyboard.
 * Works in any firmware that can send MIDI: include this in ONE file, give it midi_send() and a millisecond
 * clock, and call the three functions first thing in your handlers (1 = used, so return).
 * Sent on channel 16: CC20-27 knobs (64 + steps), CC30-33 faders, CC40 REC, CC41 PLAY, CC42 mode, CC43 SEC (SEQ).
 * In APP mode the keys are also sent as notes on channel 1.
 * In SMK mode: CC44 (PLAY). Both modes: CC45 the track really recording (127 none), CC46 linked (0: not). */
#ifndef APPMODE_H
#define APPMODE_H
#include <stdint.h>
static int appmode_on, appmode_unlinked;
static int appmode_sec;                          /* SEC: the app's Sampler section (SEQ twice) */
static int appmode_bank;                         /* SEC: effect bank, 0..13 */
static uint32_t appmode_bank_tap;               /* the first KNOB BANK tap (0: none) */
static uint32_t appmode_sec_tap;                 /* the first SEQ tap, when (0: none) */
static int appmode_rec_told = 127;
static uint32_t appmode_tap, appmode_down;   /* when a quick tap ended, when BT went down (0: not) */

/* returns 0: not ours, 1: used, 2: used and the mode just changed */
static int appmode_button(int is_bt, int is_rec, int is_play, int is_seq, int is_patch, int is_para, int is_fx, int is_bank, int is_arp, int down, uint32_t now)
{
    /* a double click: a quick tap, then BT again soon after, with nothing else touched */
    if (is_bt && down && !appmode_unlinked) {
        if (appmode_tap && now - appmode_tap >= 40u && now - appmode_tap < 350u) {
            appmode_tap = appmode_down = 0;
            appmode_on = !appmode_on;
            appmode_sec = 0;
            appmode_sec_tap = 0;
            midi_send(0xBF, 42, appmode_on ? 127 : 0);
            return 2;
        }
        appmode_tap = 0;
        appmode_down = now ? now : 1;
    } else if (is_bt && down) {
        appmode_down = now ? now : 1;
    }
    if (is_bt && !down) {
        appmode_tap = appmode_down && now - appmode_down < 250u ? (now ? now : 1) : 0;
        appmode_down = 0;
    }
    /* SMK mode: PLAY still does its job, and the app is told too (not with BT held). REC is told by
     * appmode_tick, when recording really starts: after the count-in */
    if (!appmode_on && !appmode_unlinked && down && is_play && !appmode_down)
        midi_send(0xBF, 44, 127);
    if (down && !is_bt)
        appmode_tap = appmode_down = 0;
    if (!appmode_on)
        return 0;
    if (down && (is_rec || is_play))
        midi_send(0xBF, is_rec ? 40 : 41, 127);
    if (down && is_seq) {                        /* twice: into / out of SEC; once in SEC: Whole */
        if (appmode_sec_tap && now - appmode_sec_tap < 350u) {
            appmode_sec_tap = 0;
            appmode_sec = !appmode_sec;
            appmode_bank = 0;
            midi_send(0xBF, 43, appmode_sec ? 127 : 0);
        } else {
            appmode_sec_tap = now ? now : 1;
        }
    }
    if (appmode_sec && down && (is_patch || is_para || is_fx))
        midi_send(0xBF, is_patch ? 47 : is_para ? 48 : 49, 127);    /* Gate, Loop, Freeze */
    if (appmode_sec && down && is_bank)
    {                                             /* KNOB BANK: once next bank, twice sequences */
        if (appmode_bank_tap && now - appmode_bank_tap < 350u) {
            appmode_bank_tap = 0;
            midi_send(0xBF, 120, 127);
        } else {
            appmode_bank_tap = now ? now : 1;
        }
    }
    if (appmode_sec && down && is_arp)
        midi_send(0xBF, 77, 127);                 /* ARP on / off in the app */
    return (appmode_sec && is_arp) || (appmode_sec && is_bank) || is_bt || is_rec || is_play || is_seq || (appmode_sec && (is_patch || is_para || is_fx));
}

/* call once a frame. rec: the track being recorded now (not counting in), 127 none.
 * returns 1 when BT has just been held alone for 0.8 s: the app was disconnected or connected again */
static int appmode_tick(uint32_t now, int rec)
{
    if (appmode_bank_tap && now - appmode_bank_tap >= 350u) {  /* a single KNOB BANK tap */
        appmode_bank_tap = 0;
        if (appmode_sec) {
            appmode_bank = (appmode_bank + 1) % 14;
            midi_send(0xBF, 76, appmode_bank);
        }
    }
    if (appmode_sec_tap && now - appmode_sec_tap >= 350u) {    /* a single SEQ tap */
        appmode_sec_tap = 0;
        if (appmode_sec)
            midi_send(0xBF, 50, 127);                           /* Whole */
    }
    if (appmode_down && now - appmode_down >= 800u) {
        appmode_down = appmode_tap = 0;
        appmode_unlinked = !appmode_unlinked;
        appmode_on = 0;
        appmode_sec = 0;
        appmode_sec_tap = 0;
        appmode_rec_told = 127;
        midi_send(0xBF, 46, appmode_unlinked ? 0 : 127);
        return 1;
    }
    if (!appmode_unlinked && rec != appmode_rec_told) {
        appmode_rec_told = rec;
        midi_send(0xBF, 45, rec);
    }
    return 0;
}

static int appmode_knob(int k, int steps)
{
    appmode_tap = appmode_down = 0;
    if (!appmode_on)
        return 0;
    if (steps && k >= 0 && k < 8)
        midi_send(0xBF, 20 + k, 64 + (steps > 63 ? 63 : steps < -63 ? -63 : steps));
    return 1;
}

static int appmode_fader(int i, int v)
{
    appmode_tap = appmode_down = 0;
    if (!appmode_on)
        return 0;
    if (i >= 0 && i < 4)
        midi_send(0xBF, 30 + i, v < 0 ? 0 : v > 127 ? 127 : v);
    return 1;
}
#endif
