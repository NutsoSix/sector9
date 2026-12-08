#!/usr/bin/env python3
"""SECTOR-9 Akai disk reader: list and export S900/S950 floppies and S1000/S3000 floppy, hard disk and
CD-ROM images.

Read-only. Layout follows the structures documented in akaiutil (K. M. Indlekofer, GPL-2.0),
cross-checked against samplerdisc's notes (MIT), which were measured on 44 real Akai CD-ROMs.
Both are used as format documentation only; this file shares no code with either.

  python akai_reader.py ls      IMAGE                 list partitions, volumes and files
  python akai_reader.py info    IMAGE PATH            show a sample or program header
  python akai_reader.py export  IMAGE OUTDIR [--vol V] export every sample as WAV with loops
PATH is PARTITION/VOLUME/FILE, e.g. A/STRINGS/VIOLIN-C4.S
"""
import argparse, os, struct, sys
from dataclasses import dataclass, field
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stereo_join

FL_BLOCK, HD_BLOCK = 0x400, 0x2000
FLL_BLOCKS, FLH_BLOCKS = 0x320, 0x640
FAT_FREE, FAT_SYS, FAT_END_S3000_DIR, FAT_FILE_END = 0x0000, 0x4000, 0x8000, 0xC000
PART_HEAD_BLOCKS, PART_MAX_BLOCKS, PART_MAX = 3, 0x1E00, 18
ROOT_VOLS = 100
OFF_PART_TABLE = 0x4500                   # partition table, first partition only
VALID_TYPES = set(b'psdxmqthSP')          # type byte & 0x7F; anything else ends a hard-disk directory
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
        self.declared, self.missing = 0, []
        # Size alone can't decide: a small hard-disk image can be exactly 800 KB or 1.6 MB.
        if len(self.data) in (FLL_BLOCKS * FL_BLOCK, FLH_BLOCKS * FL_BLOCK) and not self._is_header(self.data[:HD_BLOCK]):
            self._floppy()
        else:
            self._harddisk()

    # ---------- floppy ----------
    def _floppy(self):
        d, nblk = self.data, len(self.data) // FL_BLOCK
        self.kind = 'floppy, %s density' % ('high' if nblk == FLH_BLOCKS else 'low')
        fat = [u16(d, 0x600 + 2 * i) for i in range(nblk)]
        lbl = 0x600 + 2 * nblk
        vname = (akai_name(d[lbl:lbl + 12]) if any(d[lbl:lbl + 12]) else '') or 'VOLUME 001'   # S900: no label
        osver = u16(d, lbl + 14)
        if d[16] == 0xFF:            # first entry's type 0xFF flags an S3000 floppy
            dstart = 5 if nblk == FLH_BLOCKS else 4
            entries, vtype = d[dstart * FL_BLOCK:(dstart + 12) * FL_BLOCK], 'S3000'
            count = 510
        else:
            entries, vtype, count = d, ('S900' if osver == 0 else 'S1000'), 64
        p = Partition('A', 0, FL_BLOCK, fat)
        p.volumes.append(Volume(vname, vtype, self._entries(entries, count, s900=vtype == 'S900')))
        self.partitions.append(p)

    # ---------- hard disk / CD-ROM ----------
    def _harddisk(self):
        d, total = self.data, len(self.data) // HD_BLOCK
        self.kind = 'hard disk / CD-ROM, %d blocks of 8 KB' % total
        if not self._is_header(d[:HD_BLOCK]):
            raise ValueError('no S1000/S3000 partition header at block 0 '
                             '(S900 hard disks and Ensoniq/Roland images are not handled here)')
        # The disk lists its partitions at 0x4500 of the first one: count, flag, sizes, total.
        # Use it when the sizes add up; otherwise walk partition to partition by each header's size.
        # (Never scan for headers: free blocks can hold complete stale copies of one.)
        n, sizes = d[OFF_PART_TABLE], []
        if 0 < n <= PART_MAX:
            sizes = [u16(d, OFF_PART_TABLE + 2 + 2 * i) for i in range(n)]
            if sum(sizes) != u16(d, OFF_PART_TABLE + 2 + 2 * n): sizes = []
        self.declared = len(sizes)
        start = 0
        for pi in range(len(sizes) or PART_MAX):
            if start + PART_HEAD_BLOCKS > total: break
            off = start * HD_BLOCK
            head = d[off:off + PART_HEAD_BLOCKS * HD_BLOCK]
            size = u16(head, 0)
            if not self._is_header(head) or (sizes and size != sizes[pi]):
                if not sizes: break
                self.missing.append(chr(65 + pi)); start += sizes[pi]; continue
            note = ''
            if start + size > total:
                note, size = 'truncated image', total - start
            fat = [u16(head, OFF_PART_FAT + 2 * i) for i in range(min(size, PART_MAX_BLOCKS))]
            p = Partition(chr(65 + pi), start, HD_BLOCK, fat, note=note)
            for vi in range(ROOT_VOLS):
                e = OFF_PART_VOLS + 16 * vi
                vt = head[e + 12]            # 0 can still be a deleted volume with intact files
                dblk = u16(head, e + 14)
                if not (PART_HEAD_BLOCKS <= dblk < size): continue
                vname = akai_name(head[e:e + 12])
                if vt in (3, 7) and fat[dblk] not in (FAT_FREE, FAT_SYS, FAT_END_S3000_DIR, FAT_FILE_END) \
                        and fat[dblk] < size:
                    raw = self._blk(p, dblk) + self._blk(p, fat[dblk]); count = 510
                else:
                    raw, count = self._blk(p, dblk), 126
                files = self._entries(raw, count, strict=True)
                if vt == 0 and not files: continue      # never-used slot
                p.volumes.append(Volume(vname, VOL_TYPES.get(vt, 'deleted' if vt == 0 else 'type %d' % vt), files))
            self.partitions.append(p)
            start += sizes[pi] if sizes else size

    @staticmethod
    def _is_header(head):
        """The 3333-ramp plus the size echoed at 0xC6 (size + 47573): both hold on every real header."""
        return len(head) >= 0xC8 and u16(head, 0) > 0 \
            and all(u16(head, 2 + 2 * i) == (i * 3333) & 0xFFFF for i in range(98)) \
            and u16(head, 0xC6) == (u16(head, 0) + 47573) & 0xFFFF

    def _blk(self, p, n):
        o = (p.start + n) * p.block
        return self.data[o:o + p.block]

    def _entries(self, raw, count, strict=False, s900=False):
        out = []
        for i in range(count):
            e = raw[i * DIR_ENTRY:(i + 1) * DIR_ENTRY]
            if len(e) < DIR_ENTRY: break
            if e[16] in (0x00, 0xFF): continue                    # deleted or empty
            if strict and (e[16] & 0x7F) not in VALID_TYPES: break  # past the directory's end
            if strict and (u24(e, 17) == 0 or u16(e, 20) == 0): continue
            nm = s900_name(e[:10]) if s900 else akai_name(e[:12])
            out.append(AkaiFile(nm, e[16], u24(e, 17), u16(e, 20), u16(e, 22)))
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
            if nxt in (FAT_FILE_END, FAT_FREE, FAT_SYS, FAT_END_S3000_DIR): break   # 0x8000 also ends S900 files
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
    note: str = ''
    alternate: bool = False   # S900 'A' loop: back and forth
    reverse: bool = False     # S900 'R': plays backwards

    @property
    def held(self):  # dwell 9999 = loop while the key is held; timed dwells can't go in a WAV loop
        return [l for l in self.loops if l[3] == 9999]


