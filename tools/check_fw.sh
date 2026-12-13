#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Marius Tarceatu (Loupe)
# The firmware's sources checked on the host (no JieLi toolchain): the platform and the core parsed as freestanding
# 32-bit C with the chip's defines, every warning on. Catches what the real build would refuse, in seconds.
set -euo pipefail
cd "$(dirname "$0")/.."
gen=$(mktemp -d)
trap 'rm -rf "$gen"' EXIT
printf '#define SMK_LDR_LEN 16u\nstatic const uint8_t SMK_LDR[SMK_LDR_LEN] = {0};\n' > "$gen/smk_ldr.h"
CK=(clang --target=i386-unknown-none -ffreestanding -fsyntax-only -Wall -Wno-unused-function
    -Wno-incompatible-library-redeclaration -Werror -DLOUPE_FIRMWARE -DBOARD_SMK37=1)
for model in "SMK-37 Elite" "SMK-37 Pro" "MKE-P37"; do
    "${CK[@]}" "-DSMK_MODEL=\"$model\"" -Ifirmware/skiff/hal -Ifirmware/skiff/src -Isrc -I"$gen" firmware/loupe_fw.c
done
"${CK[@]}" "-DSMK_MODEL=\"SMK-37 Elite\"" -DLOUPE_DIAG=1 -Ifirmware/skiff/hal -Ifirmware/skiff/src -Isrc -I"$gen" \
    firmware/loupe_fw.c
for f in app looper synth ui gfx midi session arp remote mirror; do
    "${CK[@]}" -Isrc "src/$f.c"
done
# no 64-bit division: the chip's toolchain has no __udivdi3 / __divdi3 (a 32-bit ARM build names its helpers)
for f in app looper synth ui gfx midi session arp remote mirror; do
    clang --target=armv7m-none-eabi -mthumb -O2 -ffreestanding -DLOUPE_FIRMWARE -Isrc -w -c "src/$f.c" -o "$gen/$f.o"
    if llvm-nm "$gen/$f.o" | grep -qE "__aeabi_u?ldivmod|__u?divdi3|__u?moddi3"; then
        echo "src/$f.c: a 64-bit division (the chip has none): use a shift or a reciprocal" >&2
        exit 1
    fi
done
echo "firmware sources: ok"
