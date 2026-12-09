#!/usr/bin/env python3
"""SECTOR-9 Kurzweil reader: K2000 / K2500 / K2600 banks (.KRZ / .K25 / .K26), on their FAT12 / FAT16 discs
(CD-ROM, hard disk, floppy; the OEM name "KMSI" or "KCDM..." or a DOS one) or as bare files.

Read-only. Layout from mpc2emu's docs/KRZ_FORMAT.md (GPL; checked there on a K2000R) and samplerdisc's
docs/formats/kurzweil.md and kurzweil-krz.md (MIT), used as documentation only; this file shares no code with
them. Everything in a bank is big-endian, the PCM included.

Bank: "PRAM", the byte offset of the PCM pool (+4); from 32, objects, each: negative length (i32), hash
(type << 10 | id with bit 15 set: 36 program, 37 keymap, 38 sample), size, name offset, a name (at most 16
bytes), the body at 8 + its offset; a non-negative length ends the list.
Sample body: base id, header count - 1, header offset (8), flags (bit 0 stereo), then 32-byte headers: root key,
flags (0x40 loaded, 0x80 one-shot: clear = looped), volume adjust (signed, 0.5 dB), start / loop start / loop
end as word offsets into the pool (+8 / +16 / +20), period in ns (+28). A sample's audio runs to the next
loaded header's start. Stereo: two headers, left then right, planar.
Keymap body: default sample, method (bits: 0x10 tuning i16 or 0x08 tuning i8, 0x04 volume i8, 0x02 sample
u16, 0x01 subsample u8, in that order), base pitch, cents per entry, entries - 1, entry size, then eight u16s:
from each its own position, the entry table for velocity level j (velocities 16j .. 16j + 15). Entry i is
key 12 + (base pitch + i * cents) / 100.
Program body: tagged segments (tag, then 15 bytes for 0x08-0x0F except 0x0F's 7, 3 for 0x18-0x1F, 7 for
0x10-0x17 and 0x68-0x6F, 15 for 0x20-0x3F and 0x50-0x5F, 31 for 0x40-0x4F and 0x78-0x7F) up to a 0 tag. Per
layer: LYR (0x09: low / high key +3 / +4, velocity marks +5 as low << 3 | 7 - high, stereo 0x20 in +8) and
CAL (0x40: keymap id +11, second keymap +7 for a stereo layer).

  python kurz_reader.py ls  IMAGE          list banks, samples and programs
  python kurz_reader.py wav IMAGE OUTDIR   export every sample as 16-bit WAV
"""
import argparse, bisect, math, os, struct, sys
from dataclasses import dataclass, field


def u16(b, o): return struct.unpack_from('<H', b, o)[0]
def u32(b, o): return struct.unpack_from('<I', b, o)[0]
def be16(b, o): return struct.unpack_from('>H', b, o)[0]
def be32(b, o): return struct.unpack_from('>I', b, o)[0]
def bes32(b, o): return struct.unpack_from('>i', b, o)[0]
def s8(v): return v - 256 if v > 127 else v

T_PROGRAM, T_KEYMAP, T_SAMPLE = 36, 37, 38
RATES = (8000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 96000)
MAX_LEVEL_DB = 18.75
EXTS = ('.KRZ', '.K25', '.K26')


def seg_len(tag):
    """Bytes after a program segment's tag; None for a tag outside the known families."""
    if tag == 0x0F: return 7
    for lo, hi, n in ((0x08, 0x0F, 15), (0x10, 0x17, 7), (0x18, 0x1F, 3), (0x20, 0x3F, 15), (0x40, 0x4F, 31),
                      (0x50, 0x5F, 15), (0x68, 0x6F, 7), (0x78, 0x7F, 31)):
        if lo <= tag <= hi: return n
    return None


def snap_rate(period):
    r = 1e9 / period
    near = min(RATES, key=lambda x: abs(x - r))
    return near if abs(near - r) <= 2 else int(round(r))


@dataclass
class Head:
    root: int
    flags: int
    vol: int                    # 0.5 dB steps
    start: int                  # words into the pool
    loop_start: int
    loop_end: int
    period: int


