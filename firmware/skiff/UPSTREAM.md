# Skiff's board layer, as Loupe uses it

From [Skiff](https://github.com/illuminus5/skiff) 2.7.2, commit `392c1dfab4d8d2700e0d24f1ef61cc071d2529ab`.
GPL-3.0-only, like Loupe. Copyright Leo Kuroshita (@kurogedelic) / Hügelton Instruments (Felucca), M. Geisler
(genkigenki: the SMK-37 port) and Skiff's contributors; each file keeps its own header.

What is here and why:

| Path | What Loupe takes it for |
| --- | --- |
| `crt0.S`, `app.ld` | the app's entry and memory map (the build sets the SMK-37's app slot) |
| `hal/` | every register access: time, IRQs, guards, the SMK-37's input scan, the screen's SPI, the pads' LEDs, the audio codec, USB, the flash driver and its map of what may be written |
| `src/libc.c` | memset, memcpy, memcmp |
| `src/lcd.c` | the screen and the pads' LEDs |
| `src/usb.c`, `src/uac_fir.h` | USB: MIDI in and out, the timed MIDI OUT ring (and the TRS jack's), USB audio, the update protocol's SysEx, the UBOOT soft key |
| `src/ota.c`, `src/ota_hw.c` | the update entry: the installers can put a new firmware (or M-VAVE's) on a keyboard running Loupe |
| `src/storage_hw.c` | flash reads, erases and writes, only inside the storage areas |
| `loader/` | the update loader the package carries (it writes the app area; never the calibration) |
| `tools/fm1pkg_make.py`, `tools/lz4blk.py` | the `.fwsc` package |
| `tools/fm1_install.py` | the command-line installer (also the flash backup's first step) |
| `web/fm1ota.js`, `web/fm1pkg.js` (in Loupe's `web/`) | the Install page's update protocol and package checks (Skiff's `web/`) |

Local changes (marked "Loupe, local change" in the files):

- `src/usb.c`: the app's USB names, "Loupe" and "Loupe SMK-37" (the update loader keeps "Felucca Update").
- `hal/fm1_lcd_hw.h`: `fm1_lcd_done()`, so the main loop can poll the screen's transfer instead of waiting.
- `hal/fm1_sys.h`: `FM1_CPU1_HOLD`, the second core's hold (`fm1_cpu1_halt`, and `fm1_cpu1_enabled`) without the
  second core built in, so Loupe holds it at boot and before each reset as Skiff does.

- `hal/fm1_irq.h`: `fm1_crash_t` also keeps the registers (r0..r15, rete, retx, usp, ssp), for the crash report's
  second page (a crash under heavy load, 4 Dec).
- `hal/fm1_sys.h`: `fm1_rails_boot()`, the core supplies raised to M-VAVE's own levels (VDC14 1.60 V, SYSVDD 1.38 V) at
  boot, after fm1-base and JIANT-BYTE 0.9.9-stab; `fm1_enter_uboot` also drops the second core's write limits.
- `hal/fm1_guard.h`: `fm1_guard_c1_walls()`, core 0's stacks and the RAM code closed to the second core's writes
  (after JIANT-BYTE 0.9.9-stab). Both for a crash at 99 % with two cores (5 Dec).
- `hal/smk_input.h`: the knobs give a step every half quadrature cycle (2 transitions), not on returning to the
  detent state: the SMK's knobs have no detents, and 12 turns took the master volume from 100 to 0 (2026-12-02).
  A two-state jump of a knob that had been still for over `SMK_ENC_GO` frames counts nothing (it counted on the way
  the last part turn went: a contact flickering both ways walked the knob on), and the core takes the knobs through
  `loupe_knob()`, where a choice takes a whole cycle (2026-12-10).
- `hal/smk_input.h`: a pad's release takes 4 low samples in a row (~10 ms; was 2), then the pad may not hit again for
  10 samples (~24 ms): one press that wobbled at the threshold counted twice, selecting a track and recording it
  (2026-12-05).

- `loader/ldr_screen.c`: the update mode screen names the Loupe installer (Skiff's says the Skiff installer).
- `web/fm1ota.js`: the installer also probes MIDI ports named "Loupe". A link's close() closes its ports (they
  stayed open, and the wait for the update loader opened every port each second: Chrome froze on Windows going
  from V016 to update mode: it was in update mode all along, and a new Chrome finished the install); while it
  waits, the running firmware's port is left alone until the computer says it has gone (the probe that hung);
  the loader is waited for 60 s (was 30), 5 s after the switch (was 3). If that port never goes within 15 s
  (Windows from V016: Chrome never saw the restart; update mode sat on the same port as "Felucca Update"), the
  page stops and says to open Chrome again and finish the install; the log is kept in the browser (2026-12-13).
- `web/fm1pkg.js`: M-VAVE's SMK-37 Elite V016 file (pinned by its SHA-256) is accepted for the way back, with the
  Pro's; the refusal names both.

Everything else is byte for byte Skiff's. To take a newer Skiff: copy the same files from its tree, apply the local
changes again, run `tools/check_fw.sh`, build, and test on a keyboard.
