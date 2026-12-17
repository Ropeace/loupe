/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe's piano sound check: plays a score through the synth (the keyboard's own sound code, its effects and its
 * limiter) into a WAV file.
 *
 *   gcc -O2 -Isrc src/*.c tools/piano_demo.c -lm -o build/piano_demo
 *   build/piano_demo score.txt out.wav
 *
 * The score, one event a line, in time order:  ms preset P | ms on NOTE VEL | ms off NOTE | ms end
 * (a preset change silences the track first) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "synth.h"
#include "loupe.h"

int loupe_store_open(int s, int w) { (void)s; (void)w; return 0; }
int loupe_store_io(uint8_t *b, int n) { (void)b; (void)n; return 0; }
void loupe_store_close(int ok) { (void)ok; }

static void wr32(FILE *f, uint32_t v) { fputc(v & 255, f); fputc(v >> 8 & 255, f); fputc(v >> 16 & 255, f); fputc(v >> 24, f); }
static void wr16(FILE *f, uint32_t v) { fputc(v & 255, f); fputc(v >> 8 & 255, f); }

int main(int argc, char **argv)
{
    FILE *in, *out;
    char line[256];
    long done = 0, total = 0;
    int16_t buf[2 * LP_BLOCK];
    int peak = 0;
    if (argc < 3 || !(in = fopen(argv[1], "r")) || !(out = fopen(argv[2], "wb"))) {
        fprintf(stderr, "usage: piano_demo score.txt out.wav\n");
        return 1;
    }
    synth_init();
    synth_set_engine(0, ENG_PIANO);
    synth_load_preset(0, 0);
    synth_set_level(0, 100);
    synth_set_param(0, FX_REV, 30);
    synth_set_param(0, FX_DLY, 0);
    synth_set_fx(FXG_SIZE, 64);
    synth_set_fx(FXG_TONE, 70);
    fwrite("RIFF\0\0\0\0WAVEfmt ", 1, 16, out);
    wr32(out, 16); wr16(out, 1); wr16(out, 2); wr32(out, LP_SR); wr32(out, LP_SR * 4); wr16(out, 4); wr16(out, 16);
    fwrite("data\0\0\0\0", 1, 8, out);
    while (fgets(line, sizeof line, in)) {
        long ms;
        char what[16];
        int a = 0, b = 0;
        if (line[0] == '#' || sscanf(line, "%ld %15s %d %d", &ms, what, &a, &b) < 2)
            continue;
        {
            long to = ms * LP_SR / 1000;
            while (done + LP_BLOCK <= to) {
                int i;
                synth_render(buf, LP_BLOCK);
                for (i = 0; i < 2 * LP_BLOCK; i++) {
                    int x = buf[i] < 0 ? -buf[i] : buf[i];
                    if (x > peak)
                        peak = x;
                    wr16(out, (uint16_t)buf[i]);
                }
                done += LP_BLOCK;
                total += LP_BLOCK;
            }
        }
        if (!strcmp(what, "preset")) {
            synth_all_off(0);
            synth_load_preset(0, a);
        } else if (!strcmp(what, "on")) {
            synth_note(0, a, b, 1);
        } else if (!strcmp(what, "off")) {
            synth_note(0, a, 0, 0);
        } else if (!strcmp(what, "end")) {
            break;
        }
    }
    fseek(out, 4, SEEK_SET);
    wr32(out, 36 + total * 4);
    fseek(out, 40, SEEK_SET);
    wr32(out, total * 4);
    fclose(out);
#ifdef PN_STATS
    {
        extern int pn_stat_trims, pn_stat_steals, pn_stat_short, pn_stat_maxth;
        fprintf(stderr, "trims %d (highest threshold %d, Q23), notes stolen %d, notes short of partials %d\n",
                pn_stat_trims, pn_stat_maxth, pn_stat_steals, pn_stat_short);
    }
#endif
    fprintf(stderr, "%.1f s, peak %d (%.1f dBFS)\n", (double)total / LP_SR, peak,
            peak ? 20.0 * __builtin_log10((double)peak / 32767.0) : -99.0);
    return 0;
}