@dataclass
class Sample:
    id: int
    name: str
    stereo: bool
    heads: list                 # Head, or None for a header not loaded


@dataclass
class Keymap:
    id: int
    name: str
    method: int
    default: int
    base: int
    cents: int
    last: int                   # entries - 1
    size: int
    tables: list                # per velocity level 0-7: the table's offset in the bank
    body: int


@dataclass
class Program:
    id: int
    name: str
    layers: list = field(default_factory=list)   # dict(lo, hi, vlo, vhi, stereo, keymap)
    broken: bool = False


@dataclass
class Bank:
    index: int
    path: str
    data: bytes
    pool: int = 0
    samples: dict = field(default_factory=dict)
    keymaps: dict = field(default_factory=dict)
    programs: list = field(default_factory=list)
    notes: list = field(default_factory=list)
    ends: dict = field(default_factory=dict)       # (sample id, header) -> end word (exclusive)

    @property
    def name(self): return self.path.rsplit('/', 1)[-1]
    @property
    def folder(self): return self.path.rsplit('/', 1)[0] if '/' in self.path else ''


def parse_bank(index, path, d):
    bk = Bank(index, path, d)
    if d[:4] != b'PRAM' or len(d) < 36: bk.notes.append('not a PRAM bank'); return bk
    bk.pool = be32(d, 4)
    if not 32 <= bk.pool <= len(d): bk.notes.append('PCM pool outside the bank'); return bk
    o = 32
    while o + 10 <= bk.pool:
        n = bes32(d, o)
        if n >= 0: break
        end = o - n
        if end > len(d) or -n < 12: bk.notes.append('object list runs past the bank'); break
        h, ofs = be16(d, o + 4), be16(d, o + 8)
        name = d[o + 10:o + 10 + 16].split(b'\0')[0].decode('latin-1').rstrip()
        typ, oid = (h >> 10, h & 0x3FF) if h & 0x8000 else (h >> 8, h & 0xFF)
        body = o + 8 + ofs
        if body > end: o = end; continue
        if typ == T_SAMPLE and body + 12 <= end:
            nh, st = be16(d, body + 2) + 1, d[body + 6] & 1
            heads = []
            for k in range(nh):
                q = body + 4 + be16(d, body + 4) + 32 * k
                if q + 32 > end: break
                hd = Head(d[q], d[q + 1], s8(d[q + 2]), bes32(d, q + 8), bes32(d, q + 16), bes32(d, q + 20), be32(d, q + 28))
                heads.append(hd if hd.flags & 0x40 and hd.period and hd.start >= 0 else None)
            bk.samples[oid] = Sample(oid, name, bool(st) and len(heads) == 2 and all(heads), heads)
        elif typ == T_KEYMAP and body + 28 <= end:
            tables = [body + 12 + 2 * j + be16(d, body + 12 + 2 * j) for j in range(8)]
            bk.keymaps[oid] = Keymap(oid, name, be16(d, body + 2), be16(d, body + 0), s16be(d, body + 4), be16(d, body + 6),
                                     be16(d, body + 8), be16(d, body + 10), tables, body)
        elif typ == T_PROGRAM:
            pr = Program(oid, name)
            q, lyr = body, None
            while q < end:
                tag = d[q]
                if tag == 0: break
                n = seg_len(tag)
                if n is None or q + 1 + n > end: pr.broken = True; break
                if tag == 0x09:
                    v = d[q + 1 + 5]
                    lo_m, hi_m = (v >> 3) & 7, 7 - (v & 7)
                    lyr = dict(lo=d[q + 1 + 3], hi=d[q + 1 + 4], vlo=max(1, 16 * lo_m), vhi=16 * hi_m + 15,
                               stereo=bool(d[q + 1 + 8] & 0x20), keymap=None)
                    pr.layers.append(lyr)
                elif tag == 0x40 and lyr is not None and lyr['keymap'] is None:
                    lyr['keymap'] = be16(d, q + 1 + 11)
                q += 1 + n
            bk.programs.append(pr)
        o = end
    # Each loaded header's audio runs to the next loaded start above it, or the pool's end.
    pool_words = (len(d) - bk.pool) // 2
    starts = sorted({h.start for s in bk.samples.values() for h in s.heads if h})
    for s in bk.samples.values():
        for k, h in enumerate(s.heads):
            if h is None: continue
            i = bisect.bisect_right(starts, h.start)
            bk.ends[(s.id, k)] = min(starts[i] if i < len(starts) else pool_words, pool_words)
    return bk


