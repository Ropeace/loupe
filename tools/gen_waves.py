#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Marius Tarceatu (Loupe)
"""The wavetable engine's tables (src/wave_tables.h, 10 Dec): 8 banks of 8 single-cycle waves, Loupe's own, made
here from their formulas: BASIC (sine, triangle, saw, square, pulses), PULSE (widths 50 % to 4 %), SYNC (a saw
hard-synced at rising ratios), FM (a sine phase-modulated, the index rising, then at twice the rate), VOCAL (the
vowels A E I O U and four between, formants over a 110 Hz voice), RESO (a saw through a resonance sweeping up),
ORGAN (drawbar registrations) and DIGITAL (sparse, glassy harmonic sets).

Each wave is kept five times, for the octaves where its harmonics stay under ~19 kHz (no aliasing): 64 harmonics in
256 points, 32 in 128, 16 in 64, 8 in 32 and 4 in 32 (512 points a wave, int16: 64 KB in all). Each wave has the same
loudness (RMS), within its peak.

    python3 tools/gen_waves.py [--png waves.png]          (needs numpy; the result is committed)
"""
import argparse, pathlib
import numpy as np

HI = 4096                                   # points a cycle where the waves are drawn before their harmonics are taken
LEVELS = [(64, 256), (32, 128), (16, 64), (8, 32), (4, 32)]
RMS = 11000.


def t():
    return np.arange(HI) / HI


def saw():
    return 1 - 2 * t()


def pulse(d):
    return np.where(t() < d, 1., -1.) - (2 * d - 1)


def tri():
    x = t()
    return np.where(x < .5, 4 * x - 1, 3 - 4 * x)


