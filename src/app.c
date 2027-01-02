/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the control side. Maps the SMK-37's keys, pads, knobs, faders, wheels and buttons to looper and sound
 * actions (the spec's "Controls" section), and queues what the audio side must do. */
#include "loupe_api.h"
#include "app.h"
#include "looper.h"
#include "synth.h"
#include "arp.h"
#include "remote.h"
#include "appmode.h"
#include "gfx.h"
#include "setups_data.h"                 /* (16 Dec) SETUPS[], NSETUPS: the built-in setups */

app_t APP;

const char *const TRACK_NAME[LP_NTRK] = {"DRUMS", "PERC", "BASS", "KEYS", "PAD", "LEAD", "T7", "T8"};
const uint32_t TRACK_RGB[LP_NTRK] = {0xF0997B, 0xFAC775, 0x5DCAA5, 0xED93B1, 0x85B7EB, 0xAFA9EC, 0x97C459, 0xB4B2A9};
const char *const THEME_NAME[LP_NTHEMES] = {"YELLOW", "WHITE", "TEAL", "PINK", "BLUE", "GREEN", "RED", "PURPLE"};
const uint32_t THEME_RGB[LP_NTHEMES] = {0xEF9F27, 0xE6E6E6, 0x28C8B4, 0xF06EAA, 0x5A96FA, 0x82D246, 0xEB5046, 0xA578F5};

/* ------------------------------------------------------------ tiny libc --- */
void *lp_memset(void *d, int c, uint32_t n)
{
    uint8_t *p = (uint8_t *)d;
    while (n--)
        *p++ = (uint8_t)c;
    return d;
}

void *lp_memcpy(void *d, const void *s, uint32_t n)
{
    uint8_t *p = (uint8_t *)d;
    const uint8_t *q = (const uint8_t *)s;
    while (n--)
        *p++ = *q++;
    return d;
}

#ifdef LOUPE_FREESTANDING
/* the compiler may emit these for struct copies and large initialisers */
void *memset(void *d, int c, unsigned long n) { return lp_memset(d, c, (uint32_t)n); }
void *memcpy(void *d, const void *s, unsigned long n) { return lp_memcpy(d, s, (uint32_t)n); }
void *memmove(void *d, const void *s, unsigned long n)
{
    uint8_t *p = (uint8_t *)d;
    const uint8_t *q = (const uint8_t *)s;
    if (p < q) {
        while (n--)
            *p++ = *q++;
    } else {
        p += n;
        q += n;
        while (n--)
            *--p = *--q;
    }
    return d;
}
#endif

static void scopy(char *d, const char *s, int max)
{
    int i = 0;
    while (s[i] && i < max - 1) {
        d[i] = s[i];
        i++;
    }
    d[i] = 0;
}

void fmt_mss(char *out, uint32_t sec)
{
    char d[12];
    uint32_t h = sec / 3600, m = (sec / 60) % 60, sc = sec % 60;
    int n = 0, i;
    out[0] = 0;
    if (h) {
        fmt_int(d, (int)h);
        for (i = 0; d[i]; i++)
            out[n++] = d[i];
        out[n++] = ':';
        if (m < 10)
            out[n++] = '0';
    }
    fmt_int(d, (int)m);
    for (i = 0; d[i]; i++)
        out[n++] = d[i];
    out[n++] = ':';
    if (sc < 10)
        out[n++] = '0';
    fmt_int(d, (int)sc);
    for (i = 0; d[i]; i++)
        out[n++] = d[i];
    out[n] = 0;
}

void fmt_int(char *out, int v)
{
    char tmp[12];
    int n = 0, neg = v < 0, i = 0;
    unsigned u = neg ? (unsigned)-v : (unsigned)v;
    do {
        tmp[n++] = (char)('0' + u % 10);
        u /= 10;
    } while (u);
    if (neg)
        out[i++] = '-';
    while (n)
        out[i++] = tmp[--n];
    out[i] = 0;
}

static void fmt_tenths(char *out, int v10)        /* 1234 -> "123.4" */
{
    char a[12];
    int n;
    fmt_int(a, v10 / 10);
    scopy(out, a, 12);
    n = 0;
    while (out[n])
        n++;
    out[n++] = '.';
    out[n++] = (char)('0' + (v10 % 10 + 10) % 10);
    out[n] = 0;
}

static void cat(char *d, const char *s, int max)
{
    int n = 0;
    while (d[n])
        n++;
    scopy(d + n, s, max - n);
}

/* ------------------------------------------------------- command queue --- */
enum {
    OP_NOTE, OP_PARAM, OP_BEND, OP_PRESS, OP_MOD, OP_REC, OP_PLAY, OP_STOP, OP_UNDO, OP_REDO, OP_CLEAR, OP_MUTE,
    OP_QUANT, OP_TEMPO, OP_LEVEL, OP_ENGINE, OP_PRESET, OP_MET, OP_CLOSEQ, OP_COUNTIN, OP_MODE, OP_FX, OP_CLICK,
    OP_ENDREC, OP_LENGTH, OP_CLEARAUTO, OP_SWING, OP_RT, OP_CLKSRC, OP_ARP, OP_REPEAT, OP_TRANS, OP_COPY, OP_SEEK, OP_AB, OP_SEL, OP_MARK, OP_DELSEL,
    OP_UPATCH, OP_SCENE, OP_SCENE_CANCEL, OP_TSCENE, OP_SCENE_CLEAR, OP_SCENE_COPY, OP_SONG
};
typedef struct { uint8_t op, a, b, c; } cmd_t;
#define QN 512u
static cmd_t q[QN];
static volatile uint32_t q_head, q_tail;       /* head: producer (control), tail: consumer (audio) */

/* the queue's head: published by the control side after the command is written, read by the audio side before
 * it reads the commands. The firmware runs on one core and the audio is an interrupt of it: a compiler barrier
 * keeps the order (the chip's compiler has no atomic loads: it would call a compare-and-swap that isn't there) */
#ifdef LOUPE_FIRMWARE
#define Q_PUBLISH(v, x)                                                                                              \
    do {                                                                                                             \
        __asm__ volatile("" ::: "memory");                                                                           \
        (v) = (x);                                                                                                   \
    } while (0)
static inline uint32_t q_acquire(volatile uint32_t *p)
{
    uint32_t v = *p;
    __asm__ volatile("" ::: "memory");
    return v;
}
#define Q_ACQUIRE(v) q_acquire(&(v))
#else
#define Q_PUBLISH(v, x) __atomic_store_n(&(v), (x), __ATOMIC_RELEASE)
#define Q_ACQUIRE(v) __atomic_load_n(&(v), __ATOMIC_ACQUIRE)
#endif

static void push(int op, int a, int b, int c)
{
    uint32_t h = q_head, n = (h + 1u) & (QN - 1u);
    if (n == q_tail)
        return;                                  /* full: dropped (never seen in practice: 512 a block) */
    q[h].op = (uint8_t)op;
    q[h].a = (uint8_t)a;
    q[h].b = (uint8_t)b;
    q[h].c = (uint8_t)c;
    Q_PUBLISH(q_head, n);
}

/* the octave follows the sound (5 Dec): b0 the track was a bass before its sound changed; a bass takes the keys an
 * octave down, another sound brings them back, and what OCT did on top of that stays */
static void oct_follow(int t, int b0)
{
    APP.oct[t] = (int8_t)lp_clamp(APP.oct[t] + b0 - synth_bass(t), -3, 3);
}

static void run(const cmd_t *c)
{
    int t = c->a;
    switch (c->op) {
    case OP_NOTE:
        if (!arp_note(t, c->b, c->c, c->c != 0)) {   /* the arp or note repeat plays it on the grid */
            synth_note(t, c->b, c->c, c->c != 0);
            looper_live(t, c->c ? EV_NOTEON : EV_NOTEOFF, c->b, c->c);
        }
        break;
    case OP_PARAM: {
        int old = synth_param(t, c->b);
        synth_set_param(t, c->b, c->c);
        if (synth_engine(t) == ENG_DRUMS && (c->b == SP_E0 || c->b == SP_E5)) {
            if (c->b == SP_E5)
                looper_set_swing(t, c->c);   /* swing is the track's timing: set, not recorded */
            break;                           /* nor is a kit change */
        }
        if (synth_engine(t) == ENG_EXT && c->b >= 8 && c->b < 16)
            break;                           /* an External knob's CC number: set, not recorded */
        if (c->b == FX_VEL)
            break;                           /* (17 Dec) the track's velocity: set, not recorded */
        looper_param(t, c->b, synth_param(t, c->b), old);
        break;
    }
    case OP_BEND:
        synth_bend(t, c->b | c->c << 7);
        looper_live(t, EV_BEND, c->b, c->c);
        break;
    case OP_PRESS:
        synth_press(t, c->b);
        looper_live(t, EV_PRESS, c->b, 0);
        arp_press(t, c->b);
        break;
    case OP_MOD:
        synth_mod(t, c->b);
        looper_live(t, EV_MOD, c->b, 0);
        break;
    case OP_REC: looper_rec_button(t); break;
    case OP_PLAY: looper_play(); break;
    case OP_STOP:                                /* (new) STOP again, already stopped: back to the start */
        if (LP.xport == XP_STOPPED)
            looper_rewind();
        else
            looper_stop(c->a);
        break;
    case OP_UNDO: looper_undo_any(); break;
    case OP_REDO: looper_redo_any(); break;
    case OP_CLEAR: looper_clear(t); break;
    case OP_MUTE: looper_mute(t, c->b); break;
    case OP_QUANT: looper_set_quant(t, c->b & 1, c->b >> 1, c->c); break;
    case OP_TEMPO: looper_set_tempo(c->a | c->b << 8); break;
    case OP_LEVEL: synth_set_level(t, c->b); break;
    case OP_ENGINE: {
        int b0 = synth_bass(t);
        arp_stop(t);
        synth_set_engine(t, c->b);
        if (c->b == ENG_DRUMS)
            looper_set_transpose(t, 0);          /* a drum loop's notes are its sounds */
        oct_follow(t, b0);
        break;
    }
    case OP_PRESET: {
        int b0 = synth_bass(t);
        synth_load_preset(t, c->b);
        oct_follow(t, b0);
        break;
    }
    case OP_UPATCH: {                            /* a user patch (b: its slot), from the bank as loaded */
        const upatch_t *u = &UPATCH[c->b % UP_N];
        if (u->used) {
            int b0 = synth_bass(t);
            synth_load_user(t, u->eng, u->base, u->p, c->b % UP_N);
            oct_follow(t, b0);
        }
        break;
    }
    case OP_MET: LP.met_on = c->a; break;   /* (only CHORD switches it on; recording leaves it as it is) */
    case OP_CLOSEQ: LP.close_q = c->a; break;
    case OP_AB: looper_ab_step(c->a ? -1 : 1); break;
    case OP_SEL: looper_sel_step(c->a ? -1 : 1, c->b | c->c << 8); break;       /* (new) the selection: a = shorter, seconds */
    case OP_MARK: looper_mark_step(c->a ? -1 : 1); break;                     /* (new) a marker at the playhead, or the last away */
    case OP_DELSEL:                              /* (new) what the selection holds on the track */
        if (looper_delete_sel(t))
            looper_sel_clear();
        break;                 /* (new) the A-B loop: a = clear */
    case OP_SEEK: looper_seek_s(c->a ? -(int)(c->b | c->c << 8) : (int)(c->b | c->c << 8)); break;   /* (new) the playhead, seconds */   /* (new) the playhead: a = back, b = beats */
    case OP_COUNTIN: LP.countin = c->a; break;
    case OP_MODE: LP.t[t].replace = c->b; break;
    case OP_FX: synth_set_fx(c->a, c->b); break;
    case OP_CLICK: synth_set_click_level(c->a); break;
    case OP_ENDREC: looper_end_recording(t); break;
    case OP_LENGTH: looper_set_length(t, c->b ? 1 : -1); break;
    case OP_CLEARAUTO: looper_clear_auto(t); break;
    case OP_RT: looper_clock_in(c->a, c->b); break;     /* a: the port, b: the real-time byte */
    case OP_CLKSRC: looper_set_clock(c->a); break;
    case OP_ARP: arp_set(t, c->b, c->c); break;
    case OP_REPEAT: arp_repeat(c->a, c->b); break;
    case OP_TRANS: looper_set_transpose(t, c->b - 64); break;
    case OP_SCENE: looper_scene(c->a, c->b); break;         /* a: the scene, b: 1 a copy of what plays first */
    case OP_SCENE_CANCEL: looper_scene_cancel(); break;
    case OP_TSCENE: looper_track_scene(t, c->b); break;     /* a: the track, b: the scene */
    case OP_SCENE_CLEAR: looper_scene_clear(c->a); break;
    case OP_SCENE_COPY: looper_scene_copy(c->a, c->b); break; /* a: the scene, b: the tracks (bits) */
    case OP_SONG:                                /* (17 Dec) a: 0 on / off (b), 1 the end (b: 1 stop), 2 + n step n's scene
                                                  * (b) and bars (c) */
        if (c->a == 0)
            looper_song_on(c->b);
        else if (c->a == 1)
            LP.song.end_stop = c->b;
        else
            looper_song_set(c->a - 2, c->b, c->c);
        break;
    case OP_COPY: {                          /* a: from, b: to */
        int d = c->b;
        arp_stop(d);
        synth_copy(t, d);
        looper_copy(t, d);
        ARP.s[d] = ARP.s[t];
        APP.oct[d] = APP.oct[t];
        break;
    }
    case OP_SWING:                           /* the loop page's swing; a drum track's KIT page shows it too */
        looper_set_swing(t, c->b);
        if (synth_engine(t) == ENG_DRUMS)
            synth_set_param(t, SP_E5, c->b);
        break;
    default: break;
    }
}

/* (13 Dec) an operation done: the screen drawn again. The keyboard draws it a band at a time, top to bottom, from
 * the state as each band is drawn; the knob that asked for a change marks the screen, but the change (an engine,
 * WAVE to EXTERNAL) is made here, later, often while that drawing is half done: the top stayed the old page */
static volatile uint8_t ops_ran;
static volatile uint8_t jam_touch;               /* (17 Dec) an op changed the jam (not a note, a wheel, the transport
                                                  * starting or the metronome): the last jam is kept again at rest */

void app_audio_block(void)
{
    uint32_t h = Q_ACQUIRE(q_head), t = q_tail;
    if (t != h)
        ops_ran = 1;
    while (t != h) {
        uint8_t o = q[t].op;
        if (o != OP_NOTE && o != OP_PRESS && o != OP_BEND && o != OP_MOD && o != OP_PLAY && o != OP_MET && o != OP_CLICK
            && o != OP_RT)
            jam_touch = 1;
        run(&q[t]);
        t = (t + 1u) & (QN - 1u);
    }
    q_tail = t;
    arp_block();                                 /* its steps due, heard and recorded as played */
    looper_block();
}

/* what the arp and note repeat play: as a note played on the track */
void arp_out(int trk, int note, int vel, int on)
{
    synth_note(trk, note, vel, on);
    looper_live(trk, on ? EV_NOTEON : EV_NOTEOFF, note, vel);
}

/* loading a session holds the audio: the control side asks (susp_req), the audio side answers with silence and
 * susp_ack; the control side loads, then lets go. Works the same with one thread (the emulator) or two */
static volatile uint8_t susp_req, susp_ack;
static uint8_t caps;                             /* LP_CAP_* */

void loupe_set_caps(int c)
{
    caps = (uint8_t)c;
    if ((caps & LP_CAP_NO_TRS_IN) && LP.clock_src == CLK_TRS)
        looper_set_clock(CLK_INT);
}

int app_has_trs_in(void) { return !(caps & LP_CAP_NO_TRS_IN); }

void loupe_set_load(int pct)
{
    if (APP.load != (uint8_t)lp_clamp(pct, 0, 100) && APP.page == PG_GLOBAL)
        APP.dirty = 1;
    APP.load = (uint8_t)lp_clamp(pct, 0, 100);
}

void loupe_second_core(int (*run)(void (*fn)(uint32_t), uint32_t arg), int (*wait)(void))
{
    synth_set_second_core(run, wait);
}

void loupe_scan_ticks(uint32_t ticks)
{
    synth_prof_scan(ticks);
}

static void toast(const char *s);

void loupe_set_rails(uint32_t mv, uint32_t mv_found)
{
    (void)mv_found;
    APP.vdd_mv = (uint16_t)mv;
}

void loupe_set_fault(int core, uint32_t vec, uint32_t pc, uint32_t rets)
{
    APP.fault_core = (uint8_t)core;
    APP.fault_vec = (uint8_t)vec;
    APP.fault_pc = pc;
    APP.fault_rets = rets;
    toast("CRASHED: SEE THE CPU PAGE");
}

void loupe_set_usb_audio(int khz)
{
    if (APP.usb_khz != (uint8_t)khz && APP.page == PG_GLOBAL)
        APP.dirty = 1;
    APP.usb_khz = (uint8_t)lp_clamp(khz, 0, 99);
}

void loupe_audio_rt(int port, int byte)
{
    if (!susp_req && (byte == 0xF8 || byte == 0xFA || byte == 0xFB || byte == 0xFC))
        looper_clock_in(port, byte);             /* (the audio context: the looper's own) */
}

void loupe_audio(int16_t *lr, int frames) { loupe_audio_dry(lr, 0, frames); }

void loupe_audio_dry(int16_t *lr, int16_t *dry, int frames)
{
    if (susp_req) {
        lp_memset(lr, 0, (uint32_t)frames * 4u);
        if (dry)
            lp_memset(dry, 0, (uint32_t)frames * 4u);
        susp_ack = 1;
        return;
    }
    susp_ack = 0;
    {   /* through a pointer: on the keyboard the render runs from RAM, further than a direct call reaches */
        void (*volatile render)(int16_t *, int16_t *, int) = synth_render_dry;
        render(lr, dry, frames);
    }
}

/* --------------------------------------------------------------- the UI --- */
static void toast(const char *s)
{
    scopy(APP.toast, s, sizeof APP.toast);
    APP.toast_until = APP.now + 1600u;
    APP.dirty = 1;
}

static void pop(const char *label, const char *value, int frac)
{
    scopy(APP.pop_label, label, sizeof APP.pop_label);
    scopy(APP.pop_value, value, sizeof APP.pop_value);
    APP.pop_frac = (int16_t)frac;
    APP.pop_knob = -1;
    APP.pop_until = APP.now + 1200u;
    APP.dirty = 1;
}

/* 2 ^ (x / 65536) in Q16, 0 <= x < 9.5 octaves: the octaves a shift, the rest a quadratic (within 0.2 %) */
static int32_t exp2_q16(int32_t x)
{
    int32_t f = x & 0xFFFF, m = 65536 + (((f >> 1) * (43025 + ((22511 * f) >> 16))) >> 15);
    return m << (x >> 16);
}

void param_text(int p, int id, int v, char *out)
{
    const ppage_t *pg;
    int n, k;
    for (n = 0; n < synth_npages(p); n++) {
        pg = synth_page(p, n);
        for (k = 0; k < 8; k++) {
            const pdesc_t *d = &pg->p[k];
            if (!d->label || d->id != id)
                continue;
            switch (d->fmt) {
            case PF_ENUM: scopy(out, d->names[lp_clamp(v, d->min, d->max)], 12); return;
            case PF_BIP: fmt_int(out, v - 64); return;
            case PF_SEMI: {                      /* (v - 64) x 3/16 semitone */
                int t10 = (v - 64) * 30 / 16;
                if (t10 > 0) {
                    out[0] = '+';
                    fmt_tenths(out + 1, t10);
                } else if (t10 < 0) {
                    out[0] = '-';
                    fmt_tenths(out + 1, -t10);
                } else {
                    scopy(out, "0", 12);
                }
                cat(out, "st", 12);
                return;
            }
            case PF_PAN:
                if (v == 64) {
                    scopy(out, "C", 12);
                } else {
                    scopy(out, v < 64 ? "L" : "R", 12);
                    fmt_int(out + 1, v < 64 ? 64 - v : v - 64);
                }
                return;
            case PF_PCT: fmt_int(out, v * 100 / 127); cat(out, "%", 12); return;
            case PF_TIME: {
                int ms = 1 + v * v / 4;
                if (ms < 1000) {
                    fmt_int(out, ms);
                    cat(out, "ms", 12);
                } else {
                    fmt_tenths(out, ms / 100);
                    cat(out, "s", 12);
                }
                return;
            }
            case PF_CUT: {                       /* 0..127 -> 30 Hz .. 16 kHz, the SVF's exponential map */
                int32_t hz = (30 * exp2_q16(v * 4675)) >> 16;   /* 2 ^ (v x log2(16000 / 30) / 127) */
                if (hz >= 1000) {
                    fmt_tenths(out, hz / 100);
                    cat(out, "k", 12);
                } else {
                    fmt_int(out, hz);
                    cat(out, "Hz", 12);
                }
                return;
            }
            case PF_HZ: {                        /* 0..127 -> 0.05 .. 30 Hz (the VA's LFO) */
                int32_t mhz = (((50 * exp2_q16(v * 4762)) >> 6)) >> 10;   /* 2 ^ (v x log2(600) / 127) */
                if (mhz < 1000) {                /* 0.05 .. 0.99: hundredths */
                    scopy(out, "0.", 12);
                    out[2] = (char)('0' + mhz / 100);
                    out[3] = (char)('0' + mhz / 10 % 10);
                    out[4] = 0;
                } else if (mhz < 10000) {
                    fmt_tenths(out, mhz / 100);
                } else {
                    fmt_int(out, (mhz + 500) / 1000);
                }
                cat(out, "Hz", 12);
                return;
            }
            case PF_ST:                          /* whole semitones around VA_TUNE0 */
                if (v > VA_TUNE0) {
                    out[0] = '+';
                    fmt_int(out + 1, v - VA_TUNE0);
                } else {
                    fmt_int(out, v - VA_TUNE0);
                }
                cat(out, "st", 12);
                return;
            case PF_CENT:                        /* the VA's detune curve: finer near 0 */
                fmt_int(out, v * v * 50 / 16129);
                cat(out, "ct", 12);
                return;
            default: fmt_int(out, v); return;
            }
        }
    }
    fmt_int(out, v);
}

const fxknob_t FX_PAGES[FX_NPAGES][8] = {
    {{"RVB", "REVERB SEND", 1, FX_REV}, {"DLY", "DELAY SEND", 1, FX_DLY}, {"MOD", "CHORUS / FLANGER SEND", 1, FX_MOD},
     {"PAN", "PAN", 1, FX_PAN}, {"DUCK", "SIDECHAIN DUCK", 1, FX_DUCK}, {"DRV", "DRIVE", 1, FX_DRV},
     {"CMP", "COMPRESSOR", 1, FX_CMP}, {"VEL", "VELOCITY", 1, FX_VEL}},
    {{"LCUT", "LOW CUT", 1, FX_LCUT}, {"LOW", "LOW SHELF 150 HZ", 1, FX_LOW}, {"MID", "MID", 1, FX_MID},
     {"FREQ", "MID FREQUENCY", 1, FX_FREQ}, {"HIGH", "HIGH SHELF 5 KHZ", 1, FX_HIGH}, {"HCUT", "HIGH CUT", 1, FX_HCUT},
     {0, 0, 0, 0}, {0, 0, 0, 0}},
    {{"SIZE", "REVERB SIZE", 0, FXG_SIZE}, {"TONE", "REVERB TONE", 0, FXG_TONE}, {"TIME", "DELAY TIME", 0, FXG_TIME},
     {"FDBK", "DELAY FEEDBACK", 0, FXG_FDBK}, {"COMP", "MASTER COMP", 0, FXG_COMP},
     {"SIDE", "SIDECHAIN SOURCE", 0, FXG_SCSRC}, {"PUMP", "SIDECHAIN RELEASE", 0, FXG_SCREL}, {0, 0, 0, 0}},
    {{"TYPE", "MOD EFFECT", 0, FXG_MTYPE}, {"RATE", "MOD RATE", 0, FXG_MRATE}, {"DPTH", "MOD DEPTH", 0, FXG_MDEPTH},
     {"FDBK", "MOD FEEDBACK", 0, FXG_MFDBK}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}},
};
const char *const FX_PAGE_NAME[FX_NPAGES] = {"TRACK", "EQ", "SHARED", "MOD"};

