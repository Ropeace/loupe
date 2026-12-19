# Loupe

An 8-track MIDI looper firmware for the M-VAVE SMK-37 Elite (and Pro): play loops on the keys and pads,
quantize only the tracks you choose, and build a full jam with built-in drums, synths and keys.

**Status: open beta (0.9 beta, [Releases](https://github.com/marius-tarceatu/loupe/releases)).** Loupe runs on the
SMK-37 Elite and in the browser emulator; the SMK-37 Pro and MKE-P37 packages are built but not tried on a keyboard
yet. Builds named `loupe-pipeline-test-*` (before December 2026) only checked the toolchain: never install those.

## Install

**https://marius-tarceatu.github.io/loupe/install.html** (Chrome or Edge on a computer, the keyboard on a USB data
cable): **Connect**, then **Install Loupe**. It takes about two minutes and works from M-VAVE's firmware V016 (an
older one: update it with M-VAVE's own updater first), from Loupe (an update keeps your songs and settings) or from
another firmware that keeps the update path (Skiff, Felucca). The same page puts M-VAVE's firmware back: pick
M-VAVE's unmodified V016 file (save your songs with the Library first). The page has the newest release (now 0.9
beta); opened as install.html?dev, it also offers the newest development build of `main` under **Version**, for testing. It never writes the keyboard's
calibration; for a complete flash backup first, and the command-line way, see
[docs/HARDWARE.md](docs/HARDWARE.md).

## Support

Loupe is free and stays free. If you enjoy it and feel like it, you can support it on
**[Ko-fi](https://ko-fi.com/mariustarceatu)**.

## Try it in the browser

The emulator runs the same C code that will run on the keyboard, compiled to WebAssembly:
**https://marius-tarceatu.github.io/loupe/** (Chrome or Edge; connect a MIDI keyboard with the button at the top).

## What works (step 1)

- 8 MIDI loop tracks against one tempo; each track its own length (1 beat to 16 bars), all in sync
- record from stop with a 1-bar count-in; loops start and close on the next bar (or beat / half bar)
- overdub or replace; mute (double tap the track's bottom pad), clear (SHIFT + its bottom pad)
- undo (SCALE) and redo (SHIFT + SCALE): one history for all tracks, the last 32 steps, newest first; every loop cycle
  of an overdub that changed something is its own step; the screen says which track it undid, or that nothing is left
- per-track quantize (grid, strength), applied without losing the played timing
- everything played is recorded: notes, velocity, knob moves, pitch bend, mod wheel, pressure
- sounds: drums (step 2), the VA synth (step 3), the DX7 keys (step 4), an organ, mallets, plucked strings, a
  string machine, a wavetable synth and (17 Dec, on test) a modelled piano
- the screen: main view (the selected track as a piano roll: notes on pitch rows, a drum kit as a step grid, its knob
  moves as a curve; under it the knob row, what each of the 8 knobs turns there, with where it stands; all 8 tracks
  under that as strips), sound pages (8 knobs in a row), loop, global and preset pages, pop-ups, count-in

## On the keyboard (hardware build 1)

`./build.sh` builds a package for each SMK-37 model (`build/loupe-smk37-elite.fwsc`, `-pro`, `-mke`) on Skiff's
board layer (`firmware/skiff/`, see its UPSTREAM.md): the screen, keys, pads, knobs, faders, wheels, sound, USB MIDI
and USB audio, MIDI OUT on the TRS jack, sessions on the flash, and the update path the installers use. Each build
on GitHub attaches them under **Artifacts**; the Install page (above) carries the newest release and main's newest. The careful way, with a
flash backup first: **[docs/HARDWARE.md](docs/HARDWARE.md)** (the backup, the install, the first tests, the way
back).

On the SMK-37 the clock follows USB only (its TRS jack is MIDI OUT), and the GLOBE page shows the audio's CPU share.

## Scenes

Like Ableton's: each track has a loop for each of 8 scenes (a verse, a chorus, a bridge ...) and plays one of them.

- **PAD BANK** goes LOOPS -> SCENES -> PLAY. In SCENES the bottom pads are the scenes (the song's white, the ones
  with loops lit, the one coming blinking with the beat), the top pads the tracks (a tap: select / record, as ever)
- **a scene pad** moves every track to its loop in that scene at the end of the phrase (when the longest loop
  playing comes round), all starting together; a track with nothing there goes quiet (the part you play live). Tapped
  again before then: cancelled. Stopped: at once
- **a track pad held + a scene pad**: that track alone moves, at the next bar and in time with the rest, so you can
  record its part for the chorus while the verse plays (its pad records, as ever), then hold + tap scene 1 to put it
  back until the chorus comes
- **track pads held + SHIFT + a scene pad**: just those tracks' loops are copied into that scene (each where it has
  none there); nothing moves, so a scene can start with only the drums (two or more held: they move or copy together)
- **SHIFT + an empty scene pad**: the scene starts as a copy of everything playing, and comes at the phrase end;
  **SHIFT + a scene pad held 1 s**: cleared (the scene playing: the song goes back to the scene before it, at once, in
  time). A scene pad launches the moment it's pressed, and holding it alone does nothing more (a resting finger once
  cleared a scene)
