/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe on the M-VAVE SMK-37 (Elite, Pro, MKE-P37): the platform. The board layer is Skiff's (firmware/skiff/,
 * GPL-3.0-only: Leo Kuroshita / Hügelton Instruments' Felucca, genkigenki's SMK-37 port, illuminus5's Skiff),
 * taken as it is: the input scan, the screen, the pads' LEDs, the audio codec, USB (MIDI, audio, the update
 * protocol), the TRS jack's MIDI OUT, the flash driver with its guarded ranges, the update entry and loader. This
 * file is what Skiff's main.c, audio.c and storage.c are to Skiff, written for Loupe's core (src/, through
 * loupe_api.h only):
 *
 *   boot      as Skiff's fm1_cstart (watchdog first, RAM set up, guards); a boot guard: two boots in a row that die in
 *             their first 30 s start SAFE MODE (no sound, no core: the screen says so, USB takes an update), and
 *             safe mode failing twice too drops into the chip's boot ROM (UBOOT), as Skiff does at once;
 *   audio     the I2S interrupt renders each half buffer (128 frames) in Loupe's 32-frame blocks; before each block
 *             the MIDI real-time bytes that came in go to the looper (the clock followed to the block), after it
 *             the MIDI Loupe sent leaves when that block plays (USB and the TRS jack: Skiff's timed ring), and the
 *             block goes to the codec (Q15 << 7, Skiff's level) and to USB audio;
 *   inputs    the 10 kHz scan (TIMER5) as Skiff's; every key change is caught there and queued with its velocity;
 *             the main loop turns the queues and the readings into Loupe's input calls (keys, pads and their
 *             pressure, buttons, knobs, faders, the wheels self-calibrating as in Skiff's smk_ui.c);
 *   screen    Loupe draws 40-row bands; each is sent only when it differs from what the panel shows (a hash a
 *             band), one band a loop pass, so the inputs are read every millisecond or so while the SPI sends;
 *             with the computer's Screen page on, the tiles that changed go to it too (mirror.c, over USB SysEx);
 *   storage   Loupe's 9 slots on the flash through Skiff's guarded driver: sessions 0..2 in the stock VM, 3..7 in
 *             USRFLASH (32 KiB each), the settings in the VM's first sector. Never the calibration, never the
 *             stock resources (fm1_flash_map.h refuses them);
 *   updates   Skiff's update entry (the installers' protocol), the UBOOT soft key, and OCTAVE- + OCTAVE+ held 5 s
 *             (the boot ROM: the way to a flash backup once Loupe is installed). */
#define LOUPE_APP 1
#include "fm1_cc.h"
#define FELUCCA_FLASH 1
#define FELUCCA_OTA 1
#define FELUCCA_OTA_DRYRUN 0
#define FELUCCA_CDC 0
#define FELUCCA_UAC 1
#define FELUCCA_UAC_TONE 0
#define FELUCCA_USB_PID 0x0003   /* (pid.codes test id, as Skiff's 0x0001) its own: a computer that met Skiff or Felucca
                                  * on 0x0001 kept their name ("Felucca") for the device; Loupe's comes up fresh */
#define FELUCCA_UART 0           /* the SMK's TRS jack is MIDI OUT (smk_uart_tx.h): no MIDI IN */
#define FELUCCA_CPU2 1           /* two cores: the second renders part of the tracks (4 Dec: voices were ~85 % of the
                                  * load, about 20 voices filled one core) */
#define FM1_CPU1_USED 1
#define FM1_CPU1_HOLD 1          /* and held at boot and before each reset, as Skiff does (fm1_sys.h): a second core
                                  * left running would read the RAM being cleared, or take a vector meant for core 0 */
#define FELUCCA_CAST 0
#ifndef FELUCCA_ID
#define FELUCCA_ID SMK_MODEL "_800"   /* the package identity (tools/build_fw.py passes it) */
#endif
#ifndef LOUPE_VERSION
#define LOUPE_VERSION "DEV"
#endif
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")   /* (core.h's) */
#define HALF_FRAMES 128u         /* the I2S half buffer: 2.9 ms */
#define DAC_TICKS 544u           /* TIMER4 ticks a frame (24 MHz / 44.1 kHz) */
#include <stdint.h>
#include "fm1_time.h"
#include "fm1_sys.h"
#include "fm1_irq.h"
#include "fm1_guard.h"
#include "fm1_cpu1.h"
#include "smk_input.h"
#include "smk_compat.h"
#include "smk_uart_tx.h"
#include "fm1_timer.h"
#include "fm1_audio.h"
#include "fm1_lcd_hw.h"
#include "fm1_xip.h"

/* the boot guard (in RAM that survives a reset; a power-on finds the magic gone). Not static, and volatile: a
 * file-local object lets the compiler assume its zero initial value and fold the magic check away (fm1_irq.h says so of
 * fm1_crash). It did: on the first Elite, the power-on's random RAM read as two failed boots and two failed safe modes,
 * and the very first start went straight into the boot ROM (the boot trail stopped right here, 2026-12-01) */
#define BOOTGUARD_MAGIC 0x4C424731u                    /* "LBG1" */
volatile struct { uint32_t magic, failed, pending, safe; } loupe_bootguard __attribute__((section(".noinit")));
#define bootguard loupe_bootguard
static uint8_t safe_mode;

/* the boot trail, in RAM the boot ROM's mode keeps (read with jl-uboot-tool's memread 0x1c7c000 0x4000): how far each
 * start got, from the first line of fm1_cstart on. Not static, and volatile: nothing may fold or reorder it */
#define TRAIL_MAGIC 0x3152544Cu                        /* "LTR1" */
volatile struct { uint32_t magic, boots, step, max_step, mask_lo, mask_hi, fault_pc, fault_vec, fault_rets, fault_core; }
    loupe_trail __attribute__((section(".noinit")));
#define TRAIL(n) do {                                                                       \
        uint32_t trail_n_ = (n);                                                            \
        loupe_trail.step = trail_n_;                                                        \
        if (trail_n_ > loupe_trail.max_step)                                                \
            loupe_trail.max_step = trail_n_;                                                \
        if (trail_n_ < 32u)                                                                 \
            loupe_trail.mask_lo |= 1u << trail_n_;                                          \
        else                                                                                \
            loupe_trail.mask_hi |= 1u << (trail_n_ & 31u);                                  \
    } while (0)

/* the I2S buffer: two halves of HALF_FRAMES stereo 24-bit words (storage_hw.c silences it before an erase) */
#define HALF_WORDS (HALF_FRAMES * 2u)
static int32_t abuf[2u * HALF_WORDS] __attribute__((aligned(4)));
static volatile uint8_t in_audio;                      /* the audio ISR is running: TIMER5 nests in it */
static volatile uint32_t t5_nested_ticks;