/* a frequency as the screen shows it: 450 / 1.2k (big: 450 HZ / 1.2 KHZ) */
static void hz_text(char *out, int32_t hz, int big)
{
    char n[8];
    if (hz < 1000) {
        fmt_int(out, (int)hz);
        cat(out, big ? " HZ" : "", 16);
    } else {
        fmt_int(out, (int)(hz / 1000));
        if (hz < 10000) {
            cat(out, ".", 16);
            fmt_int(n, (int)(hz / 100 % 10));
            cat(out, n, 16);
        }
        cat(out, big ? " KHZ" : "k", 16);
    }
}

int fx_knob_value(int t, const fxknob_t *d)
{
    return d->track ? synth_param(t, d->id) : synth_fx(d->id);
}

void fx_text(int k, int v, char *out, int big)
{
    out[0] = 0;
    if ((k == -4 || k == -11 || k == -12) && v == 0) {   /* the duck, the drive, the comp: OFF, or how much */
        scopy(out, "OFF", 16);
    } else if (k == -1 - (FX_VEL - FX_REV)) {   /* (17 Dec) the track's velocity: how much, or all at 100 */
        if (!v) {
            scopy(out, big ? "ALL AT 100" : "FIX", 16);
        } else {
            fmt_int(out, (v * 100 + 63) / 127);
            cat(out, "%", 16);
        }
    } else if (k == -5 || k == -6 || k == -8) {  /* a shelf, the bell: +-12 dB */
        int d10 = (v - 64) * 120 / 63;
        char n[8];
        if (!d10) {
            scopy(out, big ? "FLAT" : "0", 16);
        } else {
            scopy(out, d10 > 0 ? "+" : "-", 16);
            d10 = d10 < 0 ? -d10 : d10;
            fmt_int(n, d10 / 10);
            cat(out, n, 16);
            cat(out, ".", 16);
            fmt_int(n, d10 % 10);
            cat(out, n, 16);
            cat(out, big ? " DB" : "", 16);
        }
    } else if (k == -7) {                        /* the bell's frequency: 150 Hz x 2^(v x 11 / 256) */
        hz_text(out, (150 * exp2_q16(v * 2816)) >> 16, big);
    } else if (k == -9) {                        /* the low cut: off, or 20 Hz x 2^(v x 11 / 256) */
        if (!v)
            scopy(out, "OFF", 16);
        else
            hz_text(out, (20 * exp2_q16(v * 2816)) >> 16, big);
    } else if (k == -10) {                       /* the high cut: 500 Hz x 2^(v x 10 / 256), or off */
        if (v >= 127)
            scopy(out, "OFF", 16);
        else
            hz_text(out, (500 * exp2_q16(v * 2560)) >> 16, big);
    } else if (k == FXG_SCSRC) {                 /* the sidechain's source: the kick, or a track */
        if (!v) {
            scopy(out, "KICK", 16);
        } else {
            char n[4];
            scopy(out, big ? TRACK_NAME[(v - 1) & 7] : "T", 16);
            if (!big) {
                fmt_int(n, v);
                cat(out, n, 16);
            }
        }
    } else if (k == FXG_MTYPE) {
        scopy(out, v ? "FLANGER" : "CHORUS", 16);
        if (!big)
            out[v ? 5 : 6] = 0;                  /* (FLANG / CHORU: the column's 5) */
    } else if (k == FXG_MRATE) {                 /* 0.05 Hz + v^2 x 7.95 / 127^2 */
        int32_t h100 = 5 + v * v * 795 / 16129;
        char n[8];
        fmt_int(out, (int)(h100 / 100));
        cat(out, ".", 16);
        fmt_int(n, (int)(h100 % 100 / 10));
        cat(out, n, 16);
        if (h100 < 100) {
            fmt_int(n, (int)(h100 % 10));
            cat(out, n, 16);
        }
        cat(out, big ? " HZ" : "", 16);
    } else if (k == FXG_SCREL) {                 /* its release: 30 ms x 2^(v / 25.6) */
        fmt_int(out, (int)((30 * exp2_q16(v * 2560)) >> 16));
        cat(out, big ? " ms RELEASE" : "ms", 16);
    } else if (k == -3) {                               /* the pan: L 50 / C / R 50 (big: 50% LEFT / CENTRE / 50% RIGHT) */
        int d = v < 64 ? (64 - v) * 100 / 64 : (v - 64) * 100 / 63;
        if (v == 64) {
            scopy(out, big ? "CENTRE" : "C", 16);
        } else if (big) {
            fmt_int(out, d);
            cat(out, v < 64 ? "% LEFT" : "% RIGHT", 16);
        } else {
            char n[8];
            scopy(out, v < 64 ? "L" : "R", 16);
            fmt_int(n, d);
            cat(out, n, 16);
        }
    } else if (k == FXG_SIZE) {                         /* the reverb's RT60: 0.5 s x 2^(SIZE / 30) */
        int32_t t10 = (int32_t)(((int64_t)exp2_q16(v * 65536 / 30) * 5 + 32768) >> 16);
        fmt_tenths(out, t10);
        cat(out, big ? " s DECAY" : "s", 16);
    } else if (k == FXG_TIME) {
        scopy(out, FX_TIME_NAME[v % FX_NTIMES], 16);
    } else if (k == FXG_COMP && v == 0) {
        scopy(out, "OFF", 16);
    } else if (k == FXG_TONE && big) {
        fmt_int(out, v * 100 / 127);
        cat(out, v < 50 ? "% DARK" : v > 90 ? "% BRIGHT" : "%", 16);
    } else {
        fmt_int(out, v * 100 / 127);
        cat(out, "%", 16);
    }
}

static const pdesc_t *knob_param(int k)
{
    const ppage_t *pg = synth_page(APP.sel, APP.page == PG_SOUND ? APP.sound_page : 0);
    const pdesc_t *d = &pg->p[k & 7];
    return d->label ? d : 0;
}

static void select_track(int t)
{
    t = lp_clamp(t, 0, LP_NTRK - 1);
    if (t != APP.sel) {                          /* the spec: switching tracks closes the current recording */
        const track_lp_t *cur = &LP.t[APP.sel];
        if (cur->state == TS_ARMED || cur->state == TS_REC || (cur->state == TS_PLAY && cur->od))
            push(OP_ENDREC, APP.sel, 0, 0);
    }
    if (t != APP.sel)
        APP.sel_at = APP.now | 1u;
    APP.sel = (uint8_t)t;
    if (APP.sound_page >= synth_npages(APP.sel))
        APP.sound_page = 0;
    APP.dirty = 1;
}

static void set_quant(int t, int on, int grid, int str)
{
    push(OP_QUANT, t, (on ? 1 : 0) | grid << 1, str);
}

static void session_pad(int s);
static void copy_pad(int d);

/* ---------------------------------------------------------------- init --- */
void loupe_init(void)
{
    lp_memset(&APP, 0, sizeof APP);
    q_head = q_tail = 0;
    looper_init();
    synth_init();
    arp_init();
    APP.met_level = 90;
    APP.vel_keys = APP.vel_pads = VC_NORMAL;     /* (17 Dec; the device settings below may change them) */
    APP.vel_fixed = 100;
    APP.pedal_on = 1;
    APP.scale = SC_OFF;
    APP.pop_frac = -1;
    APP.copy_pending = -1;
    {                                            /* the device's settings (theme, clock, master volume) */
        settings_t st;
        if (settings_load(&st)) {
            APP.theme = (uint8_t)(st.theme % LP_NTHEMES);
            looper_set_clock(st.clock_src == CLK_TRS && (caps & LP_CAP_NO_TRS_IN) ? CLK_INT : st.clock_src);
            if (st.master <= 127)
                synth_set_fx(FXG_MASTER, st.master);
            APP.usb_click = st.usb_click;
            synth_set_usb_click(st.usb_click);
            APP.vel_keys = st.vel_keys;
            APP.vel_pads = st.vel_pads;
            APP.vel_fixed = st.vel_fixed;
            APP.pedal_on = st.pedal_on;
        }
    }
    upatch_load();                               /* the user patch bank (none yet: all empty) */
    session_info(LP_AUTO_SLOT, &APP.auto_info);  /* (17 Dec) the last jam kept, if any (told of after the start screen) */
    APP.auto_told = !APP.auto_info.used || !APP.auto_info.loops;
    {
        int t;
        for (t = 0; t < LP_NTRK; t++)            /* the BASS track's bass (or a bass anywhere) an octave down */
            APP.oct[t] = (int8_t)-synth_bass(t);
    }
    APP.dirty = 1;
    APP.sel = 0;
    APP.sess_pending = APP.load_slot = APP.cur_slot = APP.load_setup = -1;
    APP.hold_trk = -1;
    susp_req = susp_ack = 0;
}