def parse_sample(raw, ftype, entry_name=None):
    """Header is 150 bytes (S1000) or 192 (S3000): the directory type's high bit says which.
    The payload must be the file its entry placed: id 3 and words x 2 + header == the file size."""
    if raw[0] != 0x03: raise ValueError('not a sample header (block id %d): data belongs to another file' % raw[0])
    hdr = 192 if ftype & 0x80 else 150
    frames = u32(raw, 26)
    if hdr + 2 * frames != len(raw):
        raise ValueError(f'header says {frames} words, file holds {(len(raw) - hdr) // 2}: data belongs to another file')
    rate = u16(raw, 138)
    if not 4000 <= rate <= 50000: raise ValueError(f'unusable sample rate {rate} Hz in header')
    name = akai_name(raw[3:15])
    note = '' if entry_name is None or name == entry_name else f'header names it {name}'
    loops = []
    for i in range(min(raw[16], 8)):
        o = 38 + 12 * i
        # Akai stores the loop END ("loop at") and the length back from it. Start comes from the
        # declared end; only then is the end clamped to the audio present (an end a few words past
        # the data is normal on real discs).
        at, ln, t = u32(raw, o), u32(raw, o + 6), u16(raw, o + 10)
        if 0 < ln <= at and at - ln < frames - 1:
            loops.append((at - ln, min(at, frames - 1), ln, t))
    pcm = raw[hdr:hdr + 2 * frames]
    return Sample(name, raw[2], rate, len(pcm) // 2, u32(raw, 30), u32(raw, 34), loops, pcm, note)


def s900_name(raw):
    """S900 names: plain ASCII, 10 characters, zero-padded (akaiutil: akai2ascii900)."""
    out = []
    for c in raw:
        if c == 0: break
        ch = chr(c)
        out.append(ch if ch.isalnum() and c < 128 or ch in ' #+-.' else '.')
    return ''.join(out).rstrip()


S900_HDR = 60


def s900_unpack(data, n):
    """Non-compressed S900 data (akaiutil): n 12-bit words in two halves of (n + 1) // 2. Bytes 0..2h-1
    hold the first half (high byte, then the top nibble of the low byte); bytes 2h..3h-1 the second
    half's high bytes, its low nibbles in the bottom of the first half's low bytes."""
    h = (n + 1) // 2
    out = []
    for i in range(h): out.append((data[2 * i + 1] << 8) | (data[2 * i] & 0xF0))
    for i in range(h): out.append((data[2 * h + i] << 8) | ((data[2 * i] << 4) & 0xF0))
    return struct.pack('<%dH' % n, *out[:n])


def s900_decompress(data, n):
    """Compressed S900 data (akaiutil): a 4-bit code, MSB first. Codes 0-3 repeat the current increment
    for 10 (code 0) or `code` samples; codes 4-15 carry 10 updates of 16 - code bits each, after 10 sign
    bits. The increment is added to the value each sample; the value's low 12 bits are the sample."""
    bits, total = data, len(data) * 8
    def get(pos, k):
        v = 0
        for i in range(k):
            p = pos + i
            v = (v << 1) | ((bits[p >> 3] >> (7 - (p & 7))) & 1)
        return v
    out, val, inc, pos = [], 0, 0, 0
    while len(out) < n and total - pos >= 4:
        code = get(pos, 4); pos += 4
        if code < 4:
            for _ in range(10 if code == 0 else code):
                if len(out) >= n: break
                val = (val + inc) & 0xFFFF; out.append((val << 4) & 0xFFF0)
        else:
            k = 16 - code
            if total - pos < 10 * (1 + k): break
            for i in range(10):
                if len(out) >= n: break
                d = get(pos + 10 + i * k, k)
                inc = (inc - d if get(pos + i, 1) else inc + d) & 0xFFFF
                val = (val + inc) & 0xFFFF; out.append((val << 4) & 0xFFF0)
            pos += 10 * (1 + k)
    out += [0] * (n - len(out))
    return struct.pack('<%dH' % n, *out)


def parse_sample900(raw, compressed, entry_name=None):
    """S900/S950 sample (akaiutil_file.h): 60-byte header. 10 name, 16 sample count (u32), 20 rate (u16),
    22 pitch in 1/16 semitones (960 = C3 = MIDI 60), 26 play mode 'O' one-shot / 'L' loop / 'A' alternate,
    28 end marker, 32 start marker, 36 loop length (the loop runs back from the end marker), 43 'N' or 'R'
    reverse. Then the data, packed or compressed (the directory entry's osver field is non-zero)."""
    if len(raw) < S900_HDR: raise ValueError('too short for an S900 sample header')
    frames, rate = u32(raw, 16), u16(raw, 20)
    if not 4000 <= rate <= 50000: raise ValueError(f'unusable sample rate {rate} Hz in header')
    if not 0 < frames <= 0x800000: raise ValueError(f'unusable sample count {frames}')
    data = raw[S900_HDR:]
    if compressed:
        pcm = s900_decompress(data, frames)
    else:
        if len(data) < 3 * ((frames + 1) // 2):
            raise ValueError('header says %d samples, file holds fewer: data belongs to another file' % frames)
        pcm = s900_unpack(data, frames)
    name = s900_name(raw[:10])
    note = '' if entry_name is None or name == entry_name else f'header names it {name}'
    end, llen, mode = u32(raw, 28), u32(raw, 36), raw[26]
    loops = []
    if mode in (ord('L'), ord('A')) and 1 < llen <= end <= frames:
        loops.append((end - llen, end - 1, llen, 9999))
    root = (u16(raw, 22) + 8) // 16
    return Sample(name, root, rate, frames, u32(raw, 32), end, loops, pcm, note,
                  alternate=mode == ord('A'), reverse=raw[43] == ord('R'))


def parse_program900(raw):
    """S900 / S950 program (akaiutil_file.h; Akai's S900 SysEx specification has the same fields): a 38-byte
    header with the keygroup count at byte 23, then 70-byte keygroups. In a keygroup: 0 high key, 1 low key,
    2 velocity switch (a velocity at or above it plays the loud sample: 0 means every velocity, 128 none),
    18 flags (bit 0 transpose off, bit 1 velocity crossfade, bit 3 one-shot trigger, bit 5 the crossfade's
    50 % velocity is set), 38 that velocity; the soft sample: name 24-33, tune 42-43 (signed, 1/16 semitone),
    loudness 45 (signed, 0.375 dB steps); the loud sample: name 46-55, tune 64-65, loudness 67.
    Returns a list of keygroups: dict(lo, hi, switch, flags, mid, soft, loud), each sample (name, tune in
    semitones, loudness in dB) or None when its name is blank."""
    if len(raw) < 38: raise ValueError('too short for an S900 program')
    n = raw[23]
    if len(raw) < 38 + 70 * n: raise ValueError(f'shorter than its {n} keygroups')
    groups = []
    for k in range(n):
        g = raw[38 + 70 * k:38 + 70 * (k + 1)]
        def smp(name_at, tune_at, loud_at):
            nm = s900_name(g[name_at:name_at + 10])
            if not nm: return None
            return nm, struct.unpack_from('<h', g, tune_at)[0] / 16, struct.unpack_from('b', g, loud_at)[0] * 0.375
        groups.append(dict(lo=min(g[0], g[1]), hi=max(g[0], g[1]), switch=min(g[2], 128), flags=g[18], mid=g[38],
                           soft=smp(24, 42, 45), loud=smp(46, 64, 67)))
    return groups


def read_sample(img, p, f):
    """Any Akai sample file: S900 ('S') or S1000/S3000 ('s')."""
    raw = img.read_file(p, f)
    if f.type == ord('S'): return parse_sample900(raw, f.osver != 0, f.name)
    return parse_sample(raw, f.type, f.name)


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
    smpl = struct.pack('<9I', 0, 0, round(1e9 / s.rate), s.root, 0, 0, 0, len(s.held), 0)
    for i, (a, b, _, _) in enumerate(s.held):
        smpl += struct.pack('<6I', i, 0, a, b, 0, 0)
    chunks.append(b'smpl' + struct.pack('<I', len(smpl)) + smpl)
    body = b'WAVE' + b''.join(chunks)
    with open(path, 'wb') as f:
        f.write(b'RIFF' + struct.pack('<I', len(body)) + body)


# ---------- commands ----------
def cmd_ls(img):
    print(img.kind)
    if img.declared:
        print(f'{img.declared} partition(s) declared, {len(img.partitions)} in this image'
              + (f' (missing: {", ".join(img.missing)})' if img.missing else ''))
    for p in img.partitions:
        print(f'\nPARTITION {p.letter}' + (f'  ({p.note})' if p.note else ''))
        for v in p.volumes:
            print(f'  {v.name:<12}  {v.type:<6}  {len(v.files)} file' + ('' if len(v.files) == 1 else 's'))
            for f in v.files:
                print(f'      {f.fullname:<16} {f.size:>9,} B  {f.kind}')


def cmd_info(img, path):
    p, v, f = img.find(path)
    raw = img.read_file(p, f)
    if f.ext in ('S', 'S3', 'S9'):
        s = parse_sample900(raw, f.osver != 0) if f.ext == 'S9' else parse_sample(raw, f.type)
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
                if f.ext not in ('S', 'S3', 'S9'): continue
                try:
                    s = read_sample(img, p, f)
                except ValueError as e:
                    print('skip', f.fullname, '-', e); continue
                os.makedirs(d, exist_ok=True)
                out = os.path.join(d, f.name.replace(' ', '_') + '.wav')
                write_wav(out, s); n += 1
                timed = len(s.loops) - len(s.held)
                print(f'{out}  {s.rate} Hz  {len(s.held)} loop(s)' + (f', {timed} timed loop(s) not written' if timed else '')
                      + (f'  ({s.note})' if s.note else ''))
    print(f'{n} sample(s) exported')
    if n: stereo_join.join_folder(outdir)          # -L / -R pairs, mono files kept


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
