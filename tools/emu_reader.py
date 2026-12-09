#!/usr/bin/env python3
"""SECTOR-9 E-mu reader: Emulator IIIx / ESI-32 discs (CD-ROM and hard-disk images, "EMU3" filesystem).

Read-only. Layout from David García Goñi's emu3fs (Linux filesystem driver) and emu3bm (bank manager),
both GPL, used as format documentation only; this file shares no code with them.

Filesystem (block 0, little-endian u32s): "EMU3", blocks - 1, root directory block + count, directory
content blocks + count, cluster list block + count, first data block, cluster count; byte 0x28 sets the
cluster size, 32 KB << n. The root holds 32-byte folder entries (name, then id 0x40 / 0x80 and the seven
blocks of its file entries); a file entry has its start cluster, size as clusters / blocks / bytes, and
type (0x81 a bank, 0x80 the operating system). Clusters chain through the cluster list (0x7FFF ends);
cluster c starts at data block + (c - 1) * blocks per cluster.

Bank ("EMULATOR 3X" or "EMU SI-32 v3"): preset offsets at 0x17CA (256 + 1, from 0x2B72), sample offsets at
0x1BD2 (999 + 1, less 0x400000, after the presets). A sample: 16-byte name, then byte offsets (from the
sample's own start) of each side's first and last word and loop, the rate in Hz, options (1 loop, 8 loop
in release, 0x20 left, 0x40 right), and 16-bit words, left side first. A preset: name, velocity ranges,
for each of the 88 keys A0-C8 a note zone; a note zone names a primary and a secondary zone, each with
its sample (1-based), original key (0 = A0), tune (1.5625 cents a step), pan (0..127 through emu3bm's
table) and flags (2 nontranspose, 0x20 loop off, 0x40 / 0x80 left / right side off).

  python emu_reader.py ls  IMAGE          list banks, samples and presets
  python emu_reader.py wav IMAGE OUTDIR   export every sample as 16-bit WAV
"""
import argparse, os, struct, sys
from dataclasses import dataclass, field

BLOCK = 512
# Bank layouts (emu3bm): preset offset table, where preset offset 0 sits, preset slots, sample offset table,
# sample slots. Emulator Three stores its preset offsets biased by 0x1A6FE.
PRESET_TABLE, PRESET_BASE, MAX_PRESETS = 0x17CA, 0x2B72, 256
SAMPLE_TABLE, MAX_SAMPLES, SAMPLE_BIAS = 0x1BD2, 999, 0x400000
LAYOUTS = {b'EMULATOR 3X    ': (PRESET_TABLE, PRESET_BASE, MAX_PRESETS, SAMPLE_TABLE, MAX_SAMPLES),
           b'EMU SI-32 v3   ': (PRESET_TABLE, PRESET_BASE, MAX_PRESETS, SAMPLE_TABLE, MAX_SAMPLES),
           b'EMULATOR THREE ': (0x6C, 0x74A - 0x1A6FE, 100, 0x204, 99)}
FORMATS = tuple(LAYOUTS)
# Crossfade / switch types, per note zone (low 3 bits of its first two bytes), in the order of the ESI-32
# manual's list (Preset Definition 5): the types and names fit the presets that use them.
XFADE_TYPES = {0: 'off', 1: 'velocity crossfade', 2: 'velocity switch', 3: 'positional crossfade',
               4: 'realtime crossfade', 5: 'realtime switch'}
SAMPLE_HEADER = 92
PRESET_HEADER, NOTE_ZONE, ZONE = 142, 4, 48
KEYS, KEY0 = 88, 21
# emu3bm's pan table: byte 0..127 -> percent -100..100 (64 = centre)
PAN_PERCENT = [
    -100, -99, -97, -96, -94, -93, -91, -90, -88, -86, -85, -83, -82, -80, -79, -77, -75, -74, -72, -71, -69, -68,
    -66, -65, -63, -61, -60, -58, -57, -55, -54, -52, -50, -49, -47, -46, -44, -43, -41, -40, -38, -36, -35, -33,
    -32, -30, -29, -27, -25, -24, -22, -21, -19, -18, -16, -15, -13, -11, -10, -8, -7, -5, -4, -2, 0, 1, 3, 4, 6,
    7, 9, 11, 12, 14, 15, 17, 19, 20, 22, 23, 25, 26, 28, 30, 31, 33, 34, 36, 38, 39, 41, 42, 44, 46, 47, 49, 50,
    52, 53, 55, 57, 58, 60, 61, 63, 65, 66, 68, 69, 71, 73, 74, 76, 77, 79, 80, 82, 84, 85, 87, 88, 90, 92, 93,
    95, 96, 98, 100]