/* -------------------------------------------------------------- inputs --- */
static uint8_t key_track[128];
static uint8_t ext_held[128];        /* outside note -> the note it played + 1 (a track change between on and off) */

/* the keys over a kit (5 Dec: every one of the 16 sounds on the keys). Two layouts, octave about (the lowest A, the
 * next B, then A again; OCT moves them), each a sound per key of the octave, C first:
 * a kit (the sounds' roles, drums.inc): A as it was: C kick, C# rim, D snare, D# clap, E snare 2, F low tom, F# closed
 *   hat, G mid tom, G# shaker, A high tom, A# open hat, B crash; B the same but for General MIDI's places of the other
 *   four: C kick 2, D# clave, E conga, G# cowbell;
 * PERC: A General MIDI's hand percussion octave: C bongo hi, C# bongo lo, D conga hi, D# clap, E conga lo, F timbal hi,
 *   F# timbal lo, G agogo hi, G# agogo lo, A shaker, A# tambourine, B cowbell; B with D# clave, E woodblock, G splash,
 *   A triangle */
/* (9 Dec, Marius) the drum layout: the toms as General MIDI has them, F a floor tom, G A B the low, mid and high
 * toms (both octaves); the crash on the second octave's C#, by kick 2. PERC's first octave: the shaker's two strokes
 * on F# (forward, hard) and G# (back, soft), the low timbal on A */
enum { PK_SHAKE_HARD = 16, PK_SHAKE_SOFT, PK_SHAKER = 9 };   /* (PERC's shaker: slot 9; velocity 75 and up forward) */
static const uint8_t DRUM_KEYS[2][12] = {{0, 8, 1, 2, 14, 15, 3, 5, 11, 6, 4, 7}, {13, 12, 1, 10, 14, 15, 3, 5, 9, 6, 4, 7}};
static const uint8_t PERC_KEYS[2][12] = {{3, 2, 1, 15, 0, 5, PK_SHAKE_HARD, 14, PK_SHAKE_SOFT, 4, 10, 6},
                                         {3, 2, 1, 7, 8, 5, 4, 12, 13, 11, 10, 6}};

static int drum_key(int t, int pc, int layout)
{
    int k = (synth_kit_hand(t) ? PERC_KEYS : DRUM_KEYS)[layout & 1][pc % 12];
    return 36 + (k >= PK_SHAKE_HARD ? PK_SHAKER : k);
}

static int drum_vel(int t, int pc, int layout, int vel)   /* a shaker stroke's key: that stroke at any velocity */
{
    int k = synth_kit_hand(t) ? PERC_KEYS[layout & 1][pc % 12] : 0;
    return k == PK_SHAKE_HARD ? (vel < 75 ? 75 : vel) : k == PK_SHAKE_SOFT ? (vel > 74 ? 74 : vel) : vel;
}

/* (17 Dec) the velocity curves of the keys and the pads (GLOBE page 2): NORMAL as played, SOFT louder for a lighter
 * touch, HARD the reverse (half of a square law: the middle 64 plays 48, or 80), FIXED always the same */
static int vel_curve(int curve, int v)
{
    int r;
    v = lp_clamp(v, 1, 127);
    switch (curve) {
    case VC_SOFT:
        r = 127 - v;
        return lp_clamp(127 - (r * r / 127 + r) / 2, 1, 127);
    case VC_HARD:
        return lp_clamp((v * v / 127 + v) / 2, 1, 127);
    case VC_FIXED:
        return lp_clamp(APP.vel_fixed, 1, 127);
    default:
        return v;
    }
}

/* (17 Dec) the scale the keys keep to (GLOBE page 2; the song's): a note outside it plays the nearest one inside
 * (half way between two: the lower). Bit i: i semitones above the root */
static const uint16_t SCALE_MASK[SC_COUNT] = {0xFFF, 0xAB5, 0x5AD, 0x6AD, 0x6B5, 0x9AD, 0x295, 0x4A9, 0x4E9};
static int scale_note(int t, int n)
{
    int d;
    uint32_t m;
    if (APP.scale == SC_OFF || APP.scale >= SC_COUNT || synth_engine(t) == ENG_DRUMS)
        return n;
    m = SCALE_MASK[APP.scale];
    for (d = 0; d < 7; d++) {                    /* the nearest, the lower first */
        if (m >> ((n - d - APP.sroot + 120) % 12) & 1u)
            return lp_clamp(n - d, 0, 127);
        if (m >> ((n + d - APP.sroot + 120) % 12) & 1u)
            return lp_clamp(n + d, 0, 127);
    }
    return n;
}

static int key_vel(int index, int vel)
{
    vel = vel_curve(APP.vel_keys, vel);
    return synth_engine(APP.sel) == ENG_DRUMS ? drum_vel(APP.sel, index % 12, index / 12 + APP.oct[APP.sel], vel) : vel;
}

static int key_note(int index)
{
    if (synth_engine(APP.sel) == ENG_DRUMS)
        return drum_key(APP.sel, index % 12, index / 12 + APP.oct[APP.sel]);
    return scale_note(APP.sel, lp_clamp(LP_KEY_LOW + APP.oct[APP.sel] * 12 + index, 0, 127));
}

/* (17 Dec) a note the sustain pedal holds: its key let go while the pedal was down; its track + 1 (0 none). It ends
 * when the pedal comes up, or before the same note sounds again. A loop records the note as long as the pedal held it */
static uint8_t sus_note[128];

static void play_note(int note, int vel, int down)
{
    if (down && sus_note[note]) {                /* held by the pedal: ended, then struck again */
        push(OP_NOTE, sus_note[note] - 1, note, 0);
        sus_note[note] = 0;
    }
    if (!down && APP.pedal && synth_engine(key_track[note]) != ENG_DRUMS) {
        sus_note[note] = (uint8_t)(key_track[note] + 1);
        return;
    }
    if (down) {
        key_track[note] = APP.sel;
        push(OP_NOTE, APP.sel, note, lp_clamp(vel, 1, 127));
        if (synth_engine(APP.sel) == ENG_DRUMS) {
            synth_set_edit_slot(APP.sel, (note - 36) & 15);   /* the SOUND page follows the drum played */
            APP.dirty = 1;
        }
    } else {
        push(OP_NOTE, key_track[note], note, 0);
    }
}

static uint8_t pedal_relearn;

int loupe_pedal_relearn(void)
{
    int r = pedal_relearn;
    pedal_relearn = 0;
    return r;
}

/* (17 Dec) the sustain pedal (the keyboard's jack, or CC 64 from MIDI in) */
void loupe_pedal(int down)
{
    int n;
    down = down && APP.pedal_on;
    if (down == APP.pedal)
        return;
    APP.pedal = (uint8_t)down;
    if (!down)
        for (n = 0; n < 128; n++)
            if (sus_note[n]) {
                push(OP_NOTE, sus_note[n] - 1, n, 0);
                sus_note[n] = 0;
            }
    if (APP.page == PG_GLOBAL)
        APP.dirty = 1;
}

void loupe_splash(void)
{
    APP.splash = 1;
    APP.splash_t0 = 0;
    APP.splash_ms = 0;
    APP.splash_eat = 0;
    APP.dirty = 1;
}

/* an input while the start screen is on ends it and is dropped, and so is that press's release */
enum { SPL_KEY = 1, SPL_PAD, SPL_BTN };
static int splash_input(int kind, int i, int down)
{
    if (APP.splash) {
        if (down) {
            APP.splash = 0;
            APP.splash_eat = (uint8_t)kind;
            APP.splash_eat_i = (uint8_t)i;
            APP.dirty = 1;
        }
        return 1;
    }
    if (APP.splash_eat == kind && APP.splash_eat_i == i) {
        if (!down)
            APP.splash_eat = 0;
        return 1;
    }
    return 0;
}

void loupe_key(int index, int vel, int down)
{
    static uint8_t app_held[LP_NKEYS];           /* the note sent to the app (+1) */
    static uint8_t held[LP_NKEYS];               /* the note each key pressed (+1), so its release ends that note even
                                                  * when OCT, the kit or the track moved while it was held */
    if (index < 0 || index >= LP_NKEYS || splash_input(SPL_KEY, index, down))
        return;
    APP.input_at = APP.now;                      /* (17 Dec: the last jam waits for a rest) */
    if (down) {
        int n = key_note(index);
        held[index] = (uint8_t)(n + 1);
        play_note(n, key_vel(index, vel), 1);
        /* APP mode: the app gets every key too (an EXTERNAL track already sends it) */
        if (appmode_on && synth_engine(APP.sel) != ENG_EXT) {
            int k = lp_clamp(LP_KEY_LOW + APP.oct[APP.sel] * 12 + index, 0, 127);    /* key by key, no kit / scale */
            app_held[index] = (uint8_t)(k + 1);
            midi_send(0x90, k, lp_clamp(vel, 1, 127));
        }
    } else {
        play_note(held[index] ? held[index] - 1 : key_note(index), vel, 0);
        if (app_held[index]) {                   /* (also after APP mode was left: nothing stuck) */
            midi_send(0x80, (app_held[index] - 1) & 127, 0);
            app_held[index] = 0;
        }
        held[index] = 0;
    }
}

/* a top pad: the track selected, or (selected) its record button */
static void track_tap(int i)
{
    if (i != APP.sel)
        select_track(i);
    else if (APP.sel_at && APP.now - (APP.sel_at & ~1u) < 60u)    /* (| 1 only marks it set: the same ms counts) */
        ;                                        /* a second hit within 60 ms of selecting: a bounce (5 Dec: 300 ms;
                                                  * 12 Dec: a quick double tap, select and record, must record) */
    else
        push(OP_REC, i, 0, 0);
}

/* ---------------------------------------------------------------- scenes --- */
static void scene_msg(const char *a, int n, const char *b)
{
    char m[40], d[8];
    m[0] = 0;
    cat(m, a, (int)sizeof m);
    fmt_int(d, n);
    cat(m, d, (int)sizeof m);
    cat(m, b, (int)sizeof m);
    toast(m);
}

/* a scene pad tapped: the scene launched (at the phrase's end); SHIFT: an empty one as a copy of what plays; the one
 * waiting tapped again: not */
static void scene_tap(int s)
{
    int sh = APP.shift, stopped = LP.xport == XP_STOPPED;
    if (sh) {
        APP.shift_used = 1;
        if (!APP.shift_held)
            APP.shift = 0;
        if (looper_scene_used(s)) {
            scene_msg("SCENE ", s + 1, " ISN'T EMPTY");
            return;
        }
        push(OP_SCENE, s, 1, 0);
        scene_msg("SCENE ", s + 1, stopped ? ": A COPY" : ": A COPY, PHRASE END");
        return;
    }
    if (LP.song.on) {                            /* (17 Dec) a scene of your own: the song stops leading */
        push(OP_SONG, 0, 0, 0);
        push(OP_SCENE, s, 0, 0);
        scene_msg("SONG OFF: SCENE ", s + 1, stopped ? "" : " AT PHRASE END");
        return;
    }
    if (LP.scene_next == s) {
        push(OP_SCENE_CANCEL, 0, 0, 0);
        scene_msg("SCENE ", s + 1, ": CANCELLED");
        return;
    }
    push(OP_SCENE, s, 0, 0);
    if (!looper_scene_used(s))
        scene_msg("SCENE ", s + 1, stopped ? " (EMPTY)" : " (EMPTY) AT PHRASE END");
    else
        scene_msg("SCENE ", s + 1, stopped ? "" : " AT THE PHRASE END");
}

/* the held tracks' names for a message: "DRUMS", "DRUMS + BASS", "3 TRACKS" */
static void held_names(char *m, int size, uint8_t mask)
{
    int t, n = 0;
    for (t = 0; t < LP_NTRK; t++)
        n += mask >> t & 1;
    m[0] = 0;
    if (n > 2) {
        fmt_int(m, n);
        cat(m, " TRACKS", size);
        return;
    }
    for (t = 0; t < LP_NTRK; t++)
        if (mask >> t & 1) {
            if (m[0])
                cat(m, " + ", size);
            cat(m, TRACK_NAME[t], size);
        }
}

/* a scene pad with track pads held: those tracks alone to that scene (next bar); SHIFT: their loops copied there
 * (each where it has none; nothing moves, so a scene can start with just the drums) */
static void scene_held(int s)
{
    uint8_t m = APP.hold_mask;
    int t, n = 0;
    char b[40];
    APP.hold_used |= m;
    held_names(b, (int)sizeof b, m);
    if (APP.shift) {
        APP.shift_used = 1;
        if (!APP.shift_held)
            APP.shift = 0;
        push(OP_SCENE_COPY, s, m, 0);
        cat(b, " COPIED TO SCENE ", (int)sizeof b);
        scene_msg(b, s + 1, "");
        return;
    }
    for (t = 0; t < LP_NTRK; t++)
        if (m >> t & 1) {
            push(OP_TSCENE, t, s, 0);
            n++;
            if (n == 1 && t != APP.sel)
                select_track(t);                 /* (the first: the keys play it, its pad records) */
        }
    if (n == 1 && LP.sc[APP.sel].cur == s) {
        cat(b, " STAYS ON SCENE ", (int)sizeof b);
        scene_msg(b, s + 1, "");
    } else {
        cat(b, " TO SCENE ", (int)sizeof b);
        scene_msg(b, s + 1, LP.xport == XP_STOPPED ? "" : ", NEXT BAR");
    }
}

/* SCENES pads: the top row the tracks (a tap on release: select / record; held, a scene pad moves those tracks
 * alone, SHIFT + a scene pad copies their loops there), the bottom row the 8 scenes (a tap launches; held 2 s,
 * cleared) */
static void scene_pad(int i, int down)
{
    if (i < 8) {
        uint8_t bit = (uint8_t)(1u << i);
        if (down) {
            APP.hold_mask |= bit;
            APP.hold_used &= (uint8_t)~bit;
            APP.hold_trk = (int8_t)i;
        } else if (APP.hold_mask & bit) {
            int t;
            APP.hold_mask &= (uint8_t)~bit;
            if (!(APP.hold_used & bit))
                track_tap(i);
            APP.hold_used &= (uint8_t)~bit;
            if (APP.hold_trk == i) {
                APP.hold_trk = -1;
                for (t = 0; t < LP_NTRK; t++)
                    if (APP.hold_mask >> t & 1)
                        APP.hold_trk = (int8_t)t;
            }
        }
        return;
    }
    if (down && APP.hold_mask) {                 /* tracks held: they alone */
        scene_held(i - 8);
        return;
    }
    /* (9 Dec) a scene launches on the press, and holding it does nothing more: Marius held scene 1 down while
     * waiting for the phrase end, and a plain 2 s hold cleared it. Clearing is SHIFT + a scene with loops, held 1 s */
    if (down) {
        int s = i - 8;
        APP.pad_down[i] = 0;
        if (APP.shift && looper_scene_used(s)) {
            APP.shift_used = 1;
            if (!APP.shift_held)
                APP.shift = 0;
            APP.pad_down[i] = APP.now | 1u;
            APP.pad_long[i] = 0;
            scene_msg("KEEP HOLDING: CLEARS SCENE ", s + 1, "");
            return;
        }
        scene_tap(s);
    } else if (APP.pad_down[i]) {
        if (!APP.pad_long[i])
            scene_msg("SCENE ", i - 7, " KEPT");
        APP.pad_down[i] = 0;
    }
}

/* a bottom pad (12 Dec): a double tap mutes or unmutes its track (one tap did, and tracks went quiet by
 * themselves); SHIFT + it clears the track (was a 0.7 s hold). The second tap 60 ms to 0.4 s after the first: a
 * bounce is quicker, and the pads already wait ~24 ms after a release */
