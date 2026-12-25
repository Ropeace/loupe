/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the screen (240 x 240). Drawn as a whole scene per band (gfx.c clips). Reads the app, the looper and the
 * synth; changes nothing. Layout: the spec's "Screen and UI" section and its mockups. */
#include "app.h"
#include "looper.h"
#include "synth.h"
#include "arp.h"
#include "gfx.h"
#include "font_data.h"

#define C_BG RGB(16, 16, 18)
#define C_INK RGB(236, 236, 236)
#define C_SOFT RGB(170, 170, 170)
#define C_DIM RGB(85, 85, 85)
#define C_MUTED RGB(120, 120, 120)
#define C_ACC ui_acc             /* the theme's accent (Global -> THEME) */
#define C_ACC_INK ui_acc_ink     /* text on it */
#define C_ACC_DIM ui_acc_dim     /* the header's unlit beat dots */
static uint16_t ui_acc, ui_acc_ink, ui_acc_dim;
#define C_SEL RGB(35, 35, 39)
#define C_LANE RGB(42, 42, 46)
#define C_FOOT RGB(27, 27, 30)
#define C_LINE RGB(42, 42, 44)
#define C_REC RGB(226, 75, 74)
#define C_REC_SOFT RGB(240, 149, 149)
#define C_OD RGB(240, 128, 60)

#define HDR_H 20
#define FOOT_Y 220
#define ROW_Y0 22
#define ROW_H 24

static uint16_t rgb565(uint32_t c) { return RGB((c >> 16) & 255, (c >> 8) & 255, c & 255); }

static int blink(uint32_t period) { return (APP.now / (period / 2u)) & 1u; }

static void scat(char *d, const char *s)
{
    while (*d)
        d++;
    while ((*d++ = *s++))
        ;
}

/* ---------------------------------------------------------------- header --- */
/* the track's sound by name: a user patch's (5 Dec) when it came from one still in the bank, else its preset's */
static const char *sound_name(int t)
{
    static char b[UP_NAME + 1];
    int u = synth_user(t), e = synth_engine(t), k;
    if (u && UPATCH[u - 1].used && UPATCH[u - 1].eng == e) {
        for (k = 0; k < UP_NAME; k++)
            b[k] = UPATCH[u - 1].name[k];
        for (k = UP_NAME; k > 0 && b[k - 1] == ' '; k--)
            ;
        b[k] = 0;
        return b;
    }
    return synth_preset_name(e, synth_preset(t));
}

static void header_bar(const char *left, const char *right)
{
    gfx_fill(0, 0, SCR_W, HDR_H, C_ACC);
    gfx_text(8, 0, &FONT_M, left, C_ACC_INK);
    gfx_text_r(232, 0, &FONT_M, right, C_ACC_INK);
}

#define C_SELY RGB(236, 196, 40)            /* (new) the selection: yellow */
#define C_SELBG RGB(88, 76, 16)
#define C_MARK RGB(90, 210, 255)             /* (new) the markers */

static void main_header(void)
{
    char b[24];
    int bar, beat, playing = looper_bar_beat(&bar, &beat), x, i;
    gfx_fill(0, 0, SCR_W, HDR_H, C_ACC);
    if (LP.xport == XP_PLAYING)
        gfx_tri_right(7, 4, 12, C_ACC_INK);
    else if (LP.xport == XP_COUNTIN)
        gfx_disc(12, 10, 5, blink(250) ? C_REC : C_ACC_INK);
    else
        gfx_fill(7, 5, 10, 10, C_ACC_INK);
    fmt_int(b, LP.bpm10 / 10);
    if (LP.bpm10 % 10) {
        char d[4] = {'.', (char)('0' + LP.bpm10 % 10), 0, 0};
        scat(b, d);
    }
    if (looper_following()) {                     /* the tempo comes from a clock: which, and whether it ticks */
        int ticking = LP.clk_at && LP.blocks - LP.clk_at < 700u;
        scat(b, LP.clock_src == CLK_USB ? " USB" : " TRS");
        if (!ticking && blink(500))
            b[0] = 0;
    } else {
        scat(b, " BPM");
    }
    gfx_text(23, 0, &FONT_M, b, C_ACC_INK);
    if (APP.edit) {                               /* (new) EDIT: the knobs edit the loops (the beat dots make room) */
        gfx_round(97, 3, 52, 14, 3, C_ACC_INK);
        gfx_text_c(123, 2, &FONT_S, "EDIT", C_ACC);
    }
    for (i = 0; i < 4 && !APP.edit; i++) {        /* the beat dots */
        int cx = 101 + i * 12;
        if (playing && LP.xport == XP_PLAYING && beat == i + 1)
            gfx_disc(cx, 10, 4, C_ACC_INK);
        else if (playing && LP.xport == XP_COUNTIN && beat == i + 1)
            gfx_disc(cx, 10, 4, C_REC);
        else
            gfx_ring(cx, 10, 4, 1, C_ACC_DIM);
    }
    x = 236;
    if (playing && LP.xport == XP_PLAYING) {
        {                                        /* (new) the time played, m:ss (h:mm:ss from an hour), not the bar */
            char t[16], d[8];
            uint32_t sec = APP.edit && APP.zoom ? looper_time_s() : looper_loop_time_s(), h = sec / 3600, m = (sec / 60) % 60, sc = sec % 60;
            t[0] = 0;
            if (h) {
                fmt_int(d, (int)h);
                scat(t, d);
                scat(t, ":");
                if (m < 10)
                    scat(t, "0");
            }
            fmt_int(d, (int)m);
            scat(t, d);
            scat(t, ":");
            if (sc < 10)
                scat(t, "0");
            fmt_int(d, (int)sc);
            scat(t, d);
            gfx_text_r(x, 0, &FONT_M, t, C_ACC_INK);
            x -= gfx_text_w(&FONT_M, t) + 6;
        }
    } else if (LP.xport == XP_COUNTIN) {
        gfx_text_r(x, 0, &FONT_M, "COUNT-IN", C_ACC_INK);
        x -= gfx_text_w(&FONT_M, "COUNT-IN") + 6;
    } else if (looper_park() > 0) {              /* (new) stopped where the playhead stands: its time */
        char t[16];
        fmt_mss(t, APP.edit && APP.zoom ? looper_time_s() : looper_loop_time_s());
        gfx_text_r(x, 0, &FONT_M, t, C_ACC_INK);
        x -= gfx_text_w(&FONT_M, t) + 6;
    } else {
        gfx_text_r(x, 0, &FONT_M, "STOP", C_ACC_INK);
        x -= gfx_text_w(&FONT_M, "STOP") + 6;
    }
    if (looper_scenes_in_use() || APP.padmode == PM_SCENES) {   /* the scene: S1; S1>2 while 2 waits (blinking) */
        char sb[12] = "S", d[4];
        int w;
        fmt_int(d, LP.scene + 1);
        scat(sb, d);
        if (LP.scene_next >= 0) {
            scat(sb, ">");
            fmt_int(d, LP.scene_next + 1);
            scat(sb, d);
        }
        w = gfx_text_w(&FONT_S, sb) + 8;
        if (x - w >= 144) {
            int wait = LP.scene_next >= 0 && blink(500);
            gfx_round(x - w, 3, w, 14, 3, wait ? C_ACC_DIM : C_ACC_INK);
            gfx_text(x - w + 4, 2, &FONT_S, sb, wait ? C_ACC_INK : C_ACC);
            x -= w + 3;
        }
    }
    if (LP.met_on) {                              /* the metronome badge (where it fits right of the dots) */
        int w = gfx_text_w(&FONT_S, "MET") + 8;
        if (x - w >= 144) {
            gfx_round(x - w, 3, w, 14, 3, C_ACC_INK);
            gfx_text(x - w + 4, 2, &FONT_S, "MET", C_ACC);
            x -= w + 3;
        }
    }
    if (synth_fx(FXG_BYPASS)) {                   /* the effects bypassed: FX in red */
        int w = gfx_text_w(&FONT_S, "FX") + 8;
        if (x - w >= 144) {
            gfx_round(x - w, 3, w, 14, 3, C_ACC_INK);
            gfx_text(x - w + 4, 2, &FONT_S, "FX", C_REC_SOFT);
        }
    }
}

/* ---------------------------------------------------------------- footer --- */
static void footer_bar(void)
{
    char b[40], v[16];
    int t = APP.sel;
    const track_lp_t *tr = &LP.t[t];
    gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, C_FOOT);
    gfx_fill(0, FOOT_Y, SCR_W, 1, C_LINE);
    if (APP.padmode == PM_SCENES && APP.hold_trk >= 0) {   /* track pads held: a scene pad moves them alone, with
                                                  * SHIFT copies them there */
        int t, n = 0;
        for (t = 0; t < LP_NTRK; t++)
            n += APP.hold_mask >> t & 1;
        b[0] = 0;
        if (n > 1) {
            fmt_int(b, n);
            scat(b, " TRACKS");
        } else {
            scat(b, TRACK_NAME[APP.hold_trk]);
        }
        scat(b, APP.shift ? ": TAP A SCENE TO COPY TO" : ": A SCENE (SHIFT: A COPY)");
        gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, rgb565(TRACK_RGB[APP.hold_trk]));
        gfx_text_c(SCR_W / 2, FOOT_Y + 1, &FONT_M, b, C_BG);
        return;
    }
    if (APP.copy_on) {                            /* copy track: where to? */
        b[0] = 0;
        scat(b, "COPY ");
        scat(b, TRACK_NAME[t]);
        scat(b, " TO: PRESS A TRACK PAD");
        gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, C_ACC);
        gfx_text_c(SCR_W / 2, FOOT_Y + 1, &FONT_M, b, C_ACC_INK);
        return;
    }
    fmt_int(b, t + 1);
    {
        int x = gfx_text(8, FOOT_Y + 1, &FONT_M, b, rgb565(TRACK_RGB[t]));
        b[0] = 0;
        scat(b, " ");
        scat(b, TRACK_NAME[t]);
        scat(b, " - ");
        if (synth_engine(t) == ENG_DRUMS)
            scat(b, synth_drum_name(t, synth_edit_slot(t)));
        else
            scat(b, sound_name(t));
        gfx_text(x, FOOT_Y + 1, &FONT_M, b, C_INK);
    }
    {
        int w = gfx_text_w(&FONT_S, tr->replace ? "RPL" : "OVR") + 10;
        gfx_round(232 - w, FOOT_Y + 3, w, 15, 3, C_ACC);
        gfx_text(232 - w + 5, FOOT_Y + 2, &FONT_S, tr->replace ? "RPL" : "OVR", C_ACC_INK);
        b[0] = 0;
        if (ARP.s[t].on)
            scat(b, "ARP ");
        if (tr->transpose) {
            if (tr->transpose > 0)
                scat(b, "+");
            fmt_int(v, tr->transpose);
            scat(b, v);
            scat(b, " ");
        }
        if (tr->q_on) {
            scat(b, "Q ");
            scat(b, QG_NAME[tr->q_grid]);
        } else {
            scat(b, "Q OFF");
        }
        (void)v;
        gfx_text_r(232 - w - 8, FOOT_Y + 2, &FONT_S, b, C_SOFT);
    }
}

/* ------------------------------------------------------------ track rows --- */
static void lane(int x, int y, int w, int h, const track_lp_t *t, uint16_t col)
{
    int nb, unit, b, filled_to, gap = 1;
    int32_t len, pos;
    if (t->state == TS_ARMED) {
        uint16_t c = blink(400) ? C_REC : C_LINE;
        gfx_frame(x, y, w, h, 1, c);
        return;
    }
    if (t->state == TS_REC) {                     /* the first take grows bar by bar */
        int32_t el = LP.gtick - t->rec_start;
        int32_t total = t->close_at != 0x7fffffff ? t->close_at - t->rec_start : 0;
        int bars;
        if (el < 0)
            el = 0;
        bars = total ? (total + LP_BAR - 1) / LP_BAR : el / LP_BAR + 1;
        if (bars > LP_MAXBARS)
            bars = LP_MAXBARS;
        if (bars < 1)
            bars = 1;
        unit = LP_BAR;
        if (total && total < LP_BAR) {
            unit = LP_BEAT;
            bars = total / LP_BEAT;
        }
        for (b = 0; b < bars; b++) {
            int bx = x + b * (w + gap) / bars, bw = x + (b + 1) * (w + gap) / bars - gap - bx;
            int32_t s = b * unit, f = el - s;
            gfx_fill(bx, y, bw, h, C_LANE);
            if (f > 0)
                gfx_fill(bx, y, f >= unit ? bw : (int)(bw * f / unit), h, C_REC);
        }
        return;
    }
    if (!looper_has_loop(t)) {
        int i;
        for (i = 0; i < w; i += 4) {              /* dashed outline */
            gfx_fill(x + i, y, 2, 1, RGB(58, 58, 62));
            gfx_fill(x + i, y + h - 1, 2, 1, RGB(58, 58, 62));
        }
        gfx_fill(x, y, 1, h, RGB(58, 58, 62));
        gfx_fill(x + w - 1, y, 1, h, RGB(58, 58, 62));
        return;
    }
    len = t->len;
    unit = len >= LP_BAR ? LP_BAR : LP_BEAT;
    nb = (len + unit - 1) / unit;
    pos = LP.xport == XP_PLAYING ? t->pos : 0;
    if (t->state == TS_PLAY && t->od)
        col = t->replace ? C_REC : C_OD;
    if (t->muted)
        col = gfx_mix(col, C_BG, 180);
    filled_to = 0;
    for (b = 0; b < nb; b++) {
        int bx = x + b * (w + gap) / nb, bw = x + (b + 1) * (w + gap) / nb - gap - bx;
        int32_t s = (int32_t)b * unit, e = s + unit > len ? len : s + unit;
        gfx_fill(bx, y, bw, h, t->muted ? RGB(30, 30, 33) : C_LANE);
        if (LP.xport == XP_PLAYING) {
            if (pos >= e)
                gfx_fill(bx, y, bw, h, col);
            else if (pos > s)
                gfx_fill(bx, y, (int)(bw * (pos - s) / (e - s)), h, col);
        }
        (void)filled_to;
    }
}

/* --------------------------------------------------------------- overlays --- */
static void popup(void)
{
    int x = 18, y = 128, w = SCR_W - 36, h = 72;
    gfx_round(x, y, w, h, 6, RGB(28, 28, 32));
    gfx_frame(x + 2, y, w - 4, h, 1, RGB(60, 60, 66));
    gfx_text(x + 12, y + 4, &FONT_S, APP.pop_label, C_SOFT);
    gfx_text(x + 12, y + 16, &FONT_L, APP.pop_value, C_ACC);
    if (APP.pop_frac >= 0) {
        gfx_fill(x + 12, y + h - 12, w - 24, 5, C_LANE);
        gfx_fill(x + 12, y + h - 12, (w - 24) * lp_clamp(APP.pop_frac, 0, 256) / 256, 5, C_ACC);
    }
}

static void toast_box(void)
{
    int w = gfx_text_w(&FONT_S, APP.toast) + 20, x = (SCR_W - w) / 2;
    int y = APP.page == PG_MAIN ? 194 : FOOT_Y - 1;   /* on the pages: over the footer, clear of the knob labels */
    if (APP.page == PG_SOUND && (synth_engine(APP.sel) == ENG_VA || synth_engine(APP.sel) == ENG_KEYS))
        y = 122;                                 /* (the pictures' pages: over the value line, 5 Dec) */
    gfx_round(x, y, w, 22, 5, RGB(44, 44, 50));
    gfx_text_c(SCR_W / 2, y + 3, &FONT_S, APP.toast, C_ACC);
}

static void countin(void)
{
    int32_t b = LP.gtick >= 0 ? 0 : -((LP.gtick - LP_BEAT + 1) / LP_BEAT);   /* 4, 3, 2, 1 */
    char s[2] = {(char)('0' + lp_clamp(b, 1, 4)), 0};
    gfx_fill(0, HDR_H, SCR_W, FOOT_Y - HDR_H, C_BG);
    gfx_text_c(SCR_W / 2, 52, &FONT_XL, s, C_ACC);
    gfx_text_c(SCR_W / 2, 188, &FONT_M, "COUNT-IN", C_SOFT);
}

/* ------------------------------------------------------------- the pages --- */
typedef struct {
    const char *label;
    char value[12];
    int frac;                    /* 0..256, -1 = no bar */
} cell_t;

/* a column's value must fit its 28 pixels: drop the unit, then letters (the large readout shows it whole) */
static void fit_text(char *v, int w)
{
    static const char *const units[] = {"st", "ms", "Hz", "%", "s"};
    int n = 0, i;
    while (v[n])
        n++;
    for (i = 0; i < 5 && gfx_text_w(&FONT_S, v) > w; i++) {
        int u = 0;
        while (units[i][u])
            u++;
        if (n > u && v[n - u - 1] >= '0' && v[n - u - 1] <= '9') {
            int k, same = 1;
            for (k = 0; k < u; k++)
                same &= v[n - u + k] == units[i][k];
            if (same) {
                n -= u;
                v[n] = 0;
            }
        }
    }
    while (n > 1 && gfx_text_w(&FONT_S, v) > w)
        v[--n] = 0;
}

/* the knob page: a large readout of the last knob touched over eight columns, one per knob, left to right */
static void knob_page(const char *title, const char *right, const cell_t *c, const char *big_label,
                      const char *big_value, int big_frac, const char *nav_l, const char *nav_r, int dots, int dot)
{
    int i;
    header_bar(title, right);
    gfx_text(10, 24, &FONT_S, big_label, C_SOFT);
    gfx_text(10, 38, &FONT_L, big_value, C_ACC);
    {
        char k[12] = "KNOB ";
        char n[4];
        fmt_int(n, APP.last_knob + 1);
        scat(k, n);
        gfx_text_r(230, 56, &FONT_S, k, C_MUTED);
    }
    if (big_frac >= 0) {
        gfx_fill(10, 84, 220, 4, C_LANE);
        gfx_fill(10, 84, 220 * lp_clamp(big_frac, 0, 256) / 256, 4, C_ACC);
    }
    gfx_fill(0, 94, SCR_W, 1, C_LINE);
    for (i = 0; i < 8; i++) {
        int x = 1 + i * 30, w = 28, act = i == APP.last_knob;
        if (!c[i].label)
            continue;
        if (act) {
            gfx_fill(x, 98, w, 116, C_SEL);
            gfx_frame(x, 98, w, 116, 1, C_ACC);
        }
        {
            char v[12];
            int k;
            for (k = 0; k < 11 && c[i].value[k]; k++)
                v[k] = c[i].value[k];
            v[k] = 0;
            fit_text(v, w);
            gfx_text_c(x + w / 2, 100, &FONT_S, v, act ? C_ACC : C_SOFT);
        }
        if (c[i].frac >= 0) {
            int bh = 74, fh = bh * lp_clamp(c[i].frac, 0, 256) / 256;
            gfx_fill(x + 8, 118, 12, bh, C_LANE);
            gfx_fill(x + 8, 118 + bh - fh, 12, fh, act ? C_ACC : RGB(138, 138, 144));
        }
        gfx_text_c(x + w / 2, 196, &FONT_S, c[i].label, act ? C_ACC : C_INK);
    }
    gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, C_BG);
    if (nav_l)
        gfx_text(8, 222, &FONT_S, nav_l, C_MUTED);
    if (nav_r)
        gfx_text_r(232, 222, &FONT_S, nav_r, C_MUTED);
    for (i = 0; i < dots; i++) {
        int cx = SCR_W / 2 - (dots - 1) * 6 + i * 12;
        if (i == dot)
            gfx_disc(cx, 230, 3, C_ACC);
        else
            gfx_ring(cx, 230, 3, 1, C_MUTED);
    }
}

