#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Marius Tarceatu (Loupe)
# Loupe's firmware build: one package for each SMK-37 model (tools/build_fw.py), in build/:
#   loupe-smk37-elite.fwsc   SMK-37 Elite
#   loupe-smk37-pro.fwsc     SMK-37 Pro (and the Starrykey 37 Play)
#   loupe-smk37-mke.fwsc     MKE-P37
#   loupe-smk37-elite-diag.fwsc   the Elite's diagnostic build (not with --release): the screen on first and each
#                                 start-up step shown
# and next to each package its app area for jl-uboot-tool (-app-area.bin) and the app's symbols (-symbols.txt).
#
#   ./build.sh [--release X.Y]
# On a version tag in CI (vX.Y, vX.Y-beta), with no arguments: a release build of that tag (./build.sh --release X.Y-beta):
# packages named loupe-smk37-<model>-X.Y-beta.fwsc, identity <model>_8XY, "X.Y BETA" on the start screen.
#
# Needs (provided by the fm1-build workflow): JIELI_TOOLCHAIN, AC79_SDK, Python 3. The browser emulator has its own
# build (tools/build_web.sh) and the host tests theirs (tools/test.sh).
set -euo pipefail
cd "$(dirname "$0")"
if [ "$#" -eq 0 ] && [ "${GITHUB_REF_TYPE:-}" = tag ]; then
    set -- --release "${GITHUB_REF_NAME#v}"
    echo "release build: $*"
fi
mkdir -p build
rm -f build/loupe-*
for model in elite pro mke; do
    if [ "$model" = elite ]; then                 # (the log: the sound's inner loops' machine code, to read)
        LOUPE_SYMBOLS_LOG=1 LOUPE_DISASM="${LOUPE_DISASM:-wave_render,strings_render,va_voice_fast,va_osc_pass,va_voice_run,fm6_op_run,keys_render,fm1_timer5_irq,fm1_alnk0_irq,fm1_fault_c,isr_timer5,isr_alnk0}" \
            python3 tools/build_fw.py --model "$model" "$@"
    else
        python3 tools/build_fw.py --model "$model" "$@"
    fi
done
if [ "$#" -eq 0 ]; then
    python3 tools/build_fw.py --model elite --diag
fi
ls -l build/loupe-*
