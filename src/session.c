/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: sessions. Everything a jam is: the 8 tracks (their loops as they sound now, quantize, swing, overdub or
 * replace, mute, transpose, engine, preset, every parameter, the sends, level, the arp), the tempo and the global
 * settings (loop closing, count-in, metronome, the effects, note repeat). The undo history is not kept: a loaded
 * session starts without one. The clock source is the setup's, not the session's (the device settings keep it):
 * it is written down but not loaded.
 *
 * Format (little-endian), version 2:
 *   header (16): "LOUP", version, tracks (8), loops (tracks with a loop), bpm10 (2), close_q, countin, met_on,
 *                met_level, master, clock_src, flags (17 Dec: 2, a song block follows the scenes; 0 before)
 *   effects (16, v2): size, tone, delay time, feedback, comp, bypass, note repeat on, its rate, the sidechain's
 *                source + 1 (0: before 10 Dec) and release, the chorus / flanger's type + 1 (0: before), rate,
 *                depth, feedback, the scale the keys keep to + 1 and its root (17 Dec; 0 x 2 before: none)
 *   a track (12 + 32 + 129 [+ 16] + 2 + 5 x events): engine, preset, level, muted, q_on, q_grid, q_str, swing,
 *                replace, len (2), the user patch it came from (1 + its slot, 0 none; 0 before 5 Dec); its 32 parameters; the drum sound edited and the 16 x 8 drum sound
 *                parameters; (v2) reverb send, delay send, transpose + 64, arp on, mode, rate, octaves, gate, latch,
 *                the octave on the keys (signed), 1 (the octave is kept: 0 before 5 Dec), the pan, 1 (the pan is
 *                kept: 0 before 10 Dec), the sidechain duck, the chorus / flanger send, 0; (v4, v5) its own
 *                effects (8: FX_LOW .. FX_CMP);
 *                the events, each tick (2), kind, d1, d2 (the loop each track plays)
 *   scenes (v3, v5; 6 Dec: written when anything is beyond scene 1): the song's scene, 0; then each track: the scene it
 *                plays, its kept clips (count); each clip: its scene, len (2), events (2), the events as above
 *   the song (17 Dec, written when it has steps or is on; header flag 2): on, its end (1: stop), then its 16 steps,
 *                each its scene (8: none) and bars (older firmware can't read a song with one: its hash is further on)
 *   the parts' starts (22 Dec, written when a track has a part of the timeline; header flag 4): per track, the tick
 *                its part begins at (4 bytes), or -1 for a loop; older firmware can't read it (its hash is further on)
 *   the markers (22 Dec, written when there are any; header flag 8): how many (1), then each one's tick (4 bytes)
 *   the parts' sounds (22 Dec, header flag 16, when the song has sounds): how many (1), each sound's 211 bytes (engine, patch,
 *                user patch, edit, sends, pan, duck, mod send, its 8 effects, effects on, velocity amount, 32 parameters
 *                (2), 128 drum parameters), the loaded part's sound on each track (1 each), then for each track its
 *                waiting parts: how many (1), each start (4), length (2), sound (1), events (2), the events (5 each)
 *   the FNV-1a hash of everything before it (4)
 * Version 1 (step 6) is read too: no effects (the defaults; sends 0), no transpose, no arp. Versions: 2 the base,
 * 3 with scenes, 4 with the tracks' own effects (10 Dec: written only when one is away from neutral, so a session
 * without them still loads on older firmware), 5 with both.
 * A slot that doesn't match (magic, version, sizes, hash) is not loaded, and nothing changes.
 *
 * Control context. Saving reads the looper and the sound while they play (app.c refuses it while anything
 * records); loading runs while app.c holds the audio. */
#include "loupe_api.h"
#include "loupe.h"
#include "looper.h"
#include "synth.h"
#include "app.h"
#include "session.h"
#include "arp.h"

#define S_VERSION 5            /* (written as 2 .. 5: see above) */

/* the stream: 256 bytes at a time through the platform's storage, hashed as it goes */
static uint8_t sb[256];
static int sn, sfill, s_ok;
static uint32_t shash;
static const uint8_t *m_src;     /* (5 Dec, the Library) reading a session or bank in memory instead of the store */
static int m_len, m_pos;

static int src_io(uint8_t *b, int n)
{
    if (!m_src)
        return loupe_store_io(b, n);
    if (n > m_len - m_pos)
        n = m_len - m_pos;
    if (n > 0)
        lp_memcpy(b, m_src + m_pos, (uint32_t)n);
    m_pos += n > 0 ? n : 0;
    return n;
}

static void s_begin(void)
{
    sn = sfill = 0;
    s_ok = 1;
    shash = 2166136261u;
}

static void hash_bytes(const uint8_t *p, int n)
{
    while (n-- > 0) {
        shash ^= *p++;
        shash *= 16777619u;
    }
}

static void w_flush(void)
{
    if (sn && s_ok)
        s_ok = loupe_store_io(sb, sn) == sn;
    sn = 0;
}

