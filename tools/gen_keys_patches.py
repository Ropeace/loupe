#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Marius Tarceatu (Loupe)
"""The DX7 keys' bank: Loupe's own 6-operator patches (no factory ROM data of any instrument) with the knob
settings each preset starts from.

  tools/gen_keys_patches.py src/keys_patches.h

A patch is the classic 155-byte single-voice layout msfa reads (third_party/felucca-fm6/fm6_core.c, FP_*):
six operators (OP1..OP6 here; the record starts with OP6, as the format does), each with a 4-rate / 4-level
envelope (99 fastest / loudest), output level, ratio (coarse 0 = 0.5, fine 1/100) or fixed frequency, detune
(7 = none), velocity sensitivity (KVS 0..7), key rate scaling (RS 0..7) and level scaling around a break point
(BP 39 = middle C; depths LD / RD, curves 0 -LIN 1 -EXP 2 +EXP 3 +LIN); then the voice: pitch envelope,
algorithm 1..32, feedback 0..7, LFO, transpose (24 = none).

The electric pianos follow the usual FM recipe: algorithm 5 (three two-operator stacks, OP2 -> OP1, OP4 -> OP3,
OP6 -> OP5 with the feedback). One stack is the body (1:1, its modulator very velocity sensitive: soft notes round,
hard notes bark), one the tine (a high ratio that dies fast: the "ding"), one the bite (1:1 with feedback).
Carriers decay slowly and faster up the keyboard; the modulators are tamed above middle C.
"""
import sys
from pathlib import Path


def op(r=(99, 99, 99, 99), l=(99, 99, 99, 0), ol=0, fc=1, ff=0, det=7, mode=0, kvs=0, ams=0, rs=0,
       bp=39, ld=0, rd=0, lc=0, rc=0):
    return dict(r=r, l=l, ol=ol, fc=fc, ff=ff, det=det, mode=mode, kvs=kvs, ams=ams, rs=rs, bp=bp, ld=ld, rd=rd,
                lc=lc, rc=rc)


OFF = op(ol=0)


def voice(name, alg, ops, fb=0, lfs=35, lfd=0, lpmd=0, lamd=0, lfw=4, lpms=0, trnsp=24,
          pr=(99, 99, 99, 99), pl=(50, 50, 50, 50)):
    """the 155-byte record (OP6 first); alg 1..32"""
    assert len(ops) == 6 and 1 <= alg <= 32 and len(name) <= 10
    v = []
    for o in reversed(ops):                        # OP6 .. OP1
        assert all(0 <= x <= 99 for x in o["r"] + o["l"]) and 0 <= o["ol"] <= 99 and 0 <= o["kvs"] <= 7
        v += list(o["r"]) + list(o["l"]) + [o["bp"], o["ld"], o["rd"], o["lc"], o["rc"], o["rs"], o["ams"],
                                            o["kvs"], o["ol"], o["mode"], o["fc"], o["ff"], o["det"]]
    v += list(pr) + list(pl) + [alg - 1, fb, 1, lfs, lfd, lpmd, lamd, 1, lfw, lpms, trnsp]
    v += [ord(c) for c in name.ljust(10)]
    assert len(v) == 155
    return v


# Envelope arithmetic (msfa): a rate R falls about 38 dB (99 -> 48) in ~0.9 s at R 40, 0.3 s at 50, 0.1 s at 60
# (each 6 or so doubles the speed; RS adds speed up the keyboard). A modulator's output level sets the FM index:
# OL 99 ~ 6 rad, 90 ~ 2.9, 85 ~ 1.9, 80 ~ 1.25, 70 ~ 0.5, 62 ~ 0.26 (0.75 dB a step); KVS 7 takes ~14 steps off a
# soft note (velocity 64). Carriers with the same ratio beat against each other: the second and third sit well
# below the first, so the beating colours the tone without hollowing it out.
CAR = dict(r=(96, 26, 22, 64), l=(99, 82, 0, 0))             # a fast strike, a long fall (to silence while held)
CAR_LONG = dict(r=(95, 23, 20, 60), l=(99, 88, 0, 0))