/* ------------------------------------------------- the SOUND pages' pictures --- */
/* (5 Dec) the VA's and the DX7 keys' SOUND pages: two pictures of what the page shapes (the panel of the knob in hand
 * lit), the value under them, then the eight knobs in a shorter row */
#define PIC_Y 23
#define PIC_H 98
#define PIC_W 116
#define PIC_X0 3
#define PIC_X1 121
#define PIC_TOP (PIC_Y + 17)             /* the drawing inside a panel: [PIC_TOP, PIC_BOT] */
#define PIC_BOT (PIC_Y + PIC_H - 6)
#define PIC_IN 4                         /* its inset from the panel's sides */
#define PIC_DW (PIC_W - 2 * PIC_IN)
#define ROW_Y 146

static void gline(int x0, int y0, int x1, int y1, uint16_t c)   /* two pixels wide */
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy, n = 0;
    for (;;) {
        int e2 = 2 * e;                          /* (both steps decided on the same error: else it can miss the end) */
        gfx_fill(x0, y0, 2, 2, c);
        if ((x0 == x1 && y0 == y1) || ++n > 600)
            break;
        if (e2 >= dy) {
            e += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            e += dx;
            y0 += sy;
        }
    }
}

static void gdash(int x0, int y0, int x1, int y1, uint16_t c)   /* a dotted line, one pixel */
{
    int n = (x1 > x0 ? x1 - x0 : x0 - x1) + (y1 > y0 ? y1 - y0 : y0 - y1), i;
    for (i = 0; i <= n; i += 4)
        gfx_fill(x0 + (x1 - x0) * i / (n ? n : 1), y0 + (y1 - y0) * i / (n ? n : 1), 2, 1, c);
}

static void panel(int x, const char *title, const char *right, int on)
{
    gfx_round(x, PIC_Y, PIC_W, PIC_H, 4, RGB(23, 23, 26));
    gfx_frame(x, PIC_Y, PIC_W, PIC_H, 1, on ? C_ACC : C_LANE);
    gfx_text(x + 5, PIC_Y + 1, &FONT_S, title, on ? C_ACC : C_SOFT);
    if (right)
        gfx_text_r(x + PIC_W - 5, PIC_Y + 1, &FONT_S, right, C_SOFT);
}

/* a curve through ys[0..PIC_DW], filled below in a dim tint */
static void plot(int x, const int16_t *ys, uint16_t c, uint16_t fill)
{
    int i, x0 = x + PIC_IN;
    for (i = 0; i <= PIC_DW; i++) {
        int y = lp_clamp(ys[i], PIC_TOP, PIC_BOT);
        if (y < PIC_BOT)
            gfx_fill(x0 + i, y + 1, 1, PIC_BOT - y, fill);
    }
    for (i = 1; i <= PIC_DW; i++)
        gline(x0 + i - 1, lp_clamp(ys[i - 1], PIC_TOP, PIC_BOT), x0 + i, lp_clamp(ys[i], PIC_TOP, PIC_BOT), c);
}

static uint16_t pic_ink(int on) { return on ? C_ACC : RGB(176, 176, 182); }
static uint16_t pic_fill(int on) { return on ? gfx_mix(RGB(23, 23, 26), C_ACC, 48) : RGB(34, 34, 38); }

/* a filter's response: its type (VF_*), cutoff and resonance 0..127, its envelope amount -63..63 as an arrow */
static void pic_filter(int x, int type, int cut, int res, int env, int on)
{
    static const char *const T[VF_COUNT] = {"LP12", "LP24", "BP", "HP"};
    int16_t ys[PIC_DW + 1];
    int i, fc = 8 + cut * (PIC_DW - 16) / 127, y0 = PIC_TOP + 22, amp = res * 24 / 127, w = 12 - res * 6 / 127;
    panel(x, "FILTER", T[lp_clamp(type, 0, VF_COUNT - 1)], on);
    for (i = 0; i <= PIC_DW; i++) {
        int d = i - fc, y = y0, a = d < 0 ? -d : d, b = w * w - d * d;
        if (type == VF_LP12 && d > 0)
            y += d;
        else if (type == VF_LP24 && d > 0)
            y += 2 * d;
        else if (type == VF_HP && d < 0)
            y += -2 * d;
        else if (type == VF_BP)
            y += a;
        if (b > 0)
            y -= amp * b / (w * w);
        ys[i] = (int16_t)y;
    }
    plot(x, ys, pic_ink(on), pic_fill(on));
    gdash(x + PIC_IN + fc, PIC_TOP, x + PIC_IN + fc, PIC_BOT, on ? C_ACC : C_MUTED);
    if (env > 4 || env < -4) {                   /* where the envelope takes the cutoff */
        int e = fc + env * 40 / 63, ya = PIC_TOP + 4;
        e = lp_clamp(e, 2, PIC_DW - 2);
        gdash(x + PIC_IN + fc, ya, x + PIC_IN + e, ya, C_SOFT);
        gline(x + PIC_IN + e, ya, x + PIC_IN + e + (env > 0 ? -4 : 4), ya - 3, C_SOFT);
        gline(x + PIC_IN + e, ya, x + PIC_IN + e + (env > 0 ? -4 : 4), ya + 3, C_SOFT);
    }
}

/* an ADSR (times and sustain 0..127); hi: the stage in hand lit (0..3, -1 none) */
static void pic_adsr(int x, const char *title, int a, int d, int su, int r, int on, int hi)
{
    int x0 = x + PIC_IN, w[4], i, xs[5], ys[5];
    panel(x, title, 0, on);
    w[0] = 2 + a * 30 / 127;
    w[1] = 2 + d * 30 / 127;
    w[3] = 2 + r * 30 / 127;
    w[2] = PIC_DW - w[0] - w[1] - w[3];
    xs[0] = x0;
    for (i = 0; i < 4; i++)
        xs[i + 1] = xs[i] + w[i];
    ys[0] = ys[4] = PIC_BOT;
    ys[1] = PIC_TOP + 2;
    ys[2] = ys[3] = PIC_BOT - su * (PIC_BOT - PIC_TOP - 2) / 127;
    for (i = 0; i < 4; i++) {                    /* the area under it, a column at a time */
        int c;
        for (c = xs[i]; c < xs[i + 1]; c++) {
            int y = ys[i] + (ys[i + 1] - ys[i]) * (c - xs[i]) / (xs[i + 1] - xs[i] ? xs[i + 1] - xs[i] : 1);
            gfx_fill(c, y + 1, 1, PIC_BOT - y, pic_fill(on && hi == i));
        }
    }
    for (i = 0; i < 4; i++)
        gline(xs[i], ys[i], xs[i + 1], ys[i + 1], on && (hi < 0 || hi == i) ? C_ACC : RGB(176, 176, 182));
}

/* a waveform (VW_*, VL_* when lfo), cycles across, amp 0..127; pw 0..127 the square's width */
static int wave_at(int shape, int ph, int pw, int lfo, int cyc)   /* ph 0..255 in the cycle: -127..127 */
{
    if (lfo) {
        static const int8_t SH[8] = {60, -90, 20, 110, -40, -120, 80, -10};
        if (shape == VL_SH)
            return SH[cyc & 7];
        shape = shape == VL_SIN ? VW_SIN : shape == VL_TRI ? VW_TRI : shape == VL_SAW ? VW_SAW : VW_SQR;
    }
    if (shape == VW_SAW)
        return 127 - ph;
    if (shape == VW_SQR)
        return ph < 128 + pw * 90 / 127 ? 110 : -110;
    if (shape == VW_TRI)
        return ph < 128 ? -127 + 2 * ph : 383 - 2 * ph;
    {                                            /* a sine: two parabolas */
        int q = ph & 127, v = q * (128 - q) / 32;
        return ph < 128 ? v : -v;
    }
}

static void pic_wave(int x, const char *title, const char *right, int shape, int pw, int cycles, int amp, int lfo, int on)
{
    int16_t ys[PIC_DW + 1];
    int i, mid = (PIC_TOP + PIC_BOT) / 2, half = (PIC_BOT - PIC_TOP) / 2 - 2;
    panel(x, title, right, on);
    gfx_fill(x + PIC_IN, mid, PIC_DW, 1, C_LANE);
    for (i = 0; i <= PIC_DW; i++) {
        int p = i * cycles * 256 / PIC_DW;
        ys[i] = (int16_t)(mid - wave_at(shape, p & 255, pw, lfo, p >> 8) * half * amp / (127 * 127));
    }
    {
        int x0 = x + PIC_IN;
        for (i = 1; i <= PIC_DW; i++)
            gline(x0 + i - 1, ys[i - 1], x0 + i, ys[i], pic_ink(on));
    }
}

/* the wavetable's bank: its eight waves, the two the position is between lit, a mark where it is between them */
static void pic_wbank(int x, int t, int on)
{
    const pdesc_t *bk = &synth_page(t, 0)->p[0];
    int pos = synth_param(t, WT_POS) * 7, at = pos / 127, w, cw = PIC_DW / 4, chh = (PIC_BOT - PIC_TOP) / 2;
    panel(x, "BANK", bk->names ? bk->names[lp_clamp(synth_param(t, WT_BANK), bk->min, bk->max)] : 0, on);
    for (w = 0; w < 8; w++) {
        int8_t s[32];
        int cx = x + PIC_IN + (w & 3) * cw, cy = PIC_TOP + (w >> 2) * chh + chh / 2, i, lit = w == at || w == at + 1;
        uint16_t c = lit && on ? C_ACC : lit ? C_SOFT : RGB(96, 96, 102);
        if (!synth_wave_view(t, w * 127 / 7, cw - 3, s))
            return;
        for (i = 1; i < cw - 3; i++)
            gline(cx + i, cy - s[i - 1] * (chh / 2 - 3) / 127, cx + i + 1, cy - s[i] * (chh / 2 - 3) / 127, c);
    }
    {   /* the mark: under the row, between its waves */
        int mx = x + PIC_IN + ((pos % 127) * cw / 127) + (at & 3) * cw + cw / 2, my = PIC_TOP + ((at >> 2) + 1) * chh - 2;
        if (at < 7)
            gfx_fill(lp_clamp(mx, x + 2, x + PIC_W - 3), my, 2, 2, on ? C_ACC : C_SOFT);
    }
}

/* the wavetable's wave where its position knob stands */
static void pic_wwave(int x, int t, int on)
{
    int8_t s[PIC_DW + 1];
    int i, mid = (PIC_TOP + PIC_BOT) / 2, half = (PIC_BOT - PIC_TOP) / 2 - 2, x0 = x + PIC_IN;
    char r[8];
    fmt_int(r, synth_param(t, WT_POS) * 100 / 127);
    scat(r, "%");
    panel(x, "WAVE", r, on);
    if (!synth_wave_view(t, synth_param(t, WT_POS), PIC_DW + 1, s))
        return;
    gfx_fill(x0, mid, PIC_DW, 1, C_LANE);
    for (i = 1; i <= PIC_DW; i++)
        gline(x0 + i - 1, mid - s[i - 1] * half / 127, x0 + i, mid - s[i] * half / 127, pic_ink(on));
}

/* the VA's unison: a line a voice across the stereo field, as wide as the spread */
static void pic_voices(int x, int uni, int spread, int mode, int vol, int on)
{
    static const char *const M[VM_COUNT] = {"POLY", "MONO", "LEGATO"};
    int n = uni + 1, i, cx = x + PIC_W / 2, span = spread * (PIC_DW / 2 - 6) / 127;
    int h = (PIC_BOT - PIC_TOP - 8) * vol / 127;
    panel(x, "VOICES", M[lp_clamp(mode, 0, VM_COUNT - 1)], on);
    gfx_text(x + PIC_IN, PIC_BOT - 14, &FONT_S, "L", C_MUTED);
    gfx_text_r(x + PIC_W - PIC_IN, PIC_BOT - 14, &FONT_S, "R", C_MUTED);
    for (i = 0; i < n; i++) {
        int vx = n > 1 ? cx - span + 2 * span * i / (n - 1) : cx;
        gfx_fill(vx - 2, PIC_BOT - h, 5, h, pic_ink(on));
    }
}

/* the DX7 patch's algorithm: carriers along the bottom, each modulator over what it modulates, brighter as its level */
static void pic_algo(int x, int p, int on)
{
    int alg, d[6], px[6], i, k, maxd = 0, fbop, row;
    uint8_t ol[6], eg[8], mod[6], car;
    char b[8] = "ALG ";
    if (!synth_keys_view(p, &alg, ol, eg))
        return;
    synth_keys_graph(alg, mod, &car, &fbop);
    fmt_int(b + 4, alg + 1);
    panel(x, "ALGORITHM", b, on);
    for (i = 0; i < 6; i++)
        d[i] = (car >> i) & 1u ? 0 : -1;
    for (k = 0; k < 6; k++)                      /* each modulator a row over the deepest it modulates */
        for (i = 0; i < 6; i++)
            if (d[i] >= 0) {
                int j;
                for (j = 0; j < 6; j++)
                    if ((mod[i] >> j) & 1u && d[j] < d[i] + 1)
                        d[j] = d[i] + 1;
            }
    for (i = 0; i < 6; i++)
        if (d[i] > maxd)
            maxd = d[i];
    {                                            /* the carriers spread along the bottom, OP1 left */
        int n = 0, j = 0;
        for (i = 0; i < 6; i++)
            n += (car >> i) & 1u;
        for (i = 0; i < 6; i++)
            if ((car >> i) & 1u)
                px[i] = x + PIC_IN + (2 * j++ + 1) * PIC_DW / (2 * n);
    }
    for (row = 1; row <= maxd; row++) {          /* a modulator over the middle of what it modulates, then apart */
        int ord[6], m = 0, a;
        for (i = 0; i < 6; i++) {
            int sx = 0, sn = 0, j;
            if (d[i] != row)
                continue;
            for (j = 0; j < 6; j++)
                if (d[j] >= 0 && d[j] < row && (mod[j] >> i) & 1u) {
                    sx += px[j];
                    sn++;
                }
            px[i] = sn ? sx / sn : x + PIC_W / 2;
            ord[m++] = i;
        }
        for (a = 1; a < m; a++)                  /* by x, then at least 19 apart, kept inside */
            for (k = a; k > 0 && px[ord[k]] < px[ord[k - 1]]; k--) {
                int t = ord[k];
                ord[k] = ord[k - 1];
                ord[k - 1] = t;
            }
        for (a = 1; a < m; a++)
            if (px[ord[a]] < px[ord[a - 1]] + 19)
                px[ord[a]] = px[ord[a - 1]] + 19;
        if (m && px[ord[m - 1]] > x + PIC_W - PIC_IN - 9) {
            int sh = px[ord[m - 1]] - (x + PIC_W - PIC_IN - 9);
            for (a = 0; a < m; a++)
                px[ord[a]] -= sh;
        }
    }
    {
        int pitch = maxd ? lp_clamp((PIC_BOT - PIC_TOP - 22) / maxd, 14, 22) : 0;
        int by = PIC_BOT - 20, bright = synth_param(p, KY_BRIGHT) - 64;
#define OP_Y(i) (by - d[i] * pitch)
        for (i = 0; i < 6; i++)                  /* the lines first, the boxes over them */
            for (k = 0; k < 6; k++)
                if (d[i] >= 0 && d[k] > 0 && (mod[i] >> k) & 1u)
                    gline(px[k], OP_Y(k) + 13, px[i], OP_Y(i), on ? C_ACC : C_MUTED);
        for (i = 0; i < 6; i++)
            if ((car >> i) & 1u)
                gfx_fill(px[i], by + 13, 2, PIC_BOT - by - 12, C_MUTED);
        gfx_fill(x + PIC_IN + 2, PIC_BOT, PIC_DW - 4, 2, C_MUTED);
        for (i = 0; i < 6; i++) {
            char n[2] = {(char)('1' + i), 0};
            int bx = px[i] - 8, y = OP_Y(i);
            if (d[i] < 0)
                continue;
            if ((car >> i) & 1u) {
                gfx_fill(bx, y, 17, 14, RGB(23, 23, 26));
                gfx_frame(bx, y, 17, 14, 1, on ? C_INK : C_SOFT);
                gfx_text_c(px[i], y - 1, &FONT_S, n, C_INK);
            } else {
                int lv = lp_clamp(ol[i] + bright * 30 / 64, 0, 99);
                uint16_t f = gfx_mix(C_LANE, on ? C_ACC : RGB(176, 176, 182), 40 + lv * 216 / 99);
                gfx_round(bx, y, 17, 14, 2, f);
                gfx_text_c(px[i], y - 1, &FONT_S, n, lv > 60 ? RGB(16, 16, 18) : C_INK);
            }
            if (i == fbop) {                     /* the feedback: a loop over its right side */
                gfx_fill(bx + 17, y + 6, 3, 1, C_SOFT);
                gfx_fill(bx + 19, y - 3, 1, 10, C_SOFT);
                gfx_fill(px[i], y - 3, bx + 20 - px[i], 1, C_SOFT);
            }
        }
#undef OP_Y
    }
}

/* OP1's envelope (the DX7's: four rates and four levels, sustaining at L3 while held) */
static void pic_dxenv(int x, int p, int on)
{
    int alg, i, w[5], xs[6], lv[6], tot = 0;
    uint8_t ol[6], eg[8];
    if (!synth_keys_view(p, &alg, ol, eg))
        return;
    panel(x, "ENVELOPE", "OP1", on);
    lv[0] = eg[7];                               /* from L4, through L1, L2, L3 (held), back to L4 */
    lv[1] = eg[4];
    lv[2] = eg[5];
    lv[3] = eg[6];
    lv[4] = eg[6];
    lv[5] = eg[7];
    for (i = 0; i < 5; i++) {
        int r = i < 3 ? eg[i] : i == 3 ? -1 : eg[3], dl = lv[i + 1] - lv[i];
        if (dl < 0)
            dl = -dl;
        w[i] = r < 0 ? 18 : 2 + (2 + (99 - r) * (99 - r) / 120) * dl / 99;
        tot += w[i];
    }
    xs[0] = x + PIC_IN;
    for (i = 0; i < 5; i++)
        xs[i + 1] = xs[i] + w[i] * PIC_DW / (tot > PIC_DW ? tot : PIC_DW);
    for (i = 0; i < 6; i++)
        lv[i] = PIC_BOT - lv[i] * (PIC_BOT - PIC_TOP - 2) / 99;
    for (i = 0; i < 5; i++) {
        int c;
        for (c = xs[i]; c < xs[i + 1]; c++) {
            int y = lv[i] + (lv[i + 1] - lv[i]) * (c - xs[i]) / (xs[i + 1] - xs[i] ? xs[i + 1] - xs[i] : 1);
            gfx_fill(c, y + 1, 1, PIC_BOT - y, pic_fill(on));
        }
    }
    for (i = 0; i < 5; i++)
        gline(xs[i], lv[i], xs[i + 1], lv[i + 1], pic_ink(on));
    gdash(xs[4], PIC_TOP, xs[4], PIC_BOT, C_MUTED);   /* the key's release */
}