- the screen: the header shows the song's scene (S2; S1>2 while 2 is coming), a strip shows its track's scene number
  when it is on another one
- a track's loops in all its scenes share its 1024 events; a track's undo history ends where it changes scene; the
  song saves every scene (format 3: older firmware won't load such a song)
- **the song** (17 Dec; **SHIFT + PAD BANK**, again to leave): up to 16 steps, each a scene for a number of bars,
  played through by themselves. On its page the scene pads write the steps in turn (the step after the cursor, the
  same bars as the step before); knob 1 the step, 2 its scene (or END: the song ends there), 3 its bars (1-64), 4 on /
  off, 5 what comes at the end (AGAIN from step 1, or STOP). On, PLAY starts it at step 1; turned on while playing,
  step 1 comes at the next bar. A scene pad of your own turns it off. The song file keeps it (older firmware won't
  load a song with one)

## Song setups

Ready-made starting points for live looping a song: the sounds on the 8 tracks, the tempo, levels, effects, quantize
and arpeggiator set up for it, and nothing recorded, so every part is yours to play.

- **SHIFT + GLOBE**, knob 1 to **SETUPS**: the list, with each setup's tempo and key. A top pad loads that setup (over
  loops: press it again). It takes the place of the song in memory; the 8 saved slots stay as they are (SAVE keeps
  the setup, or what you made with it, in one of them). The screen then says the key to play in
- the first eight: TAKE ON ME (169 BPM, A major), WHAT IS LOVE (124, G minor), RHYTHM IS A DANCER (124, A minor),
  ANOTHER NIGHT (126, G major), SMALLTOWN BOY (134, C minor), COCO JAMBO (100, C# minor), L'AMOUR TOUJOURS (135,
  D major), SWEET DREAMS (126, C minor)
- **making one**: set it up on the keyboard or in the emulator and save it in a slot; save that slot as a .loupe file
  with the Library; put the file in [setups/](setups/) with a line in `setups/setups.txt` (`file | NAME | KEY`: the
  name in capitals, short enough for its row); run `python3 tools/gen_setups.py` (it checks each file and writes
  `src/setups_data.h`) and build. More than 8: < and > page through them

## Effects, arpeggiator and more (step 7)

- **FX pages** (FX; FX again or the arrows for the next page, FX after the last closes them):
  - TRACK: the selected track's reverb, delay and **chorus / flanger** sends, its **pan**, its sidechain **duck**, its
    **drive** and its **compressor** (recorded like its knobs; a drum kit's delay send is its KIT page's DLY, and each
    drum sound has its own REV on its SOUND page), and knob 8, its **velocity** (17 Dec): 100 % plays as played, less
    brings the notes toward 100, FIX plays them all at 100 (say for the drums, and a lead at 100 %). It acts on what
    the track plays, live and from its loops, so it can change after recording; set, not recorded; kept with the
    song; on an External track it is the velocity sent. (GLOBE's KEYS / PADS VELOCITY is the touch of the keyboard
    itself, for every track)
  - EQ: the selected track's low cut (off, 20 Hz to ~900 Hz), low shelf (150 Hz), mid bell and its frequency (150 Hz
    to 8 kHz), high shelf (5 kHz), all +-12 dB, and high cut (~500 Hz to 15 kHz, or off)
  - SHARED: reverb size (0.5 to 9 s) and tone, delay time in note values (1/32 to 1/2, dotted and triplet; it follows
    the tempo, led or followed) and feedback, master comp, the sidechain's source (SIDE: the kick, or a track) and its
    release (PUMP: 30 ms to ~1 s). The master level is SHIFT + knob 1. **SHIFT + FX** bypasses the effects (the
    header shows FX in red, the LED blinks)
  - MOD: the third shared effect, CHORUS (two taps around 12 ms swept a quarter turn apart: wider, thicker) or
    FLANGER (swept from 0.3 ms to ~4 ms, fed back: the jet sweep), its rate (0.05 to 8 Hz), depth and feedback