static void w_raw(const uint8_t *b, int n)
{
    while (n-- > 0) {
        sb[sn++] = *b++;
        if (sn == (int)sizeof sb)
            w_flush();
    }
}

static void w_put(const uint8_t *b, int n)
{
    hash_bytes(b, n);
    w_raw(b, n);
}

static void w_u8(int v)
{
    uint8_t b = (uint8_t)v;
    w_put(&b, 1);
}

static void w_u16(int v)
{
    uint8_t b[2] = {(uint8_t)(v & 255), (uint8_t)((v >> 8) & 255)};
    w_put(b, 2);
}

static int r_raw(uint8_t *b, int n)              /* 1 when all n came */
{
    while (n-- > 0) {
        if (sn == sfill) {
            sfill = src_io(sb, (int)sizeof sb);
            sn = 0;
            if (sfill <= 0) {
                sfill = 0;
                return 0;
            }
        }
        *b++ = sb[sn++];
    }
    return 1;
}

static int r_get(uint8_t *b, int n)
{
    if (!r_raw(b, n))
        return 0;
    hash_bytes(b, n);
    return 1;
}

static int visible(const track_lp_t *t, const lev_t *e)
{
    return e->born <= t->cur_pass && (!e->dead || e->dead > t->cur_pass);
}

static int has_loop(const track_lp_t *t) { return t->state == TS_PLAY && looper_has_loop(t); }