PATCHES = [
    # name, patch, knobs: BRIGHT HARD CUT RES ATK DEC REL DETUNE / TRATE TDEPTH FENV VELF KTRK DRIVE CHORUS VOL
    ("TINE EP", voice("TINE EP", 5, [
        op(**CAR, ol=99, kvs=5, rs=3),
        op(r=(95, 38, 30, 70), l=(99, 76, 0, 0), ol=76, kvs=7, rs=3, rd=24),           # body 1:1
        op(**CAR, ol=90, kvs=5, det=8, rs=3),
        op(r=(97, 42, 36, 64), l=(99, 66, 0, 0), ol=84, fc=14, kvs=6, rs=4, rd=40),    # the tine 14:1
        op(**CAR, ol=82, kvs=5, det=6, rs=3),
        op(r=(95, 40, 30, 64), l=(99, 72, 0, 0), ol=64, kvs=7, rs=3, rd=30)], fb=4),   # bite
     (64, 64, 127, 0, 64, 64, 64, 16, 88, 0, 64, 0, 0, 0, 45, 72)),
    ("SUITCASE", voice("SUITCASE", 5, [
        op(**CAR_LONG, ol=99, kvs=5, rs=3),
        op(r=(95, 36, 28, 70), l=(99, 74, 0, 0), ol=82, kvs=7, rs=3, rd=30),
        op(**CAR_LONG, ol=86, kvs=5, det=8, rs=3),
        op(r=(97, 44, 38, 64), l=(99, 60, 0, 0), ol=74, fc=14, kvs=5, rs=4, rd=40),
        op(**CAR_LONG, ol=84, kvs=5, det=6, rs=3),
        op(r=(95, 38, 28, 64), l=(99, 70, 0, 0), ol=72, kvs=7, rs=3, rd=36)], fb=5),
     (62, 70, 127, 0, 64, 64, 64, 10, 82, 70, 64, 0, 0, 22, 0, 95)),
    ("WURLY", voice("WURLY", 5, [
        op(r=(98, 30, 24, 68), l=(99, 78, 0, 0), ol=99, kvs=5, rs=3),
        op(r=(97, 40, 32, 72), l=(99, 70, 0, 0), ol=78, kvs=7, rs=3, rd=36),           # 1:1, barks when hit
        op(r=(98, 30, 24, 68), l=(99, 80, 0, 0), ol=90, kvs=4, det=8, rs=3),
        op(r=(97, 44, 34, 70), l=(99, 64, 0, 0), ol=84, fc=2, kvs=6, rs=3, rd=40),     # 1:2: odd harmonics, reedy
        op(r=(98, 30, 24, 68), l=(99, 80, 0, 0), ol=80, kvs=4, det=6, rs=3),
        op(r=(97, 46, 36, 70), l=(99, 60, 0, 0), ol=62, kvs=7, rs=3, rd=30)], fb=6),
     (64, 64, 127, 0, 64, 60, 60, 8, 92, 45, 64, 0, 0, 36, 0, 80)),
    ("SOFT EP", voice("SOFT EP", 5, [
        op(**CAR_LONG, ol=99, kvs=5, rs=2),
        op(r=(94, 34, 28, 68), l=(99, 74, 0, 0), ol=70, kvs=6, rs=3, rd=30),
        op(**CAR_LONG, ol=86, kvs=5, det=8, rs=2),
        op(r=(96, 42, 36, 62), l=(99, 62, 0, 0), ol=78, fc=14, kvs=5, rs=4, rd=50),
        op(**CAR_LONG, ol=82, kvs=5, det=6, rs=2),
        op(r=(94, 34, 28, 62), l=(99, 70, 0, 0), ol=54, kvs=5, rs=3, rd=36)], fb=2),
     (64, 56, 110, 0, 64, 70, 70, 26, 80, 25, 64, 20, 30, 0, 70, 84)),
    ("DX BALLAD", voice("DX BALLAD", 5, [
        op(**CAR_LONG, ol=99, kvs=5, rs=3),
        op(r=(95, 40, 30, 72), l=(99, 74, 0, 0), ol=70, kvs=6, rs=3, rd=26),
        op(**CAR_LONG, ol=90, kvs=5, det=9, rs=3),
        op(r=(97, 46, 38, 62), l=(99, 64, 0, 0), ol=86, fc=14, kvs=5, rs=4, rd=46),    # a long, glassy tine
        op(**CAR_LONG, ol=84, kvs=5, det=5, rs=3),
        op(r=(95, 40, 30, 62), l=(99, 68, 0, 0), ol=60, kvs=5, rs=3, rd=30)], fb=3),
     (66, 64, 127, 0, 64, 70, 72, 34, 80, 0, 64, 0, 0, 0, 80, 76)),
    ("STAGE EP", voice("STAGE EP", 5, [
        op(**CAR, ol=99, kvs=5, rs=3),
        op(r=(96, 38, 30, 72), l=(99, 76, 0, 0), ol=78, kvs=7, rs=3, rd=28),
        op(**CAR, ol=86, kvs=5, det=8, rs=3),
        op(r=(97, 44, 38, 64), l=(99, 62, 0, 0), ol=80, fc=14, kvs=6, rs=4, rd=40),
        op(**CAR, ol=84, kvs=5, det=6, rs=3),
        op(r=(96, 38, 30, 64), l=(99, 72, 0, 0), ol=70, kvs=7, rs=3, rd=30)], fb=4),
     (64, 72, 127, 0, 64, 60, 60, 12, 88, 0, 64, 0, 0, 28, 20, 72)),
    ("BELL EP", voice("BELL EP", 5, [
        op(**CAR_LONG, ol=99, kvs=5, rs=3),
        op(r=(95, 40, 30, 72), l=(99, 74, 0, 0), ol=68, kvs=6, rs=3, rd=26),
        op(r=(96, 30, 22, 58), l=(99, 72, 0, 0), ol=90, fc=4, kvs=5, rs=4, rd=30),     # two octaves up: the bell
        op(r=(97, 46, 38, 62), l=(99, 60, 0, 0), ol=70, fc=1, kvs=5, rs=3, rd=40),
        op(**CAR_LONG, ol=84, kvs=5, det=6, rs=3),
        op(r=(97, 48, 40, 62), l=(99, 60, 0, 0), ol=80, fc=14, kvs=5, rs=4, rd=50)], fb=2),
     (64, 64, 127, 0, 64, 70, 72, 24, 80, 0, 64, 0, 0, 0, 60, 72)),
    ("FM CLAV", voice("FM CLAV", 5, [
        op(r=(99, 36, 32, 80), l=(99, 72, 0, 0), ol=99, kvs=3, rs=3),
        op(r=(99, 48, 40, 80), l=(99, 64, 0, 0), ol=88, kvs=5, rs=3, rd=30),
        op(r=(99, 40, 36, 80), l=(99, 64, 0, 0), ol=88, fc=3, kvs=3, rs=3),
        op(r=(99, 50, 42, 80), l=(99, 60, 0, 0), ol=82, kvs=5, rs=3, rd=30),
        op(r=(99, 38, 34, 80), l=(99, 66, 0, 0), ol=86, det=9, kvs=3, rs=3),
        op(r=(99, 54, 46, 80), l=(99, 56, 0, 0), ol=78, fc=5, kvs=6, rs=3, rd=30)], fb=0),
     (64, 64, 127, 0, 64, 64, 64, 8, 90, 0, 64, 0, 0, 20, 0, 90)),
    ("VIBES", voice("VIBES", 5, [
        op(r=(99, 30, 26, 46), l=(99, 86, 0, 0), ol=99, kvs=3, rs=2),
        op(r=(99, 52, 40, 60), l=(99, 50, 0, 0), ol=56, kvs=5, rs=2),
        op(r=(99, 40, 32, 50), l=(99, 64, 0, 0), ol=92, fc=4, kvs=4, rs=3, rd=30),     # the 4th partial
        op(r=(99, 60, 46, 60), l=(99, 40, 0, 0), ol=50, kvs=4, rs=3),
        op(r=(99, 52, 44, 60), l=(99, 40, 0, 0), ol=82, fc=10, kvs=5, rs=4, rd=40),    # the 10th: the strike
        OFF], fb=0),
     (64, 64, 127, 0, 64, 64, 64, 4, 80, 55, 64, 0, 0, 0, 30, 120)),
    ("MARIMBA", voice("MARIMBA", 5, [
        op(r=(99, 44, 40, 56), l=(99, 66, 0, 0), ol=99, kvs=3, rs=3),
        op(r=(99, 64, 56, 70), l=(99, 30, 0, 0), ol=74, kvs=5, rs=3),                  # the mallet's knock
        op(r=(99, 48, 44, 60), l=(99, 50, 0, 0), ol=95, fc=4, kvs=4, rs=4, rd=30),
        OFF,
        op(r=(99, 60, 52, 70), l=(99, 30, 0, 0), ol=82, fc=10, kvs=5, rs=4, rd=40),
        OFF], fb=0),
     (64, 64, 127, 0, 64, 64, 64, 0, 80, 0, 64, 0, 0, 0, 20, 127)),
    ("BELLS", voice("BELLS", 5, [
        op(r=(99, 26, 20, 32), l=(99, 70, 0, 0), ol=99, kvs=2, rs=2),
        op(r=(99, 30, 24, 34), l=(99, 60, 0, 0), ol=72, fc=3, ff=50, kvs=3, rs=2, rd=30),
        op(r=(99, 28, 22, 32), l=(99, 70, 0, 0), ol=92, det=9, kvs=2, rs=2),
        op(r=(99, 32, 26, 34), l=(99, 56, 0, 0), ol=68, fc=3, ff=50, det=5, kvs=3, rs=2, rd=30),
        op(r=(99, 40, 30, 40), l=(99, 50, 0, 0), ol=78, fc=2, kvs=2, rs=3),
        op(r=(99, 50, 36, 44), l=(99, 40, 0, 0), ol=60, fc=7, kvs=3, rs=3)], fb=0),
     (64, 64, 127, 0, 64, 64, 64, 20, 80, 0, 64, 0, 0, 0, 40, 64)),
    ("DRAWBARS", voice("DRAWBARS", 32, [
        op(r=(99, 99, 99, 88), l=(99, 99, 99, 0), ol=93, fc=0),          # 16'
        op(r=(99, 99, 99, 88), l=(99, 99, 99, 0), ol=96, fc=1),          # 8'
        op(r=(99, 99, 99, 88), l=(99, 99, 99, 0), ol=88, fc=2),          # 4'
        op(r=(99, 99, 99, 88), l=(99, 99, 99, 0), ol=84, fc=3),          # 2 2/3'
        op(r=(99, 99, 99, 88), l=(99, 99, 99, 0), ol=82, fc=4),          # 2'
        op(r=(99, 70, 60, 88), l=(99, 0, 0, 0), ol=80, fc=6, kvs=2)],    # 3rd-harmonic click, gone in a moment
        fb=1),
     (64, 64, 127, 0, 64, 64, 64, 10, 96, 30, 64, 0, 0, 30, 50, 80)),
]

