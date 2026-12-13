/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Marius Tarceatu (Loupe) */
/* Loupe: MIDI out. The audio context queues whole messages (clock as master, the External tracks' notes and CCs);
 * the platform takes them with loupe_midi_out and sends them on its ports. A single-producer, single-consumer byte
 * ring: a message that doesn't fit is dropped whole. */
#include "loupe.h"
#include "loupe_api.h"

#define MO_SIZE 1024u
static uint8_t mo_buf[MO_SIZE];
static volatile uint32_t mo_w, mo_r;   /* written / read, counting up (wraps as uint32) */

static int msg_len(int status)
{
    if (status >= 0xF8)
        return 1;                       /* real time */
    if ((status & 0xF0) == 0xC0 || (status & 0xF0) == 0xD0)
        return 2;
    return 3;
}

void midi_send(int status, int d1, int d2)
{
    uint32_t w = mo_w, n = (uint32_t)msg_len(status);
    if (MO_SIZE - (w - mo_r) < n)
        return;
    mo_buf[w % MO_SIZE] = (uint8_t)status;
    if (n > 1)
        mo_buf[(w + 1) % MO_SIZE] = (uint8_t)(d1 & 127);
    if (n > 2)
        mo_buf[(w + 2) % MO_SIZE] = (uint8_t)(d2 & 127);
    mo_w = w + n;                       /* published once the bytes are in */
}

int loupe_midi_out(uint8_t *buf, int max)
{
    uint32_t r = mo_r, w = mo_w;
    int got = 0;
    while (r != w) {
        int n = msg_len(mo_buf[r % MO_SIZE]), k;
        if (got + n > max)
            break;
        for (k = 0; k < n; k++)
            buf[got++] = mo_buf[(r + (uint32_t)k) % MO_SIZE];
        r += (uint32_t)n;
    }
    mo_r = r;
    return got;
}
