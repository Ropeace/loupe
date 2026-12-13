/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: the arpeggiator and note repeat (see arp.h). */
#include "arp.h"
#include "looper.h"
#include "synth.h"

arp_t ARP;
const char *const ARP_MODE_NAME[AM_COUNT] = {"UP", "DOWN", "UP+DN", "PLAYED", "RANDOM", "CHORD"};
const char *const ARP_RATE_NAME[AR_COUNT] = {"1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32"};
const uint16_t ARP_RATE_TICKS[AR_COUNT] = {480, 240, 160, 120, 80, 60};

#define NHELD 16
#define GRACE 30                 /* a key this late after a step (ticks) starts on it */

typedef struct {
    uint8_t n, note[NHELD], vel[NHELD];  /* the notes it plays from, in the order pressed */
    uint8_t down;                /* of them, keys still down (latch: the rest were let go) */
    uint8_t run, rep;            /* stepping; as note repeat (else the arp) */
    int32_t next;                /* the next step's tick */
    uint16_t pos;                /* steps played (the pattern's place) */
    uint8_t snd[NHELD], nsnd;    /* sounding now */
    int32_t off_at;              /* their note-off */
    uint8_t rvel;                /* note repeat: the velocity (pressure) */
} lane_t;

static lane_t ln[LP_NTRK];
static int32_t now;              /* the tick the steps follow: the play position, else the free-running tempo */
static uint32_t frac;
static uint32_t rnd = 0x2545F491u;