- **sidechain**: each note of its source (the kick: a kit's first sound, C; or any note of the track chosen) pulls
  every track with a DUCK down within ~2 ms, as far as its DUCK says, and lets it back up along a smooth curve over
  the release: the pump. A meter beside DUCK shows the pull
- a track's own effects run between its sound and its fader: the EQ, then the drive (a soft clip, brought back to the
  level that went in: it adds harmonics, not loudness), then the compressor (one knob: the threshold down to -30 dB
  at 4:1, the level made up after; a meter beside it shows its pull). Flat and off they cost nothing
- the pan places the track at constant power (as loud in the middle as before); a stereo sound pans whole, its width
  narrowing as it goes to one side
- the reverb is Felucca's HALL (an 8-line feedback delay network, stereo); the delay is Felucca's, with a crossfade
  when its time changes; then the master: comp (one knob: more drive into it, denser and louder), the metronome's
  click, a peak limiter and the soft clip. Tails end in exact silence
- **ARP** turns the arpeggiator on for the selected track; **SHIFT + ARP** opens its page: mode (up, down, up and
  down, as played, random, chord), rate (1/4 to 1/32, triplets), 1 to 4 octaves, gate, latch. Its notes fall on the
  loops' grid and are recorded as notes
- **NOTE REPEAT** repeats the drum hits you hold on a drum track (**SHIFT + NOTE REPEAT**: the rate), recorded too
- **copy track** (SHIFT + PARA, then a track pad): the loop and its sound go to that track, in phase (a track that
  has a loop wants a second press)
- **octave** (OCT- / OCT+): each track keeps its own, saved with the song. A bass sound starts an octave down
  wherever it is (the BASS track from power-up); picking a bass patch takes the track down one, another sound brings
  it back, and what you set on top stays. The buttons show it: lit one octave away, blinking with the beat at two,
  twice a beat at three. **OCT- and OCT+ together** reset it (to 0, a bass to -1); with SHIFT, the loop's transpose
- **transpose** (SHIFT + OCT, or the loop page's knob 8): the selected loop moves by semitones (up to two octaves
  either way) without losing anything; what you play into it while transposed lands where it sounds
- **GLOBE**: **METRONOME ON USB** (knob 5; off: the headphones and line out have the click, USB audio, what OBS or
  a DAW records, doesn't) and the **theme** (yellow, white, teal, pink, blue, green, red, purple). They, the clock
  source and the master volume are kept as the device's settings; CHORD alone switches the metronome, **SHIFT +
  CHORD tapped in time sets the tempo** (tap tempo: two taps or more, a pause of 2 s starts over)
- **GLOBE again: the second page** (GLOBE a third time closes it): **KEYS VELOCITY** and **PADS VELOCITY** (SOFT: a
  lighter touch plays louder, NORMAL, HARD: the reverse, FIXED: always the **FIXED VELOCITY** of knob 3), the
  **SUSTAIN PEDAL** (on or off), and the **SCALE** the keys keep to with its **KEY** (major, minor, dorian,
  mixolydian, harmonic minor, pentatonic, minor pentatonic, blues; a note outside it plays the nearest one inside,
  half way between two the lower; not on a kit). Velocity and the pedal are the keyboard's settings; the scale is the
  song's, saved with it
- **velocity** (17 Dec): every sound but the organ (an organ's keys have none) is clearly softer played softly, on
  one curve in decibels as the DX7's: 64 about 6-8 dB under the hardest, 30 about 13-16 (it was a straight line, ~3 dB
  from 64 to 127). Each engine's VEL knob says how much (on the VA it moves the filter too, and the level always
  follows some); the string machine's sounds have some now (they had none); a high-gain guitar (DISTORTION, LEAD,
  METAL) stays as loud, as a real amp does, only its pick changes
