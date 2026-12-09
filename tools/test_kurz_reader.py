"""Round-trip tests for kurz_reader on synthetic Kurzweil discs and a bare bank. Not a substitute for real
discs (the reader is also checked on two Kurzweil CD-ROMs: README)."""
import os, struct, sys, tempfile
sys.path.insert(0, os.path.dirname(__file__))
import kurz_reader as kr


def words(n, seed):
    return [((i * seed) % 20000) - 10000 for i in range(n)]


def obj(typ, oid, name, body):
    """One object: negative length, hash, size, name offset, the name, the body (even length)."""
    nm = name.encode('latin-1') + b'\0'
    nm += bytes(len(nm) & 1)
    body = bytes(body) + bytes(len(body) & 1)
    rec = struct.pack('>HHH', 0x8000 | typ << 10 | oid, len(body), 2 + len(nm)) + nm + body
    return struct.pack('>i', -(4 + len(rec))) + rec


def sample_obj(sid, name, heads, stereo=False):
    """heads: (root, flags, vol, start, loop start, end, rate) per header; flags 0x40 loaded, 0x80 one-shot."""
    b = struct.pack('>HHHBB', sid, len(heads) - 1, 8, 1 if stereo else 0, 0) + bytes(4)
    for root, fl, vol, st, ls, end, rate in heads:
        b += struct.pack('>BBbbHHiiiiHHI', root, fl, vol, vol, 0, 0, st, st, ls, end, 8, 0, round(1e9 / rate))
    return obj(kr.T_SAMPLE, sid, name, b)


def keymap_obj(kid, name, method, tables, default=0):
    """tables: per velocity level 0-7 an index into a list of distinct tables; each table 128 entries of
    (tune cents, vol, sample, subsample), written as the method asks."""
    tables = [tuple(t) for t in tables]
    distinct = list(dict.fromkeys(tables))
    size = (2 if method & 0x10 else 1 if method & 8 else 0) + (1 if method & 4 else 0) + (2 if method & 2 else 0) + (1 if method & 1 else 0)
    hdr = struct.pack('>HHhHHH', default, method, 0, 100, 127, size)
    offs = b''
    for j, t in enumerate(tables):
        offs += struct.pack('>H', 28 + 128 * size * distinct.index(t) - (12 + 2 * j))
    body = hdr + offs
    for t in distinct:
        for e in t:
            tune, vol, sid, ss = e
            if method & 0x10: body += struct.pack('>h', tune)
            elif method & 8: body += struct.pack('>b', tune)
            if method & 4: body += struct.pack('>b', vol)
            if method & 2: body += struct.pack('>H', sid)
            if method & 1: body += bytes([ss])
    return obj(kr.T_KEYMAP, kid, name, body)


def env_seg(loop, stages):
    """An ENV segment: the loop flag, then seven (level %, time byte) stages."""
    return bytes([loop]) + b''.join(bytes([lv & 0xFF, tb]) for lv, tb in stages)


def program_obj(pid, name, layers):
    """layers: (lo, hi, low mark, high mark, stereo, keymap id[, ENV segment[, natural[, (F4 AMP adjust, veltrk)]]])."""
    b = bytes([0x08]) + bytes(15)
    for layer in layers:
        lo, hi, lm, hm, st, km = layer[:6]
        env = layer[6] if len(layer) > 6 else None
        natural = layer[7] if len(layer) > 7 else False
        amp = layer[8] if len(layer) > 8 else None
        ly = bytearray(15); ly[3], ly[4], ly[5], ly[8] = lo, hi, lm << 3 | (7 - hm), 0x20 if st else 0
        cal = bytearray(31); struct.pack_into('>H', cal, 11, km); struct.pack_into('>H', cal, 7, km)
        enc = bytearray(15); enc[1] = 1 if natural else 0
        b += bytes([0x09]) + ly + bytes([0x10]) + bytes(7) + bytes([0x40]) + cal + bytes([0x20]) + enc
        if env is not None: b += bytes([0x21]) + env + bytes([0x22]) + bytes(15)
        if amp is not None:
            f4 = bytearray(15); f4[1], f4[4] = amp[0] & 0xFF, amp[1] & 0xFF
            if len(amp) > 2: f4[14] = (amp[2] & 0x0F) << 4 | 0x04
            b += bytes([0x50]) + bytes(15) + bytes([0x53]) + f4
    return obj(kr.T_PROGRAM, pid, name, b + b'\0\0')