/* the tremolo: the two sides in turn */
static void pic_trem(int x, int rate, int depth, int on)
{
    int i, mid = (PIC_TOP + PIC_BOT) / 2, half = (PIC_BOT - PIC_TOP) / 2 - 4, cyc = 1 + rate * 5 / 127;
    int x0 = x + PIC_IN, pl = 0, pr = 0;
    panel(x, "TREMOLO", "L R", on);
    for (i = 0; i <= PIC_DW; i++) {
        int ph = i * cyc * 256 / PIC_DW;
        int l = mid - wave_at(VW_SIN, ph & 255, 0, 0, 0) * half * depth / (127 * 127);
        int r = mid + wave_at(VW_SIN, ph & 255, 0, 0, 0) * half * depth / (127 * 127);
        if (i) {
            gline(x0 + i - 1, pr, x0 + i, r, C_MUTED);
            gline(x0 + i - 1, pl, x0 + i, l, pic_ink(on));
        }
        pl = l;
        pr = r;
    }
}

/* the knobs in a shorter row under the pictures */
static void knob_row(const cell_t *c)
{
    int i;
    for (i = 0; i < 8; i++) {
        int x = 1 + i * 30, w = 28, act = i == APP.last_knob;
        if (!c[i].label)
            continue;
        if (act) {
            gfx_fill(x, ROW_Y, w, 90, C_SEL);
            gfx_frame(x, ROW_Y, w, 90, 1, C_ACC);
        }
        {
            char v[12];
            int k;
            for (k = 0; k < 11 && c[i].value[k]; k++)
                v[k] = c[i].value[k];
            v[k] = 0;
            fit_text(v, w);
            gfx_text_c(x + w / 2, ROW_Y + 2, &FONT_S, v, act ? C_ACC : C_SOFT);
        }
        if (c[i].frac >= 0) {
            int bh = 44, fh = bh * lp_clamp(c[i].frac, 0, 256) / 256;
            gfx_fill(x + 9, ROW_Y + 21, 10, bh, C_LANE);
            gfx_fill(x + 9, ROW_Y + 21 + bh - fh, 10, fh, act ? C_ACC : RGB(138, 138, 144));
        }
        gfx_text_c(x + w / 2, ROW_Y + 70, &FONT_S, c[i].label, act ? C_ACC : C_INK);
    }
}

/* the pictures of the page n of the track's engine; 0 if it has none (a kit, a MIDI channel) */
static int sound_pictures(int t, int n)
{
    int e = synth_engine(t), k = APP.last_knob & 7;
#define P(id) synth_param(t, id)
    if (e == ENG_VA) {
        if (n == 0) {
            pic_filter(PIC_X0, P(VA_FTYPE), P(VA_CUT), P(VA_RES), P(VA_FENV) - 64, k < 4);
            pic_adsr(PIC_X1, "AMP", P(VA_ATK), P(VA_DEC), P(VA_SUS), P(VA_REL), k >= 4, k - 4);
        } else if (n == 1) {
            static const char *const W[VW_COUNT] = {"SAW", "SQR", "TRI", "SIN"};
            char r[12];
            int tune = P(VA_TUNE) - 24, cyc = tune >= 12 ? 4 : tune >= 7 ? 3 : tune <= -12 ? 1 : 2;
            pic_wave(PIC_X0, "OSC 1", W[P(VA_W1) & 3], P(VA_W1), P(VA_PW), 2, 127, 0, k == 0 || k == 5 || k == 6);
            r[0] = 0;
            if (P(VA_SYNC))
                scat(r, "SYNC ");
            scat(r, W[P(VA_W2) & 3]);
            pic_wave(PIC_X1, "OSC 2", r, P(VA_W2), P(VA_PW), cyc, P(VA_MIX), 0, !(k == 0 || k == 5 || k == 6));
        } else if (n == 2) {
            pic_filter(PIC_X0, P(VA_FTYPE), P(VA_CUT), P(VA_RES), P(VA_FENV) - 64, k < 4);
            pic_adsr(PIC_X1, "FILTER ENV", P(VA_FA), P(VA_FD), P(VA_FS), P(VA_FR), k >= 4, k - 4);
        } else {
            static const char *const D[VD_COUNT] = {"PITCH", "OSC 2", "FILTER", "PW", "AMP"};
            pic_wave(PIC_X0, "LFO", D[lp_clamp(P(VA_LDEST), 0, VD_COUNT - 1)], P(VA_LSHAPE), 64,
                     1 + P(VA_LRATE) * 7 / 127, lp_clamp(20 + P(VA_LDEPTH), 0, 127), 1, k < 4);
            pic_voices(PIC_X1, P(VA_UNISON) & 3, P(VA_SPREAD), P(VA_MODE), P(VA_VOL), k >= 4);
        }
        return 1;
    }
    if (e == ENG_WAVE) {
        if (n == 0) {
            pic_wbank(PIC_X0, t, k == 0);
            pic_wwave(PIC_X1, t, k != 0);
        } else {
            pic_filter(PIC_X0, VF_LP12, P(WT_CUT), P(WT_RES), P(WT_FENV) - 64, k < 3);
            pic_adsr(PIC_X1, "ENVELOPE", P(WT_ATK), P(WT_DEC), P(WT_SUS), P(WT_REL), k >= 3 && k < 7, k - 3);
        }
        return 1;
    }
    if (e == ENG_KEYS) {
        if (n == 0) {
            pic_algo(PIC_X0, t, k < 2 || k == 7);
            pic_dxenv(PIC_X1, t, k >= 4 && k < 7);
        } else {
            pic_trem(PIC_X0, P(KY_TRATE), P(KY_TDEPTH), k < 2);
            pic_filter(PIC_X1, VF_LP12, P(KY_CUT), P(KY_RES), P(KY_FENV) - 64, k >= 2 && k < 5);
        }
        return 1;
    }
#undef P
    return 0;
}

static void ext_sound_page(int t, int n);

static void sound_page(void)
{
    int t = APP.sel, n = APP.page == PG_SOUND ? APP.sound_page : 0, np = synth_npages(t), i;
    const ppage_t *pg = synth_page(t, n);
    cell_t c[8];
    char title[24], right[16], num[4], nl[16], nr[16];
    const pdesc_t *big;
    if (synth_engine(t) == ENG_EXT) {
        ext_sound_page(t, n);
        return;
    }
    for (i = 0; i < 8; i++) {
        const pdesc_t *d = &pg->p[i];
        c[i].label = d->label;
        c[i].value[0] = 0;
        c[i].frac = -1;
        if (!d->label)
            continue;
        param_text(t, d->id, synth_param(t, d->id), c[i].value);
        c[i].frac = d->max ? (synth_param(t, d->id) - d->min) * 256 / (d->max - d->min) : 0;
    }
    title[0] = 0;
    fmt_int(num, t + 1);
    scat(title, num);
    scat(title, " ");
    scat(title, TRACK_NAME[t]);
    scat(title, " - ");
    if (synth_engine(t) == ENG_DRUMS)
        scat(title, n == 0 ? synth_drum_name(t, synth_edit_slot(t)) : synth_preset_name(ENG_DRUMS, synth_preset(t)));
    else
        scat(title, sound_name(t));
    right[0] = 0;
    scat(right, pg->title);
    scat(right, " ");
    fmt_int(num, n + 1);
    scat(right, num);
    scat(right, "/");
    fmt_int(num, np);
    scat(right, num);
    big = pg->p[APP.last_knob].label ? &pg->p[APP.last_knob] : &pg->p[0];
    {
        char bv[16];
        param_text(t, big->id, synth_param(t, big->id), bv);
        nl[0] = nr[0] = 0;
        if (np > 1) {
            scat(nl, "< ");
            scat(nl, synth_page(t, (n + np - 1) % np)->title);
            scat(nr, synth_page(t, (n + 1) % np)->title);
            scat(nr, " >");
        }
        if (synth_engine(t) == ENG_VA || synth_engine(t) == ENG_KEYS || synth_engine(t) == ENG_WAVE) {   /* pictures */
            header_bar(title, right);
            sound_pictures(t, n);
            gfx_text(6, PIC_Y + PIC_H + 4, &FONT_S, big->name, C_SOFT);
            gfx_text_r(234, PIC_Y + PIC_H + 1, &FONT_M, bv, C_ACC);
            knob_row(c);
            return;
        }
        knob_page(title, right, c, big->name, bv, big->max ? (synth_param(t, big->id) - big->min) * 256 / (big->max - big->min) : 0,
                  np > 1 ? nl : 0, np > 1 ? nr : 0, np, n);
    }
}

/* a loop length as text: "2 BARS" / "3 BEATS" (big) or "2BAR" / "3BT" (a column) */
static void len_text(char *out, int len, int big)
{
    char n[8];
    out[0] = 0;
    if (len % LP_BAR == 0) {
        fmt_int(n, len / LP_BAR);
        scat(out, n);
        scat(out, big ? (len > LP_BAR ? " BARS" : " BAR") : "BAR");
    } else {
        fmt_int(n, len / LP_BEAT);
        scat(out, n);
        scat(out, big ? (len > LP_BEAT ? " BEATS" : " BEAT") : "BT");
    }
}

/* ---- the GLOBE page: a settings list, one row a setting, its knob in a disc on the left (knobs 1 and 8 share
   the tempo row: the beats and the tenths; knob 5 has none since the metronome's auto-off went, 4 Dec); the knob
   turned last lights its row. Six rows of 34 pixels from y = 25; GL_MID: a row's middle. */
static int gl_y0 = 25, gl_rh = 30, gl_n = 7;   /* the list's geometry: GLOBE 7 rows of 30 (12 Dec), LOOP 8 of 27 */
#define GL_Y0 gl_y0
#define GL_ROW gl_rh
#define GL_ROWS gl_n
#define GL_MID (gl_rh / 2)

static void gl_badge(int cx, int y, int n, int on)
{
    char d[2] = {(char)('0' + n), 0};
    gfx_disc(cx, y + GL_MID, 8, on ? C_ACC : C_LANE);
    gfx_text_c(cx, y + GL_MID - 8, &FONT_S, d, on ? C_ACC_INK : C_SOFT);
}

/* a row's frame: its ground, its line and its label beside the knob's disc */
static int gl_row(int r, int knob, const char *label, int on)
{
    int y = GL_Y0 + r * GL_ROW;
    if (on)
        gfx_fill(0, y, SCR_W, GL_ROW - 1, C_SEL);
    if (r < GL_ROWS - 1)
        gfx_fill(0, y + GL_ROW - 1, SCR_W, 1, C_LINE);
    if (knob >= 0)
        gl_badge(16, y, knob + 1, on);
    gfx_text(knob >= 0 ? 30 : 47, y + GL_MID - 8, &FONT_S, label, on ? C_ACC : C_INK);
    return y;
}

/* the lit part of a control: the accent on the knob in hand, a light grey elsewhere */
#define GL_LIT(on) ((on) ? C_ACC : RGB(176, 176, 182))

/* a choice of n, right-aligned: pills 30 x 18 */
static void gl_choice(int y, const char *const *names, int n, int cur, int on)
{
    int i, x = 232 - n * 30 - (n - 1) * 2;
    for (i = 0; i < n; i++, x += 32) {
        int lit = i == cur;
        gfx_round(x, y + GL_MID - 9, 30, 18, 3, lit ? GL_LIT(on) : C_LANE);
        gfx_text_c(x + 15, y + GL_MID - 8, &FONT_S, names[i], lit ? (on ? C_ACC_INK : C_BG) : C_SOFT);
    }
}

/* text right-aligned at xr with each digit in a cell of the widest digit's width (the font's digits differ: a
   1 is narrower than a 0), so a number that changes stays in place; returns the left edge */
static int gl_tab(int xr, int y, const font_t *f, const char *s, uint16_t c)
{
    int n = 0, cw = 0, ch;
    for (ch = '0'; ch <= '9'; ch++)
        if (f->adv[ch - f->first] > cw)
            cw = f->adv[ch - f->first];
    while (s[n])
        n++;
    while (n--) {
        char d[2] = {s[n], 0};
        int w = s[n] >= '0' && s[n] <= '9' ? cw : gfx_text_w(f, d);
        xr -= w;
        gfx_text_c(xr + w / 2, y, f, d, c);
    }
    return xr;
}

/* an ON / OFF switch, right-aligned, its word to its left */
static void gl_switch(int y, int v, int on)
{
    gfx_text_r(194, y + GL_MID - 8, &FONT_S, v ? "ON" : "OFF", on ? C_ACC : C_INK);
    gfx_round(200, y + GL_MID - 8, 32, 16, 8, v ? (on ? C_ACC_DIM : RGB(74, 74, 80)) : C_LANE);
    gfx_disc(v ? 224 : 208, y + GL_MID, 6, v ? GL_LIT(on) : RGB(90, 90, 96));
}

/* the External engine's two SOUND pages (13 Dec), in the GLOBE page's style, a row a knob: CC, each knob's CC
 * number, its usual meaning and the value it sends; CC NUMBERS, the number each knob sends */
static void ext_meaning(const pdesc_t *d, char *out)   /* ("CC 74 CUTOFF": "CUTOFF"; none: "") */
{
    const char *s = d->name;
    int sp = 0;
    out[0] = 0;
    while (*s && sp < 2)
        sp += *s++ == ' ';
    scat(out, s);
}

static void gl_slider(int y, int frac, int centred, int on, int dim);

static void ext_sound_page(int t, int n)
{
    const ppage_t *cc = synth_page(t, 0);
    int k = APP.last_knob & 7, i, y, x;
    char title[24], b[20], m[16];
    gl_y0 = 23;
    gl_rh = 27;
    gl_n = 8;
    title[0] = 0;
    fmt_int(b, t + 1);
    scat(title, b);
    scat(title, " ");
    scat(title, TRACK_NAME[t]);
    scat(title, " - CH ");
    fmt_int(b, synth_preset(t) + 1);
    scat(title, b);
    header_bar(title, n ? "CC NUMBERS 2/2" : "CC 1/2");
    for (i = 0; i < 8; i++) {
        int on = i == k, v;
        ext_meaning(&cc->p[i], m);
        if (!n) {                                /* CC 74  CUTOFF  ====-----  64 */
            b[0] = 0;
            scat(b, "CC ");
            scat(b, cc->p[i].label);
            y = gl_row(i, i, b, on);
            x = 30 + gfx_text_w(&FONT_S, b) + 6;
            if (m[0])
                gfx_text(x, y + GL_MID - 8, &FONT_S, m, on ? C_SOFT : C_MUTED);
            v = synth_param(t, i);
            gl_slider(y, v * 256 / 127, 0, on, 0);
            fmt_int(b, v);
            gl_tab(232, y + GL_MID - 8, &FONT_S, b, on ? C_ACC : C_INK);
        } else {                                 /* KNOB 1 SENDS     CUTOFF  CC 74 */
            b[0] = 0;
            scat(b, "KNOB ");
            fmt_int(b + 5, i + 1);
            scat(b, " SENDS");
            y = gl_row(i, i, b, on);
            b[0] = 0;
            scat(b, "CC ");
            scat(b, cc->p[i].label);
            x = gl_tab(232, y + GL_MID - 8, &FONT_S, b, on ? C_ACC : C_INK);
            if (m[0])
                gfx_text_r(x - 8, y + GL_MID - 8, &FONT_S, m, on ? C_SOFT : C_MUTED);
        }
    }
}

static void global_page(void)
{
    static const char *const closes[3] = {"BEAT", "1/2", "BAR"};
    static const char *const clocks[3] = {"INT", "USB", "TRS"};
    int k = APP.last_knob < 8 ? APP.last_knob : 0, y, on, i;
    char b[12], right[20] = "LOUPE";
    gl_y0 = 25;
    gl_rh = 30;
    gl_n = 7;
    if (APP.load) {                               /* (the keyboard: the audio's CPU share) */
        right[0] = 0;
        scat(right, "CPU ");
        fmt_int(right + 4, APP.load);
        scat(right, "%");
    }
    if (APP.usb_khz) {                            /* a computer is recording the USB audio */
        char u[8];
        fmt_int(u, APP.usb_khz);
        if (!APP.load)
            right[0] = 0;
        scat(right, APP.load ? " USB" : "USB ");
        scat(right, u);
    }
    header_bar("GLOBAL 1/3", right);

    /* 1 + 8: the tempo, its beats and its tenths, each underlined while its knob is in hand */
    on = k == 0 || k == 7;
    y = gl_row(0, -1, looper_following() ? (LP.clock_src == CLK_USB ? "TEMPO (USB)" : "TEMPO (TRS)") : "TEMPO", on);
    gl_badge(16, y, 1, k == 0);
    gl_badge(33, y, 8, k == 7);
    {
        char d[4] = {'.', (char)('0' + LP.bpm10 % 10), 0, 0};
        uint16_t c = looper_following() ? C_MUTED : C_INK;
        int xd = gl_tab(232, y + GL_MID - 10, &FONT_M, d, k == 7 ? C_ACC : c), xb;
        fmt_int(b, LP.bpm10 / 10);
        xb = gl_tab(xd - 1, y + GL_MID - 10, &FONT_M, b, k == 0 ? C_ACC : c);
        if (k == 7)
            gfx_fill(xd, y + GL_MID + 10, 232 - xd, 2, C_ACC);
        if (k == 0)
            gfx_fill(xb, y + GL_MID + 10, xd - 1 - xb, 2, C_ACC);
    }

    y = gl_row(1, 1, "LOOP CLOSES ON", k == 1);
    gl_choice(y, closes, 3, LP.close_q, k == 1);

    y = gl_row(2, 2, "COUNT-IN", k == 2);
    gl_switch(y, LP.countin, k == 2);

    on = k == 3;
    y = gl_row(3, 3, "METRONOME LEVEL", on);
    fmt_int(b, APP.met_level * 100 / 127);
    scat(b, "%");
    gl_tab(232, y + GL_MID - 8, &FONT_S, b, on ? C_ACC : C_INK);
    gfx_fill(126, y + GL_MID - 2, 72, 5, C_LANE);
    gfx_fill(126, y + GL_MID - 2, 72 * APP.met_level / 127, 5, GL_LIT(on));

    y = gl_row(4, 4, "METRONOME ON USB", k == 4);   /* (12 Dec: off, so OBS and a DAW record without it) */
    gl_switch(y, APP.usb_click, k == 4);

    y = gl_row(5, 5, "CLOCK", k == 5);
    gl_choice(y, clocks, app_has_trs_in() ? 3 : 2, LP.clock_src == CLK_USB ? 1 : LP.clock_src == CLK_TRS ? 2 : 0, k == 5);

    on = k == 6;
    y = gl_row(6, 6, "THEME", on);
    for (i = 0; i < LP_NTHEMES; i++) {           /* a swatch a theme, the chosen one framed */
        int x = 232 - LP_NTHEMES * 9 - (LP_NTHEMES - 1) * 3 + i * 12;
        if (i == APP.theme)
            gfx_frame(x - 2, y + GL_MID - 9, 13, 18, 1, on ? C_INK : C_SOFT);
        gfx_fill(x, y + GL_MID - 7, 9, 14, rgb565(THEME_RGB[i]));
    }
}

