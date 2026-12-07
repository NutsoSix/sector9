#!/usr/bin/env python3
"""SECTOR-9 Roland reader: list and export S-750 / S-760 / S-770 / DJ-70 disk images.

Read-only.
  python roland_reader.py ls      IMAGE           list volumes, counts and samples
  python roland_reader.py wav     IMAGE OUTDIR    every sample -> WAV with root key and loops

Sources, used as documentation only (no code copied):
  * samplerdisc docs/formats/roland-s7xx.md (MIT): CD-ROM / hard-disk block map, FAT, 48-byte
    sample record, 24.8 fixed-point addresses. Verified there on nine real CD-ROMs.
  * S-760 Emulator (BSD) firmware notes: +24 loop mode, +2C sample-rate code, +2D root key,
    rate codes measured on the stock OS to within 0.05%; floppy block map.
Floppy images follow the emulator's map only and have not been checked against real floppies.
The S-50 / S-550 / S-330 / W-30 12-bit format is different and is not read here.
"""
import argparse, os, struct, sys
from dataclasses import dataclass
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stereo_join

MAGIC = b'S770 MR25A'
BLOCK = 512
CLUSTER = 9216                                     # 18 blocks
RATES = {0: 48000, 1: 44100, 2: 24000, 3: 22050, 4: 30000, 5: 15000, 6: 32000, 7: 16000}
LOOP_MODES = {0: 'forward loop', 2: 'one-shot'}   # 1, 3-6 exist but are not yet named
HD = dict(fat=1028, sdir=1644, sparm=4780, data=5548)


def u16(b, o): return struct.unpack_from('<H', b, o)[0]
def u32(b, o): return struct.unpack_from('<I', b, o)[0]


@dataclass
class Sample:
    index: int
    name: str
    start: int
    loop_start: int
    loop_end: int
    rel_start: int
    rel_end: int
    loop_mode: int
    rate_code: int
    root: int
    first_cluster: int
    clusters: int
    @property
    def rate(self): return RATES.get(self.rate_code)
    @property
    def end(self):                                  # no length field: the furthest address referenced
        return max(self.loop_end, self.rel_start, self.rel_end) + 1