/* ----------------------------------------------------------------- saving --- */
int session_save(int slot)
{
    int i, k, loops = 0, mix, song = looper_song_len() > 0 || LP.song.on, starts = 0;
    uint8_t h[4];
    if (!loupe_store_open(slot, 1))
        return 0;
    s_begin();
    for (i = 0; i < LP_NTRK; i++)
        loops += has_loop(&LP.t[i]);
    for (i = 0; i < LP_NTRK; i++)                /* (22 Dec) a part that begins after the start: its place is written */
        starts |= has_loop(&LP.t[i]) && looper_part_end(&LP.t[i]) != 0x7fffffff;
    w_put((const uint8_t *)"LOUP", 4);
    for (i = 0, mix = 0; i < LP_NTRK; i++)      /* (10 Dec: a track's own effects away from neutral: v4, v5) */
        for (k = FX_LOW; k <= FX_LAST; k++)
            mix |= synth_param(i, k) != (k == FX_LCUT || k == FX_DRV || k == FX_CMP ? 0 : k == FX_HCUT ? 127 : 64);
    w_u8((looper_scenes_in_use() ? 3 : 2) + (mix ? 2 : 0));
    w_u8(LP_NTRK);
    w_u8(loops);
    w_u16(LP.bpm10);
    w_u8(LP.close_q);
    w_u8(LP.countin);
    w_u8(LP.met_on);
    w_u8(APP.met_level);
    w_u8(synth_fx(FXG_MASTER));
    w_u8(LP.clock_src);
    w_u8((song ? 2 : 0) | (starts ? 4 : 0) | (looper_mark_count() ? 8 : 0) |
         (looper_sound_count() ? 16 : 0));   /* (17, 22 Dec) the flags: a song block, the parts' starts, the markers, the parts' sounds */
    w_u8(synth_fx(FXG_SIZE));
    w_u8(synth_fx(FXG_TONE));
    w_u8(synth_fx(FXG_TIME));
    w_u8(synth_fx(FXG_FDBK));
    w_u8(synth_fx(FXG_COMP));
    w_u8(synth_fx(FXG_BYPASS));
    w_u8(ARP.rep_on);
    w_u8(ARP.rep_rate);
    w_u8(1 + synth_fx(FXG_SCSRC));               /* (10 Dec: the sidechain's source + 1, its release; 0: before) */
    w_u8(synth_fx(FXG_SCREL));
    w_u8(1 + synth_fx(FXG_MTYPE));               /* (10 Dec: the chorus / flanger's type + 1, rate, depth, feedback) */
    w_u8(synth_fx(FXG_MRATE));
    w_u8(synth_fx(FXG_MDEPTH));
    w_u8(synth_fx(FXG_MFDBK));
    w_u8(1 + APP.scale);                         /* (17 Dec: the scale the keys keep to + 1, its root; 0: before) */
    w_u8(APP.sroot);
    for (i = 0; i < LP_NTRK; i++) {
        const track_lp_t *t = &LP.t[i];
        int loop = has_loop(t), n = 0;
        w_u8(synth_engine(i));
        w_u8(synth_preset(i));
        w_u8(synth_level(i));
        w_u8(t->muted);
        w_u8(t->q_on);
        w_u8(t->q_grid);
        w_u8(t->q_str);
        w_u8(t->swing);
        w_u8(t->replace);
        w_u16(loop ? t->len : 0);
        w_u8(synth_user(i));                     /* (5 Dec: the user patch it came from, 1 + its slot; was 0) */
        for (k = 0; k < SP_COUNT; k++)
            w_u8(synth_param(i, k));
        w_u8(synth_edit_slot(i));
        for (k = 0; k < 16 * 8; k++)
            w_u8(synth_param(i, SP_SLOT0 + k));
        {
            const arp_set_t *as = &ARP.s[i];
            w_u8(synth_send(i, 0));
            w_u8(synth_send(i, 1));
            w_u8(t->transpose + 64);
            w_u8(as->on);
            w_u8(as->mode);
            w_u8(as->rate);
            w_u8(as->oct);
            w_u8(as->gate);
            w_u8(as->latch);
            w_u8((uint8_t)APP.oct[i]);           /* (5 Dec: the track's octave on the keys, and a 1 saying it's there) */
            w_u8(1);
            w_u8(synth_param(i, FX_PAN));        /* (10 Dec: the pan, and a 1 saying it's there; before: the middle) */
            w_u8(1);
            w_u8(synth_param(i, FX_DUCK));       /* (10 Dec: the sidechain's duck; before: 0, none) */
            w_u8(synth_param(i, FX_MOD));        /* (10 Dec: the chorus / flanger send; before: 0) */
            w_u8(synth_param(i, FX_VEL) + 1);    /* (17 Dec: 1 + the track's velocity; before: 0, all of it) */
        }
        if (mix)                                 /* (v4, v5: the track's own effects, FX_LOW .. FX_CMP) */
            for (k = FX_LOW; k <= FX_LAST; k++)
                w_u8(synth_param(i, k));
        if (loop)
            for (k = 0; k < t->nev; k++)
                n += visible(t, &t->ev[k]);
        w_u16(n);
        if (loop)
            for (k = 0; k < t->nev; k++) {
                const lev_t *e = &t->ev[k];
                if (!visible(t, e))
                    continue;
                w_u16(e->tick);
                w_u8(e->kind);
                w_u8(e->d1);
                w_u8(e->d2);
            }
    }
    if (looper_scenes_in_use()) {                /* the scenes: where each track is, the clips it keeps */
        w_u8(LP.scene);
        w_u8(0);
        for (i = 0; i < LP_NTRK; i++) {
            const tscene_t *sc = &LP.sc[i];
            int s, nk = 0;
            for (s = 0; s < LP_SCENES; s++)
                nk += s != sc->cur && sc->c[s].len;
            w_u8(sc->cur);
            w_u8(nk);
            for (s = 0; s < LP_SCENES; s++) {
                const lclip_t *cl = &sc->c[s];
                if (s == sc->cur || !cl->len)
                    continue;
                w_u8(s);
                w_u16(cl->len);
                w_u16(cl->n);
                for (k = 0; k < cl->n; k++) {
                    const lev_t *e = &LP.t[i].ev[cl->off + k];
                    w_u16(e->tick);
                    w_u8(e->kind);
                    w_u8(e->d1);
                    w_u8(e->d2);
                }
            }
        }
    }
    if (song) {                                  /* (17 Dec) the song */
        w_u8(LP.song.on);
        w_u8(LP.song.end_stop);
        for (k = 0; k < LP_SONG_STEPS; k++) {
            w_u8(LP.song.sc[k]);
            w_u8(LP.song.bars[k]);
        }
    }
    if (starts) {                                /* (22 Dec) the timeline: where each part begins (ticks, 4 bytes each) */
        for (i = 0; i < LP_NTRK; i++) {
            int32_t st = has_loop(&LP.t[i]) && looper_part_end(&LP.t[i]) != 0x7fffffff ? looper_part_start(&LP.t[i]) : -1;   /* -1: a loop */
            w_u16((int)(st & 0xFFFF));
            w_u16((int)((st >> 16) & 0xFFFF));
        }
    }
    if (looper_mark_count()) {                   /* (22 Dec) the markers: how many, then each one's tick (4 bytes) */
        w_u8(looper_mark_count());
        for (i = 0; i < looper_mark_count(); i++) {
            w_u16((int)(looper_mark_tick(i) & 0xFFFF));
            w_u16((int)((looper_mark_tick(i) >> 16) & 0xFFFF));
        }
    }
    if (looper_sound_count()) {                  /* (22 Dec) the song's sounds, and the parts that wait on each track */
        int n = looper_sound_count(), j;
        w_u8(n);
        for (k = 1; k <= n; k++) {
            const snd_t *sn = looper_sound(k);
            int m;
            w_u8(sn->eng);
            w_u8(sn->preset);
            w_u8(sn->user);
            w_u8(sn->edit);
            w_u8(sn->send[0]);
            w_u8(sn->send[1]);
            w_u8(sn->pan);
            w_u8(sn->duck);
            w_u8(sn->msend);
            for (m = 0; m < 8; m++)
                w_u8(sn->ins[m]);
            w_u8(sn->ins_on);
            w_u8(sn->vamt);
            for (m = 0; m < 32; m++)
                w_u16(sn->p[m] & 0xFFFF);
            for (m = 0; m < 128; m++)
                w_u8(sn->sp[m]);
        }
        for (i = 0; i < LP_NTRK; i++)            /* the loaded part's sound on each track */
            w_u8(LP.t[i].sound);
        for (i = 0; i < LP_NTRK; i++) {
            int32_t st;
            int ln, sd, ne, nw = 0;
            while (looper_part_wait_get(i, nw, &st, &ln, &sd, &ne))
                nw++;
            w_u8(nw);
            for (j = 0; j < nw; j++) {
                uint8_t e5[5];
                int r;
                looper_part_wait_get(i, j, &st, &ln, &sd, &ne);
                w_u16((int)(st & 0xFFFF));
                w_u16((int)((st >> 16) & 0xFFFF));
                w_u16(ln);
                w_u8(sd);
                w_u16(ne);
                for (r = 0; r < ne; r++) {
                    looper_part_wait_ev(i, j, r, e5);
                    w_put(e5, 5);
                }
            }
        }
    }
    h[0] = (uint8_t)shash;
    h[1] = (uint8_t)(shash >> 8);
    h[2] = (uint8_t)(shash >> 16);
    h[3] = (uint8_t)(shash >> 24);
    w_raw(h, 4);
    w_flush();
    loupe_store_close(s_ok);
    return s_ok;
}