def u16(b, o): return struct.unpack_from('<H', b, o)[0]
def s16(b, o): return struct.unpack_from('<h', b, o)[0]
def u32(b, o): return struct.unpack_from('<I', b, o)[0]
def s8(v): return v - 256 if v > 127 else v
def text(b): return b.split(b'\0')[0].decode('latin-1').rstrip()


@dataclass
class Sample:
    number: int                 # 1-based, as presets name it
    name: str
    rate: int
    options: int
    sides: list                 # [(side 'L'/'R', first byte, last byte, loop start byte, loop end byte)]
    offset: int                 # the sample's start in the bank

    @property
    def stereo(self): return len(self.sides) == 2
    @property
    def looped(self): return bool(self.options & 1)
    @property
    def release_loop(self): return bool(self.options & 8)


@dataclass
class Zone:
    sample: int
    key: int                    # original key, MIDI
    tune: float                 # semitones
    pan: float                  # -1..1
    flags: int
    level: int
    raw: bytes


@dataclass
class Preset:
    number: int
    name: str
    vel: tuple                  # (pri lo, pri hi, sec lo, sec hi), as stored: (0, 0, 0, 255) on nearly every preset
    link: int                   # 0 none, else the linked preset's number + 1 (byte 49)
    xswitch: int                # byte 50: the velocity switch point (1-127; 0 on presets that switch nowhere)
    runs: list = field(default_factory=list)   # (lo key, hi key, note zone, options, pri Zone|None, sec Zone|None)


@dataclass
class Bank:
    folder: str
    folder_index: int
    id: int
    name: str
    format: str
    data: bytes
    samples: dict = field(default_factory=dict)
    presets: list = field(default_factory=list)
    notes: list = field(default_factory=list)