def spectrum(amps, phases=None):
    """a wave from its harmonics' amplitudes (index 1 = the fundamental)"""
    h = np.zeros(HI // 2 + 1, complex)
    a = np.asarray(amps, float)
    ph = np.zeros(len(a)) if phases is None else np.asarray(phases)
    h[1:len(a)] = a[1:] * np.exp(1j * (ph[1:] - np.pi / 2)) * HI / 2
    return np.fft.irfft(h, HI)


def basic():
    s = np.sin(2 * np.pi * t())
    return [s, tri(), .5 * tri() + .5 * saw(), saw(), .5 * saw() + .5 * pulse(.5), pulse(.5), pulse(.25), pulse(.12)]


def pwm():
    return [pulse(d) for d in (.5, .42, .35, .28, .21, .15, .09, .04)]


def sync():
    return [1 - 2 * ((r * t()) % 1.) for r in (1., 1.5, 2., 2.6, 3.3, 4.2, 5.4, 7.)]


def fm():
    x = 2 * np.pi * t()
    return [np.sin(x + i * np.sin(m * x)) for m, i in ((1, 0.), (1, .8), (1, 1.6), (1, 2.6), (2, 1.), (2, 2.), (2, 3.2),
                                                       (3, 4.))]


def vocal():
    vowels = [(730, 1090, 2440), (660, 1720, 2410), (530, 1840, 2480), (270, 2290, 3010), (490, 1350, 1690),
              (570, 840, 2410), (300, 870, 2240), (520, 1190, 2390)]          # A AE E I ER O U UH
    f0, out = 110., []
    hs = np.arange(65) * f0
    for v in vowels:
        a = np.zeros(65)
        for k, fc in enumerate(v):
            bw = (80, 100, 140)[k]
            a[1:] += (1., .6, .3)[k] / np.sqrt(1 + ((hs[1:] - fc) / (bw / 2)) ** 2)
        a[1:] *= hs[1:] ** -.3 * (1 + 0 * hs[1:])
        a[1:] += .15 / np.arange(1, 65)                                           # (the voice under the formants)
        out.append(spectrum(a))
    return out


def reso():
    out = []
    for k in (2, 3, 5, 8, 12, 18, 26, 38):
        h = np.arange(65, dtype=float)
        a = np.zeros(65)
        a[1:] = 1 / h[1:] * (1 + 6 / np.sqrt(1 + ((h[1:] - k) / (.08 * k + .6)) ** 2))
        out.append(spectrum(a, phases=np.zeros(65)))
    return out


def organ():
    regs = ['8000000', '8800000', '8880000', '8808000', '8888000', '8060808', '8888888', '6875430']   # 8' 4' 2 2/3' 2' 1 3/5' 1 1/3' 1'
    harm = (1, 2, 3, 4, 5, 6, 8)
    out = []
    for r in regs:
        a = np.zeros(65)
        for d, hh in zip(r, harm):
            if d != '0':
                a[hh] += 10 ** (-(8 - int(d)) * 3 / 20)
        out.append(spectrum(a))
    return out


def digital():
    sets = [(1,), (1, 3), (1, 4, 9), (1, 5, 11, 17), (1, 7, 15, 23), (2, 7, 13, 21, 29), (1, 9, 19, 31, 43),
            (3, 11, 23, 37, 53, 61)]
    out = []
    for s in sets:
        a = np.zeros(65)
        for i, hh in enumerate(s):
            a[hh] = .8 ** i
        out.append(spectrum(a, phases=np.array([(k * k * .7) % (2 * np.pi) for k in range(65)])))
    return out


BANKS = [('BASIC', basic), ('PULSE', pwm), ('SYNC', sync), ('FM', fm), ('VOCAL', vocal), ('RESO', reso),
         ('ORGAN', organ), ('DIGITAL', digital)]


def levels(w):
    """a wave's five band-limited copies, the same gain for all (from the first's loudness)"""
    c = np.fft.rfft(w)
    c[0] = 0
    out = []
    for hmax, n in LEVELS:
        cc = np.zeros(n // 2 + 1, complex)
        k = np.arange(1, hmax + 1)
        taper = np.where(k > hmax * .75, np.cos((k - hmax * .75) / (hmax * .25) * np.pi / 2) ** 2 * .9 + .1, 1.)
        cc[1:hmax + 1] = c[1:hmax + 1] * taper * n / HI
        out.append(np.fft.irfft(cc, n))
    g = RMS / max(np.sqrt(np.mean(out[0] ** 2)), 1e-9)
    pk = max(np.abs(o).max() for o in out)
    g = min(g, 32000. / pk)
    return [np.round(o * g).astype(np.int16) for o in out]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--png')
    a = ap.parse_args()
    data, names = [], []
    for name, f in BANKS:
        ws = f()
        assert len(ws) == 8, name
        names.append(name)
        data.append([np.concatenate(levels(w)) for w in ws])
    arr = np.array(data)                                         # 8 x 8 x 512
    out = pathlib.Path(__file__).resolve().parent.parent / 'src' / 'wave_tables.h'
    lines = ['/* SPDX-License-Identifier: GPL-3.0-only */',
             '/* the wavetable engine\'s banks: 8 of 8 waves, each kept for five octaves (64 harmonics in 256 points, 32',
             ' * in 128, 16 in 64, 8 in 32, 4 in 32). Generated by tools/gen_waves.py (do not edit) */',
             '#define WT_NB 8',
             '#define WT_NW 8',
             '#define WT_LEN 512',
             'static const char *const WT_BANK_NAMES[WT_NB] = {' + ', '.join(f'"{n}"' for n in names) + '};',
             'static const int16_t WT_DATA[WT_NB][WT_NW][WT_LEN] = {']
    for b in arr:
        lines.append('    {')
        for w in b:
            lines.append('        {')
            for i in range(0, WT_LEN := 512, 16):
                lines.append('            ' + ', '.join(str(int(v)) for v in w[i:i + 16]) + ',')
            lines.append('        },')
        lines.append('    },')
    lines.append('};')
    out.write_text('\n'.join(lines) + '\n')
    print(f'{out}: {arr.size * 2} bytes')
    if a.png:
        import matplotlib
        matplotlib.use('Agg')
        import matplotlib.pyplot as plt
        fig, ax = plt.subplots(8, 8, figsize=(16, 12))
        for i in range(8):
            for j in range(8):
                ax[i][j].plot(arr[i, j, :256])
                ax[i][j].set_ylim(-33000, 33000)
                ax[i][j].axis('off')
            ax[i][0].set_title(names[i], fontsize=8, loc='left')
        fig.savefig(a.png, dpi=60)


if __name__ == '__main__':
    main()