def s16be(b, o): return struct.unpack_from('>h', b, o)[0]


def entry(bk, km, table, i):
    """(tuning cents, volume 0.5 dB, sample id, subsample) of keymap entry i in a table."""
    d, m, q = bk.data, km.method, table + i * km.size
    if q + km.size > len(d): return None
    tune = vol = 0
    if m & 0x10: tune = s16be(d, q); q += 2
    elif m & 0x08: tune = s8(d[q]); q += 1
    if m & 0x04: vol = s8(d[q]); q += 1
    sid = km.default
    if m & 0x02: sid = be16(d, q); q += 2
    ss = d[q] if m & 0x01 else 1
    return tune, vol, sid, ss


def sample_id(bk, s, k=None, side=None):
    base = f'{bk.index}/{s.id}'
    if s.stereo: return base + (side or '')
    return base + (f'.{k + 1}' if len(s.heads) > 1 else '')


def side_entries(bk):
    """Every playable channel: (id, sample, header index)."""
    for s in bk.samples.values():
        for k, h in enumerate(s.heads):
            if h is None or bk.ends[(s.id, k)] <= h.start: continue
            yield sample_id(bk, s, k, 'LR'[k] if s.stereo else None), s, k


def sample_rate(h): return snap_rate(h.period)


def loop(bk, s, k):
    h = s.heads[k]
    end = bk.ends[(s.id, k)]
    if h.flags & 0x80 or not h.start <= h.loop_start < end or h.loop_end < h.loop_start: return None
    # [loop start, sample end], inclusive (mpc2emu CR-10); banks packed with no gap sometimes store it one
    # past, which would reach the next sample: held to this one's last word.
    return h.loop_start - h.start, min(h.loop_end, end - 1) - h.start


def words(bk, s, k):
    """The header's audio as little-endian 16-bit words."""
    h = s.heads[k]
    a, b = bk.pool + 2 * h.start, bk.pool + 2 * bk.ends[(s.id, k)]
    raw = bk.data[a:b]
    return b''.join(raw[i + 1:i + 2] + raw[i:i + 1] for i in range(0, len(raw) - 1, 2))