static void mute_pad(int i)
{
    static uint32_t first[LP_NTRK];
    uint32_t dt = APP.now - first[i];
    char m[32];
    if (APP.shift) {
        APP.shift_used = 1;
        if (!APP.shift_held)
            APP.shift = 0;
        first[i] = 0;
        m[0] = 0;
        cat(m, TRACK_NAME[i], (int)sizeof m);
        if (looper_sel_get(0, 0)) {              /* (new) a selection: only what it holds on this track goes */
            push(OP_DELSEL, i, 0, 0);
            cat(m, ": SELECTION DELETED", (int)sizeof m);
        } else {
            push(OP_CLEAR, i, 0, 0);
            cat(m, " CLEARED", (int)sizeof m);
        }
        toast(m);
        return;
    }
    if (first[i] && dt >= 60u && dt <= 400u) {
        first[i] = 0;
        push(OP_MUTE, i, !LP.t[i].muted, 0);
        return;
    }
    if (!first[i] || dt >= 60u)                  /* (a bounce keeps the first tap's time) */
        first[i] = APP.now | 1u;
}

static const char *const sec_names[224] = {
    "B1 LOW PASS",
    "B1 HIGH PASS",
    "B1 CRUSH",
    "B1 DRIVE",
    "B1 ECHO",
    "B1 REVERB",
    "B1 STUTTER",
    "B1 REVERSE",
    "B1 TAPE STOP",
    "B1 PITCH DOWN",
    "B1 PITCH UP",
    "B1 TREMOLO",
    "B1 GATE CHOP",
    "B1 FLANGER",
    "B1 VINYL",
    "B1 PUMP",
    "B2 BIT-CRUSHER",
    "B2 PITCH-SHIFT",
    "B2 COMB FILTER",
    "B2 RING MOD",
    "B2 REVERB",
    "B2 STUTTER",
    "B2 GATE",
    "B2 RES HP/LP",
    "B2 CUTTER",
    "B2 REVERSE",
    "B2 DUB DELAY",
    "B2 TEMPO DELAY",
    "B2 TALKBOX",
    "B2 VIB/FLANGER",
    "B2 DIRTY DIST",
    "B2 COMPRESSOR",
    "B3 ROBOT",
    "B3 ALIEN",
    "B3 DEMON",
    "B3 CHIPMUNK",
    "B3 MONSTER",
    "B3 GHOST",
    "B3 MEGAPHONE",
    "B3 RADIO",
    "B3 TELEPHONE",
    "B3 UNDERWATER",
    "B3 WALKIE",
    "B3 CYBORG",
    "B3 AIR",
    "B3 ANGEL",
    "B3 GIANT",
    "B3 TINY",
    "B4 JET",
    "B4 PHASER",
    "B4 FLANGER 2",
    "B4 CHORUS",
    "B4 DETUNE",
    "B4 VIBRATO",
    "B4 WOBBLE",
    "B4 AUTO WAH",
    "B4 SWIRL",
    "B4 LESLIE",
    "B4 AUTO PAN",
    "B4 FAST TREM",
    "B4 HELICOPTER",
    "B4 SEASICK",
    "B4 SPIN",
    "B4 WARBLE",
    "B5 CHOP 1-8",
    "B5 CHOP 1-16",
    "B5 CHOP 1-32",
    "B5 TRIPLET",
    "B5 ROLL",
    "B5 FAST ROLL",
    "B5 BUILD ROLL",
    "B5 GLITCH",
    "B5 SCRATCH",
    "B5 WAG SCRATCH",
    "B5 BABY SCRATCH",
    "B5 REWIND",
    "B5 SLOW MO",
    "B5 HALF TIME",
    "B5 TRANCE",
    "B5 GRAINS",
    "B6 RISER",
    "B6 FALLER",
    "B6 LASER",
    "B6 SIREN",
    "B6 IMPACT",
    "B6 BRAKE",
    "B6 SPIN UP",
    "B6 ZAP",
    "B6 DIVE",
    "B6 SWEEP UP",
    "B6 SWEEP DOWN",
    "B6 BOOM",
    "B6 SWELL",
    "B6 FADE OUT",
    "B6 BOMB DROP",
    "B6 WARP",
    "B7 FILTER",
    "B7 THIN",
    "B7 FAT",
    "B7 BRIGHT",
    "B7 DARK",
    "B7 BAND",
    "B7 NOTCH",
    "B7 ACID",
    "B7 METAL",
    "B7 SHINE",
    "B7 BELL",
    "B7 WOOD",
    "B7 TUBE",
    "B7 HOLLOW",
    "B7 NASAL",
    "B7 SUB BOOST",
    "B8 DUB",
    "B8 ROOM",
    "B8 HALL",
    "B8 CAVE",
    "B8 SHIMMER",
    "B8 SLAPBACK",
    "B8 PING PONG",
    "B8 SPACE ECHO",
    "B8 REV VERB",
    "B8 WASH",
    "B8 TANK",
    "B8 PLATE",
    "B8 SPRING",
    "B8 GATE VERB",
    "B8 DRONE",
    "B8 INFINITE",
    "B9 SAW",
    "B9 SQUARE",
    "B9 TRIANGLE",
    "B9 SINE",
    "B9 PULSE",
    "B9 BASS SYNTH",
    "B9 LEAD",
    "B9 SUB OCT",
    "B9 OCT UP",
    "B9 FIFTH",
    "B9 CHORD",
    "B9 MINOR CHORD",
    "B9 STAB",
    "B9 SYNC LEAD",
    "B9 FM BELL",
    "B9 8BIT SYNTH",
    "B10 VINYL 2",
    "B10 CASSETTE",
    "B10 OLD TV",
    "B10 AM RADIO",
    "B10 8 BIT",
    "B10 4 BIT",
    "B10 DOWNSAMPLE",
    "B10 FUZZ",
    "B10 FOLD",
    "B10 CLIP",
    "B10 NOISE",
    "B10 CRACKLE",
    "B10 DROPOUT",
    "B10 WOW",
    "B10 BROKEN",
    "B10 DUST",
    "B11 DIVE BOMB",
    "B11 SOAR",
    "B11 RINGER",
    "B11 NO BASS",
    "B11 NO TREBLE",
    "B11 QUAKE",
    "B11 WIND",
    "B11 HEART GATE",
    "B11 HALFTIME",
    "B11 HALF 2X",
    "B11 GROSS REPEAT",
    "B11 GROSS BACK",
    "B11 GROSS TAPE",
    "B11 GROSS SHUFFLE",
    "B11 GROSS GATE",
    "B11 GROSS DOUBLE",
    "B12 BUILD UP",
    "B12 PRE DROP",
    "B12 DROP HIT",
    "B12 VERSE IN",
    "B12 CHORUS LIFT",
    "B12 BREAKDOWN",
    "B12 TAPE OUT",
    "B12 SPIN BACK",
    "B12 ECHO OUT",
    "B12 WASH OUT",
    "B12 REV SWELL",
    "B12 FILTER OUT",
    "B12 ROLL RISE",
    "B12 SILENCE CUT",
    "B12 DJ BRAKE",
    "B12 OUTRO FADE",
    "B13 SILK HALL",
    "B13 CATHEDRAL",
    "B13 BLOOM",
    "B13 SHIMMER PRO",
    "B13 REVERSE BLOOM",
    "B13 FROZEN SKY",
    "B13 SPECTRAL BLUR",
    "B13 CLOUDS",
    "B13 OCTAVE CLOUD",
    "B13 WIDE CHORUS",
    "B13 SUPER WIDE",
    "B13 ORBIT 8D",
    "B13 TAPE WARMTH",
    "B13 TUBE GLUE",
    "B13 AIR SILK",
    "B13 LUSH DELAY",
    "B14 HARMONIZER",
    "B14 CHOIR",
    "B14 FORMANT UP",
    "B14 FORMANT DOWN",
    "B14 SPECTRAL HOLD",
    "B14 SPECTRAL BOT",
    "B14 WHISPER",
    "B14 GRAIN SCATTER",
    "B14 REVERSE GRAINS",
    "B14 PITCH RAIN",
    "B14 STRING MACHINE",
    "B14 RESONATOR",
    "B14 PLUCK STRING",
    "B14 DREAM LOFI",
    "B14 PRO PUMP",
    "B14 VOCAL CHOPS",
};
static uint8_t sec_seq;                          /* the app: pads are sequences now */
static uint8_t sec_state[16];                    /* pads: 0 own, 1 recording, 2 saved, 3 playing */
static int sec_held = -1;                        /* the pad under the finger */
static uint8_t sec_col[14][16];                     /* SAMPLER pads: 0 black, 1..8 dark colours */

void loupe_pad(int i, int vel, int down)
{
    if (i < 0 || i >= LP_NPADS || splash_input(SPL_PAD, i, down))
        return;
    APP.input_at = APP.now;
    if (appmode_sec) {                           /* SAMPLER section: the pads are the app's 16 effects */
        midi_send(0xBF, 60 + i, down ? 127 : 0);
        if (down)
            sec_held = i;
        else if (sec_held == i)
            sec_held = -1;
        if (down) {                              /* three quick hits: a new dark colour */
            static uint32_t hit_at[16];
            static uint8_t hits[16];
            hits[i] = APP.now - hit_at[i] < 400u ? (uint8_t)(hits[i] + 1) : 1;
            hit_at[i] = APP.now;
            if (hits[i] == 3) {                  /* 3: a random dark colour, this bank only */
                uint8_t *c = &sec_col[appmode_bank][i];
                *c = (uint8_t)(1 + (*c + APP.now % 7u + (*c ? 0 : 1)) % 8u);
                midi_send(0xBF, 96 + i, *c);
            } else if (hits[i] >= 4) {           /* 4: no colour again */
                hits[i] = 0;
                sec_col[appmode_bank][i] = 0;
                midi_send(0xBF, 96 + i, 0);
            }
        }
        return;
    }
    if (APP.page == PG_SONG && i >= 8) {         /* (17 Dec) the SONG page: a bottom pad writes its scene as the step
                                                  * in hand (its bars as the step before's), and the next step comes */
        if (down) {
            int st = APP.song_cur, bars = st ? LP.song.bars[st - 1] : LP.song.bars[0];
            push(OP_SONG, 2 + st, i - 8, bars);
            {
                char m[24], n[4];
                scopy(m, "STEP ", sizeof m);
                fmt_int(n, st + 1);
                cat(m, n, (int)sizeof m);
                cat(m, ": SCENE ", (int)sizeof m);
                fmt_int(n, i - 7);
                cat(m, n, (int)sizeof m);
                toast(m);
            }
            if (APP.song_cur < LP_SONG_STEPS - 1)
                APP.song_cur++;
            APP.dirty = 1;
        }
        return;
    }
    if (APP.page == PG_SESSION) {                /* the top pads pick the slot */
        if (down && i < 8)
            session_pad(i);
        return;
    }
    if (APP.copy_on) {                           /* copy track: a top pad is where it goes */
        if (down && i < 8)
            copy_pad(i);
        return;
    }
    if (APP.padmode == PM_SCENES) {
        scene_pad(i, down);
        return;
    }
    if (APP.padmode == PM_PLAY) {                /* play mode: the pads play the selected track; as on drum pads,
                                                  * the bottom row first (sound 1, the kick, bottom left) */
        int n = i < 8 ? i + 8 : i - 8;
        int note = synth_engine(APP.sel) == ENG_DRUMS ? 36 + n : scale_note(APP.sel, LP_KEY_LOW + APP.oct[APP.sel] * 12 + n);
        play_note(note, down ? vel_curve(APP.vel_pads, vel) : 0, down);
        return;
    }
    if (i < 8) {                                 /* top row: select; the selected track's pad records */
        if (down)
            track_tap(i);
        return;
    }
    if (down)
        mute_pad(i - 8);
}

void loupe_pad_pressure(int i, int v)
{
    if (appmode_sec) {                           /* SAMPLER section: how hard the pad is held */
        midi_send(0xBF, 80 + i, lp_clamp(v, 0, 127));
        return;
    }
    if (APP.padmode == PM_PLAY)
        push(OP_PRESS, APP.sel, lp_clamp(v, 0, 127), 0);
}

static void tap_tempo(void)
{
    uint32_t now = APP.now;
    if (looper_following()) {
        toast("THE TEMPO FOLLOWS THE CLOCK");
        return;
    }
    if (APP.ntaps && now - APP.taps[APP.ntaps - 1] > 2000u)
        APP.ntaps = 0;
    if (APP.ntaps == 4) {
        APP.taps[0] = APP.taps[1];
        APP.taps[1] = APP.taps[2];
        APP.taps[2] = APP.taps[3];
        APP.ntaps = 3;
    }
    APP.taps[APP.ntaps++] = now;
    if (APP.ntaps >= 2) {
        uint32_t span = APP.taps[APP.ntaps - 1] - APP.taps[0];
        int bpm10 = (int)(600000u * (APP.ntaps - 1) / (span ? span : 1));
        char b[16];
        bpm10 = lp_clamp(bpm10, LP_BPM_MIN * 10, LP_BPM_MAX * 10);
        push(OP_TEMPO, bpm10 & 255, bpm10 >> 8, 0);
        fmt_tenths(b, bpm10);
        pop("TAP TEMPO", b, -1);
    } else {
        pop("TAP TEMPO", "TAP...", -1);
    }
}

/* ------------------------------------------------------------- sessions --- */
static int recording(void)
{
    int i;
    for (i = 0; i < LP_NTRK; i++)
        if (LP.t[i].state == TS_ARMED || LP.t[i].state == TS_REC || LP.t[i].od)
            return 1;
    return 0;
}

static int any_loop(void)
{
    int i;
    for (i = 0; i < LP_NTRK; i++)
        if (looper_has_loop(&LP.t[i]))
            return 1;
    return 0;
}

static void sessions_refresh(void)
{
    int s;
    for (s = 0; s < LP_SLOTS; s++)
        session_info(s, &APP.slots[s]);
    session_info(LP_AUTO_SLOT, &APP.auto_info);
}

static void slot_toast(const char *a, int s, const char *b)
{
    char t[40], n[4];
    scopy(t, a, sizeof t);
    fmt_int(n, s + 1);
    cat(t, n, sizeof t);
    cat(t, b, sizeof t);
    toast(t);
}

/* (16 Dec) SETUPS: a top pad loads the setup in its row (of this page of eight), as LOAD loads a slot */
static void setup_pad(int s, int again)
{
    int n = APP.setup_page * 8 + s;
    char t[40];
    if (n >= NSETUPS) {
        toast("NO SETUP THERE");
    } else if (recording()) {
        toast("STOP RECORDING FIRST");
    } else if (any_loop() && !again) {
        APP.sess_pending = (int8_t)s;
        scopy(t, "PRESS AGAIN: LOAD ", sizeof t);
        cat(t, SETUPS[n].name, sizeof t);
        toast(t);
    } else if (APP.load_slot < 0 && APP.load_setup < 0) {
        APP.load_setup = (int8_t)n;              /* loupe_control loads it once the audio is held */
        susp_req = 1;
        toast("LOADING...");
    }
}

/* a top pad on the sessions page: save to, load or delete its slot; overwriting, loading over loops and deleting
 * want a second press within 3 s */
static void session_pad(int s)
{
    slot_info_t *si = &APP.slots[s];
    int again = APP.sess_pending == s && (int32_t)(APP.now - APP.sess_until) < 0;
    APP.sess_pending = -1;
    switch (APP.sess_mode) {
    case SM_SETUPS:
        setup_pad(s, again);
        break;
    case SM_LAST:                                /* (17 Dec) the last jam: pad 1 brings it back */
        if (s != 0 || !APP.auto_info.used) {
            toast(APP.auto_info.used ? "PAD 1 BRINGS IT BACK" : "NO JAM KEPT YET");
        } else if (recording()) {
            toast("STOP RECORDING FIRST");
        } else if (any_loop() && !again) {
            APP.sess_pending = 0;
            toast("PRESS AGAIN: BRING BACK THE LAST JAM");
        } else if (APP.load_slot < 0 && APP.load_setup < 0) {
            APP.load_slot = LP_AUTO_SLOT;        /* loupe_control loads it once the audio is held */
            susp_req = 1;
            toast("LOADING...");
        }
        break;
    case SM_SAVE:
        if (recording()) {
            toast("STOP RECORDING FIRST");
        } else if (si->used && !again) {
            APP.sess_pending = (int8_t)s;
            slot_toast("PRESS AGAIN: OVERWRITE ", s, "");
        } else if (session_save(s)) {
            APP.cur_slot = (int8_t)s;
            slot_toast("SAVED TO SLOT ", s, "");
        } else {
            toast("COULD NOT SAVE");
        }
        break;
    case SM_LOAD:
        if (!si->used) {
            slot_toast("SLOT ", s, " IS EMPTY");
        } else if (any_loop() && !again) {
            APP.sess_pending = (int8_t)s;
            slot_toast("PRESS AGAIN: LOAD ", s, "");
        } else {
            APP.load_slot = (int8_t)s;           /* loupe_control loads it once the audio is held */
            susp_req = 1;
            toast("LOADING...");
        }
        break;
    default:
        if (!si->used) {
            slot_toast("SLOT ", s, " IS EMPTY");
        } else if (!again) {
            APP.sess_pending = (int8_t)s;
            slot_toast("PRESS AGAIN: DELETE ", s, "");
        } else {
            session_erase(s);
            slot_toast("SLOT ", s, " DELETED");
        }
        break;
    }
    if (APP.sess_pending >= 0)
        APP.sess_until = APP.now + 3000u;
    session_info(s, si);
    APP.dirty = 1;
}