- **the sustain pedal** (the SMK-37's pedal jack, or CC 64 from a keyboard on MIDI in): a key let go while it is
  down sounds on until it comes up, and a loop records the note that long; a note struck again while held ends and
  sounds again; not on a kit. Either kind of pedal works: whatever it reads at power-up is "up" (don't hold it then;
  plugged in later: the page's SUSTAIN PEDAL off and on again takes its "up" again). The page shows DOWN while it is.
  In the emulator: hold Tab
- sessions keep the sends, effects, transpose, arp and note repeat (format 2; step 6's sessions still load)

## Sync, External tracks and sessions (step 6)

- **MIDI clock** (GLOBE, knob 6): INT (Loupe leads: it sends clock, 24 a beat, also while stopped, Start at tick 0
  after the count-in, Stop) or USB / TRS (Loupe follows: the tempo from the clocks, Start and Stop from outside, the
  loops locked to the clocks; the header shows USB or TRS, blinking while no clock comes; PLAY and the tempo wait)
- **External tracks** (PATCH, knob 2: EXT; knob 1 picks the MIDI channel): no sound here; the track's notes, its 8
  knobs (CC 74, 71, 73, 75, 72, 91, 93, 10 to start with), bend, pressure, mod and fader (CC 7) go out as MIDI, live
  and from the loop. **PARA twice** opens CC NUMBERS: each knob's CC number (1-119), set to whatever the other synth's
  firmware listens to; kept with the song and across channels, not recorded
- **the last jam** (17 Dec): kept by itself whenever the loops are stopped, nothing records or sounds and nothing
  was touched for 3 seconds (writing the flash silences the sound a moment, so never while the loops play), so a
  crash or a pulled cable loses at most what was played since the last stop. SHIFT + GLOBE, knob 1 to **LAST JAM**,
  pad 1 brings it back (over loops: press it again); after power-up the screen says when one is kept. It has the
  16 KiB left after the patch bank (most jams; a bigger one is told once: save it to a slot)
- **sessions** (SHIFT + GLOBE): 8 slots on the top pads; knob 1 picks SAVE, LOAD or DELETE (or SETUPS, see
  [Song setups](#song-setups), or LAST JAM); overwriting, loading over
  loops and deleting want a second press. A session is everything: the loops, sounds, levels, mutes, quantize, swing,
  tempo and global settings (not the undo history; the clock source is a device setting). In the emulator they are kept in the
  browser; on the keyboard they go to flash
- **the Library** (the site's library.html, Chrome or Edge, or Chrome on Android; the keyboard on USB): any of the 8
  sessions saved as a .loupe file on the computer and put back into any slot, a slot loaded from there, the 32 user
  patches saved and loaded as a bank or one at a time, a full backup in one file. Over USB MIDI SysEx (src/remote.c):
  what is written is checked whole before the flash is touched
- **the Screen page** (the site's screen.html, Chrome or Edge; the keyboard on USB): the keyboard's screen on the
  computer at 720, 960 or 1200 pixels, sharp, to record as a video (MP4 where the browser makes one, with the
  keyboard's sound from its USB audio if picked), save as a picture, or capture with OBS. The keyboard sends only the
  8 x 8 tiles that change (src/mirror.c: as runs or a small palette, whichever is shorter, ~15 KB for a whole screen,
  ~35 KB a second with 8 loops playing), only the newest of a tile when the link falls behind, and only while the page
  asks. Timing Steady shows each whole frame 250 ms after the keyboard drew it, always, so the picture keeps one
  delay behind the sound: in OBS, the keyboard's sound gets that Sync Offset (the page says it)
- **USB audio** comes with the hardware stage

## Quantize and knob recording (step 5)

- the loop page (SEQ): quantize on / off, grid, strength, overdub or replace, swing (any track), loop length
  (turn right: double, left: halve; undoable) and knob moves (turn left: clear them, keeping the notes; undoable)
- knob moves, pitch bend, mod wheel and pressure are recorded like automation: in an overdub a new move replaces the
  old ones for the stretch it covers; dense streams (a bend wheel) are thinned to one move every ~12 ms
- the loop plays them back the same every cycle: each cycle starts from the first recorded value, and play, unmute,
  undo and redo put every knob where the loop has it at that moment
- undoing (or clearing) the last knob moves puts the knob back where it was before them; stopping puts a loop's
  bend, mod and pressure back at rest
- small marks under a track's lane on the main view show where its knob moves are

## Drums (step 2)

- Felucca's drum voices (kick, snare, clap, six-square hats, toms, congas, rims, claves, bells, cymbals), in
  9 kits of 16 sounds: BASIC (Felucca's own), PERC, and the model kits 80, 77, 66, 55, 10, DEEP, TIGHT
- BASIC's four toms are acoustic, Loupe's own (src/hand.inc, like PERC): a tom's batter head ringing from a stick's
  strike, its crack on top, the head's pitch settling after the hit; the floor tom deepest and longest (the model kits
  keep their machines' toms, the floor tom theirs down 9 semitones)
- every kit's crash is a 16-inch crash cymbal modelled on the computer (tools/gen_crash.py: thousands of beating
  partials, a burst over a long, darkening tail) and played as a recording (62 KB of flash); a softer hit is darker,
  TUNE plays it faster or slower, TONE sets its brightness, DECAY under the middle shortens it
- PERC: acoustic hand percussion of Loupe's own (src/hand.inc): congas, bongos, timbales, cowbell, agogos, clave,
  woodblock and triangle as their partials ringing from a strike (a soft hand darker, a stick or a hard hit brighter;
  the skins' pitch settling after the hit, the slap), the shaker and tambourine as beads and jingles colliding (PhISEM),
  a splash, a clap of three pairs of hands; each hit a little different, as a player's
- each sound its own voice and 8 parameters (SOUND page): tune, decay, tone, its extra (snap, spread, sizzle, bend,
  crack, strike), drive, level, pan, reverb send
- the kit (KIT page): kit, tune, decay, crush, compressor, swing (the track's off-beats), level, delay send
- play a sound to edit it; on the keys every one of a kit's 16 sounds has a key, in two General MIDI-like layouts
  that take turns octave by octave (OCT swaps them; an outside keyboard gets the same, the first from note 36):
  - a kit: C kick, C# rim, D snare, D# clap, E snare 2, F floor tom, F# closed hat, G low tom, G# shaker, A mid tom,
    A# open hat, B high tom (the toms where General MIDI has them); the next octave the same but C kick 2, C# crash,
    D# clave, G# cowbell
  - PERC (General MIDI's hand percussion): C bongo hi, C# bongo lo, D conga hi, D# clap, E conga lo, F timbal hi,
    F# shaker forward (the hard stroke), G agogo hi, G# shaker back (the soft stroke), A timbal lo, A# tambourine,
    B cowbell; the next octave: C bongo hi, C# bongo lo, D conga hi, D# clave, E woodblock, F timbal hi, F# timbal lo,
    G splash, G# agogo lo, A triangle, A# tambourine, B cowbell
- PAD BANK (to PLAY) turns the pads into the kit's 16 sounds (sound 1, the kick, bottom left)
- reverb and delay sends are kept and act once the FX arrive (step 7)

## VA synth (step 3)

Loupe's own two-oscillator synth, built on Felucca-Engines' oscillators and filter. Four pages of 8 knobs:

| Page | Knobs |
| --- | --- |
| MAIN | cutoff, resonance, filter envelope amount, drive, attack, decay, sustain, release |
| OSC | OSC 1 wave, OSC 2 wave (saw, square, triangle, sine), OSC 2 tune (-24..+24 st), detune, OSC 2 level, pulse width, noise, hard sync |
| FILTER | type (12 or 24 dB low-pass, band-pass, high-pass), key tracking, velocity, glide, filter attack, decay, sustain, release |
| LFO | rate (0.05..30 Hz), depth, shape (sine, triangle, saw, square, S&H), target (pitch, OSC 2, filter, pulse width, amp), unison (off, 2X..4X), spread, voice mode (poly, mono, legato), volume |

- 8 voices a track; unison uses 2 to 4 of them a note, detuned and spread across the stereo field
- mono and legato keep the keys held: letting go of a key goes back to the one still held; glide slides between notes
- hard sync works with any OSC 2 wave and is band-limited; LFO > OSC 2 sweeps the synced timbre
- the mod wheel brings in more of the LFO, pressure opens the filter
- 16 presets: FAT BASS, SUB BASS, ACID, PLUCK BASS, WOBBLE, SAW LEAD, SYNC LEAD, HYPER LEAD, SOFT PAD, WARM PAD,
  STRINGS, SOFT KEYS, PLUCK, GLASS, BRASS, CHORD STAB (PATCH, then knob 1 or the arrows)

## DX7 keys (step 4)

Six-operator FM: msfa, the core of Dexed, as Felucca ported it to integer C, with Loupe's own bank of 12 presets:
TINE EP, SUITCASE, WURLY, SOFT EP, DX BALLAD, STAGE EP, BELL EP, FM CLAV, VIBES, MARIMBA, BELLS, DRAWBARS
(written as readable operator settings in `tools/gen_keys_patches.py`; no factory ROM data).

| Page | Knobs |
| --- | --- |
| MAIN | brightness, hardness, cutoff, resonance, attack, decay, release, detune |
| MOD | tremolo rate, tremolo depth, filter envelope, velocity > filter, key tracking, drive, chorus, volume |

- brightness and hardness are macros over the patch (the modulators' level; their velocity response and how fast
  their bite dies); attack, decay and release scale the operator envelopes; detune spreads the carriers
- the tremolo moves between the two sides, as a suitcase piano's; the chorus is stereo
- the mod wheel brings in more tremolo, pressure adds brightness; 8 voices a track
- at power-up a track an engine: 1 DRUMS and 2 PERC the kits, 3 BASS the VA's FAT BASS, 4 KEYS the DX7's TINE EP,
  5 PAD the string machine's SOLINA, 6 LEAD the wavetable's SYNC LEAD, 7 the plucked ELECTRIC guitar, 8 the organ's
  JAZZ (13 Dec); PATCH, then knob 2 picks the engine for any track

## Organ

A tonewheel organ's sound, Loupe's own code, with 11 presets: JAZZ, GOSPEL, ROCK, FULL, BALLAD, SOUL, CHURCH,
FLUTE, BRIGHT, PERCUSSIVE, COMBO. PATCH, then knob 2: the engine after the DX7 keys.

| Page | Knobs |
| --- | --- |
| DRAWBARS | 16', 5 1/3', 8', 4', 2 2/3', 2', 1 3/5', 1' (0-8 each, 3 dB a step; the 1' bar also draws 1 1/3') |
| ORGAN | percussion (off, 2nd, 3rd), its level, its decay, key click, vibrato (off, V1-V3, C1-C3), rotary (off, slow, fast), drive, volume |

- the percussion is struck by the first key down with none held: legato notes play on without it, as on the real thing
- the top notes fold their highest bars down an octave, as the tonewheels run out
- the rotary speaker: a horn and a drum, each spinning up and down at its own pace; the mod wheel up switches it to fast
- no velocity (an organ's keys have none); 8 voices a track

## Mallets

Struck bars, tines and bells, Loupe's own code: each note is a few modes (decaying sines at the instrument's ratios
to the note: a marimba's 1 : 4 : 10, a free bar's 1 : 2.76 : 5.40 : 8.93, a bell's hum, prime, tierce and nominal),
struck together. 14 presets: MARIMBA, VIBES, XYLOPHONE, GLOCK, KALIMBA, STEEL PAN, BELLS, CELESTA, SOFT MARIMBA,
MUSIC BOX, GAMELAN, MOTOR VIBES, LOG DRUM, CRYSTAL.

| Page | Knobs |
| --- | --- |
| MALLET | model (marimba, vibes, xylophone, glockenspiel, kalimba, steel pan, bell, celesta), hardness, decay, damping, tone, resonator, strike noise, velocity |
| MORE | motor rate, motor depth, stereo spread, warble, stretch, key track, tune, volume |

- hardness: a soft mallet strikes the upper modes less and takes a few ms to strike; velocity adds to it
- damping is what letting go of a key does: 0 lets the note ring on (a vibraphone's pedal down), up to a quick stop
- the resonator is the tube under a bar (the fundamental louder and longer); warble a slow beat beside it
- the motor is a vibraphone's tremolo; spread places the notes across the stereo field, low to the left
- 8 voices a track

## Plucked strings

Loupe's own code on the Karplus-Strong idea: a delay line as long as the note's period, fed back through a gentle
low-pass, rings as a string does when a burst of noise is put in it. 20 presets: NYLON GUITAR, STEEL GUITAR, ELECTRIC,
CRUNCH, FINGER BASS, PICK BASS, HARP, KOTO, SITAR, BANJO, HARPSICHORD, PIZZICATO, MUTED, DISTORTION, LEAD, METAL,
12-STRING, JAZZ GUITAR, DULCIMER, UKULELE.

| Page | Knobs |
| --- | --- |
| STRING | brightness, pluck position, decay, damping, release damp, body, buzz, velocity |
| MORE | stereo spread, drive, tone, detune, key track, pick noise, tune, volume |

- brightness is the pluck (a thumb to a pick; velocity adds to it); position is where: near the bridge (thin) to the
  middle (round)
- damping is how fast the highs fade while it rings; release damp is what letting go does (0 rings on, as a harp)
- body adds a guitar body's two resonances; buzz a sitar's bridge
- drive is an amplifier, from clean through crunch to high gain (two stages, the lows thinned before the gain so
  chords stay tight), and a 4x12 cabinet after it; DISTORTION, LEAD and METAL are high gain (METAL plays an octave down)
- the strings are in tune from the top of the keyboard down to C1 (the low ones run at a lower rate: the part's memory
  holds 192 samples a string); 8 voices a track

## String machine

The 1970s string ensemble's sound, Loupe's own code: three sawtooths a note (16', 8', 4'), a low-pass, each note's
swell and fade, then the ensemble that made those machines (three delays swept by a slow and a fast wave a third of a
turn apart, into the two sides) and a phaser. 11 presets: SOLINA, ENSEMBLE, OXYGENE, VIOLINS, CELLOS, SLOW STRINGS,
80S POP, DARK PAD, DRIFT, OCTAVES, VIBRATO.

| Page | Knobs |
| --- | --- |
| STRINGS | violin 4', viola 8', cello 16', brightness, attack, release, ensemble, velocity |
| MORE | ensemble rate, phaser, phaser rate, phaser feedback, detune, width, tune, volume |

- attack is the time to full (3 ms to 3 s), release the time to fade (20 ms to 5 s)
- detune sets each note a little off the others, as an old machine drifts; 8 voices a track

## Wavetable

A wavetable synth, Loupe's own code and waves (made by `tools/gen_waves.py`): 8 banks of 8 single-cycle waves (BASIC,
PULSE, SYNC, FM, VOCAL, RESO, ORGAN, DIGITAL), a second oscillator, a sub, a low-pass and one envelope. 15 presets:
SWEEP PAD, VOX, SYNC LEAD, FM KEYS, PWM STRINGS, DIGI BELL, WAVE BASS, ORGAN WAVE, GROWL, INIT, CHOIR, RESO PLUCK,
DIGI HARP, SUB BASS, PULSE BASS.

| Page | Knobs |
| --- | --- |
| WAVE | bank, position, envelope to position, LFO to position, LFO rate, osc B detune, osc B level, sub |
| FILTER/AMP | cutoff, resonance, envelope to cutoff, attack, decay, sustain, release, volume |

- between two waves of the bank the sound is a blend of both; the envelope, the LFO and the mod wheel move the
  position while a note plays. The screen shows the bank and the wave where the position knob stands
- each wave is kept for five octaves, with fewer harmonics higher up, so high notes do not alias; 8 voices a track

## Piano (on test, 17 Dec)

A modelled piano, Loupe's own code, not samples (on the engine knob after the DX7 keys). Each note is its strings'
partials, each a sine at its own frequency fading at its own rate, set going by a felt hammer:

- the strings are stiff, so each partial sits a little above k times the note, more so up high, and the tuning is
  stretched as a tuner sets a piano (STRETCH: how much of both; `tools/gen_piano.py` works the tables out)
- the hammer's felt hardens the faster it comes: a soft note is dark and quiet, a hard one bright (HARD the felt, VEL
  how much velocity matters); it strikes about an eighth along the string, so the partials near 8, 16 ... are weak
  (STRIKE moves it)
- each note falls twice, quickly then the long aftersound (PROMPT how much is quick); the low partials' strings sit a
  hair apart and beat (UNISON); higher partials fade sooner (BRIGHT: less so); DECAY the whole length
- letting go brings the damper down (DAMP how fast; the bass slower); from F6 up there are none, as on a piano
- the soundboard sends the deep bass's fundamental out weakly, as a real one does; KNOCK is the hammer's thump and the
  action; LID softens the highs as it closes, TONE tilts the sound darker or brighter; SPREAD places low notes left
- a track's notes share 160 partials (in the memory every track has, no more); a note starts only the partials it can
  be heard with (fewer when soft), faded ones give their place back, and when it's busy the quietest fade out in ~10 ms
  to make room: 16 notes at once. PARTIALS caps how many a note may take
- presets: GRAND, MELLOW GRAND, BRIGHT GRAND, UPRIGHT, HONKY TONK. `tools/piano_demo.c` plays `tools/piano_score.py`'s
  score through the synth into a WAV (the sound check)

| Page | Knobs |
| --- | --- |
| HAMMER | felt, strike point, decay, dampers, unison detune, bright decay, knock, velocity |
| STRINGS | stretch, prompt decay, stereo spread, partials, tone, lid, tune, volume |

## Layout

| Path | What |
| --- | --- |
| `src/` | the portable core: `looper.c` (the looper), `synth.c` (the sound: `va.inc` the synth, `drums.inc` the drums, `hand.inc` the PERC kit's hand percussion, `keys.inc` the DX7 keys, `organ.inc` the organ, `mallet.inc` the mallets, `pluck.inc` the plucked strings, `strings.inc` the string machine, `wave.inc` the wavetable synth, `piano.inc` the piano, `fx.inc` the effects), `arp.c` (arpeggiator and note repeat), `session.c` (sessions and settings), `remote.c` (the Library's link over USB), `mirror.c` (the screen for the Screen page), `app.c` (controls), `ui.c` + `gfx.c` (screen) |
| `web/` | the browser emulator (WebAssembly wrapper, AudioWorklet, the panel) |
| `tests/host.c` | scripted tests of the core with screenshots and audio (`tools/test.sh`) |
| `third_party/` | Felucca-Engines (MIT: the DSP the synth is built on), Felucca's drum voices (GPL-3.0), msfa as Felucca ported it (Apache-2.0: the keys' FM), Barlow Condensed (OFL) |
| `firmware/` | the SMK-37 platform (`loupe_fw.c`) and Skiff's board layer it runs on (`skiff/`) |
| `docs/HARDWARE.md` | backing up, installing, testing and going back on a keyboard |
| `web/install.html`, `install.js`, `fm1ota.js`, `fm1pkg.js` | the Install page (the update protocol and package code from Skiff; `tests/install_page.mjs` runs it against a simulated keyboard) |
| `tools/gen_crash.py` | the kits' crash, modelled offline (writes `src/crash_sample.h`; needs numpy) |
| `tools/site_packages.mjs` | puts a build's packages on the site for the Install page (the pages workflow runs it) |
| `build.sh`, `tools/build_fw.py` | the firmware build (one package per SMK-37 model); `tools/check_fw.sh` checks its sources on a host |

## Building

- Tests: `./tools/test.sh` (gcc)
- Emulator: `./tools/build_web.sh` (clang with the wasm32 target and wasm-ld), then serve `build/web/`
- Firmware: GitHub Actions builds every push with the community [fm1-build](https://github.com/zvenson/fm1-build)
  workflow (JieLi's Linux toolchain and AC79 SDK); packages appear under each run's **Artifacts**
- A release: push a tag `vX.Y` or `vX.Y-beta` (one digit each). Its build is `./build.sh --release X.Y-beta`
  (packages `loupe-smk37-<model>-X.Y-beta.fwsc`, identity `<model>_8XY`, "X.Y BETA" on the start screen), the
  workflow makes the GitHub release, and the site's Install page then offers it first

## Credits

Loupe stands on open-source work: [Felucca](https://github.com/hugelton/Felucca) and Felucca-Engines by Leo Kuroshita
(Hügelton Instruments; the reverb and delay are Felucca's), msfa from [Dexed](https://github.com/asb2m10/dexed) by Google Inc. and Pascal Gauthier (the
keys' FM, in Felucca's integer port), genkigenki's SMK-37 port, and [Skiff](https://github.com/illuminus5/skiff), whose SMK-37 hardware
layer, update loader and browser installer code Loupe builds on. Font: Barlow Condensed (SIL Open Font License).

## License

Copyright (C) 2026 Marius Tarceatu. GPL-3.0-only. See [LICENSE](LICENSE). Third-party parts keep their own licenses (`third_party/*`). The firmware
packages also carry three JieLi AC79 SDK files (uboot.boot, cfg_tool.bin, eq_cfg_hw.bin), under the Apache License 2.0
([LICENSES/Apache-2.0.txt](LICENSES/Apache-2.0.txt)), which the Install page ships beside them.

### The name

Loupe is made by Marius Tarceatu. The name "Loupe" and its logo (the loop sign in the name) are his and are not
part of the license: GPL-3.0 lets anyone change and share this code, but a changed version must not be called Loupe
or look like an official Loupe release. Give it a name of its own, and keep the credit "Loupe by Marius Tarceatu"
with the other copyright notices, as the license asks. These are additional terms under section 7 of GPL-3.0
(7(b): author attributions kept; 7(e): no rights to the name or logo).