/* (17 Dec) the GLOBE page's second page (GLOBE again): the keys' and the pads' velocity, the sustain pedal, the
 * scale the keys keep to and its key */
/* (new) the color of a sound: one family for each engine, its shade for each patch, so a patch is known by its color
 * wherever it shows (the strips, the notes) */
static uint32_t snd_rgb(int e, int p);
uint32_t sound_rgb(int trk) { return snd_rgb(synth_engine(trk), synth_preset(trk)); }
uint32_t part_rgb(int trk, int sound)
{
    const snd_t *sn = sound ? looper_sound(sound) : 0;
    return sn ? snd_rgb(sn->eng, sn->preset) : sound_rgb(trk);
}

static uint32_t snd_rgb(int e, int p)
{
    /* by engine number: VA teal, drums salmon, keys blue, EXT grey, organ amber, mallet pink, pluck lime, ... */
    static const uint32_t FAM[12] = {0x5DCAA5, 0xF0997B, 0x85B7EB, 0xB4B2A9, 0xFAC775, 0xED93B1,
                                     0x97C459, 0xAFA9EC, 0x28C8B4, 0xF06EAA, 0x5A96FA, 0xEB5046};
    int sh = p & 3;
    uint32_t c = FAM[(e < 0 ? 0 : e) % 12];
    int r = (int)(c >> 16 & 255), g = (int)(c >> 8 & 255), b = (int)(c & 255);
    if (sh == 1) {                                   /* lighter */
        r += (255 - r) * 40 / 100;
        g += (255 - g) * 40 / 100;
        b += (255 - b) * 40 / 100;
    } else if (sh == 2) {                            /* deeper */
        r = r * 68 / 100;
        g = g * 68 / 100;
        b = b * 68 / 100;
    } else if (sh == 3) {                            /* deeper and lighter again, to the side */
        r = r * 85 / 100 + 30;
        g = g * 85 / 100;
        b = b * 85 / 100 + 30;
        r = r > 255 ? 255 : r;
        b = b > 255 ? 255 : b;
    }
    return (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

/* (new) GLOBE page 3: each track's color and the sound it has (engine - patch) */
static void global_page3(void)
{
    int i;
    if (looper_sound_count()) {                      /* the song's sounds: each one's color and name, in two columns */
        char r[12];
        header_bar("GLOBAL 3/3", "SOUNDS");
        for (i = 1; i <= looper_sound_count(); i++) {
            const snd_t *sn = looper_sound(i);
            int col = (i - 1) / 8, row = (i - 1) % 8, x = 6 + col * 118, y = 24 + row * 26;
            char b[28];
            gfx_fill(x, y + 3, 14, 14, rgb565(snd_rgb(sn->eng, sn->preset)));
            fmt_int(r, i);
            b[0] = 0;
            scat(b, synth_engine_name(sn->eng));
            scat(b, " - ");
            scat(b, synth_preset_name(sn->eng, sn->preset));
            gfx_text(x + 18, y + 4, &FONT_S, b, C_INK);
        }
        return;
    }
    header_bar("GLOBAL 3/3", "SOUNDS");
    for (i = 0; i < LP_NTRK; i++) {
        char b[40];
        int y = 24 + i * 26, e = synth_engine(i);
        uint16_t c = rgb565(sound_rgb(i));
        const track_lp_t *t = &LP.t[i];
        gfx_fill(6, y + 3, 16, 16, c);
        fmt_int(b, i + 1);
        gfx_text(28, y + 4, &FONT_S, b, C_SOFT);
        b[0] = 0;
        scat(b, synth_engine_name(e));
        scat(b, " - ");
        scat(b, synth_preset_name(e, synth_preset(i)));
        gfx_text(42, y + 4, &FONT_S, b, looper_has_loop(t) ? C_INK : C_MUTED);
        {                                            /* each part of the track: a chip in the color of its sound */
            int k, x = SCR_W - 14;
            int32_t st, ln;
            int sd, ld;
            for (k = looper_part_count(i) - 1; k >= 0; k--, x -= 9)
                if (looper_part_get(i, k, &st, &ln, &sd, &ld))
                    gfx_fill(x, y + 8, 7, 7, rgb565(part_rgb(i, sd)));
        }
    }
}

static void global_page2(void)
{
    static const char *const curves[VC_COUNT] = {"SOFT", "NORM", "HARD", "FIX"};
    static const char *const scales[SC_COUNT] = {"OFF", "MAJOR", "MINOR", "DORIAN", "MIXOLYDIAN", "HARMONIC MINOR",
                                                 "PENTATONIC", "MINOR PENTA", "BLUES"};
    static const char *const roots[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    int k = APP.last_knob < 8 ? APP.last_knob : 0, y, on, fixed = APP.vel_keys == VC_FIXED || APP.vel_pads == VC_FIXED;
    char b[12];
    gl_y0 = 25;
    gl_rh = 30;
    gl_n = 7;
    header_bar("GLOBAL 2/3", APP.pedal ? "PEDAL DOWN" : "LOUPE");
    y = gl_row(0, 0, "KEYS VELOCITY", k == 0);
    gl_choice(y, curves, VC_COUNT, APP.vel_keys, k == 0);
    y = gl_row(1, 1, "PADS VELOCITY", k == 1);
    gl_choice(y, curves, VC_COUNT, APP.vel_pads, k == 1);
    on = k == 2;
    y = gl_row(2, 2, "FIXED VELOCITY", on);
    fmt_int(b, APP.vel_fixed);
    gl_tab(232, y + GL_MID - 8, &FONT_S, b, on ? C_ACC : fixed ? C_INK : C_MUTED);
    gl_slider(y, APP.vel_fixed * 256 / 127, 0, on, !fixed);
    on = k == 3;
    y = gl_row(3, 3, "SUSTAIN PEDAL", on);
    if (APP.pedal)                               /* (it is down now: a check of the pedal's polarity) */
        gfx_text_r(160, y + GL_MID - 8, &FONT_S, "DOWN", C_ACC);
    gl_switch(y, APP.pedal_on, on);
    on = k == 4;
    y = gl_row(4, 4, "SCALE", on);
    gfx_text_r(232, y + GL_MID - 8, &FONT_S, scales[APP.scale % SC_COUNT], on ? C_ACC : C_INK);
    on = k == 5;
    y = gl_row(5, 5, "KEY", on);
    gl_tab(232, y + GL_MID - 8, &FONT_M, roots[APP.sroot % 12], on ? C_ACC : APP.scale ? C_INK : C_MUTED);
    y = gl_row(6, -1, "", 0);
    gfx_text(10, y + GL_MID - 8, &FONT_S, APP.scale ? "THE SONG KEEPS ITS SCALE" : "TAP TEMPO: SHIFT + CHORD", C_SOFT);
}

/* a slider: a 72-pixel track at x 126, filled to frac/256 (from its middle when centred) */
static void gl_slider(int y, int frac, int centred, int on, int dim)
{
    uint16_t c = dim && !on ? RGB(96, 96, 102) : GL_LIT(on);
    gfx_fill(126, y + GL_MID - 2, 72, 5, C_LANE);
    if (!centred) {
        gfx_fill(126, y + GL_MID - 2, 72 * frac / 256, 5, c);
    } else {
        int m = 126 + 36, x = 126 + 72 * frac / 256;
        gfx_fill(x < m ? x : m, y + GL_MID - 2, x < m ? m - x : x - m, 5, c);
        gfx_fill(m, y + GL_MID - 5, 1, 11, on ? C_INK : C_SOFT);   /* the middle: no change */
    }
}

/* the LOOP page (SEQ), in the GLOBE page's style (5 Dec): eight rows, one a knob. GRID and STRENGTH grey while
   quantize is off (they wait for it) */
static void loop_page(void)
{
    static const char *const modes[2] = {"OVERDUB", "REPLACE"};
    int t = APP.sel, k = APP.last_knob < 8 ? APP.last_knob : 0, y, on, x, lanes, has, qoff;
    const track_lp_t *tr = &LP.t[t];
    char title[24], b[16], right[16];
    has = looper_has_loop(tr);
    lanes = has ? looper_auto_lanes(tr) : 0;
    qoff = !tr->q_on;
    gl_y0 = 23;
    gl_rh = 27;
    gl_n = 8;
    title[0] = 0;
    fmt_int(b, t + 1);
    scat(title, b);
    scat(title, " ");
    scat(title, TRACK_NAME[t]);
    scat(title, " - LOOP");
    if (has)
        len_text(right, tr->len, 1);
    else {
        right[0] = 0;
        scat(right, "EMPTY");
    }
    header_bar(title, right);

    y = gl_row(0, 0, "QUANTIZE", k == 0);
    gl_switch(y, tr->q_on, k == 0);

    on = k == 1;
    y = gl_row(1, 1, "GRID", on);
    {   /* (a pill each, 30 wide: "1/16T" is 22) */
        int i;
        x = 232 - QG_COUNT * 30 - (QG_COUNT - 1) * 2;
        for (i = 0; i < QG_COUNT; i++, x += 32) {
            int lit = i == tr->q_grid;
            uint16_t pc = lit ? (qoff && !on ? RGB(96, 96, 102) : GL_LIT(on)) : C_LANE;
            gfx_round(x, y + GL_MID - 9, 30, 18, 3, pc);
            gfx_text_c(x + 15, y + GL_MID - 8, &FONT_S, QG_NAME[i], lit ? (on ? C_ACC_INK : C_BG) : C_SOFT);
        }
    }

    on = k == 2;
    y = gl_row(2, 2, "STRENGTH", on);
    fmt_int(b, tr->q_str);
    scat(b, "%");
    gl_tab(232, y + GL_MID - 8, &FONT_S, b, on ? C_ACC : qoff ? C_MUTED : C_INK);
    gl_slider(y, tr->q_str * 256 / 100, 0, on, qoff);

    y = gl_row(3, 3, "RECORD MODE", k == 3);
    {
        int i;
        x = 232 - 2 * 50 - 2;
        for (i = 0; i < 2; i++, x += 52) {
            int lit = i == (tr->replace ? 1 : 0);
            gfx_round(x, y + GL_MID - 9, 50, 18, 3, lit ? GL_LIT(k == 3) : C_LANE);
            gfx_text_c(x + 25, y + GL_MID - 8, &FONT_S, modes[i], lit ? (k == 3 ? C_ACC_INK : C_BG) : C_SOFT);
        }
    }

    on = k == 4;
    y = gl_row(4, 4, "SWING", on);
    fmt_int(b, tr->swing * 100 / 127);
    scat(b, "%");
    gl_tab(232, y + GL_MID - 8, &FONT_S, b, on ? C_ACC : C_INK);
    gl_slider(y, tr->swing * 256 / 127, 0, on, 0);

    on = k == 5;
    y = gl_row(5, 5, "LOOP LENGTH", on);
    {   /* a cell a bar, two rows of 8 (bars 1-8 over 9-16; a loop under a bar: part of one) */
        int i, bars = has ? tr->len / LP_BAR : 0, part = has ? tr->len % LP_BAR : 0;
        if (has)
            len_text(b, tr->len, 1);
        else {
            b[0] = 0;
            scat(b, "EMPTY");
        }
        gfx_text_r(232, y + GL_MID - 8, &FONT_S, b, on ? C_ACC : has ? C_INK : C_MUTED);
        for (i = 0; i < LP_MAXBARS; i++) {
            int cx = 104 + (i % 8) * 11, cy = y + GL_MID - 6 + (i / 8) * 7;
            gfx_fill(cx, cy, 9, 5, C_LANE);
            if (i < bars)
                gfx_fill(cx, cy, 9, 5, GL_LIT(on));
            else if (i == bars && part)
                gfx_fill(cx, cy, 9 * part / LP_BAR > 1 ? 9 * part / LP_BAR : 2, 5, GL_LIT(on));
        }
    }

    on = k == 6;
    y = gl_row(6, 6, "KNOB MOVES", on);
    if (lanes) {
        fmt_int(b, lanes);
        scat(b, lanes > 1 ? " LANES" : " LANE");
    } else {
        b[0] = 0;
        scat(b, "NONE");
    }
    gfx_text_r(232, y + GL_MID - 8, &FONT_S, b, on ? C_ACC : lanes ? C_INK : C_MUTED);
    x = 232 - gfx_text_w(&FONT_S, b);
    if (on && lanes)
        gfx_text_r(x - 10, y + GL_MID - 8, &FONT_S, "< CLEAR", C_SOFT);

    on = k == 7;
    y = gl_row(7, 7, "TRANSPOSE", on);
    b[0] = 0;
    if (tr->transpose > 0)
        scat(b, "+");
    fmt_int(b + (tr->transpose > 0), tr->transpose);
    gl_tab(232, y + GL_MID - 8, &FONT_S, b, on ? C_ACC : C_INK);
    gl_slider(y, (tr->transpose + 24) * 256 / 48, 1, on, 0);
}

/* the PATCH page (5 Dec): a list, INIT first, the factory sounds, then the user bank's under USER; knob 1 or < > move
 * through it, knob 2 the engine. A MIDI channel keeps the knob page */
static void patch_page(void)
{
    int t = APP.sel, e = synth_engine(t), i, m, at, first, row;
    int16_t L[64];
    char title[24], num[8];
    title[0] = 0;
    fmt_int(num, t + 1);
    scat(title, num);
    scat(title, " ");
    scat(title, TRACK_NAME[t]);
    scat(title, " - PATCH");
    if (e == ENG_EXT) {                          /* (13 Dec) in the GLOBE page's style: the channel, the engine */
        static const char *const what[4] = {"THIS TRACK PLAYS ANOTHER INSTRUMENT", "OVER MIDI: ITS NOTES, THE WHEELS,",
                                            "THE FADER (CC 7) AND THE KNOBS AS", "CCs (THE SOUND PAGE SETS WHICH)"};
        int k = APP.last_knob == 1, y, ch = synth_preset(t);
        gl_y0 = 25;
        gl_rh = 34;
        gl_n = 3;
        header_bar(title, "EXTERNAL");
        y = gl_row(0, 0, "MIDI CHANNEL", !k);
        fmt_int(num, ch + 1);
        gl_slider(y, ch * 256 / 15, 0, !k, 0);
        gl_tab(232, y + GL_MID - 8, &FONT_S, num, !k ? C_ACC : C_INK);
        y = gl_row(1, 1, "ENGINE", k);
        gfx_text_r(232, y + GL_MID - 8, &FONT_S, "EXTERNAL", k ? C_ACC : C_INK);
        for (i = 0; i < 4; i++)
            gfx_text(16, 104 + i * 18, &FONT_S, what[i], C_MUTED);
        gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, C_FOOT);
        gfx_text(6, FOOT_Y + 2, &FONT_S, "K1 CHANNEL  K2 ENGINE", C_MUTED);
        return;
    }
    header_bar(title, e == ENG_KEYS ? "DX7" : synth_engine_name(e));
    m = app_patch_list(t, L, &at);
    {   /* the rows as shown: a USER line before the first user patch */
        int16_t D[66];
        int nd = 0, cur = 0, user_at = -1;
        for (i = 0; i < m; i++) {
            if (L[i] < 0 && user_at < 0) {
                user_at = nd;
                D[nd++] = (int16_t)-1000;
            }
            if (i == at)
                cur = nd;
            D[nd++] = L[i];
        }
        first = lp_clamp(cur - 4, 0, nd > 9 ? nd - 9 : 0);
        for (row = 0; row < 9 && first + row < nd; row++) {
            int v = D[first + row], y = 24 + row * 21, sel = first + row == cur;
            if (v == -1000) {                    /* the USER line */
                gfx_text(10, y + 3, &FONT_S, "USER", C_ACC);
                gfx_fill(42, y + 11, 170, 1, RGB(58, 58, 62));
                continue;
            }
            if (sel) {
                gfx_fill(3, y, SCR_W - 6, 20, C_SEL);
                gfx_frame(3, y, SCR_W - 6, 20, 1, C_ACC);
            }
            if (v >= 0 && v == synth_init_preset(e)) {
                gfx_text(10, y + 2, &FONT_S, "INIT", sel ? C_ACC : C_INK);
                gfx_text_r(230, y + 2, &FONT_S, e == ENG_KEYS ? "A SINE TO BUILD ON" : "A SAW TO BUILD ON", C_MUTED);
            } else if (v >= 0) {
                gfx_text(10, y + 2, &FONT_S, synth_preset_name(e, v), sel ? C_ACC : C_INK);
                fmt_int(num, v + 1);
                gfx_text_r(230, y + 2, &FONT_S, num, C_MUTED);
            } else {
                char nm[UP_NAME + 1], u[4] = "U";
                int k, s = -1 - v;
                for (k = 0; k < UP_NAME; k++)
                    nm[k] = UPATCH[s].name[k];
                nm[UP_NAME] = 0;
                gfx_text(10, y + 2, &FONT_S, nm, sel ? C_ACC : C_INK);
                u[1] = (char)('0' + (s + 1) / 10);
                u[2] = (char)('0' + (s + 1) % 10);
                u[3] = 0;
                gfx_text_r(230, y + 2, &FONT_S, u, C_ACC_DIM);
            }
        }
    }
    gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, C_FOOT);
    gfx_text(6, FOOT_Y + 2, &FONT_S, "K1 BROWSE  K2 ENGINE", C_MUTED);
    if (e == ENG_VA || e == ENG_KEYS)
        gfx_text_r(234, FOOT_Y + 2, &FONT_S, "SHIFT+PATCH SAVE", C_MUTED);
}

/* SAVE AS (SHIFT + PATCH, 5 Dec): a letter a knob, < > the user slot, PATCH saves, PARA goes back */
static void saveas_page(void)
{
    static const char CH[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-";
    int t = APP.sel, e = synth_engine(t), s = APP.sa_slot % UP_N, k = APP.last_knob & 7, i, ci, n = (int)sizeof CH - 1;
    char r[12] = "USER ", line[40];
    r[5] = (char)('0' + (s + 1) / 10);
    r[6] = (char)('0' + (s + 1) % 10);
    r[7] = 0;
    header_bar("SAVE AS", r);
    line[0] = 0;
    scat(line, e == ENG_KEYS ? "DX7 - FROM " : "VA - FROM ");
    scat(line, synth_preset_name(e, synth_preset(t)));
    gfx_text(8, 24, &FONT_S, line, C_SOFT);
    for (i = 0; i < UP_NAME; i++) {              /* the eight letters, a knob each */
        int x = 1 + i * 30, act = i == k;
        char c[2] = {APP.sa_name[i], 0}, kn[2] = {(char)('1' + i), 0};
        gfx_fill(x, 46, 28, 50, act ? C_SEL : RGB(23, 23, 26));
        gfx_frame(x, 46, 28, 50, 1, act ? C_ACC : C_LANE);
        if (c[0] == ' ')
            gfx_fill(x + 9, 84, 10, 2, C_DIM);
        else
            gfx_text_c(x + 14, 52, &FONT_L, c, act ? C_ACC : C_INK);
        gfx_text_c(x + 14, 100, &FONT_S, kn, act ? C_ACC : C_MUTED);
    }
    for (ci = 0; ci < n && CH[ci] != APP.sa_name[k]; ci++)   /* the letters around the one in hand */
        ;
    gfx_round(3, 124, SCR_W - 6, 30, 4, RGB(23, 23, 26));
    for (i = -4; i <= 4; i++) {
        char c[2] = {CH[((ci + i) % n + n) % n], 0};
        int cx = SCR_W / 2 + i * 24;
        if (!i) {
            gfx_round(cx - 11, 127, 22, 24, 3, C_ACC);
            if (c[0] == ' ')
                gfx_fill(cx - 5, 145, 10, 2, C_ACC_INK);
            else
                gfx_text_c(cx, 129, &FONT_M, c, C_ACC_INK);
        } else if (c[0] == ' ') {
            gfx_fill(cx - 4, 145, 8, 2, C_DIM);
        } else {
            gfx_text_c(cx, 129, &FONT_M, c, i > -3 && i < 3 ? C_SOFT : C_DIM);
        }
    }
    line[0] = 0;
    if (UPATCH[s].used) {
        char nm[UP_NAME + 1];
        for (i = 0; i < UP_NAME; i++)
            nm[i] = UPATCH[s].name[i];
        nm[UP_NAME] = 0;
        scat(line, "REPLACES ");
        scat(line, nm);
        gfx_text(8, 162, &FONT_S, line, C_REC_SOFT);
    } else {
        gfx_text(8, 162, &FONT_S, "AN EMPTY SLOT", C_SOFT);
    }
    gfx_text(8, 180, &FONT_S, "KNOB 1-8: THE LETTERS", C_MUTED);
    gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, C_FOOT);
    gfx_text(6, FOOT_Y + 2, &FONT_S, "< > SLOT", C_MUTED);
    gfx_text_r(234, FOOT_Y + 2, &FONT_S, "PATCH SAVE  PARA BACK", C_MUTED);
}

static void fx_page(void)
{
    const fxknob_t *pg = FX_PAGES[APP.fx_page % FX_NPAGES], *d;
    int t = APP.sel, ext = synth_engine(t) == ENG_EXT, i, k = APP.last_knob & 7, n = APP.fx_page % FX_NPAGES;
    cell_t c[8];
    char title[24], num[4], big[20], lbl[28], right[24], nl[16], nr[16];
    for (i = 0; i < 8; i++) {
        int v;
        d = &pg[i];
        c[i].label = d->label;
        c[i].value[0] = 0;
        c[i].frac = -1;
        if (!d->label)
            continue;
        if (d->track && ext && d->id != FX_VEL) {
            scat(c[i].value, "-");
            continue;
        }
        v = fx_knob_value(t, d);
        fx_text(d->track ? -1 - (d->id - FX_REV) : d->id, v, c[i].value, 0);
        c[i].frac = d->id == FXG_TIME && !d->track ? v * 256 / (FX_NTIMES - 1)
                  : d->id == FXG_SCSRC && !d->track ? v * 32 : d->id == FXG_MTYPE && !d->track ? v * 256 : v * 2;
    }
    title[0] = 0;
    fmt_int(num, t + 1);
    scat(title, num);
    scat(title, " ");
    scat(title, TRACK_NAME[t]);
    scat(title, " - FX");
    right[0] = 0;
    scat(right, synth_fx(FXG_BYPASS) ? "BYPASSED " : "");
    scat(right, FX_PAGE_NAME[n]);
    scat(right, " ");
    fmt_int(num, n + 1);
    scat(right, num);
    scat(right, "/");
    fmt_int(num, FX_NPAGES);
    scat(right, num);
    d = &pg[k];
    lbl[0] = big[0] = 0;
    if (d->label) {
        scat(lbl, d->name);
        if (d->track) {                           /* the track's own */
            scat(lbl, ": ");
            scat(lbl, TRACK_NAME[t]);
        }
        if (d->track && ext && d->id != FX_VEL)
            scat(big, "EXTERNAL");
        else
            fx_text(d->track ? -1 - (d->id - FX_REV) : d->id, fx_knob_value(t, d), big, 1);
    }
    nl[0] = nr[0] = 0;
    scat(nl, "< ");
    scat(nl, FX_PAGE_NAME[(n + FX_NPAGES - 1) % FX_NPAGES]);
    scat(nr, FX_PAGE_NAME[(n + 1) % FX_NPAGES]);
    scat(nr, " >");
    knob_page(title, right, c, lbl, big, d->label ? c[k].frac : -1, nl, nr, FX_NPAGES, n);
    if (d->label && (d->track ? d->id == FX_DUCK || d->id == FX_CMP : d->id == FXG_COMP && synth_fx(FXG_COMP))) {
        /* its pull now, above the knob's number: a comp's, or the sidechain's as this track feels it */
        int r = !d->track ? synth_fx_reduction() : d->id == FX_CMP ? synth_track_comp(t)
              : synth_sc_pull() * synth_param(t, FX_DUCK) / 127, h = 30 * r / 255;
        gfx_fill(222, 22, 6, 30, C_LANE);
        gfx_fill(222, 22, 6, h, C_REC_SOFT);
    }
}

static void arp_page(void)
{
    static const char *const LBL[8] = {"ARP", "MODE", "RATE", "OCT", "GATE", "LTCH", "REPT", "R.RT"};
    static const char *const NAME[8] = {"ARPEGGIATOR", "ARP MODE", "ARP RATE", "ARP OCTAVES", "ARP GATE",
                                        "ARP LATCH", "NOTE REPEAT (DRUM TRACKS)", "NOTE REPEAT RATE"};
    int t = APP.sel, i, k = APP.last_knob & 7;
    const arp_set_t *as = &ARP.s[t];
    cell_t c[8];
    char title[24], num[4], big[20];
    for (i = 0; i < 8; i++) {
        c[i].label = LBL[i];
        c[i].value[0] = 0;
        c[i].frac = -1;
    }
    scat(c[0].value, as->on ? "ON" : "OFF");
    scat(c[1].value, ARP_MODE_NAME[as->mode]);
    scat(c[2].value, ARP_RATE_NAME[as->rate]);
    fmt_int(c[3].value, as->oct);
    c[3].frac = (as->oct - 1) * 256 / 3;
    fmt_int(c[4].value, as->gate);
    scat(c[4].value, "%");
    c[4].frac = as->gate * 256 / 100;
    scat(c[5].value, as->latch ? "ON" : "OFF");
    scat(c[6].value, ARP.rep_on ? "ON" : "OFF");
    scat(c[7].value, ARP_RATE_NAME[ARP.rep_rate]);
    title[0] = 0;
    fmt_int(num, t + 1);
    scat(title, num);
    scat(title, " ");
    scat(title, TRACK_NAME[t]);
    scat(title, " - ARP");
    big[0] = 0;
    if (k == 1)
        scat(big, as->mode == AM_UPDN ? "UP AND DOWN" : as->mode == AM_PLAYED ? "AS PLAYED" : ARP_MODE_NAME[as->mode]);
    else if (k == 3) {
        fmt_int(big, as->oct);
        scat(big, as->oct > 1 ? " OCTAVES" : " OCTAVE");
    } else
        scat(big, c[k].value);
    knob_page(title, as->on ? "ON" : "OFF", c, NAME[k], big, c[k].frac, k < 6 ? "ARP: ON / OFF" : "NOTE REPEAT",
              k < 6 ? "SHIFT+ARP: CLOSE" : "SHIFT: RATE", 0, 0);
}

/* ----------------------------------------------------------------- draw --- */
/* -------------------------------------------------------------- sessions --- */
/* (16 Dec) the sessions page's SETUPS: a row a setup (this page of eight), its name, tempo and key; a pad loads it */
static void setups_rows(void)
{
    char b[32], n[8];
    int s, np = (NSETUPS + 7) / 8;
    b[0] = 0;
    scat(b, "SETUPS");
    if (np > 1) {
        scat(b, " ");
        fmt_int(n, APP.setup_page + 1);
        scat(b, n);
        scat(b, "/");
        fmt_int(n, np);
        scat(b, n);
    }
    header_bar("SESSIONS", b);
    for (s = 0; s < 8; s++) {
        int k = APP.setup_page * 8 + s, y = ROW_Y0 + s * ROW_H, pend = APP.sess_pending == s;
        if (k >= NSETUPS)
            break;
        if (pend)
            gfx_round(2, y, SCR_W - 4, ROW_H - 2, 4, C_SEL);
        fmt_int(n, s + 1);
        gfx_text(10, y + 3, &FONT_M, n, C_ACC);
        b[0] = 0;
        scat(b, SETUPS[k].name);
        {   /* (a name too long for the row: cut, the tempo and key kept) */
            int e = 0;
            while (b[e])
                e++;
            while (e > 1 && gfx_text_w(&FONT_M, b) > 232 - 32 - 66)
                b[--e] = 0;
        }
        gfx_text(32, y + 3, &FONT_M, b, C_INK);
        if (pend) {
            gfx_text_r(232, y + 5, &FONT_S, "LOAD?", C_ACC);
        } else {
            fmt_int(b, (SETUPS[k].bpm10 + 5) / 10);   /* (123.9 shows as 124) */
            scat(b, " BPM  ");
            scat(b, SETUPS[k].key_short);
            gfx_text_r(232, y + 5, &FONT_S, b, C_SOFT);
        }
    }
    gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, C_FOOT);
    gfx_fill(0, FOOT_Y, SCR_W, 1, C_LINE);
    gfx_text(8, FOOT_Y + 2, &FONT_S, "PAD 1-8 LOADS A SETUP", C_SOFT);
    gfx_text_r(232, FOOT_Y + 2, &FONT_S, np > 1 ? "< > MORE" : "KNOB 1: ACTION", C_SOFT);
}