# INIT (5 Dec): one sine (OP1) with one modulator (OP2, 1:1, an index ~0.8), organ envelopes, algorithm 1 with OP3..6
# silent: BRIGHTNESS takes it from a near sine to bright. Last in the bank, so the sessions' preset numbers keep their
# sounds; the PATCH page lists it first
PATCHES.append(("INIT", voice("INIT", 1, [op(ol=99, kvs=1), op(ol=75, kvs=2), OFF, OFF, OFF, OFF]),
                [64, 64, 127, 0, 64, 64, 64, 0, 64, 0, 64, 40, 0, 0, 0, 90]))


def main(path):
    out = ["/* generated by tools/gen_keys_patches.py: the DX7 keys' bank, Loupe's own patches */",
           "#pragma once",
           f"#define KEYS_NPRESET {len(PATCHES)}",
           "typedef struct {",
           "    const char *name;",
           "    uint8_t patch[155];          /* the single-voice record, OP6 first (FP_*) */",
           "    uint8_t knob[16];            /* the knobs it starts from (KY_*) */",
           "} keys_preset_t;",
           "static const keys_preset_t KEYS_PRESETS[KEYS_NPRESET] = {"]
    for name, v, knobs in PATCHES:
        assert len(knobs) == 16 and all(0 <= k <= 127 for k in knobs)
        out.append(f'    {{"{name}", {{')
        for i in range(0, 155, 21):
            out.append("        " + ", ".join(str(x) for x in v[i:i + 21]) + ",")
        out.append("    }, {" + ", ".join(str(k) for k in knobs) + "}},")
    out.append("};")
    Path(path).write_text("\n".join(out) + "\n")


if __name__ == "__main__":
    main(sys.argv[1])
