#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Marius Tarceatu (Loupe)
"""Build Loupe for the M-VAVE SMK-37: the app, the update loader and an installable .fwsc package.

  tools/build_fw.py [--model elite|pro|mke] [--release X.Y | --diag]

After Skiff's tools/build.py (GPL-3.0-only, Leo Kuroshita / Hügelton Instruments' Felucca, illuminus5's Skiff), cut
down to what Loupe needs: the update loader from firmware/skiff/loader (Skiff's, built for this model and identity),
the app from Loupe's core (src/*.c, compiled for the chip with -DLOUPE_FIRMWARE) and its platform
(firmware/loupe_fw.c: Skiff's board layer included), linked with Skiff's app.ld at the SMK-37's app slot, the same
checks (the image, RAM, the pool, RAM code without calls, no chip ROM references, register access in the hardware
layer only), and the package made by Skiff's fm1pkg_make.py.

Identity: "SMK-37 Elite_800" (a development build; --release X.Y: _8XY), the model's own name so the stock updater
still takes its factory package later. Package: build/loupe-smk37-<model>[-X.Y].fwsc, and next to it the same app
area as a file for jl-uboot-tool (-app-area.bin) and the app's symbols (-symbols.txt). --diag: the diagnostic build
(-diag): the screen goes on first and each start-up step is shown, so a photo says where a start stops.

Needs (the fm1-build workflow provides them): JIELI_TOOLCHAIN (JieLi's Linux toolchain), AC79_SDK (JieLi's AC79 SDK,
for the package's boot files), Python 3. Linux x86-64, or Docker (JIELI_DOCKER=1).
"""
import argparse
import bisect
import hashlib
import os
import platform
import re
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
FW = SRC / "firmware"
SK = FW / "skiff"
OUT = SRC / "build" / "fw"
GEN = OUT / "gen"
LDR = OUT / "loader"
sys.path.insert(0, str(SK / "tools"))
import fm1pkg_make  # noqa: E402
import lz4blk  # noqa: E402

CORE = ["app", "looper", "synth", "ui", "gfx", "midi", "session", "arp", "remote", "mirror"]   # src/*.c
APP_XIP = 0x02000120                # app.bin offset 0 in the XIP map; the SPL jumps here
LOADER_LOAD = 0x01C0A800
LOADER_NAME = b"usb_hid_ota.bin"    # the file name the SPL looks for
LDR_MAX = 0xBEF00 - 0xBD000         # the stock app's staging for a loader (Skiff's build.py)
DOCKER_IMAGE = os.environ.get("JIELI_DOCKER_IMAGE", "debian:bookworm-slim")
# the sound's code that runs every block, moved out of the XIP cache into RAM (app.ld's .ram_hot, RAMTEXT): the
# render and what it calls in synth.o; the rest of synth.o (notes, parameters, pages) stays in flash
HOT_FN = re.compile(r"synth_render|synth_send|(va|keys|drum|fx|hall|fm6|dv|tsvf|adsr|osc|blep|noise|soft|sine|"
                    r"mulq|clamp|cents|pitch|half_life|sh_tz|exp2)\w*")
