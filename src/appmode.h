/* APP MODE: double-click BT and the knobs, faders, REC and PLAY drive the laptop app instead of the keyboard.
 * Works in any firmware that can send MIDI: include this in ONE file, give it midi_send() and a millisecond
 * clock, and call the three functions first thing in your handlers (1 = used, so return).
 * Sent on channel 16: CC20-27 knobs (64 + steps), CC30-33 faders, CC40 REC, CC41 PLAY, CC42 mode.
 * In SMK mode only CC43 (REC) and CC44 (PLAY) are sent. */
#ifndef APPMODE_H
#define APPMODE_H
#include <stdint.h>
static int appmode_on;
static uint32_t appmode_tap, appmode_down;   /* when a quick tap ended, when BT went down (0: not) */

/* returns 0: not ours, 1: used, 2: used and the mode just changed */
static int appmode_button(int is_bt, int is_rec, int is_play, int down, uint32_t now)
{
    /* a double click: a quick tap, then BT again soon after, with nothing else touched */
    if (is_bt && down) {
        if (appmode_tap && now - appmode_tap >= 40u && now - appmode_tap < 350u) {
            appmode_tap = appmode_down = 0;
            appmode_on = !appmode_on;
            midi_send(0xBF, 42, appmode_on ? 127 : 0);
            return 2;
        }
        appmode_tap = 0;
        appmode_down = now ? now : 1;
    }
    if (is_bt && !down) {
        appmode_tap = appmode_down && now - appmode_down < 250u ? (now ? now : 1) : 0;
        appmode_down = 0;
    }
    /* SMK mode: REC and PLAY still do their job, and the app is told too (not with BT held) */
    if (!appmode_on && down && (is_rec || is_play) && !appmode_down)
        midi_send(0xBF, is_rec ? 43 : 44, 127);
    if (down && !is_bt)
        appmode_tap = appmode_down = 0;
    if (!appmode_on)
        return 0;
    if (down && (is_rec || is_play))
        midi_send(0xBF, is_rec ? 40 : 41, 127);
    return is_bt || is_rec || is_play;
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