int session_erase(int slot)
{
    if (!loupe_store_open(slot, 1))
        return 0;
    loupe_store_close(1);                        /* nothing written: the slot is empty */
    return 1;
}

/* ---------------------------------------------------------------- loading --- */
/* read the slot through; with apply, make it the session as it goes (after a first pass found it whole) */
static int parse(int slot, int apply)
{
    uint8_t h[16], fx[16];
    int i, k, ok, v, nact[LP_NTRK];
    if (!m_src && !loupe_store_open(slot, 0))
        return 0;
    s_begin();
    ok = r_get(h, 16) && h[0] == 'L' && h[1] == 'O' && h[2] == 'U' && h[3] == 'P' && h[4] >= 1 && h[4] <= 5
         && h[5] == LP_NTRK;
    v = ok ? h[4] : 0;
    if (ok && apply) {
        looper_parts_leave();                    /* (22 Dec) every track its own sound; no waiting parts, no sounds: the session's come */
        looper_parts_forget();
        looper_load_scenes(0);                   /* (no kept clips: the tracks' loops load into empty arrays) */
    }
    if (ok && v >= 2)
        ok = r_get(fx, 16);
    if (ok && apply) {
        int bpm10 = h[7] | h[8] << 8;
        if (looper_following())
            LP.bpm10 = (uint16_t)lp_clamp(bpm10, LP_BPM_MIN * 10, LP_BPM_MAX * 10);   /* for when it leads again */
        else
            looper_set_tempo(bpm10);
        LP.close_q = (uint8_t)lp_clamp(h[9], CQ_BEAT, CQ_BAR);
        LP.countin = (uint8_t)(h[10] != 0);
        LP.met_on = (uint8_t)(h[11] != 0);
        APP.met_level = (uint8_t)(h[12] & 127);
        synth_set_click_level(APP.met_level);
        (void)h[13];                             /* (the master volume when saved: the keyboard's own now, settings) */
        APP.scale = SC_OFF;                      /* (a song from before 17 Dec: no scale) */
        if (v >= 2) {
            synth_set_fx(FXG_SIZE, fx[0]);
            synth_set_fx(FXG_TONE, fx[1]);
            synth_set_fx(FXG_TIME, fx[2]);
            synth_set_fx(FXG_FDBK, fx[3]);
            synth_set_fx(FXG_COMP, fx[4]);
            synth_set_fx(FXG_BYPASS, fx[5]);
            arp_repeat(fx[6], fx[7]);
            synth_set_fx(FXG_SCSRC, fx[8] ? fx[8] - 1 : 0);
            synth_set_fx(FXG_SCREL, fx[8] ? fx[9] : 56);
            synth_set_fx(FXG_MTYPE, fx[10] ? fx[10] - 1 : 0);
            synth_set_fx(FXG_MRATE, fx[10] ? fx[11] : 40);
            synth_set_fx(FXG_MDEPTH, fx[10] ? fx[12] : 64);
            synth_set_fx(FXG_MFDBK, fx[10] ? fx[13] : 0);
            APP.scale = (uint8_t)(fx[14] && fx[14] <= SC_COUNT ? fx[14] - 1 : SC_OFF);   /* (17 Dec) */
            APP.sroot = (uint8_t)(fx[15] % 12);
        } else {                                 /* (step 6's: no effects yet) */
            synth_set_fx(FXG_BYPASS, 0);
            arp_repeat(0, ARP.rep_rate);
            synth_set_fx(FXG_SCSRC, 0);
            synth_set_fx(FXG_SCREL, 56);
            synth_set_fx(FXG_MTYPE, 0);
            synth_set_fx(FXG_MRATE, 40);
            synth_set_fx(FXG_MDEPTH, 64);
            synth_set_fx(FXG_MFDBK, 0);
        }
    }
    for (i = 0; ok && i < LP_NTRK; i++) {
        uint8_t th[12], prm[SP_COUNT], dr[1 + 16 * 8], tx[16] = {0, 0, 64, 0, AM_UP, AR_16, 1, 60, 0}, nb[2] = {0, 0};
        uint8_t ins[8] = {64, 64, 64, 64, 0, 127, 0, 0};   /* (before v4: flat and off) */
        int len, n;
        ok = r_get(th, 12) && r_get(prm, SP_COUNT) && r_get(dr, (int)sizeof dr) && (v < 2 || r_get(tx, 16))
             && (v < 4 || r_get(ins, 8))
             && r_get(nb, 2);
        len = th[9] | th[10] << 8;
        n = nb[0] | nb[1] << 8;
        nact[i] = n;
        if (!ok || th[0] >= ENG_COUNT || len > LP_MAXLEN || n > LP_MAXEV)
            ok = 0;
        if (ok && apply) {
            synth_set_engine(i, th[0]);
            synth_load_preset(i, th[1]);
            for (k = 0; k < SP_COUNT; k++)
                synth_set_param(i, k, prm[k]);
            synth_set_user(i, th[11] <= UP_N ? th[11] : 0);   /* (its name from the bank as it is now) */
            if (th[0] == ENG_DRUMS) {
                for (k = 0; k < 16 * 8; k++)
                    synth_set_param(i, SP_SLOT0 + k, dr[1 + k]);
                synth_set_edit_slot(i, dr[0]);
            }
            synth_set_level(i, th[2]);
            synth_set_param(i, FX_REV, tx[0]);
            if (th[0] != ENG_DRUMS)
                synth_set_param(i, FX_DLY, tx[1]);    /* (a kit's is its SP_E6, loaded above) */
            synth_set_param(i, FX_PAN, tx[12] ? tx[11] : 64);
            synth_set_param(i, FX_DUCK, tx[13]);
            synth_set_param(i, FX_MOD, tx[14]);
            synth_set_param(i, FX_VEL, tx[15] ? tx[15] - 1 : 127);
            for (k = 0; k < 8; k++)
                synth_set_param(i, FX_LOW + k, ins[k]);
            arp_stop(i);
            arp_set(i, AS_MODE, tx[4]);
            arp_set(i, AS_RATE, tx[5]);
            arp_set(i, AS_OCT, tx[6]);
            arp_set(i, AS_GATE, tx[7]);
            arp_set(i, AS_LATCH, tx[8]);
            ARP.s[i].on = (uint8_t)(tx[3] != 0);
            APP.oct[i] = (int8_t)(tx[10] ? lp_clamp((int8_t)tx[9], -3, 3) : -synth_bass(i));   /* (before 5 Dec: none
                                                  * kept; a bass an octave down, as a new one starts) */
            looper_load_begin(i, len);
        }
        for (k = 0; ok && k < n; k++) {
            uint8_t e[5];
            ok = r_get(e, 5);
            if (ok && apply)
                looper_load_event(i, e[0] | e[1] << 8, e[2], e[3], e[4]);
        }
        if (ok && apply) {
            track_lp_t *t = &LP.t[i];
            t->q_on = (uint8_t)(th[4] != 0);
            t->q_grid = (uint8_t)(th[5] < QG_COUNT ? th[5] : QG_16);
            t->q_str = (uint8_t)lp_clamp(th[6], 0, 100);
            t->swing = (uint8_t)(th[7] & 127);
            t->replace = (uint8_t)(th[8] != 0);
            t->muted = (uint8_t)(th[3] != 0);
            looper_set_transpose(i, th[0] == ENG_DRUMS ? 0 : tx[2] - 64);
            looper_load_end(i);
        }
    }
    if (ok && (v == 3 || v == 5)) {             /* the scenes */
        uint8_t sg[2];
        ok = r_get(sg, 2) && sg[0] < LP_SCENES;
        if (ok && apply)
            looper_load_scenes(sg[0]);
        for (i = 0; ok && i < LP_NTRK; i++) {
            uint8_t tc[2];
            int c, used = nact[i], seen = 0;
            ok = r_get(tc, 2) && tc[0] < LP_SCENES && tc[1] < LP_SCENES;
            if (ok && apply)
                looper_load_track_scene(i, tc[0]);
            for (c = 0; ok && c < tc[1]; c++) {
                uint8_t ch[5];
                int s, len, n;
                ok = r_get(ch, 5);
                s = ch[0];
                len = ch[1] | ch[2] << 8;
                n = ch[3] | ch[4] << 8;
                used += n;
                ok = ok && s < LP_SCENES && s != tc[0] && !(seen >> s & 1) && len >= LP_BEAT / 2 && len <= LP_MAXLEN
                     && used <= LP_MAXEV;
                seen |= 1 << (s & 7);
                if (ok && apply)
                    ok = looper_load_clip(i, s, len, n);
                for (k = 0; ok && k < n; k++) {
                    uint8_t e[5];
                    int tick;
                    ok = r_get(e, 5);
                    tick = e[0] | e[1] << 8;
                    ok = ok && tick < len && e[2] <= EV_MOD;
                    if (ok && apply)
                        looper_load_clip_event(i, s, k, tick, e[2], e[3], e[4]);
                }
            }
        }
    }
    if (ok && apply) {                           /* (17 Dec) the song: none before (and none in a song without one) */
        for (k = 0; k < LP_SONG_STEPS; k++) {
            LP.song.sc[k] = LP_SONG_NONE;
            LP.song.bars[k] = 4;
        }
        LP.song.on = LP.song.end_stop = 0;
        LP.song.step = -1;
    }
    if (ok && (h[15] & 2)) {
        uint8_t sg[2 + 2 * LP_SONG_STEPS];
        ok = r_get(sg, (int)sizeof sg);
        if (ok && apply) {
            for (k = 0; k < LP_SONG_STEPS; k++) {
                LP.song.sc[k] = (uint8_t)(sg[2 + 2 * k] <= LP_SONG_NONE ? sg[2 + 2 * k] : LP_SONG_NONE);
                LP.song.bars[k] = (uint8_t)lp_clamp(sg[3 + 2 * k], 1, 64);
            }
            LP.song.end_stop = (uint8_t)(sg[1] != 0);
            LP.song.on = (uint8_t)(sg[0] != 0 && looper_song_len() > 0);
        }
    }
    if (ok && (h[15] & 4)) {                     /* (22 Dec) the timeline: where each part begins */
        uint8_t sb[4 * LP_NTRK];
        ok = r_get(sb, (int)sizeof sb);
        if (ok && apply)
            for (i = 0; i < LP_NTRK; i++) {
                int32_t st = (int32_t)(sb[4 * i] | sb[4 * i + 1] << 8 | sb[4 * i + 2] << 16 | (uint32_t)sb[4 * i + 3] << 24);
                LP.t[i].start = LP.t[i].len && st > 0 ? st : 0;
                LP.t[i].once = LP.t[i].len && st >= 0;   /* a part of the timeline, or (-1) a loop */
            }
    } else if (ok && apply) {                    /* (a session from before: every part from the start) */
        for (i = 0; i < LP_NTRK; i++) {
            LP.t[i].start = 0;
            LP.t[i].once = 0;
        }
    }
    if (ok && (h[15] & 8)) {                     /* (22 Dec) the markers */
        uint8_t mc, mb[4 * LP_MARKS];
        int32_t mt[LP_MARKS];
        ok = r_get(&mc, 1) && mc <= LP_MARKS && r_get(mb, 4 * mc);
        if (ok && apply) {
            for (i = 0; i < mc; i++)
                mt[i] = (int32_t)(mb[4 * i] | mb[4 * i + 1] << 8 | mb[4 * i + 2] << 16 | (uint32_t)mb[4 * i + 3] << 24);
            looper_mark_load(mc, mt);
        }
    } else if (ok && apply) {
        looper_mark_load(0, 0);
    }
    if (ok && (h[15] & 16)) {                    /* (22 Dec) the song's sounds, and the parts that wait */
        uint8_t ns, b1[19], b2[64], b3[128], e5[5], pb[8];
        int m, j;
        ok = r_get(&ns, 1) && ns <= LP_SOUNDS;
        for (k = 1; ok && k <= ns; k++) {
            snd_t sn;
            ok = r_get(b1, 19) && r_get(b2, 64) && r_get(b3, 128);
            if (!ok || !apply)
                continue;
            lp_memset(&sn, 0, sizeof sn);
            sn.eng = b1[0];
            sn.preset = b1[1];
            sn.user = b1[2];
            sn.edit = b1[3];
            sn.send[0] = b1[4];
            sn.send[1] = b1[5];
            sn.pan = b1[6];
            sn.duck = b1[7];
            sn.msend = b1[8];
            for (m = 0; m < 8; m++)
                sn.ins[m] = b1[9 + m];
            sn.ins_on = b1[17];
            sn.vamt = b1[18];
            for (m = 0; m < 32; m++)
                sn.p[m] = (int16_t)(b2[2 * m] | b2[2 * m + 1] << 8);
            for (m = 0; m < 128; m++)
                sn.sp[m] = b3[m];
            looper_sound_load(k, &sn);
        }
        for (i = 0; ok && i < LP_NTRK; i++) {    /* the loaded part's sound on each track */
            uint8_t sd;
            ok = r_get(&sd, 1) && sd <= ns;
            if (ok && apply)
                LP.t[i].sound = LP.t[i].len ? sd : 0;
        }
        for (i = 0; ok && i < LP_NTRK; i++) {
            uint8_t nw;
            ok = r_get(&nw, 1) && nw <= LP_PARTS;
            for (j = 0; ok && j < nw; j++) {
                int32_t st;
                int ln, sd, ne, r;
                ok = r_get(pb, 7);
                if (!ok)
                    break;
                st = (int32_t)(pb[0] | pb[1] << 8 | pb[2] << 16 | (uint32_t)pb[3] << 24);
                ln = pb[4] | pb[5] << 8;
                sd = pb[6];
                ok = r_get(pb, 2) && sd <= ns;
                ne = ok ? pb[0] | pb[1] << 8 : 0;
                if (ok && ne > LP_STORE)
                    ok = 0;
                if (ok && apply)
                    ok = looper_part_wait_new(i, st, ln, sd, ne);
                for (r = 0; ok && r < ne; r++) {
                    ok = r_get(e5, 5);
                    if (ok && apply)
                        looper_part_wait_put(e5);
                }
            }
        }
    }
    if (ok) {                                    /* the hash of everything read */
        uint32_t want = shash;
        uint8_t hb[4];
        ok = r_raw(hb, 4) && (hb[0] | hb[1] << 8 | (uint32_t)hb[2] << 16 | (uint32_t)hb[3] << 24) == want;
    }
    if (!m_src)
        loupe_store_close(0);
    return ok;
}