COLD_FN = re.compile(r".*(load|preset|note|reset|init|set_|copy|all_off|choke|voices|name|page|param).*")
CFLAGS = ["-Os", "-ffunction-sections", "-fno-builtin", "-Wall", "-Wno-unused-function"]
LINE = re.compile(r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*\t(.*)$")
SDK_SHA256 = {                      # AC79NN_SDK_V1.2.1_2023-12-13 (the version Skiff tested)
    "uboot.boot": "4e3b4c220dc96641cb5a723f41e68ce41d5261ae9434bb33fbd7f2c59976ded4",
    "cfg_tool.bin": "276579954f076886a6a7694f65dc71c034a63a2c204b76749065c0ac7b010d1b",
    "cfg/eq_cfg_hw.bin": "41167491bffed4651750719c973d2758adeb9021a5670d02d6a53c85ed80ea7d",
}
MODELS = {"pro": "SMK-37 Pro", "elite": "SMK-37 Elite", "mke": "MKE-P37"}


def toolchain():
    tc = os.environ.get("JIELI_TOOLCHAIN")
    if not tc or not (Path(tc) / "pi32v2" / "bin" / "clang").exists():
        raise SystemExit("JIELI_TOOLCHAIN must point at the JieLi Linux toolchain (pi32v2/, common/)")
    return Path(tc).resolve()


def use_docker():
    native = platform.system() == "Linux" and platform.machine() in ("x86_64", "AMD64")
    return os.environ.get("JIELI_DOCKER", "0" if native else "1") == "1"


def tc(tool, *args):
    """a toolchain binary (pi32v2/bin/..., common/bin/...) with cwd SRC; paths relative to SRC"""
    rel = [str(Path(a).resolve().relative_to(SRC)) if isinstance(a, Path) else a for a in args]
    if tool == "cc":
        tool, rel = "pi32v2/bin/clang", ["-target", "pi32v2", *rel]
    if use_docker():
        cmd = ["docker", "run", "--rm", "--platform", "linux/amd64", "-v", f"{SRC}:/work",
               "-v", f"{toolchain()}:/opt/jieli:ro", "-w", "/work", DOCKER_IMAGE, f"/opt/jieli/{tool}", *rel]
    else:
        cmd = [str(toolchain() / tool), *rel]
    r = subprocess.run(cmd, cwd=SRC, capture_output=True, text=True)
    if r.returncode:
        sys.stderr.write(r.stdout + r.stderr)
        sys.stderr.write(f"\n(exit {r.returncode}: {' '.join(cmd)[:600]})\n")
        raise SystemExit(f"build_fw: {tool} failed")
    if r.stderr.strip():
        sys.stderr.write(r.stderr)
    return r.stdout


def tc_all(*cmds):
    with ThreadPoolExecutor(len(cmds)) as ex:
        return list(ex.map(lambda c: tc(*c), cmds))


# ---- the update loader (Skiff's; its screen names the Loupe installer, firmware/skiff/UPSTREAM.md)

def crc16(d, c=0):
    for b in d:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) if c & 0x8000 else c << 1
        c &= 0xFFFF
    return c


def ldr_head(dcrc, a, b, attr, name):
    body = struct.pack("<HIIBBH16s", dcrc, a, b, attr, 0, 0, name)
    return struct.pack("<H", crc16(body)) + body


def ldr_wrap(image):
    """ota.bin = outer JLFS head (32 B) + inner head (32 B, load address) + LZ4 blocks"""
    blocks = bytearray()
    for i in range(0, len(image), 4096):
        raw = image[i:i + 4096]
        c = lz4blk.compress(raw)
        if len(c) > 4096 or lz4blk.decompress(c) != raw:
            raise SystemExit(f"loader: block {i // 4096} does not compress below 4096 B")
        blocks += struct.pack("<II", len(c), len(raw)) + c
    inner = ldr_head(crc16(image), len(image), LOADER_LOAD, 0, LOADER_NAME)
    body = inner + bytes(blocks)
    return ldr_head(crc16(body), 0x20, len(body), 0x41, LOADER_NAME) + body


def build_loader(defs, product):
    LDR.mkdir(parents=True, exist_ok=True)
    src = SK / "loader"
    flags = ["-Oz" if f == "-Os" else f for f in CFLAGS]
    flags += [*defs, f"-I{(SK / 'hal').relative_to(SRC)}", f"-I{(SK / 'src').relative_to(SRC)}",
              f'-DFELUCCA_ID="ota-{product}"']
    tc_all(("cc", "-c", src / "crt0_ldr.S", "-o", LDR / "crt0_ldr.o"),
           ("cc", *flags, "-c", src / "loader.c", "-o", LDR / "loader.o"))
    elf = LDR / "loader.elf"
    tc("pi32v2/bin/ld", "--gc-sections", "-e", "_start", "-T", src / "loader.ld",
       LDR / "crt0_ldr.o", LDR / "loader.o", "-o", elf)
    _, hdr = tc_all(("common/bin/objcopy", "-O", "binary", "-j", ".text", elf, LDR / "loader.bin"),
                    ("common/bin/objdump", "-h", elf))
    for ln in hdr.splitlines():     # the loader rewrites the flash: nothing may run from XIP
        p = ln.split()
        if len(p) > 4 and p[1].startswith(".") and int(p[3], 16) >= 0x02000000 and int(p[2], 16):
            raise SystemExit(f"loader: section {p[1]} at {p[3]} is outside RAM")
    image = (LDR / "loader.bin").read_bytes()
    if not image or len(image) > 0x14000:
        raise SystemExit("loader: image empty or too big")
    ota = ldr_wrap(image)
    if len(ota) > LDR_MAX:
        raise SystemExit(f"loader: ota.bin {len(ota)} B, over the {LDR_MAX} B the stock app stages")
    (LDR / "ota.bin").write_bytes(ota)
    print(f"loader: ota.bin {len(ota)} B, {LDR_MAX - len(ota)} B under the stock staging")
    return ota


