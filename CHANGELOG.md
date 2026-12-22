# Changelog

## 0.4.0 (2026-12-21)

- **REF SYS page**: Out 1 plays on a reference hi-fi system in a listening room, a house model of an
  ultra-high-end rig (no product measured or named): towers with deep extension (18 Hz), +0.6 dB at 180 Hz,
  -1 dB at 2.8 kHz, +1.5 dB air from 11 kHz; ultra-linear amps (no compression, no added distortion).
  Controls: ON, ROOM (early reflections, 7 to 27 ms), STAGE (width with a locked centre, Side x0.85 to
  x1.35), WALL BASS (0 to +5 dB at 90 Hz), MIX. Zero latency. The page draws the towers' response.
  The same model as Aether NAM 0.15.0's Cab stage and SECTOR 3060 1.6.0's REF SYS.
- Pads routed to their own outputs (Out 2-16) stay dry.
- Five new host parameters (`ref_on`, `ref_room`, `ref_stage`, `ref_wall`, `ref_mix`), after all the
  existing ones; off by default, so older sessions sound and automate as before.
- Engine test 49 covers it: level within 3 dB, no latency, Mix 0 = dry, Out 2 untouched, saved with the
  session.

## 0.3.1 (2026-12-09)

- Copyright: NutsoSix (README, the package's THIRD-PARTY.txt).
- PREFS > ABOUT shows the licence (GNU AGPLv3, no warranty) and lists the E-mu and Kurzweil formats.
- E-mu Emulator III: the pan steps are computed (64 left, 63 right), no longer a table copied from emu3bm;
  the same values for all 128 settings.

## 0.3.0 (2026-12-08)

### Licence

SECTOR-9 is now free software under the GNU AGPLv3 (LICENSE). Each Windows package is published
with a source package of the same commit (SECTOR-9-0.3.0-source.zip). THIRD-PARTY.txt credits the
two E-mu Emulator III tables taken from emu3bm (GPLv3); docs/LICENSING.md records the options weighed.

### Checked for this release

- pluginval 1.0.4, strictness 5, on the built VST3 (not installed; GUI tests skipped): SUCCESS.
- 174 engine tests, 23 host tests (the VST3 loaded as a DAW does), 74,442 disk checks: the C++ and the
  Python readers read the same 30,955 samples and 11,743 programs.
- The disk readers fuzzed under AddressSanitizer: 20,000 damaged Kurzweil images, then 100,000 of every
  format after the three fixes below (seeds 21-25): no crash, memory error, hang or zone without its
  sample; the slowest case 1.3 s (budget 2 s).
- The largest disc so far, Kurzweil Arsenal (553 banks), mounts in 0.4 s; LIBRARY search with it mounted
  takes at most about 5 ms per keystroke (tested, budget 50 ms).
- In Ableton Live: every step of docs/HOST_CHECK.md, including the new step 5b (E-mu and Kurzweil), on
  the release candidate's binaries (commit c33ffa1; the plugin's source is unchanged since): all OK.

### New

- E-mu Emulator III / IIIx / ESI-32 discs (CD-ROM and hard-disk images): samples (mono and stereo, any
  rate up to 50 kHz), presets with both layers, velocity switches and crossfades, linked presets, tune,
  pan, nontranspose, loop settings and each zone's amp envelope (attack, hold, decay, sustain, release).
  Checked on four of E-mu's own CD-ROMs (5,753 samples, 3,029 presets). Levels, filter, LFO and
  positional / realtime crossfades are not played yet.
- E-mu Emulator IV / E4 banks on the same discs: samples, presets (voices, zones, key and velocity
  windows, tune, pan, level, nontranspose, amp envelope). Checked on E-mu's Producer Series Vol. 1 CD-ROM
  (3,828 samples, 487 presets). Layers a MIDI controller brings in are left out, and the program says so.
- Kurzweil K2000 / K2500 / K2600: FAT discs (CD-ROM, hard disk, floppy, raw CD .bin) and bare .KRZ /
  .K25 / .K26 banks. Samples (mono, stereo, multi-header), programs with their layers' keymaps: key
  ranges, velocity levels, root, keymap tuning (drum maps play fixed pitch), volume adjust, loops, each
  layer's amp envelope on the K2000's measured time grid and level curve, and its amp level and velocity
  response (F4 AMP Adjust and VelTrk, measured laws) and pan. Checked on four Kurzweil
  CD-ROMs (9,830 sample channels, 12,739 programs). ROM sounds, DSP algorithms, natural envelopes and LFOs
  are not played yet.
- E-mu Emulator IV: checked on three more Producer Series discs (3,143 samples, 843 presets).
- Program zones can carry their own velocity response (dB from velocity 127 to 1), used in place of the
  keys pad's VEL LEVEL (Kurzweil sets it).