/* what Skiff's update screen calls (ota_hw.c ota_show): drawn as Loupe's full-screen message */
typedef struct { uint8_t big; } loupe_font_t;
static const loupe_font_t AF_M = {1}, AF_S = {0};
#define T_BG 0u
#define T_TEXT 1u
#define T_THEME 2u
static void screen_message(const char *title, const char *line);
static char upd_title[24], upd_line[40];
static void draw_text_box(uint32_t x, uint32_t y, uint32_t w, const loupe_font_t *f, const char *s, uint32_t c,
                          int center)
{
    char *d = f->big ? upd_title : upd_line;
    uint32_t i, n = f->big ? sizeof upd_title : sizeof upd_line;
    (void)x, (void)y, (void)w, (void)c, (void)center;
    for (i = 0; i + 1u < n && s[i]; i++)
        d[i] = s[i];
    d[i] = 0;
    screen_message(upd_title, upd_line);
}

#include "libc.c"
#include "lcd.c"
#include "usb.c"
#include "fm1_flash.h"
#include "storage_hw.c"
#include "ota.c"
#include "ota_hw.c"
#include "loupe_api.h"
#include "loupe.h"
#include "remote.h"
#include "mirror.h"

/* storage.c's (Skiff): USRFLASH is the stock firmware's mapping with its end marker "usrdata"; before the first erase
 * in it the marker's sector goes, so a return to stock rebuilds its factory mapping (fm1_flash_map.h FL_STOCKTAG) */
static int st_stock_tagged(void)
{
    static const uint8_t TAG[8] = {'u', 's', 'r', 'd', 'a', 't', 'a', 0};
    uint8_t t[8];
    uint32_t i;
    if (st_read(FL_STOCKTAG_OFF, t, 8))
        return 0;
    for (i = 0; i < 8u; i++)
        if (t[i] != TAG[i])
            return 0;
    return 1;
}
static void st_stock_release(void)
{
    if (st_stock_tagged())
        st_erase(FL_STOCKTAG_LO);
}
static int st_in_usrflash(uint32_t off) { return off >= FL_SMP_LO && off < FL_SMP_HI; }

/* ------------------------------------------------------------------- screen --- */
#define BAND_H 40u
#define NBANDS (240u / BAND_H)
static uint16_t band_buf[2][240u * BAND_H] __attribute__((section(".pool")));
static uint32_t band_hash[NBANDS];                     /* what the panel shows (0: unknown) */
static int8_t band_next = -1;                          /* the band to draw next, -1 none */
static uint8_t band_flip;

static int lcd_idle(void) { return !lcd_busy || fm1_lcd_done(); }

/* band b into the next buffer; sent when it differs from what the panel has (force: sent anyway) */
static void band_draw(uint32_t b, int force)
{
    uint16_t *p = band_buf[band_flip];
    uint32_t i, h = 2166136261u;
    lcd_sync();                                        /* (the buffer's last transfer, two bands ago) */
    loupe_screen_band(p, (int)(b * BAND_H), (int)BAND_H);
    mirror_band(p, (int)(b * BAND_H), (int)BAND_H);    /* (the Screen page's copy: nothing while it is off) */
    for (i = 0; i < 240u * BAND_H; i++) {              /* the panel takes them high byte first */
        uint16_t c = p[i];
        p[i] = (uint16_t)(c >> 8 | c << 8);
        h = (h ^ c) * 16777619u;
    }
    h |= 1u;
    if (force || h != band_hash[b]) {
        band_hash[b] = h;
        lcd_blit(0, b * BAND_H, 240, BAND_H, p);
        band_flip ^= 1u;
    }
}

/* the whole screen now, waiting for the panel (boot, messages, the crash screen) */
static void screen_now(void)
{
    uint32_t b;
    for (b = 0; b < NBANDS; b++)
        band_draw(b, 1);
    lcd_sync();
    band_next = -1;
    mirror_frame(fm1_ms);
}

static void screen_message(const char *title, const char *line)
{
    loupe_screen_message(title, line);
    screen_now();
}

/* a pass of the main loop: one band, if the panel is free. With the Screen page on (mirror.c), rows whose tiles
 * didn't fit its queue are drawn again once it has room */
static void screen_poll(void)
{
    if (band_next < 0) {
        if (!loupe_screen_dirty()) {
            uint32_t st = mirror_on(fm1_ms) ? mirror_stale() : 0u, r = 0;
            if (!st)
                return;
            while (!(st & 1u << r))
                r++;
            band_next = (int8_t)(r * MR_T / BAND_H);
        } else {
            band_next = 0;
        }
    }
    if (!lcd_idle())
        return;
    band_draw((uint32_t)band_next, 0);
    if (++band_next >= (int8_t)NBANDS) {
        band_next = -1;
        mirror_frame(fm1_ms);                          /* (the Screen page shows it whole, at a steady delay) */
    }
}

/* ------------------------------------------------------------ the plain text --- */
/* 5 x 7 letters drawn with lcd_fill alone, for the crash report and the diagnostic build's start-up steps: they must
 * work before Loupe's own screen code is set up, and without it (the first Elite install crashed before the screen
 * was on, and the old report, drawn by Loupe's renderer, crashed in turn: a reset at once, every time) */
static const char PT_CH[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ:-.+/";
static const uint8_t PT_FONT[sizeof PT_CH - 1u][7] = {     /* rows, bit 4 the left dot */
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},   /* 0 1 */
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},   /* 2 3 */
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},   /* 4 5 */
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},   /* 6 7 */
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},   /* 8 9 */
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},   /* A B */
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E},   /* C D */
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10},   /* E F */
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}, {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},   /* G H */
    {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C},   /* I J */
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}, {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F},   /* K L */
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11},   /* M N */
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},   /* O P */
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}, {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},   /* Q R */
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},   /* S T */
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04},   /* U V */
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}, {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11},   /* W X */
    {0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F},   /* Y Z */
    {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}, {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00},   /* : - */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}, {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00},   /* . + */
    {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10},                                                /* / */
};
#define PT_INK 0xFFFFu
#define PT_CRASH_BG 0x8000u               /* dark red */
#define PT_DIAG_BG 0x0010u                /* dark blue */
#define PT_DIAG_INK 0xFFE0u               /* yellow */
static uint8_t lcd_up;                    /* lcd_init has run this boot */