def write_smk_ldr(ota):
    """the app carries its own loader (ota.c stages it in place of M-VAVE's for an official package)"""
    GEN.mkdir(parents=True, exist_ok=True)
    rows = ",\n".join("    " + ", ".join(f"0x{b:02x}" for b in ota[i:i + 16]) for i in range(0, len(ota), 16))
    (GEN / "smk_ldr.h").write_text(
        "/* generated by tools/build_fw.py: this build's update loader (build/fw/loader/ota.bin) */\n"
        f"#define SMK_LDR_LEN {len(ota)}u\n"
        f"_Static_assert(SMK_LDR_LEN <= {LDR_MAX}u, \"the SMK loader must fit the stock app's staging\");\n"
        f"static const uint8_t SMK_LDR[SMK_LDR_LEN] = {{\n{rows}\n}};\n")


# ---- the app

def hot_sections(mapfile, dis):
    """from a first link (its map and disassembly): synth.o's per-block functions (HOT_FN) that may move to RAM. A
    call from flash reaches no further than 4 MiB back, short of the RAM code (a call out of RAM reaches flash), so a
    function any flash code refers to stays in flash: the hot set loses what any other section refers to, until
    nothing outside it does (synth_render is entered through a pointer, app.c). Returns synth.o's cold sections"""
    secs = sorted((int(m.group(2), 16), int(m.group(3), 16), m.group(1), m.group(4)) for m in
                  re.finditer(r"^ (\.text\S*)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+\.o)$", mapfile.read_text(), re.M)
                  if int(m.group(3), 16))
    starts = [x[0] for x in secs]

    def sec_at(a):
        i = bisect.bisect_right(starts, a) - 1
        return (secs[i][2], secs[i][3]) if i >= 0 and a < secs[i][0] + secs[i][1] else None
    calls = {}                                    # section -> the sections it calls (an address loaded is no call)
    for ln in dis.splitlines():
        mm = LINE.match(ln)
        if not mm:
            continue
        src = sec_at(int(mm.group(1), 16))
        if not src or re.match(r"\s*\[?\w+\]?\s*=\s", mm.group(3)):   # (r1 = <f: addr>: an address loaded)
            continue
        for v in re.findall(r": ([0-9a-f]+) >", mm.group(3)):
            dst = sec_at(int(v, 16))
            if dst and dst != src:
                calls.setdefault(src, set()).add(dst)
    allsec = {(n, o) for _, _, n, o in secs}
    synth = {(n, o) for n, o in allsec if o.endswith("synth.o")}
    render = (".text.synth_render", next((o for n, o in synth if n == ".text.synth_render"), ""))
    job = (".text.synth_c1_job", render[1])      # the second core's job: entered through a pointer too (fm1_cpu1.h)
    if render not in synth or job not in synth or not calls:
        raise SystemExit("hot_sections: synth_render's or synth_c1_job's section, or the code's calls, not found")
    hot = {render, job}
    while True:                                   # what the render calls (any object), less what flash code calls
        grow = set().union(set(), *(calls.get(h, ()) for h in hot)) - hot
        hot |= grow
        drop = set().union(set(), *(d for sct, d in calls.items() if sct not in hot)) & hot - {render, job}
        hot -= drop
        if not grow - drop:
            break
    out = sorted({d[0][6:] for h in hot for d in calls.get(h, ()) if d not in hot})
    print(f"hot_sections: {len(hot)} functions into RAM ({len(hot & synth)} of synth.o's {len(synth)})")
    if out:                                       # called from RAM and from flash: neither place reaches both
        raise SystemExit("hot_sections: the render calls functions that flash code calls too (give the render its "
                         "own, or call them through a pointer): " + ", ".join(out))
    return [(n, o) for n, o in sorted(allsec) if (n, o) not in hot]


