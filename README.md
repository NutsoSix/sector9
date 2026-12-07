# SECTOR-9 Legacy Disk Sampler

A sampler plugin that reads Akai, Ensoniq and Roland sampler disks and plays them through
models of the original converters.

## Layout

| Folder | What is in it |
| --- | --- |
| `tools/` | Python disk readers and their tests (no dependencies, Python 3.9+) |
| `demo/` | Browser sound demo of the machine models (published as an artifact) |
| `design/` | Source of the 13-page interface design canvas |

## Disk readers

```
python tools/akai_reader.py ls disk.img                 # Akai S1000/S3000 floppy, hard disk, CD-ROM
python tools/akai_reader.py export disk.img out/        # every sample -> WAV with loops
python tools/ensoniq_reader.py ls disk.img              # Ensoniq EPS / EPS-16+ / ASR-10
python tools/ensoniq_reader.py extract disk.img out/    # every file -> .efe
python tools/ensoniq_reader.py wav disk.img out/        # instruments -> WAV with root key and loops
python tools/roland_reader.py ls disk.iso               # Roland S-750 / S-760 / S-770 / DJ-70
python tools/roland_reader.py wav disk.iso out/         # every sample -> WAV at its own rate
python tools/roland12_reader.py wav disk.out out/       # Roland S-50 / S-550 / S-330 / W-30 (12-bit)
python tools/stereo_join.py out/                        # L/R pairs -> out/.../stereo/ (run by akai and roland export)
python tools/test_akai_reader.py && python tools/test_ensoniq_reader.py && python tools/test_roland_reader.py && python tools/test_roland12_reader.py
```

Verification status:

- Akai: built from akaiutil's documented structures; tested only on synthetic images so far.
- Ensoniq disks: layout from EnsoniqFS, confirmed by Gary Giebler's format article.
- Ensoniq instruments: Ensoniq's EPS External Command Specification (MKB2, 1989), checked
  against the 30 EPS factory instruments (all 41 wavesamples). EPS-16+ / ASR-10 instruments
  not yet checked against real files.
- Roland S-7xx: CD/hard-disk layout from samplerdisc (verified there on nine real CD-ROMs);
  rate code, loop mode and root key from the S-760 Emulator's firmware work. Floppies follow
  the emulator's map only.
- Akai: cross-checked against samplerdisc's notes from 44 real CD-ROMs (partition table, deleted
  volumes, loop clamping, timed loops, displaced-data check).
- Roland 12-bit: layout from rs12.h (Murakami, 1992) and s550util. Point addressing and sample
  signedness are checked per tone, not proven; 720 KB floppies only; no de-emphasis.

Programs (whole instruments across the keyboard), read by the plugin only:

- Akai S1000/S3000 programs: header and keygroup layout from akaiutil_file.h (keygroup count, key range,
  tune, four velocity zones each with sample name, velocity range and tune); akaiutil's own dump code walks
  keygroups the same way. Checked only on a synthetic program. Not read: filter, loudness, pan, envelopes,
  crossfades, playback-mode overrides. S900 programs are not read.
- Ensoniq instruments: layer 1 only, each wavesample over its own key range (words 132-133) with its root
  (word 80). On all 30 factory instruments these ranges equal layer 1's key map + 21, computed both ways
  (Python from the map, C++ from the wavesamples). Other layers and velocity are not mapped: their
  parameters are not in the sources used.
- Roland 12-bit patches: the tone-to-key map 1 from rs12.h. s550util declares it but never uses it, so
  the map's key numbering (index = MIDI note) is unverified. S-7xx performances/patches are not read.

Format sources (akaiutil, EnsoniqFS: GPL-2.0; epstool: no licence; samplerdisc: MIT; S-760 Emulator: BSD) were used as documentation
only. No code was copied from them.

## Plugin (`plugin/`)

JUCE 8.0.15 (fetched by CMake). VST3, CLAP (via clap-juce-extensions) and Standalone; AU on macOS.

- **Reads disks directly**: Akai S1000/S3000, Ensoniq EPS/ASR (.img/.ede/.bin/.efe), Roland S-7xx and
  Roland S-50/S-550/S-330/W-30. `Source/Disk/DiskImage.cpp` is a C++ port of `tools/*_reader.py`.
- **ENGINE page** (design/Main.dc.html): disk browser, loop view, machine (DAC) picker, drive /
  release / output, Pads or Keys mode, 16 pads. Drag a sample from the browser or library onto a
  pad, or drop a WAV on one. Drop disk images anywhere to mount them.