/* ------------------------------------------------------- copy, transpose --- */
static void copy_pad(int d)
{
    char b[40], n[4];
    int again = APP.copy_pending == d;
    APP.copy_pending = -1;
    if (d == APP.sel) {
        APP.copy_on = 0;
        toast("COPY CANCELLED");
        return;
    }
    if (recording()) {
        APP.copy_on = 0;
        toast("STOP RECORDING FIRST");
        return;
    }
    fmt_int(n, d + 1);
    if (looper_has_loop(&LP.t[d]) && !again) {
        APP.copy_pending = (int8_t)d;
        APP.copy_until = APP.now + 4000u;
        scopy(b, "PRESS AGAIN: REPLACE ", sizeof b);
        cat(b, n, sizeof b);
        cat(b, " ", sizeof b);
        cat(b, TRACK_NAME[d], sizeof b);
        toast(b);
        return;
    }
    push(OP_COPY, APP.sel, d, 0);
    APP.copy_on = 0;
    scopy(b, "COPIED TO ", sizeof b);
    cat(b, n, sizeof b);
    cat(b, " ", sizeof b);
    cat(b, TRACK_NAME[d], sizeof b);
    toast(b);
    APP.sel = (uint8_t)d;                        /* the copy, ready to change */
    if (APP.sound_page >= synth_npages(d))
        APP.sound_page = 0;
}

static void copy_start(void)
{
    if (APP.copy_on) {
        APP.copy_on = 0;
        toast("COPY CANCELLED");
        return;
    }
    if (recording()) {
        toast("STOP RECORDING FIRST");
        return;
    }
    APP.copy_on = 1;
    APP.copy_pending = -1;
    APP.copy_until = APP.now + 6000u;
    APP.page = PG_MAIN;                          /* the tracks in view; the footer asks where to */
    APP.toast_until = 0;
    APP.dirty = 1;
}

/* the selected loop moved by d semitones (reset: back to 0) */
static void transpose(int t, int d, int reset)
{
    const track_lp_t *tr = &LP.t[t];
    char b[24], n[8];
    int v;
    if (synth_engine(t) == ENG_DRUMS) {
        toast("DRUM LOOPS DON'T TRANSPOSE");
        return;
    }
    if (!looper_has_loop(tr) || tr->state != TS_PLAY) {
        toast("RECORD A LOOP FIRST");
        return;
    }
    v = reset ? 0 : lp_clamp(tr->transpose + d, -24, 24);
    push(OP_TRANS, t, v + 64, 0);
    scopy(b, TRACK_NAME[t], sizeof b);
    cat(b, " TRANSPOSE", sizeof b);
    if (v > 0) {
        n[0] = '+';
        fmt_int(n + 1, v);
    } else {
        fmt_int(n, v);
    }
    cat(n, " ST", sizeof n);
    pop(b, n, (v + 24) * 256 / 48);
}

static void settings_changed(void) { APP.settings_at = APP.now | 1u; }

/* ------------------------------------------------------------ the PATCH page --- */
/* its list for the track's engine (5 Dec): INIT first, the factory presets, then the user bank's of that engine (VA,
 * DX7 keys); a kit or a MIDI channel: its presets in order. An entry >= 0 is a preset, -1 - s the user slot s */
#define PATCH_MAXLIST 64
static int patch_list(int t, int16_t *L)
{
    int e = synth_engine(t), n = synth_npresets(e), ini = synth_init_preset(e), m = 0, i;
    if (ini >= 0)
        L[m++] = (int16_t)ini;
    for (i = 0; i < n && m < PATCH_MAXLIST; i++)
        if (i != ini)
            L[m++] = (int16_t)i;
    if (ini >= 0)
        for (i = 0; i < UP_N && m < PATCH_MAXLIST; i++)
            if (UPATCH[i].used && UPATCH[i].eng == e)
                L[m++] = (int16_t)(-1 - i);
    return m;
}

static int patch_at(int t, const int16_t *L, int m)   /* where the track's sound is in it (0 if not there) */
{
    int u = synth_user(t), i;
    for (i = 0; i < m; i++)
        if (u ? L[i] == -u : L[i] == synth_preset(t))
            return i;
    return 0;
}

int app_patch_list(int t, int16_t *L, int *at)   /* (ui.c) */
{
    int m = patch_list(t, L);
    *at = patch_at(t, L, m);
    return m;
}

static void patch_step(int t, int d, int wrap)
{
    int16_t L[PATCH_MAXLIST];
    int m = patch_list(t, L), at = patch_at(t, L, m), v;
    at = wrap ? (at + m + d % m) % m : lp_clamp(at + d, 0, m - 1);
    v = L[at];
    if (v >= 0)
        push(OP_PRESET, t, v, 0);
    else
        push(OP_UPATCH, t, -1 - v, 0);
}

/* SAVE AS (SHIFT + PATCH): the track's sound into a user slot. It opens on the slot the sound came from, else the first
 * empty one; the name is that slot's, else the preset's (INIT: NEW and the slot's number) */
static const char SA_CHARS[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-";

static void sa_name_from(const char *src)
{
    int k;
    for (k = 0; k < UP_NAME; k++) {
        char c = src && *src ? *src++ : ' ';
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 32);
        APP.sa_name[k] = c;
    }
    APP.sa_name[UP_NAME] = 0;
}

static void saveas_open(int t)
{
    int e = synth_engine(t), u = synth_user(t), s;
    if (!synth_nparams(e)) {
        toast("SAVE: VA AND DX7 SOUNDS");
        return;
    }
    if (u && UPATCH[u - 1].used && UPATCH[u - 1].eng == e) {
        s = u - 1;
        sa_name_from(UPATCH[s].name);
    } else {
        for (s = 0; s < UP_N && UPATCH[s].used; s++)
            ;
        if (s == UP_N)
            s = 0;
        if (synth_preset(t) == synth_init_preset(e)) {
            char b[UP_NAME + 1] = "NEW ";
            b[4] = (char)('0' + (s + 1) / 10);
            b[5] = (char)('0' + (s + 1) % 10);
            b[6] = 0;
            sa_name_from(b);
        } else {
            sa_name_from(synth_preset_name(e, synth_preset(t)));
        }
    }
    APP.sa_slot = (int8_t)s;
    if (APP.page != PG_SAVEAS)
        APP.sa_back = APP.page;
    APP.page = PG_SAVEAS;
    APP.last_knob = 0;
    APP.dirty = 1;
}

static void saveas_letter(int k, int d)
{
    int n = (int)sizeof SA_CHARS - 1, i;
    for (i = 0; i < n && SA_CHARS[i] != APP.sa_name[k]; i++)
        ;
    if (i == n)
        i = 0;
    APP.sa_name[k] = SA_CHARS[((i + d) % n + n) % n];
}

static void saveas_commit(int t)
{
    upatch_t *u = &UPATCH[APP.sa_slot % UP_N];
    int e = synth_engine(t), k, n = synth_nparams(e);
    char b[24] = "SAVED: USER ";
    if (!n)
        return;
    u->used = 1;
    u->eng = (uint8_t)e;
    u->base = (uint8_t)synth_preset(t);
    for (k = 0; k < UP_NAME; k++)
        u->name[k] = APP.sa_name[k];
    u->name[UP_NAME] = 0;
    for (k = 0; k < UP_NPARAM; k++)
        u->p[k] = (uint8_t)(k < n ? synth_param(t, k) & 127 : 0);
    if (upatch_save()) {
        synth_set_user(t, APP.sa_slot + 1);
        b[12] = (char)('0' + (APP.sa_slot + 1) / 10);
        b[13] = (char)('0' + (APP.sa_slot + 1) % 10);
        b[14] = 0;
        toast(b);
    } else {
        upatch_load();                           /* the bank as it is on the flash again */
        toast("COULD NOT SAVE");
    }
    APP.page = PG_PATCH;
    APP.dirty = 1;
}

static void toggle_page(int pg)
{
    APP.page = (uint8_t)(APP.page == pg ? PG_MAIN : pg);
    APP.dirty = 1;
}

void loupe_button(int id, int down)
{
    int s = APP.shift, t = APP.sel;
    if (splash_input(SPL_BTN, id, down))
        return;
    APP.input_at = APP.now;
    if (appmode_sec && (id == BTN_CHORD || id == BTN_REPEAT || id == BTN_SCALE)) {
        if (down || id == BTN_REPEAT || id == BTN_CHORD)             /* NOTE REPEAT: its release too */
            midi_send(0xBF, id == BTN_CHORD ? 116 : id == BTN_REPEAT ? 117 : 118, down ? 127 : 0);
        return;
    }
    if (appmode_sec && id == BTN_GLOBE) {
        if (down)                                 /* the app's plain studio effects */
            midi_send(0xBF, 124, 127);
        return;
    }
    if (appmode_sec && (id == BTN_LEFT || id == BTN_RIGHT)) {    /* < > : previous / next bank */
        if (down) {
            midi_send(0xBF, 123, id == BTN_RIGHT ? 65 : 63);    /* choose the effect */
        }
        return;
    }
    {
        int a = appmode_button(id == BTN_BT, id == BTN_REC, id == BTN_PLAY, id == BTN_SEQ, id == BTN_PATCH, id == BTN_PARA,
                              id == BTN_FX, id == BTN_PADBANK, id == BTN_ARP, down, APP.now);
        if (a == 2) {
            APP.shift = APP.shift_held = 0;
            toast(appmode_on ? "APP MODE" : "SMK MODE");
        }
        if (a) {
            APP.dirty = 1;
            return;
        }
    }
    if (id == BTN_BT) {                          /* SHIFT: held, or tapped and then used within 3 s (one hand) */
        if (down) {
            APP.shift = APP.shift_held = 1;
            APP.shift_used = 0;
        } else {
            APP.shift_held = 0;
            if (APP.shift_used)
                APP.shift = 0;
            else
                APP.shift_until = APP.now + 3000u;
        }
        APP.dirty = 1;
        return;
    }
    if (id == BTN_OCTDN || id == BTN_OCTUP) {     /* (held: both together reset) */
        uint8_t bit = (uint8_t)(id == BTN_OCTUP ? 2u : 1u);
        APP.oct_held = (uint8_t)(down ? APP.oct_held | bit : APP.oct_held & ~bit);
    }
    if (!down)
        return;
    if (s) {                                     /* a button used SHIFT: a tapped one is spent */
        APP.shift_used = 1;
        if (!APP.shift_held)
            APP.shift = 0;
    }
    switch (id) {
    case BTN_PLAY:
        if (LP.xport == XP_STOPPED && looper_following())
            toast(LP.clock_src == CLK_USB ? "FOLLOWING USB: START IT THERE" : "FOLLOWING TRS: START IT THERE");
        else if (LP.xport == XP_STOPPED)
            push(OP_PLAY, 0, 0, 0);
        else
            push(OP_STOP, s ? 1 : 0, 0, 0);
        if (s && LP.xport != XP_STOPPED)
            toast("STOP AT THE END OF THE BAR");
        break;
    case BTN_REC:
        if (s) {
            push(OP_MODE, t, !LP.t[t].replace, 0);
            toast(LP.t[t].replace ? "OVERDUB: ADD ON TOP" : "REPLACE: RECORD OVER");
        } else {
            push(OP_REC, t, 0, 0);
        }
        break;
    case BTN_SCALE: {                            /* one history for all tracks, newest first */
        int k = s ? looper_redo_peek() : looper_undo_peek();
        char b[24];
        if (k < 0) {
            toast(s ? "NOTHING TO REDO" : "NOTHING TO UNDO");
            break;
        }
        push(s ? OP_REDO : OP_UNDO, k, 0, 0);
        scopy(b, s ? "REDO: " : "UNDO: ", sizeof b);
        cat(b, TRACK_NAME[k], sizeof b);
        toast(b);
        break;
    }
    case BTN_CHORD:
        if (s) {
            tap_tempo();
        } else {
            push(OP_MET, !LP.met_on, 0, 0);
            toast(LP.met_on ? "METRONOME OFF" : "METRONOME ON");
        }
        break;
    case BTN_SEQ:
        if (s) {
            push(OP_CLEAR, t, 0, 0);
            toast("TRACK CLEARED");
        } else {
            toggle_page(PG_LOOP);
        }
        break;
    case BTN_PARA:
        if (APP.page == PG_SAVEAS && !s) {       /* SAVE AS: cancel */
            APP.page = APP.sa_back;
            APP.dirty = 1;
        } else if (s) {
            copy_start();
        } else if (APP.page == PG_MAIN && APP.edit) {   /* (new) EDIT on: PARA leaves it */
            APP.edit = 0;
        } else if (APP.page != PG_SOUND) {
            APP.page = PG_SOUND;
            APP.sound_page = 0;
            APP.edit = 0;
        } else if (++APP.sound_page >= synth_npages(t)) {   /* after the last sound page: EDIT, on the main screen */
            APP.sound_page = 0;
            APP.page = PG_MAIN;
            APP.edit = 1;
        }
        APP.dirty = 1;
        break;
    case BTN_PATCH:
        if (s)                                   /* SAVE AS (the engine: knob 2 on the PATCH page, 5 Dec) */
            saveas_open(t);
        else if (APP.page == PG_SAVEAS)
            saveas_commit(t);
        else
            toggle_page(PG_PATCH);
        break;
    case BTN_FX:
        if (s) {
            push(OP_FX, FXG_BYPASS, !synth_fx(FXG_BYPASS), 0);
            toast(synth_fx(FXG_BYPASS) ? "FX ON" : "FX BYPASSED");
        } else if (APP.page != PG_FX) {           /* FX: its pages in turn, then closed */
            APP.page = PG_FX;
            APP.fx_page = 0;
            APP.dirty = 1;
        } else if (++APP.fx_page >= FX_NPAGES) {
            APP.fx_page = 0;
            toggle_page(PG_FX);
        } else {
            APP.dirty = 1;
        }
        break;
    case BTN_GLOBE:
        if (s) {
            toggle_page(PG_SESSION);
            APP.sess_pending = -1;
            if (APP.page == PG_SESSION)
                sessions_refresh();
        } else if (APP.page == PG_GLOBAL && APP.gpage < 2) {   /* (17 Dec) GLOBE again: its second page, (22 Dec) the third */
            APP.gpage++;
            APP.dirty = 1;
        } else {
            toggle_page(PG_GLOBAL);
            APP.gpage = 0;
        }
        break;
    case BTN_ARP:
        if (s) {
            toggle_page(PG_ARP);
        } else {
            char b[24];
            int on = !ARP.s[t].on;
            push(OP_ARP, t, AS_ON, on);
            scopy(b, on ? "ARP ON: " : "ARP OFF: ", sizeof b);
            cat(b, TRACK_NAME[t], sizeof b);
            toast(b);
        }
        break;
    case BTN_REPEAT: {
        char b[28];
        int on = ARP.rep_on, r = ARP.rep_rate;
        if (s)
            r = (r + 1) % AR_COUNT;
        else
            on = !on;
        push(OP_REPEAT, on, r, 0);
        scopy(b, s ? "REPEAT RATE " : on ? "NOTE REPEAT ON " : "NOTE REPEAT OFF", sizeof b);
        if (s || on)
            cat(b, ARP_RATE_NAME[r], sizeof b);
        toast(b);
        break;
    }
    case BTN_OCTDN:
    case BTN_OCTUP: {
        char b[8];
        int both = (APP.oct_held & 3u) == 3u;    /* (6 Dec) OCT- and OCT+ together: reset */
        if (s) {                                 /* the selected loop, a semitone (both: back to 0) */
            transpose(t, id == BTN_OCTUP ? 1 : -1, both);
            break;
        }
        if (both) {                              /* where the track starts: 0 (a bass sound: -1) */
            APP.oct[t] = (int8_t)-synth_bass(t);
            fmt_int(b, APP.oct[t]);
            pop("OCTAVE RESET", b, -1);
            break;
        }
        APP.oct[t] = (int8_t)lp_clamp(APP.oct[t] + (id == BTN_OCTUP ? 1 : -1), -3, 3);   /* the selected track's */
        fmt_int(b, APP.oct[t]);
        pop("OCTAVE", b, -1);
        break;
    }
    case BTN_LEFT:
    case BTN_RIGHT: {
        int d = id == BTN_RIGHT ? 1 : -1;
        if (s && id == BTN_RIGHT) {              /* SHIFT + >: the selected track's loop to the laptop */
            if (!LP.t[t].len) {
                toast("NO LOOP ON THIS TRACK");
            } else {
                remote_track_start(t);
                toast("SENT TO LAPTOP");
            }
            break;
        }
        if (APP.page == PG_SOUND) {
            int n = synth_npages(t);
            APP.sound_page = (uint8_t)((APP.sound_page + n + d) % n);
        } else if (APP.page == PG_FX) {
            APP.fx_page = (uint8_t)((APP.fx_page + FX_NPAGES + d) % FX_NPAGES);
        } else if (APP.page == PG_PATCH) {
            patch_step(t, d, 1);
        } else if (APP.page == PG_SAVEAS) {      /* the user slot */
            APP.sa_slot = (int8_t)((APP.sa_slot + UP_N + d) % UP_N);
        } else if (APP.page == PG_SESSION) {     /* SETUPS: the next or previous eight */
            int np = (NSETUPS + 7) / 8;
            if (APP.sess_mode == SM_SETUPS && np > 1) {
                APP.setup_page = (uint8_t)((APP.setup_page + np + d) % np);
                APP.sess_pending = -1;
            }
        } else {
            select_track((APP.sel + LP_NTRK + d) % LP_NTRK);
        }
        APP.dirty = 1;
        break;
    }
    case BTN_PADBANK:                            /* LOOPS -> SCENES -> PLAY */
        if (s) {                                 /* (17 Dec) SHIFT + PAD BANK: the SONG page (again: back) */
            toggle_page(PG_SONG);
            break;
        }
        APP.padmode = (uint8_t)(APP.padmode == PM_LOOPS ? PM_SCENES : APP.padmode == PM_SCENES ? PM_PLAY : PM_LOOPS);
        APP.hold_trk = -1;
        APP.hold_mask = APP.hold_used = 0;
        toast(APP.padmode == PM_PLAY ? "PADS: PLAY" : APP.padmode == PM_SCENES ? "PADS: SCENES" : "PADS: LOOPS");
        break;
    case BTN_FADERBANK:
        if (s) {                                 /* SHIFT + FADER BANK: the CPU page (again: back) */
            APP.page = (uint8_t)(APP.page == PG_CPU ? PG_MAIN : PG_CPU);
            synth_prof_take(&APP.prof);          /* (starts a fresh second) */
            APP.prof.blocks = 0;
            APP.prof_at = APP.now;
            APP.dirty = 1;
            break;
        }
        APP.fbank ^= 1u;
        lp_memset(APP.fader_pick, 0, sizeof APP.fader_pick);
        toast(APP.fbank ? "FADERS: TRACKS 5-8" : "FADERS: TRACKS 1-4");
        break;
    default:
        break;
    }
}