def ld_hot(txt, cold):
    """app.ld: every code section but the hot ones stays in .text (XIP) by name, the hot ones go to .ram_hot (RAM);
    the toolchain's objcopy cannot rename sections, the linker script places them"""
    keep = "*(.text*)"
    if txt.count(keep) != 1 or txt.count("KEEP(*(.ram_hot*))") != 1:
        raise SystemExit("app.ld: the .text or .ram_hot line was not found")
    by = {}
    for n, o in cold:                             # per object: a static's name may be in several
        by.setdefault(Path(o).name, []).append(n)
    txt = txt.replace(keep, "*(.text) " + " ".join(f"*{o}(" + " ".join(ns) + ")" for o, ns in sorted(by.items())))
    return txt.replace("KEEP(*(.ram_hot*))", "KEEP(*(.ram_hot*)) *(.text*)")


def build_app(defs, product, version):
    inc = [f"-I{(SK / 'hal').relative_to(SRC)}", f"-I{(SK / 'src').relative_to(SRC)}", "-Isrc",
           f"-I{GEN.relative_to(SRC)}"]
    flags = [*CFLAGS, *defs, "-DLOUPE_FIRMWARE", *inc, f'-DFELUCCA_ID="{product}"', f'-DLOUPE_VERSION="{version}"']
    objs = [OUT / "crt0.o", OUT / "fm1_vec.o", OUT / "fm1_isr.o", OUT / "fm1_cpu1.o", OUT / "loupe_fw.o",
            *[OUT / f"{c}.o" for c in CORE]]
    tc_all(("cc", "-c", SK / "crt0.S", "-o", OUT / "crt0.o"),
           ("cc", "-c", SK / "hal" / "fm1_vec.S", "-o", OUT / "fm1_vec.o"),
           ("cc", "-c", SK / "hal" / "fm1_isr.S", "-o", OUT / "fm1_isr.o"),
           ("cc", "-c", SK / "hal" / "fm1_cpu1.S", "-o", OUT / "fm1_cpu1.o"),   # the second core's entry, stacks
           ("cc", *flags, "-c", FW / "loupe_fw.c", "-o", OUT / "loupe_fw.o"),
           *[("cc", *flags, *(["-fno-optimize-sibling-calls"] if c in ("app", "synth") else []), "-c",
              SRC / "src" / f"{c}.c", "-o", OUT / f"{c}.o") for c in CORE])   # (a tail call is a jump: +-4 MiB, not
                                                                              # the XIP <-> RAM code distance; calls reach)
    txt = (SK / "app.ld").read_text()
    if txt.count("LENGTH = 0x8DFBC") != 1:
        raise SystemExit("app.ld: the XIP LENGTH line was not found")
    txt = txt.replace("LENGTH = 0x8DFBC", f"LENGTH = {fm1pkg_make.APP_SLOT:#x}")   # the SMK's app slot
    ld, elf = OUT / "app.ld", OUT / "loupe.elf"
    ld.write_text(txt)                            # a first link, all in flash: the map and the code's references
    tc("pi32v2/bin/ld", "-T", ld, *objs, "-o", elf, f"-Map={(OUT / 'loupe0.map').relative_to(SRC)}")
    cold = hot_sections(OUT / "loupe0.map", tc("common/bin/objdump", "-d", elf))
    ld.write_text(ld_hot(txt, cold))              # then the per-block code in RAM
    tc("pi32v2/bin/ld", "-T", ld, *objs, "-o", elf)
    for sect in ("text.bin", "data.bin", "ramtext.bin"):
        (OUT / sect).unlink(missing_ok=True)
    *_, syms, dis, rt = tc_all(("common/bin/objcopy", "-O", "binary", "-j", ".text", elf, OUT / "text.bin"),
                               ("common/bin/objcopy", "-O", "binary", "-j", ".data", elf, OUT / "data.bin"),
                               ("common/bin/objcopy", "-O", "binary", "-j", ".ram_text", elf, OUT / "ramtext.bin"),
                               ("common/bin/objdump", "-t", elf),
                               ("common/bin/objdump", "-d", elf),
                               ("common/bin/objdump", "-d", "-j", ".ram_text", elf))
    (OUT / "loupe.dis").write_text(dis)
    (OUT / "loupe.syms").write_text(syms)

    def symv(name):
        return int(re.search(r"^([0-9a-f]+) .*\s" + name + r"$", syms, re.M).group(1), 16)
    img = bytearray((OUT / "text.bin").read_bytes())
    for sect, lname in (("ramtext.bin", "_rt_load"), ("data.bin", "_data_load")):   # after .text, at their loads
        load = symv(lname)
        if load % 4:
            raise SystemExit(f"{lname} {load:#x} is not word aligned")
        blob = (OUT / sect).read_bytes() if (OUT / sect).exists() else b""
        if blob:
            if load - APP_XIP < len(img):
                raise SystemExit(f"{lname} overlaps the image")
            img += b"\xff" * (load - APP_XIP - len(img))
            img += blob
    img += b"\xff" * (-len(img) % 4)
    (OUT / "loupe.bin").write_bytes(img)
    return bytes(img), syms, dis, rt