/* (17 Dec) the SONG page (SHIFT + PAD BANK): the steps, each a scene for a number of bars, eight rows around the step
 * in hand; the step playing marked. Knob 1 the step, 2 its scene, 3 its bars, 4 on / off, 5 the end */
static void song_page(void)
{
    const lsong_t *sg = &LP.song;
    int n = looper_song_len(), cur = APP.song_cur % LP_SONG_STEPS, top = cur - 3, r, k = APP.last_knob & 7;
    char b[32], m[8];
    if (top > LP_SONG_STEPS - 8)
        top = LP_SONG_STEPS - 8;
    if (top < 0)
        top = 0;
    b[0] = 0;
    if (sg->on && sg->step >= 0 && LP.xport == XP_PLAYING) {
        scat(b, "STEP ");
        fmt_int(m, sg->step + 1);
        scat(b, m);
        scat(b, "/");
        fmt_int(m, n);
        scat(b, m);
    } else {
        scat(b, sg->on ? "ON" : "OFF");
        scat(b, sg->end_stop ? "  THEN STOP" : "  THEN AGAIN");
    }
    header_bar("SONG", b);
    for (r = 0; r < 8; r++) {
        int st = top + r, y = ROW_Y0 + r * ROW_H, in = st < n, playing = sg->on && sg->step == st && LP.xport == XP_PLAYING;
        if (st == cur)
            gfx_round(2, y, SCR_W - 4, ROW_H - 2, 4, C_SEL);
        fmt_int(m, st + 1);
        gfx_text(10, y + 3, &FONT_M, m, playing ? C_ACC : in ? C_INK : C_DIM);
        if (sg->sc[st] >= LP_SONG_NONE) {
            gfx_text(44, y + 3, &FONT_M, st == n ? "END" : "-", st == cur && k == 1 ? C_ACC : C_DIM);
            continue;
        }
        b[0] = 0;
        scat(b, "SCENE ");
        fmt_int(m, sg->sc[st] + 1);
        scat(b, m);
        gfx_text(44, y + 3, &FONT_M, b, !in ? C_DIM : st == cur && k == 1 ? C_ACC : C_INK);
        fmt_int(b, sg->bars[st]);
        scat(b, sg->bars[st] == 1 ? " BAR" : " BARS");
        gfx_text_r(232, y + 5, &FONT_S, b, !in ? C_DIM : st == cur && k == 2 ? C_ACC : C_SOFT);
        if (playing)
            gfx_fill(2, y + 2, 3, ROW_H - 6, C_ACC);
    }
    gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, C_FOOT);
    gfx_fill(0, FOOT_Y, SCR_W, 1, C_LINE);
    gfx_text(8, FOOT_Y + 2, &FONT_S, "SCENE PADS WRITE STEPS", C_SOFT);
    gfx_text_r(232, FOOT_Y + 2, &FONT_S, "KNOB 4: ON/OFF", C_SOFT);
}

/* (17 Dec) the sessions page's LAST JAM: the jam kept by itself when the loops stopped; pad 1 brings it back */
static void last_jam_rows(void)
{
    const slot_info_t *si = &APP.auto_info;
    int y = ROW_Y0, pend = APP.sess_pending == 0;
    char b[32], n[8];
    header_bar("SESSIONS", "LAST JAM");
    if (pend)
        gfx_round(2, y, SCR_W - 4, ROW_H - 2, 4, C_SEL);
    gfx_text(10, y + 3, &FONT_M, "1", si->used ? C_ACC : C_DIM);
    if (si->used) {
        fmt_int(b, si->bpm10 / 10);
        scat(b, " BPM   ");
        fmt_int(n, si->loops);
        scat(b, n);
        scat(b, si->loops == 1 ? " LOOP" : " LOOPS");
        gfx_text(32, y + 3, &FONT_M, b, C_INK);
    } else {
        gfx_text(32, y + 3, &FONT_M, "NOTHING KEPT YET", C_DIM);
    }
    if (pend)
        gfx_text_r(232, y + 5, &FONT_S, "LOAD?", C_ACC);
    gfx_text(10, ROW_Y0 + ROW_H + 10, &FONT_S, "KEPT BY ITSELF WHEN THE LOOPS STOP", C_SOFT);
    gfx_text(10, ROW_Y0 + ROW_H + 30, &FONT_S, "AND NOTHING PLAYS FOR 3 SECONDS.", C_SOFT);
    gfx_text(10, ROW_Y0 + ROW_H + 50, &FONT_S, "SAVE IT TO A SLOT TO KEEP IT FOR GOOD.", C_SOFT);
    gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, C_FOOT);
    gfx_fill(0, FOOT_Y, SCR_W, 1, C_LINE);
    gfx_text(8, FOOT_Y + 2, &FONT_S, "PAD 1 BRINGS IT BACK", C_SOFT);
    gfx_text_r(232, FOOT_Y + 2, &FONT_S, "KNOB 1: ACTION", C_SOFT);
}

static void session_page(void)
{
    static const char *const mode[3] = {"SAVE", "LOAD", "DELETE"};
    static const char *const hint[3] = {"PAD 1-8 SAVES THERE", "PAD 1-8 LOADS IT", "PAD 1-8 DELETES IT"};
    char b[32], n[8];
    int s;
    if (APP.sess_mode == SM_SETUPS) {
        setups_rows();
        return;
    }
    if (APP.sess_mode == SM_LAST) {
        last_jam_rows();
        return;
    }
    header_bar("SESSIONS", mode[APP.sess_mode]);
    for (s = 0; s < LP_SLOTS; s++) {
        const slot_info_t *si = &APP.slots[s];
        int y = ROW_Y0 + s * ROW_H, pend = APP.sess_pending == s, x;
        if (pend)
            gfx_round(2, y, SCR_W - 4, ROW_H - 2, 4, C_SEL);
        fmt_int(n, s + 1);
        gfx_text(10, y + 3, &FONT_M, n, si->used ? C_ACC : C_DIM);
        if (si->used) {
            fmt_int(b, si->bpm10 / 10);
            scat(b, " BPM   ");
            fmt_int(n, si->loops);
            scat(b, n);
            scat(b, si->loops == 1 ? " LOOP" : " LOOPS");
            x = gfx_text(32, y + 3, &FONT_M, b, C_INK);
        } else {
            x = gfx_text(32, y + 3, &FONT_M, "EMPTY", C_DIM);
        }
        (void)x;
        if (pend)
            gfx_text_r(232, y + 5, &FONT_S, APP.sess_mode == SM_SAVE ? "OVERWRITE?" : APP.sess_mode == SM_LOAD ? "LOAD?" : "DELETE?", C_ACC);
        else if (s == APP.cur_slot)
            gfx_text_r(232, y + 5, &FONT_S, "THIS ONE", C_SOFT);
    }
    gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, C_FOOT);
    gfx_fill(0, FOOT_Y, SCR_W, 1, C_LINE);
    gfx_text(8, FOOT_Y + 2, &FONT_S, hint[APP.sess_mode], C_SOFT);
    gfx_text_r(232, FOOT_Y + 2, &FONT_S, "KNOB 1: ACTION", C_SOFT);
}

/* the CPU page (SHIFT + FADER BANK): the last second, as a share of the time a block has (725.6 us) */
static void pct10_text(char *b, uint32_t v)       /* 123 -> "12.3%" */
{
    char n[8] = {'.', (char)('0' + v % 10), '%', 0};
    fmt_int(b, (int)(v / 10));
    scat(b, n);
}