/* (the Library) a session in memory: its length through its hash when whole and readable, else 0. Nothing changes */
int session_check_mem(const uint8_t *b, int n)
{
    int ok, used;
    m_src = b;
    m_len = n;
    m_pos = 0;
    ok = parse(-1, 0);
    used = m_pos - (sfill - sn);
    m_src = 0;
    return ok ? used : 0;
}

int session_load_mem(const uint8_t *b, int n)
{
    int ok, i;
    m_src = b;
    m_len = n;
    m_pos = 0;
    ok = parse(-1, 0);                           /* whole and readable before anything changes */
    if (ok) {
        looper_stop(0);
        for (i = 0; i < LP_NTRK; i++)
            synth_all_off(i);
        m_pos = 0;
        ok = parse(-1, 1);
    }
    m_src = 0;
    return ok;
}

int session_load(int slot)
{
    int i;
    if (!parse(slot, 0))                         /* whole and readable before anything changes */
        return 0;
    looper_stop(0);
    for (i = 0; i < LP_NTRK; i++)
        synth_all_off(i);
    return parse(slot, 1);
}

/* (17 Dec) the most bytes session_save could write now: the header, the effects, each track with every event it
 * keeps (the loop's and its kept clips') and its clips, the scenes and the hash */
int session_size_bound(void)
{
    int i, s, n = 16 + 16 + 2 + 4 + 2 + 2 * LP_SONG_STEPS + 4 * LP_NTRK + 1 + 4 * LP_MARKS + 1 + LP_SOUNDS * 211 + LP_NTRK * 2 + LP_PARTS * LP_NTRK * 9 + 5 * LP_STORE;   /* (+ the song, the starts, the markers, the sounds and waiting parts) */
    for (i = 0; i < LP_NTRK; i++) {
        n += 12 + SP_COUNT + 1 + 16 * 8 + 16 + 8 + 2 + 2;
        n += 5 * (LP.t[i].nev + (LP_MAXEV - LP.sc[i].top));
        for (s = 0; s < LP_SCENES; s++)
            n += LP.sc[i].c[s].len ? 5 : 0;
    }
    return n;
}