def print_fn(dis, syms, name):
    """one function's disassembly, from the symbol table's address and size"""
    m = re.search(r"^([0-9a-f]{8}) .{6}F (\S+)\s+([0-9a-f]+) " + re.escape(name) + r"$", syms, re.M)
    if not m:
        print(f"== {name}: not found")
        return
    lo, n = int(m.group(1), 16), int(m.group(3), 16)
    print(f"== {name} {lo:#x} {n} B")
    for ln in dis.splitlines():
        mm = LINE.match(ln)
        if mm and lo <= int(mm.group(1), 16) < lo + n:
            print("   " + mm.group(1) + "  " + mm.group(3))


def symv_or0(syms, name):
    m = re.search(r"^([0-9a-f]+) .*\s" + re.escape(name) + r"$", syms, re.M)
    return int(m.group(1), 16) if m else 0


def check(img, syms, dis, rt):
    errors, notes = [], []
    m = re.search(r"^([0-9a-f]+) .*\s_start$", syms, re.M)
    if not m or int(m.group(1), 16) != APP_XIP:
        errors.append(f"_start is not at {APP_XIP:#x}")
    if img[:4] != bytes.fromhex("04818000"):
        errors.append(f"image starts with {img[:4].hex()}, not the entry stub")
    m = re.search(r"^([0-9a-f]+) .*\s_rt_hot$", syms, re.M)
    hot = int(m.group(1), 16) if m else 1 << 32
    rt_ins = [(int(mm.group(1), 16), ln) for ln in rt.splitlines() if (mm := LINE.match(ln))]
    rt_calls = [ln for a, ln in rt_ins if a < hot and re.search(r"\bcall\b", ln)]
    if rt_calls:                    # RAM code runs with the flash off: no calls into XIP
        errors.append(f".ram_text contains calls: {rt_calls[:3]}")
    else:
        notes.append(f".ram_text: {sum(a < hot for a, _ in rt_ins)} insns, no calls")
    for ln in dis.splitlines():     # nothing may call or load an address in the chip ROM
        mm = LINE.match(ln)
        if not mm:
            continue
        for v in re.findall(r"= (-?\d+) <|call -?\d+ <[^:>]*: ([0-9a-f]+) >", mm.group(3)):
            val = (int(v[0]) & 0xFFFFFFFF) if v[0] else int(v[1], 16) & 0xFFFFFFFF
            if 0xFFC00000 <= val < 0xFFD00000:
                errors.append(f"reference to ROM address {val:#010x}")
    undef = re.findall(r"^\s*\*UND\*.*\s(\S+)$", syms, re.M)
    if undef:
        errors.append(f"undefined symbols: {undef[:8]}")
    if len(img) > fm1pkg_make.APP_SLOT:
        errors.append(f"image {len(img)} B exceeds the app slot {fm1pkg_make.APP_SLOT} B")

    def sym(name):
        mm = re.search(r"^([0-9a-f]+) .*\s" + name + r"$", syms, re.M)
        return int(mm.group(1), 16) if mm else 0
    ram_len, pool_len, rt_len = 92 * 1024, 0x58000, 0x7F00   # app.ld's RAM, POOL and RAMTEXT
    bss = sym("_bss_end") - 0x01C08000
    pool = sym("_pool_end") - sym("_pool_start")
    rtx = sym("_ramx_end") - sym("_rt_start")
    notes.append(f"image {len(img)} B of {fm1pkg_make.APP_SLOT}; RAM .data+.bss {bss} B of {ram_len}; "
                 f"pool {pool} B of {pool_len}; RAM code + .ramx {rtx} B of {rt_len}")
    if bss > ram_len:
        errors.append("RAM region overflow")
    if pool_len - pool < 8192:
        errors.append(f"pool headroom {pool_len - pool} B < 8192 B")
    if rtx > rt_len:
        errors.append("RAMTEXT region overflow")
    return errors, notes


