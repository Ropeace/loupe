#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Marius Tarceatu (Loupe)
"""The piano sound check's score (for tools/piano_demo.c): touch, range, a long chord, the dampers, repeated notes,
a short ballad (Loupe's own) with the pedal, a run, then the same four bars on the other presets.

  python3 tools/piano_score.py build/piano_score.txt   (prints the sections' start times)
"""
import sys

ev = []          # (ms, kind, a, b)
marks = []       # (ms, title)
PRESETS = {"GRAND": 0, "MELLOW GRAND": 1, "BRIGHT GRAND": 2, "UPRIGHT": 3, "HONKY TONK": 4}


class Hands:
    """Notes with key-down and key-up times, and the sustain pedal: a key let go while the pedal is down sounds on
    until the pedal comes up (as on the keyboard: Loupe holds the note-off)."""

    def __init__(self):
        self.notes = []          # (t_on, t_off, note, vel)
        self.pedal = []          # (t_down, t_up)

    def play(self, t, note, vel, dur):
        self.notes.append((t, t + dur, note, vel))

    def ped(self, t0, t1):
        self.pedal.append((t0, t1))

    def emit(self):
        for t_on, t_off, n, v in self.notes:
            off = t_off
            for p0, p1 in self.pedal:
                if p0 <= t_off < p1:
                    off = p1
            ev.append((int(t_on), "on", n, v))
            ev.append((int(off), "off", n, 0))


def mark(t, title):
    marks.append((t, title))


N = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}


def nn(s):
    """'C4' -> 60, 'F#3' -> 54."""
    acc = 1 if "#" in s else -1 if "b" in s[1:] else 0
    return 12 * (int(s[-1]) + 1) + N[s[0]] + acc


def ballad(h, t0, beat, bars, vel_lh=58, vel_rh=78):
    """Loupe's own little ballad: left hand broken chords in eighths (the pedal changed each bar), right hand a tune."""
    lh = {"C": ["C2", "G2", "C3", "E3", "G3", "E3", "C3", "G2"],
          "Am": ["A1", "E2", "A2", "C3", "E3", "C3", "A2", "E2"],
          "F": ["F1", "C2", "F2", "A2", "C3", "A2", "F2", "C2"],
          "G": ["G1", "D2", "G2", "B2", "D3", "B2", "G2", "D2"],
          "Em": ["E2", "B2", "E3", "G3", "B3", "G3", "E3", "B2"]}
    chords = [["C"], ["Am"], ["F"], ["G"], ["C"], ["Em"], ["F", "G"], ["C"]][:bars]
    tune = [[("E4", 1), ("G4", 1), ("C5", 2)],
            [("B4", 1), ("A4", 1), ("E4", 2)],
            [("F4", 1), ("A4", 1), ("C5", 1), ("D5", 1)],
            [("B4", 2), ("G4", 2)],
            [("E5", 1), ("D5", 1), ("C5", 1), ("G4", 1)],
            [("B4", 1), ("C5", 0.5), ("B4", 0.5), ("G4", 2)],
            [("A4", 1), ("C5", 1), ("B4", 1), ("D5", 1)],
            [("C5", 4)]][:bars]
    for b in range(bars):
        tb = t0 + b * 4 * beat
        h.ped(tb + 40, tb + 4 * beat - 30)                 # the pedal: down after the bar's first note, up just before the next
        cs = chords[b]
        for i in range(8):
            c = cs[0] if len(cs) == 1 or i < 4 else cs[1]
            pat = lh[c]
            v = vel_lh + (8 if i == 0 else 0) + (i % 2) * -4
            h.play(tb + i * beat / 2, nn(pat[i]), v, beat / 2 * 0.9)
        t = tb
        for note, d in tune[b]:
            v = vel_rh + (6 if t == tb else 0)
            h.play(t, nn(note), v, d * beat * 0.95)
            t += d * beat
        if b == bars - 1 and bars == 8:                    # the last bar: a chord under the tune
            for n in ("C4", "E4", "G4"):
                h.play(tb + 10, nn(n), vel_rh - 14, 4 * beat * 0.95)
    return t0 + bars * 4 * beat