static void pt_text(uint32_t x, uint32_t y, uint32_t s, uint16_t c, const char *t)   /* a dot s x s px */
{
    uint32_t k, r, i, b;
    for (; *t && x + 5u * s <= 240u; t++, x += 6u * s) {
        for (k = 0; PT_CH[k] && PT_CH[k] != *t; k++)
            ;
        if (!PT_CH[k])
            continue;                                   /* a space, or a letter the font lacks */
        for (r = 0; r < 7u; r++)
            for (i = 0; i < 5u; i = b) {                /* each run of dots in the row: one fill */
                for (; i < 5u && !(PT_FONT[k][r] >> (4u - i) & 1u); i++)
                    ;
                for (b = i; b < 5u && (PT_FONT[k][r] >> (4u - b) & 1u); b++)
                    ;
                if (b > i)
                    lcd_fill(x + i * s, y + r * s, (b - i) * s, s, c);
            }
    }
}

static void hex8(char *b, uint32_t v)
{
    uint32_t i;
    for (i = 0; i < 8u; i++)
        b[i] = "0123456789ABCDEF"[(v >> (28u - 4u * i)) & 15u];
    b[8] = 0;
}

static void pt_hex1(uint32_t x, uint32_t y, const char *label, uint32_t v)   /* the same, one dot a pixel */
{
    char b[24];
    uint32_t i = 0;
    while (label[i] && i < 8u) {
        b[i] = label[i];
        i++;
    }
    b[i++] = ' ';
    hex8(b + i, v);
    pt_text(x, y, 1, PT_INK, b);
}

static void pt_hex(uint32_t y, const char *label, uint32_t v)   /* "LABEL 0123ABCD", two dots a pixel */
{
    char b[24];
    uint32_t i = 0;
    while (label[i] && i < 12u) {
        b[i] = label[i];
        i++;
    }
    b[i++] = ' ';
    hex8(b + i, v);
    pt_text(6, y, 2, PT_INK, b);
}

/* ------------------------------------------------------- the diagnostic build --- */
/* LOUPE_DIAG (tools/build_fw.py --diag): the screen goes on first thing, and each start-up step is shown before it
 * runs, so a photo of the screen says where a start stops; the crash report then shows that step too */
#ifndef LOUPE_DIAG
#define LOUPE_DIAG 0
#endif
static uint8_t diag_step;
static uint8_t boot_c1;                   /* the second core was running when Loupe started (then held) */
#if LOUPE_DIAG
static void diag_show(uint32_t step, const char *what)
{
    char b[8] = "STEP ";
    diag_step = (uint8_t)step;
    b[5] = (char)('0' + step / 10u);
    b[6] = (char)('0' + step % 10u);
    b[7] = 0;
    fm1_wdt_feed();
    lcd_fill(0, 60, 240, 110, PT_DIAG_BG);
    pt_text(36, 70, 4, PT_DIAG_INK, b);
    pt_text(6, 120, 2, PT_INK, what);
    lcd_sync();
}
static void diag_begin(uint32_t p3, uint32_t src)
{
    char b[24] = "RESET ";
    lcd_init();
    lcd_up = 1;
    lcd_fill(0, 0, 240, 240, PT_DIAG_BG);
    pt_text(48, 12, 3, PT_INK, "LOUPE");
    pt_text(48, 40, 1, PT_INK, "DIAGNOSTIC BUILD");
    hex8(b + 6, p3 << 24 | (src & 0xFFFFFFu));         /* P3's reset source, then RST_SRC's low bits */
    pt_text(6, 182, 2, PT_INK, b);
    pt_text(6, 204, 2, boot_c1 ? 0xF800u : PT_INK, boot_c1 ? "CORE 2 WAS ON" : "CORE 2 OFF");
    lcd_sync();
}
#define DIAG(step, what) do { TRAIL(20u + (step)); diag_show((step), (what)); } while (0)
#else
#define DIAG(step, what) do { TRAIL(20u + (step)); diag_step = (uint8_t)(step); } while (0)   /* (no drawing) */
#endif

/* ---------------------------------------------------------------- the crash --- */
/* drawn with the plain letters only (never Loupe's renderer, which may be what crashed or not be set up yet); the
 * screen is set up here if the crash came before it. Then a reset: the boot guard counts a crash in the first 30 s,
 * and after a few the chip's boot mode follows (the way to put a firmware back) */
static void fm1_fault(const fm1_crash_t *c)
{
    uint32_t t0, i, wait_ms = 20000u;                   /* (time for a photo; 5 s was too short, 4 Dec) */
    loupe_trail.fault_pc = c->pc;
    loupe_trail.fault_vec = c->vec;
    loupe_trail.fault_rets = c->rets;
    loupe_trail.fault_core = c->core;
    TRAIL(60u);
    fm1_audio_stop();
    TRAIL(61u);
    if (!lcd_up) {
        lcd_init();
        lcd_up = 1;
    } else {
        lcd_wake_now();
    }
    TRAIL(62u);
    {   /* two pages, 4 s each, for 20 s (a photo of each): what it was doing, then its registers and the cores */
        uint32_t page, k;
        for (page = 0; page < 5u; page++) {
            lcd_fill(0, 0, 240, 240, PT_CRASH_BG);
            if (!(page & 1u)) {
                pt_text(6, 6, 2, PT_INK, "LOUPE CRASHED");
                pt_text(186, 6, 2, PT_INK, c->core ? "C2" : "C1");     /* which core */
                pt_hex(30, boot_c1 ? "STEP C2" : "STEP", diag_step);
                pt_hex(48, "V", c->vec);
                pt_hex(66, "PC", c->pc);
                pt_hex(84, "RT", c->rets);
                pt_hex(102, "SP", c->sp);
                pt_hex(120, "EM", c->emu);
                pt_hex(138, "DB", c->dbg);
                for (i = 0; i < 4u; i++) {
                    char lab[3] = {'E', (char)('0' + i), 0};
                    pt_hex(156 + 18u * i, lab, c->etm[i]);
                }
            } else {
                static const char *const RN[16] = {"R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9",
                                                   "R10", "R11", "R12", "R13", "R14", "R15"};
                pt_text(6, 4, 2, PT_INK, "CRASH 2/2");
                for (k = 0; k < 16u; k++)
                    pt_hex1(6, 26u + 11u * k, RN[k], c->r[k]);
                pt_hex1(6, 26u + 11u * 16u, "RETE", c->rete);
                pt_hex1(6, 26u + 11u * 17u, "RETX", c->retx);
                pt_hex1(6, 26u + 11u * 18u, "PSR", c->psr);
                pt_hex1(126, 26u, "USP", c->usp);
                pt_hex1(126, 37u, "SSP", c->ssp);
                pt_hex1(126, 48u, "UP MS", c->uptime_ms);
                pt_hex1(126, 59u, "ICFG", c->icfg);
                pt_hex1(126, 70u, "VEC11", c->vec_audio);               /* the audio interrupt's entry */
                pt_hex1(126, 81u, "VEC63", c->vec_t5);                  /* the key scan's */
                pt_hex1(126, 92u, "C1 JOB", fm1_c1_mb.job);
                pt_hex1(126, 103u, "C1 DONE", fm1_c1_mb.done);
                pt_hex1(126, 114u, "C1 BAD", fm1_c1_mb.bad);
                pt_hex1(126, 125u, "C1 STK", fm1_cpu1_stack_used());
                pt_hex1(126, 136u, "C1 GAVE", fm1_c1_gave_up);
                pt_hex1(126, 147u, "IN AUD", in_audio);
                pt_hex1(126, 158u, "T5 NEST", t5_nested_ticks);
                pt_hex1(126, 169u, "COUNT", c->count);
            }
            lcd_sync();
            t0 = fm1_ticks();
            while ((uint32_t)(fm1_ticks() - t0) < (wait_ms / 5u) * 1000u * FM1_TICKS_PER_US)
                fm1_wdt_feed();
        }
    }
    fm1_reboot();
}

