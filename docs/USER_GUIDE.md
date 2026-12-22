# SECTOR-9 0.4.0 - User Guide

SECTOR-9 is a sampler instrument (VST3, CLAP and a standalone app) that reads the disks of classic
hardware samplers - Akai, E-mu, Ensoniq, Kurzweil and Roland - and plays them through models of the
original converters. Drop a disk image on the window: its samples land on 16 pads, and its programs
play across the keyboard with their key and velocity splits, layers and tuning.

-----------------------------------------------------------------------------------------------------
## 1. Install

Run `SECTOR-9-0.4.0-Windows-Setup.exe` (Windows 10 / 11, 64-bit). Close your DAW first.

- VST3 -> `C:\Program Files\Common Files\VST3\SECTOR-9.vst3`
- CLAP -> `C:\Program Files\Common Files\CLAP\SECTOR-9.clap`
- Standalone app (with ASIO) -> the folder you pick, with a Start menu shortcut

Then rescan plugins in your DAW. SECTOR-9 is an **instrument**, vendor **Sector9**: put it on a MIDI /
instrument track. In the standalone, pick your audio interface in Options > Audio/MIDI Settings
(ASIO drivers are listed there).

-----------------------------------------------------------------------------------------------------
## 2. Supported files

| Sampler family | Machines | Files |
| --- | --- | --- |
| Akai | S900 / S950 floppies, S1000 / S3000 floppies, hard disks, CD-ROMs | `.img` `.iso` `.hfe` |
| E-mu | Emulator III / IIIx / ESI-32, Emulator IV / E4 | `.iso` `.bin` |
| Ensoniq | EPS, EPS-16+, ASR-10 | `.img` `.ede` `.eda` `.gkh` `.bin` `.efe` `.hfe` |
| Kurzweil | K2000 / K2500 / K2600 discs, floppies and banks | `.iso` `.bin` `.img` `.krz` |
| Roland | S-750 / S-760 / S-770 / DJ-70 (CD and floppy) | `.iso` `.bin` `.img` `.out` |
| Roland 12-bit | S-50 / S-550 / S-330 / W-30 | `.out` `.s50` `.s55` `.s33` `.w30` `.img` `.hfe` |
| Your own audio | any WAV (root and loop read from its smpl chunk) | `.wav` |

- `.hfe` is a floppy captured with a Gotek / HxC / Greaseweazle; any of the floppy formats above works.
- A disk SECTOR-9 can't read is refused with a message; it never crashes the host.
- Roland S-7xx floppy sets (2 disks): mount both disks; the set is listed once.

-----------------------------------------------------------------------------------------------------
## 3. Play a disk in 30 seconds

1. **Load:** drag a disk image onto the SECTOR-9 window (or click **MOUNT**). The DISK light blinks
   while it is read.
2. **Pads:** in the DISK - SECTOR BROWSER, drag a sample onto one of the 16 pads (or select it and
   click **-> PAD**). **LOAD FOLDER -> 16 PADS** fills all pads from one folder.
3. **Play pads:** MIDI notes **36-51** play pads 1-16. Click **AUDITION PAD** to hear one.
4. **Play an instrument:** open **LIBRARY**, pick a program ([P] rows), click **LOAD PROGRAM -> KEYS**
   (or double-click it). The whole instrument now plays across your keyboard in KEYS mode, with its
   original splits, velocity layers, tuning and pan.
5. **Pick the machine:** on the ENGINE page choose a converter model - Clean 32F, Akai S950, Roland
   S-550, Ensoniq EPS, Ensoniq ASR-10, Akai S1000 or Roland S-760. It changes bit depth, sample rate,
   interpolation, output filter and voice count.

Save your DAW project as usual: SECTOR-9 remembers which disk and sample each pad came from and
reloads them. If you moved the disk images, click **LOCATE FOLDER...**.

-----------------------------------------------------------------------------------------------------
## 4. Controls

### ENGINE page (main)
| Control | What it does |
| --- | --- |
| MACHINE buttons | Converter model (see above). |
| PADS / KEYS | PADS: notes 36-51 play the 16 pads. KEYS: one pad (or a loaded program) plays across the keyboard. |
| KEYS PAD | Which pad KEYS mode plays. With a program loaded, this pad's controls shape the whole program. |
| INPUT DRIVE | Drive into the machine's input stage (+dB). |
| RELEASE | Global release time. |
| OUTPUT | Master output level. |
| LOOP VIEW | Drag the loop edges, or drag across a one-shot to loop it. **LOOP** cycles the loop type (forward, alternate, loop+release, timed). |
| UNDO / Ctrl+Z | Undoes loads, clears, chops, prints and loop edits (16 steps). |