def program_zones(bk, pr, notes=None):
    """A program's zones: per layer, its keymap's entries inside the layer's key and velocity windows, one
    zone per run of keys playing the same sample at the same level, either tracking (same tuning on every
    key) or fixed (the tuning cancelling the key: the drum-map idiom). Tune: the entry's cents. Level: the
    sample's and the entry's volume adjust (0.5 dB steps). A stereo sample plays as a pair on a stereo layer,
    its left side on a mono one. Samples and keymaps not in the bank (the K2000's ROM, another bank) are left
    out, and the program says so."""
    notes = set() if notes is None else notes
    out = []
    for ly in pr.layers:
        km = bk.keymaps.get(ly['keymap'])
        if km is None: notes.add('layers using keymaps not on the disc (ROM) left out'); continue
        if km.cents == 0: continue
        groups = []                                  # (vlo, vhi, table)
        for j in range(8):
            v0, v1 = max(1, 16 * j), 16 * j + 15
            if groups and groups[-1][2] == km.tables[j]: groups[-1] = (groups[-1][0], v1, km.tables[j])
            else: groups.append((v0, v1, km.tables[j]))
        for v0, v1, tab in groups:
            vlo, vhi = max(v0, ly['vlo']), min(v1, ly['vhi'])
            if vlo > vhi: continue
            run = None                               # the zone being widened, already in out
            for key in range(max(0, ly['lo']), min(127, ly['hi']) + 1):
                x = ((key - 12) * 100 - km.base) / km.cents
                i = int(math.floor(x + 0.5))
                e = entry(bk, km, tab, i) if 0 <= i <= km.last else None
                z = None
                if e and e[2]:
                    tune, vol, sid, ss = e
                    s = bk.samples.get(sid)
                    if s is None: notes.add('samples not on the disc (ROM or another bank) left out')
                    else:
                        k = 0 if s.stereo else ss - 1 if 1 <= ss <= len(s.heads) else 0
                        h = s.heads[k] if k < len(s.heads) else None
                        if h is not None and bk.ends[(s.id, k)] > h.start:
                            sid_s = sample_id(bk, s, k, 'L') + ('|' if s.stereo and ly['stereo'] else '')
                            db = (h.vol + vol) * 0.5
                            z = dict(id=sid_s, root=h.root, tune=tune, db=db)
                if z is None:
                    run = None; continue
                c = (key - z['root']) * 100 + z['tune']   # cents this key plays the sample at
                if run and run['id'] == z['id'] and run['root'] == z['root'] and run['db'] == z['db'] and run['hi'] == key - 1:
                    if run['mode'] in (None, 'track') and z['tune'] == run['tune']: run['mode'] = 'track'
                    elif run['mode'] in (None, 'fix') and c == run['c']: run['mode'] = 'fix'
                    else: run = None
                    if run:
                        run['hi'] = key; run['z']['hi'] = key
                        if run['mode'] == 'fix': run['z'].update(fix=True, tune=round(run['c'] / 100, 6))
                        continue
                lvl = round(10 ** (min(z['db'], MAX_LEVEL_DB) / 20), 6)
                run = dict(id=z['id'], root=z['root'], tune=z['tune'], db=z['db'], c=c, hi=key, mode=None,
                           z=dict(id=z['id'], lo=key, hi=key, vlo=vlo, vhi=vhi, key=z['root'], tune=round(z['tune'] / 100, 6),
                                  fix=False, lvl=lvl))
                out.append(run['z'])
    return out