/* -------------------------------------------------------------------- MIDI --- */
/* MIDI in: usb.c's ring (USB-MIDI packets, filled by usb_poll) is emptied by the audio interrupt before each block: the
 * real-time bytes to the looper there, the rest through this ring to the main loop (loupe_midi_in) */
#define MAINQ 64u
static uint32_t mainq[MAINQ];
static volatile uint32_t mq_w, mq_r;

static void midi_in_drain(void)                        /* audio context */
{
    while (mi_r != mi_w) {
        uint32_t pkt = midi_in_q[mi_r % MQ], cin = pkt & 15u, b0 = (pkt >> 8) & 255u;
        RING_PUBLISH();
        mi_r++;
        if (cin == 0xFu && b0 >= 0xF8u) {
            loupe_audio_rt(LP_PORT_USB, (int)b0);
        } else if (cin >= 0x8u && cin <= 0xEu && mq_w - mq_r < MAINQ) {
            mainq[mq_w % MAINQ] = pkt;
            RING_PUBLISH();
            mq_w++;
        }
    }
    if (midi_in_overflow) {                            /* (a broken stream: what it held is gone) */
        mi_r = mi_w;
        midi_in_overflow = 0;
    }
}

static void midi_in_main(void)                         /* main loop */
{
    while (mq_r != mq_w) {
        uint32_t pkt = mainq[mq_r % MAINQ], cin = pkt & 15u;
        uint8_t m[3] = {(uint8_t)(pkt >> 8), (uint8_t)(pkt >> 16), (uint8_t)(pkt >> 24)};
        RING_PUBLISH();
        mq_r++;
        loupe_midi_in(m, cin == 0xCu || cin == 0xDu ? 2 : 3);
    }
}

/* MIDI out: what the block just rendered sent, due when the block plays (USB, and the TRS jack: usb.c mo) */
static void midi_out_drain(uint32_t due)               /* audio context */
{
    uint8_t b[48];
    int n = loupe_midi_out(b, (int)sizeof b), i = 0;
    while (i < n) {
        uint32_t st = b[i], len = st >= 0xF8u ? 1u : (st & 0xF0u) == 0xC0u || (st & 0xF0u) == 0xD0u ? 2u : 3u, pkt;
        if ((uint32_t)i + len > (uint32_t)n)
            break;
        pkt = (st >= 0xF0u ? 0xFu : st >> 4) | st << 8;
        if (len > 1u)
            pkt |= (uint32_t)b[i + 1] << 16;
        if (len > 2u)
            pkt |= (uint32_t)b[i + 2] << 24;
        mo_put(pkt, due);
        i += (int)len;
    }
}

/* -------------------------------------------------------------------- audio --- */
static const uint8_t dac_lo0[2u * LP_BLOCK];            /* (uac_tap's 7 bits below Q15: Loupe has none) */
static volatile uint32_t audio_load_q8;                 /* the render's share of a half, x256 (IIR) */

void fm1_alnk0_irq(void)                                /* via isr_alnk0 (hal/fm1_isr.S) */
{
    uint8_t p;
    uint32_t t0;
    in_audio = 1;                                       /* first: TIMER5 nests from here on */
    p = fm1_audio_pending();
    t0 = fm1_ticks();
    t5_nested_ticks = 0;
    fm1_audio_ack_aux(p);
    if (p & FM1_AUDIO_HALF) {
        uint32_t half = fm1_audio_free_half(), b, i, us;
        int32_t *o = &abuf[half * HALF_WORDS];
        uac_render_start();
        for (b = 0; b < HALF_FRAMES; b += LP_BLOCK) {
            int16_t pcm[2u * LP_BLOCK], dry[2u * LP_BLOCK];
            int32_t *w = o + 2u * b;
            uint32_t due = t0 + (HALF_FRAMES + b) * DAC_TICKS;   /* when this block plays */
            mo.tick = due;
            midi_in_drain();
            loupe_audio_dry(pcm, dry, (int)LP_BLOCK);
            midi_out_drain(due);
            for (i = 0; i < 2u * LP_BLOCK; i++)
                w[i] = dry[i];
            uac_tap(w, dac_lo0, LP_BLOCK);                 /* USB audio: the output without the metronome (12 Dec) */
            for (i = 0; i < 2u * LP_BLOCK; i++)
                w[i] = pcm[i] * 128;                       /* Q15 -> 24 bit, Skiff's level */
        }
        fm1_audio_ack_half();
        loupe_scan_ticks(t5_nested_ticks);                 /* (the CPU page: the key scan inside the render) */
        us = (fm1_ticks() - t0 - t5_nested_ticks) / FM1_TICKS_PER_US;
        audio_load_q8 = (audio_load_q8 * 31u + us * 256u / (HALF_FRAMES * 1000000u / 44100u)) / 32u;
    }
    in_audio = 0;
}
extern void isr_alnk0(void);

/* ------------------------------------------------------------------- inputs --- */
/* every key change, caught by the scan as it happens: key << 8 | velocity (0: let go) */
#define KEYQ 64u
static uint16_t keyq[KEYQ];
static volatile uint8_t kq_w, kq_r;
static uint64_t keys_seen;

