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

def build_floppy(name, frames, loop, rate_code, root):
    img = bytearray(2880 * B); img[4:14] = rr.MAGIC; img[15] = ord('2')
    struct.pack_into('<5H', img, 0x106, 1, 0, 0, 0, 1)
    img[9 * B:9 * B + 16] = b'FLOPPY VOL      '
    pcm = struct.pack('<%dh' % frames, *audio(frames, 9)); n = -(-len(pcm) // rr.CLUSTER)
    img[199 * B:199 * B + 48] = record(name, frames, loop, 0, rate_code, root, first=3, count=n)
    a = (252 + 3 * 18) * B; img[a:a + len(pcm)] = pcm
    return bytes(img), pcm

def run():
    tmp = tempfile.mkdtemp(); ok = 0
    def check(c, msg):
        nonlocal ok
        if not c: raise AssertionError(msg)
        ok += 1

    img_bytes, pcms = build_hd([
        ('STR:Vln Mt1 G_4', 30000, (20000, 29990), 0, 1, 67, 0, False),
        ('PAD:Wide Pad\x7fL', 12000, (4000, 11990), 0, 3, 60, 0, True),     # scattered chain, 22.05 kHz
        ('KIK:TV Kik 2', 3000, (0, 2999), 2, 0, 60, 0, False),              # one-shot, 48 kHz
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

    fl, fpcm = build_floppy('VOX:Hey', 5000, (1000, 4990), 4, 60)
    p = os.path.join(tmp, 'fl.img'); open(p, 'wb').write(fl)
    img = rr.RolandImage(p)
    check(img.floppy and img.label == 'FLOPPY VOL' and img.samples[0].rate == 30000, 'floppy header and rate')
    check(img.pcm(img.samples[0]) == (fpcm, False), 'floppy audio')

    for bad, why in [(b'\0' * 8192, 'no magic'), (b'\0\0\0\0S770 MR25A\0P' + b'\0' * 8000, 'system disk')]:
        p = os.path.join(tmp, 'bad.img'); open(p, 'wb').write(bad)
        try: rr.RolandImage(p); check(False, why)
        except ValueError: check(True, '')
    print(f'{ok} checks passed')

if __name__ == '__main__':
    run()
