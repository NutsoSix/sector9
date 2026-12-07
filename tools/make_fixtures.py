#!/usr/bin/env python3
"""Build synthetic disk images of every supported format, plus manifest.json describing what the
Python readers find in each: id, rate, root key, loop, length and a checksum of the 16-bit audio.
The plugin's C++ readers are tested against this manifest (plugin/Tests/DiskTests.cpp), so the two
implementations must agree sample for sample.

  python make_fixtures.py OUTDIR [EFE_DIR]     EFE_DIR: optional folder of real Ensoniq .efe files
"""
import json, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import akai_reader as ar, ensoniq_reader as er, roland_reader as r7, roland12_reader as r12
import test_akai_reader as ta, test_ensoniq_reader as te, test_roland_reader as t7, test_roland12_reader as t12


def fnv(pcm16le: bytes) -> str:
    h = 0xcbf29ce484222325
    for b in pcm16le:
        h = ((h ^ b) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return '%016x' % h


def entry(id_, rate, root, loop, pcm):
    return dict(id=id_, rate=rate, root=root, loopStart=loop[0] if loop else -1, loopEnd=loop[1] if loop else -1,
                frames=len(pcm) // 2, hash=fnv(pcm))


# ---------- what each Python reader reports ----------
def akai_manifest(path):
    img, out = ar.AkaiImage(path), []
    for p in img.partitions:
        for v in p.volumes:
            for f in v.files:
                if f.ext not in ('S', 'S3'): continue
                try: s = ar.parse_sample(img.read_file(p, f), f.type, f.name)
                except ValueError: continue
                # The plugin plays a hold loop if there is one, else the first timed loop (then plays on).
                timed = [l for l in s.loops if 0 < l[3] < 9999]
                loop = s.held[0][:2] if s.held else (timed[0][:2] if timed else None)
                out.append(entry(f'{p.letter}/{v.name}/{f.name}', s.rate, s.root, loop, s.pcm))
    return out


def ensoniq_wavesamples(data, prefix):
    _, wss = er.parse_instrument(data)
    out = []
    for ws in wss:
        if ws.copy_of or not ws.rate or not ws.pcm or len(ws.pcm) < 2 * ws.end: continue
        pcm = struct.pack('<%dh' % (len(ws.pcm) // 2), *struct.unpack('>%dh' % (len(ws.pcm) // 2), ws.pcm))
        loop = (ws.loop_start, ws.loop_end - 1) if ws.loop_mode in (2, 3, 4) and 0 <= ws.loop_start < ws.loop_end <= len(pcm) // 2 else None
        out.append(entry(f'{prefix}WS{ws.number:03d}', ws.rate, ws.root, loop, pcm))
    return out


def ensoniq_manifest(path):
    head = open(path, 'rb').read(0x50)
    if head[:2] == b'\r\n' and head[0x31] == 0x1A and head[0x4E:0x50] != b'\r\n':
        return ensoniq_wavesamples(open(path, 'rb').read()[512:], '')
    img, out = er.EnsoniqImage(path), []
    for e in img.walk():
        if e.type == 0x03 and not e.multi:
            out += ensoniq_wavesamples(img.read(e), e.path + '/')
    return out


def ensoniq_layer1(b):
    """Layer 1's zones from its key map alone (layer words 19-106 = keys A0-C8, MIDI 21-108):
    [{id, lo, hi}]. The C++ reader takes the same zones from each wavesample's own key-range words,
    so agreement checks one against the other."""
    o = er._ptr(b, 45)
    if not o or o + er.BLK_HDR + 2 * er.LAYER_WORDS > len(b): return []
    keys = {}
    for key in range(88):
        w = er._hi(b, o, 19 + key)
        if w: keys.setdefault(w, []).append(key + 21)
    out = []
    for w, ks in sorted(keys.items()):
        wo = er._ptr(b, 61 + 2 * w)
        if not wo: continue
        copy = er._hi(b, wo, 12)
        out.append({'id': 'WS%03d' % (copy or w), 'lo': min(ks), 'hi': max(ks)})
    return out


def roland7_manifest(path):
    img, out = r7.RolandImage(path), []
    for s in img.samples:
        pcm, _ = img.pcm(s)
        n = len(pcm) // 2
        loop = (s.loop_start, s.loop_end) if s.loop_mode != 2 and 0 <= s.loop_start < s.loop_end < n else None
        out.append(entry('%04d' % s.index, s.rate or 44100, s.root, loop, pcm))
    return out


def roland12_manifest(path):
    img, out = r12.Roland12Image(path), []
    for t in img.tones:
        if t.sub: continue
        try: s, e, l, _ = img.points(t)
        except ValueError: continue
        words = img.audio(t)[s:e]
        loop = (l - s, e - s - 1) if t.mode in (0, 1) and l < e - 1 else None
        out.append(entry(t.label, t.rate, t.root, loop, struct.pack('<%dh' % len(words), *(w << 4 for w in words))))
    return out


# ---------- images ----------
def ensoniq_instrument(name, wavesamples):
    """wavesamples: list of (audio words, root, loop mode, period, loop start, loop end). Layer 1 spreads them over the keys."""
    def block(words):
        out = bytearray(10)
        for v in words: out += bytes([v & 0xFF, 0])
        return out
    inst = [0] * er.INST_WORDS; inst[:12] = list(name.ljust(12).encode())
    layer = [0] * er.LAYER_WORDS; layer[:12] = list(b'LAYER 1     ')
    for k in range(88): layer[19 + k] = 1 + k * len(wavesamples) // 88
    body = bytearray(); ws_off = 0x290 + 0xE0; parts = []
    for i, (audio, root, mode, period, ls, le) in enumerate(wavesamples):
        inst[61 + 2 * (i + 1)], inst[62 + 2 * (i + 1)] = (ws_off // 16) >> 8, (ws_off // 16) & 0xFF
        ws = [0] * er.WS_WORDS; ws[:12] = list(f'WS {i + 1}'.ljust(12).encode())
        ws[80], ws[114], ws[131], ws[132], ws[133] = root, mode, period, 0, 87
        for base, val in ((115, 0), (119, len(audio) << 9), (123, ls << 9), (127, le << 9)):
            for j in range(4): ws[base + j] = (val >> (24 - 8 * j)) & 0xFF
        blob = block(ws) + struct.pack('>%dh' % len(audio), *audio)
        blob += bytes(-len(blob) % 16)
        parts.append(blob); ws_off += len(blob)
    inst[45], inst[46] = 0x00, 0x29
    return bytes(block(inst) + block(layer) + b''.join(parts))


def akai_program(name, keygroups):
    """S1000 program (akaiutil_file.h): 150-byte header, keygroup count at 42; 150-byte keygroups with key
    range at 3-4, cents/semitones at 5-6, four 24-byte velocity zones from 34 (name, vel lo/hi, cents, semitones).
    keygroups: [(lo, hi, semis, [(sample, vel_lo, vel_hi, zone_semis), ...])]"""
    h = bytearray(150); h[0] = 1; h[3:15] = ta.an(name); h[42] = len(keygroups)
    for lo, hi, semis, zones in keygroups:
        k = bytearray(150); k[0] = 2; k[3], k[4] = lo, hi; k[6] = semis & 0xFF
        for z in range(4):
            o = 34 + 24 * z
            if z < len(zones):
                s, vlo, vhi, zs = zones[z]
                k[o:o + 12] = ta.an(s); k[o + 12], k[o + 13] = vlo, vhi; k[o + 15] = zs & 0xFF
            else:
                k[o:o + 12] = ta.an('')
        h += k
    return bytes(h)


def build(out, efe_dir=None):
    os.makedirs(out, exist_ok=True)
    man = {}
    # Akai: floppy, and a hard disk with a partition table, a deleted volume and an L/R pair
    kick, _ = ta.sample_file('KICK S950', 32000, 3000)
    pad, _ = ta.sample_file('PAD-C3', 44100, 9000, loop=(8000, 4000))
    over, _ = ta.sample_file('STR LONG', 44100, 5000, loop=(5003, 2000))
    left, _ = ta.sample_file('CHOIR-L', 22050, 6000, loop=(5000, 3000), s3000=True)
    right, _ = ta.sample_file('CHOIR-R', 22050, 6000, loop=(5000, 3000), s3000=True, root=62)
    bell, _ = ta.sample_file('BELL', 44100, 7000, loop=(6000, 2500), dwell=250)     # timed loop: 250 ms
    p = os.path.join(out, 'akai_floppy.img')
    ta.build_floppy(p, [('KICK S950', ord('s'), kick), ('PAD-C3', ord('s'), pad)])
    man['akai_floppy.img'] = akai_manifest(p)
    p = os.path.join(out, 'akai_hd.iso')
    ta.build_hd(p, [(40, [('LIVE', 1, [('STR LONG', ord('s'), over), ('AMEN 1', ord('s'), kick), ('BELL', ord('s'), bell),
                                       ('KIT', ord('p'), akai_program('KIT', [
                                           (36, 36, 0, [('AMEN 1', 1, 127, 0)]),
                                           (48, 59, 0, [('STR LONG', 1, 127, 0)]),
                                           (60, 60, 2, [('BELL', 1, 63, 0), ('AMEN 1', 64, 127, -12), ('NOT HERE', 1, 127, 0)])]))]),
                          ('GONE', 0, [('PAD-C3', ord('s'), pad)])]),
                    (30, [('VOX', 3, [('CHOIR-L', ord('s') | 0x80, left), ('CHOIR-R', ord('s') | 0x80, right)])])])
    man['akai_hd.iso'] = akai_manifest(p)

    # Ensoniq: image with a subdirectory and a scattered instrument, its Giebler .ede form, and a lone .efe
    tri = [((i * 41) % 400 - 200) * 8 for i in range(5000)]
    saw = [((i * 13) % 300 - 150) * 8 for i in range(2000)]
    i1 = ensoniq_instrument('STRINGS', [(tri, 60, 2, 20, 1000, 4500), (saw, 72, 0, 16, 0, 0)])
    i2 = ensoniq_instrument('BELLS', [(saw, 67, 3, 32, 200, 1900)])
    d = te.Disk()
    sub = d.add_dir(er.ROOT_DIR, 'SYNTHS')
    d.add_file(er.ROOT_DIR, 'STRINGS', 0x03, i1)
    d.add_file(sub, 'BELLS', 0x03, i2, scatter=True)
    img = d.finish()
    for fn, data in (('ensoniq.img', img), ('ensoniq.ede', te.to_giebler(img, 1600))):
        open(os.path.join(out, fn), 'wb').write(data)
        man[fn] = ensoniq_manifest(os.path.join(out, fn))
    efe = bytearray(512); efe[:2] = b'\r\n'; efe[0x31], efe[0x32] = 0x1A, 0x03
    efe[0x34:0x36] = (-(-len(i2) // 512)).to_bytes(2, 'big')
    open(os.path.join(out, 'bells.efe'), 'wb').write(bytes(efe) + i2 + bytes(-len(i2) % 512))
    man['bells.efe'] = ensoniq_manifest(os.path.join(out, 'bells.efe'))
    if efe_dir:
        for fn in sorted(os.listdir(efe_dir)):
            if not fn.lower().endswith('.efe'): continue
            src = os.path.join(efe_dir, fn)
            if open(src, 'rb').read(0x33)[0x32:0x33] != b'\x03': continue
            try: man['real/' + fn] = ensoniq_manifest(src)
            except ValueError: continue
            man['real/' + fn + '#path'] = src
            man['real/' + fn + '#zones'] = ensoniq_layer1(open(src, 'rb').read()[512:])

    # Roland S-7xx: CD image and HD floppy, including an L/R pair
    cd, _ = t7.build_hd([('STR:Vln Mt1 G_4', 30000, (20000, 29990), 0, 1, 67, 0, False),
                         ('PAD:Wide Pad\x7fL', 12000, (4000, 11990), 0, 3, 60, 0, True),
                         ('PAD:Wide Pad\x7fR', 12000, (4000, 11990), 0, 3, 60, 0, False),
                         ('KIK:TV Kik 2', 3000, (0, 2999), 2, 0, 60, 0, False)])
    open(os.path.join(out, 'roland_cd.iso'), 'wb').write(cd)
    man['roland_cd.iso'] = roland7_manifest(os.path.join(out, 'roland_cd.iso'))
    fl, _ = t7.build_floppy('VOX:Hey', 5000, (1000, 4990), 4, 60)
    open(os.path.join(out, 'roland_floppy.img'), 'wb').write(fl)
    man['roland_floppy.img'] = roland7_manifest(os.path.join(out, 'roland_floppy.img'))

    # Roland 12-bit: two banks, both point readings
    img = bytearray(r12.DISK_SIZE)
    wa = [((i * 37) % 3000) - 1500 for i in range(2 * r12.SEG_WORDS)]
    wb = [((i * 11) % 1000) - 500 for i in range(r12.SEG_WORDS)]
    img[r12.OFF_WAVE_A:r12.OFF_WAVE_A + len(t12.pack12(wa))] = t12.pack12(wa)
    ob = r12.OFF_WAVE_B + 3 * r12.SEG_BYTES; img[ob:ob + r12.SEG_BYTES] = t12.pack12(wb)
    for i, t in enumerate([t12.tone('STRINGS', 0, 60, 0, 0, 2, 100, 20000, 15000, 0),
                           t12.tone('KICK', 1, 36, 1, 3, 1, 3 * 12288 + 10, 3 * 12288 + 9000, 3 * 12288 + 9000, 2),
                           t12.tone('ALT LOOP', 0, 48, 0, 0, 1, 0, 12000, 6000, 1)]):
        img[r12.OFF_TONES + i * 128:r12.OFF_TONES + (i + 1) * 128] = t
    # one patch (rs12.h): name at 0xFC00, tone-to-key map 1 at +17: keys 0-59 tone 0 (I11), 60-108 tone 2 (I13)
    img[0xFC00:0xFC00 + 12] = b'PIANO SPLIT '
    for key in range(109): img[0xFC00 + 17 + key] = 0 if key < 60 else 2
    open(os.path.join(out, 'roland12.out'), 'wb').write(img)
    man['roland12.out'] = roland12_manifest(os.path.join(out, 'roland12.out'))

    json.dump(man, open(os.path.join(out, 'manifest.json'), 'w'), indent=1)
    print(f'{len([k for k in man if "#" not in k])} images, '
          f'{sum(len(v) for k, v in man.items() if "#" not in k)} samples -> {out}')


if __name__ == '__main__':
    if len(sys.argv) not in (2, 3): sys.exit(__doc__)
    build(sys.argv[1], sys.argv[2] if len(sys.argv) == 3 else None)