static void key_watch(void)                            /* TIMER5, after the scan */
{
    uint64_t now = fm1_in.keys, ch = now ^ keys_seen;
    uint32_t k;
    if (!ch)
        return;
    for (k = 0; k < FM1_NKEY; k++)
        if ((ch >> k) & 1u) {
            uint32_t on = (uint32_t)(now >> k) & 1u;
            if ((uint8_t)(kq_w + 1u) % KEYQ != kq_r) {
                keyq[kq_w] = (uint16_t)(k << 8 | (on ? fm1_in.key_vel[k] : 0u));
                kq_w = (uint8_t)((kq_w + 1u) % KEYQ);
            }
        }
    keys_seen = now;
}

void fm1_timer5_irq(void)                               /* 10 kHz: the scan, the clock, USB (Skiff's main.c) */
{
    static uint32_t sub, owed, last, acc;
    uint32_t t0 = fm1_ticks(), usb_due = sub % 5u == 0u;
    fm1_timer5_ack();
    mo.now = t0;
    fm1_input_tick();
    key_watch();
    mo_trs(t0);                                         /* the TRS jack: the MIDI due */
    smk_uart_tx_tick();
    acc += t0 - last;
    last = t0;
    while (acc >= 1000u * FM1_TICKS_PER_US) {
        acc -= 1000u * FM1_TICKS_PER_US;
        fm1_ms++;
    }
    if (usb_due)
        owed |= 1u;                                     /* 2 kHz: all USB traffic */
    if (++sub == 10u)
        sub = 0;
    if (in_audio) {                                     /* nested in a render: what can't wait for it */
        if (usb_due) {
            uac_service();
            if (usb.up && usb.config)
                ep1_tx();
        }
        t5_nested_ticks += fm1_ticks() - t0;
        return;
    }
    if (owed & 1u)
        usb_poll();
    owed = 0;
}
extern void isr_timer5(void);

/* the wheels, self-calibrating (Skiff's smk_ui.c smk_wheels, after genkigenki's layer: the pitch wheel's rest is its
 * centre, taken at power-on and followed while it rests; each range grows to what it reached; up = lower raw) */
static void wheels_poll(void)
{
    enum { DEAD = 12, SPAN0 = 80, MOD_LO = 485, MOD_HI = 615 };
    static int32_t pc, plo, phi, mlo, mhi, rest, sb = 0, sm = 0;
    int32_t p = fm1_in.wheel[0], m = fm1_in.wheel[1], d, b, mw;
    if (!p || !m)
        return;                                         /* (no reading yet) */
    if (!pc) {
        pc = p;
        plo = p - SPAN0;
        phi = p + SPAN0;
        mlo = m < MOD_LO ? m : MOD_LO;
        mhi = m > MOD_HI ? m : MOD_HI;
    }
    plo = p < plo ? p : plo;
    phi = p > phi ? p : phi;
    mlo = m < mlo ? m : mlo;
    mhi = m > mhi ? m : mhi;
    d = p - pc;
    if (d > -DEAD && d < DEAD) {
        b = 0;
        if (++rest > 200) {                             /* resting: the centre follows a slow drift */
            pc += d > 0 ? 1 : d < 0 ? -1 : 0;
            rest = 0;
        }
    } else {
        rest = 0;
        b = d > 0 ? (d - DEAD) * 8191 / (phi - pc - DEAD > 1 ? phi - pc - DEAD : 1)
                  : (d + DEAD) * 8192 / (pc - plo - DEAD > 1 ? pc - plo - DEAD : 1);
        b = lp_clamp(b, -8192, 8191);
    }
    mw = mhi - m <= DEAD ? 0 : lp_clamp((mhi - m - DEAD) * 127 / (mhi - mlo - DEAD > 1 ? mhi - mlo - DEAD : 1), 0, 127);
    if (b != sb) {
        loupe_wheel(0, b + 8192);
        sb = b;
    }
    if (mw != sm) {
        loupe_wheel(1, mw);
        sm = mw;
    }
}

/* (17 Dec) the sustain pedal (mux C address 6, raw 0..1023): its rest, taken after power-up (and again when the GLOBE
 * page turns the pedal on), is up, whichever way the pedal is wired (normally open or closed); a third of the range
 * away from it: down; back within a sixth: up */
static void pedal_poll(void)
{
    static int32_t rest = -1, acc;
    static uint8_t n, down;
    int32_t p = fm1_in.pedal, d;
    if (loupe_pedal_relearn()) {
        rest = -1;
        n = 0;
        acc = 0;
        if (down) {
            down = 0;
            loupe_pedal(0);
        }
    }
    if (fm1_ms < 400u)                                  /* (the inputs' first scans) */
        return;
    if (rest < 0) {                                     /* the rest: 16 readings */
        acc += p;
        if (++n == 16)
            rest = acc / 16;
        return;
    }
    d = p > rest ? p - rest : rest - p;
    if (!down && d > 340) {
        down = 1;
        loupe_pedal(1);
    } else if (down && d < 170) {
        down = 0;
        loupe_pedal(0);
    }
}

static uint8_t fader_seen[4], press_seen[SMK_NPAD];
static uint32_t press_at;

static void inputs_poll(void)
{
    uint32_t pressed, released, i;
    int32_t v;
    while (kq_r != kq_w) {                              /* keys */
        uint32_t e = keyq[kq_r];
        kq_r = (uint8_t)((kq_r + 1u) % KEYQ);
        if (e & 255u)
            loupe_key((int)(e >> 8), (int)smk_vel(e & 255u), 1);
        else
            loupe_key((int)(e >> 8), 0, 0);
    }
    while ((v = smk_padq_take()) >= 0) {                /* pads (smk_pad_steps: each press comes here) */
        uint32_t pad = (uint32_t)v >> 8, vel = (uint32_t)v & 255u;
        loupe_pad((int)pad, vel ? (int)smk_vel(vel) : 0, vel != 0);
        press_seen[pad & 15u] = 0;
    }
    if (fm1_ms - press_at >= 10u) {                     /* the pads' pressure, 100 a second at most */
        press_at = fm1_ms;
        for (i = 0; i < SMK_NPAD; i++) {
            uint8_t pr = (fm1_in.pad_st[i] & 0x80u) ? fm1_in.pad_press[i] : 0u;
            if (pr != press_seen[i]) {
                press_seen[i] = pr;
                if (pr)
                    loupe_pad_pressure((int)i, pr);
            }
        }
    }
    pressed = fm1_input_edges(&released);              /* buttons */
    for (i = 0; i < FM1_NBTN; i++) {
        if ((pressed >> i) & 1u)
            loupe_button((int)i, 1);
        if ((released >> i) & 1u)
            loupe_button((int)i, 0);
    }
    for (i = 0; i < FM1_NENC; i++) {                   /* knobs */
        int32_t d = fm1_enc_take(i);
        if (d)
            loupe_knob((int)i, (int)d);
    }
    for (i = 0; i < 4u; i++)                           /* faders */
        if (fm1_in.fader[i] != fader_seen[i]) {
            fader_seen[i] = fm1_in.fader[i];
            loupe_fader((int)i, fader_seen[i]);
        }
    wheels_poll();
    pedal_poll();
}