static int32_t floordiv(int32_t a, int32_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

void arp_init(void)
{
    int t;
    lp_memset(&ARP, 0, sizeof ARP);
    lp_memset(ln, 0, sizeof ln);
    for (t = 0; t < LP_NTRK; t++) {
        ARP.s[t].mode = AM_UP;
        ARP.s[t].rate = AR_16;
        ARP.s[t].oct = 1;
        ARP.s[t].gate = 60;
    }
    ARP.rep_rate = AR_16;
    now = 0;
    frac = 0;
}

static int32_t rate_of(int t)
{
    return ARP_RATE_TICKS[(ln[t].rep ? ARP.rep_rate : ARP.s[t].rate) % AR_COUNT];
}

static void release(int t)       /* what sounds stops */
{
    lane_t *L = &ln[t];
    int k;
    for (k = 0; k < L->nsnd; k++)
        arp_out(t, L->snd[k], 0, 0);
    L->nsnd = 0;
}

void arp_stop(int t)
{
    release(t);
    lp_memset(&ln[t], 0, sizeof ln[t]);
}

static int find(const lane_t *L, int note)
{
    int k;
    for (k = 0; k < L->n; k++)
        if (L->note[k] == note)
            return k;
    return -1;
}

static void drop(lane_t *L, int k)
{
    for (; k + 1 < L->n; k++) {
        L->note[k] = L->note[k + 1];
        L->vel[k] = L->vel[k + 1];
    }
    L->n--;
}

/* the step's notes into out (the pattern made from the held notes now) */
static int pattern_step(int t, uint8_t *out, uint8_t *vel)
{
    lane_t *L = &ln[t];
    const arp_set_t *s = &ARP.s[t];
    uint8_t ord[NHELD], ov[NHELD];
    int n = L->n, k, j, oct = lp_clamp(s->oct, 1, 4), len, i;
    if (!n)
        return 0;
    for (k = 0; k < n; k++) {
        ord[k] = L->note[k];
        ov[k] = L->vel[k];
    }
    if (s->mode != AM_PLAYED)                    /* by pitch */
        for (k = 1; k < n; k++)
            for (j = k; j > 0 && ord[j - 1] > ord[j]; j--) {
                uint8_t a = ord[j], b = ov[j];
                ord[j] = ord[j - 1];
                ov[j] = ov[j - 1];
                ord[j - 1] = a;
                ov[j - 1] = b;
            }
    if (L->rep || s->mode == AM_CHORD) {         /* every note, an octave a step (CHORD) */
        int o = L->rep ? 0 : (int)(L->pos % (unsigned)oct) * 12;
        for (k = 0, j = 0; k < n; k++)
            if (ord[k] + o <= 127) {
                out[j] = (uint8_t)(ord[k] + o);
                vel[j++] = L->rep && L->rvel ? L->rvel : ov[k];
            }
        return j;
    }
    len = n * oct;
    switch (s->mode) {
    case AM_DOWN: i = len - 1 - (int)(L->pos % (unsigned)len); break;
    case AM_UPDN:
        if (len < 2) {
            i = 0;
        } else {
            int per = 2 * len - 2, p = (int)(L->pos % (unsigned)per);
            i = p < len ? p : per - p;
        }
        break;
    case AM_RANDOM:
        rnd ^= rnd << 13;
        rnd ^= rnd >> 17;
        rnd ^= rnd << 5;
        i = (int)(rnd % (unsigned)len);
        break;
    default: i = (int)(L->pos % (unsigned)len); break;   /* UP, PLAYED */
    }
    k = ord[i % n] + (i / n) * 12;
    if (k > 127)
        k = ord[i % n];
    out[0] = (uint8_t)k;
    vel[0] = ov[i % n];
    return 1;
}

static void step(int t, int32_t at)
{
    lane_t *L = &ln[t];
    uint8_t out[NHELD], vel[NHELD];
    int n = pattern_step(t, out, vel), k, r = rate_of(t);
    int gate = L->rep ? 50 : lp_clamp(ARP.s[t].gate, 10, 100);
    release(t);
    for (k = 0; k < n; k++) {
        arp_out(t, out[k], vel[k], 1);
        L->snd[k] = out[k];
    }
    L->nsnd = (uint8_t)n;
    L->off_at = at + (r * gate / 100 > 10 ? r * gate / 100 : 10);
    if (gate >= 100)
        L->off_at = at + r;                      /* legato: it ends as the next begins */
    L->pos++;
    L->next = at + r;
}

int arp_note(int t, int note, int vel, int on)
{
    lane_t *L;
    int rep, k;
    if (t < 0 || t >= LP_NTRK)
        return 0;
    L = &ln[t];
    rep = !ARP.s[t].on && ARP.rep_on && synth_engine(t) == ENG_DRUMS;
    if (!on) {
        k = find(L, note);
        if (k < 0)
            return 0;                            /* not one of ours (held from before it was on): as played */
        if (L->rep || !ARP.s[t].latch) {
            drop(L, k);
            if (L->down)
                L->down--;
            if (!L->n && L->rep)
                release(t);
            if (!L->n)
                L->run = 0;                      /* (the arp's last note ends at its gate) */
        } else if (L->down) {
            L->down--;                           /* latched: it plays on */
        }
        return 1;
    }
    if (!ARP.s[t].on && !rep)
        return 0;
    if (L->n && L->rep != rep) {                 /* the other kind was running: from scratch */
        release(t);
        L->n = L->down = 0;
        L->run = 0;
    }
    L->rep = (uint8_t)rep;
    if (!L->rep && ARP.s[t].latch && !L->down) { /* latched notes, all let go: a new chord replaces them */
        L->n = 0;
    }
    if (find(L, note) < 0 && L->n < NHELD) {
        L->note[L->n] = (uint8_t)note;
        L->vel[L->n] = (uint8_t)lp_clamp(vel, 1, 127);
        L->n++;
    }
    L->down++;
    if (L->rep) {                                /* a hit: at once; its repeats on the grid from half a step on */
        int32_t r = rate_of(t);
        L->rvel = 0;
        arp_out(t, note, lp_clamp(vel, 1, 127), 1);
        arp_out(t, note, 0, 0);
        if (!L->run) {
            L->next = (floordiv(now + r / 2, r) + 1) * r;
            L->run = 1;
        }
        return 1;
    }
    if (!L->run) {
        int32_t r = rate_of(t), g = floordiv(now, r) * r;
        L->pos = 0;
        L->run = 1;
        if (now - g <= GRACE)
            step(t, g);                          /* on the step (or just after it): now */
        else
            L->next = g + r;
    }
    return 1;
}

void arp_press(int t, int v)
{
    if (t >= 0 && t < LP_NTRK && ln[t].rep && v > 0)
        ln[t].rvel = (uint8_t)lp_clamp(v, 1, 127);
}

void arp_block(void)
{
    int t;
    if (LP.xport != XP_STOPPED) {
        now = LP.gtick;
        frac = LP.gfrac;
    } else {                                     /* stopped: the tempo runs on */
        frac += looper_tick_inc();
        now += (int32_t)(frac >> 16);
        frac &= 0xFFFFu;
    }
    for (t = 0; t < LP_NTRK; t++) {
        lane_t *L = &ln[t];
        int32_t r;
        if (L->nsnd && now >= L->off_at && (!L->run || L->off_at < L->next || now < L->next))
            release(t);
        if (!L->run)
            continue;
        r = rate_of(t);
        if (L->next > now + 2 * r || L->next < now - r)
            L->next = (floordiv(now, r) + 1) * r;   /* the position jumped (start, stop, a new tempo source) */
        if (now >= L->next) {
            if (L->rep) {
                uint8_t vel = L->rvel ? L->rvel : L->vel[L->n ? L->n - 1 : 0];
                int k;
                for (k = 0; k < L->n; k++) {
                    arp_out(t, L->note[k], L->rvel ? vel : L->vel[k], 1);
                    arp_out(t, L->note[k], 0, 0);
                }
                L->next += r;
            } else {
                step(t, L->next);
            }
        }
    }
}

void arp_set(int t, int f, int v)
{
    arp_set_t *s;
    if (t < 0 || t >= LP_NTRK)
        return;
    s = &ARP.s[t];
    switch (f) {
    case AS_ON:
        s->on = (uint8_t)(v != 0);
        arp_stop(t);
        break;
    case AS_MODE: s->mode = (uint8_t)lp_clamp(v, 0, AM_COUNT - 1); break;
    case AS_RATE: s->rate = (uint8_t)lp_clamp(v, 0, AR_COUNT - 1); break;
    case AS_OCT: s->oct = (uint8_t)lp_clamp(v, 1, 4); break;
    case AS_GATE: s->gate = (uint8_t)lp_clamp(v, 10, 100); break;
    case AS_LATCH:
        s->latch = (uint8_t)(v != 0);
        if (!s->latch && !ln[t].down && !ln[t].rep) {   /* let go of the latched notes */
            ln[t].n = 0;
            ln[t].run = 0;
        }
        break;
    default: break;
    }
}

void arp_repeat(int on, int rate)
{
    int t;
    ARP.rep_rate = (uint8_t)lp_clamp(rate, 0, AR_COUNT - 1);
    if (ARP.rep_on && !on)
        for (t = 0; t < LP_NTRK; t++)
            if (ln[t].rep)
                arp_stop(t);
    ARP.rep_on = (uint8_t)(on != 0);
}