static void edit_param(int k, int delta, int pick)
{
    const pdesc_t *d = knob_param(k);
    int t = APP.sel, v;
    char b[16];
    if (!d) {
        return;
    }
    if (d->fmt == PF_ENUM || d->max - d->min < 64) {   /* a choice (a wave, an algorithm, an octave) */
        if (!pick)
            return;
        v = lp_clamp(synth_param(t, d->id) + pick, d->min, d->max);
    } else if (synth_engine(t) == ENG_EXT && d->id >= 8 && d->id < 16) {
        v = lp_clamp(synth_param(t, d->id) + delta, d->min, d->max);   /* (an External knob's CC number: each one) */
    } else {
        v = lp_clamp(synth_param(t, d->id) + delta * APP.knob_speed, d->min, d->max);
    }
    push(OP_PARAM, t, d->id, v);
    APP.last_knob = (uint8_t)k;
    param_text(t, d->id, v, b);
    if (APP.page == PG_MAIN) {
        pop(d->name, b, d->max ? (v - d->min) * 256 / (d->max - d->min) : 0);
        APP.pop_knob = (int8_t)k;                /* (the knob row lights its name) */
    }
    APP.dirty = 1;
}

/* LENGTH on the loop page: one step a turn, x2 or / 2 (the looper refuses what it can't; the reason is shown here) */
static void loop_length(int t, int delta)
{
    const track_lp_t *tr = &LP.t[t];
    if (!looper_has_loop(tr) || tr->state != TS_PLAY) {
        toast("RECORD A LOOP FIRST");
    } else if (delta > 0 && 2 * tr->len > LP_MAXLEN) {
        toast("16 BARS IS THE LONGEST");
    } else if (delta < 0 && ((tr->len & 1u) || tr->len / 2 < LP_BEAT)) {
        toast("1 BEAT IS THE SHORTEST");
    } else {
        push(OP_LENGTH, t, delta > 0, 0);
        toast(delta > 0 ? "LOOP DOUBLED" : "LOOP HALVED");
    }
}

/* the volumes one move away: SHIFT + knob 1 the master (the keyboard's, kept in the settings), SHIFT + knob 2 the
 * selected track's sound volume (its VOL / LVL parameter, recorded like its knobs; the fader stays the mix level) */
static void volume_knob(int k, int delta)
{
    int t = APP.sel, step = APP.knob_speed, v, e = synth_engine(t), id;
    char b[16];
    if (k == 0) {
        v = lp_clamp(synth_fx(FXG_MASTER) + delta * step, 0, 127);
        push(OP_FX, FXG_MASTER, v, 0);
        settings_changed();
        fmt_int(b, v * 100 / 127);
        cat(b, "%", sizeof b);
        pop("MASTER VOLUME", b, v * 256 / 127);
        return;
    }
    if (e == ENG_EXT) {
        toast("EXTERNAL: ITS VOLUME IS ON THE INSTRUMENT");
        return;
    }
    id = e == ENG_VA ? VA_VOL : e == ENG_KEYS ? KY_VOL : SP_VOL;
    v = lp_clamp(synth_param(t, id) + delta * step, 0, 127);
    push(OP_PARAM, t, id, v);
    fmt_int(b, v * 100 / 127);
    cat(b, "%", sizeof b);
    {
        char l[20];
        scopy(l, TRACK_NAME[t], sizeof l);
        cat(l, " VOLUME", sizeof l);
        pop(l, b, v * 256 / 127);
    }
}

/* The keyboard's knobs step every half cycle (smk_input.h): right for a 0..127 setting, too fine for a choice (an
 * engine, a preset, a mode, a switch, a small range), which moves one a whole cycle (NOTCH steps) turned the same way.
 * Turning back starts over and a pause forgets a part turn, so a knob nudged on letting go, or half turned and left,
 * never picks the next one (10 Dec: ORGAN went on to MALLETS). A fast turn keeps what is over a choice */
#define NOTCH 2
#define NOTCH_FORGET_MS 1000u

static int notch(int k, int delta)
{
    static int8_t acc[LP_NENC];
    static uint32_t at[LP_NENC];
    int a = acc[k], n;
    if (APP.now - at[k] >= NOTCH_FORGET_MS || (a < 0) != (delta < 0))
        a = 0;
    at[k] = APP.now;
    a = lp_clamp(a + delta, -100, 100);
    n = a / NOTCH;
    acc[k] = (int8_t)(a - n * NOTCH);
    return n;
}

/* (new) the timeline views: the bars each zoom step shows (0: the loops, as before) */
static const uint16_t zoom_bars[8] = {0, 4, 8, 16, 32, 64, 128, 256};
int app_zoom_bars(int z) { return zoom_bars[z & 7]; }

/* (new) the playhead knob: left back, right forward, a second a click whatever the zoom, so the time counts 1, 2, 3 ...
 * (turned fast, five seconds a click); nothing is drawn over the screen but what says why it can't move */
static uint32_t ph_t;                            /* the time of the last click */
static void playhead_turn(int pick)
{
    int why, secs;
    if (!pick)
        return;
    why = looper_seek_ok();
    if (why) {
        toast(why == 1 ? "WAIT FOR THE COUNT-IN" : why == 2 ? "NOT WHILE RECORDING"
              : why == 3 ? "NOT WHILE A SCENE, THE SONG OR A STOP WAITS" : "THE CLOCK LEADS: NOT FROM HERE");
        return;
    }
    secs = APP.now - ph_t < 40u ? 5 : 1;         /* turned fast: five seconds a click; turned on, a second each */
    ph_t = APP.now;
    push(OP_SEEK, pick < 0, secs & 255, secs >> 8);
    APP.dirty = 1;
}

/* (new) knob 3: the zoom. Right is in (toward the loops), left is out (the timeline, more bars at once). The knob row
 * shows how far out; no box over the screen */
static void zoom_turn(int pick)
{
    int z;
    if (!pick)
        return;
    z = lp_clamp(APP.zoom + (pick < 0 ? 1 : -1), 0, 7);
    if (z == APP.zoom)
        return;
    APP.zoom = (uint8_t)z;
    APP.dirty = 1;
}

/* (new) knob 4: the selection, from the playhead: right makes it longer (a second a click, five when turned fast),
 * left shorter; it shows yellow on the timeline */
static uint32_t sl_t;
static void sel_turn(int pick)
{
    int secs;
    if (!pick)
        return;
    secs = APP.now - sl_t < 40u ? 5 : 1;
    sl_t = APP.now;
    push(OP_SEL, pick < 0, secs & 255, secs >> 8);
    APP.dirty = 1;
}

/* (new) knob 8: right puts the next marker number at the playhead, left takes the last away */
static void mark_turn(int pick)
{
    if (!pick)
        return;
    push(OP_MARK, pick < 0, 0, 0);
    APP.dirty = 1;
}

/* (new) the A-B loop knob: right sets A, then B (at the nearest beat of the play position); left clears it */
static void ab_turn(int pick)
{
    int why, dir;
    if (!pick)
        return;
    dir = pick > 0 ? 1 : -1;
    why = looper_ab_check(dir);
    if (why) {
        toast(why == 1 ? "PLAY FIRST: SET THE LOOP WHILE PLAYING" : why == 2 ? "B MUST COME AFTER A"
              : why == 3 ? "LOOP SET: TURN LEFT TO CLEAR IT" : "NO LOOP TO CLEAR");
        return;
    }
    push(OP_AB, dir < 0, 0, 0);
    toast(dir < 0 ? "LOOP A-B OFF" : looper_ab_state() == 0 ? "A SET: TURN RIGHT AT B" : "LOOP A-B ON");
    APP.dirty = 1;
}