### PAD INFO panel (the selected pad)
- **MIX:** TUNE (+/-24 semitones), LEVEL, PAN, RELEASE.
- **ENV:** ATTACK, DECAY, SUSTAIN, RELEASE (GLOBAL = use the ENGINE release knob).
- **FILTER:** CUTOFF, RESO, VEL>CUT (velocity opens the filter), VEL>LEVEL.
- **OUT:** Auto or Out 1-16 (enable SECTOR-9's extra outputs in your DAW for multi-out).
- **CHOKE 1-8:** pads in one group cut each other off (open / closed hi-hat).
- **CLEAR PAD**, **CLEAR ALL PADS**.

### Other pages (tabs at the top)
| Page | Use it to |
| --- | --- |
| LIBRARY | Search every mounted disk, filter by family, audition (AUTO plays on select), load samples or whole programs. |
| CHOP | Slice a pad by transient, beat grid (4/8/16) or by hand, then send slices to pads 1-N. |
| LAYERS | Edit a loaded program's zones: drag key / velocity ranges, set root, tune, pan, level, MIDI channel, round-robin group, velocity crossfade, play mode, key follow. REVERT TO DISK restores the original. |
| STRETCH | Change a pad's tempo: time-stretch (keeps pitch) or repitch (like tape). |
| MOD | Per pad: 6 mod slots (LFO, step sequencer, velocity, mod wheel, random, envelope, Macro 1-4 -> pitch, cutoff, pan, level, sample start), a tempo-synced LFO and a 16-step sequencer. |
| PRINT | Render a pad through the machine model to a 24-bit WAV and load it on the next empty pad. + PASS prints the print again. Drag prints from HISTORY into your DAW. |
| DAC | Each machine model's figures and a measured spectrum. |
| PREAMP | Input clip shape: SOFT, HARD, DIODE, TAPE, FOLD. |
| OUTPUTS | Route each pad to Auto / Out 1-16 and set choke groups in one grid. |
| REF SYS | Play Out 1 on a reference hi-fi system in a listening room (see below). |
| PREFS | Crate folders (disk images that mount on open), print folder, default machine, ABOUT. |

### REF SYS page (0.4.0)
![The REF SYS page, on, with WALL BASS at +5 dB](images/refsys.png)

Plays everything on **Out 1** on an ultra-high-end hi-fi rig in a listening room: full-range towers near
the front wall, ultra-linear amps, no compression and no added distortion. It is a house model, not any one
product, and the same one as Aether NAM's Cab stage and SECTOR 3060's REF SYS.

- **ON / OFF**: off by default, so older sessions sound as they did.
- **ROOM**: early reflections from the side and back walls (7 to 27 ms), for depth.
- **STAGE**: width with a locked centre (Side x0.85 to x1.35); the bass stays narrow.
- **WALL BASS**: boundary bass from the front wall, 0 to +5 dB at 90 Hz.
- **MIX**: the dry Out 1 back in.

The graph shows the towers' response with the current WALL BASS. Pads routed to their own outputs (Out 2-16)
stay dry. Zero latency. All five controls are host parameters and can be MIDI-learned.

### MIDI learn
Right-click any knob (or the machine buttons, PADS/KEYS, OUT, CHOKE) > **MIDI LEARN**, then move a
controller. Right-click > **FORGET** removes it. **CONTROLLER MODE**: Absolute, Soft takeover (no
jumps), or Relative encoder. Macro 1-4 and every pad knob can also be automated from the DAW.

-----------------------------------------------------------------------------------------------------
## 5. Tips and problems

- **No sound?** Check PADS vs KEYS mode, that the pad has a sample, and that your MIDI notes are 36-51
  in PADS mode.
- **Disk not found after reopening a project:** click LOCATE FOLDER... and point at the folder.
- **Crates:** put your disk images in a folder and add it on PREFS: they mount every time.
- **Reporting a problem:** quote the footer at the bottom of the window (version and commit).
- Format details that were only read from documents, not measured on hardware, are listed in the
  README. Some features of the original machines (for example Roland S-7xx envelopes, per-zone
  filters) are not played yet.

SECTOR-9 is free software, GNU AGPLv3 (see LICENSE). Copyright (C) 2026 NutsoSix.
https://github.com/NutsoSix/sector9