class RolandImage:
    def __init__(self, path):
        with open(path, 'rb') as f:
            raw = f.read()
        if raw[:12] == b'\x00' + b'\xff' * 10 + b'\x00' and len(raw) % 2352 == 0:
            raw = b''.join(raw[s * 2352 + 16:s * 2352 + 2064] for s in range(len(raw) // 2352))
        self.d = raw
        if raw[4:14] != MAGIC:
            raise ValueError('no "S770 MR25A" signature at byte 4: not an S-7xx disk '
                             '(S-50/S-550 disks use a different, 12-bit format)')
        tag = raw[15]
        if tag == ord('P'):
            raise ValueError('this is an S-7xx system (OS) disk, not a sound disk')
        if tag in (ord('2'), ord('3')):
            self.kind = 'floppy, %s density (layout not yet checked on real floppies)' % ('high' if tag == ord('2') else 'low')
            self.floppy = True
            c = [u16(raw, 0x106 + 2 * i) for i in range(5)]
            self.label = raw[9 * BLOCK:9 * BLOCK + 16].decode('ascii', 'replace').rstrip() if c[0] else ''
        elif tag == 0:
            self.kind = 'CD-ROM / hard disk'
            self.floppy = False
            c = [u16(raw, 0x114 + 2 * i) for i in range(5)]
            self.label = raw[0x100:0x110].decode('ascii', 'replace').rstrip()
            self.fs_blocks = u32(raw, 0x110)
        else:
            raise ValueError('unknown S-7xx media tag 0x%02X' % tag)
        self.counts = dict(zip(('volumes', 'performances', 'patches', 'partials', 'samples'), c))
        self.samples = [self._sample(i) for i in range(self.counts['samples'])]

    def _sample(self, i):
        d = self.d
        if self.floppy:
            o = (199 + i // 10) * BLOCK + (i % 10) * 48
            name = d[o:o + 16]
            first, count = u16(d, o + 0x28), u16(d, o + 0x2A)
        else:
            de = HD['sdir'] * BLOCK + i * 32
            if d[de + 16] != 0x44:
                raise ValueError(f'sample directory entry {i} has class 0x{d[de + 16]:02X}, expected 0x44')
            name = d[de:de + 16]                      # the directory name is authoritative
            first, count = u16(d, de + 28), u16(d, de + 30)
            o = HD['sparm'] * BLOCK + i * 48
        a = [u32(d, o + 0x10 + 4 * k) >> 8 for k in range(5)]   # 24.8 fixed point
        nm = name.decode('latin-1').replace('\x7f', '~').rstrip()
        return Sample(i, nm, *a, d[o + 0x24], d[o + 0x2C], d[o + 0x2D], first, count)

    def clusters_of(self, s: Sample):
        if self.floppy:
            return [(252 + (s.first_cluster + k) * 18) * BLOCK for k in range(s.clusters)]
        top = (self.fs_blocks - HD['data']) // 18 + 2
        out, c, seen = [], s.first_cluster, set()
        while len(out) < s.clusters:
            if c < 2 or c >= 0xFFF6 or c >= top or c in seen:
                raise ValueError(f'{s.name}: broken cluster chain at {c}')
            seen.add(c)
            out.append(HD['data'] * BLOCK + (c - 2) * CLUSTER)
            c = u16(self.d, HD['fat'] * BLOCK + 2 * c)
        return out

    def pcm(self, s: Sample):
        data = b''.join(self.d[a:a + CLUSTER] for a in self.clusters_of(s))
        frames = min(s.end, len(data) // 2)             # clamp: some entries declare more than they own
        return data[:2 * frames], frames < s.end


def write_wav(path, s: Sample, pcm, rate):
    frames = len(pcm) // 2
    loops = []
    if s.loop_mode != 2 and 0 <= s.loop_start < s.loop_end < frames:
        loops.append((s.loop_start, s.loop_end))
    smpl = struct.pack('<9I', 0, 0, round(1e9 / rate), s.root, 0, 0, 0, len(loops), 0)
    for i, (a, b) in enumerate(loops): smpl += struct.pack('<6I', i, 0, a, b, 0, 0)
    body = (b'WAVE' + b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 1, rate, rate * 2, 2, 16)
            + b'data' + struct.pack('<I', len(pcm)) + pcm + b'smpl' + struct.pack('<I', len(smpl)) + smpl)
    with open(path, 'wb') as f: f.write(b'RIFF' + struct.pack('<I', len(body)) + body)


NOTES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B']
def note(n): return f'{NOTES[n % 12]}{n // 12 - 1}'
def safe(n): return ''.join(c if c.isalnum() or c in ' -_.#+~' else '_' for c in n).strip() or '_'


def cmd_ls(img):
    print(f'{img.kind}\nlabel "{img.label}"  ' + '  '.join(f'{v} {k}' for k, v in img.counts.items()))
    for s in img.samples:
        rate = f'{s.rate / 1000:g} kHz' if s.rate else f'rate code {s.rate_code}?'
        print(f'  {s.index:4d}  {s.name:<17} {rate:>10}  root {note(s.root):<4} '
              f'{LOOP_MODES.get(s.loop_mode, "loop mode %d" % s.loop_mode):<14} {s.end:>9,} frames')


def cmd_wav(img, outdir):
    os.makedirs(outdir, exist_ok=True); n = 0
    for s in img.samples:
        try:
            pcm, clamped = img.pcm(s)
        except ValueError as e:
            print('skip', e); continue
        rate = s.rate
        if not rate:
            rate = 44100
            print(f'  note: {s.name}: unknown rate code {s.rate_code}, written at 44.1 kHz')
        if clamped: print(f'  note: {s.name}: declares more audio than its clusters hold; clamped')
        fn = f'{s.index:04d} {safe(s.name)}.wav'
        write_wav(os.path.join(outdir, fn), s, pcm, rate); n += 1
    print(f'{n} sample(s) exported to {outdir}')
    if n: stereo_join.join_folder(outdir)          # 0x7F L / R pairs, mono files kept


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('ls'); a.add_argument('image')
    a = sp.add_parser('wav'); a.add_argument('image'); a.add_argument('outdir')
    args = ap.parse_args(argv)
    try:
        img = RolandImage(args.image)
        cmd_ls(img) if args.cmd == 'ls' else cmd_wav(img, args.outdir)
    except (ValueError, OSError) as e:
        sys.exit(f'error: {e}')


if __name__ == '__main__':
    main()