static void cpu_page(void)
{
    static const char *const ENG_SHORT[ENG_COUNT] = {"VA", "KIT", "DX", "EXT", "ORG", "MAL", "PLK", "STR", "WAV",
                                                      "PNO"};
    static const char *const LBL[6] = {"LOOPER", "MIX", "DELAY", "REVERB", "MASTER", "WAIT"};
    const synth_prof_t *pr = &APP.prof;
    uint32_t d = pr->blocks * SYNTH_PROF_BLOCK_TICKS / 1000u, v[6], sum = 0;
    char b[40], n[16];
    int p, i;
    if (!d || !pr->t[PR_TOTAL]) {
        header_bar("CPU", "");
        gfx_text_c(SCR_W / 2, 100, &FONT_M, pr->blocks ? "MEASURED ON THE KEYBOARD" : "MEASURING...", C_SOFT);
        gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, C_FOOT);
        gfx_text(8, FOOT_Y + 2, &FONT_S, "SHIFT + FADER BANK: BACK", C_SOFT);
        return;
    }
    b[0] = 0;
    pct10_text(b, pr->t[PR_TOTAL] / d);
    scat(b, "  PEAK ");
    fmt_int(n, (int)(pr->peak * 100u / SYNTH_PROF_BLOCK_TICKS));
    scat(b, n);
    scat(b, "%");
    header_bar(synth_cores() == 2 ? "CPU  2 CORES" : "CPU  1 CORE", b);
    for (p = 0; p < LP_NTRK; p++) {               /* each track: its share, its voices, what one voice costs */
        int y = ROW_Y0 + p * 18, e = synth_engine(p);
        uint32_t c = pr->t[PR_PART0 + p] / d, vx = pr->vox[p] * 10u / pr->blocks;
        sum += pr->t[PR_PART0 + p];
        fmt_int(b, p + 1);
        gfx_text(6, y, &FONT_S, b, C_DIM);
        gfx_text(20, y, &FONT_S, TRACK_NAME[p], C_INK);
        gfx_text(84, y, &FONT_S, ENG_SHORT[e % ENG_COUNT], C_SOFT);
        b[0] = 0;
        pct10_text(b, c);
        gfx_text_r(150, y, &FONT_S, b, c >= 150 ? C_ACC : C_INK);
        if (e == ENG_VA || e == ENG_KEYS || e >= ENG_X0) {
            fmt_int(b, (int)(vx / 10));
            n[0] = '.', n[1] = (char)('0' + vx % 10), n[2] = 'v', n[3] = 0;
            scat(b, n);
            gfx_text_r(192, y, &FONT_S, b, C_SOFT);
            if (vx >= 5) {                        /* (half a voice on average at least) */
                b[0] = 0;
                pct10_text(b, c * 10u / vx);
                scat(b, "/v");
                gfx_text_r(236, y, &FONT_S, b, C_SOFT);
            }
        }
    }
    for (i = 0; i < 5; i++)
        v[i] = pr->t[PR_LOOP + i];
    v[5] = pr->t[PR_WAIT];                        /* core 0 waiting for core 2 */
    (void)sum;
    gfx_fill(0, ROW_Y0 + 8 * 18 + 2, SCR_W, 1, C_LINE);
    for (i = 0; i < 6; i++) {
        int x = (i & 1) ? 124 : 6, y = ROW_Y0 + 8 * 18 + 6 + (i / 2) * 16;
        gfx_text(x, y, &FONT_S, LBL[i], C_SOFT);
        b[0] = 0;
        pct10_text(b, v[i] / d);
        gfx_text_r(x + 110, y, &FONT_S, b, C_INK);
    }
    gfx_fill(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, C_FOOT);
    gfx_fill(0, FOOT_Y, SCR_W, 1, C_LINE);
    if (APP.fault_pc) {                           /* a crash since power-on: where, to look up in the symbols */
        static const char hx[] = "0123456789ABCDEF";
        char f[40] = "CRASH C1 V00 PC ";
        uint32_t w[2] = {APP.fault_pc, APP.fault_rets};
        int n = 16, j, s;
        f[7] = (char)('1' + (APP.fault_core != 0));
        f[10] = hx[(APP.fault_vec >> 4) & 15];
        f[11] = hx[APP.fault_vec & 15];
        for (j = 0; j < 2; j++) {
            if (j) {
                f[n++] = ' ';
                f[n++] = 'R';
                f[n++] = 'T';
                f[n++] = ' ';
            }
            for (s = 28; s >= 0; s -= 4)
                f[n++] = hx[(w[j] >> s) & 15];
        }
        f[n] = 0;
        gfx_text(8, FOOT_Y + 2, &FONT_S, f, C_REC_SOFT);
        return;
    }
    b[0] = 0;                                     /* core 2's tracks, and the key scan inside the render */
    scat(b, "CORE 2 ");
    pct10_text(b + 7, pr->t[PR_C1] / d);
    gfx_text(8, FOOT_Y + 2, &FONT_S, b, C_SOFT);
    if (APP.vdd_mv) {                             /* the cores' supply, as raised at boot (1.38 V: M-VAVE's level) */
        char v[8];
        v[0] = (char)('0' + APP.vdd_mv / 1000u);
        v[1] = '.';
        v[2] = (char)('0' + APP.vdd_mv / 100u % 10u);
        v[3] = (char)('0' + APP.vdd_mv / 10u % 10u);
        v[4] = 'V';
        v[5] = 0;
        gfx_text_c(124, FOOT_Y + 2, &FONT_S, v, C_SOFT);
    }
    b[0] = 0;
    scat(b, "KEY SCAN ");
    pct10_text(b + 9, pr->t[PR_SCAN] / d);
    gfx_text_r(232, FOOT_Y + 2, &FONT_S, b, C_SOFT);
}

/* the platform's full-screen message (loupe_api.h): drawn instead of everything while set */
static char msg_title[24], msg_line[40];

void loupe_screen_message(const char *title, const char *line)
{
    int i;
    msg_title[0] = msg_line[0] = 0;
    if (!title)
        return;
    for (i = 0; i < (int)sizeof msg_title - 1 && title[i]; i++)
        msg_title[i] = title[i];
    msg_title[i] = 0;
    for (i = 0; line && i < (int)sizeof msg_line - 1 && line[i]; i++)
        msg_line[i] = line[i];
    msg_line[i] = 0;
}

/* ------------------------------------------------------ the main screen ---
 * (5 Dec, design B) The selected track as a piano roll over all eight tracks as strips. A melodic track: a row per
 * semitone (black keys darker, the Cs labelled), its knob moves as a curve along the bottom; a drum kit: a row per
 * drum it plays, a step grid. Brighter notes were played harder; what this overdub adds is orange (red in replace
 * mode), a first take red. At each frame's first band the play positions are taken (so the bands agree), the
 * selected track's notes are paired, and the strips' pictures are redrawn where their loop changed (one a frame
 * anyway; every frame while recording). The UI only reads the looper: a pairing taken while the audio inserts an
 * event can be off for one frame. */
#define RL_Y 23                  /* the roll: rows RL_Y .. RL_Y + RL_H - 1 */
#define RL_H 91                  /* (105 before the knob row, 16 Dec) */
#define KR_Y (RL_Y + RL_H)       /* the knob row: KR_Y .. KR_Y + KR_H - 1, between the roll and the strips */
#define KR_H 15
#define RL_X1 236                /* its right edge (exclusive); its left: after the labels */
#define AU_H 14                  /* the knob-move band at its bottom (a track with moves) */
#define ST_Y0 131                /* the strips: 8 rows of ST_DY */
#define ST_DY 11
#define ST_X 10
#define ST_W 224
#define ST_ROWS 7                /* pitch rows in a strip */
#define RN_MAX 512
#define DRUM_SLOTS 16
#define C_KEYB RGB(35, 35, 39)   /* a black key's row */
#define C_BEAT RGB(56, 56, 62)
#define C_GRID RGB(47, 47, 52)
#define C_MUTE_LANE RGB(30, 30, 33)
#define C_MUTE_NOTE RGB(78, 78, 84)

typedef struct {
    uint16_t s, e;               /* ticks; e past the axis' length: the note wraps to the start */
    uint8_t p, v, f;             /* sounding pitch (a kit: its drum slot), velocity, RN_* */
} rnote_t;
enum { RN_NEW = 1 };
typedef struct {
    int32_t len, pos;            /* the axis (ticks) and the play position on it (-1 none) */
    int unit, nb, rec;           /* bar or beat, how many, a first take */
    int parked;                  /* (new) the position is the parked playhead (stopped): drawn red */
} axis_t;

static rnote_t rn[RN_MAX];       /* the selected track's notes (and the strips' scratch while they are drawn) */
static int rn_n, rl_ok, rl_lo, rl_hi, rl_nrow;
static int8_t rl_drow[DRUM_SLOTS];   /* a kit: each slot's row (from the bottom), -1 not played */
static axis_t rl_ax[LP_NTRK];
static int16_t au_lane = -1;     /* the knob-move lane shown, -1 none */
static uint8_t au_val[RL_X1];    /* its value (0..127) for each column */
static char au_name[8];
static struct {
    uint32_t key;
    uint8_t ok;
    uint8_t bits[ST_ROWS][ST_W / 8];
} strip_pic[LP_NTRK];
static uint8_t strip_rr;

static int drum_slot(int note) { return ((note - 36) % DRUM_SLOTS + DRUM_SLOTS) % DRUM_SLOTS; }

static void track_axis(const track_lp_t *t, axis_t *a)
{
    a->rec = 0;
    a->parked = 0;
    a->pos = -1;
    if (t->state == TS_REC || t->state == TS_ARMED) {   /* a first take: the bars so far, as its lane grows */
        int32_t el = LP.gtick - t->rec_start, total = t->close_at != 0x7fffffff ? t->close_at - t->rec_start : 0;
        int bars;
        if (el < 0)
            el = 0;
        bars = lp_clamp(total ? (total + LP_BAR - 1) / LP_BAR : el / LP_BAR + 1, 1, LP_MAXBARS);
        a->rec = 1;
        a->unit = LP_BAR;
        a->nb = bars;
        a->len = (int32_t)bars * LP_BAR;
        if (total && total < LP_BAR) {
            a->unit = LP_BEAT;
            a->nb = lp_clamp(total / LP_BEAT, 1, 4);
            a->len = total;
        }
        if (t->state == TS_REC && LP.xport == XP_PLAYING)
            a->pos = el < a->len ? el : a->len - 1;
        return;
    }
    if (looper_has_loop(t)) {
        a->len = t->len;
        a->unit = t->len >= LP_BAR ? LP_BAR : LP_BEAT;
        a->nb = (a->len + a->unit - 1) / a->unit;
        if (LP.xport == XP_PLAYING) {
            if (LP.gtick >= looper_part_start(t) && LP.gtick < looper_part_end(t))   /* (new) none before a part begins or after it has played */
                a->pos = t->pos < a->len ? t->pos : 0;
        } else if (LP.xport == XP_STOPPED && looper_park() > 0 && looper_park() >= looper_part_start(t) &&
                   looper_park() < looper_part_end(t)) {
            a->pos = looper_park_pos(t);         /* the parked playhead, red */
            a->parked = 1;
        }
        return;
    }
    a->len = LP_BAR;
    a->unit = LP_BAR;
    a->nb = 1;
}

/* the track's notes, each note-on paired with its note-off in loop order (a note-off before any note-on ends a note
 * that wraps around the end; a key still down lasts to the play position) */
static int collect_notes(int i, const axis_t *a, rnote_t *out, int max)
{
    const track_lp_t *t = &LP.t[i];
    int16_t open[128];
    int32_t woff[128];
    int n = 0, k, nev = t->nev, drum = synth_engine(i) == ENG_DRUMS, tr = drum ? 0 : t->transpose;
    int pass = t->cur_pass, newp = t->od ? t->sess_pass : 256;
    if (nev > LP_MAXEV)
        nev = LP_MAXEV;
    for (k = 0; k < 128; k++) {
        open[k] = -1;
        woff[k] = -1;
    }
    for (k = 0; k < nev; k++) {
        const lev_t *e = &t->ev[k];
        int p = e->d1 & 127;
        if (e->kind > EV_NOTEOFF || e->born > pass || (e->dead && e->dead <= pass) || e->etick >= a->len)
            continue;
        if (e->kind == EV_NOTEON) {
            if (open[p] >= 0)                    /* struck again before it ended: the first ends here */
                out[open[p]].e = e->etick;
            open[p] = -1;
            if (n >= max)
                continue;
            out[n].s = out[n].e = e->etick;
            out[n].p = (uint8_t)(drum ? drum_slot(p) : lp_clamp(p + tr, 0, 127));
            out[n].v = e->d2;
            out[n].f = (uint8_t)(e->born >= newp ? RN_NEW : 0);
            open[p] = (int16_t)n++;
        } else if (open[p] >= 0) {
            out[open[p]].e = e->etick;
            open[p] = -1;
        } else if (woff[p] < 0) {
            woff[p] = e->etick;
        }
    }
    for (k = 0; k < 128; k++) {
        rnote_t *r;
        if (open[k] < 0)
            continue;
        r = &out[open[k]];
        if (woff[k] >= 0 && !a->rec)
            r->e = (uint16_t)(woff[k] + a->len);
        else if (a->pos >= 0)
            r->e = (uint16_t)(a->pos >= r->s ? a->pos : a->pos + a->len);
        else
            r->e = (uint16_t)(r->s + LP_PPQN / 4);
    }
    return n;
}

static uint32_t strip_key(int i)
{
    const track_lp_t *t = &LP.t[i];
    uint32_t h = 2166136261u;
    int nev = t->nev;
#define KMIX(v) (h = (h ^ (uint32_t)(v)) * 16777619u)
    KMIX(nev);
    KMIX(t->len);
    KMIX(t->cur_pass);
    KMIX(t->state);
    KMIX((uint8_t)t->transpose);
    KMIX(t->q_on | t->q_grid << 4);
    KMIX(t->q_str);
    KMIX(t->swing);
    KMIX(synth_engine(i));
    if (nev > 0 && nev <= LP_MAXEV) {
        KMIX(t->ev[0].etick | t->ev[0].d1 << 16);
        KMIX(t->ev[nev - 1].etick | t->ev[nev - 1].d1 << 16);
    }
#undef KMIX
    return h;
}

/* a strip's picture: ST_ROWS pitch rows (a kit: its drums in slot order), a bit per pixel */
static void strip_build(int i)
{
    const axis_t *a = &rl_ax[i];
    int n = collect_notes(i, a, rn, RN_MAX), k, lo = 127, hi = 0;
    int8_t rank[DRUM_SLOTS];
    lp_memset(strip_pic[i].bits, 0, sizeof strip_pic[i].bits);
    strip_pic[i].key = strip_key(i);
    strip_pic[i].ok = 1;
    if (synth_engine(i) == ENG_DRUMS) {
        int nr = 0;
        uint16_t used = 0;
        for (k = 0; k < n; k++)
            used |= (uint16_t)(1u << rn[k].p);
        for (k = 0; k < DRUM_SLOTS; k++)
            rank[k] = (int8_t)((used >> k) & 1 ? nr++ : -1);
        lo = 0;
        hi = nr - 1;
    } else {
        for (k = 0; k < n; k++) {
            lo = rn[k].p < lo ? rn[k].p : lo;
            hi = rn[k].p > hi ? rn[k].p : hi;
        }
    }
    for (k = 0; k < n; k++) {
        const rnote_t *r = &rn[k];
        int v = synth_engine(i) == ENG_DRUMS ? rank[r->p] : r->p, row, x0, x1, part;
        if (v < 0)
            continue;
        row = hi > lo ? (v - lo) * (ST_ROWS - 1) / (hi - lo) : ST_ROWS / 2;
        row = ST_ROWS - 1 - row;
        for (part = 0; part < 2; part++) {       /* a note that wraps: its end at the start */
            int32_t s = part ? 0 : r->s, e = part ? r->e - a->len : (r->e > a->len ? a->len : r->e);
            if (part && r->e <= a->len)
                break;
            x0 = (int)(s * (ST_W + 1) / a->len);
            x1 = (int)(e * (ST_W + 1) / a->len);
            if (x1 <= x0)
                x1 = x0 + 1;
            for (; x0 < x1 && x0 < ST_W; x0++)
                strip_pic[i].bits[row][x0 >> 3] |= (uint8_t)(1u << (x0 & 7));
        }
    }
}

/* the parameter a knob-move lane moves: its 4-letter label and range */
static void lane_label(int i, int lane, char *out, int *mn, int *mx)
{
    int pg, k;
    *mn = 0;
    *mx = 127;
    if (lane >= 256) {
        const char *s = lane == LN_BEND ? "BEND" : lane == LN_MOD ? "MOD" : "PRES";
        out[0] = 0;
        scat(out, s);
        if (lane == LN_BEND)
            *mx = 16383;
        return;
    }
    for (pg = 0; pg < synth_npages(i); pg++) {
        const ppage_t *pp = synth_page(i, pg);
        for (k = 0; pp && k < 8; k++) {
            if (pp->p[k].label && pp->p[k].id == lane) {
                out[0] = 0;
                scat(out, pp->p[k].label);
                *mn = pp->p[k].min;
                *mx = pp->p[k].max > pp->p[k].min ? pp->p[k].max : pp->p[k].min + 1;
                return;
            }
        }
    }
    out[0] = 0;
    {
        static const char *const TF[8] = {"LOW", "MID", "FREQ", "HIGH", "LCUT", "HCUT", "DRV", "CMP"};
        scat(out, lane == FX_REV ? "REV" : lane == FX_DLY ? "DLY" : lane == FX_MOD ? "MOD" : lane == FX_PAN ? "PAN"
                  : lane == FX_DUCK ? "DUCK"
                  : lane >= FX_LOW && lane <= FX_LAST ? TF[lane - FX_LOW] : "KNOB");
    }
}

static int ev_lane(const lev_t *e)
{
    return e->kind == EV_PARAM ? e->d1 : e->kind == EV_BEND ? LN_BEND : e->kind == EV_MOD ? LN_MOD
         : e->kind == EV_PRESS ? LN_PRESS : -1;
}

/* the selected track's busiest knob-move lane as a value per column */
static void auto_build(int i, int w)
{
    static uint16_t cnt[LN_COUNT];
    const track_lp_t *t = &LP.t[i];
    const axis_t *a = &rl_ax[i];
    int nev = t->nev, k, best = -1, x, mn, mx, cur = -1, pass = t->cur_pass;
    au_lane = -1;
    if (nev > LP_MAXEV)
        nev = LP_MAXEV;
    lp_memset(cnt, 0, sizeof cnt);
    for (k = 0; k < nev; k++) {
        const lev_t *e = &t->ev[k];
        int ln = ev_lane(e);
        if (ln < 0 || e->born > pass || (e->dead && e->dead <= pass) || e->etick >= a->len)
            continue;
        if (++cnt[ln] > (best >= 0 ? cnt[best] : 0))
            best = ln;
    }
    if (best < 0)
        return;
    lane_label(i, best, au_name, &mn, &mx);
    for (k = 0; k < nev; k++) {                  /* the value going into the loop's start: its last move (a first
                                                    take: its first) */
        const lev_t *e = &t->ev[k];
        if (ev_lane(e) != best || e->born > pass || (e->dead && e->dead <= pass) || e->etick >= a->len)
            continue;
        cur = e->kind == EV_PARAM ? e->d2 : e->kind == EV_BEND ? (e->d1 | e->d2 << 7) : e->d1;
        if (a->rec)
            break;
    }
    k = 0;
    for (x = 0; x < w; x++) {
        int32_t tk = (int32_t)x * a->len / w;
        for (; k < nev; k++) {
            const lev_t *e = &t->ev[k];
            if (e->etick > tk)
                break;
            if (ev_lane(e) != best || e->born > pass || (e->dead && e->dead <= pass))
                continue;
            cur = e->kind == EV_PARAM ? e->d2 : e->kind == EV_BEND ? (e->d1 | e->d2 << 7) : e->d1;
        }
        au_val[x] = (uint8_t)lp_clamp((cur - mn) * 127 / (mx - mn), 0, 127);
    }
    au_lane = (int16_t)best;
}