void session_info(int slot, slot_info_t *out)
{
    uint8_t h[16];
    out->used = 0;
    out->loops = 0;
    out->bpm10 = 0;
    if (!loupe_store_open(slot, 0))
        return;
    s_begin();
    if (r_get(h, 16) && h[0] == 'L' && h[1] == 'O' && h[2] == 'U' && h[3] == 'P' && h[4] >= 1 && h[4] <= 5) {
        out->used = 1;
        out->loops = h[6];
        out->bpm10 = (uint16_t)(h[7] | h[8] << 8);
    }
    loupe_store_close(0);
}

/* ------------------------------------------------------- the user patch bank --- */
/* "LUPB", version 1, UP_N, 0; a patch (44): used, engine, base preset, 0, the name (8, spaces after), its 32
 * parameters; the FNV-1a hash of everything before it (4) */
upatch_t UPATCH[UP_N];

int upatch_load(void)
{
    uint8_t h[8], r[44], x[4];
    int i, k, ok;
    lp_memset(UPATCH, 0, sizeof UPATCH);
    if (!loupe_store_open(LP_PATCH_SLOT, 0))
        return 0;
    s_begin();
    ok = r_get(h, 8) && h[0] == 'L' && h[1] == 'U' && h[2] == 'P' && h[3] == 'B' && h[4] == 1 && h[5] == UP_N;
    for (i = 0; ok && i < UP_N; i++) {
        upatch_t *u = &UPATCH[i];
        if (!r_get(r, 44)) {
            ok = 0;
            break;
        }
        u->used = (uint8_t)(r[0] && (r[1] == ENG_VA || r[1] == ENG_KEYS));
        u->eng = r[1];
        u->base = r[2];
        for (k = 0; k < UP_NAME; k++)
            u->name[k] = (char)(r[4 + k] >= ' ' && r[4 + k] < 127 ? r[4 + k] : ' ');
        u->name[UP_NAME] = 0;
        for (k = 0; k < UP_NPARAM; k++)
            u->p[k] = (uint8_t)(r[12 + k] & 127);
    }
    if (ok) {
        uint32_t want = shash;
        ok = r_raw(x, 4) && (x[0] | x[1] << 8 | x[2] << 16 | (uint32_t)x[3] << 24) == want;
    }
    loupe_store_close(0);
    if (!ok)
        lp_memset(UPATCH, 0, sizeof UPATCH);
    return ok;
}