/* pick: the choices to move (a list, a switch); delta: the steps, for a setting */
static void knob_turn(int k, int delta, int pick)
{
    int t = APP.sel;
    track_lp_t *tr = &LP.t[t];
    char b[16];
    {   /* the knobs have no detents: slow turns move a step at a time, faster ones further (x2, x4, x8), so a
         * 0..127 setting crosses in about a turn turned briskly (it took 12 turns) */
        static uint32_t at[LP_NENC];
        uint32_t dt = APP.now - at[k];
        int n = delta < 0 ? -delta : delta;
        at[k] = APP.now;
        if (n > 1)                               /* several steps since the last look: as fast */
            dt /= (uint32_t)n;
        APP.knob_speed = (uint8_t)(dt >= 100u ? 1 : dt >= 40u ? 2 : dt >= 15u ? 4 : 8);
    }
    if (APP.shift && k < 2) {                    /* SHIFT + knob 1: the master volume; + knob 2: the track's, any page */
        APP.shift_used = 1;
        if (!APP.shift_held)                     /* tapped: on while the knob turns, 1.5 s after */
            APP.shift_until = APP.now + 1500u;
        volume_knob(k, delta);
        return;
    }
    APP.last_knob = (uint8_t)k;
    if (APP.page == PG_MAIN && APP.edit) {       /* (new) EDIT: knob 1 the playhead, knob 2 the A-B loop, the rest not built yet */
        if (k == 0)
            playhead_turn(pick);
        else if (k == 1)
            ab_turn(pick);
        else if (k == 2)
            zoom_turn(pick);
        else if (k == 3)
            sel_turn(pick);
        else if (k == 7)
            mark_turn(pick);
        else if (pick)
            toast("EDIT: THIS KNOB IS NOT BUILT YET");
        return;
    }
    switch (APP.page) {
    case PG_MAIN:
    case PG_SOUND:
        edit_param(k, delta, pick);
        return;
    case PG_LOOP:
        if (k == 4)                              /* (swing: a setting; the rest are choices) */
            push(OP_SWING, t, lp_clamp(tr->swing + delta * 2 * APP.knob_speed, 0, 127), 0);
        else if (!pick)
            break;
        else if (k == 0)
            set_quant(t, pick > 0, tr->q_grid, tr->q_str);
        else if (k == 1)
            set_quant(t, tr->q_on, lp_clamp(tr->q_grid + pick, 0, QG_COUNT - 1), tr->q_str);
        else if (k == 2)
            set_quant(t, tr->q_on, tr->q_grid, lp_clamp(tr->q_str + pick * 5, 0, 100));
        else if (k == 3)
            push(OP_MODE, t, pick > 0, 0);
        else if (k == 5)
            loop_length(t, pick);
        else if (k == 6 && pick < 0) {
            if (looper_auto_lanes(tr)) {
                push(OP_CLEARAUTO, t, 0, 0);
                toast("KNOB MOVES CLEARED");
            }
        } else if (k == 7)
            transpose(t, pick > 0 ? 1 : -1, 0);
        break;
    case PG_FX: {
        /* the FX pages (FX_PAGES): the track's (its sends, pan and duck: parameters, recorded like its knobs), then
         * the shared effects (the master level: SHIFT + knob 1) */
        const fxknob_t *d = &FX_PAGES[APP.fx_page % FX_NPAGES][k & 7];
        int step = APP.knob_speed;
        if (!d->label)
            break;
        if (d->track) {
            if (synth_engine(t) == ENG_EXT && d->id != FX_VEL) {   /* (its velocity goes out with its notes) */
                toast("EXTERNAL: ITS SOUND IS ELSEWHERE");
                break;
            }
            push(OP_PARAM, t, d->id == FX_DLY && synth_engine(t) == ENG_DRUMS ? SP_E6 : d->id,   /* (a kit's: its DLY) */
                 lp_clamp(fx_knob_value(t, d) + delta * step, 0, 127));
        } else if (d->id == FXG_TIME || d->id == FXG_SCSRC || d->id == FXG_MTYPE) {
            if (pick)
                push(OP_FX, d->id, lp_clamp(synth_fx(d->id) + (pick > 0 ? 1 : -1), 0,
                                        d->id == FXG_TIME ? FX_NTIMES - 1 : d->id == FXG_MTYPE ? 1 : 8), 0);
        } else {
            push(OP_FX, d->id, lp_clamp(synth_fx(d->id) + delta * step, 0, 127), 0);
        }
        break;
    }
    case PG_ARP: {                               /* (all choices) */
        const arp_set_t *as = &ARP.s[t];
        int d1 = pick > 0 ? 1 : -1;
        if (!pick)
            break;
        if (k == 0)
            push(OP_ARP, t, AS_ON, pick > 0);
        else if (k == 1)
            push(OP_ARP, t, AS_MODE, lp_clamp(as->mode + d1, 0, AM_COUNT - 1));
        else if (k == 2)
            push(OP_ARP, t, AS_RATE, lp_clamp(as->rate + d1, 0, AR_COUNT - 1));
        else if (k == 3)
            push(OP_ARP, t, AS_OCT, lp_clamp(as->oct + d1, 1, 4));
        else if (k == 4)
            push(OP_ARP, t, AS_GATE, lp_clamp(as->gate + d1 * 5, 10, 100));
        else if (k == 5)
            push(OP_ARP, t, AS_LATCH, pick > 0);
        else if (k == 6)
            push(OP_REPEAT, pick > 0, ARP.rep_rate, 0);
        else if (k == 7)
            push(OP_REPEAT, ARP.rep_on, lp_clamp(ARP.rep_rate + d1, 0, AR_COUNT - 1), 0);
        break;
    }
    case PG_SESSION:
        if (k == 0 && pick) {
            APP.sess_mode = (uint8_t)lp_clamp(APP.sess_mode + (pick > 0 ? 1 : -1), SM_SAVE, SM_LAST);
            APP.sess_pending = -1;
        }
        break;
    case PG_CPU:                                 /* knob 1: the second core off / on (to compare, 4 Dec) */
        if (k == 0 && pick && (pick < 0) == (synth_cores() == 2)) {
            synth_second_core_on(pick > 0);
            toast(synth_cores() == 2 ? "2 CORES" : pick > 0 ? "CORE 2 NOT AVAILABLE" : "1 CORE");
            APP.dirty = 1;
        }
        return;
    case PG_SONG: {                              /* (17 Dec) knob 1 the step in hand, 2 its scene (END: the song ends
                                                  * before it), 3 its bars, 4 the song on or off, 5 its end */
        int st = APP.song_cur % LP_SONG_STEPS;
        if (k == 0 && pick) {
            APP.song_cur = (uint8_t)lp_clamp(st + (pick > 0 ? 1 : -1), 0, LP_SONG_STEPS - 1);
        } else if (k == 1 && pick) {
            push(OP_SONG, 2 + st, lp_clamp(LP.song.sc[st] + (pick > 0 ? 1 : -1), 0, LP_SONG_NONE), LP.song.bars[st]);
        } else if (k == 2) {
            push(OP_SONG, 2 + st, LP.song.sc[st], lp_clamp(LP.song.bars[st] + delta * APP.knob_speed, 1, 64));
        } else if (k == 3 && pick) {
            if (pick > 0 && !looper_song_len()) {
                toast("NO STEPS YET: THE SCENE PADS WRITE THEM");
            } else {
                push(OP_SONG, 0, pick > 0, 0);
                toast(pick < 0 ? "SONG OFF" : LP.xport == XP_STOPPED ? "SONG ON: PLAY STARTS IT" : "SONG ON: FROM THE NEXT BAR");
            }
        } else if (k == 4 && pick) {
            push(OP_SONG, 1, pick > 0, 0);
        }
        APP.dirty = 1;
        break;
    }
    case PG_GLOBAL:
        if (APP.gpage == 2)                      /* (22 Dec) page 3: the sounds, to read */
            break;
        if (APP.gpage) {                         /* (17 Dec) page 2: velocity, the pedal, the scale */
            if (k == 0 && pick) {
                APP.vel_keys = (uint8_t)lp_clamp(APP.vel_keys + (pick > 0 ? 1 : -1), 0, VC_COUNT - 1);
                settings_changed();
            } else if (k == 1 && pick) {
                APP.vel_pads = (uint8_t)lp_clamp(APP.vel_pads + (pick > 0 ? 1 : -1), 0, VC_COUNT - 1);
                settings_changed();
            } else if (k == 2) {
                APP.vel_fixed = (uint8_t)lp_clamp(APP.vel_fixed + delta * APP.knob_speed, 1, 127);   /* (sped up as the others) */
                settings_changed();
            } else if (k == 3 && pick) {
                APP.pedal_on = pick > 0;
                if (!APP.pedal_on)
                    loupe_pedal(0);
                else
                    pedal_relearn = 1;           /* (its rest taken again: a pedal plugged in since power-up) */
                toast(APP.pedal_on ? "SUSTAIN PEDAL: ON" : "SUSTAIN PEDAL: OFF");
                settings_changed();
            } else if (k == 4 && pick) {
                APP.scale = (uint8_t)lp_clamp(APP.scale + (pick > 0 ? 1 : -1), 0, SC_COUNT - 1);
            } else if (k == 5 && pick) {
                APP.sroot = (uint8_t)((APP.sroot + 12 + (pick > 0 ? 1 : -1)) % 12);
            }
            break;
        }
        if (k == 0 && looper_following()) {
            toast("THE TEMPO FOLLOWS THE CLOCK");
        } else if (k == 0) {
            int bpm10 = lp_clamp(LP.bpm10 + delta * 10, LP_BPM_MIN * 10, LP_BPM_MAX * 10);
            push(OP_TEMPO, bpm10 & 255, bpm10 >> 8, 0);
        } else if (k == 1 && pick) {
            push(OP_CLOSEQ, lp_clamp(LP.close_q + pick, 0, 2), 0, 0);
        } else if (k == 2 && pick) {
            push(OP_COUNTIN, pick > 0, 0, 0);
        } else if (k == 3) {
            APP.met_level = (uint8_t)lp_clamp(APP.met_level + delta * 4, 0, 127);
            push(OP_CLICK, APP.met_level, 0, 0);
        } else if (k == 4 && pick) {             /* the metronome on USB audio too (12 Dec: off, OBS recorded it) */
            APP.usb_click = pick > 0;
            synth_set_usb_click(APP.usb_click);
            toast(APP.usb_click ? "METRONOME ON USB: ON" : "METRONOME ON USB: OFF");
            settings_changed();
        } else if (k == 5 && pick) {
            int src = lp_clamp(LP.clock_src + (pick > 0 ? 1 : -1), CLK_INT, caps & LP_CAP_NO_TRS_IN ? CLK_USB : CLK_TRS);
            if (src != LP.clock_src) {
                push(OP_CLKSRC, src, 0, 0);
                toast(src == CLK_INT ? "CLOCK: LOUPE LEADS" : src == CLK_USB ? "CLOCK: FOLLOWS USB" : "CLOCK: FOLLOWS TRS");
                settings_changed();
            }
        } else if (k == 6 && pick) {
            APP.theme = (uint8_t)lp_clamp(APP.theme + (pick > 0 ? 1 : -1), 0, LP_NTHEMES - 1);
            settings_changed();
        } else if (k == 7 && looper_following()) {
            toast("THE TEMPO FOLLOWS THE CLOCK");
        } else if (k == 7) {                     /* the tempo in tenths (SHIFT + knob 1 is the master volume) */
            int bpm10 = lp_clamp(LP.bpm10 + delta, LP_BPM_MIN * 10, LP_BPM_MAX * 10);
            push(OP_TEMPO, bpm10 & 255, bpm10 >> 8, 0);
        }
        break;
    case PG_PATCH:                               /* (choices: the preset, the engine) */
        if (!pick) {
        } else if (k == 0) {
            patch_step(t, pick, 0);
        } else if (k == 1) {
            static const char *const full[ENG_COUNT] = {"VA SYNTH", "DRUMS", "DX7 KEYS", "EXTERNAL", "ORGAN",
                                                        "MALLETS", "PLUCKED", "STRING MACHINE",
                                                        "WAVETABLE", "PIANO"};
            static const uint8_t order[ENG_COUNT] = {ENG_VA, ENG_DRUMS, ENG_KEYS, ENG_PIANO, ENG_ORGAN,
                                                     ENG_MALLET, ENG_PLUCK, ENG_STRINGS,
                                                     ENG_WAVE, ENG_EXT};   /* (EXT last; 17 Dec: the piano by the keys) */
            int at = 0, e;
            char b[24] = "ENGINE: ";
            while (at < ENG_COUNT - 1 && order[at] != synth_engine(t))
                at++;
            e = order[lp_clamp(at + pick, 0, ENG_COUNT - 1)];
            if (e != synth_engine(t)) {
                push(OP_ENGINE, t, e, 0);
                cat(b, full[e], sizeof b);
                toast(b);
            }
        }
        break;
    case PG_SAVEAS:                              /* a letter a knob */
        if (pick)
            saveas_letter(k, pick);              /* (a choice: no speed-up, letters are few) */
        break;
    default:
        break;
    }
    (void)b;
    APP.dirty = 1;
}

static int knob_ok(int k, int delta)
{
    if (APP.splash) {                            /* (a knob ends the start screen too: it has no release) */
        APP.splash = 0;
        APP.dirty = 1;
        return 0;
    }
    return delta && k >= 0 && k < LP_NENC;
}

void loupe_encoder(int k, int delta)             /* each step a choice too (the emulator's wheel, a MIDI knob) */
{
    APP.input_at = APP.now;
    if (appmode_knob(k, delta))
        return;
    if (knob_ok(k, delta))
        knob_turn(k, delta, delta);
}

void loupe_knob(int k, int steps)                /* the keyboard's own knobs: a choice a whole cycle */
{
    APP.input_at = APP.now;
    if (appmode_on) {
        appmode_knob(k, notch(k, steps));
        return;
    }
    if (knob_ok(k, steps))
        knob_turn(k, steps, notch(k, steps));
}

void loupe_fader(int i, int v)
{
    int t;
    char b[8];
    if (i < 0 || i >= LP_NFADERS)
        return;
    if (appmode_fader(i, v))
        return;
    t = APP.fbank * 4 + i;
    v = lp_clamp(v, 0, 127);
    if (!APP.fader_pick[i]) {                    /* take over only once it reaches the level (nothing jumps) */
        int cur = synth_level(t), d = v - cur;
        if (d > 3 || d < -3) {
            char lbl[20];
            scopy(lbl, TRACK_NAME[t], sizeof lbl);
            cat(lbl, d > 0 ? " LEVEL v" : " LEVEL ^", sizeof lbl);
            fmt_int(b, cur * 100 / 127);
            pop(lbl, b, cur * 2);
            return;
        }
        APP.fader_pick[i] = 1;
    }
    push(OP_LEVEL, t, v, 0);
    {
        char lbl[20];
        scopy(lbl, TRACK_NAME[t], sizeof lbl);
        cat(lbl, " LEVEL", sizeof lbl);
        fmt_int(b, v * 100 / 127);
        pop(lbl, b, v * 2);
    }
}

void loupe_wheel(int which, int v)
{
    if (which == 0) {
        v = lp_clamp(v, 0, 16383);
        if (appmode_sec) {                       /* SAMPLER section: the app bends the slice */
            midi_send(0xBF, 112, v >> 7);
            return;
        }
        push(OP_BEND, APP.sel, v & 127, v >> 7);
    } else {
        if (appmode_sec) {                       /* SAMPLER section: the effect amount */
            midi_send(0xBF, 122, lp_clamp(v, 0, 127));
            return;
        }
        push(OP_MOD, APP.sel, lp_clamp(v, 0, 127), 0);
    }
}

/* a note from an outside keyboard: on a drum track it takes the same drum layouts as the keybed, A from note 36
 * (General MIDI's drums 36-47, and its hand percussion 60-71 on PERC), B an octave up, and so on */
static int ext_note(int note)
{
    if (synth_engine(APP.sel) == ENG_DRUMS)
        return drum_key(APP.sel, note % 12, note / 12 + 1);
    return scale_note(APP.sel, note);
}

void loupe_midi_rt(int port, int byte)
{
    if (byte == 0xF8 || byte == 0xFA || byte == 0xFB || byte == 0xFC)
        push(OP_RT, port, byte, 0);
}

void loupe_midi_in(const uint8_t *m, int len)
{
    int st, ch;
    if (len < 2)
        return;
    st = m[0] & 0xF0;
    ch = m[0] & 0x0F;
    (void)ch;
    switch (st) {
    case 0x90:
        if (len >= 3 && m[2]) {
            int n = ext_note(m[1] & 127), v = m[2];
            ext_held[m[1] & 127] = (uint8_t)(n + 1);
            if (synth_engine(APP.sel) == ENG_DRUMS)
                v = drum_vel(APP.sel, m[1] % 12, (m[1] & 127) / 12 + 1, v);
            play_note(n, v, 1);
            break;
        }
        /* velocity 0 is a note-off */
        /* fall through */
    case 0x80: {
        int n = ext_held[m[1] & 127] ? ext_held[m[1] & 127] - 1 : ext_note(m[1] & 127);
        ext_held[m[1] & 127] = 0;
        play_note(n, 0, 0);
        break;
    }
    case 0xA0:                                   /* polyphonic pressure (pads): as channel pressure */
        if (len >= 3)
            push(OP_PRESS, APP.sel, m[2] & 127, 0);
        break;
    case 0xE0:
        if (len >= 3)
            loupe_wheel(0, (m[1] & 127) | (m[2] & 127) << 7);
        break;
    case 0xB0:
        if (len >= 3 && ch == 15 && (m[1] == 114 || m[1] == 115)) {   /* the app's status text */
            static char line[24];
            static int used;
            if (m[1] == 114) {
                if (used < 22)
                    line[used++] = (char)(m[2] & 127);
            } else {
                line[used] = 0;
                used = 0;
                toast(line);
            }
            break;
        }
        if (len >= 3 && ch == 15 && m[1] == 121) {
            sec_state[m[2] & 15] = (uint8_t)((m[2] >> 4) & 3);
            break;
        }
        if (len >= 3 && ch == 15 && m[1] == 119) {
            sec_seq = m[2] != 0;
            break;
        }
        if (len >= 3 && ch == 15 && m[1] == 113) {      /* the app: the chosen slice's pitch */
            static char pitch_text[24];
            int h = (int)m[2] - 64;                     /* half semitones */
            int w = (h < 0 ? -h : h) / 2, half = (h & 1) ? 5 : 0;
            const char *dir = h > 0 ? "HIGH +" : "LOW -";
            char *o = pitch_text;
            const char *s = h ? dir : "PITCH NORMAL";
            while (*s)
                *o++ = *s++;
            if (h) {
                if (w >= 10)
                    *o++ = (char)('0' + w / 10);
                *o++ = (char)('0' + w % 10);
                *o++ = '.';
                *o++ = (char)('0' + half);
            }
            *o = 0;
            toast(pitch_text);
            break;
        }
        if (len >= 3 && m[1] == 1)
            loupe_wheel(1, m[2] & 127);
        else if (len >= 3 && m[1] == 64)        /* (17 Dec) a sustain pedal on the other keyboard */
            loupe_pedal(m[2] >= 64);
        break;
    case 0xD0:
        push(OP_PRESS, APP.sel, m[1] & 127, 0);
        break;
    default:
        break;
    }
}

/* (17 Dec) the last jam, kept by itself (LP_AUTO_SLOT): when the jam changed, the loops are stopped, nothing records,
 * nothing sounds and nothing was touched for 3 s (writing the flash silences the sound a moment: never while it
 * plays), right after a stop or at most every 30 s. Only a jam with loops; one too big for the 16 KiB: told once */
static int all_quiet(void)
{
    int t;
    for (t = 0; t < LP_NTRK; t++)
        if (synth_voices(t))
            return 0;
    return 1;
}

static void autosave(uint32_t now)
{
    if (LP.xport != XP_STOPPED) {
        APP.was_playing = 1;
        return;
    }
    if (APP.was_playing) {                       /* just stopped */
        APP.was_playing = 0;
        APP.stop_at = now;
    }
    if (!APP.auto_told && !APP.splash) {         /* after the start screen: tell of the last jam once */
        APP.auto_told = 1;
        toast("YOUR LAST JAM IS KEPT: SHIFT + GLOBE");
    }
    if (!jam_touch || recording() || APP.load_slot >= 0 || APP.load_setup >= 0 || susp_req
        || now - APP.input_at < 3000u || now - APP.stop_at < 3000u
        || (APP.auto_at && now - APP.auto_at < 30000u && (int32_t)(APP.stop_at - APP.auto_at) <= 0) || !all_quiet())
        return;
    jam_touch = 0;
    if (!any_loop())
        return;
    if (session_size_bound() > LP_AUTO_LEN) {
        if (!APP.auto_big)
            toast("THIS JAM IS TOO BIG TO KEEP BY ITSELF: SAVE IT");
        APP.auto_big = 1;
        return;
    }
    APP.auto_big = 0;
    APP.auto_at = now | 1u;
    if (session_save(LP_AUTO_SLOT))
        session_info(LP_AUTO_SLOT, &APP.auto_info);
}