static void leds_poll(void)
{
    uint32_t i;
    for (i = 0; i < FM1_NBTN; i++)
        fm1_led[i] = (uint8_t)loupe_led((int)i);
    fm1_led[18] = 0;                                   /* (SEQ PLAY's red: unused) */
    for (i = 0; i < SMK_NPAD; i++) {
        uint32_t c = loupe_pad_rgb((int)i);            /* (at half: the LEDs are bright) */
        padled_set(i, (uint8_t)(((c >> 16) & 255u) >> 1), (uint8_t)(((c >> 8) & 255u) >> 1), (uint8_t)((c & 255u) >> 1));
    }
}

/* ------------------------------------------------------------------ storage --- */
/* Loupe's slots on the flash (loupe_api.h loupe_store_*): 32 KiB a session, sessions 0..2 in the stock VM after the
 * settings' sector, 3..7 in USRFLASH; the settings (slot 8) one sector; the user patch bank (slot 9, 5 Dec) the sector
 * after session 2 (FL_DATA had 20 KiB free there). Written from its start, each sector erased
 * as the write reaches it; read through IRQ-off windows (storage_hw.c) */
#define SLOT_LEN 0x8000u
static uint32_t slot_base(int s)
{
    return s == LP_SETTINGS_SLOT ? FL_DATA_LO : s == LP_PATCH_SLOT ? FL_DATA_LO + 0x1000u + 3u * SLOT_LEN
           : s == LP_AUTO_SLOT ? FL_DATA_LO + 0x2000u + 3u * SLOT_LEN   /* (17 Dec) the last jam, after the patch bank */
           : s < 3 ? FL_DATA_LO + 0x1000u + (uint32_t)s * SLOT_LEN : FL_SMP_LO + (uint32_t)(s - 3) * SLOT_LEN;
}
_Static_assert(FL_DATA_LO + 0x1000u + 3u * SLOT_LEN + 0x1000u <= FL_DATA_HI, "the user patch bank inside Loupe's data area");
_Static_assert(FL_DATA_LO + 0x2000u + 3u * SLOT_LEN + LP_AUTO_LEN <= FL_DATA_HI, "the last jam inside Loupe's data area");
_Static_assert(FL_DATA_LO + 0x1000u + 3u * SLOT_LEN <= FL_DATA_HI, "sessions 0..2 inside Loupe's data area");
_Static_assert(FL_SMP_LO + 5u * SLOT_LEN <= FL_SMP_HI, "sessions 3..7 inside USRFLASH");
static struct {
    int8_t slot;
    uint8_t write, ok;
    uint32_t base, len, pos, erased;                    /* erased: bytes from the start ready to program */
} sio = {-1, 0, 0, 0, 0, 0, 0};

int loupe_store_open(int slot, int write)
{
    uint8_t m[4];
    if (!flash_ok || slot < 0 || slot > LP_AUTO_SLOT)
        return 0;
    sio.slot = (int8_t)slot;
    sio.write = (uint8_t)(write != 0);
    sio.ok = 1;
    sio.base = slot_base(slot);
    sio.len = slot == LP_SETTINGS_SLOT || slot == LP_PATCH_SLOT ? 0x1000u : slot == LP_AUTO_SLOT ? LP_AUTO_LEN : SLOT_LEN;
    sio.pos = sio.erased = 0;
    if (write)
        return 1;
    if (st_read(sio.base, m, 4) || (m[0] & m[1] & m[2] & m[3]) == 0xFFu) {
        sio.slot = -1;
        return 0;                                       /* erased: an empty slot */
    }
    return 1;
}

int loupe_store_io(uint8_t *buf, int n)
{
    uint32_t k;
    if (sio.slot < 0 || n <= 0)
        return 0;
    fm1_wdt_feed();
    if (sio.write) {
        if (!sio.ok || sio.pos + (uint32_t)n > sio.len) {
            sio.ok = 0;                                 /* (a session too big for its slot) */
            return 0;
        }
        while (sio.erased < sio.pos + (uint32_t)n) {
            if (st_erase(sio.base + sio.erased)) {
                sio.ok = 0;
                return 0;
            }
            sio.erased += 0x1000u;
            fm1_wdt_feed();
        }
        if (st_prog(sio.base + sio.pos, buf, (uint32_t)n)) {
            sio.ok = 0;
            return 0;
        }
        sio.pos += (uint32_t)n;
        return n;
    }
    k = sio.len - sio.pos < (uint32_t)n ? sio.len - sio.pos : (uint32_t)n;
    if (k && st_read(sio.base + sio.pos, buf, k))
        return 0;
    sio.pos += k;
    return (int)k;
}

void loupe_store_close(int commit)
{
    if (sio.slot >= 0 && sio.write && (!commit || !sio.ok || sio.pos == 0u))
        st_erase(sio.base);                             /* deleted (nothing written), or a write cut short: the
                                                         * first sector goes, the slot reads as empty */
    sio.slot = -1;
}

/* ---------------------------------------------------------------- the loop --- */
static void enter_uboot(const char *why)
{
    fm1_audio_stop();
    screen_message("UPDATE MODE", why);
    fm1_delay_ms(20);
    usb_detach();
    fm1_delay_ms(30);
    bootguard.pending = 0;                              /* intentional: not a failed boot */
    fm1_enter_uboot();
}

/* a Library reply (without F0/F7) out as SysEx */
static void remote_send(const uint8_t *m, int n)
{
    static uint8_t b[400];
    int i;
    if (n <= 0 || n + 2 > (int)sizeof b)
        return;
    b[0] = 0xF0;
    for (i = 0; i < n; i++)
        b[1 + i] = m[i];
    b[n + 1] = 0xF7;
    (void)ota_wire_send(b, (uint32_t)n + 2u);
}

/* the Screen page's tiles (mirror.c, 5 Dec): a frame whenever the SysEx queue is empty (a frame is 60 packets, the
 * queue 64: it goes in whole, never waits, and the MIDI OUT notes queued meanwhile go between frames) */
