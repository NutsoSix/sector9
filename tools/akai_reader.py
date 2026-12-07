#!/usr/bin/env python3
"""SECTOR-9 Akai disk reader: list and export S1000/S3000 floppy, hard disk and CD-ROM images.

Read-only. Layout follows the structures documented in akaiutil (K. M. Indlekofer, GPL-2.0),
used here as format documentation only; this file shares no code with it.

  python akai_reader.py ls      IMAGE                 list partitions, volumes and files
  python akai_reader.py info    IMAGE PATH            show a sample or program header
  python akai_reader.py export  IMAGE OUTDIR [--vol V] export every sample as WAV with loops
PATH is PARTITION/VOLUME/FILE, e.g. A/STRINGS/VIOLIN-C4.S
"""
import argparse, os, struct, sys
from dataclasses import dataclass, field

FL_BLOCK, HD_BLOCK = 0x400, 0x2000
FLL_BLOCKS, FLH_BLOCKS = 0x320, 0x640
FAT_FREE, FAT_SYS, FAT_END_S3000_DIR, FAT_FILE_END = 0x0000, 0x4000, 0x8000, 0xC000
PART_HEAD_BLOCKS, PART_MAX_BLOCKS, PART_MAX = 3, 0x1E00, 18
ROOT_VOLS = 100
DIR_ENTRY = 24
OFF_PART_VOLS = 2 + 98 * 2 + 4            # after size, magic, checksum
OFF_PART_FAT = OFF_PART_VOLS + ROOT_VOLS * 16

FILE_TYPES = {ord('s'): ('S', 'S1000 sample'), ord('p'): ('P', 'S1000 program'),
              ord('s') | 0x80: ('S3', 'S3000 sample'), ord('p') | 0x80: ('P3', 'S3000 program'),
              ord('h') | 0x80: ('H3', 'CD3000 sample params'), ord('S'): ('S9', 'S900 sample'),
              ord('P'): ('P9', 'S900 program')}
VOL_TYPES = {1: 'S1000', 3: 'S3000', 7: 'CD3000'}


def akai_name(raw: bytes) -> str:
    out = []
    for c in raw:
        if c <= 9: out.append(chr(48 + c))
        elif c == 10: out.append(' ')
        elif 11 <= c <= 36: out.append(chr(65 + c - 11))
        else: out.append({37: '#', 38: '+', 39: '-', 40: '.'}.get(c, '.'))
    return ''.join(out).rstrip()


def u16(b, o): return b[o] | b[o + 1] << 8
def u24(b, o): return b[o] | b[o + 1] << 8 | b[o + 2] << 16
def u32(b, o): return struct.unpack_from('<I', b, o)[0]


@dataclass
class AkaiFile:
    name: str
    type: int
    size: int
    start: int
    osver: int
    @property
    def ext(self): return FILE_TYPES.get(self.type, ('%02X' % self.type, 'unknown'))[0]
    @property
    def kind(self): return FILE_TYPES.get(self.type, ('', 'unknown type 0x%02X' % self.type))[1]
    @property
    def fullname(self): return f'{self.name}.{self.ext}'


@dataclass
class Volume:
    name: str
    type: str
    files: list = field(default_factory=list)


@dataclass
class Partition:
    letter: str
    start: int                  # first block on disk
    block: int                  # block size in bytes
    fat: list
    volumes: list = field(default_factory=list)
    note: str = ''