/* (the Library) a patch bank in memory: its length when whole (magic, version, size, hash), else 0 */
int upatch_check_mem(const uint8_t *b, int n)
{
    uint8_t h[8], r[44], x[4];
    int i, ok, used;
    m_src = b;
    m_len = n;
    m_pos = 0;
    s_begin();
    ok = r_get(h, 8) && h[0] == 'L' && h[1] == 'U' && h[2] == 'P' && h[3] == 'B' && h[4] == 1 && h[5] == UP_N;
    for (i = 0; ok && i < UP_N; i++)
        ok = r_get(r, 44);
    if (ok) {
        uint32_t want = shash;
        ok = r_raw(x, 4) && (x[0] | x[1] << 8 | x[2] << 16 | (uint32_t)x[3] << 24) == want;
    }
    used = m_pos - (sfill - sn);
    m_src = 0;
    return ok ? used : 0;
}

int upatch_save(void)
{
    uint8_t h[8] = {'L', 'U', 'P', 'B', 1, UP_N, 0, 0}, r[44], x[4];
    int i, k;
    if (!loupe_store_open(LP_PATCH_SLOT, 1))
        return 0;
    s_begin();
    w_put(h, 8);
    for (i = 0; i < UP_N; i++) {
        const upatch_t *u = &UPATCH[i];
        lp_memset(r, 0, sizeof r);
        if (u->used) {
            r[0] = 1;
            r[1] = u->eng;
            r[2] = u->base;
            for (k = 0; k < UP_NAME; k++)
                r[4 + k] = (uint8_t)(u->name[k] ? u->name[k] : ' ');
            for (k = 0; k < UP_NPARAM; k++)
                r[12 + k] = u->p[k];
        }
        w_put(r, 44);
    }
    x[0] = (uint8_t)shash;
    x[1] = (uint8_t)(shash >> 8);
    x[2] = (uint8_t)(shash >> 16);
    x[3] = (uint8_t)(shash >> 24);
    w_raw(x, 4);
    w_flush();
    loupe_store_close(s_ok);
    return s_ok;
}