/* the frame's start: positions, the strips' pictures, the selected track's notes and its rows */
static void roll_frame(void)
{
    int i, k, sel = APP.sel, drum = synth_engine(sel) == ENG_DRUMS;
    for (i = 0; i < LP_NTRK; i++)
        track_axis(&LP.t[i], &rl_ax[i]);
    strip_rr = (uint8_t)((strip_rr + 1) % LP_NTRK);
    for (i = 0; i < LP_NTRK; i++) {
        const track_lp_t *t = &LP.t[i];
        if (!looper_has_loop(t) || t->state == TS_REC || t->state == TS_ARMED)
            continue;                            /* (drawn as a lane) */
        if (!strip_pic[i].ok || strip_pic[i].key != strip_key(i) || t->od || i == strip_rr)
            strip_build(i);
    }
    rn_n = collect_notes(sel, &rl_ax[sel], rn, RN_MAX);
    if (drum) {
        uint16_t used = 0;
        for (k = 0; k < rn_n; k++)
            used |= (uint16_t)(1u << rn[k].p);
        rl_nrow = 0;
        for (k = 0; k < DRUM_SLOTS; k++)
            rl_drow[k] = (int8_t)((used >> k) & 1 ? rl_nrow++ : -1);
    } else {
        int lo = 127, hi = 0;
        for (k = 0; k < rn_n; k++) {
            lo = rn[k].p < lo ? rn[k].p : lo;
            hi = rn[k].p > hi ? rn[k].p : hi;
        }
        if (!rn_n) {
            lo = 53;                             /* nothing yet: around C3 */
            hi = 67;
        }
        lo--;
        hi++;
        while (hi - lo + 1 < 15) {               /* at least 15 rows: a few notes don't fill the roll */
            if (hi < 127)
                hi++;
            if (hi - lo + 1 < 15 && lo > 0)
                lo--;
        }
        rl_lo = lp_clamp(lo, 0, 127);
        rl_hi = lp_clamp(hi, 0, 127);
    }
    auto_build(sel, RL_X1 - (drum ? 50 : 22));
    rl_ok = 1;
}

static int roll_x(int x0, int w, const axis_t *a, int32_t tk) { return x0 + (int)(tk * (w + 1) / a->len); }

/* a lane's background: its bars, a 1-pixel gap between them */
static void bar_cells(int x0, int y, int w, int h, const axis_t *a, uint16_t c)
{
    int b;
    for (b = 0; b < a->nb; b++) {
        int bx = x0 + b * (w + 1) / a->nb, bw = x0 + (b + 1) * (w + 1) / a->nb - 1 - bx;
        gfx_fill(bx, y, bw, h, c);
    }
}

static void big_roll(void)
{
    int i = APP.sel, k, b, drum = synth_engine(i) == ENG_DRUMS;
    const track_lp_t *t = &LP.t[i];
    const axis_t *a = &rl_ax[i];
    int x0 = drum ? 50 : 22, w = RL_X1 - x0, top = RL_Y, h = RL_H, span = rl_hi - rl_lo + 1, grid, lasty = -99;
    uint16_t col = rgb565(sound_rgb(i)), bg = t->muted ? C_MUTE_LANE : C_LANE, nc, newc;
    if (gfx_band_y1() <= RL_Y || gfx_band_y0() >= RL_Y + RL_H)
        return;
    if (!looper_has_loop(t) && t->state != TS_REC && t->state != TS_ARMED) {
        for (k = 0; k < SCR_W - 8; k += 4) {     /* dashed outline */
            gfx_fill(4 + k, top, 2, 1, RGB(58, 58, 62));
            gfx_fill(4 + k, top + h - 1, 2, 1, RGB(58, 58, 62));
        }
        for (k = 0; k < h; k += 4) {
            gfx_fill(4, top + k, 1, 2, RGB(58, 58, 62));
            gfx_fill(SCR_W - 5, top + k, 1, 2, RGB(58, 58, 62));
        }
        gfx_text_c(SCR_W / 2, top + h / 2 - 8, &FONT_S, "NO LOOP YET", C_DIM);
        return;
    }
    if (au_lane >= 0)
        h -= AU_H + 2;
    grid = t->q_on ? QG_TICKS[t->q_grid] : LP_PPQN / 4;
    for (b = 0; b < a->nb; b++) {                /* the bars: key rows, beats, the grid */
        int bx = x0 + b * (w + 1) / a->nb, bw = x0 + (b + 1) * (w + 1) / a->nb - 1 - bx, nsub = a->unit / grid, s;
        gfx_fill(bx, top, bw, h, bg);
        if (!drum) {
            int p;
            for (p = rl_lo; p <= rl_hi; p++) {
                int m = p % 12, ya, yb;
                if (m != 1 && m != 3 && m != 6 && m != 8 && m != 10)
                    continue;
                ya = top + (rl_hi - p) * h / span;
                yb = top + (rl_hi - p + 1) * h / span;
                gfx_fill(bx, ya, bw, yb - ya, C_KEYB);
            }
        } else {
            for (k = 1; k < rl_nrow; k++)
                gfx_fill(bx, top + k * h / rl_nrow, bw, 1, C_BG);
        }
        if (nsub > 1 && bw * grid / a->unit < 4)  /* too dense: the beats only (16 bars: the bars only) */
            nsub = a->unit == LP_BAR && bw >= 16 ? 4 : 1;
        for (s = 1; s < nsub; s++) {
            int32_t tk = (int32_t)s * a->unit / nsub;
            gfx_fill(bx + (int)(tk * (bw + 1) / a->unit), top, 1, h, tk % LP_BEAT ? C_GRID : C_BEAT);
        }
    }
    newc = t->replace ? C_REC : C_OD;
    for (k = 0; k < rn_n; k++) {                 /* the notes */
        const rnote_t *r = &rn[k];
        int ya, yh, part;
        if (drum) {
            int row = rl_drow[r->p];
            if (row < 0)
                continue;
            ya = top + (rl_nrow - 1 - row) * h / rl_nrow + 1;
            yh = top + (rl_nrow - row) * h / rl_nrow - 1 - ya;
        } else {
            if (r->p < rl_lo || r->p > rl_hi)
                continue;
            ya = top + (rl_hi - r->p) * h / span;
            yh = top + (rl_hi - r->p + 1) * h / span - ya - 1;
            if (yh < 2)
                yh = 2;
        }
        nc = t->muted ? C_MUTE_NOTE : a->rec ? C_REC : (r->f & RN_NEW) ? newc : col;
        nc = gfx_mix(bg, nc, 110 + r->v * 146 / 127);
        if (drum) {                              /* a hit: one grid step */
            int xa = roll_x(x0, w, a, r->s) + 1, xb = roll_x(x0, w, a, r->s + grid) - 1;
            gfx_fill(xa, ya, xb - xa > 2 ? xb - xa : 2, yh, nc);
            continue;
        }
        for (part = 0; part < 2; part++) {
            int32_t s = part ? 0 : r->s, e = part ? r->e - a->len : (r->e > a->len ? a->len : r->e);
            int xa, xb;
            if (part && r->e <= a->len)
                break;
            xa = roll_x(x0, w, a, s);
            xb = roll_x(x0, w, a, e) - 1;
            gfx_fill(xa, ya, xb - xa > 2 ? xb - xa : 2, yh, nc);
        }
    }
    if (drum) {                                  /* the drums' names */
        for (k = 0; k < DRUM_SLOTS; k++) {
            int row = rl_drow[k], y;
            char nm[16];
            const char *s;
            if (row < 0)
                continue;
            y = top + (rl_nrow - 1 - row) * h / rl_nrow + (h / rl_nrow) / 2 - 8;
            if (lasty != -99 && y > lasty - 11 && y < lasty + 11)
                continue;
            s = synth_drum_name(i, k);
            nm[0] = 0;
            scat(nm, s ? s : "");
            fit_text(nm, x0 - 6);
            gfx_text(3, y, &FONT_S, nm, C_SOFT);
            lasty = y;
        }
    } else {                                     /* the Cs */
        int p;
        for (p = rl_hi; p >= rl_lo; p--) {
            char nm[6] = "C";
            int y;
            if (p % 12)
                continue;
            y = top + (rl_hi - p) * h / span + (h / span) / 2 - 8;
            fmt_int(nm + 1, p / 12 - 2);
            if (y < top - 3)
                y = top - 3;
            gfx_text(3, y, &FONT_S, nm, C_SOFT);
        }
    }
    if (au_lane >= 0) {                          /* the knob moves: a line along the bottom */
        int ab = RL_Y + RL_H, ay = ab - AU_H, x, prev = -1;
        uint16_t lc = t->muted ? C_MUTE_NOTE : gfx_mix(RGB(24, 24, 27), col, 200);
        gfx_fill(x0, ay, w, AU_H, RGB(24, 24, 27));
        for (x = 0; x < w; x++) {
            int y = ab - 2 - au_val[x] * (AU_H - 3) / 127;
            int y0 = prev < 0 ? y : (prev < y ? prev : y), y1 = prev < 0 ? y : (prev > y ? prev : y);
            gfx_fill(x0 + x, y0, 1, y1 - y0 + 1, lc);
            prev = y;
        }
        {
            char nm[8];
            nm[0] = 0;
            scat(nm, au_name);
            fit_text(nm, x0 - 4);
            gfx_text(3, ay - 2, &FONT_S, nm, C_SOFT);
        }
    }
    if (a->pos >= 0) {                           /* the play position */
        uint16_t pc = a->rec || a->parked ? C_REC : t->od ? newc : C_INK;
        gfx_fill(roll_x(x0, w, a, a->pos), top, 1, RL_H, pc);
    }
    {                                            /* the track's state, top right */
        const char *s = 0;
        uint16_t c = C_SOFT;
        if (t->state == TS_REC)
            s = "REC", c = C_REC_SOFT;
        else if (t->state == TS_ARMED)
            s = blink(400) ? "ARMED" : 0, c = C_REC_SOFT;
        else if (t->od)
            s = t->replace ? "RPL" : "OVR", c = t->replace ? C_REC_SOFT : C_OD;
        else if (t->full)
            s = "FULL", c = C_REC;
        else if (t->muted)
            s = "MUTE", c = C_MUTED;
        if (t->state == TS_ARMED && blink(400))
            gfx_frame(x0, top, w, h, 1, C_REC);
        if (s) {
            int bw = gfx_text_w(&FONT_S, s) + 10;
            gfx_round(RL_X1 - bw - 1, top + 1, bw, 15, 3, RGB(28, 28, 32));
            gfx_text(RL_X1 - bw + 4, top, &FONT_S, s, c);
        }
    }
}

static int track_has_clips(int i)
{
    int s;
    for (s = 0; s < LP_SCENES; s++)
        if (looper_track_scene_used(i, s))
            return 1;
    return 0;
}

/* a scene's number in 3 x 5 pixels (the strips are 7 high) */
static void digit35(int x, int y, int d, uint16_t c)
{
    static const uint8_t G[8][5] = {{2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1},
                                    {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7}};
    int r, k;
    if (d < 1 || d > 8)
        return;
    for (r = 0; r < 5; r++)
        for (k = 0; k < 3; k++)
            if (G[d - 1][r] & (4 >> k))
                gfx_fill(x + k, y + r, 1, 1, c);
}

/* (16 Dec) the knob row: what the eight knobs turn on this screen (the selected track's first SOUND page), each
 * knob's 4-letter name in its column, left to right like the knobs, a bar under it where it stands; the knob being
 * turned (its pop-up showing) lit */
static void knob_names(void)
{
    const ppage_t *pg = synth_page(APP.sel, 0);
    int t = APP.sel, i;
    if (gfx_band_y1() <= KR_Y || gfx_band_y0() >= KR_Y + KR_H)
        return;
    gfx_fill(0, KR_Y, SCR_W, KR_H, C_BG);
    if (APP.edit) {                              /* (new) EDIT: what each knob edits; the A-B loop shows its state */
        static const char *const en[8] = {"HEAD", "A-B", "ZOOM", "SEL", "COPY", "PITCH", "FX1", "MARK"};
        for (i = 0; i < 8; i++) {
            int x = i * 30, act = APP.pop_until && i == APP.pop_knob, ab = i == 1 ? looper_ab_state() : 0;
            int zm = i == 2 ? APP.zoom : 0, sl = i == 3 ? looper_sel_get(0, 0) : 0, mk = i == 7 ? looper_mark_count() : 0;
            char zl[8];
            const char *lab = en[i];
            if (zm) {                            /* the zoom: the bars in view */
                fmt_int(zl, app_zoom_bars(zm));
                lab = zl;
            }
            if (mk) {                            /* the markers: how many */
                fmt_int(zl, mk);
                lab = zl;
            }
            gfx_text_c(x + 15, KR_Y - 3, &FONT_S, lab,
                       sl ? C_SELY : act || ab == 2 || zm || mk ? C_ACC : i > 2 && i != 7 ? C_MUTED : C_SOFT);
            gfx_fill(x + 4, KR_Y + KR_H - 3, 22, 2, C_LANE);
            if (ab)
                gfx_fill(x + 4, KR_Y + KR_H - 3, ab == 2 ? 22 : 11, 2, C_ACC);
            if (zm)                              /* the zoom: how far out */
                gfx_fill(x + 4, KR_Y + KR_H - 3, 22 * zm / 7, 2, C_ACC);
            if (sl)                              /* a selection: yellow */
                gfx_fill(x + 4, KR_Y + KR_H - 3, 22, 2, C_SELY);
        }
        return;
    }
    for (i = 0; i < 8; i++) {
        const pdesc_t *d = &pg->p[i];
        int x = i * 30, act = APP.pop_until && i == APP.pop_knob, f;
        if (!d->label)
            continue;
        gfx_text_c(x + 15, KR_Y - 3, &FONT_S, d->label, act ? C_ACC : C_SOFT);
        f = d->max ? (synth_param(t, d->id) - d->min) * 22 / (d->max - d->min) : 0;
        gfx_fill(x + 4, KR_Y + KR_H - 3, 22, 2, C_LANE);
        gfx_fill(x + 4, KR_Y + KR_H - 3, lp_clamp(f, 0, 22), 2, act ? C_ACC : RGB(138, 138, 144));
    }
}

/* (new) the timeline view (EDIT with the zoom out): each strip shows a time window of the timeline, a part from its start,
 * its notes as they come round; the playhead is one line through all of them */
#define TL_ON() (APP.edit && APP.zoom)
static int32_t tl_span(void) { return (int32_t)app_zoom_bars(APP.zoom) * LP_BAR; }
static int32_t tl_head(void) { return LP.xport == XP_PLAYING ? LP.gtick : LP.xport == XP_STOPPED ? looper_park() : 0; }
static int32_t tl_v0(void)                       /* the window: the page the playhead is on */
{
    int32_t span = tl_span(), h = tl_head();
    return h < 0 ? 0 : h / span * span;
}

/* the columns the selection covers in this window (0: none in it) */
static int sel_cols(int *x0, int *x1)
{
    int32_t a, b, span = tl_span(), v0 = tl_v0();
    if (!looper_sel_get(&a, &b) || b <= v0 || a >= v0 + span)
        return 0;
    *x0 = a <= v0 ? 0 : (int)((a - v0) * ST_W / span);
    *x1 = b >= v0 + span ? ST_W : (int)((b - v0) * ST_W / span);
    if (*x1 <= *x0)
        *x1 = *x0 + 1;
    return 1;
}

/* a number in 3 x 5 digits (a marker's) */
static int num35(int x, int y, int n, uint16_t c)
{
    static const uint8_t G[10][5] = {{7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1},
                                     {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7}};
    int w = n >= 100 ? 3 : n >= 10 ? 2 : 1, i, r, k;
    for (i = 0; i < w; i++) {
        int d = w == 3 ? (i == 0 ? n / 100 : i == 1 ? n / 10 % 10 : n % 10) : w == 2 ? (i == 0 ? n / 10 : n % 10) : n;
        for (r = 0; r < 5; r++)
            for (k = 0; k < 3; k++)
                if (G[d][r] & (4 >> k))
                    gfx_fill(x + i * 4 + k, y + r, 1, 1, c);
    }
    return w * 4 - 1;
}

static void strip_timeline(int i, int y, int h, uint16_t col, uint16_t bg)
{
    const track_lp_t *t = &LP.t[i];
    static int16_t xp[ST_W];                     /* the picture's column for each column of the window */
    int32_t span = tl_span(), v0 = tl_v0(), st = looper_part_start(t), en = looper_part_end(t), len = t->len;
    int32_t x0 = -1, x1 = -1, x, row;
    uint16_t nc = t->muted ? C_MUTE_NOTE : col;
    for (x = 0; x < ST_W; x++) {
        int32_t T = v0 + x * span / ST_W, p;
        if (T < st || T >= en) {                 /* before the part, or (a part played once) after it */
            xp[x] = -1;
            continue;
        }
        if (x0 < 0)
            x0 = x;
        x1 = x + 1;
        p = ((T - t->anchor) % len + len) % len;
        xp[x] = (int16_t)(p * ST_W / len);
    }
    if (x0 < 0) {                                /* no part in this window */
        for (x = 0; x < ST_W; x += 4)
            gfx_fill(ST_X + x, y + h / 2, 2, 1, RGB(52, 52, 56));
        return;
    }
    gfx_fill(ST_X + x0, y, x1 - x0, h, bg);      /* the part: from its start to its end, once */
    gfx_fill(ST_X + x0, y, 1, h, col);           /* its start */
    {
        int sx0, sx1;
        if (i == APP.sel && sel_cols(&sx0, &sx1))   /* (new) the selection: yellow under the notes */
            gfx_fill(ST_X + sx0, y, sx1 - sx0, h, C_SELBG);
    }
    for (row = 0; row < ST_ROWS; row++) {
        const uint8_t *bits = strip_pic[i].bits[row];
        x = x0;
        while (x < x1) {
            int xe;
            if (xp[x] < 0 || !(bits[xp[x] >> 3] & (1u << (xp[x] & 7)))) {
                x++;
                continue;
            }
            for (xe = x + 1; xe < x1 && xp[xe] >= 0 && (bits[xp[xe] >> 3] & (1u << (xp[xe] & 7))); xe++)
                ;
            gfx_fill(ST_X + x, y + row, xe - x, 1, nc);
            x = xe;
        }
    }
}

