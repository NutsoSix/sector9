#!/usr/bin/env python3
"""SECTOR-9 Ensoniq disk reader: list and extract EPS / EPS-16+ / ASR-10 / TS disk images.

Read-only. Layout follows EnsoniqFS (Thoralt Franz, GPL-2.0), used here as format documentation
only; this file shares no code with it.

  python ensoniq_reader.py ls       IMAGE                  list every directory and file
  python ensoniq_reader.py extract  IMAGE OUTDIR [PATH]    write files as .efe (Giebler format)
  python ensoniq_reader.py wav      SOURCE OUTDIR          instruments -> WAV with root key and loops
SOURCE is a disk image or a single .efe instrument file.

Images: raw .img/.iso (512-byte blocks), CD .bin (2352-byte Mode 1 sectors), Giebler .ede/.eda and .gkh.

Instrument parameters follow Ensoniq's "EPS External Command Specification" (MKB2, June 1989):
every value sits in the high byte of a big-endian 16-bit word. On disk each parameter block is a
10-byte header followed by that RAM block, and each original wavesample's audio follows its own
block. Checked against the 30 EPS factory instruments; EPS-16 Plus and ASR-10 instruments are
not yet verified against real files.
"""
import argparse, os, struct, sys
from dataclasses import dataclass, field

BLOCK = 512
ROOT_DIR = 3              # root directory: blocks 3-4
FAT_START = 5             # FAT: 170 three-byte big-endian entries per block
FAT_PER_BLOCK = 170
ENTRIES, ENTRY = 39, 26
END_CODES = (0, 1, 2)     # a FAT value below 3 ends a chain

TYPES = {0x01: 'O.S.', 0x1B: 'O.S.', 0x20: 'O.S.', 0x02: 'Directory', 0x03: 'Instrument',
         0x04: 'Bank', 0x17: 'Bank', 0x1E: 'Bank', 0x05: 'Sequence', 0x19: 'Sequence', 0x1C: 'Sequence',
         0x06: 'Song/Seq', 0x1A: 'Song/Seq', 0x1D: 'Song/Seq', 0x07: 'System Ex.', 0x09: 'Macro', 0x22: 'Macro',
         0x18: 'Effect', 0x21: 'Effect', 0x1F: 'Audio Track'}


def be(b, o, n): return int.from_bytes(b[o:o + n], 'big')


@dataclass
class Entry:
    name: str
    type: int
    blocks: int
    contiguous: int
    start: int
    multi: int
    path: str = ''
    children: list = field(default_factory=list)
    @property
    def kind(self): return TYPES.get(self.type, 'type 0x%02X' % self.type)


def gkh_body(raw):
    """Giebler .gkh: "TDDFI", a u16 tag count at 6, then 10-byte tags from 8; tag 0x0A holds the geometry (u16
    tracks, sides, sectors, sector size from +2), tag 0x0B the image data's offset (u32 at +6); the disk follows
    as a plain image. No published description was found: this is what Ensoniq's 15 EPS-16 Plus factory disks
    in .gkh show, each one's data identical to the same disk as .img. None when it is not such a file."""
    if raw[:5] != b'TDDFI' or len(raw) < 8: return None
    geo = off = None
    for t in range(int.from_bytes(raw[6:8], 'little')):
        e = raw[8 + 10 * t:18 + 10 * t]
        if len(e) < 10: return None
        if e[0] == 0x0A: geo = [int.from_bytes(e[k:k + 2], 'little') for k in (2, 4, 6, 8)]
        if e[0] == 0x0B: off = int.from_bytes(e[6:10], 'little')
    if geo is None or off is None: return None
    size = geo[0] * geo[1] * geo[2] * geo[3]
    if geo[3] != BLOCK or size == 0 or off + size > len(raw): return None
    return raw[off:off + size]