/* ---------------------------------------------------------- device settings --- */
/* "LSET", version 1, theme, met_auto, clock_src, the master volume + 1 (0: none, older files), the metronome on USB
 * audio (12 Dec; 0 in older files: off), (17 Dec; 0 in older files: the defaults) the keys' and the pads' velocity
 * curve + 1, the fixed velocity, the sustain pedal + 1, 0 x 2, a checksum (the sum of the 15 bytes before it) */
int settings_load(settings_t *out)
{
    uint8_t b[16];
    int k, sum = 0;
    if (!loupe_store_open(LP_SETTINGS_SLOT, 0))
        return 0;
    s_begin();
    if (!r_raw(b, 16)) {
        loupe_store_close(0);
        return 0;
    }
    loupe_store_close(0);
    for (k = 0; k < 15; k++)
        sum += b[k];
    if (b[0] != 'L' || b[1] != 'S' || b[2] != 'E' || b[3] != 'T' || b[4] != 1 || (sum & 255) != b[15])
        return 0;
    out->theme = b[5];
    out->met_auto = (uint8_t)(b[6] != 0);
    out->clock_src = (uint8_t)(b[7] <= CLK_TRS ? b[7] : CLK_INT);
    out->master = b[8] ? (uint8_t)((b[8] - 1) & 127) : 0xFF;
    out->usb_click = (uint8_t)(b[9] != 0);
    out->vel_keys = (uint8_t)(b[10] && b[10] <= VC_COUNT ? b[10] - 1 : VC_NORMAL);
    out->vel_pads = (uint8_t)(b[11] && b[11] <= VC_COUNT ? b[11] - 1 : VC_NORMAL);
    out->vel_fixed = (uint8_t)(b[12] ? lp_clamp(b[12], 1, 127) : 100);
    out->pedal_on = (uint8_t)(b[13] ? b[13] - 1 != 0 : 1);
    return 1;
}

int settings_save(const settings_t *in)
{
    uint8_t b[16] = {'L', 'S', 'E', 'T', 1};
    int k, sum = 0;
    b[5] = in->theme;
    b[6] = in->met_auto;
    b[7] = in->clock_src;
    b[8] = in->master <= 127 ? (uint8_t)(in->master + 1) : 0;
    b[9] = in->usb_click;
    b[10] = (uint8_t)(in->vel_keys + 1);
    b[11] = (uint8_t)(in->vel_pads + 1);
    b[12] = in->vel_fixed;
    b[13] = (uint8_t)(in->pedal_on + 1);
    for (k = 0; k < 15; k++)
        sum += b[k];
    b[15] = (uint8_t)sum;
    if (!loupe_store_open(LP_SETTINGS_SLOT, 1))
        return 0;
    s_begin();
    w_raw(b, 16);
    w_flush();
    loupe_store_close(s_ok);
    return s_ok;
}
