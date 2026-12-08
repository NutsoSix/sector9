"""Round-trip tests: build synthetic S-7xx images byte by byte, then read them with roland_reader.
They check the reader against the documented layout; they are not a substitute for real disks."""
import os, struct, sys, tempfile, wave
sys.path.insert(0, os.path.dirname(__file__))
import roland_reader as rr

B = rr.BLOCK

def audio(n, seed): return [((i * (7 + seed)) % 400 - 200) * 50 for i in range(n)]

def record(name, frames, loop, mode, rate_code, root, first=0, count=0):
    r = bytearray(48); r[:16] = name.ljust(16).encode('latin-1')
    ls, le = loop
    for k, v in enumerate((0, ls, le, frames - 5, frames - 1)): struct.pack_into('<I', r, 0x10 + 4 * k, v << 8)
    struct.pack_into('<HH', r, 0x28, first, count)
    r[0x24], r[0x2C], r[0x2D] = mode, rate_code, root
    return r

def build_hd(samples):
    """samples: list of (name, frames, loop, mode, rate_code, root, clusters_override, scatter)"""
    nclu = sum(-(-2 * s[1] // rr.CLUSTER) + 3 for s in samples) + 4
    fs_blocks = rr.HD['data'] + nclu * 18
    img = bytearray(fs_blocks * B)
    img[4:14] = rr.MAGIC; img[0x100:0x110] = b'ID1:TEST DISC   '
    struct.pack_into('<I', img, 0x110, fs_blocks)
    struct.pack_into('<5H', img, 0x114, 1, 0, 0, 0, len(samples))
    nxt, pcms = 2, []
    for i, (name, frames, loop, mode, code, root, override, scatter) in enumerate(samples):
        pcm = struct.pack('<%dh' % frames, *audio(frames, i))
        n = -(-len(pcm) // rr.CLUSTER)
        chain = [nxt + 2 * k for k in range(n)] if scatter else [nxt + k for k in range(n)]
        nxt = chain[-1] + 1
        for k, c in enumerate(chain):
            a = rr.HD['data'] * B + (c - 2) * rr.CLUSTER
            img[a:a + rr.CLUSTER] = pcm[k * rr.CLUSTER:(k + 1) * rr.CLUSTER].ljust(rr.CLUSTER, b'\0')
            struct.pack_into('<H', img, rr.HD['fat'] * B + 2 * c, chain[k + 1] if k + 1 < n else 0xFFF8)
        de = rr.HD['sdir'] * B + 32 * i
        img[de:de + 16] = name.ljust(16).encode('latin-1'); img[de + 16] = 0x44
        struct.pack_into('<HH', img, de + 28, chain[0], override or n)
        o = rr.HD['sparm'] * B + 48 * i
        img[o:o + 48] = record('STALE NAME', frames, loop, mode, code, root)
        pcms.append(pcm)
    return bytes(img), pcms

def build_floppy_set(label, samples, patches=(), partials=(), perfs=(), disks=1):
    """High-density floppies of one set, in the layout measured on Roland's own (see roland_reader).
    samples: [(name, frames, loop, rate_code, root, first cluster counted over the whole set)];
    patches: [(name, {midi key: partial})]; partials: [(name, [(sample, pan, tune, vlo, vhi, kf)])];
    perfs: [(name, [(patch, channel 1-16, receives, lo, hi)])]. Returns ([disk bytes], [pcm])."""
    per, F = 146, rr.FL
    imgs = [bytearray(2880 * B) for _ in range(disks)]
    pcms = []
    for i, (name, frames, loop, rate_code, root, first) in enumerate(samples):
        pcm = struct.pack('<%dh' % frames, *audio(frames, 9 + i)); n = -(-len(pcm) // rr.CLUSTER)
        pcms.append(pcm)
        rec = record(name, frames, loop, 0, rate_code, root, first=(first // per) << 8 | first % per, count=n)
        for img in imgs:
            o = (F['sparm'] + i // 10) * B + (i % 10) * 48
            img[o:o + 48] = rec
            img[F['sdir'] * B + 16 * i:F['sdir'] * B + 16 * i + 16] = name.ljust(16).encode('latin-1')
        for k in range(n):
            c = first + k
            a = (F['data'] + (c % per) * 18) * B
            imgs[c // per][a:a + rr.CLUSTER] = pcm[k * rr.CLUSTER:(k + 1) * rr.CLUSTER].ljust(rr.CLUSTER, b'\0')
    for d, img in enumerate(imgs):
        img[4:14] = rr.MAGIC; img[15] = ord('2'); img[0x100] = d; img[0x101] = 1 if disks > 1 else 0
        struct.pack_into('<5H', img, 0x106, 1, len(perfs), len(patches), len(partials), len(samples))
        img[0x180:0x190] = label.ljust(16).encode('latin-1')
        for i, (name, keys) in enumerate(patches):
            nm = name.ljust(16).encode('latin-1')
            img[F['patch_dir'] * B + 16 * i:F['patch_dir'] * B + 16 * i + 16] = nm
            o = F['patch'] * B + 256 * i
            img[o:o + 256] = bytes(256); img[o:o + 16] = nm
            img[o + 0x20:o + 0x78] = bytes([0xFF]) * 88
            for key, q in keys.items(): img[o + 0x20 + key - 21] = q
        for i, (name, slots) in enumerate(partials):
            nm = name.ljust(16).encode('latin-1')
            img[F['partial_dir'] * B + 16 * i:F['partial_dir'] * B + 16 * i + 16] = nm
            o = F['partial'] * B + 128 * i
            img[o:o + 128] = bytes([0xFF]) * 128; img[o:o + 16] = nm
            for s, (idx, pan, tune, vlo, vhi, kf) in enumerate(slots):
                so = o + 16 + 16 * s
                struct.pack_into('<H', img, so, idx)
                img[so + 2] = kf & 0xFF; img[so + 3] = 127; img[so + 4] = pan & 0xFF; img[so + 5] = tune & 0xFF
                img[so + 6] = 0; img[so + 7] = vlo; img[so + 8] = 0; img[so + 9] = vhi; img[so + 10] = 0
            img[o + 0x1E] = 127; img[o + 0x4B] = 0xFF; img[o + 0x66] = 127; img[o + 0x67] = 0; img[o + 0x6A] = 10
            img[o + 0x76] = img[o + 0x77] = img[o + 0x78] = 0
        for i, (name, parts) in enumerate(perfs):
            nm = name.ljust(16).encode('latin-1')
            img[F['perf_dir'] * B + 16 * i:F['perf_dir'] * B + 16 * i + 16] = nm
            o = F['perf'] * B + 256 * i
            img[o:o + 256] = bytes(256); img[o:o + 16] = nm
            img[o + 0x10:o + 0x30] = bytes([0xFF]) * 32
            for k in range(32):
                img[o + 0x40 + k] = 127; img[o + 0x60 + k] = 21; img[o + 0x80 + k] = 108
            for k, (patch, ch, on, lo, hi) in enumerate(parts):
                img[o + 0x10 + k] = patch
                img[o + 0x30 + k // 2] |= (ch - 1) << (4 if k % 2 else 0)
                img[o + 0x40 + k] = 127 | (0x80 if on else 0)
                img[o + 0x60 + k] = lo; img[o + 0x80 + k] = hi
    return [bytes(i) for i in imgs], pcms

def run():
    tmp = tempfile.mkdtemp(); ok = 0
    def check(c, msg):
        nonlocal ok
        if not c: raise AssertionError(msg)
        ok += 1

    img_bytes, pcms = build_hd([
        ('STR:Vln Mt1 G_4', 30000, (20000, 29990), 0, 1, 67, 0, False),
        ('PAD:Wide Pad\x7fL', 12000, (4000, 11990), 0, 3, 60, 0, True),     # scattered chain, 22.05 kHz
        ('KIK:TV Kik 2', 3000, (0, 2999), 2, 16, 60, 0, False),             # one-shot, code 16 (48 kHz, measured)
        ('BRS:Cut Short', 15000, (100, 14990), 0, 6, 58, 1, False),         # declares more than 1 cluster
        ('PAD:Wide PadR', 12000, (4000, 11990), 0, 3, 60, 0, False),    # right side of the pair
    ])
    p = os.path.join(tmp, 'cd.iso'); open(p, 'wb').write(img_bytes)
    img = rr.RolandImage(p)
    s = img.samples
    check(img.label.startswith('ID1:TEST DISC') and img.counts['samples'] == 5, 'header')
    check([x.name for x in s] == ['STR:Vln Mt1 G_4', 'PAD:Wide Pad~L', 'KIK:TV Kik 2', 'BRS:Cut Short', 'PAD:Wide Pad~R'], 'directory names win over stale record names')
    check([x.rate for x in s] == [44100, 22050, 48000, 32000, 22050] and s[0].root == 67, 'rate codes and root key')
    check(img.pcm(s[0]) == (pcms[0], False), 'contiguous audio')
    check(img.pcm(s[1]) == (pcms[1], False), 'scattered chain followed through the FAT')
    pcm3, clamped = img.pcm(s[3])
    check(clamped and len(pcm3) == rr.CLUSTER, 'over-declared sample clamped to its allocation')

    out = os.path.join(tmp, 'out'); rr.cmd_wav(img, out)
    def smpl(path):
        d = open(path, 'rb').read(); i = d.index(b'smpl'); n = struct.unpack_from('<I', d, i + 36)[0]
        return [struct.unpack_from('<II', d, i + 44 + 24 * k + 8) for k in range(n)]
    w0 = os.path.join(out, '0000 STR_Vln Mt1 G_4.wav')
    with wave.open(w0) as wf:
        check(wf.getframerate() == 44100 and wf.readframes(30000) == pcms[0], 'wav audio')
    check(smpl(w0) == [(20000, 29990)], 'sustain loop')
    check(smpl(os.path.join(out, '0002 KIK_TV Kik 2.wav')) == [], 'one-shot has no loop')
    with wave.open(os.path.join(out, '0001 PAD_Wide Pad~L.wav')) as wf:
        check(wf.getframerate() == 22050, '22.05 kHz kept, not forced to 44.1')
    with wave.open(os.path.join(out, 'stereo', 'PAD_Wide Pad.wav')) as wf:
        st = wf.readframes(12000)
        check(wf.getnchannels() == 2 and st[0::4] + b'' == pcms[1][0::2] and st[2::4] == pcms[4][0::2], 'stereo pair joined L/R')
    check(smpl(os.path.join(out, 'stereo', 'PAD_Wide Pad.wav')) == [(4000, 11990)], 'stereo file keeps the loop')

    (fl,), (fpcm,) = build_floppy_set('VOX:Hey Set', [('VOX:Hey', 5000, (1000, 4990), 4, 60, 3)])
    p = os.path.join(tmp, 'fl.img'); open(p, 'wb').write(fl)
    img = rr.RolandImage(p)
    check(img.floppy and img.label == 'VOX:Hey Set' and img.samples[0].rate == 30000, 'floppy header and rate')
    check(img.pcm(img.samples[0]) == (fpcm, False), 'floppy audio')

    # A set of two: the second sample starts on disk 1's last cluster and runs on into disk 2; the third
    # lies on disk 2 only. Each disk finds the other next to it; alone, a disk reads what it holds.
    fset, spcm = build_floppy_set('SET:Two Disks', [('SET:A', 4000, (0, 3990), 0, 60, 0),
                                                    ('SET:Across', 30000, (0, 29990), 0, 62, 145),
                                                    ('SET:Second', 6000, (0, 5990), 0, 64, 160)], disks=2)
    sd = os.path.join(tmp, 'set'); os.makedirs(sd)
    for i, d in enumerate(fset): open(os.path.join(sd, f'D{i + 1}.OUT'), 'wb').write(d)
    one = rr.RolandImage(os.path.join(sd, 'D1.OUT')); two = rr.RolandImage(os.path.join(sd, 'D2.OUT'))
    check(sorted(one.disks) == [0, 1] and sorted(two.disks) == [0, 1], 'set found from either disk')
    check(all(one.pcm(s) == (spcm[s.index], False) and two.pcm(s) == (spcm[s.index], False) for s in one.samples)
          and len(one.samples) == 3, 'audio across the two disks')
    alone = os.path.join(tmp, 'alone'); os.makedirs(alone); open(os.path.join(alone, 'D2.OUT'), 'wb').write(fset[1])
    a2 = rr.RolandImage(os.path.join(alone, 'D2.OUT'))
    check([s.name for s in a2.samples] == ['SET:Second'] and len(a2.notes) == 2 and 'disk 1' in a2.notes[0], 'a disk alone: the rest noted')

    for bad, why in [(b'\0' * 8192, 'no magic'), (b'\0\0\0\0S770 MR25A\0P' + b'\0' * 8000, 'system disk')]:
        p = os.path.join(tmp, 'bad.img'); open(p, 'wb').write(bad)
        try: rr.RolandImage(p); check(False, why)
        except ValueError: check(True, '')
    print(f'{ok} checks passed')

if __name__ == '__main__':
    run()