# register access lives in the hardware layer (firmware/skiff/hal) only: the platform (firmware/loupe_fw.c) gets the
# check Skiff's build.py makes of its src/ (the core in src/ is portable C, tested on the host)
MMIO_LIT = re.compile(r"\b0x0*(1[0-3][0-9a-f]{3}|4[0-3][0-9a-f]{3}|5[01][0-9a-f]{3}|1ee[0-9a-f]{4}|"
                      r"1c7f[0-9a-f]{3}|20[0-9a-f]{5})u?l?\b", re.I)
MMIO_CAST = re.compile(r"\(\s*(?:const\s+)?volatile\b[^()]*\*\s*\)(?!\s*&)")
MMIO_ASM = re.compile(r"\b(?:__asm__|asm)\b(?!\s+volatile\s*\(\s*\"\"\s*:::\s*\"memory\"\s*\))")


def mmio_check():
    def strip(s):
        s = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), s, flags=re.S)
        return re.sub(r"//[^\n]*", "", s)
    defs = {}
    for h in sorted((SK / "hal").glob("*.h")):
        for m in re.finditer(r"^#define\s+(\w+)(?:\([^)]*\))?\s+(.*)$", strip(h.read_text()), re.M):
            defs[m.group(1)] = m.group(2)
    regs = {n for n, b in defs.items() if re.search(r"\bvolatile\b", b)}
    while True:
        more = {n for n, b in defs.items() if n not in regs and set(re.findall(r"\w+", b)) & regs}
        if not more:
            break
        regs |= more
    errors = []
    f = FW / "loupe_fw.c"
    for no, ln in enumerate(strip(f.read_text()).splitlines(), 1):
        where = f"{f.relative_to(SRC)}:{no}"
        for rx, what in ((MMIO_LIT, "register/window address"), (MMIO_CAST, "volatile pointer cast"),
                         (MMIO_ASM, "inline asm")):
            m = rx.search(ln)
            if m:
                errors.append(f"{where}: {what} outside the hardware layer ({m.group(0).strip()})")
        used = set(re.findall(r"\b[A-Z_][A-Z0-9_]*\b", ln)) & regs
        if used:
            errors.append(f"{where}: register macro {sorted(used)[0]} outside the hardware layer")
    return errors


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--model", choices=sorted(MODELS), default=os.environ.get("MODEL", "elite"))
    ap.add_argument("--release", metavar="X.Y", help="release build: identity <model>_8XY, \"X.Y\" (\"X.Y BETA\" for X.Y-beta) on the start screen")
    ap.add_argument("--diag", action="store_true",
                    help="the diagnostic build: the screen on first, each start-up step shown (LOUPE_DIAG)")
    ap.add_argument("--sdk", type=Path, help="JieLi AC79 SDK checkout (default: $AC79_SDK)")
    a = ap.parse_args()
    model = MODELS[a.model]
    product, version, stem = f"{model}_800", "DEV", f"loupe-smk37-{a.model}"
    if a.diag:
        if a.release:
            raise SystemExit("--diag: not with --release")
        version, stem = "DIAG", f"{stem}-diag"
    if a.release:
        m = re.fullmatch(r"(\d)\.(\d)(?:\.\d){0,2}(-[A-Za-z0-9]+)?", a.release)
        if not m:
            raise SystemExit(f"--release {a.release}: use X.Y, X.Y.Z or X.Y-suffix, one digit each")
        product, version, stem = f"{model}_8{m[1]}{m[2]}", a.release.upper().replace("-", " "), f"{stem}-{a.release}"
    if len(product) > 20:
        raise SystemExit(f"{product}: longer than the package identity's 20 characters")
    defs = ["-DBOARD_SMK37=1", f'-DSMK_MODEL="{model}"', *(["-DLOUPE_DIAG=1"] if a.diag else [])]
    fm1pkg_make.set_board("smk37")
    fm1pkg_make.SDK = a.sdk
    for rel, sha in SDK_SHA256.items():          # fail early without the SDK
        if hashlib.sha256(fm1pkg_make.sdk_file(rel)).hexdigest() != sha:
            print(f"warning: SDK {rel} differs from AC79NN_SDK_V1.2.1; the package will not match the reference")
    OUT.mkdir(parents=True, exist_ok=True)
    ota = build_loader(defs, product)
    write_smk_ldr(ota)
    img, syms, dis, rt = build_app(defs, product, version)
    errors, notes = check(img, syms, dis, rt)
    if os.environ.get("LOUPE_DISASM"):            # (CI log) the machine code of the sound's inner loops, to read
        for fn in os.environ["LOUPE_DISASM"].split(","):
            print_fn(dis, syms, fn)
    hal_err = mmio_check()
    errors += hal_err
    if not hal_err:
        notes.append("register access: the hardware layer only")
    for n in notes:
        print("  ok   ", n)
    for e in errors:
        print("  FAIL ", e)
    if os.environ.get("GITHUB_ACTIONS"):          # one annotation: the sizes, readable without the log
        fns = sorted(((int(m.group(2), 16), m.group(3), m.group(1)) for m in
                      re.finditer(r"^[0-9a-f]{8} .{6}F (\S+)\s+([0-9a-f]+) (\S+)$", syms, re.M)), reverse=True)
        hot = [(n, s) for n, s, sec in [(f[1], f[0], f[2]) for f in fns] if sec == ".ram_text"]
        lo, hi = symv_or0(syms, "_rt_hot"), symv_or0(syms, "_rt_end")
        calls = sorted({m.group(1).strip() for ln in rt.splitlines() if (mm := LINE.match(ln)) and lo <= int(mm.group(1), 16) < hi
                        for m in re.finditer(r"call -?\d+ <([^:>+]+)", mm.group(3))
                        if not any(m.group(1).strip() == h for h, _ in hot)})
        notes.append(f"RAM hot code {hi - lo} B: {', '.join(f'{n} {s}' for n, s in hot if lo <= symv_or0(syms, n) < hi)}")
        notes.append(f"RAM hot code calls into flash: {', '.join(calls) or 'none'}")
        body = notes + errors + [f"{n} {s} {sec}" for n, s, sec in fns[:60]]
        print(f"::notice title=sizes {stem}::" + "%0A".join(body))
    if errors:
        raise SystemExit("build_fw: checks failed")
    flash = fm1pkg_make.flash_image(img, fm1pkg_make.KEY)
    pkg = fm1pkg_make.ufw(flash, ota, product)
    out = SRC / "build" / f"{stem}.fwsc"
    out.write_bytes(pkg)
    # next to the package: its app area as it lies in the flash (0x4000..0x9CFFF, the chip key's encryption), for
    # jl-uboot-tool's `write 0x4000 FILE` in the boot ROM, without the update loader (docs/HARDWARE.md); and the
    # app's symbols by address, to read a crash report's PC
    area = flash[0x4000:fm1pkg_make.FLASH_SIZE]
    (SRC / "build" / f"{stem}-app-area.bin").write_bytes(area)
    rows = sorted({(int(m.group(1), 16), m.group(2)) for m in
                   re.finditer(r"^([0-9a-f]{8}) .{7} \S+\s+[0-9a-f]+ (\S+)$", syms, re.M)
                   if 0x01C00000 <= int(m.group(1), 16) < 0x02100000})
    (SRC / "build" / f"{stem}-symbols.txt").write_text(
        f"# {stem}: the app's symbols by address (objdump -t)\n" + "".join(f"{a:08x} {n}\n" for a, n in rows))
    if os.environ.get("LOUPE_SYMBOLS_LOG"):          # (the log: a crash's PC looked up without the download)
        print(f"::group::{stem} symbols by address")
        print("".join(f"{a:08x} {n}\n" for a, n in rows), end="")
        print("::endgroup::")
    print(f"app      {OUT / 'loupe.bin'}  {len(img)} B")
    print(f"package  {out}  {len(pkg)} B, identity {product}, sha256 {hashlib.sha256(pkg).hexdigest()[:16]}")
    print(f"app area {stem}-app-area.bin  {len(area)} B, sha256 {hashlib.sha256(area).hexdigest()[:16]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