/* (22 Dec) the parts that wait on track i, each in the color of its sound: its time, its notes by their pitch */
static void strip_waiting(int i, int y, int h, uint16_t bg)
{
    int32_t span = tl_span(), v0 = tl_v0();
    int k0 = looper_has_loop(&LP.t[i]) ? 1 : 0, j;
    for (j = 0; j < LP_PARTS; j++) {
        int32_t st, ln, tick;
        int sd, ld, note, n, lo = 128, hi = -1, x0, x1;
        uint16_t pc;
        if (!looper_part_get(i, k0 + j, &st, &ln, &sd, &ld))
            break;
        if (st + ln <= v0 || st >= v0 + span)
            continue;
        x0 = st <= v0 ? 0 : (int)((st - v0) * ST_W / span);
        x1 = st + ln >= v0 + span ? ST_W : (int)((st + ln - v0) * ST_W / span);
        if (x1 <= x0)
            x1 = x0 + 1;
        pc = rgb565(part_rgb(i, sd));
        gfx_fill(ST_X + x0, y, x1 - x0, h, bg);
        if (st >= v0)
            gfx_fill(ST_X + x0, y, 1, h, pc);
        for (n = 0; looper_part_note(i, k0 + j, n, &tick, &note); n++) {
            if (note < lo)
                lo = note;
            if (note > hi)
                hi = note;
        }
        for (n = 0; looper_part_note(i, k0 + j, n, &tick, &note); n++) {
            int px = (int)((st + tick - v0) * ST_W / span), row = hi > lo ? (hi - note) * (h - 1) / (hi - lo) : h / 2;
            if (px >= x0 && px < x1)
                gfx_fill(ST_X + px, y + row, 1, 1, pc);
        }
    }
}

/* the grid of the window and the playhead through the strips (red when stopped) */
static void tl_overlay(void)
{
    int32_t span = tl_span(), v0 = tl_v0(), head = tl_head();
    int k, x, y0 = ST_Y0, h = LP_NTRK * ST_DY;
    for (k = 1; k < 8; k++)                      /* a faint line every eighth of the window */
        gfx_fill(ST_X + k * ST_W / 8, y0, 1, h, RGB(40, 40, 44));
    {                                            /* (new) the selection: a yellow line over and under each track, the edges on the selected */
        int sx0, sx1, i;
        if (sel_cols(&sx0, &sx1))
            for (i = 0; i < LP_NTRK; i++) {
                int yt = y0 + i * ST_DY;
                gfx_fill(ST_X + sx0, yt, sx1 - sx0, 1, C_SELY);
                gfx_fill(ST_X + sx0, yt + ST_DY - 1, sx1 - sx0, 1, C_SELY);
                if (i == APP.sel) {
                    gfx_fill(ST_X + sx0, yt, 1, ST_DY, C_SELY);
                    gfx_fill(ST_X + sx1 - 1, yt, 1, ST_DY, C_SELY);
                }
            }
    }
    for (k = 0; k < looper_mark_count(); k++) {  /* (new) the markers: a line, its number at the top */
        int32_t m = looper_mark_tick(k);
        int mx = (int)((m - v0) * ST_W / span), n = k + 1, w = n >= 100 ? 11 : n >= 10 ? 7 : 3;
        if (m < v0 || m >= v0 + span)
            continue;
        gfx_fill(ST_X + mx, y0, 1, h, C_MARK);
        gfx_fill(ST_X + mx + 1, y0 + 1, w + 2, 7, C_BG);
        num35(ST_X + mx + 2, y0 + 2, n, C_MARK);
    }
    x = (int)((head - v0) * ST_W / span);
    if (head >= 0 && x >= 0 && x < ST_W)
        gfx_fill(ST_X + x, y0, 1, h, LP.xport == XP_PLAYING ? C_INK : C_REC);
}

static void strip(int i)
{
    const track_lp_t *t = &LP.t[i];
    const axis_t *a = &rl_ax[i];
    int yt = ST_Y0 + i * ST_DY, y = yt + 2, h = ST_ROWS, sel = i == APP.sel, row, b;
    uint16_t col = rgb565(part_rgb(i, t->sound)), bg = t->muted ? C_MUTE_LANE : C_LANE;
    if (gfx_band_y1() <= yt || gfx_band_y0() >= yt + ST_DY)
        return;
    if (sel) {
        gfx_fill(2, yt, SCR_W - 4, ST_DY, C_SEL);
        gfx_frame(2, yt, SCR_W - 4, ST_DY, 1, C_ACC);
    }
    gfx_fill(4, y, 4, h, looper_has_loop(t) || t->state != TS_EMPTY ? col : RGB(51, 51, 51));
    if ((LP.sc[i].cur != LP.scene || LP.sc[i].next >= 0) && track_has_clips(i)) {   /* on another scene than the
                                                  * song, or moving (a track with loops): its number */
        int moving = LP.sc[i].next >= 0, on = !moving || blink(400);
        gfx_fill(3, y, 6, h, on ? col : RGB(51, 51, 51));
        digit35(4, y + 1, (moving ? LP.sc[i].next : LP.sc[i].cur) + 1, C_BG);
    }
    if (t->state == TS_REC || t->state == TS_ARMED) {
        lane(ST_X, y, ST_W, h, t, col);         /* armed, a first take: as the lanes were */
        return;
    }
    if (!looper_has_loop(t) || !strip_pic[i].ok) {   /* empty: a dotted line (a dashed box was busy at 7 pixels) */
        for (b = 0; b < ST_W; b += 4)
            gfx_fill(ST_X + b, y + h / 2, 2, 1, RGB(52, 52, 56));
        if (TL_ON())                             /* (22 Dec) the parts that wait on it */
            strip_waiting(i, y, h, bg);
        return;
    }
    if (TL_ON()) {                               /* (new) the timeline view */
        strip_timeline(i, y, h, col, bg);
        strip_waiting(i, y, h, bg);
        return;
    }
    bar_cells(ST_X, y, ST_W, h, a, bg);
    if (a->pos >= 0 && !t->muted && !a->parked) {   /* what has played this cycle: tinted */
        uint16_t tint = gfx_mix(C_LANE, col, 44);
        int px = (int)(a->pos * (ST_W + 1) / a->len);
        for (b = 0; b < a->nb; b++) {
            int bx = b * (ST_W + 1) / a->nb, be = (b + 1) * (ST_W + 1) / a->nb - 1;
            if (bx >= px)
                break;
            gfx_fill(ST_X + bx, y, (be < px ? be : px) - bx, h, tint);
        }
    }
    for (row = 0; row < ST_ROWS; row++) {        /* the notes, run by run */
        const uint8_t *bits = strip_pic[i].bits[row];
        int x = 0;
        uint16_t nc = t->muted ? C_MUTE_NOTE : col;
        while (x < ST_W) {
            int x1;
            if (!(bits[x >> 3] & (1u << (x & 7)))) {
                x++;
                continue;
            }
            for (x1 = x + 1; x1 < ST_W && (bits[x1 >> 3] & (1u << (x1 & 7))); x1++)
                ;
            gfx_fill(ST_X + x, y + row, x1 - x, 1, nc);
            x = x1;
        }
    }
    if (a->pos >= 0)
        gfx_fill(ST_X + (int)(a->pos * (ST_W + 1) / a->len), y, 1, h,
                 a->parked ? C_REC : t->od ? (t->replace ? C_REC : C_OD) : C_INK);
}

/* ------------------------------------------------------ the start screen ---
 * (8 Dec, from the mock-ups Marius picked) The eight tracks' strips record in, one after another, while LOUPE draws in
 * above them: its O is a loop sign of two arrows (the DAW kind), each line drawn from its plain end to its arrow tip
 * and each arrowhead from its base to its tip, at an even pace over the same 1.24 s as the strips; then "by Marius
 * Tarceatu" and the version. The sign is in the theme's accent. Drawn from the time alone, taken at each frame's first
 * band so a frame's bands agree. */
#ifndef LOUPE_VERSION
#define LOUPE_VERSION "DEV"
#endif
#define SP_T0 150                /* the strips and the sign start (ms in) */
#define SP_TD 1240               /* and take this long: the last strip starts 7 x 70 ms after the first, takes 750 */
#define SP_BASE 66               /* the name's baseline */
#define SP_SLOT 44               /* the O's width */
/* the loop sign in 1/16 px from the O's left edge and its top line: the arrow whose line runs along the bottom, up
 * the left side and along the top (its tip pointing right); the other is the same turned half a turn about the
 * sign's centre (SG_CX2 / 2, SG_CY2 / 2) */
#define SG_L 56                  /* the left side's centre line (3.5 px in) */
#define SG_RR 154                /* the corners' radius */
#define SG_BOT 476               /* the bottom line (the top: 0) */
#define SG_HW 42                 /* half the line's width (5.25 px) */
#define SG_TAIL 56               /* the bottom piece, before the corner */
#define SG_ARC 242               /* a corner's length (a quarter of 2 pi x SG_RR) */
#define SG_SIDE (SG_BOT - 2 * SG_RR)
#define SG_RUN 165               /* the top piece, after the corner (to the arrowhead's base) */
#define SG_LINE (SG_TAIL + 2 * SG_ARC + SG_SIDE + SG_RUN)
#define SG_HL 230                /* the arrowhead: base to tip (9 Dec: a quarter bigger, its tip where it was), */
#define SG_HH 96                 /* half its base (6 px: past the line by 3.4 px each side) */
#define SG_CX2 704               /* twice the centre */
#define SG_CY2 476

static int sp_ms;                /* the frame's time */

static int sp_eout(int t, int t0, int len)       /* 0..256 from t0 over len ms, easing out */
{
    int x = t <= t0 ? 0 : t >= t0 + len ? 256 : (t - t0) * 256 / len, u = 256 - x;
    return 256 - u * u / 256 * u / 256;
}

static void sp_quarter(int f, int *c, int *s)    /* cos, sin (Q12) of f / 256 of a quarter turn */
{
    static const int16_t SIN[17] = {0, 401, 799, 1189, 1567, 1931, 2276, 2598, 2896, 3166, 3406, 3612, 3784, 3920,
                                    4017, 4076, 4096};
    int i = f >> 4, r = f & 15;
    if (i >= 16) {
        *s = 4096;
        *c = 0;
        return;
    }
    *s = SIN[i] + ((SIN[i + 1] - SIN[i]) * r >> 4);
    *c = SIN[16 - i] + ((SIN[15 - i] - SIN[16 - i]) * r >> 4);
}

typedef struct {
    int tail, side, run, head;   /* how much of each straight piece is drawn */
    int a1, a2;                  /* of each corner (0..SG_ARC), */
    int u1x, u1y, u2x, u2y;      /* and where its drawn part ends (a direction, Q12) */
} sp_prog_t;

static int sp_part(int d, int at, int len) { return d <= at ? 0 : d >= at + len ? len : d - at; }

static void sp_progress(sp_prog_t *p, int d)     /* d: how far along line and arrowhead (0..SG_LINE + SG_HL) */
{
    int c, s;
    p->tail = sp_part(d, 0, SG_TAIL);
    p->a1 = sp_part(d, SG_TAIL, SG_ARC);
    p->side = sp_part(d, SG_TAIL + SG_ARC, SG_SIDE);
    p->a2 = sp_part(d, SG_TAIL + SG_ARC + SG_SIDE, SG_ARC);
    p->run = sp_part(d, SG_TAIL + 2 * SG_ARC + SG_SIDE, SG_RUN);
    p->head = sp_part(d, SG_LINE, SG_HL);
    sp_quarter(p->a1 * 256 / SG_ARC, &c, &s);    /* the bottom-left corner: from straight down round to the left */
    p->u1x = -s;
    p->u1y = c;
    sp_quarter(p->a2 * 256 / SG_ARC, &c, &s);    /* the top-left corner: from the left round to straight up */
    p->u2x = -c;
    p->u2y = -s;
}

static int sp_corner(int vx, int vy, int a, int ux, int uy)   /* in a corner's drawn part (v from its centre) */
{
    int r2 = vx * vx + vy * vy;
    if (!a || r2 < (SG_RR - SG_HW) * (SG_RR - SG_HW) || r2 >= (SG_RR + SG_HW) * (SG_RR + SG_HW))
        return 0;
    return a >= SG_ARC || vx * uy - vy * ux >= 0;
}

static int sp_arrow(const sp_prog_t *p, int x, int y)   /* is (x, y) in the first arrow's drawn part */
{
    const int cx = SG_L + SG_RR, hb = SG_L + SG_RR + SG_RUN - 8;
    if (y >= SG_BOT - SG_HW && y < SG_BOT + SG_HW && x >= cx + SG_TAIL - p->tail && x < cx + SG_TAIL)
        return 1;
    if (x <= cx && y >= SG_BOT - SG_RR && sp_corner(x - cx, y - (SG_BOT - SG_RR), p->a1, p->u1x, p->u1y))
        return 1;
    if (x >= SG_L - SG_HW && x < SG_L + SG_HW && y >= SG_BOT - SG_RR - p->side && y < SG_BOT - SG_RR)
        return 1;
    if (x <= cx && y <= SG_RR && sp_corner(x - cx, y - SG_RR, p->a2, p->u2x, p->u2y))
        return 1;
    if (y >= -SG_HW && y < SG_HW && x >= cx && x < cx + p->run)
        return 1;
    if (p->head && x >= hb && x < hb + p->head) {   /* the arrowhead, base first */
        int ay = y < 0 ? -y : y;
        return ay * SG_HL <= SG_HH * (SG_HL - (x - hb));
    }
    return 0;
}

static void sp_sign(int ox, int oy, int t)       /* the loop sign: the O's left edge, its top line's row */
{
    sp_prog_t p;
    int d = t <= SP_T0 ? 0 : t >= SP_T0 + SP_TD ? SG_LINE + SG_HL : (t - SP_T0) * (SG_LINE + SG_HL) / SP_TD;
    int px, py, y0 = oy - (SG_HH >> 4) - 1, y1 = oy + ((SG_BOT + SG_HH) >> 4) + 2;   /* (the arrowheads' rows too) */
    if (!d)
        return;
    sp_progress(&p, d);
    if (y0 < gfx_band_y0())
        y0 = gfx_band_y0();
    if (y1 > gfx_band_y1())
        y1 = gfx_band_y1();
    for (py = y0; py < y1; py++)
        for (px = ox - 1; px < ox + SP_SLOT + 2; px++) {
            int n = 0, i, j;
            for (j = 0; j < 4; j++)                 /* 4 x 4 samples a pixel: smooth edges */
                for (i = 0; i < 4; i++) {
                    int x = (px - ox) * 16 + 2 + 4 * i, y = (py - oy) * 16 + 2 + 4 * j;
                    n += sp_arrow(&p, x, y) || sp_arrow(&p, SG_CX2 - x, SG_CY2 - y);
                }
            if (n)
                gfx_blend(px, py, C_ACC, n * 16);
        }
}

static void sp_strips(int t)                     /* the tracks recording in, one after another */
{
    int i, n;
    for (i = 0; i < LP_NTRK; i++) {
        int y = 100 + i * 13, p = t - SP_T0 - i * 70, ew;
        uint16_t col = rgb565(TRACK_RGB[i]);
        if (y >= gfx_band_y1() || y + 10 <= gfx_band_y0())
            continue;
        gfx_fill(10, y, 220, 10, C_LANE);
        ew = p <= 0 ? 0 : p >= 750 ? 220 : p * 220 / 750;
        for (n = 0; n < 16; n++) {               /* a made-up part, each note shown once the playhead is past it */
            int nx = 12 + n * 220 / 16, nw = (n * 7 + i * 3) % 5 + 5;
            if (nx + nw > 10 + ew)
                break;
            if ((n * 5 + i * 11) % 7 >= 2)
                gfx_fill(nx, y + 1 + (n * 3 + i * 5) % 6, nw, 3, col);
        }
        if (ew > 0 && ew < 220)
            gfx_fill(10 + ew, y, 1, 10, C_INK);
    }
}

static void splash_draw(int t)
{
    static const char *L[4] = {"L", "U", "P", "E"};
    int w = SP_SLOT + 4 * 3, x, i;
    uint16_t ink = gfx_mix(C_BG, C_INK, sp_eout(t, SP_T0, 400));
    uint16_t soft = gfx_mix(C_BG, C_SOFT, sp_eout(t, 900, 400)), dim = gfx_mix(C_BG, C_DIM, sp_eout(t, 900, 400));
    sp_strips(t);
    for (i = 0; i < 4; i++)
        w += gfx_text_w(&FONT_LOGO, L[i]);
    x = SCR_W / 2 - w / 2;
    if (gfx_band_y0() < SP_BASE + 16) {          /* (the name's rows) */
        x = gfx_text(x, SP_BASE - FONT_LOGO.ascent, &FONT_LOGO, "L", ink) + 3;
        sp_sign(x, SP_BASE - 35, t);
        x += SP_SLOT + 3;
        for (i = 1; i < 4; i++)
            x = gfx_text(x, SP_BASE - FONT_LOGO.ascent, &FONT_LOGO, L[i], ink) + 3;
    }
    gfx_text_c(SCR_W / 2, 88 - FONT_SIG.ascent, &FONT_SIG, "by Marius Tarceatu", soft);
    gfx_text_c(SCR_W / 2, 228 - FONT_S.ascent, &FONT_S, LOUPE_VERSION, dim);
}

void ui_draw(void)
{
    int i;
    uint32_t a = THEME_RGB[APP.theme % LP_NTHEMES];
    ui_acc = rgb565(a);
    ui_acc_ink = RGB(((a >> 16) & 255) * 70 / 256, ((a >> 8) & 255) * 70 / 256, (a & 255) * 70 / 256);
    ui_acc_dim = RGB(((a >> 16) & 255) * 105 / 256, ((a >> 8) & 255) * 105 / 256, (a & 255) * 105 / 256);
    gfx_fill(0, 0, SCR_W, SCR_H, C_BG);
    if (msg_title[0]) {                          /* (reads nothing else: safe before loupe_init, in a fault) */
        gfx_fill(0, 0, SCR_W, HDR_H, C_ACC);
        gfx_text(8, 0, &FONT_M, "LOUPE", C_ACC_INK);
        gfx_text_c(SCR_W / 2, 92, &FONT_L, msg_title, C_ACC);
        gfx_text_c(SCR_W / 2, 140, &FONT_M, msg_line, C_INK);
        return;
    }
    if (APP.splash) {                            /* the start screen */
        if (gfx_band_y0() == 0)
            sp_ms = APP.splash_ms;
        splash_draw(sp_ms);
        return;
    }
    if (APP.page != PG_MAIN)
        rl_ok = 0;
    switch (APP.page) {
    case PG_SOUND: sound_page(); break;
    case PG_LOOP: loop_page(); break;
    case PG_GLOBAL: if (APP.gpage == 2) global_page3(); else if (APP.gpage) global_page2(); else global_page(); break;
    case PG_SONG: song_page(); break;
    case PG_PATCH: patch_page(); break;
    case PG_SAVEAS: saveas_page(); break;
    case PG_FX: fx_page(); break;
    case PG_ARP: arp_page(); break;
    case PG_SESSION: session_page(); break;
    case PG_CPU: cpu_page(); break;
    default:
        if (gfx_band_y0() == 0 || !rl_ok)        /* a frame's first band (or the page just came up) */
            roll_frame();
        main_header();
        big_roll();
        knob_names();
        for (i = 0; i < LP_NTRK; i++)
            strip(i);
        if (TL_ON())
            tl_overlay();
        footer_bar();
        if (LP.xport == XP_COUNTIN)
            countin();
        break;
    }
    if (APP.pop_until)                            /* (any page: SHIFT + knob 1 / 2, the volumes) */
        popup();
    if (APP.toast_until)
        toast_box();
}