class EnsoniqImage:
    def __init__(self, path):
        with open(path, 'rb') as f:
            raw = f.read()
        self.blocks, self.kind = self._unwrap(raw)
        idb, osb = self.block(1), self.block(2)
        if idb[38:40] != b'ID' or osb[28:30] != b'OS' or self.block(4)[510:512] != b'DR' \
                or self.block(5)[510:512] != b'FB':
            raise ValueError('no Ensoniq ID/OS/DR/FB signatures: not an Ensoniq EPS/ASR image '
                             '(Ensoniq .efe single files are already extracted; use them directly)')
        self.label = idb[31:38].decode('ascii', 'replace').rstrip(' \0')
        self.total = be(idb, 14, 4)
        self.free = be(osb, 0, 4)
        self.root = self._read_dir(ROOT_DIR, '', set())

    # ---------- image containers ----------
    def _unwrap(self, raw):
        gkh = gkh_body(raw)
        if gkh is not None:
            return gkh, 'Giebler .gkh disk image, %d blocks' % (len(gkh) // BLOCK)
        if raw[:2] == b'\r\n' and len(raw) > 0x200 and raw[0x4E:0x50] == b'\r\n':
            kind = raw[0x1FF]
            mo, n = {0x03: (0xA0, 1600), 0x07: (0xA0, 1600), 0xCB: (0x60, 3200), 0xCC: (0x60, 3200)}.get(kind, (0, 0))
            if mo and raw[mo - 3:mo] == b'\r\n\x1a':
                return self._giebler(raw, mo, n), 'Giebler disk image, %d blocks' % n
        if raw[:12] == b'\x00' + b'\xff' * 10 + b'\x00' and len(raw) % 2352 == 0:
            out = bytearray()
            for s in range(len(raw) // 2352):
                out += raw[s * 2352 + 16:s * 2352 + 16 + 2048]
            return bytes(out), 'CD-ROM .bin (Mode 1 / 2352), %d blocks' % (len(out) // BLOCK)
        return raw, 'raw image, %d blocks' % (len(raw) // BLOCK)

    @staticmethod
    def _giebler(raw, map_off, n):
        """Giebler images store only used blocks; a 0 bit in the map means the block is present."""
        out, pos = bytearray(n * BLOCK), 0x200
        for i in range(n):
            if not (raw[map_off + (i >> 3)] >> (7 - (i & 7))) & 1:
                out[i * BLOCK:(i + 1) * BLOCK] = raw[pos:pos + BLOCK].ljust(BLOCK, b'\0')
                pos += BLOCK
        return bytes(out)

    # ---------- filesystem ----------
    def block(self, n):
        o = n * BLOCK
        if o + BLOCK > len(self.blocks): raise ValueError(f'block {n} is past the end of the image')
        return self.blocks[o:o + BLOCK]

    def fat(self, n):
        b = self.block(FAT_START + n // FAT_PER_BLOCK)
        return be(b, (n % FAT_PER_BLOCK) * 3, 3)

    def chain(self, start, limit):
        out, blk, seen = [], start, set()
        while blk not in END_CODES and len(out) < limit:
            if blk in seen: raise ValueError(f'block chain loops at {blk}')
            seen.add(blk); out.append(blk); blk = self.fat(blk)
        return out

    def _read_dir(self, first, path, seen):
        if first in seen: return []
        seen.add(first)
        raw = self.block(first) + self.block(first + 1)      # a directory is always 2 consecutive blocks
        out = []
        for i in range(ENTRIES):
            e = raw[i * ENTRY:(i + 1) * ENTRY]
            if e[1] in (0x00, 0x08): continue                 # empty, link to parent
            name = e[2:14].decode('ascii', 'replace').rstrip(' \0')
            ent = Entry(name, e[1], be(e, 14, 2), be(e, 16, 2), be(e, 18, 4), e[22], f'{path}/{name}')
            if ent.type == 0x02:
                ent.children = self._read_dir(ent.start, ent.path, seen)
            out.append(ent)
        return out

    def walk(self, entries=None):
        for e in self.root if entries is None else entries:
            yield e
            if e.children: yield from self.walk(e.children)

    def read(self, e: Entry):
        blks = self.chain(e.start, e.blocks)
        if len(blks) < e.blocks:
            print(f'warning: {e.path}: FAT chain has {len(blks)} of {e.blocks} blocks', file=sys.stderr)
        return b''.join(self.block(b) for b in blks)

    def efe(self, e: Entry):
        """512-byte Giebler/EFE header, as written by EnsoniqFS, followed by the file's blocks."""
        h = bytearray(BLOCK)
        text = f'\r\nEps File:       {e.name:<12}    {TYPES.get(e.type, "unknown type"):<13}\r\n'.encode('ascii', 'replace')
        h[:len(text)] = text[:0x31]
        h[0x31], h[0x32] = 0x1A, e.type
        h[0x34:0x36] = e.blocks.to_bytes(2, 'big')
        h[0x36:0x38] = e.contiguous.to_bytes(2, 'big')
        h[0x38:0x3A] = (e.start & 0xFFFF).to_bytes(2, 'big')
        h[0x3A] = e.multi
        return bytes(h) + self.read(e)


# ---------- instruments (EPS External Command Specification, MKB2 1989) ----------
MIN_PERIOD = 12                       # sample period in 1.6 us units: 12 = 52.1 kHz, the EPS family's
                                      # highest rate; less (0 and 1 on EPS-16 Plus factory disks) is no rate
BLK_HDR = 10                          # disk-only header before each RAM parameter block
INST_WORDS, LAYER_WORDS, WS_WORDS = 323, 107, 139
LOOP_MODES = {0: 'forward, no loop', 1: 'backward, no loop', 2: 'loop forward', 3: 'loop bidirectional', 4: 'loop and release'}
NOTES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B']
def note(n): return f'{NOTES[n % 12]}{n // 12 - 1}'


@dataclass
class Wavesample:
    number: int
    layer: int
    name: str
    root: int
    key_lo: int
    key_hi: int
    rate: int                         # Hz, from period = value x 1.6 us
    loop_mode: int
    start: int                        # word offsets into this wavesample's own audio
    end: int
    loop_start: int
    loop_end: int                     # exclusive
    copy_of: int                      # >0: audio lives in that wavesample
    pcm: bytes = b''                  # 16-bit signed big-endian


def _hi(b, o, n): return b[o + BLK_HDR + 2 * n]
def _hi32(b, o, n): return int.from_bytes(bytes(b[o + BLK_HDR + 2 * (n + i)] for i in range(4)), 'big')
def _name(b, o): return bytes(b[o + BLK_HDR + 2 * i] for i in range(12)).decode('ascii', 'replace').rstrip(' \0')
def _ptr(b, word): return ((b[BLK_HDR + 2 * word] << 8) | b[BLK_HDR + 2 * (word + 1)]) * 16


def parse_instrument(b: bytes):
    """b = instrument file contents without any EFE header. Returns (name, [Wavesample])."""
    if len(b) < BLK_HDR + 2 * INST_WORDS: raise ValueError('too short for an instrument')
    layer_of = {}
    for L in range(8):                                     # words 45-60: layer offsets
        o = _ptr(b, 45 + 2 * L)
        if not o or o + BLK_HDR + 2 * LAYER_WORDS > len(b): continue
        for key in range(88):                              # layer words 19-106: wavesample per key
            ws = _hi(b, o, 19 + key)
            if ws: layer_of.setdefault(ws, L + 1)
    out = []
    for k in range(1, 128):                                # words 61-316: wavesample offsets
        o = _ptr(b, 61 + 2 * k)
        if not o or o + BLK_HDR + 2 * WS_WORDS > len(b): continue
        period = _hi(b, o, 131)
        ws = Wavesample(k, layer_of.get(k, 0), _name(b, o), _hi(b, o, 80), _hi(b, o, 132), _hi(b, o, 133),
                        round(1 / (period * 1.6e-6)) if period >= MIN_PERIOD else 0, _hi(b, o, 114),
                        _hi32(b, o, 115) >> 9, _hi32(b, o, 119) >> 9, _hi32(b, o, 123) >> 9, _hi32(b, o, 127) >> 9,
                        _hi(b, o, 12))
        if not ws.copy_of:
            d = o + BLK_HDR + 2 * WS_WORDS
            ws.pcm = b[d:d + 2 * ws.end]
        out.append(ws)
    return _name(b, 0), out


def write_wav(path, ws: Wavesample):
    pcm = struct.pack('<%dh' % (len(ws.pcm) // 2), *struct.unpack('>%dh' % (len(ws.pcm) // 2), ws.pcm))
    loops = []
    if ws.loop_mode in (2, 3, 4) and 0 <= ws.loop_start < ws.loop_end <= len(pcm) // 2:
        loops.append((1 if ws.loop_mode == 3 else 0, ws.loop_start, ws.loop_end - 1))
    smpl = struct.pack('<9I', 0, 0, round(1e9 / ws.rate), ws.root, 0, 0, 0, len(loops), 0)
    for i, (typ, a, z) in enumerate(loops): smpl += struct.pack('<6I', i, typ, a, z, 0, 0)
    body = (b'WAVE' + b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 1, ws.rate, ws.rate * 2, 2, 16)
            + b'data' + struct.pack('<I', len(pcm)) + pcm + b'smpl' + struct.pack('<I', len(smpl)) + smpl)
    with open(path, 'wb') as f: f.write(b'RIFF' + struct.pack('<I', len(body)) + body)


def export_instrument(data, outdir, label):
    name, wss = parse_instrument(data)
    d = os.path.join(outdir, safe(name or label)); n = 0
    for ws in wss:
        if ws.copy_of:
            continue                                       # shares audio with another wavesample
        if not ws.rate:
            print(f'  skip WS{ws.number}: no usable sample rate stored (its audio is there)'); continue
        if not ws.pcm or len(ws.pcm) < 2 * ws.end:
            print(f'  skip WS{ws.number}: audio missing (multi-disk part or damaged file)'); continue
        os.makedirs(d, exist_ok=True)
        fn = f'WS{ws.number:03d} {note(ws.key_lo)}-{note(ws.key_hi)} root {note(ws.root)}.wav'.replace('#', 's')
        write_wav(os.path.join(d, fn), ws); n += 1
        print(f'  {fn}  {ws.rate} Hz  {ws.end} samples  {LOOP_MODES.get(ws.loop_mode, ws.loop_mode)}')
    return n


def cmd_wav(src, outdir):
    with open(src, 'rb') as f: head = f.read(0x50)
    crlf = b'\r\n'
    is_efe = head[:2] == crlf and len(head) == 0x50 and head[0x31] == 0x1A and head[0x4E:0x50] != crlf
    if is_efe:
        if head[0x32] != 0x03: sys.exit('error: that .efe is not an instrument (type 0x%02X)' % head[0x32])
        with open(src, 'rb') as f: data = f.read()[512:]
        print(src); n = export_instrument(data, outdir, os.path.splitext(os.path.basename(src))[0])
    else:
        img, n = EnsoniqImage(src), 0
        for e in img.walk():
            if e.type != 0x03: continue
            print(e.path)
            if e.multi: print('  skip: part of a multi-disk instrument'); continue
            n += export_instrument(img.read(e), os.path.join(outdir, *[safe(p) for p in e.path.strip('/').split('/')[:-1]]), e.name)
    print(f'{n} wavesample(s) exported')


def safe(name): return ''.join(c if c.isalnum() or c in ' -_.#+' else '_' for c in name).strip() or '_'


def cmd_ls(img):
    print(f'{img.kind}\nlabel "{img.label}"  {img.total:,} blocks  {img.free:,} free')
    def show(entries, depth):
        for e in entries:
            multi = f'  part {e.multi}' if e.multi else ''
            print(f'{"  " * depth}  {e.name:<12}  {e.kind:<11} {e.blocks * BLOCK:>10,} B{multi}')
            if e.children: show(e.children, depth + 1)
    show(img.root, 0)


def cmd_extract(img, outdir, only=None):
    n = 0
    for e in img.walk():
        if e.type == 0x02 or (only and not e.path.upper().startswith('/' + only.strip('/').upper())): continue
        d = os.path.join(outdir, *[safe(p) for p in e.path.strip('/').split('/')[:-1]])
        os.makedirs(d, exist_ok=True)
        out = os.path.join(d, f'{safe(e.name)}.efe')
        with open(out, 'wb') as f: f.write(img.efe(e))
        n += 1; print(f'{out}  {e.kind}')
    print(f'{n} file(s) extracted')


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('ls'); a.add_argument('image')
    a = sp.add_parser('extract'); a.add_argument('image'); a.add_argument('outdir'); a.add_argument('path', nargs='?')
    a = sp.add_parser('wav'); a.add_argument('source'); a.add_argument('outdir')
    args = ap.parse_args(argv)
    try:
        if args.cmd == 'wav': return cmd_wav(args.source, args.outdir)
        img = EnsoniqImage(args.image)
        cmd_ls(img) if args.cmd == 'ls' else cmd_extract(img, args.outdir, args.path)
    except (ValueError, OSError) as e:
        sys.exit(f'error: {e}')


if __name__ == '__main__':
    main()
