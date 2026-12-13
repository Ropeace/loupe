#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Marius Tarceatu (Loupe)
# Build the browser emulator into build/web/ (index.html, emu.js, worklet.js, loupe.wasm) and the Library page
# (library.html, library.js, loupe-link.js: the keyboard's songs and patches to files and back, over Web MIDI) and the
# Screen page (screen.html, screen.js, screen-link.js: the keyboard's screen shown large and recorded) and the Install
# page (install.html, install.js, fm1ota.js, fm1pkg.js: Loupe onto the keyboard; its packages are put in firmware/ by
# the pages workflow, tools/site_packages.mjs).
# Needs clang with the wasm32 target and wasm-ld (lld). No Emscripten: the core is freestanding C.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=build/web
mkdir -p "$OUT"
CLANG="${CLANG:-clang}"
"$CLANG" --target=wasm32 -O2 -nostdlib -ffreestanding -DLOUPE_FREESTANDING -mbulk-memory \
    -Wall -Wno-unused-function -Isrc \
    -Wl,--no-entry -Wl,-z,stack-size=131072 -Wl,--initial-memory=4194304 \
    -o "$OUT/loupe.wasm" src/app.c src/looper.c src/synth.c src/ui.c src/gfx.c src/midi.c src/session.c src/arp.c web/wasm.c
cp web/index.html web/emu.js web/worklet.js web/style.css web/library.html web/library.js web/loupe-link.js \
    web/screen.html web/screen.js web/screen-link.js web/install.html web/install.js web/fm1ota.js web/fm1pkg.js "$OUT/"
VERSION="$(git rev-parse --short HEAD 2>/dev/null || echo dev)"
sed -i "s/__VERSION__/$VERSION/g" "$OUT/index.html" "$OUT/library.html" "$OUT/screen.html" "$OUT/install.html"
ls -l "$OUT"