def main(path):
    t = 500
    ev.append((0, "preset", PRESETS["GRAND"], 0))
    # 1. touch: one note, soft to hard
    mark(t, "GRAND: middle C, soft to hard (velocity 20, 40, 60, 80, 100, 120, 127)")
    h = Hands()
    for v in (20, 40, 60, 80, 100, 120, 127):
        h.play(t, 60, v, 1300)
        t += 1700
    h.emit()
    t += 600
    # 2. across the keyboard
    mark(t, "GRAND: across the keyboard, A0 to C8, each held (velocity 95)")
    h = Hands()
    for n, d in (("A0", 4200), ("C2", 3800), ("C3", 3200), ("C4", 3000), ("C5", 2600), ("C6", 2400), ("C7", 2000),
                 ("C8", 1600)):
        h.play(t, nn(n), 95, d - 300)
        t += d
    h.emit()
    t += 600
    # 3. a long chord with the pedal
    mark(t, "GRAND: a chord left to ring 9 s (the beating and the long fall)")
    h = Hands()
    for i, n in enumerate(("C2", "G2", "E3", "C4", "E4", "G4")):
        h.play(t + i * 6, nn(n), 88, 9000)
    h.emit()
    t += 9800
    # 4. the dampers, repeated notes
    mark(t, "GRAND: staccato (the dampers), then the same notes held, then one key repeated")
    h = Hands()
    arp = ["C4", "E4", "G4", "C5", "E5", "G5", "C6", "G5", "E5", "C5", "G4", "E4", "C4"]
    for n in arp:
        h.play(t, nn(n), 76, 90)
        t += 160
    t += 500
    for n in arp:
        h.play(t, nn(n), 76, 420)
        t += 160
    t += 900
    for i in range(10):
        h.play(t, nn("G4"), 70 + (i % 3) * 8, 80)
        t += 125
    h.emit()
    t += 1500
    # 5. the ballad
    mark(t, "GRAND: a little ballad, 72 BPM, with the pedal changed each bar")
    h = Hands()
    t = ballad(h, t, 60000 / 72, 8)
    h.emit()
    t += 4500
    # 6. a run, and a last chord
    mark(t, "GRAND: a two-octave run up and down, then a chord")
    h = Hands()
    sc = [nn(x) for x in ("C4", "D4", "E4", "F4", "G4", "A4", "B4", "C5", "D5", "E5", "F5", "G5", "A5", "B5", "C6")]
    for n in sc + sc[-2::-1]:
        h.play(t, n, 82, 140)
        t += 150
    t += 250
    for i, n in enumerate(("C2", "C3", "G3", "C4", "E4", "G4", "C5")):
        h.play(t + i * 5, nn(n), 100, 4800)
    h.emit()
    t += 6500
    # 7. the presets
    for name in ("MELLOW GRAND", "BRIGHT GRAND", "UPRIGHT", "HONKY TONK"):
        ev.append((int(t), "preset", PRESETS[name], 0))
        t += 200
        mark(t, f"{name}: the ballad's first four bars")
        h = Hands()
        t = ballad(h, t, 60000 / 80, 4)
        h.emit()
        t += 3200
    ev.append((int(t), "end", 0, 0))
    ev.sort(key=lambda e: (e[0], 0 if e[1] in ("preset", "off") else 1))
    with open(path, "w") as f:
        for ms, kind, a, b in ev:
            f.write(f"{ms} {kind} {a} {b}\n")
    for ms, title in marks:
        print(f"{int(ms) // 60000}:{int(ms) // 1000 % 60:02d}  {title}")
    print(f"length {int(t) // 60000}:{int(t) // 1000 % 60:02d}")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "build/piano_score.txt")