def table(fn):
    return [fn(i + 12) for i in range(128)]


W = dict(mono=words(3000, 7), sl=words(2000, 11), sr=words(2000, 13), m1=words(800, 3), m2=words(600, 17))


def bank():
    """Samples: 200 mono looped (root C4, -3 dB), 201 stereo one-shot, 202 two mono headers (the second not
    loaded... and a third), 203 a header past the pool. Keymaps: 100 tracking 200 below C4 / stereo 201
    above, 101 a drum map (tuning cancels the key) with a louder upper velocity table, 102 i8 tuning and a
    volume per entry, 103 names sample 999 (ROM). Programs: 1 one layer, 2 stereo layer + a ROM keymap
    layer, 3 the drum map in velocity marks 2-7, 4 a layer of keymap 103."""
    pool = []
    def put(ws): pool.append(ws); return sum(len(p) for p in pool[:-1])
    a0 = put(W['mono']); a1 = put(W['sl']); a2 = put(W['sr']); a3 = put(W['m1']); a4 = put(W['m2'])
    objs = [
        sample_obj(200, 'Mono Loop', [(60, 0x40, -6, a0, a0 + 1000, a0 + 2999, 44100)]),
        sample_obj(201, 'Stereo', [(48, 0xC0, 0, a1, a1 + 1999, a1 + 1999, 48000), (48, 0xC0, 0, a2, a2 + 1999, a2 + 1999, 48000)], stereo=True),
        sample_obj(202, 'Two Hits', [(36, 0xC0, 0, a3, a3, a3, 32000), (38, 0x00, 0, a4, a4, a4, 32000), (40, 0xC0, 4, a4, a4, a4, 22050)]),
        sample_obj(203, 'Gone', [(60, 0xC0, 0, 999999, 999999, 999999, 44100)]),
        keymap_obj(100, 'Track', 0x13, [table(lambda k: (0, 0, 200 if k < 60 else 201, 1))] * 8),
        keymap_obj(101, 'Drums', 0x13, [table(lambda k: ((36 - k) * 100 + 5 if k <= 37 else 0, 0, 202 if k <= 37 else 0, 1 if k <= 36 else 2))] * 4
                   + [table(lambda k: ((36 - k) * 100 + 5 if k <= 37 else 0, 0, 202 if k <= 37 else 0, 1 if k <= 36 else 3))] * 4),
        keymap_obj(102, 'Small', 0x0F, [table(lambda k: (-20, 6, 200, 1))] * 8),
        keymap_obj(103, 'Rom', 0x03, [table(lambda k: (0, 0, 999, 1))] * 8),
        program_obj(1, 'One Layer', [(0, 127, 0, 7, False, 100, env_seg(0, [(100, 13), (0, 0), (0, 0), (50, 53), (0, 28), (0, 0), (0, 0)]), False, (6, 35, -3))]),
        program_obj(2, 'Stereo Pair', [(60, 72, 0, 7, True, 100), (0, 127, 0, 7, False, 5)]),
        program_obj(3, 'Drum Kit', [(30, 40, 2, 7, False, 101, env_seg(0, [(100, 0), (0, 0), (0, 0), (0, 40), (0, 3), (0, 0), (0, 0)]), True)]),
        program_obj(4, 'Small Map', [(60, 61, 0, 7, False, 102, env_seg(1, [(50, 3), (0, 0), (0, 0), (0, 0), (-20, 4), (0, 103), (0, 0)]))]),
        program_obj(5, 'Rom Only', [(0, 127, 0, 7, False, 103)]),
    ]
    head = b''.join(objs) + struct.pack('>i', 0)
    osize = 32 + len(head)
    out = b'PRAM' + struct.pack('>I', osize) + bytes(24) + head
    return out + b''.join(struct.pack(f'>{len(p)}h', *p) for p in pool)