class EmuImage:
    def __init__(self, path):
        self.f = open(path, 'rb')
        self.f.seek(0, 2); self.size = self.f.tell()
        sb = self.read(0, BLOCK)
        if sb[:4] != b'EMU3': raise ValueError('not an E-mu EIII disc (no EMU3 signature)')
        p = struct.unpack_from('<10I', sb, 0)
        self.root, self.nroot, self.dirs, self.ndirs = p[2], p[3], p[4], p[5]
        self.clist_at, self.nclist, self.data_at, self.clusters = p[6], p[7], p[8], p[9]
        if sb[0x28] > 8 or not (0 < self.nroot <= 64 and 0 < self.nclist <= 1024):
            raise ValueError('EMU3 header out of range')
        self.bpc = 1 << (15 + sb[0x28] - 9)
        raw = self.read(self.clist_at * BLOCK, self.nclist * BLOCK)
        self.clist = [u16(raw, 2 * i) for i in range(len(raw) // 2)]
        self.label = os.path.splitext(os.path.basename(path))[0]
        self.banks, self.notes = [], []
        self._scan()

    def read(self, at, n):
        self.f.seek(at); return self.f.read(n)

    def chain(self, start):
        out, c = [], start
        while 0 < c < len(self.clist) and len(out) <= len(self.clist):
            out.append(c)
            if self.clist[c] == 0x7FFF: return out
            c = self.clist[c]
        return None                                 # broken or looping chain

    def file_bytes(self, start, clusters, blocks, nbytes):
        # emu3fs's encoding: the last cluster's blocks (counting a partial one) and the bytes of a partial
        # last block; 0 blocks and 0 bytes means the clusters are full.
        if blocks == 0 and nbytes == 0: size = clusters * self.bpc * BLOCK
        else: size = (clusters - 1) * self.bpc * BLOCK + ((blocks - 1) * BLOCK + nbytes if nbytes else blocks * BLOCK)
        ch = self.chain(start)
        if ch is None or len(ch) < clusters: return None
        data = b''.join(self.read((self.data_at + (c - 1) * self.bpc) * BLOCK, self.bpc * BLOCK) for c in ch[:clusters])
        return data[:size] if len(data) >= size else None

    def _scan(self):
        rootb = self.read(self.root * BLOCK, self.nroot * BLOCK)
        fi = 0
        for e in range(len(rootb) // 32):
            o = e * 32
            blocks = [s16(rootb, o + 18 + 2 * k) for k in range(7)]
            if rootb[o + 17] not in (0x40, 0x80) or blocks[0] <= 0: continue
            folder = text(rootb[o:o + 16]); fi += 1
            for b in blocks:
                if b == -1: continue
                if not self.dirs <= b < self.dirs + self.ndirs: self.notes.append(f'{folder}: directory block {b} out of range'); continue
                blk = self.read(b * BLOCK, BLOCK)
                for k in range(16):
                    q = k * 32
                    start, nc, nb, nby, typ = u16(blk, q + 18), u16(blk, q + 20), u16(blk, q + 22), u16(blk, q + 24), blk[q + 26]
                    if typ not in (0x81, 0x83) or nc == 0: continue
                    name = text(blk[q:q + 16])
                    data = self.file_bytes(start, nc, nb, nby)
                    if data is None: self.notes.append(f'{folder}/{name}: clusters missing'); continue
                    fmt = data[:15]
                    if fmt not in FORMATS:
                        self.notes.append(f'{folder}/{name}: bank format {text(data[:16])!r} not read'); continue
                    bank = Bank(folder, fi, blk[q + 17], name, text(fmt), data)
                    self._bank(bank)
                    self.banks.append(bank)

    def _bank(self, bk):
        d = bk.data
        ptab, pbase, npre, stab, nsam = LAYOUTS[d[:15]]
        if len(d) < stab + 4 * (nsam + 1) or len(d) < ptab + 4 * (npre + 1): bk.notes.append('bank too short'); return
        pt = [u32(d, ptab + 4 * i) for i in range(npre + 1)]
        st = [u32(d, stab + 4 * i) for i in range(nsam + 1)]
        sbase = pbase + 1 + pt[npre]
        for i in range(nsam):
            if st[i] == 0: continue
            o = sbase + st[i] - SAMPLE_BIAS
            if not 0 <= o <= len(d) - SAMPLE_HEADER: bk.notes.append(f'sample {i + 1}: outside the bank'); continue
            v = struct.unpack_from('<9I', d, o + 20)
            rate, opt = u32(d, o + 52), u16(d, o + 58) & 0xFF
            sides = []
            for side, bit, k in (('L', 0x20, 0), ('R', 0x40, 1)):
                if not opt & bit: continue
                first, last, ls, le = v[0 + k], v[2 + k], v[4 + k], v[6 + k]
                if first < SAMPLE_HEADER or last < first or o + last + 2 > len(d) or (last - first) % 2:
                    bk.notes.append(f'sample {i + 1} side {side}: points outside its data'); continue
                sides.append((side, first, last, ls, le))
            if not sides: continue
            if not 4000 <= rate <= 96000: bk.notes.append(f'sample {i + 1}: rate {rate} out of range'); continue
            bk.samples[i + 1] = Sample(i + 1, text(d[o:o + 16]), rate, opt, sides, o)
        for p in range(npre):
            if pt[p] == pt[p + 1]: continue
            o = pbase + pt[p]
            if not 0 <= o <= len(d) - PRESET_HEADER: bk.notes.append(f'preset {p}: outside the bank'); continue
            nz = d[o + 53]
            zo = o + PRESET_HEADER + NOTE_ZONE * nz
            pr = Preset(p, text(d[o:o + 16]), tuple(d[o + 45:o + 49]), d[o + 49], d[o + 50])
            def zone(z):
                q = zo + ZONE * z
                if z == 0xFF or q + ZONE > len(d): return None
                return Zone((d[q + 1] | d[q + 2] << 8) & 0x3FFF, d[q] + KEY0, s8(d[q + 41]) * 1.5625 / 100,
                            PAN_PERCENT[min(127, d[q + 44])] / 100, d[q + 47], s8(d[q + 40]), d[q:q + ZONE])
            k = 0
            while k < KEYS:
                m, e = d[o + 54 + k], k
                while e + 1 < KEYS and d[o + 54 + e + 1] == m: e += 1
                if m < nz:
                    n = o + PRESET_HEADER + NOTE_ZONE * m
                    pr.runs.append((k + KEY0, e + KEY0, m, d[n] | d[n + 1] << 8, zone(d[n + 2]), zone(d[n + 3])))
                k = e + 1
            bk.presets.append(pr)

    def words(self, bk, s, side):
        _, first, last, _, _ = next(x for x in s.sides if x[0] == side)
        a = s.offset + first
        return bk.data[a:s.offset + last + 2]          # last is the final word's offset

    def loop(self, s, side):
        _, first, last, ls, le = next(x for x in s.sides if x[0] == side)
        if not s.looped or not first <= ls <= le <= last: return None
        return (ls - first) // 2, (le - first) // 2


def sample_id(bk, s, side=None):
    base = f'{bk.folder_index}/{bk.id}/{s.number:03d}'
    return base + side if s.stereo and side else base


# Envelope times in seconds for 0-127 (emu3bm's table, 0 to 163.69 s).
ENV_TIMES = (0.00, 0.01, 0.02, 0.03, 0.04, 0.05, 0.06, 0.07, 0.08, 0.09, 0.10, 0.11, 0.12, 0.13, 0.14, 0.15,
             0.16, 0.17, 0.18, 0.19, 0.20, 0.21, 0.22, 0.23, 0.25, 0.26, 0.28, 0.29, 0.32, 0.34, 0.36, 0.38,
             0.41, 0.43, 0.46, 0.49, 0.52, 0.55, 0.58, 0.62, 0.65, 0.70, 0.74, 0.79, 0.83, 0.88, 0.93, 0.98,
             1.04, 1.10, 1.17, 1.24, 1.31, 1.39, 1.47, 1.56, 1.65, 1.74, 1.84, 1.95, 2.06, 2.18, 2.31, 2.44,
             2.59, 2.73, 2.89, 3.06, 3.23, 3.42, 3.62, 3.82, 4.04, 4.28, 4.52, 4.78, 5.05, 5.34, 5.64, 5.97,
             6.32, 6.67, 7.06, 7.46, 7.90, 8.35, 8.83, 9.34, 9.87, 10.45, 11.06, 11.70, 12.38, 13.11, 13.88, 14.70,
             15.56, 16.49, 17.48, 18.53, 19.65, 20.85, 22.13, 23.50, 24.97, 26.54, 28.24, 30.06, 32.02, 34.15, 36.44, 38.93,
             41.64, 44.60, 47.84, 51.41, 55.34, 59.70, 64.56, 70.03, 76.22, 83.28, 91.40, 100.87, 112.09, 125.65, 142.36, 163.69)


def envelope(z):
    """The zone's VCA envelope (+4..+8): attack, hold, decay, release in seconds, sustain 0..1."""
    a, h, d, s, r = z.raw[4:9]
    t = lambda v: ENV_TIMES[min(v, 127)]
    return dict(a=t(a), h=t(h), d=t(d), s=min(s, 127) / 127, r=t(r))


def zone_for(bk, z):
    """One zone as the plugin builds it: the stereo pair (or the one side the zone leaves on), key, tune,
    pan, nontranspose (fixed pitch) and loop off (play mode 3)."""
    s = bk.samples.get(z.sample)
    if s is None: return None
    if not s.stereo: sid = sample_id(bk, s)
    elif z.flags & 0x40: sid = sample_id(bk, s, 'R')
    elif z.flags & 0x80: sid = sample_id(bk, s, 'L')
    else: sid = sample_id(bk, s, 'L') + '|'
    return dict(id=sid, key=z.key, tune=z.tune, pan=z.pan, fix=bool(z.flags & 2), pm=3 if z.flags & 0x20 else 0,
                vlo=1, vhi=127, vf=0, mid=64, env=envelope(z))


def own_zones(bk, p, notes):
    """Per run of keys on one note zone: its primary zone, then its secondary. With both, the note zone's
    crossfade / switch type decides (the secondary is the one hard playing brings in, as the ESI-32 manual
    describes; the stored pri / sec Hard choice is not read): velocity switch, primary below the preset's
    switch point and secondary from it (64 if none is stored); velocity crossfade, primary fading out and
    secondary in, half way at 64. Other types: both layers sound, and the program says so."""
    out = []
    for lo, hi, m, opt, pri, sec in p.runs:
        a, b = (zone_for(bk, pri) if pri else None), (zone_for(bk, sec) if sec else None)
        t = opt & 7
        if a and b and t == 2:
            sp = p.xswitch if 1 < p.xswitch <= 127 else 64
            a.update(vhi=sp - 1); b.update(vlo=sp)
        elif a and b and t == 1:
            a.update(vf=2); b.update(vf=1)
        elif a and b and t != 0:
            notes.add(f"{XFADE_TYPES.get(t, 'crossfade type %d' % t)} not played: both layers sound")
        for zz in (a, b):
            if zz: out.append(dict(zz, lo=lo, hi=hi))
    return out


def preset_zones(bk, p, notes=None):
    """The preset's zones, then those of the preset it links, and on down the chain (the ESI-32 manual:
    01 linked to 02, 02 to 08, plays all three); a preset already in the chain ends it."""
    notes = set() if notes is None else notes
    out, seen, cur = [], set(), p
    by_number = {q.number: q for q in bk.presets}
    while cur is not None and cur.number not in seen:
        seen.add(cur.number)
        out += own_zones(bk, cur, notes)
        cur = by_number.get(cur.link - 1) if cur.link else None
    return out


def sample_roots(bk):
    """A sample stores no root key: the first zone that plays it gives one (presets in order, keys upward,
    primary before secondary), else C4."""
    roots = {}
    for p in bk.presets:
        for lo, hi, m, opt, pri, sec in p.runs:
            for z in (pri, sec):
                if z is not None and z.sample in bk.samples: roots.setdefault(z.sample, z.key)
    return roots


NOTES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B']
def note(n): return f'{NOTES[n % 12]}{n // 12 - 1}'


def write_wav(path, pcm, rate, channels=1):
    with open(path, 'wb') as w:
        w.write(b'RIFF' + struct.pack('<I', 36 + len(pcm)) + b'WAVEfmt ' +
                struct.pack('<IHHIIHH', 16, 1, channels, rate, rate * 2 * channels, 2 * channels, 16) +
                b'data' + struct.pack('<I', len(pcm)) + pcm)


def cmd_ls(img):
    for n in img.notes: print('note:', n)
    for bk in img.banks:
        print(f'{bk.folder} / {bk.name}  ({bk.format}, {len(bk.samples)} samples, {len(bk.presets)} presets)')
        for n in bk.notes: print('  note:', n)
        for s in bk.samples.values():
            lp = img.loop(s, s.sides[0][0])
            print(f'  S{s.number:03d} {s.name:<16} {s.rate:>6} Hz {"stereo" if s.stereo else "mono " + s.sides[0][0]:<8}'
                  f' {(s.sides[0][2] - s.sides[0][1]) // 2 + 1:>8} words  loop {lp}{" in release" if lp and s.release_loop else ""}')
        for p in bk.presets:
            print(f'  P{p.number:03d} {p.name:<16} vel {p.vel}' + (f' link P{p.link - 1:03d}' if p.link else '')
                  + (f' switch point {p.xswitch}' if p.xswitch else ''))
            for lo, hi, m, opt, pri, sec in p.runs:
                zs = ' | '.join(f'{t} S{z.sample:03d} key {note(z.key)} tune {z.tune:+.3f} pan {z.pan:+.2f} flags {z.flags:02x}'
                                for t, z in (('pri', pri), ('sec', sec)) if z)
                print(f'    {note(lo)}-{note(hi)} nz{m} {opt:04x}: {zs}')


def cmd_wav(img, outdir):
    os.makedirs(outdir, exist_ok=True); n = 0
    for bk in img.banks:
        for s in bk.samples.values():
            sides = [img.words(bk, s, x[0]) for x in s.sides]
            if len(sides) == 2:
                m = min(len(sides[0]), len(sides[1])) // 2
                pcm = b''.join(sides[0][2 * i:2 * i + 2] + sides[1][2 * i:2 * i + 2] for i in range(m))
            else: pcm = sides[0]
            fn = f'{bk.folder_index:02d}-{bk.id:03d} S{s.number:03d} ' + ''.join(c if c.isalnum() or c in ' -_.#' else '_' for c in s.name) + '.wav'
            write_wav(os.path.join(outdir, fn), pcm, s.rate, len(sides)); n += 1
    print(f'{n} sample(s) exported to {outdir}')


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('ls'); a.add_argument('image')
    a = sp.add_parser('wav'); a.add_argument('image'); a.add_argument('outdir')
    args = ap.parse_args(argv)
    try: img = EmuImage(args.image)
    except ValueError as e: sys.exit(f'error: {e}')
    cmd_ls(img) if args.cmd == 'ls' else cmd_wav(img, args.outdir)


if __name__ == '__main__':
    main()