class AkaiImage:
    def __init__(self, path):
        with open(path, 'rb') as f:
            self.data = f.read()
        self.partitions = []
        self.kind = ''
        if len(self.data) in (FLL_BLOCKS * FL_BLOCK, FLH_BLOCKS * FL_BLOCK):
            self._floppy()
        else:
            self._harddisk()

    # ---------- floppy ----------
    def _floppy(self):
        d, nblk = self.data, len(self.data) // FL_BLOCK
        self.kind = 'floppy, %s density' % ('high' if nblk == FLH_BLOCKS else 'low')
        fat = [u16(d, 0x600 + 2 * i) for i in range(nblk)]
        lbl = 0x600 + 2 * nblk
        vname = akai_name(d[lbl:lbl + 12]) or 'VOLUME 001'
        osver = u16(d, lbl + 14)
        if d[16] == 0xFF:            # first entry's type 0xFF flags an S3000 floppy
            dstart = 5 if nblk == FLH_BLOCKS else 4
            entries, vtype = d[dstart * FL_BLOCK:(dstart + 12) * FL_BLOCK], 'S3000'
            count = 510
        else:
            entries, vtype, count = d, ('S900' if osver == 0 else 'S1000'), 64
        p = Partition('A', 0, FL_BLOCK, fat)
        p.volumes.append(Volume(vname, vtype, self._entries(entries, count)))
        self.partitions.append(p)

    # ---------- hard disk / CD-ROM ----------
    def _harddisk(self):
        d, total = self.data, len(self.data) // HD_BLOCK
        self.kind = 'hard disk / CD-ROM, %d blocks of 8 KB' % total
        start = 0
        for pi in range(PART_MAX):
            if start + PART_HEAD_BLOCKS > total: break
            off = start * HD_BLOCK
            head = d[off:off + PART_HEAD_BLOCKS * HD_BLOCK]
            if not all(u16(head, 2 + 2 * i) == (i * 3333) & 0xFFFF for i in range(98)):
                if pi == 0:
                    raise ValueError('no S1000/S3000 partition header at block 0 '
                                     '(S900 hard disks and Ensoniq/Roland images are not handled here)')
                break
            size = u16(head, 0)
            if size == 0: break
            note = ''
            if start + size > total:
                note, size = 'truncated image', total - start
            fat = [u16(head, OFF_PART_FAT + 2 * i) for i in range(min(size, PART_MAX_BLOCKS))]
            p = Partition(chr(65 + pi), start, HD_BLOCK, fat, note=note)
            for vi in range(ROOT_VOLS):
                e = OFF_PART_VOLS + 16 * vi
                vt = head[e + 12]
                if vt == 0: continue
                dblk = u16(head, e + 14)
                if not (PART_HEAD_BLOCKS <= dblk < size): continue
                vname = akai_name(head[e:e + 12])
                if vt in (3, 7) and fat[dblk] not in (FAT_FREE, FAT_SYS, FAT_END_S3000_DIR, FAT_FILE_END) \
                        and fat[dblk] < size:
                    raw = self._blk(p, dblk) + self._blk(p, fat[dblk]); count = 510
                else:
                    raw, count = self._blk(p, dblk), 126
                p.volumes.append(Volume(vname, VOL_TYPES.get(vt, 'type %d' % vt), self._entries(raw, count)))
            self.partitions.append(p)
            start += size

    def _blk(self, p, n):
        o = (p.start + n) * p.block
        return self.data[o:o + p.block]

    def _entries(self, raw, count):
        out = []
        for i in range(count):
            e = raw[i * DIR_ENTRY:(i + 1) * DIR_ENTRY]
            if len(e) < DIR_ENTRY or e[16] in (0x00, 0xFF): continue
            out.append(AkaiFile(akai_name(e[:12]), e[16], u24(e, 17), u16(e, 20), u16(e, 22)))
        return out

    def read_file(self, p, f):
        """Follow the FAT chain from the file's start block."""
        out, blk, seen = bytearray(), f.start, set()
        while len(out) < f.size:
            if blk >= len(p.fat) or blk in seen:
                raise ValueError(f'broken block chain in {f.fullname} at block {blk}')
            seen.add(blk)
            out += self._blk(p, blk)
            nxt = p.fat[blk]
            if nxt in (FAT_FILE_END, FAT_FREE, FAT_SYS): break
            blk = nxt
        if len(out) < f.size:
            raise ValueError(f'{f.fullname}: chain ends after {len(out)} of {f.size} bytes')
        return bytes(out[:f.size])

    def find(self, path):
        parts = path.strip('/').split('/')
        if len(parts) != 3: raise ValueError('PATH is PARTITION/VOLUME/FILE')
        for p in self.partitions:
            if p.letter != parts[0].upper(): continue
            for v in p.volumes:
                if v.name != parts[1].upper(): continue
                for f in v.files:
                    if parts[2].upper() in (f.fullname, f.name): return p, v, f
        raise ValueError(f'not found: {path}')


# ---------- sample and program headers ----------
@dataclass
class Sample:
    name: str
    root: int
    rate: int
    frames: int
    start: int
    end: int
    loops: list      # (start, end_inclusive, length, time_ms)
    pcm: bytes       # 16-bit signed little-endian mono