class KrzImage:
    def __init__(self, path):
        self.path = path
        self.label = os.path.splitext(os.path.basename(path))[0]
        self.banks, self.notes = [], []
        with open(path, 'rb') as f: head = f.read(512)
        if head[:4] == b'PRAM':
            self.format = 'Kurzweil K2000 bank'
            with open(path, 'rb') as f: self.banks.append(parse_bank(1, os.path.basename(path), f.read()))
            return
        self.f = open(path, 'rb')
        self._fat(head)

    def read(self, at, n):
        self.f.seek(at); return self.f.read(n)

    def _fat(self, b):
        if b[510:512] != b'\x55\xaa' and not (b[3:7] == b'KMSI' or b[3:7] == b'KCDM'):
            raise ValueError('no FAT boot sector')
        bps, spc, rsvd, nfat, nroot = u16(b, 11), b[13], u16(b, 14), b[16], u16(b, 17)
        spf, total = u16(b, 22), u16(b, 19) or u32(b, 32)
        if bps not in (512, 1024, 2048) or spc == 0 or spc & (spc - 1) or nfat not in (1, 2) or nroot == 0 or spf == 0 or total == 0:
            raise ValueError('FAT boot sector out of range')
        self.bps, self.cb = bps, spc * bps
        self.root_at = (rsvd + nfat * spf) * bps
        self.data_at = self.root_at + ((nroot * 32 + bps - 1) // bps) * bps
        clusters = (total * bps - self.data_at) // self.cb
        self.fat12 = clusters < 4085
        if clusters >= 65525: raise ValueError('FAT32 is not a Kurzweil format')
        self.fat = self.read(rsvd * bps, spf * bps)
        self.nclusters = clusters + 2
        self.format = 'Kurzweil K2000 disc' + (' (KMSI)' if b[3:7] == b'KMSI' else '')
        found = []
        self._walk(self.read(self.root_at, nroot * 32), '', found, set())
        for path, c, size in found:
            data = self.file(c, size)
            if data is None: self.notes.append(f'{path}: clusters missing'); continue
            if data[:4] != b'PRAM': self.notes.append(f'{path}: not a PRAM bank'); continue
            self.banks.append(parse_bank(len(self.banks) + 1, path, data))
        if not self.banks: raise ValueError('FAT volume with no Kurzweil banks')

    def next_cluster(self, c):
        if self.fat12:
            v = u16(self.fat, c * 3 // 2) if c * 3 // 2 + 2 <= len(self.fat) else 0xFFF
            v = v >> 4 if c & 1 else v & 0xFFF
            return v if v < 0xFF0 else None
        if 2 * c + 2 > len(self.fat): return None
        v = u16(self.fat, 2 * c)
        return v if v < 0xFFF0 else None

    def chain(self, c):
        out, seen = [], set()
        while c is not None and 2 <= c < self.nclusters and c not in seen:
            seen.add(c); out.append(c); c = self.next_cluster(c)
        return out

    def file(self, c, size):
        ch = self.chain(c)
        if len(ch) * self.cb < size: return None
        data = b''.join(self.read(self.data_at + (x - 2) * self.cb, self.cb) for x in ch[:-(-size // self.cb)])
        return data[:size] if len(data) >= size else None

    def _walk(self, entries, path, out, seen):
        for k in range(len(entries) // 32):
            e = entries[32 * k:32 * k + 32]
            if e[0] == 0: break
            if e[0] == 0xE5 or e[11] == 0x0F or e[11] & 8: continue
            base = e[:8].decode('latin-1').rstrip()
            if e[0] == 0x05: base = '\xe5' + base[1:]
            ext = e[8:11].decode('latin-1').rstrip()
            name = base + ('.' + ext if ext else '')
            if name in ('.', '..'): continue
            c, size = u16(e, 26), u32(e, 28)
            if e[11] & 0x10:
                if c in seen: continue
                seen.add(c)
                self._walk(b''.join(self.read(self.data_at + (x - 2) * self.cb, self.cb) for x in self.chain(c)), path + name + '/', out, seen)
            elif ('.' + ext.upper()) in EXTS and size >= 36:
                out.append((path + name, c, size))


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
        print(f'{bk.path}  ({len(bk.samples)} samples, {len(bk.keymaps)} keymaps, {len(bk.programs)} programs)')
        for n in bk.notes: print('  note:', n)
        for sid, s, k in side_entries(bk):
            h = s.heads[k]
            print(f'  {sid:<12} {s.name:<16} {sample_rate(h):>6} Hz root {note(h.root):<4} {bk.ends[(s.id, k)] - h.start:>8} words  loop {loop(bk, s, k)}')
        for pr in bk.programs:
            ns = set(); zs = program_zones(bk, pr, ns)
            print(f'  P{pr.id:<4} {pr.name:<16} {len(pr.layers)} layers, {len(zs)} zones' + (f'  ({"; ".join(sorted(ns))})' if ns else ''))


def cmd_wav(img, outdir):
    os.makedirs(outdir, exist_ok=True); n = 0
    for bk in img.banks:
        for s in bk.samples.values():
            ks = [k for k, h in enumerate(s.heads) if h and bk.ends[(s.id, k)] > h.start]
            if s.stereo and len(ks) == 2:
                l, r = words(bk, s, 0), words(bk, s, 1)
                m = min(len(l), len(r)) // 2
                pcm = b''.join(l[2 * i:2 * i + 2] + r[2 * i:2 * i + 2] for i in range(m))
                parts = [(pcm, 2, sample_id(bk, s, 0))]
            else: parts = [(words(bk, s, k), 1, sample_id(bk, s, k)) for k in ks]
            for pcm, ch, sid in parts:
                fn = sid.replace('/', '-') + ' ' + ''.join(c if c.isalnum() or c in ' -_.#' else '_' for c in s.name) + '.wav'
                write_wav(os.path.join(outdir, fn), pcm, sample_rate(s.heads[ks[0]]), ch); n += 1
    print(f'{n} sample(s) exported to {outdir}')


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('ls'); a.add_argument('image')
    a = sp.add_parser('wav'); a.add_argument('image'); a.add_argument('outdir')
    args = ap.parse_args(argv)
    try: img = KrzImage(args.image)
    except ValueError as e: sys.exit(f'error: {e}')
    cmd_ls(img) if args.cmd == 'ls' else cmd_wav(img, args.outdir)


if __name__ == '__main__':
    main()
