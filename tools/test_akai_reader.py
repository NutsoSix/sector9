"""Round-trip tests: build synthetic Akai images byte by byte, then read them with akai_reader.
These check the reader against the documented layout; they are not a substitute for real disks."""
import os, struct, sys, tempfile, wave, math
sys.path.insert(0, os.path.dirname(__file__))
import akai_reader as ar

def an(s):  # ASCII -> Akai charset, 12 chars
    m = {' ': 10, '#': 37, '+': 38, '-': 39, '.': 40}
    out = [c - 48 if 48 <= c <= 57 else c - 65 + 11 if 65 <= c <= 90 else m.get(chr(c), 10) for c in s.upper().encode()]
    return bytes((out + [10] * 12)[:12])

def sample_file(name, rate, frames, loop=None, s3000=False, root=60, dwell=9999):
    h = bytearray(192 if s3000 else 150)
    h[0], h[1], h[2] = 3, 1, root
    h[3:15] = an(name)
    struct.pack_into('<III', h, 26, frames, 0, frames)
    if loop:
        h[16] = 1
        at, ln = loop
        struct.pack_into('<IHIH', h, 38, at, 0, ln, dwell)
    struct.pack_into('<H', h, 138, rate)
    pcm = b''.join(struct.pack('<h', int(12000 * math.sin(i / 7))) for i in range(frames))
    return bytes(h) + pcm, pcm

def program_file(name, groups):
    h = bytearray(150); h[0] = 1; h[3:15] = an(name); h[42] = len(groups)
    for lo, hi, sname in groups:
        k = bytearray(150); k[0] = 2; k[3], k[4] = lo, hi; k[34:46] = an(sname)
        for z in range(1, 4): k[34 + 24 * z:46 + 24 * z] = bytes(12)
        h += k
    return bytes(h)

def entry(name, ftype, size, start):
    return an(name) + bytes([0x20] * 4) + bytes([ftype]) + size.to_bytes(3, 'little') + start.to_bytes(2, 'little') + b'\x28\x04'