static void mirror_pump(void)
{
    uint8_t f[RM_SCREEN_FRAME];
    int n;
    if (!usb.config || so_w != so_r || sx_busy || !mirror_on(fm1_ms))
        return;
    n = remote_screen_frame(f);
    if (n > 0)
        remote_send(f, n);
}

/* a track's loop on its way to the laptop (remote.c), a frame when the queue is empty */
static void track_pump(void)
{
    uint8_t f[RM_SCREEN_FRAME];
    int n;
    if (!usb.config || so_w != so_r || sx_busy)
        return;
    n = remote_track_frame(f);
    if (n > 0)
        remote_send(f, n);
}

/* what every pass checks: the watchdog, USB, the update protocol, the boot ROM's ways in */
static void system_poll(void)
{
    static uint32_t both_at;
    static uint8_t counting;
    uint32_t both = 1u << FM1_BTN_OCT_DOWN | 1u << FM1_BTN_OCT_UP;
    fm1_wdt_feed();
    usb_retry(fm1_ms);
    if (fm1_ms > 30000u && bootguard.pending) {        /* 30 s up: this boot is a good one */
        bootguard.pending = 0;
        bootguard.failed = 0;
        if (!safe_mode)
            bootguard.safe = 0;
    }
    if ((fm1_in.buttons & both) != both) {             /* OCTAVE- + OCTAVE+ held 5 s: the boot ROM (a countdown
                                                        * from 2 s; letting go cancels it) */
        if (counting) {
            counting = 0;
            screen_message(0, 0);
            if (safe_mode)
                screen_message("SAFE MODE", "INSTALL A FIRMWARE OVER USB");
            else
                screen_now();
        }
        both_at = fm1_ms;
    } else if (fm1_ms - both_at > 5000u) {
        enter_uboot("BOOT ROM (OCT- + OCT+)");
    } else if (fm1_ms - both_at > 2000u) {
        static const char *const N[4] = {"", "1", "2", "3"};
        uint32_t left = (5000u - (fm1_ms - both_at) + 999u) / 1000u;
        if (left != counting) {
            counting = (uint8_t)left;
            screen_message(N[left & 3u], "KEEP HOLDING: UPDATE MODE");
        }
    }
    {   /* the Library page (src/remote.c, 5 Dec): a frame of ours is answered here, any other is the installers' */
        const uint8_t *fp;
        uint32_t fn;
        if (ota_frame_get(&fp, &fn) && fn >= 5u && fn <= 640u && fp[0] == 0x7Du && fp[1] == 0x4Cu && fp[2] == 0x50u) {
            static uint8_t f[640];
            uint32_t i;
            for (i = 0; i < fn; i++)
                f[i] = fp[i];
            ota_frame_done();
            remote_frame(f, (int)fn, remote_send);
        }
    }
    ota_service();                                      /* the installers' handshake */
    if (usb.ota_req) {                                  /* an update: the package pulled and checked, the loader
                                                         * staged; returns only if nothing was committed */
        usb.ota_req = 0;
        if (flash_ok)
            ota_session();
        screen_message(0, 0);
        if (safe_mode)
            screen_message("SAFE MODE", "INSTALL A FIRMWARE OVER USB");
        else
            screen_now();
    }
    if (usb.uboot_req)                                  /* the soft key, F0 22 24 35 7D F7 */
        enter_uboot("BOOT ROM (USB)");
}

/* the second core (hal/fm1_cpu1.h, from X0X, Melodee, Jangada, as Felucca 1.6.1 and Skiff 1.3): started once the
 * guards are on, the PC limits open while it boots through the ROM, then on again. It renders a share of the tracks
 * inside the audio interrupt (synth.c); a unit that misreads a job, or a job that stalls, holds it: one core */
static int c1_run(void (*fn)(uint32_t), uint32_t arg) { return fm1_cpu1_run(fn, arg); }
static int c1_wait(void) { return fm1_cpu1_wait(); }

static void second_core_start(void)
{
    int ok;
    fm1_guard_unlock_top();                             /* (its entry word, 0x01C7FFF8) */
    fm1_guard_pc_open();
    ok = fm1_cpu1_start() == 0;
    fm1_guard_enable(FM1_GUARD_PC);
    fm1_guard_c1_walls();                               /* core 0's stacks and the RAM code: not the second core's */
    if (ok)
        loupe_second_core(c1_run, c1_wait);
}

/* two boots in a row died early: no sound, no core, only what an update needs */
static void safe_loop(void)
{
    screen_message("SAFE MODE", "INSTALL A FIRMWARE OVER USB");
    usb_start();
    smk_uart_tx_init();
    fm1_timer5_start(isr_timer5, 4);
    fm1_guard_lock_top();
    fm1_irq_enable_all();
    for (;;)
        system_poll();
}