- Program zones can carry their own amp envelope, used in place of the keys pad's ENV (E-mu sets it).
- Roland S-7xx: samples with rate code 16 (221 on the L7xx floppies) play at 48 kHz, not 44.1 kHz:
  measured, their pitched percussion is in tune within 6 cents at 48 kHz and 1.47 semitones flat at 44.1.
- The C++ runtime is built into the plugin and the app: no Visual C++ Redistributable needed (the package
  script checks that no binary imports it).
- Roland S-7xx: the fine-tune byte is confirmed as cents (the "Rc E GT" power chord is in tune within 3
  cents read that way).

### Fixed

- Kurzweil: a stereo layer whose right channel is damaged or missing named a stereo pair that was never
  made (found by fuzzing); it now plays the left channel alone.
- E-mu Emulator III: a damaged directory entry giving a bank more bytes than its clusters hold made the
  reader read outside its cluster list (found by fuzzing under AddressSanitizer; no real disc had one).
  Such a bank is now left out with a note, as the Python reader already did.
- Roland S-7xx floppies: a damaged sample claiming audio on thousands of disks of a set made a floppy take
  seconds to open, listing them one by one (found by fuzzing). A set numbers its disks in one byte, so
  such a sample is now left out with one note; the damaged floppies found open in about 0.1 s.

### Known limits

- Windows only in this package (no Visual C++ Redistributable needed any more).
- Not played from the disks yet: filters, LFOs and modulation (E-mu and Kurzweil); E-mu levels and
  positional / realtime crossfades; Kurzweil ROM sounds, DSP algorithms, natural envelopes, envelope
  velocity / key tracking and amp KeyTrk. Each is listed in the README with the reason.
- The 0.2.0 limits below still apply where 0.3.0 does not change them.

## 0.2.0 (2026-12-08)

The first packaged release: Windows x64, VST3, CLAP and a standalone app.

### What it does

- Reads sampler disks directly, without converting them first: Akai S900 / S950 floppies and S1000 /
  S3000 floppies, hard disks and CD-ROMs; Ensoniq EPS / EPS-16 Plus / ASR-10 (.img, .ede, .gkh, .bin,
  .efe); Roland S-7xx (CD-ROM, hard disk and floppy sets) and S-50 / S-550 / S-330 / W-30; HFE floppy
  captures (Gotek / HxC) of any of the floppy formats.
- Plays their samples on 16 pads and their programs, patches and performances across the keyboard (Keys
  mode), with key and velocity splits, crossfades, tune, pan, loops and per-part MIDI channels.
- Through models of the original converters (Akai S950 / S1000, Roland S-550 / S-760, Ensoniq EPS /
  ASR-10, Clean 32F), with an input drive and clip shapes.
- Pages: ENGINE, LIBRARY (search, crates, audition), LAYERS (edit a program's zones), CHOP, PRINT,
  STRETCH, MOD (matrix, LFO, steps, four macros), DAC, PREAMP, OUTPUTS (16 stereo outputs, choke groups),
  PREFS. MIDI learn with soft takeover and relative encoders. Sessions save everything and find moved
  disks again.

### Checked for this release

- pluginval 1.0.4, strictness 5, on the installed VST3: SUCCESS (Steinberg's own VST3 validator, an
  optional part, was not run).
- In Ableton Live: every step of docs/HOST_CHECK.md, without a crash, including removing the plugin,
  adding it again and quitting.
- 171 engine tests, 23 host tests (the VST3 loaded as a DAW does), 15,140 disk checks: the C++ and the
  Python readers read the same 6,207 samples and 1,975 programs, on 14 synthetic disk images and 340 real
  ones.

### Since the last unpackaged build

- Fixed: a host hung when quitting after SECTOR-9 was closed and opened again.
- Roland S-7xx floppies: the real layout, measured on 54 of Roland's library disks; a volume spread over
  two floppies reads from either disk, and is listed once; patches and performances are read.
- Ensoniq EPS-16 Plus: 50 of 295 wavesamples on Ensoniq's factory disks store no usable sample rate; they
  are left out with a note instead of playing about 14 times too fast. Giebler .gkh images are read.
- Akai S900: a zone can be up to +18.75 dB loud (was +12), as loud as an S900 program asks.

### Known limits

- Windows only in this package. Needs the Microsoft Visual C++ 2015-2022 x64 Redistributable.
- Not read: Akai S900 hard disks; S900 compressed samples are untested on real disks; the 50 EPS-16 Plus
  wavesamples above; low-density S-7xx floppies are unseen. Envelopes, filters and LFOs stored on the
  disks are not played (the engine has its own per pad).
- The README lists every format detail that is measured, documented or not checked.

### Licence

Built with JUCE 8 (AGPLv3 or the commercial JUCE licence) and, in the standalone app, Steinberg's ASIO SDK
(GPLv3 or Steinberg's proprietary licence). SECTOR-9's own licence has not been chosen yet: until it is,
this build is for its owner's use, not for passing on. See THIRD-PARTY.txt in the package.