def place(img, fat, files, bsize, first, base=0):
    """Write files into consecutive blocks, chained through fat. Returns directory entries."""
    ents, blk = b'', first
    for name, ftype, data in files:
        n = -(-len(data) // bsize)
        for i in range(n):
            o = (base + blk + i) * bsize
            img[o:o + bsize] = data[i * bsize:(i + 1) * bsize].ljust(bsize, b'\0')
            fat[blk + i] = blk + i + 1 if i < n - 1 else ar.FAT_FILE_END
        ents += entry(name, ftype, len(data), blk); blk += n
    return ents, blk

def build_floppy(path, files):
    img = bytearray(ar.FLH_BLOCKS * ar.FL_BLOCK); fat = [0] * ar.FLH_BLOCKS
    for i in range(5): fat[i] = ar.FAT_SYS
    ents, _ = place(img, fat, files, ar.FL_BLOCK, 5)
    img[0:len(ents)] = ents
    for i, v in enumerate(fat): struct.pack_into('<H', img, 0x600 + 2 * i, v)
    lbl = 0x600 + 2 * ar.FLH_BLOCKS
    img[lbl:lbl + 12] = an('DRUMS 1'); struct.pack_into('<H', img, lbl + 14, 0x0428)
    open(path, 'wb').write(img)

def build_hd(path, parts, table=True, drop=()):
    """parts: list of (size_blocks, [(volname, voltype, files)]). drop: partition indexes left blank."""
    img = bytearray(sum(p[0] for p in parts) * ar.HD_BLOCK); base = 0
    for pi, (size, vols) in enumerate(parts):
        if pi in drop: base += size; continue
        head = bytearray(3 * ar.HD_BLOCK); fat = [0] * size
        for i in range(3): fat[i] = ar.FAT_SYS
        struct.pack_into('<H', head, 0, size)
        for i in range(98): struct.pack_into('<H', head, 2 + 2 * i, (i * 3333) & 0xFFFF)
        struct.pack_into('<HH', head, 0xC6, (size + 47573) & 0xFFFF, 47)
        if pi == 0 and table:
            head[ar.OFF_PART_TABLE] = len(parts)
            struct.pack_into('<%dH' % (len(parts) + 1), head, ar.OFF_PART_TABLE + 2, *[p[0] for p in parts], sum(p[0] for p in parts))
        nxt = 3
        for vi, (vname, vtype, files) in enumerate(vols):
            dblocks = 2 if vtype == 3 else 1
            dstart = nxt; nxt += dblocks
            fat[dstart] = dstart + 1 if dblocks == 2 else ar.FAT_SYS
            if dblocks == 2: fat[dstart + 1] = ar.FAT_END_S3000_DIR
            ents, nxt = place(img, fat, files, ar.HD_BLOCK, nxt, base)
            o = (base + dstart) * ar.HD_BLOCK
            img[o:o + len(ents)] = ents
            e = ar.OFF_PART_VOLS + 16 * vi
            head[e:e + 12] = an(vname); head[e + 12] = vtype; head[e + 13] = vi + 1
            struct.pack_into('<H', head, e + 14, dstart)
        for i, v in enumerate(fat): struct.pack_into('<H', head, ar.OFF_PART_FAT + 2 * i, v)
        img[base * ar.HD_BLOCK:(base + 3) * ar.HD_BLOCK] = head
        base += size
    open(path, 'wb').write(img)

def smpl_loops(path):
    d = open(path, 'rb').read(); i = d.index(b'smpl')
    n = struct.unpack_from('<I', d, i + 8 + 28)[0]
    return [struct.unpack_from('<II', d, i + 8 + 36 + 24 * k + 8) for k in range(n)]

def run():
    tmp = tempfile.mkdtemp(); ok = 0
    def check(c, msg):
        nonlocal ok
        if not c: raise AssertionError(msg)
        ok += 1

    # 1. HD floppy, S1000, one looped sample spanning many blocks + a program
    kick, kick_pcm = sample_file('KICK S950', 32000, 3000)
    pad, pad_pcm = sample_file('PAD-C3', 44100, 9000, loop=(8000, 4000))
    prog = program_file('DRUM KIT', [(36, 36, 'KICK S950'), (48, 72, 'PAD-C3')])
    fl = os.path.join(tmp, 'fl.img')
    build_floppy(fl, [('KICK S950', ord('s'), kick), ('PAD-C3', ord('s'), pad), ('DRUM KIT', ord('p'), prog)])
    img = ar.AkaiImage(fl)
    v = img.partitions[0].volumes[0]
    check(img.kind.startswith('floppy, high'), 'floppy detected')
    check(v.name == 'DRUMS 1' and v.type == 'S1000', f'volume label {v.name} {v.type}')
    check([f.fullname for f in v.files] == ['KICK S950.S', 'PAD-C3.S', 'DRUM KIT.P'], 'file list')
    p, _, f = img.find('A/DRUMS 1/PAD-C3.S')
    s = ar.parse_sample(img.read_file(p, f), f.type)
    check(s.rate == 44100 and s.frames == 9000 and s.pcm == pad_pcm, 'sample data across blocks')
    check(s.loops == [(4000, 8000, 4000, 9999)], f'loop {s.loops}')
    name, groups = ar.parse_program(img.read_file(*img.find('A/DRUMS 1/DRUM KIT.P')[::2]), ord('p'))
    check(name == 'DRUM KIT' and groups == [(36, 36, ['KICK S950']), (48, 72, ['PAD-C3'])], f'program {groups}')
    out = os.path.join(tmp, 'out'); ar.cmd_export(img, out)
    w = os.path.join(out, 'A', 'DRUMS_1', 'PAD-C3.wav')
    with wave.open(w) as wf:
        check(wf.getframerate() == 44100 and wf.getnframes() == 9000 and wf.readframes(9000) == pad_pcm, 'wav audio')
    check(smpl_loops(w) == [(4000, 8000)], f'wav loop {smpl_loops(w)}')

    # 2. hard disk: partition A S1000 volume, partition B S3000 volume (2-block directory)
    s3, s3_pcm = sample_file('CHOIR 760', 22050, 20000, loop=(19000, 6000), s3000=True)
    hd = os.path.join(tmp, 'hd.iso')
    build_hd(hd, [(40, [('BREAKS', 1, [('AMEN 1', ord('s'), kick)]), ('PADS', 1, [('PAD-C3', ord('s'), pad)])]),
                  (30, [('VOX', 3, [('CHOIR 760', ord('s') | 0x80, s3)])])])
    img = ar.AkaiImage(hd)
    check([p.letter for p in img.partitions] == ['A', 'B'], 'two partitions')
    check([v.name for v in img.partitions[0].volumes] == ['BREAKS', 'PADS'], 'volumes in A')
    vb = img.partitions[1].volumes[0]
    check(vb.type == 'S3000' and vb.files[0].fullname == 'CHOIR 760.S3', f'S3000 volume {vb}')
    p, _, f = img.find('B/VOX/CHOIR 760')
    s = ar.parse_sample(img.read_file(p, f), f.type)
    check(s.pcm == s3_pcm and s.rate == 22050 and s.loops == [(13000, 19000, 6000, 9999)], 'S3000 sample')

    # 3. samplerdisc cross-check: deleted (type 0) volume, loop end past the data, timed loop,
    #    displaced data, partitions from the table, a stale header copy in free space, a missing partition
    over, over_pcm = sample_file('STR LONG', 44100, 5000, loop=(5003, 2000))
    timed, _ = sample_file('BELL', 44100, 4000, loop=(3000, 1000), dwell=250)
    cd = os.path.join(tmp, 'cd.iso')
    build_hd(cd, [(40, [('LIVE', 1, [('STR LONG', ord('s'), over), ('BELL', ord('s'), timed)]),
                        ('GONE', 0, [('PAD-C3', ord('s'), pad)])]),
                  (30, [('VOX', 3, [('CHOIR 760', ord('s') | 0x80, s3)])]),
                  (30, [('LAST', 1, [('AMEN 1', ord('s'), kick)])])], drop=(1,))
    raw = bytearray(open(cd, 'rb').read())
    raw[30 * 8192:31 * 8192] = raw[:8192]                 # stale copy of A's header in A's free space
    open(cd, 'wb').write(raw)
    img = ar.AkaiImage(cd)
    check([p.letter for p in img.partitions] == ['A', 'C'] and img.missing == ['B'] and img.declared == 3,
          f'partitions placed by the table, B reported missing: {[p.letter for p in img.partitions]} {img.missing}')
    check([(v.name, v.type) for v in img.partitions[0].volumes] == [('LIVE', 'S1000'), ('GONE', 'deleted')], 'type-0 volume kept')
    p, _, f = img.find('A/LIVE/STR LONG')
    s = ar.parse_sample(img.read_file(p, f), f.type)
    check(s.loops == [(3003, 4999, 2000, 9999)], f'loop start from declared end, end clamped: {s.loops}')
    out = os.path.join(tmp, 'cdout'); ar.cmd_export(img, out)
    check(smpl_loops(os.path.join(out, 'A', 'LIVE', 'BELL.wav')) == [], 'timed loop not written as a sustain loop')
    try: ar.parse_sample(pad[:-2], ord('s')); check(False, 'size mismatch refused')
    except ValueError: check(True, '')
    try: ar.parse_sample(bytes(2) + pad[2:], ord('s')); check(False, 'non-header refused')
    except ValueError: check(True, '')

    # 4. not an Akai image
    junk = os.path.join(tmp, 'junk.img'); open(junk, 'wb').write(os.urandom(3 * 8192 * 4))
    try: ar.AkaiImage(junk); check(False, 'junk rejected')
    except ValueError: check(True, '')
    print(f'{ok} checks passed')

if __name__ == '__main__':
    run()