static void loupe_main(void)
{
    uint32_t f, load_at = 0;
    DIAG(2, "FLASH ID");
    f = irq_save();
    flash_ok = FL_JEDEC_OK(FL_FAR(fl_jedec_ram)());     /* the SMK-37's part: else no storage, no updates here */
    irq_restore(f);
    if (flash_ok) {
        DIAG(3, "FLASH WINDOW");
        fl_plain_window_init();                         /* (the trim and the stores read as plain text) */
        DIAG(4, "UPDATE CLEANUP");
        ota_boot_cleanup();                             /* a staging area an update left */
    }
    DIAG(5, flash_ok ? "SCREEN" : "SCREEN - NO FLASH ID");
    if (!LOUPE_DIAG) {                                  /* (the diagnostic build has it on already) */
        lcd_init();
        lcd_up = 1;
    }
    DIAG(6, "INPUT");
    fm1_input_init();
    DIAG(7, "CALIBRATION READ");
    if (flash_ok)
        smk_trim_load(fm1_xip_ptr(SMK_TRIM_FLASH));     /* the unit's key and pad curves (USRTRIM: read only) */
    smk_pad_steps = 1;                                  /* every pad press comes to Loupe (smk_padq) */
    if (safe_mode) {
        DIAG(8, "SAFE MODE");
        safe_loop();
        return;
    }
    DIAG(9, "FIRST MESSAGE");                           /* (the screen stays dark until the start screen) */
    DIAG(10, "CORE INIT");
    loupe_set_caps(LP_CAP_NO_TRS_IN);
    loupe_init();                                       /* (reads the settings from the flash) */
    loupe_set_caps(LP_CAP_NO_TRS_IN);
    if (!LOUPE_DIAG) {                                  /* the start screen's first frame (empty lanes, in the
                                                         * theme's colours); it plays from the main loop's start */
        loupe_splash();
        screen_now();
    }
    loupe_set_rails(930u + 30u * fm1_rails[3], 930u + 30u * fm1_rails[1]);   /* the core supply, now and as found */
    if (loupe_trail.fault_pc)                           /* a crash since power-on: the CPU page shows where */
        loupe_set_fault((int)loupe_trail.fault_core, loupe_trail.fault_vec, loupe_trail.fault_pc, loupe_trail.fault_rets);
    {
        uint32_t i;
        for (i = 0; i < 2u * HALF_WORDS; i++)
            abuf[i] = 0;
    }
    DIAG(11, "SECOND CORE");
    second_core_start();
    DIAG(11, "AUDIO");
    fm1_audio_init(abuf, HALF_WORDS, isr_alnk0, 3);
    DIAG(12, "USB");
    usb_start();
    DIAG(13, "MIDI OUT JACK");
    smk_uart_tx_init();                                 /* the TRS jack: MIDI OUT */
    DIAG(14, "TIMER");
    fm1_timer5_start(isr_timer5, 4);                    /* above the audio: the scan nests into a render */
    fm1_guard_lock_top();
    DIAG(15, "INTERRUPTS ON");
    fm1_irq_enable_all();
    DIAG(16, "SPLASH");
    fm1_delay_ms(LOUPE_DIAG ? 2000u : 300u);           /* (the faders and wheels settle) */
    DIAG(17, "FIRST DRAW");
    {
        uint32_t i;
        for (i = 0; i < 4u; i++)
            fader_seen[i] = fm1_in.fader[i];           /* (the faders where they are: no jump at start) */
        fm1_input_edges(&i);                           /* (presses during the splash: dropped) */
        kq_r = kq_w;
        keys_seen = fm1_in.keys;
    }
    screen_message(0, 0);
    screen_now();
    diag_step = 18u;                                    /* (the step a crash report from the main loop says) */
    for (;;) {
        system_poll();
        inputs_poll();
        midi_in_main();
        loupe_control(fm1_ms);
        if (fm1_ms - load_at >= 500u) {                 /* the CPU readout (GLOBE page) */
            load_at = fm1_ms;
            loupe_set_load((int)((audio_load_q8 * 100u + 128u) >> 8) + 1);
            {   /* the USB audio: a computer reading it (packets taken since the last look) at its rate */
                static uint32_t pk0;
                uint32_t pk = uac.pkts;
                loupe_set_usb_audio(usb.config && uac.alt && uac.flowing && pk != pk0 ? (uac.r48 ? 48 : 44) : 0);
                pk0 = pk;
            }
        }
        leds_poll();
        track_pump();
        mirror_pump();
        if (lcd_idle()) {
            padled_flush();                             /* (between screen transfers: the same SPI) */
            screen_poll();
            track_pump();
            mirror_pump();
        }
    }
}

void fm1_cstart(void)
{
    extern uint32_t _data_start[], _data_end[], _data_load[], _bss_start[], _bss_end[];
    extern uint32_t _pool_start[], _pool_end[], _rt_start[], _rt_end[], _rt_load[], _ramx_start[], _ramx_end[];
    uint32_t *s, *d, p3, src, wdt, safe = 0, c1;
    if (loupe_trail.magic != TRAIL_MAGIC) {             /* (a power-on: a new trail) */
        loupe_trail.magic = TRAIL_MAGIC;
        loupe_trail.boots = loupe_trail.max_step = loupe_trail.mask_lo = loupe_trail.mask_hi = 0;
        loupe_trail.fault_pc = loupe_trail.fault_vec = loupe_trail.fault_rets = loupe_trail.fault_core = 0;
    }
    loupe_trail.boots++;
    TRAIL(1u);
    c1 = (uint32_t)fm1_cpu1_enabled();                 /* the second core, as the boot stage left it */
    TRAIL(2u);
    fm1_cpu1_halt();                                    /* held before the RAM it may read is cleared (Skiff) */
    TRAIL(3u);
    fm1_time_init();
    TRAIL(4u);
    fm1_reset_reason();
    TRAIL(5u);
    p3 = fm1_boot.p3_rst;
    src = fm1_boot.rst_src;
    wdt = fm1_boot.wdt_con;
    fm1_wdt_arm(0x0D);                                  /* 8 s */
    TRAIL(6u);
    if (bootguard.magic != BOOTGUARD_MAGIC) {
        bootguard.magic = BOOTGUARD_MAGIC;
        bootguard.failed = bootguard.pending = bootguard.safe = 0;
    }
    if (bootguard.pending)                              /* the last boot died in its first 30 s */
        bootguard.failed++;
    bootguard.pending = 1;
    if (bootguard.failed >= 2u) {
        bootguard.failed = 0;
        if (bootguard.safe >= 2u) {                     /* safe mode died twice as well: the boot ROM */
            bootguard.safe = 0;
            bootguard.pending = 0;
            fm1_enter_uboot();
        }
        bootguard.safe++;
        safe = 1;
    }
    TRAIL(7u);
    fm1_irq_init();
    TRAIL(8u);
    for (d = _bss_start; d < _bss_end; d++)
        *d = 0;
    TRAIL(9u);
    for (d = _pool_start; d < _pool_end; d++)
        *d = 0;
    TRAIL(10u);
    for (d = _ramx_start; d < _ramx_end; d++)
        *d = 0;
    TRAIL(11u);
    for (s = _data_load, d = _data_start; d < _data_end; s++, d++)
        *d = *s;
    TRAIL(12u);
    for (s = _rt_load, d = _rt_start; d < _rt_end; s++, d++)
        *d = *s;                                        /* the flash driver's code that runs from RAM */
    TRAIL(13u);
    fm1_rails_boot();                                   /* the core supplies at M-VAVE's levels (fm1_sys.h, 5 Dec): after
                                                         * .bss is cleared, which holds what it read (build 21 showed 0) */
    safe_mode = (uint8_t)safe;                          /* (after the RAM is set up: it is in .bss) */
    boot_c1 = (uint8_t)c1;
    fm1_mailbox_clear();
    TRAIL(14u);
#if LOUPE_DIAG
    diag_begin(p3, src);                                /* the screen first: each step below shows before it runs */
    TRAIL(15u);
#endif
    DIAG(1, safe ? "GUARDS - SAFE MODE NEXT" : "GUARDS");
    fm1_guard_enable(FM1_GUARD_STACK | FM1_GUARD_WRITE | FM1_GUARD_BUS | FM1_GUARD_PC);
    fm1_boot.p3_rst = (uint8_t)p3;
    fm1_boot.rst_src = src;
    fm1_boot.wdt_con = (uint8_t)wdt;
    loupe_main();
    for (;;)
        ;
}
