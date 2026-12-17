#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Marius Tarceatu (Loupe)
"""Loupe's piano tables (src/piano_tables.h): the strings' measured shape, worked out once here so a note's start
needs no square roots or logarithms on the keyboard.

  PN_INH8    how far each partial of each note sits above k x the note (the strings' stiffness: B), 1/8 cents
  PN_STR8    the tuning's stretch (as a tuner sets a piano: the bass a little flat, the treble a little sharp)
  PN_SIG0    how fast each note's fundamental fades once the first, quick fall is over (per second, Q16)
  PN_LOGK8   1200 log2(k), 1/8 cents: partial k's place above the note
  PN_TILT    the partials' gentle fall with their number (Q15)
  PN_HAM     the hammer's felt: a low-pass, 12 dB an octave above its corner, by cents from it (Q15)
  PN_BOARD   the soundboard: how well it sends each pitch into the air (weak in the deep bass, Q15 by semitone)

  python3 tools/gen_piano.py      (writes src/piano_tables.h)
"""
import math
import os

LO, HI, KMAX = 21, 108, 40
OUT = os.path.join(os.path.dirname(__file__), "..", "src", "piano_tables.h")


def B(n):
    """Inharmonicity coefficient (Young, Fletcher): least around the bass/tenor break, rising to ~0.01 at the top."""
    if n <= 40:
        lb = -3.75 + (40 - n) * 0.02
    elif n <= 60:
        lb = -3.75 + (n - 40) * (0.35 / 20)
    else:
        lb = -3.4 + (n - 60) * (1.5 / 48)
    return 10 ** lb


def stretch_cents(n):
    """The Railsback curve, roughly."""
    return 0.013 * (n - 60) ** 2 if n > 60 else -0.015 * (60 - n) ** 2


def t60(n):
    """Seconds for the fundamental's slow fall (the aftersound) to drop 60 dB."""
    return 20.0 * 2 ** ((60 - n) / 24.0) if n <= 60 else 20.0 * 2 ** (-(n - 60) / 16.0)


def board_db(f):
    pts = [(20, -24), (30, -18), (45, -12), (60, -7), (80, -4), (110, -1.5), (160, 0), (250, 1), (400, 1.5),
           (600, 1), (1000, 0), (1600, -0.5), (2500, -1.5), (4000, -3.5), (6000, -6.5), (9000, -11), (14000, -17),
           (20000, -24)]
    if f <= pts[0][0]:
        return pts[0][1]
    for (f0, d0), (f1, d1) in zip(pts, pts[1:]):
        if f <= f1:
            t = math.log(f / f0) / math.log(f1 / f0)
            return d0 + (d1 - d0) * t
    return pts[-1][1]


def main():
    rows = []
    rows.append("/* SPDX-License-Identifier: GPL-3.0-only */")
    rows.append("/* Copyright (C) 2026 Marius Tarceatu (Loupe) */")
    rows.append("/* Loupe's piano tables: written by tools/gen_piano.py (do not edit) */")
    rows.append(f"#define PN_LO {LO}")
    rows.append(f"#define PN_HI {HI}")
    rows.append(f"#define PN_KMAX {KMAX}")
    inh = []
    for n in range(LO, HI + 1):
        b = B(n)
        r = []
        for k in range(1, KMAX + 1):
            c = 1200 * math.log2(math.sqrt(1 + b * k * k))
            r.append(min(65535, round(c * 8)))
        inh.append(r)
    rows.append(f"static const uint16_t PN_INH8[{HI - LO + 1}][PN_KMAX] = {{")
    for n, r in zip(range(LO, HI + 1), inh):
        rows.append("    {" + ",".join(str(x) for x in r) + f"}},   /* {n} */")
    rows.append("};")
    rows.append(f"static const int16_t PN_STR8[{HI - LO + 1}] = {{")
    v = [round(stretch_cents(n) * 8) for n in range(LO, HI + 1)]
    for i in range(0, len(v), 16):
        rows.append("    " + ", ".join(str(x) for x in v[i:i + 16]) + ",")
    rows.append("};")
    rows.append(f"static const uint32_t PN_SIG0[{HI - LO + 1}] = {{")
    v = [round(6.9078 / t60(n) * 65536) for n in range(LO, HI + 1)]
    for i in range(0, len(v), 12):
        rows.append("    " + ", ".join(str(x) for x in v[i:i + 12]) + ",")
    rows.append("};")
    v = [0] + [round(1200 * math.log2(k) * 8) for k in range(1, KMAX + 1)]
    rows.append(f"static const uint16_t PN_LOGK8[PN_KMAX + 1] = {{" + ", ".join(str(x) for x in v) + "};")
    v = [0] + [round(32767 * k ** -0.15) for k in range(1, KMAX + 1)]
    rows.append(f"static const uint16_t PN_TILT[PN_KMAX + 1] = {{" + ", ".join(str(x) for x in v) + "};")
    v = [round(32767 / (1 + 2 ** (d / 600.0))) for d in range(-6000, 6001, 100)]
    rows.append("/* the felt, by cents from its corner: -6000 .. +6000 in steps of 100 */")
    rows.append(f"static const uint16_t PN_HAM[{len(v)}] = {{")
    for i in range(0, len(v), 16):
        rows.append("    " + ", ".join(str(x) for x in v[i:i + 16]) + ",")
    rows.append("};")
    v = [round(32767 * 10 ** (board_db(440 * 2 ** ((m - 69) / 12)) / 20) / 10 ** (1.5 / 20)) for m in range(0, 136)]
    rows.append("/* the soundboard, by the partial's pitch in semitones (MIDI numbers 0 .. 135) */")
    rows.append(f"static const uint16_t PN_BOARD[136] = {{")
    for i in range(0, len(v), 16):
        rows.append("    " + ", ".join(str(x) for x in v[i:i + 16]) + ",")
    rows.append("};")
    with open(OUT, "w") as f:
        f.write("\n".join(rows) + "\n")
    print("wrote", OUT)


if __name__ == "__main__":
    main()