def parse_sample(raw, ftype):
    if raw[0] != 0x03: raise ValueError('not a sample header (block id %d)' % raw[0])
    hdr = 192 if ftype & 0x80 else 150
    frames = u32(raw, 26)
    rate = u16(raw, 138) or (44100 if raw[1] else 22050)
    loops = []
    for i in range(min(raw[16], 8)):
        o = 38 + 12 * i
        at, ln, t = u32(raw, o), u32(raw, o + 6), u16(raw, o + 10)
        if 0 < ln <= at < frames:      # Akai stores the loop END ("loop at") and the length back from it
            loops.append((at - ln, at, ln, t))
    pcm = raw[hdr:hdr + 2 * frames]
    return Sample(akai_name(raw[3:15]), raw[2], rate, len(pcm) // 2, u32(raw, 30), u32(raw, 34), loops, pcm)


def parse_program(raw, ftype):
    if raw[0] != 0x01: raise ValueError('not a program header (block id %d)' % raw[0])
    hdr = kgs = 192 if ftype & 0x80 else 150
    groups = []
    for k in range(raw[42]):
        o = hdr + k * kgs
        if o + 150 > len(raw): break
        raws = [raw[o + 34 + 24 * z:o + 46 + 24 * z] for z in range(4)]
        # an unused zone is blank: all spaces (10) or all zero bytes, which would otherwise read as "000000000000"
        zones = [akai_name(r) for r in raws if any(r) and akai_name(r)]
        groups.append((raw[o + 3], raw[o + 4], zones))
    return akai_name(raw[3:15]), groups


NOTE = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B']
def note_name(n): return f'{NOTE[n % 12]}{n // 12 - 2}'   # Akai shows MIDI 60 as C3


def write_wav(path, s: Sample):
    chunks = [b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 1, s.rate, s.rate * 2, 2, 16),
              b'data' + struct.pack('<I', len(s.pcm)) + s.pcm + (b'\0' if len(s.pcm) % 2 else b'')]
    smpl = struct.pack('<9I', 0, 0, round(1e9 / s.rate), s.root, 0, 0, 0, len(s.loops), 0)
    for i, (a, b, _, _) in enumerate(s.loops):
        smpl += struct.pack('<6I', i, 0, a, b, 0, 0)
    chunks.append(b'smpl' + struct.pack('<I', len(smpl)) + smpl)
    body = b'WAVE' + b''.join(chunks)
    with open(path, 'wb') as f:
        f.write(b'RIFF' + struct.pack('<I', len(body)) + body)


# ---------- commands ----------
def cmd_ls(img):
    print(img.kind)
    for p in img.partitions:
        print(f'\nPARTITION {p.letter}' + (f'  ({p.note})' if p.note else ''))
        for v in p.volumes:
            print(f'  {v.name:<12}  {v.type:<6}  {len(v.files)} file' + ('' if len(v.files) == 1 else 's'))
            for f in v.files:
                print(f'      {f.fullname:<16} {f.size:>9,} B  {f.kind}')


def cmd_info(img, path):
    p, v, f = img.find(path)
    raw = img.read_file(p, f)
    if f.ext in ('S', 'S3'):
        s = parse_sample(raw, f.type)
        print(f'{s.name}  {s.rate} Hz  16-bit mono  {s.frames:,} frames ({s.frames / s.rate:.2f} s)')
        print(f'root {note_name(s.root)} (MIDI {s.root})  start {s.start}  end {s.end}')
        for i, (a, b, ln, t) in enumerate(s.loops, 1):
            print(f'loop {i}: {a}..{b}  length {ln}  ' + ('HOLD' if t == 9999 else f'{t} ms'))
        if not s.loops: print('no loops')
    elif f.ext in ('P', 'P3'):
        name, groups = parse_program(raw, f.type)
        print(f'{name}  {len(groups)} keygroups')
        for i, (lo, hi, zones) in enumerate(groups, 1):
            print(f'  KG{i:<3} {note_name(lo):>4}-{note_name(hi):<4}  ' + ', '.join(zones))
    else:
        print(f'{f.fullname}: {f.kind}, {f.size:,} bytes (no decoder)')


def cmd_export(img, outdir, vol=None):
    n = 0
    for p in img.partitions:
        for v in p.volumes:
            if vol and v.name != vol.upper(): continue
            d = os.path.join(outdir, p.letter, v.name.replace(' ', '_'))
            for f in v.files:
                if f.ext not in ('S', 'S3'): continue
                try:
                    s = parse_sample(img.read_file(p, f), f.type)
                except ValueError as e:
                    print('skip', f.fullname, '-', e); continue
                os.makedirs(d, exist_ok=True)
                out = os.path.join(d, f.name.replace(' ', '_') + '.wav')
                write_wav(out, s); n += 1
                print(f'{out}  {s.rate} Hz  {len(s.loops)} loop(s)')
    print(f'{n} sample(s) exported')


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('ls'); a.add_argument('image')
    a = sp.add_parser('info'); a.add_argument('image'); a.add_argument('path')
    a = sp.add_parser('export'); a.add_argument('image'); a.add_argument('outdir'); a.add_argument('--vol')
    args = ap.parse_args(argv)
    try:
        img = AkaiImage(args.image)
        if args.cmd == 'ls': cmd_ls(img)
        elif args.cmd == 'info': cmd_info(img, args.path)
        else: cmd_export(img, args.outdir, args.vol)
    except (ValueError, OSError) as e:
        sys.exit(f'error: {e}')


if __name__ == '__main__':
    main()