/* ------------------------------------------------------------ periodic --- */
void loupe_control(uint32_t now)
{
    int i;
    APP.now = now;
    {
        int i, rec = 127;
        for (i = 0; i < LP_NTRK && rec == 127; i++)
            if (LP.xport == XP_PLAYING && (LP.t[i].state == TS_REC || LP.t[i].od))
                rec = i;
        static int bank_told;                    /* SEC: bank and effect name on the screen */
        if (!appmode_sec) {
            sec_held = -1;
            bank_told = 0;
        } else if (sec_held >= 0 && !sec_seq) {
            toast(sec_names[appmode_bank * 16 + sec_held]);
        } else if (bank_told != appmode_bank) {
            static const char *const banks[14] = {"BANK 1", "BANK 2", "BANK 3", "BANK 4", "BANK 5",
                                                  "BANK 6", "BANK 7", "BANK 8", "BANK 9", "BANK 10",
                                                  "BANK 11", "BANK 12",
                                                  "BANK 13", "BANK 14"};
            bank_told = appmode_bank;
            toast(banks[appmode_bank]);
        }
        static int oct_told = 99;                /* the app's key bar follows OCT */
        if (!appmode_on) {
            oct_told = 99;
        } else if (APP.oct[APP.sel] != oct_told) {
            oct_told = APP.oct[APP.sel];
            midi_send(0xBF, 51, 64 + oct_told);
        }
        if (appmode_tick(now, rec)) {
            APP.shift = APP.shift_held = 0;
            APP.dirty = 1;
            toast(appmode_unlinked ? "APP DISCONNECTED" : "APP CONNECTED");
        }
    }
    if (ops_ran) {                               /* (what they changed: on the screen, whole) */
        ops_ran = 0;
        APP.dirty = 1;
    }
    if (APP.splash) {
        if (!APP.splash_t0)
            APP.splash_t0 = now | 1u;
        APP.splash_ms = (int32_t)(now - APP.splash_t0);
        if (APP.splash_ms >= SPLASH_MS)
            APP.splash = 0;
        APP.dirty = 1;
    }
    if (APP.page == PG_CPU && now - APP.prof_at >= 1000u) {   /* the CPU page: a second's measure */
        synth_prof_take(&APP.prof);
        APP.prof_at = now;
        APP.dirty = 1;
    }
    if (APP.shift && !APP.shift_held && (int32_t)(now - APP.shift_until) >= 0) {
        APP.shift = 0;                           /* a tapped SHIFT ran out */
        APP.dirty = 1;
    }
    if (APP.load_slot >= 0 && susp_ack) {        /* the audio is held: load */
        int s = APP.load_slot, ok;
        q_tail = q_head;                         /* what was queued was for the old session */
        ok = session_load(s);
        lp_memset(APP.fader_pick, 0, sizeof APP.fader_pick);   /* the faders take over at the loaded levels */
        APP.load_slot = -1;
        susp_req = 0;
        if (ok && s == LP_AUTO_SLOT) {           /* (17 Dec) the last jam: saved in no slot */
            APP.cur_slot = -1;
            APP.page = PG_MAIN;
            toast("THE LAST JAM IS BACK");
        } else if (ok) {
            APP.cur_slot = (int8_t)s;
            APP.page = PG_MAIN;
            slot_toast("LOADED SLOT ", s, "");
        } else if (s == LP_AUTO_SLOT) {
            toast("THE LAST JAM CAN'T BE READ");
        } else {
            slot_toast("SLOT ", s, " CAN'T BE READ");
        }
        jam_touch = 0;                           /* (as kept: nothing to keep again) */
    }
    if (APP.load_setup >= 0 && susp_ack) {       /* (16 Dec) a setup, the same way */
        const setup_t *su = &SETUPS[APP.load_setup];
        int ok, i;
        char t[40];
        q_tail = q_head;
        ok = session_load_mem(su->data, su->len);
        lp_memset(APP.fader_pick, 0, sizeof APP.fader_pick);
        APP.load_setup = -1;
        susp_req = 0;
        if (ok) {
            for (i = 0; i < LP_NTRK; i++)        /* (a setup made on a keyboard: its user patches are that keyboard's) */
                synth_set_user(i, 0);
            APP.cur_slot = -1;                   /* (saved nowhere yet: SAVE asks for a slot) */
            APP.page = PG_MAIN;
            scopy(t, su->name, sizeof t);
            cat(t, ": KEY OF ", sizeof t);
            cat(t, su->key, sizeof t);
            toast(t);
        } else {
            toast("THE SETUP CAN'T BE READ");
        }
        APP.dirty = 1;
    }
    if (APP.sess_pending >= 0 && (int32_t)(now - APP.sess_until) >= 0) {
        APP.sess_pending = -1;
        APP.dirty = 1;
    }
    if (APP.copy_on && (int32_t)(now - APP.copy_until) >= 0) {
        APP.copy_on = 0;
        APP.copy_pending = -1;
        APP.dirty = 1;
    }
    if (APP.settings_at && now - APP.settings_at > 1500u && !recording() && LP.xport == XP_STOPPED) {
        /* at rest, and with the loops stopped: written once (the sector's erase silences the sound ~20-50 ms;
         * a master volume turned during a loop is saved when it stops) */
        settings_t st;
        st.theme = APP.theme;
        st.met_auto = 0;                         /* (the metronome's auto-off, gone: CHORD alone switches it) */
        st.clock_src = LP.clock_src;
        st.master = (uint8_t)synth_fx(FXG_MASTER);
        st.usb_click = APP.usb_click;
        st.vel_keys = APP.vel_keys;
        st.vel_pads = APP.vel_pads;
        st.vel_fixed = APP.vel_fixed;
        st.pedal_on = APP.pedal_on;
        settings_save(&st);
        APP.settings_at = 0;
    }
    autosave(now);
    if (looper_parts_full())                     /* (22 Dec) a part that could not be kept: no room, or four parts waiting already */
        toast("NO ROOM FOR ANOTHER PART ON THIS TRACK");
    if (LP.scene_full) {                         /* a scene copy that didn't fit on a track */
        uint8_t f = LP.scene_full;
        char m[40];
        LP.scene_full = 0;
        for (i = 0; i < LP_NTRK && !(f >> i & 1); i++)
            ;
        m[0] = 0;
        cat(m, TRACK_NAME[i], (int)sizeof m);
        cat(m, " FULL: NOT COPIED", (int)sizeof m);
        toast(m);
    }
    for (i = 8; i < 16; i++) {                   /* SCENES: SHIFT + a scene held 1 s clears it */
        uint32_t held = now - APP.pad_down[i];
        if (!APP.pad_down[i])
            continue;
        if (APP.padmode == PM_SCENES) {
            int s = i - 8;
            if (!APP.pad_long[i] && held > 1000u && looper_scene_used(s)) {
                APP.pad_long[i] = 2;
                push(OP_SCENE_CLEAR, s, 0, 0);
                if (s == LP.scene && LP.scene_prev != s && looper_scene_used(LP.scene_prev)) {
                    char m[40], d[4];
                    m[0] = 0;
                    cat(m, "SCENE ", (int)sizeof m);
                    fmt_int(d, s + 1);
                    cat(m, d, (int)sizeof m);
                    cat(m, " CLEARED: BACK TO ", (int)sizeof m);
                    scene_msg(m, LP.scene_prev + 1, "");
                } else {
                    scene_msg("SCENE ", s + 1, " CLEARED");
                }
            }
        }
    }
    if (APP.pop_until && (int32_t)(now - APP.pop_until) >= 0) {
        APP.pop_until = 0;
        APP.dirty = 1;
    }
    if (APP.toast_until && (int32_t)(now - APP.toast_until) >= 0) {
        APP.toast_until = 0;
        APP.dirty = 1;
    }
}

int loupe_screen_dirty(void)
{
    int d = APP.dirty || LP.xport != XP_STOPPED;
    int i;
    for (i = 0; i < LP_NTRK && !d; i++)
        d = LP.t[i].state == TS_ARMED;
    APP.dirty = 0;
    return d;
}

void loupe_screen_band(uint16_t *buf, int y0, int h)
{
    gfx_band(buf, y0, h);
    ui_draw();
}

/* -------------------------------------------------------- pads and LEDs --- */
static uint32_t scale_rgb(uint32_t c, int k)    /* k / 256 */
{
    uint32_t r = ((c >> 16) & 255) * (uint32_t)k >> 8, g = ((c >> 8) & 255) * (uint32_t)k >> 8, b = (c & 255) * (uint32_t)k >> 8;
    return r << 16 | g << 8 | b;
}

static int blink(uint32_t period)
{
    return (APP.now / (period / 2u)) & 1u;
}

/* on for the first half of each beat (n 2: of each half beat): with the loops while they play, at the tempo while not */
static int beat_blink(int n)
{
    if (LP.xport == XP_PLAYING || LP.xport == XP_COUNTIN) {
        int32_t sub = LP_PPQN / n, ph = LP.gtick % sub;
        return (ph < 0 ? ph + sub : ph) < sub / 2;
    } else {
        uint32_t per = 600000u / (uint32_t)(LP.bpm10 ? LP.bpm10 : 1200) / (uint32_t)n;
        return APP.now % per < per / 2u;
    }
}

/* OCT- / OCT+ (5 Dec): the selected track's octave: one away lit, two blinking with the beat, three twice a beat */
static int oct_led(int up)
{
    int o = APP.oct[APP.sel], a = o < 0 ? -o : o;
    if (!o || (o > 0) != up)
        return 0;
    return a == 1 ? 1 : beat_blink(a == 2 ? 1 : 2);
}

uint32_t loupe_pad_rgb(int i)
{
    if (appmode_sec)
        {                             /* SAMPLER section: black, or the pad's dark colour */
        if (sec_state[i & 15])
            return sec_state[i & 15] == 1 ? 0xA00000u : sec_state[i & 15] == 2 ? 0x006000u : 0x00C000u;
        if (sec_seq)
            return 0x000000;
        static const uint32_t dark[9] = {0x000000, 0x500000, 0x502000, 0x404000, 0x004000,
                                         0x003838, 0x000050, 0x280050, 0x500030};
        return dark[sec_col[appmode_bank][i & 15]];
    }
    const track_lp_t *t;
    if (i < 0 || i >= LP_NPADS)
        return 0;
    if (APP.page == PG_SESSION) {                /* the slots: full ones lit, the one waiting for its press white */
        if (i >= 8)
            return 0;
        if (APP.sess_pending == i)
            return blink(150) ? 0xFFFFFF : 0x404040;
        if (APP.sess_mode == SM_LAST)            /* (17 Dec) the last jam: pad 1 */
            return i == 0 && APP.auto_info.used ? 0x30E070 : 0;
        if (APP.sess_mode == SM_SETUPS)          /* (16 Dec) the setups of this page */
            return APP.setup_page * 8 + i < NSETUPS ? 0x30E070 : 0;
        if (!APP.slots[i].used)
            return 0x101010;
        return scale_rgb(APP.sess_mode == SM_DELETE ? 0xFF3030 : APP.sess_mode == SM_LOAD ? 0x40C0FF : 0xFFC820,
                         i == APP.cur_slot ? 255 : 120);
    }
    if (APP.copy_on) {                           /* copy track: the source white, the places it can go blinking */
        if (i >= 8)
            return 0;
        if (i == APP.sel)
            return 0xFFFFFF;
        if (APP.copy_pending == i)
            return blink(150) ? 0xFF8A1E : 0x301808;
        return blink(500) ? TRACK_RGB[i] : scale_rgb(TRACK_RGB[i], 40);
    }
    if (APP.page == PG_SONG && i >= 8) {         /* (17 Dec) the SONG page: the step playing's scene white, the
                                                  * scenes with loops lit */
        int s = i - 8;
        if (LP.song.on && LP.song.step >= 0 && LP.song.sc[LP.song.step % LP_SONG_STEPS] == s)
            return 0xFFFFFF;
        return looper_scene_used(s) ? scale_rgb(THEME_RGB[APP.theme % LP_NTHEMES], 90) : 0x060606;
    }
    if (APP.padmode == PM_SCENES && i >= 8) {    /* the scenes: the song's white, the one coming blinking with the
                                                  * beat, the others lit if they have loops; a track pad held: its */
        int s = i - 8;
        uint32_t ac = THEME_RGB[APP.theme % LP_NTHEMES];
        if (APP.hold_trk >= 0) {
            int h = APP.hold_trk;
            uint32_t c = TRACK_RGB[h];
            if (LP.sc[h].next == s)
                return blink(200) ? c : scale_rgb(c, 50);
            if (LP.sc[h].cur == s)
                return looper_track_scene_used(h, s) ? 0xFFFFFF : scale_rgb(c, 150);
            return looper_track_scene_used(h, s) ? scale_rgb(c, 110) : 0x060606;
        }
        if (LP.scene_next == s)
            return beat_blink(1) ? ac : scale_rgb(ac, 50);
        if (LP.scene == s)
            return looper_scene_used(s) ? 0xFFFFFF : scale_rgb(ac, 150);
        return looper_scene_used(s) ? scale_rgb(ac, 110) : 0x060606;
    }
    if (APP.padmode == PM_PLAY) {                /* play mode: the sound being edited lit */
        uint32_t c = TRACK_RGB[APP.sel];
        int n = i < 8 ? i + 8 : i - 8;
        if (synth_engine(APP.sel) == ENG_DRUMS && n == synth_edit_slot(APP.sel))
            return 0xFFFFFF;
        return scale_rgb(c, n < 8 ? 200 : 110);
    }
    t = &LP.t[i & 7];
    if (i < 8) {
        uint32_t c = TRACK_RGB[i];
        if (t->state == TS_ARMED)
            return blink(400) ? c : scale_rgb(c, 40);
        if (t->state == TS_REC || (t->state == TS_PLAY && t->od)) {
            uint32_t rc = t->od ? 0xFF8A1E : 0xFF2020;
            if (t->state == TS_REC && t->close_at != 0x7fffffff)
                return blink(250) ? rc : scale_rgb(rc, 60);
            return rc;
        }
        if (looper_has_loop(t))
            return t->muted ? scale_rgb(c, 30) : (i == APP.sel ? 0xFFFFFF : c);
        return i == APP.sel ? scale_rgb(c, 140) : scale_rgb(c, 26);
    }
    if (!looper_has_loop(t))
        return 0;
    return t->muted ? scale_rgb(TRACK_RGB[i & 7], 24) : scale_rgb(TRACK_RGB[i & 7], 200);
}

int loupe_led(int b)
{
    int i, rec = 0, armed = 0;
    for (i = 0; i < LP_NTRK; i++) {
        rec |= looper_recording(&LP.t[i]);
        armed |= LP.t[i].state == TS_ARMED;
    }
    switch (b) {
    case BTN_PLAY: return LP.xport == XP_PLAYING || (LP.xport == XP_COUNTIN && blink(250));
    case BTN_REC: return rec || (armed && blink(400));
    case BTN_CHORD: return LP.met_on;
    case BTN_BT: return APP.shift;
    case BTN_PARA: return APP.page == PG_SOUND || (APP.page == PG_MAIN && APP.edit);
    case BTN_SEQ: return APP.page == PG_LOOP;
    case BTN_GLOBE: return APP.page == PG_GLOBAL || APP.page == PG_SESSION;
    case BTN_PATCH: return APP.page == PG_PATCH || APP.page == PG_SAVEAS;
    case BTN_FX: return synth_fx(FXG_BYPASS) ? blink(800) : APP.page == PG_FX;
    case BTN_ARP: return ARP.s[APP.sel].on || APP.page == PG_ARP;
    case BTN_REPEAT: return ARP.rep_on;
    case BTN_PADBANK: return APP.padmode != PM_LOOPS;
    case BTN_FADERBANK: return APP.fbank;
    case BTN_OCTDN: return oct_led(0);
    case BTN_OCTUP: return oct_led(1);
    default: return 0;
    }
}

/* ------------------------------------------------------------ the Library (5 Dec) --- */
/* what remote.c (the computer's Library page, over USB SysEx) needs of the app */
int app_recording(void) { return recording(); }

/* a slot (or the patch bank: -1) was written from the computer */
void app_slot_written(int s)
{
    if (s >= 0 && s < LP_SLOTS) {
        session_info(s, &APP.slots[s]);
        slot_toast("RECEIVED: SLOT ", s, "");
    } else {
        toast("PATCHES RECEIVED");
    }
    APP.dirty = 1;
}

/* load a slot as the SESSION page does (the audio held first); 0 if empty, recording, or a load is under way */
int app_request_load(int s)
{
    slot_info_t si;
    if (s < 0 || s >= LP_SLOTS || recording() || APP.load_slot >= 0 || APP.load_setup >= 0)
        return 0;
    session_info(s, &si);
    if (!si.used)
        return 0;
    APP.load_slot = (int8_t)s;
    susp_req = 1;
    toast("LOADING...");
    return 1;
}