def fat_disc(files, fat12=False, oem=b'KMSI    ', spc=1):
    """files: (path, data). A FAT12 floppy (1.44 MB) or a FAT16 volume just past FAT12's cluster limit; the
    first file is written fragmented (its clusters in two runs with a gap)."""
    bps, rsvd, nfat, nroot = 512, 1, 2, 512
    total = 2880 if fat12 else 4200 * spc + 64
    clusters = total // spc
    spf = (clusters * 3 // 2 + bps) // bps if fat12 else (clusters * 2 + bps) // bps
    data_at = (rsvd + nfat * spf) * bps + nroot * 32
    img = bytearray(total * bps)
    b = img
    b[0:3] = b'\xeb\x3c\x90'; b[3:11] = oem
    struct.pack_into('<HBHBHHBH', b, 11, bps, spc, rsvd, nfat, nroot, total if total < 65536 else 0, 0xF8, spf)
    struct.pack_into('<I', b, 32, total if total >= 65536 else 0)
    b[510:512] = b'\x55\xaa'
    fat = {}
    nxt = [2]
    def alloc(n, gap=False):
        cs = []
        for i in range(n):
            if gap and i == n // 2: nxt[0] += 3
            cs.append(nxt[0]); nxt[0] += 1
        for x, y in zip(cs, cs[1:] + [None]): fat[x] = y if y else 0xFFFF
        return cs
    cb = spc * bps
    def write(cs, data):
        for i, c in enumerate(cs):
            chunk = data[i * cb:(i + 1) * cb]
            img[data_at + (c - 2) * cb:data_at + (c - 2) * cb + len(chunk)] = chunk
    def dirent(name, attr, c, size):
        base, _, ext = name.partition('.')
        e = bytearray(32); e[0:8] = base.upper().ljust(8).encode(); e[8:11] = ext.upper().ljust(3).encode(); e[11] = attr
        struct.pack_into('<HI', e, 26, c, size); return e
    root, subs = bytearray(), {}
    for k, (path, data) in enumerate(files):
        cs = alloc(max(1, -(-len(data) // cb)), gap=(k == 0))
        write(cs, data)
        if '/' in path:
            d, fn = path.split('/', 1); subs.setdefault(d, bytearray()).extend(dirent(fn, 0x20, cs[0], len(data)))
        else: root += dirent(path, 0x20, cs[0], len(data))
    root += dirent('VOLUME', 0x08, 0, 0)
    root += bytes([0xE5]) + dirent('DELETED.KRZ', 0x20, 2, 100)[1:]
    for d, ents in subs.items():
        body = dirent('.', 0x10, 0, 0) + dirent('..', 0x10, 0, 0) + ents
        cs = alloc(max(1, -(-len(body) // cb)))
        body[26:28] = struct.pack('<H', cs[0])
        write(cs, bytes(body)); root += dirent(d, 0x10, cs[0], 0)
    at = rsvd * bps
    img[(rsvd + nfat * spf) * bps:(rsvd + nfat * spf) * bps + len(root)] = root
    for f in range(nfat):
        base = at + f * spf * bps
        if fat12:
            vals = {0: 0xFF8, 1: 0xFFF, **{c: (v & 0xFFF) for c, v in fat.items()}}
            for c, v in vals.items():
                o = base + c * 3 // 2
                if c & 1: img[o] = (img[o] & 0x0F) | (v << 4 & 0xF0); img[o + 1] = v >> 4 & 0xFF
                else: img[o] = v & 0xFF; img[o + 1] = (img[o + 1] & 0xF0) | (v >> 8 & 0x0F)
        else:
            struct.pack_into('<HH', img, base, 0xFFF8, 0xFFFF)
            for c, v in fat.items(): struct.pack_into('<H', img, base + 2 * c, v)
    return bytes(img)


def to_bin(data):
    """A raw CD .bin: 2352-byte Mode 1 sectors (sync, header, 2048 bytes of data, 288 of EDC / ECC left zero)."""
    data += bytes(-len(data) % 2048)
    sync = bytes([0]) + bytes([255]) * 10 + bytes([0])
    return b''.join(sync + bytes([0, 2, i & 0xFF, 1]) + data[i * 2048:(i + 1) * 2048] + bytes(288) for i in range(len(data) // 2048))


def build():
    """(KMSI FAT16 disc, DOS FAT12 floppy, bare bank, the disc as a raw CD .bin)."""
    bk = bank()
    other = b'PRAM' + struct.pack('>I', 36) + bytes(24) + struct.pack('>i', 0)
    disc = fat_disc([('BANKS/DEMO.KRZ', bk), ('README.TXT', b'not a bank'), ('EMPTY.K25', other), ('NOTBANK.KRZ', b'x' * 64)])
    floppy = fat_disc([('DEMO.KRZ', bk)], fat12=True, oem=b'MSDOS5.0')
    return disc, floppy, bk, to_bin(disc)


ok = 0
def check(cond, what):
    global ok
    if not cond: raise AssertionError(what)
    ok += 1


def run():
    disc, floppy, bk, raw = build()
    tmp = tempfile.mkdtemp()
    paths = {}
    for nm, data in (('disc.iso', disc), ('floppy.img', floppy), ('demo.krz', bk), ('disc.bin', raw)):
        paths[nm] = os.path.join(tmp, nm); open(paths[nm], 'wb').write(data)
    d = kr.KrzImage(paths['disc.iso'])
    check(d.format == 'Kurzweil K2000 disc (KMSI)' and not d.fat12, 'FAT16 KMSI disc')
    check([b.path for b in d.banks] == ['EMPTY.K25', 'BANKS/DEMO.KRZ'], 'banks in folders, in directory order, by extension; deleted entries and volume labels skipped')
    check(any('NOTBANK.KRZ: not a PRAM bank' in n for n in d.notes), 'a .KRZ that is no bank is noted')
    f = kr.KrzImage(paths['floppy.img'])
    check(f.fat12 and f.format == 'Kurzweil K2000 disc' and len(f.banks) == 1, 'FAT12 DOS floppy')
    bare = kr.KrzImage(paths['demo.krz'])
    check(bare.format == 'Kurzweil K2000 bank' and len(bare.banks) == 1, 'a bare bank')
    rb = kr.KrzImage(paths['disc.bin'])
    check(rb.format == 'Kurzweil K2000 disc (KMSI) (CD .bin)' and [x.path for x in rb.banks] == [x.path for x in d.banks], 'a raw CD .bin read through its sectors')
    for img in (d, f, bare, rb):
        check(img.banks[-1].data == bk, 'bank bytes through a fragmented cluster chain')
    b = d.banks[1]
    check(sorted(b.samples) == [200, 201, 202, 203] and sorted(b.keymaps) == [100, 101, 102, 103] and [p.name for p in b.programs] ==
          ['One Layer', 'Stereo Pair', 'Drum Kit', 'Small Map', 'Rom Only'], 'objects')
    ch = [(i, s.id, k) for i, s, k in kr.side_entries(b)]
    check([c[0] for c in ch] == ['2/200', '2/201L', '2/201R', '2/202.1', '2/202.3'], 'channels: stereo sides, multi-header samples, unloaded / outside ones left out')
    s200, s201, s202 = b.samples[200], b.samples[201], b.samples[202]
    check(kr.words(b, s200, 0) == struct.pack('<3000h', *W['mono']), 'mono words')
    check(kr.words(b, s201, 0) == struct.pack('<2000h', *W['sl']) and kr.words(b, s201, 1) == struct.pack('<2000h', *W['sr']), 'stereo planar')
    check(kr.words(b, s202, 0) == struct.pack('<800h', *W['m1']) and kr.words(b, s202, 2) == struct.pack('<600h', *W['m2']), 'a header runs to the next start')
    check(kr.loop(b, s200, 0) == (1000, 2999) and kr.loop(b, s201, 0) is None, 'loop [start, end] inclusive; one-shot none')
    check(kr.sample_rate(s200.heads[0]) == 44100 and kr.sample_rate(s201.heads[0]) == 48000 and kr.sample_rate(s202.heads[2]) == 22050, 'rates snapped')
    z1 = kr.program_zones(b, b.programs[0])
    check([(z['id'], z['lo'], z['hi'], z['key'], z['fix']) for z in z1] == [('2/200', 12, 59, 60, False), ('2/201L', 60, 127, 48, False)],
          'a tracking map: one zone per run, the sample root; entry i is key i + 12, so keys 0-11 are silent')
    check(z1[0]['lvl'] == round(10 ** (3 / 20), 6) and z1[1]['lvl'] == round(10 ** (6 / 20), 6) and z1[0]['vel'] == 35,
          'the sample volume adjust (0.5 dB steps) plus the layer F4 AMP Adjust (+6 dB); its VelTrk (35 dB)')
    check(kr.program_zones(b, b.programs[2])[0]['vel'] is None, 'no F4 AMP segment: no velocity response of its own')
    check(z1[0]['pan'] == round(-3 / 7, 6) and z1[1]['pan'] == 0.0, 'pan from the F4 AMP nibble (-3 of 7) on a mono sample; a stereo one stays centred')
    ns = set(); z2 = kr.program_zones(b, b.programs[1], ns)
    check([(z['id'], z['lo'], z['hi']) for z in z2] == [('2/201L|', 60, 72)] and ns == {'layers using keymaps not on the disc (ROM) left out'},
          'stereo layer plays the joined pair; a ROM keymap noted')
    r201 = b.ends[(201, 1)]; b.ends[(201, 1)] = b.samples[201].heads[1].start      # a damaged right channel
    check([z['id'] for z in kr.program_zones(b, b.programs[1])] == ['2/201L'], 'a stereo layer whose right channel is empty plays the left alone')
    b.ends[(201, 1)] = r201
    z3 = kr.program_zones(b, b.programs[2])
    got = [(z['id'], z['lo'], z['hi'], z['vlo'], z['vhi'], z['fix'], z['tune']) for z in z3]
    check(got == [('2/202.1', 30, 36, 32, 63, True, 0.05), ('2/202.1', 30, 36, 64, 127, True, 0.05), ('2/202.3', 37, 37, 64, 127, False, -0.95)],
          'drum map: the tuning cancels the key (fixed, +5 cents); velocity tables; the layer\'s marks; subsample 2 not loaded')
    check(z3[2]['key'] == 40 and z3[2]['lvl'] == round(10 ** (2 / 20), 6), 'a header\'s own root and volume')
    z4 = kr.program_zones(b, b.programs[3])
    g50 = 10 ** (-18.07 / 20)
    check([(z['lo'], z['hi'], z['tune'], z['lvl']) for z in z4] == [(60, 61, -0.2, round(g50, 6))],
          'i8 tuning and the entry volume (-6 + 6 half-dB); an envelope peaking at 50 % lowers the level (-18.07 dB, the measured curve)')
    e1 = z1[0]['env']
    check(e1['a'] == 0.2 and e1['h'] == 0 and abs(e1['s'] - round(g50, 6)) < 1e-6 and e1['r'] == 0.5
          and abs(e1['d'] - round(kr.engine_decay(1.0, g50), 6)) < 1e-9 and e1['d'] > 1.0, 'amp envelope: attack, decay to 50 % (engine time), release')
    check(all(z['env'] is None for z in z3), 'a Natural layer keeps the keys pad ENV')
    ns = set(); z4b = kr.program_zones(b, b.programs[3], ns)
    check(z4b[0]['env'] == dict(a=0.0, h=0.0, d=0.0, s=1.0, r=0.02) and ns == {'amp envelope loops not played'},
          'unused stages hold the level; release stops at the stage reaching 0; a looping envelope noted')
    check(z2[0]['env'] is None, 'no ENV segment, no envelope')
    check(kr.env_time(3) == 0 and abs(kr.env_time(103) - 2.0) < 1e-9 and abs(kr.env_time(255) - 60.0) < 1e-9 and kr.level_gain(0) == 0
          and abs(kr.level_gain(100) - 1) < 1e-12, 'time grid and level curve ends')
    ns = set()
    check(kr.program_zones(b, b.programs[4], ns) == [] and ns == {'samples not on the disc (ROM or another bank) left out'}, 'ROM samples left out, noted')
    out = os.path.join(tmp, 'wav'); kr.cmd_wav(d, out)
    check(len(os.listdir(out)) == 4, 'WAV export: stereo joined')
    for bad in (os.path.join(os.path.dirname(__file__), 'kurz_reader.py'),):
        try: kr.KrzImage(bad); check(False, 'non-FAT file refused')
        except ValueError: check(True, '')
    print(f'{ok} checks passed')


if __name__ == '__main__':
    run()
