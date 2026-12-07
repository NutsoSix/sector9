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
python tools/test_akai_reader.py && python tools/test_ensoniq_reader.py && python tools/test_roland_reader.py
```

Verification status:

- Akai: built from akaiutil's documented structures; tested only on synthetic images so far.
- Ensoniq disks: layout from EnsoniqFS, confirmed by Gary Giebler's format article.
- Ensoniq instruments: Ensoniq's EPS External Command Specification (MKB2, 1989), checked
  against the 30 EPS factory instruments (all 41 wavesamples). EPS-16+ / ASR-10 instruments
  not yet checked against real files.
- Roland S-7xx: CD/hard-disk layout from samplerdisc (verified there on nine real CD-ROMs);
  rate code, loop mode and root key from the S-760 Emulator's firmware work. Floppies follow
  the emulator's map only. S-50 / S-550 (12-bit) not supported yet.

Format sources (akaiutil, EnsoniqFS: GPL-2.0; epstool: no licence; samplerdisc: MIT; S-760 Emulator: BSD) were used as documentation
only. No code was copied from them.