- **LIBRARY page** (design/Library.dc.html): search, family filter, crates, sample table, preview
  with audition, load to pad, load a whole folder onto pads 1-16. Programs are listed as [P] rows:
  LOAD PROGRAM -> KEYS (or double-click) plays the whole instrument in Keys mode, each zone at its own
  root and tune, split by key and velocity; CLEAR PROGRAM gives Keys mode back to the keys pad. A program
  plays through Out 1 with the global release; its zones have no per-pad controls. Up to 128 samples.
  Sessions reload it from the disk image; a moved image is found by LOCATE FOLDER.
- 16 pads on MIDI 36-51, 16 stereo outputs (Out 1 plus one per pad when the host enables it).
  Keys mode plays one pad across the keyboard, or a loaded program. Voice limit follows the selected machine.
- Per pad (PAD INFO panel, all automatable): tune +/-24 st, level, pan, output (Auto = the pad's own
  output when enabled, else Out 1), choke group 1-8 (pads in a group cut each other, 5 ms fade).
- Loops: forward, alternate (ping-pong: Ensoniq bidirectional, Roland "alt", WAV smpl type 1) and
  Ensoniq loop-until-release; Akai timed loops (repeat for their time, then play on); reverse samples
  (Ensoniq, Roland 12-bit) play backwards. Unidentified Roland S-7xx loop modes play as forward loops.
- Loop view: drag the loop's edges, or drag across a one-shot to loop it; LOOP button cycles the type.
- CHOP page (design/Chop.dc.html): slice the selected pad by transient (low/med/high sensitivity),
  beat grid (4/8/16) or by hand (drag, double-click to add, alt-click to remove); audition slices;
  send them to pads 1-N. Slices are ranges on the original, so sessions cut them again on load.
  Not built from the canvas: chord-change / note-onset slicing, stems, transient-tonal split, groove.
- Undo (button or Ctrl+Z) for loads, clears, chops, prints and loop edits, 16 steps.
- Per pad, PAD INFO panel, MIX / ENV / FILTER: envelope (linear attack, exponential decay to sustain,
  release; release 0 = the global knob), 12 dB/oct resonant low-pass (Q 0.71-10), velocity to cutoff
  (up to 4 octaves) and to level. Defaults reproduce the plain playback. The filter is generic, not a
  model of any machine's filter.
- PRINT page: plays a pad once through the selected machine (drive, rate, bits, interpolation, output
  filter), writes a 24-bit WAV (root and loop in its smpl chunk) to the print folder, loads it on the next
  empty pad. "+ PASS" prints the print (next generation). Measures 99 %-energy bandwidth before and after.
  Drag prints from HISTORY into the DAW. The print equals a live hit sample for sample (tested).
- OUTPUTS page: click a cell to route a pad (Auto or Out 1-16), click CHOKE to step its group.
- PREFS page (shared by every instance, saved in the user folder): crate folders whose disk images mount
  on open, print folder, machine for new instances.
- Disk images mount on a background thread; the DISK light blinks while one is read.
- Sessions remember pads loaded from a disk as "image path | sample id" and reload them from the image.
- Fonts: Chakra Petch and VT323, SIL Open Font License 1.1 (`Resources/fonts`).

Build (Windows, Visual Studio Build Tools 2022):

```
cmake -S plugin -B plugin/build -G "Visual Studio 17 2022" -A x64
cmake --build plugin/build --config Release
```

Tests:

```
plugin/build/Sector9Tests_artefacts/Release/Sector9Tests.exe          # engine: pitch, loops, release, routing, voices, state
python tools/make_fixtures.py out/fixtures                            # synthetic images of every format + manifest
plugin/build/Sector9DiskTests_artefacts/Release/Sector9DiskTests.exe out/fixtures   # C++ readers == Python readers
plugin/build/Sector9Tests_artefacts/Release/Sector9Tests.exe --snapshot out/fixtures out/shots   # PNGs of both pages
```

Fuzzing the disk readers (damaged images must be refused or read, never crash or hang):

```
cmake -S plugin -B plugin/build -DSECTOR9_ASAN=ON        # AddressSanitizer for Sector9Fuzz only
cmake --build plugin/build --config Release --target Sector9Fuzz
# needs clang_rt.asan_dynamic-x86_64.dll on PATH (MSVC bin/Hostx64/x64)
plugin/build/Sector9Fuzz_artefacts/Release/Sector9Fuzz.exe out/fixtures 20000 11   # cases, seed
```
A crash saves the input as out/fixtures/fuzz-crash.bin.

Not yet tried in a DAW. Canvas pages not built: DAC detail, preamp
("voiced by ear" on the canvas), the layers page's own editor (programs load and play, but zones cannot be
edited), stretch, and the mod page's matrix, LFO and step sequencer (its
envelope is the per-pad ENV). Also not built: MIDI learn.
