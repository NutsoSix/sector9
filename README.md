# SECTOR-9 Legacy Disk Sampler

[![CI](https://github.com/NutsoSix/sector9/actions/workflows/ci.yml/badge.svg)](https://github.com/NutsoSix/sector9/actions/workflows/ci.yml)

A sampler plugin that reads Akai, E-mu, Ensoniq, Kurzweil and Roland sampler disks and plays them
through models of the original converters.

![SECTOR-9's ENGINE page with four test disks mounted and pads loaded](docs/images/engine.png)

Drop a disk image (CD-ROM, hard disk or floppy image, or an HFE floppy capture) on the window: its
samples load onto 16 pads, and its programs, presets and performances play across the keyboard with
their key and velocity splits, layers and tuning (and, for E-mu and Kurzweil, their amp envelopes). Every
format detail below says whether it was measured, documented or not checked yet.

New in 0.4.0: the **REF SYS** page plays Out 1 on a reference hi-fi system in a listening room (Room, Stage,
Wall Bass, Mix; zero latency, off by default). See [docs/USER_GUIDE.md](docs/USER_GUIDE.md).

## Download and install

Windows 10 / 11, 64-bit: **[download the installer](https://github.com/NutsoSix/sector9/releases/download/v0.4.0/SECTOR-9-0.4.0-Windows-Setup.exe)**
(SECTOR-9 0.4.0, VST3 + CLAP + standalone; close your DAW first, then rescan plugins). It is not
code-signed: if SmartScreen warns, click *More info* > *Run anyway*. How to play disks and what every
control does: [docs/USER_GUIDE.md](docs/USER_GUIDE.md).

Or install by hand: get `SECTOR-9-<version>-win64*.zip` from the
[latest release](https://github.com/NutsoSix/sector9/releases/latest), then

- VST3: copy `VST3\SECTOR-9.vst3` to `C:\Program Files\Common Files\VST3\`
- CLAP: copy `CLAP\SECTOR-9.clap` to `C:\Program Files\Common Files\CLAP\`
- Standalone: run `Standalone\SECTOR-9.exe` from anywhere

and rescan plugins in your DAW (SECTOR-9 is an instrument, vendor Sector9). Nothing else is needed.
Building from source: see [Plugin](#plugin-plugin) below. The build files also name the macOS formats
(AU, VST3, CLAP), but no macOS build has been made or tested.

## Licence

Copyright (C) 2026 NutsoSix. SECTOR-9 is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License, version 3, as published by the Free Software
Foundation (`LICENSE`). It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the licence
for details. It is built with JUCE under JUCE's AGPLv3 option; what else it is built with, and under which
licences, is in THIRD-PARTY.txt in each package (written by `tools/package.ps1`) and in
`docs/LICENSING.md`, which records why this licence was chosen.

## Layout

| Folder | What is in it |
| --- | --- |
| `tools/` | Python disk readers and their tests (no dependencies, Python 3.9+) |
| `demo/` | Browser sound demo of the machine models (published as an artifact) |
| `design/` | Source of the 13-page interface design canvas |

## Disk readers

```
python tools/akai_reader.py ls disk.img                 # Akai S900/S950 floppy; S1000/S3000 floppy, hard disk, CD-ROM
python tools/akai_reader.py export disk.img out/        # every sample -> WAV with loops
python tools/ensoniq_reader.py ls disk.img              # Ensoniq EPS / EPS-16+ / ASR-10
python tools/ensoniq_reader.py extract disk.img out/    # every file -> .efe
python tools/ensoniq_reader.py wav disk.img out/        # instruments -> WAV with root key and loops
python tools/roland_reader.py ls disk.iso               # Roland S-750 / S-760 / S-770 / DJ-70
python tools/roland_reader.py wav disk.iso out/         # every sample -> WAV at its own rate
python tools/roland12_reader.py wav disk.out out/       # Roland S-50 / S-550 / S-330 / W-30 (12-bit)
python tools/emu_reader.py ls disc.iso                  # E-mu Emulator III / IIIx / ESI-32 / IV / E4 (EMU3 discs)
python tools/emu_reader.py wav disc.iso out/            # every sample -> WAV (stereo samples as stereo)
python tools/kurz_reader.py ls disc.iso                 # Kurzweil K2000 / K2500 / K2600 (FAT discs, floppies, .KRZ banks)
python tools/kurz_reader.py wav disc.iso out/           # every sample -> WAV (stereo samples as stereo)
python tools/stereo_join.py out/                        # L/R pairs -> out/.../stereo/ (run by akai and roland export)
python tools/test_akai_reader.py && python tools/test_ensoniq_reader.py && python tools/test_roland_reader.py && python tools/test_roland12_reader.py && python tools/test_emu_reader.py && python tools/test_kurz_reader.py
```

Verification status:

- Akai: built from akaiutil's documented structures. Real disk: Akai's S3000 "WORK STATION" factory
  floppy (a Gotek HFE capture on archive.org): all 62 samples decode identically in Python and C++ and
  look like audio (median neighbour correlation 0.97), 15 programs read.
- Ensoniq disks: layout from EnsoniqFS, confirmed by Gary Giebler's format article.
- Ensoniq instruments: Ensoniq's EPS External Command Specification (MKB2, 1989), checked
  against the 30 EPS factory instruments (all 41 wavesamples). ASR-10: the real OS 3.53 disk
  (archive.org, HFE capture plus a separately made sector image; our HFE decoder reproduces the image
  byte for byte) carries 9 instruments: all 45 samples decode identically in Python and C++.
  EPS-16 Plus: Ensoniq's 15 factory disks (archive.org, as .IMG and as Giebler .GKH: the .GKH
  container has no published description; its tags are read as those 15 files show them, and each one's
  disk is its .IMG byte for byte, so both read the same samples in Python and C++).
  245 of their 295 wavesamples decode identically in Python and C++. The other 50 store a sample period
  of 0 (35) or 1 (15), which is no rate (12 = 52.1 kHz is the family's highest); their audio is present
  and looks like audio, but where the EPS-16 Plus keeps their rate is not documented, so they are left
  out with a note ("no usable sample rate stored") rather than played at a wrong speed (period 1 read
  as 625 kHz before). This loses most of NYLON GUITAR and ROCK STEEL, and all of OB-8*, HIP ORCH HIT,
  DEMO OB and DIST DEMO. The rate formula itself holds on the EPS-16 Plus: its manual's lowest and
  highest rates, 11.2 and 44.6 kHz, are exactly periods 56 and 14, and these disks store 14 too; period
  20 (31,250 Hz) is an original-EPS rate, as most of this library was. (A pitch-against-root-key estimate
  had suggested 29.8 kHz for period 20; it is too coarse to stand against that, so nothing was changed.)
  Where the rate of the period 0 / 1 wavesamples is kept would be in Ensoniq's EPS16+ External Command
  Specification v1.30, which was not found in a public copy.
- Roland S-7xx: CD/hard-disk layout from samplerdisc (verified there on nine real CD-ROMs);
  rate code, loop mode and root key from the S-760 Emulator's firmware work. Floppies measured on 54
  real ones (Roland's S-770 library RSB-L701..L711 from the sgroup.ca archive; one more, L705_3, is a
  broken zip there, and L703_4 / L703_5 are the same disk twice). Rate code 16, which no source names, is on 221
  of their samples; read as 48 kHz because it is measured: the pitched percussion among them (kalimba,
  marimba, gamelan, vibes, xylophone, glockenspiel, tubular bells, on 4 sets) sounds on its patch keys
  within 6 cents at 48 kHz and 1.47 semitones flat at 44.1 kHz, the rate played before. As a control,
  samples with documented codes measure on their keys (medians within 0.07 semitones). The same set's
  strings sound 20-50 cents sharp at 48 kHz (as recorded, presumably: one library, every note alike). Real disc: Northstar "Drumscapes" (archive.org): all 1391 samples decode
  identically in Python and C++ and look like audio (median neighbour correlation 0.93; the low ones are
  hi-hats and cymbals).
- Akai: cross-checked against samplerdisc's notes from 44 real CD-ROMs (partition table, deleted
  volumes, loop clamping, timed loops, displaced-data check).
- Roland 12-bit: layout from rs12.h (Murakami, 1992) and s550util. Real disks: 7 factory sound disks
  (5 S-50, 2 S-550, from an archived Roland samplers group): all 92 tones use segment-relative points,
  decode identically in Python and C++, and look like audio (median neighbour correlation 0.98).
  34 more from the same group's archive (Roland L-5xx / SS / SC libraries, S-50 and S-330 disks): all
  their tones decode identically in Python and C++; 584 tones, median correlation 0.96 (the low ones are
  cymbals, shakers and noise; "S50 WIND TREES" is mark-tree chimes, median -0.03: most of their energy is near 9 kHz, which
  at 30 kHz sampling makes neighbouring samples move in opposite directions).
  720 KB floppies only; no de-emphasis.
- HFE floppy captures (Gotek / HxC): MFM decoder in tools/hfe_to_img.py and the plugin; every sector's
  CRC must check. Real captures: the Akai and ASR-10 disks above, no unreadable sectors.

Programs (whole instruments across the keyboard), read by the plugin only:

- Akai S1000/S3000 programs: header and keygroup layout from akaiutil_file.h (keygroup count, key range,
  tune, four velocity zones each with sample name, velocity range, tune, pan and playback mode). On the
  real WORK STATION floppy every zone names a sample on the disk, splits are contiguous, the drum kit sits
  on the General MIDI keys with playback mode "to end", SLAP BASS splits by velocity at 93, and every L/R
  pair is panned -50/+50. Not read: loudness and filter offsets (no source gives their scale), envelopes,
  crossfades.
- Akai S900 / S950 floppies (label OS version 0): ASCII names; 60-byte sample headers (rate, pitch in
  1/16 semitones, one-shot / loop / alternating, end point, loop length, reverse) and both data formats,
  packed 12-bit and compressed, from akaiutil; Akai's own S900 SysEx specification (archive.org) gives
  the same fields. The loop is taken to run back from the end point (akaiutil's convention; the spec does
  not say). Programs: key range, velocity switch (soft / loud sample), tune (1/16 semitone), loudness
  (0.375 dB steps), one-shot trigger, transpose off (every key at the root pitch), velocity crossfade
  (played as straight lines through its 50 % point: the curve is not documented). Not read: filter,
  envelopes, positional crossfade. S900 hard disks are not read.
  Real disks: 181 from the "Akai S-series floppy museum" (archive.org): Akai's SL500, SL5000 and ASL9000
  libraries as 800 KB images, plus 43 Gotek HFE captures of S900 and S950 disks (no unreadable
  sectors). Python and C++ read the same 1541 samples, all in the packed format, and they look like audio
  (median neighbour correlation 0.96). The C++ reader's 511 programs (2346 zones): every zone names a
  sample on its disk with valid key and velocity ranges; 89 % play their sample within an octave of its
  own pitch, and the rest are drum kits and deliberate re-uses (FL BASS plays its E, A and D samples again
  above the split). The Python reader now reads S900 programs too (akai_reader.parse_program900, from the
  field list): on all 512 programs on those disks, 2351 zones, it and C++ give the same keys, velocities,
  tune, loudness, transpose-off, one-shot and crossfade. Loudness reads as a signed step centred on 0 (1361
  zones at 0, from -32 to +50); a zone's level goes up to +18.75 dB (+50, the most an S900 asks for, which
  96 of the 3850 zones on all 268 disks do; 156 ask for more than +12 dB), so every one plays as loud as
  asked. The 0.375 dB step is from the documentation and
  is not checked against a real S900. 87 more disks from the same museum (Akai's PSL9000 library) add
  1003 samples, all packed, and Python and C++ agree on them too: 826 programs, 3850 zones in all. Not
  checked on real disks: the compressed data format (none of the 268 uses it).
- Ensoniq instruments, by their patch settings (EPS External Command Specification, MKB2, 7.1-7.2):
  patch 0 (no patch button held) is the program; patches 1-3, when they select other layers, are offered
  too, as "NAME [P1]" etc. A patch plays its layers that sound on key-down (word 21); each layer adds its
  velocity range (words 15-16) and its map, one wavesample per key A0-C8, as one zone per run of keys, at
  the wavesample's root, clipped to the instrument's key range and shifted by its transposition. The map
  decides the keys, not the wavesample's own range words: on the real ASR-10 "BLUES DRUMS" those overlap
  by a key where the map gives it to the neighbour. Python and C++ build the same zones for all 30 EPS
  factory instruments and the 9 on the ASR-10 OS disk. Every factory layer carries velocity 0-127, so
  velocity splits are checked only on a synthetic instrument. Key-up layers (word 22) sound when the key
  is let go, at its note-on velocity, to the end of the sample (their envelopes are not read); the factory
  TAK PIANO's patch 3 has one. Not played: glide, legato, pitch tables.
- Roland 12-bit patches. S-550/S-330/W-30: 16 x 256 bytes (rs12.h; the field order matches the S-550
  owner's manual's MIDI chart), two tone-to-key maps over C0-C9 (the manual's key range), so map index + 12
  = MIDI note: the factory "Rok Drums 1" kit then lands on the General MIDI drum keys. Key modes from the
  manual: Normal plays map 1, V-Sw plays map 2 from the threshold velocity, V-Mix layers both (its ratio,
  given only as a picture, is not applied). X-Fade sounds both, the 1st tone's level inverted: here
  1 - v/127 against v/127 (the tones' own level curves are not read). Unison plays map 1 on two voices at
  -3 dB each, one detuned by the patch's detune (1 cent per step: "50 is roughly half of a semi-tone");
  no factory patch uses it, so the byte's sign convention is unconfirmed. Octave shift (-2..2, signed:
  factory bass patches store 255 = -1) moves the patch's pitch. Patch level is not read. S-50: 8 x 512 bytes
  (s50dir.h), maps of 128 keys with index = MIDI note (factory splits span A0-C8 exactly). Keys outside an
  instrument's range carry tone 1 as filler on factory disks; they play it, as the table says.
- Roland S-7xx patches (CD-ROM / hard disk), measured on the real Drumscapes disc: 512-byte patch records
  from block 2732 (filling samplerdisc's parameter area exactly after the volume and performance records;
  453 of 598 names match their directory entries by position, the rest are renames), a u16 partial per key
  A0-C8 at +0x100 (1176 of 1178 partials it names share the patch's name prefix; drum patches land on the
  General MIDI keys), partials with four sample slots: index, pan (stereo pairs at -32 / +32, taken as
  full left / right), tune in semitones, velocity range.
  The partial layout was then confirmed against Roland's S-760 MIDI Implementation (v1.00, Nov. 1993),
  Table 4 / 4-1: its SysEx map sends each byte as two nibbles, so a SysEx offset / 2 is the byte on disk,
  and every field read before sits where the table puts it. Every value of the documented fields on the
  real CD (1139 partials) lies inside its documented range. Now also played, as documented: each slot's
  Pitch KF (n/8 octave per octave; Owner's Manual Advanced 3-24/25: 8 normal, 0 "the sample sounds at the
  pitch of the original key, no matter what key is played"; 3847 of the CD's 4315 zones are fixed pitch,
  which SECTOR-9 used to transpose), fine tune (cents), and pan 33-38 per hit: Rnd (random), Ky+ / Ky-
  (A0 at L32, C4 centre, C7 at R32; straight lines between those points are our reading of the diagram),
  Alt (hard left / right in turn). LFO+ / LFO- pan plays centred. Read but not played, because neither
  the MIDI Implementation nor the Owner's Manual gives their units (seconds, Hz, dB): sample and partial
  levels, velocity fade widths, the filter (mode, cutoff, resonance, envelope), the amplifier envelope
  (4 times, 3 levels) and the LFO. A patch that uses any of them says which in its note; on the Drumscapes
  CD that is 399 of 598 patches, every one of them for the amplifier envelope (some also for levels,
  fades or the filter).
  The manuals stay outside the repo.
  Python and C++ build the same zones (keys, velocities, key follow, pan mode, tune) for all 598 patches.
- Roland S-7xx performances (multitimbral setups), in the library under "Performances": directory at
  block 1292 (class 0x41, found between the volume directory at 1284 and the patch directory), 512-byte
  records from block 2220, count at 0x116. The first 256 bytes are Table 2 of the S-760 MIDI
  Implementation (name, part patch slot, MIDI channels two to a byte, part level with bit 7 = the part
  receives MIDI, key ranges, fade widths); at +0x100 a u16 per part gives the patch's number on the disk.
  That link was measured: on the Drumscapes CD all 1081 links name a valid patch, are empty exactly where
  Table 2's patch byte is -1, and name what the performance is built from ("CYM:F/S Cymbals" -> "CYM:F/S
  Cr1", "CYM:F/S Cr2", ...), while the byte (the patch's slot in the sampler's memory) differs in 1060.
  The rest of the record is 0xFF: the extended parameters (EQ, part output, part pan) are not on the disk.
  Each part that receives MIDI plays its patch's zones on its own MIDI channel, clipped to its key range;
  parts set not to receive are left out. Not played: part level (no documented curve) and part fades.
  In LIBRARY a selected performance lists its parts that play (patch, MIDI channel, key range) and the
  channels used; on the CD every performance's parts are within the documented ranges and cover every
  zone's channel.
  Python and C++ build the same zones, channels included, for all 171 performances on the CD. Edited and
  added zones keep their part's channel in a saved session (each is rebuilt from its disk zone); tested by
  reopening and playing.
- Roland S-7xx floppies (measured on those 54): the samples' records were where the emulator put them,
  but Roland's library spreads one volume over a set of two floppies. Header +0x100 is the disk's number
  in its set and +0x101 says it has others; every disk repeats all the records; a sample's first cluster
  is disk << 8 | cluster (146 clusters of 18 blocks from block 252 on a disk) and runs on into the next disk
  at cluster 0 (sound disk version 2.14 starts numbering at 5). On all 40 sets the clusters add up to the
  header's total, and audio crossing to the next disk joins without a jump. Mount either disk: the others
  are found next to it (same size and records); without them, the samples on them are left out and the
  disk's notes say which disk is missing. Mounting more than one disk of a set lists the set once. Patches (256-byte records, block 71) and performances (256 bytes,
  block 39) keep the MIDI Implementation's own byte layout: a byte per key at +0x20 names the partial,
  a byte per part at +0x10 names the patch, both by number on the disk; partials are as on CD. On the 54:
  all 167 patch and 661 partial names match their directories, every key map and all 982 sample slots name
  what exists (each sample's name starts as its partial's), and all 162 parts name a patch; "MLT:Rock MLT
  Set" puts six patches on channels 1-6 and its drum kit on 10. Its guitar patch "Rc E GT" checks the
  tune bytes: its E2, A2 and E3 samples (24 kHz, root C4) measure F1 +52, A#1 +64 and F2 +61 cents
  (spectral peaks of their harmonics), and with the patch's +18.50, +20.39 and +18.36 (semitones, then
  the fine byte as cents) key C4 sounds C3 +2, G3 +3 and C4 -2 cents: a power chord in tune within 3
  cents, an octave below the key as guitar is written. Without the fine byte all three are 36-48 cents
  flat, so the fine byte is cents. Python and C++ read the same zones for all
  of them. Not checked: low-density (720 KB) S-7xx floppies (none found; the reader assumes the same map).

- E-mu Emulator III / IIIx / ESI-32 (CD-ROM and hard-disk images whose block 0 starts "EMU3"):
  filesystem from emu3fs, banks, samples and presets from emu3bm (both by David García Goñi); crossfade /
  switch types, the velocity switch point and preset link chains from the ESI-32 Operation Manual
  (Preset Definition 5 and 6). Real discs: four of E-mu's own CD-ROMs from archive.org (EIIIx Sound Library
  Sampler, ESI-32 General MIDI Collection, Emulator Standards, Twenty Six Studio Drum Kits): 117 banks
  (72 "EMULATOR 3X", 45 "EMULATOR THREE"), 5,753 samples, 3,029 presets with something to play, all read
  the same by Python and C++. Measured on them:
  - Every preset's stored size is exactly what its note-zone and zone counts give (all 3,312).
  - Pitch: 481 of 497 pitched Emulator Three samples and 52 of 58 pitched General MIDI ones sound within
    half a semitone of the key their zones give (medians +0.01 and +0.02 semitone), so the audio, its
    rate (including one 50 kHz vibes sample, in tune within a cent) and the zones' keys read right.
  - Drum kits land on the General MIDI keys (kick 36, side stick 37, snare 38, toms 41 / 43, hi-hats 42
    / 44).
  - Which bytes hold what the manual describes is measured, not documented: a note zone's crossfade type
    is the low 3 bits of its first byte (type 2, velocity switch, is on every note zone of the presets
    named "XS", "XSwtch", "VS", "VelX", "X-Switch"; type 1 on the "Xfd" ones; type 4 on the "Wheel" /
    "OctXF" ones), the switch point is preset byte 50, the linked preset + 1 byte 49 (preset 72 stores
    72: read directly it would link itself).
  Played: both layers (primary, secondary), velocity switch (primary below the point, secondary from it;
  64 when a preset stores 0, as 33 do), velocity crossfade (primary fading out, secondary in, half way at
  64), linked presets down their chain, tune, pan, nontranspose, loop on / off, one side of a stereo
  sample, and each zone's amp (VCA) envelope: attack, hold, decay, sustain, release (zone bytes 4-8, as
  emu3bm reads them), in place of the keys pad's ENV controls. The byte positions fit the discs (pads and
  strings: median attack 0.14 s, full sustain; pianos: 14.7 s decay to nothing; drums: sustain 0), but the
  seconds come from emu3bm's 0-163.69 s table and the curve is the engine's (linear attack, exponential
  decay and release), neither checked against the hardware. The manual says either layer can be the
  "hard" one; that choice is not found, so the secondary is (the manual's description). Not played:
  levels, velocity-to-level amounts, filter and its envelope, LFO, aux envelope, positional and realtime
  (wheel / footswitch) crossfades, which sound both layers and say so. Not seen on
  a real disc: "EMU SI-32 v3" banks (read with the EIIIx layout, as emu3bm does).
- E-mu Emulator IV / E4 banks (FORM / E4B0, on the same EMU3 filesystem): container, preset, voice and zone
  layout from mpc2emu's E4B_FORMAT.md (GPL; measured there on an E4XT) and samplerdisc's emu3.md; the
  samples are Emulator III sample records. Real disc: E-mu's Producer Series Vol. 1, Studio Essentials
  (archive.org): 230 banks, 3,828 samples, 487 presets (all of them parse to their exact chunk size), 446
  with something to play, read the same by Python and C++. Measured on it:
  - Pitch: 1,879 of 1,946 pitched samples sound within half a semitone of the root key their zones give,
    after the voice's transpose and tune (median +0.004 semitone); most of the rest are pads and effects a
    fourth or fifth off, as made.
  - Rate: each sample also stores a pitch offset (1/64 semitone from 44.1 kHz, which mpc2emu found the
    E4XT plays by); on 3,822 of 3,828 it is the stored rate within 3 cents, so the rate is used.
  - Loop end: the stored loop end is the loop's last frame, as on the Emulator III (the frame after it
    equals the loop start on 74 % of 2,373 loops here and 85 % of 1,236 on the General MIDI disc; one
    frame later fits 9 % and 5 %). mpc2emu and ConvertWithMoss read one frame later; these discs do not.
  - Drum kits put one voice on each key (voice key windows 36-36, 37-37, ...), which the reader keeps.
  Played: every voice's zones inside the voice's key and velocity windows, root key, tune (transpose,
  cents, zone 1/64 semitones), pan and level (voice + zone dB: hardware-measured by mpc2emu), nontranspose,
  loops, stereo, and the amp envelope folded into attack (both attack stages), decay (to decay 2's level),
  sustain and release, with mpc2emu's hardware fits: rate r = 0.031 e^(0.0581 r) s, level byte b =
  96 (b / 127 - 1) dB (their E4XT measured 50 % at -46.5 dB). Voices at -96 dB (200 presets have them,
  e.g. the second and third layers of "C3 Grand") are silent until a MIDI controller cord brings them in:
  left out, and the program says so. Not played: velocity-to-level and other modulation cords, filter, LFOs,
  filter and aux envelopes, crossfade widths (on this disc: velocity fades on 6 zones and 11 voices,
  key fades on 93 voices).
  Three more Producer Series discs (Vol. 2 More Studio Essentials, Vol. 4 Jaeger, Vol. 6 Analogia 2; 228
  banks, 3,143 samples, 843 presets) read without a disc or bank note. Pitch, as above: 684 of 755 and 257
  of 353 pitched samples within half a semitone (the rest mostly tuned drums and toms); Analogia's are
  phrases and grooves, too few steady to count. Loop end as above on 784 of 954, 86 of 88 and 5 of 6
  loops. On Jaeger 124 presets play nothing: 122 are credits (the three "Rev A" / "Q Up Arts" / "E-mu
  Systems 96" presets at the end of most banks, and a Credits bank whose preset names spell them out),
  naming samples their bank does not hold; two kit presets name sample 0. All are left out.
- Kurzweil K2000 / K2500 / K2600 (FAT12 / FAT16 discs: CD-ROM, hard disk, floppy, the OEM name "KMSI",
  "KCDM..." or a DOS one, also as a raw 2352-byte CD .bin; banks .KRZ / .K25 / .K26 in any folder, or a
  bare bank): layout from mpc2emu's KRZ_FORMAT.md and RESOLUTION_NOTES (GPL; measured there on a K2000R)
  and samplerdisc's kurzweil.md / kurzweil-krz.md (MIT). Real discs, all from archive.org, read the same by
  Python and C++: Northstar ZDisk Vol. 1 (41 banks, 1,131 sample channels, 1,683 programs, all with
  something to play) and Vol. 2 (43 banks, 1,468 channels, 1,749 programs, 1,717 with something to play),
  Sweetwater's Arsenal (553 banks, 3,373 channels, 8,349 programs, 1,206 with something to play: most of
  the rest are built on the K2000's ROM sounds) and Best Service's GigaPack CD 1 (a raw .bin: 106 banks,
  3,858 channels, 958 programs, 957 with something to play). Measured on them:
  - Pitch: 591 of 685, 649 of 708, 1,000 of 1,144 and 1,539 of 1,813 pitched samples sound within half a
    semitone of their root (medians +0.01 to +0.03 semitone). Per zone, with the keymap's tuning, 90.6 %,
    95.2 %, 97.1 % and 97.7 % of the zone/sample pairs are within half a semitone of the key; the tuning
    lifts Arsenal's from 94.3 % and GigaPack's from 84.6 %.
  - The tuning's sign: on zones tuned 0.2-3 semitones, reading it as mpc2emu does (key sounds at the root
    plus the tuning) fits 86 % and 93 %, the opposite sign 21 % and 11 %.
  - Loop end: mixed, as mpc2emu found. The stored end is the loop's last frame on 290 of 451 and 451 of
    673 ZDisk loops and 1,430 of 1,777 GigaPack ones (one frame earlier on 84, 138 and 172); on Arsenal 74
    and 113 of 233. The reader takes the hardware's definition (inclusive) and keeps the loop inside the
    sample.
  Played: every layer's keymap inside the layer's key range and velocity marks, the keymap's velocity
  levels, the sample per key, its root, the keymap tuning (also the drum-map idiom, a tuning that cancels
  the key: those keys play fixed pitch), the sample's and the entry's volume adjust, stereo samples as
  pairs on stereo layers, loops. Entry i of a keymap is key i + 12 (hardware-confirmed by mpc2emu), so keys
  0-11 play nothing.
  Amp envelope: each layer's ENV segment (loop flag, then level / time for Att1-3, Dec1, Rel1-3), in place
  of the keys pad's ENV. Times on the K2000's time grid and levels through its measured level curve (both
  hardware-measured by mpc2emu: 50 % is -18.07 dB, not -6). The attack runs to the loudest of Att1-3 /
  Dec1 (its level scales the zone), the stages after it decay to the last one's level (the sustain), and
  the Rel stages' time to 0 is the release. The K2000's stages are straight lines in dB; the engine's
  decay is exponential, so its time is chosen to pass the hardware's halfway point (in dB) at the same
  moment (at the end of the decay it is within 1.4 dB of the hardware at 50 % sustain, about 5 dB at -44 dB).
  On Arsenal and ZDisk 2, 6,066 of 21,403 layers use the "Natural" envelope, the sample's own record,
  which is not decoded: they keep the keys pad's ENV. Not played: envelope loops (noted on
  the program), envelope keytracking / velocity tracking (ENVCTL: its scale is known, E24 factors, but not
  how a factor spreads over the velocities).
  Amp level and velocity: each layer's F4 AMP page (segment 0x53; hardware-measured by mpc2emu). Adjust
  (dB) is added to the zone's level. VelTrk is the zone's own velocity response in place of the keys
  pad's VEL LEVEL: the level falls VelTrk dB from velocity 127 to 1 in a straight line in dB (mpc2emu
  measured ten settings within 0.21 dB). On ZDisk 2, Arsenal and GigaPack every layer has the page; VelTrk
  is 20 dB on 5,563 of 22,690 layers, 35 on 2,938, 0 on 1,793.
  Pan: the same page's byte 14, high nibble, -7..+7, as mpc2emu reads it (its writer's pans checked on the
  K2000's OUTPUT page); on mono samples only, since on stereo ones the byte routes the two channels. The
  K2000's pan law is constant power (hard pan +3 dB on the live side, mpc2emu); the engine's is a balance
  law (centre full on both sides), so a hard-panned layer is about 3 dB quieter here than beside a centred one.
  F4 AMP KeyTrk is not played (no byte or scale documented).
  Velocity: the keymap's 8 levels and the layer's dynamic marks as 16 velocities each. The K2661
  Musician's Guide (Velocity Map Editor, p. 18-4) agrees at the two points it gives for the default
  Linear map: velocity 63 is the top of mp (mark 3, 48-63), 1-15 the quietest; mpc2emu saw a velocity-100
  note drop out on a layer starting at mark 6 (96 by this reading), unexplained.
  Not played: the K2000's ROM samples and keymaps (left out, and the program says so), the DSP algorithms
  (filters, shapers), LFOs, FUNs.

Format sources (akaiutil, EnsoniqFS: GPL-2.0; emu3fs, emu3bm, mpc2emu: GPL; epstool: no licence; samplerdisc:
MIT; S-760 Emulator: BSD) were used as documentation. One exception: the E-mu Emulator III's envelope time
table and pan steps come from emu3bm (David García Goñi, GPLv3), which the AGPLv3 allows combining with
(section 13); the pan steps are computed by a formula in the Python reader. No other code was copied.

## Plugin (`plugin/`)

JUCE 8.0.15 (fetched by CMake). VST3, CLAP (via clap-juce-extensions) and Standalone; AU on macOS.
The standalone offers ASIO drivers on Windows (`JUCE_ASIO=1`, with the ASIO SDK headers JUCE ships under
GPLv3, which combines with SECTOR-9's AGPLv3). Its
icon, `plugin/Resources/icon.png`, is drawn by `Sector9Tests --icon plugin/Resources/icon.png [sizes.png]`
from the theme (the orange 9 in Chakra Petch on the LCD), so it can be redrawn after a style change.
Every build is stamped with the version (`project(SECTOR9 VERSION ...)` in `plugin/CMakeLists.txt`, the one
place it is set: hosts' plugin info, file properties, PREFS > ABOUT, the footer) and the git commit it was
built from, written by `plugin/cmake/BuildInfo.cmake` at each build. "+" in the footer ("+ local changes"
in ABOUT) means the plugin's files differed from that commit. Quote the footer when reporting a problem.

- **Reads disks directly**: Akai S900/S950 floppies and S1000/S3000, Ensoniq EPS/ASR (.img/.ede/.gkh/.bin/.efe), Roland S-7xx and
  Roland S-50/S-550/S-330/W-30, E-mu Emulator III / IIIx / ESI-32 / IV discs, Kurzweil K2000 / K2500 / K2600 discs and banks, and HFE floppy captures of any of the floppy formats. `Source/Disk/DiskImage.cpp` is a C++ port of `tools/*_reader.py`.
- **ENGINE page** (design/Main.dc.html): disk browser, loop view, machine (DAC) picker, drive /
  release / output, Pads or Keys mode, 16 pads. Drag a sample from the browser or library onto a
  pad, or drop a WAV on one. Drop disk images anywhere to mount them.
- **LIBRARY page** (design/Library.dc.html): search (measured with the real Drumscapes CD and the
  fixtures mounted, about 2,700 entries: 2-3 ms per keystroke), family filter, crates, sample table, preview
  with audition (AUTO plays a sample as soon as it is selected, by click or arrow keys; a preference for
  every instance, off by default), load to pad, load a whole folder onto pads 1-16. Programs are listed as [P] rows:
  LOAD PROGRAM -> KEYS (or double-click) plays the whole instrument in Keys mode, each zone at its own
  root, tune and pan, split by key and velocity; CLEAR PROGRAM gives Keys mode back to the keys pad. A
  program plays through the keys pad's controls: tune, level, pan, output, ENV and FILTER (PAD INFO says
  so when the keys pad is selected). Up to 128 samples.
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
- MOD page, per pad: six matrix slots (source -> destination x amount -100..100 %), an LFO (sine,
  triangle, saw, square, sample-and-hold; 0.05-20 Hz or 1/2-1/16 of the host tempo, 120 bpm without
  one) and a 16-step sequencer (1/16 notes of the host tempo). The LFO is PER HIT (each hit starts its
  own cycle) or FREE RUNNING (one LFO for the pad that runs on between hits; synced, its phase comes from
  the host's song position, so it sits on the beat and repeats on every pass, S+H included). The steps
  restart with each hit, or ON BAR: step 1 on the host's bar line (16 steps = one 4/4 bar). When the host
  isn't playing, both run on an own clock that carries on from the host's last position.
  Sources: LFO, STEP SEQ, VELOCITY, MOD WHEEL (CC 1), RANDOM (one value per hit), ENVELOPE (the pad's
  ENV), MACRO 1-4. The four macros are host parameters ("Macro 1".."Macro 4", 0-100 %, shared by all
  pads): automatable in the DAW and MIDI-learnable (right-click the knob); read every 32 samples, not
  smoothed. Destinations: PITCH +/-12 st, CUTOFF +/-4 octaves (the pad filter stays on
  while modulated, so it never jumps), PAN, LEVEL +/-24 dB, SAMPLE START (read at the hit). Evaluated
  every 32 samples per voice; a loaded program follows the keys pad's matrix; the matrix itself is saved
  with the session (it is not automatable; the macros are the way in). Tested: LFO pitch swing and rate,
  step gating at 1/16 of 120 bpm, mod wheel closing the filter, velocity moving the start, a macro by
  parameter and by learned CC (24 dB), free vs per-hit LFO (two hits half a cycle apart), the synced free
  LFO on the host's beat, steps on the bar line, the session round trip; print still equals a live hit
  with the matrix empty. Not tested: in a real host (the song position comes from a test play head);
  bar lines in meters other than 4/4 (the steps restart at each bar line, so a 3/4 bar plays 12). Not built from the canvas: per-slice matrices on CHOP slices (slices go
  to pads, which have their own), a VIA (second source) column, a DADSR envelope, DAC CLOCK and DRIVE
  as destinations.
- STRETCH page: the selected pad to a new tempo. Its tempo comes from its length as 1, 2, 4 or 8 bars of
  4/4; the target is typed in steps, picked from presets or follows the host tempo. TIME-STRETCH keeps
  the pitch: WSOLA (40 ms Hann frames, each shifted up to 10 ms to continue the last), and with SPLIT
  TRANSIENT / TONAL (on) the sample is cut at its hits (the CHOP detector) and each piece stretched
  alone, so hits land on the new grid with their attacks whole. REPITCH plays it slower or faster, as
  tape. The result is written as a 24-bit WAV to the print folder and loaded onto the pad (one undo
  step; the session finds the WAV again); loop points scale. Ratio 25-400 % (the S-760's range; the
  page lists the S1000's and S950's). Tested: exact lengths, pitch kept to 0.5 %, level within 0.2 dB,
  hits every 250 ms land within 1 ms at 2x (WSOLA alone puts them 30 ms early), repitch an octave down,
  the pad round trip. Not built: realtime stretch, the canvas's CPU / latency readout.
- DAC page: each machine model's figures (bits, storage rate and its Nyquist, playback interpolation,
  output filter, voices) with what is confirmed, and a measured spectrum: a 1 kHz sine (44.1 kHz source)
  played 7 semitones up through a private engine on that model, Blackman-Harris FFT. Everything but the
  tone, against the tone: Clean 32F -86 dB, Akai S1000 -85, Roland S-760 -62, S-550 / EPS / ASR-10 about
  -55, Akai S950 -28 (12-bit sample-and-hold from 26 kHz). These are the models' numbers, not the
  hardware's. Clicking a model sets MACHINE (learnable). The canvas's per-model character knobs (jitter,
  noise, output stage) are not built: the engine has no such stages.
- PREAMP page: the input drive's clip shape (SOFT tanh as before, HARD, DIODE, TAPE, FOLD; the canvas's
  curves, voiced by ear, not measured from any sampler) and DRIVE, with the transfer curve and the
  harmonics a full-scale sine gains (DFT, THD), both computed from the function the samples go through.
  The preamp runs when a sample is rendered for the machine, before its converter; 0 dB bypasses it;
  DIODE is lopsided, so a 5 Hz DC blocker follows it. CLIP is a host parameter and MIDI-learnable.
  Tested: odd-only harmonics for the symmetric shapes, a 2nd for DIODE, a pad playing a flat-topped
  sine on HARD, no DC after DIODE.
- LAYERS page: the loaded program's zones on a key x velocity grid (zoomed to the program's keys; amber
  marks key-up layers). Drag a zone's edges to change its key or velocity range, its middle to move it;
  the side panel steps the selected zone's keys, velocities, root, tune (semitones and cents), pan,
  level and MIDI channel (ANY or 1-16), and AUDITION plays it (on its channel). When zones are on their
  own channels (a Roland performance), each is labelled CHn where it fits and a button steps the grid
  through ALL CHANNELS and each channel used; zones of other channels are outlined faintly and can't be
  dragged or picked with < >. PARTS: OWN CHANNEL / ANY CHANNEL (the "Part channels" parameter, saved)
  switches between each part answering only its channel and every part playing from any channel, so one
  keyboard plays a whole performance layered. Edits play at once (the keymap is rebuilt and swapped, as on load), are
  saved with the session and applied again when the program is reopened or relinked, and are never
  written to the disk; REVERT TO DISK restores the zones as read. + ZONE adds a copy of the selected
  zone, or a zone for any of the program's samples (as the disk maps it); DELETE removes one (a program
  keeps at least one). Every zone change is an undo step on the shared undo list (a drag is one step);
  loading another program drops the old program's zone steps. Saved edits name the disk zone whose
  sample each zone plays; edits that no longer fit the program (a missing zone) are dropped, and
  sessions saved before zones could be added still load. A zone can also play a sample from any mounted
  disk, of any make (an Ensoniq wavesample in an Akai kit): + ZONE > Sample from any disk opens LIBRARY,
  where + ZONE IN LAYERS adds the selected sample on its root key (one key, every velocity, any channel),
  to be dragged into place. A sample of the program itself is added as its disk zone. Such a zone is saved
  with its disk and sample; if the disk is missing on reopen the zone stays, silent and named MISSING,
  counts as missing, is saved again unchanged and comes back with LOCATE FOLDER. Loading another program
  drops them. RR GROUP (1-16, OFF by default; no disk format sets it) makes zones take turns: of the zones
  in one group that a hit would sound, only one plays, the next in zone order each hit, so three snares
  stacked on one key alternate. Velocity layers stay apart (a soft hit counts only the soft zones). A
  program loaded or edited starts each group at its first zone; LAYERS AUDITION plays whichever zone's turn
  it is. Grouped zones are marked RRn on the grid. VEL FADE (off, rises, falls with velocity) and FADE MID
  (the velocity where it is at half, 1-126, in steps of 4) set a zone's velocity crossfade, the same fade the
  engine plays for Roland X-Fade and Akai S900 crossfades (two straight lines through 50 % at the midpoint):
  a soft and a hard snare can blend instead of switching. PLAY MODE (as the sample, loop in release, loop until
  release, no loop, play to the end), KEY FOLLOW (pitch change per key in 12.5 % steps, -200 to 200 %; 0 is fixed
  pitch, as the Akai S900's transpose-off) and PAN MODE (as the PAN row, random per hit, by key low left or
  low right, alternate left / right) complete the zone: every setting the engine plays for a zone can now be
  edited and is saved. Zone slots: a program and its outside samples share
  128; a session naming more outside samples than fit loads none of them, and + ZONE IN LAYERS says when
  every slot is in use. An outside sample is freed once no zone and no undo step uses it (after the next
  zone change), so adding and undoing never fills the slots; loading another program frees them all.
- OUTPUTS page: click a cell to route a pad (Auto or Out 1-16), click CHOKE to step its group.
- PREFS page (shared by every instance, saved in the user folder): crate folders whose disk images mount
  on open, print folder, machine for new instances.
- MIDI learn: right-click a knob, MIDI LEARN, move a controller (CC 0-119; ESC cancels). The knob then
  reads "OUTPUT - CC7". Each CC is matched on its own channel; one CC per parameter and one parameter
  per CC; right-click > FORGET removes it. The per-pad knobs learn the selected pad's parameter (pad 3
  TUNE), so the keys pad's knobs can play a loaded program. A CC sets the value the engine reads within
  the block (no allocation), then the host is told, so automation records it; MACHINE and DRIVE wait for
  the message thread (about 30 ms), where their samples are re-rendered. The map is saved with the session.
  Right-click also learns the machine buttons (one CC picks the machine), PADS / KEYS, and the selected
  pad's OUT and CHOKE menus; their CC shows in the panel corner, under PLAY MODE or inside the menu.
  CONTROLLER MODE (in the same menu, saved with the map): ABSOLUTE; SOFT TAKEOVER (the CC is ignored
  until the controller reaches the current value or passes it between two messages, so nothing jumps
  after the screen or automation moved it; it lets go again whenever the value is moved elsewhere);
  RELATIVE ENCODER, 64 +/- n or two's complement (1..63 up, 127..65 down): each step moves 1/127 of the
  range, or one choice on MACHINE, PLAY MODE, OUT and CHOKE. Tested: crossing, catching, letting go,
  both encoder formats, several steps inside one audio block. 7-bit CCs only: no 14-bit pairs or NRPN.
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
plugin/build/Sector9Tests_artefacts/Release/Sector9Tests.exe out/fixtures sessions   # one area: audio tools programs mod
                                                                      # sessions interface (plugin/Tests/*Tests.cpp)
python tools/make_fixtures.py out/fixtures [EFE_DIR] [--real DIR]   # synthetic images + manifest; real disks are
                                                                      # only pointed at, never copied into the repo
plugin/build/Sector9DiskTests_artefacts/Release/Sector9DiskTests.exe --dump DISK   # what the plugin reads on any disk
plugin/build/Sector9DiskTests_artefacts/Release/Sector9DiskTests.exe out/fixtures   # C++ readers == Python readers
plugin/build/Sector9Tests_artefacts/Release/Sector9Tests.exe --snapshot out/fixtures out/shots   # PNGs of the pages
plugin/build/Sector9Tests_artefacts/Release/Sector9Tests.exe --write-session out/fixtures FILE   # a full test session
cd plugin && build/Sector9HostTest_artefacts/Release/Sector9HostTest.exe   # the built SECTOR-9.vst3 loaded as a DAW
                                                                      # does: sound at 44.1-192 kHz and blocks 16-4096,
                                                                      # state into a second copy, editor during playback,
                                                                      # automation, bypass, unloading (the DLL
                                                                      # unloads, also when a host keeps it loaded);
                                                                      # loads a copy, so a stuck run never blocks a build
```

What only a host shows (scanning, a real window, transport, automation, saving the project, several
instances) is checked by hand: `docs/HOST_CHECK.md`, with pluginval first. `tools/install.ps1` (from an
administrator PowerShell, DAW closed) builds the plugins and installs the VST3 and CLAP where hosts look,
and the standalone app in `%LOCALAPPDATA%\Programs\SECTOR-9` with a Start menu shortcut.

Engine robustness, in the engine tests:
- No heap allocation or free on the audio thread in any test render (counted by replacing `operator new`
  and `delete` in the test program; every render in the suite is watched, not only the busy-session test).
- CPU benchmark: KEYS mode with held notes stolen past the machine's polyphony, looped samples, resonant
  filter, all six MOD slots plus LFO and steps; 10 s at 48 kHz in 64-sample blocks. On the development
  machine (Release build): Clean 32F, 32 voices, 8% of real time on average, 99th-percentile block 20%;
  Roland S-760, 24 voices, 5% / 12%; Akai S950, 8 voices, 2% / 4%. Budget checked: 25% / 75%. These are
  one machine's figures, not a specification, and timing varies from run to run.
- A resonant release tail ends (voices back to 0) and leaves no subnormal samples, rendered on a thread
  whose floating-point mode keeps denormals, so processBlock has to switch them off itself.
- Interface driven by mouse (no window needed): on LAYERS a drag on a zone's middle moves it by whole keys and a
  drag on its right edge widens it, each as one undo step; DELETE, UNDO, LO KEY + and REVERT TO DISK are
  clicked. On MOD a step button, FREE RUNNING, ON BAR, a slot's source menu and the MACRO 1 knob are used,
  and the engine's state is checked after each. A control only counts if it is the topmost component at its
  centre, where a real click would land. The + ZONE menu is read as the button builds it and each kind of
  item is picked (only showing it on screen, which needs a real window, is skipped).
- Session versions: sessions are saved with `version="11"`; sessions with no number are version 1.
  Version 2 added the number; version 3 the four macro parameters and the FREE RUNNING / ON BAR fields in
  the MOD text (a version 2 MOD text reads as per hit); version 4 pad names (a pad from an older session
  keeps the name it gets on loading: a slice is named by its range); version 5 a zone's MIDI channel, as a
  ninth field of the zone text (an older zone text keeps each zone's channel from the disk); version 6
  the Part channels parameter (older sessions: own channel); version 7 the disks mounted by hand
  ("mounts"; disks from PREFS crate folders are not saved, the preferences bring them back). A saved disk not
  found on load is kept and saved again, and LOCATE FOLDER... mounts it like a missing pad's disk. PREFS crate
  folders mount when an instance's window first opens, also when the session already mounted its pads'
  disks (before, they were skipped then). Version 8: zones playing a sample from outside the program
  ("programsamples" lists each one's disk and sample, one per line; their rows in "programzones" start
  `x<n>|`). Version 9: a zone's round-robin group, as a tenth field of the zone text (older zones: none).
  Version 10: a zone's velocity fade and midpoint as the eleventh and twelfth fields (older zones: as their
  disk has them). Version 11: play mode, key follow, pan mode and fixed pitch as fields 13-16 (older zones: as
  their disk has them).
  `plugin/Tests/sessions/session_vN.xml` were saved by each earlier version (v1: commit 4335193; v2:
  1384d14; v3: fe67903; v4: 14836ab; v5: a074eae; v6: 4836845; v7: d497bb6; v8: 41b566b; v9: b36ae59; v10: 9ea5a32; fixture paths written
  as `$FIXTURES`) and each must load to exactly the state the same steps build now (names aside before v4,
  mounts before v7, outside zones before v8, round-robin groups before v9,
  velocity fades before v10, play mode / key follow / pan mode / fixed pitch before v11).
  A pad's name also survives its disk going missing: it is saved again while missing and comes back with
  RELINK. Parameters newer than a session are
  written in at their defaults, so an old session saved again matches a new one. A session from a newer
  version loads what this one knows and keeps the rest when saved again. Each later change to the saved
  state should add a `session_vN.xml` written with `--write-session` before the change.

Fuzzing the disk readers (damaged images must be refused or read, never crash or hang):

```
cmake -S plugin -B plugin/build -DSECTOR9_ASAN=ON        # AddressSanitizer for Sector9Fuzz only
cmake --build plugin/build --config Release --target Sector9Fuzz
# needs clang_rt.asan_dynamic-x86_64.dll on PATH (MSVC bin/Hostx64/x64)
plugin/build/Sector9Fuzz_artefacts/Release/Sector9Fuzz.exe out/fixtures 20000 11   # cases, seed
```
A crash saves the input as out/fixtures/fuzz-crash.bin; a slow case (over 2 s, 6 s for HFE) as
out/fixtures/fuzz-slow-CASE.bin. Replay one without mutating it: `Sector9Fuzz.exe --one INPUT NAME`, NAME
being the fixture it came from (its extension picks the reader).

Run in a DAW once by the user (no crashes; text too narrow, fixed since); pluginval and the
docs/HOST_CHECK.md steps are not reported yet. Every canvas page now has a working page; what each leaves
out of its canvas is listed with it above.
