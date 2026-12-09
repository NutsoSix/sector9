#!/usr/bin/env python3
"""Build synthetic disk images of every supported format, plus manifest.json describing what the
Python readers find in each: id, rate, root key, loop, length and a checksum of the 16-bit audio.
The plugin's C++ readers are tested against this manifest (plugin/Tests/DiskTests.cpp), so the two
implementations must agree sample for sample.

  python make_fixtures.py OUTDIR [EFE_DIR] [--real DIR]
      EFE_DIR: optional folder of real Ensoniq .efe files
      --real DIR: real disk images (any supported format; .HFE floppy captures first go through
                  hfe_to_img.py). They stay where they are: the manifest only points at them.
"""
import json, math, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import akai_reader as ar, ensoniq_reader as er, roland_reader as r7, roland12_reader as r12, emu_reader as em, kurz_reader as kz
import test_akai_reader as ta, test_ensoniq_reader as te, test_roland_reader as t7, test_roland12_reader as t12
import test_emu_reader as tm, test_kurz_reader as tk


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
                if f.ext not in ('S', 'S3', 'S9'): continue
                try: s = ar.read_sample(img, p, f)
                except ValueError: continue
                # The plugin plays a hold loop if there is one, else the first timed loop (then plays on).
                timed = [l for l in s.loops if 0 < l[3] < 9999]
                loop = s.held[0][:2] if s.held else (timed[0][:2] if timed else None)
                out.append(entry(f'{p.letter}/{v.name}/{f.name}', s.rate, s.root, loop, s.pcm))
    return out


def akai900_zones(path):
    """Every S900 program's zones, from akai_reader.parse_program900: per keygroup the soft sample, then the
    loud one. Velocity switch: soft below it, loud from it; with the crossfade flag both cover every velocity
    and fade (soft out, loud in) through the 50 % velocity (64 unless flag bit 5 sets one). Loudness is capped at
    +18.75 dB, as the plugin caps every zone's level (the most an S900 asks for). The C++ reader
    must build the same zones. A zone whose sample is not on the disk (or does not read) is left out; a program
    left with none is listed empty (the plugin lists no such program)."""
    img, out = ar.AkaiImage(path), {}
    on_disk = {e['id'] for e in akai_manifest(path)}
    for p in img.partitions:
        for v in p.volumes:
            for f in v.files:
                if f.type != ord('P') or v.type != 'S900': continue
                try: groups = ar.parse_program900(img.read_file(p, f))
                except ValueError: continue
                zones = []
                for g in groups:
                    fade = bool(g['flags'] & 0x02)
                    mid = min(max(g['mid'], 1), 126) if g['flags'] & 0x20 else 64
                    for which, s in (('soft', g['soft']), ('loud', g['loud'])):
                        if s is None or f'{p.letter}/{v.name}/{s[0]}' not in on_disk: continue
                        if fade: vlo, vhi, vf = 1, 127, (2 if which == 'soft' else 1)
                        elif which == 'soft':
                            if g['switch'] == 0: continue
                            vlo, vhi, vf = 1, min(127, g['switch'] - 1), 0
                        else:
                            if g['switch'] >= 128: continue
                            vlo, vhi, vf = max(1, g['switch']), 127, 0
                        zones.append({'id': '/' + s[0], 'lo': g['lo'], 'hi': g['hi'], 'up': False, 'vlo': vlo, 'vhi': vhi,
                                      's9': {'tune': s[1], 'db': min(s[2], 18.75), 'fix': bool(g['flags'] & 1),
                                             'pm': 4 if g['flags'] & 0x08 else 0, 'vf': vf, 'mid': mid if fade else None}})
                out[f'P:{p.letter}/{v.name}/{f.name}'] = zones
    return out


# Roland S-7xx patches on CD-ROM / hard disk. Block map (samplerdisc, located on four real discs): patch
# directory 1324, partial directory 1388 (32-byte entries, class 0x42 / 0x43), parameters from 2156:
# volumes 2156 (256 B), performances 2220 (512 B), patches 2732 (512 B), partials 3756 (128 B). Record sizes
# and offsets below were measured on a real disc (Northstar "Drumscapes"): a patch's partial for each of
# the 88 keys A0-C8 is a u16 at +0x100 (0xFFFF none); a partial has four 16-byte sample slots from +0x10:
# u16 sample index (0xFFFF empty), +2 pitch key follow (n/8: 8 normal, 0 fixed), +4 pan (signed, +/-32 full;
# 33 random, 34 key+, 35 key-, 36 / 37 LFO, 38 alternate), +5 tune (signed semitones), +6 fine (cents),
# +7 / +9 velocity low / high. These match Roland's S-760 MIDI Implementation, Table 4-1 (byte = SysEx
# nibble offset / 2).
S7_PATCH_DIR, S7_PARTIAL_DIR, S7_PATCH, S7_PARTIAL = 1324, 1388, 2732, 3756
# Performances: directory 1292 (class 0x41), 512-byte records from 2220, count at 0x116. Bytes 0-255 are the
# S-760 MIDI Implementation's Table 2 (SysEx nibble offset / 2): name, part patch slot (memory), MIDI channels
# two to a byte (part 2k+1 low nibble), part level with bit 7 = receives MIDI, key range 0x60 / 0x80. +0x100:
# a u16 per part, the patch's number on the disk (0xFFFF none), measured on the Drumscapes CD.
S7_PERF_DIR, S7_PERF = 1292, 2220


def roland7_add_performances(img, perfs):
    """perfs: [(name, [(patch, channel 1-16, receives, lo, hi)])]."""
    B = 512
    struct.pack_into('<H', img, 0x116, len(perfs))
    for i, (name, parts) in enumerate(perfs):
        nm = name.encode('latin1').ljust(16)[:16]
        de = S7_PERF_DIR * B + 32 * i
        img[de:de + 16] = nm; img[de + 16] = 0x41; struct.pack_into('<H', img, de + 22, i)
        o = S7_PERF * B + 512 * i
        img[o:o + 512] = bytes([0xFF]) * 512; img[o:o + 16] = nm
        img[o + 0x30:o + 0x40] = bytes(16)
        for k in range(32):
            img[o + 0x40 + k] = 127; img[o + 0x60 + k] = 21; img[o + 0x80 + k] = 108; img[o + 0xA0 + k] = 0; img[o + 0xC0 + k] = 0
        for k, (patch, ch, on, lo, hi) in enumerate(parts):
            img[o + 0x10 + k] = k                                  # the memory slot: not the disk link
            img[o + 0x30 + k // 2] |= (ch - 1) << (4 if k % 2 else 0)
            img[o + 0x40 + k] = 127 | (0x80 if on else 0)
            img[o + 0x60 + k] = lo; img[o + 0x80 + k] = hi
            struct.pack_into('<H', img, o + 0x100 + 2 * k, patch)


def roland7_performance_zones(path, patches):
    """Each performance's zones: every part that receives MIDI plays its patch's zones (from
    roland7_patch_zones) on its channel, clipped to its key range."""
    d, B = open(path, 'rb').read(), 512
    u16 = lambda o: struct.unpack_from('<H', d, o)[0]
    floppy = d[15] in (ord('2'), ord('3'))
    out = {}
    # Floppy: 256-byte records from block 39 (no directory class); a part's patch is the byte at +0x10
    # (0xFF none), the patch's number on the disk. CD: 512-byte records, the u16 link at +0x100.
    for f in range(min(u16(0x108), r7.FL_ROOM['performances']) if floppy else min(u16(0x116), 512)):
        if not floppy and d[S7_PERF_DIR * B + 32 * f + 16] != 0x41: continue
        o = r7.FL['perf'] * B + 256 * f if floppy else S7_PERF * B + 512 * f
        zones = []
        for k in range(32):
            ref = (d[o + 0x10 + k] if d[o + 0x10 + k] != 0xFF else 0xFFFF) if floppy else u16(o + 0x100 + 2 * k)
            if ref == 0xFFFF or 'P:%d' % ref not in patches or not d[o + 0x40 + k] & 0x80: continue
            ch = ((d[o + 0x30 + k // 2] >> (4 if k % 2 else 0)) & 15) + 1
            lo = max(21, min(108, d[o + 0x60 + k])); hi = max(lo, min(108, d[o + 0x80 + k]))
            for z in patches['P:%d' % ref]:
                a, b = max(z['lo'], lo), min(z['hi'], hi)
                if a <= b: zones.append(dict(z, lo=a, hi=b, ch=ch))
        if zones: out['F:%d' % f] = zones
    return out


def roland7_zones(path):
    patches = roland7_patch_zones(path)
    return {**patches, **roland7_performance_zones(path, patches)}


def roland7_add_patches(img, patches, partials):
    """patches: [(name, {midi key: partial})]; partials: [(name, [(sample, pan, tune, vlo, vhi[, kf])])],
    kf = pitch key follow in eighths (8 = normal, the default)."""
    B = 512
    struct.pack_into('<HH', img, 0x118, len(patches), len(partials))
    for kind, items, dirb, prmb, size, tag in (('patch', patches, S7_PATCH_DIR, S7_PATCH, 512, 0x42),
                                                ('partial', partials, S7_PARTIAL_DIR, S7_PARTIAL, 128, 0x43)):
        for i, (name, body) in enumerate(items):
            nm = name.encode('latin1').ljust(16)[:16]
            de = dirb * B + 32 * i
            img[de:de + 16] = nm; img[de + 16] = tag; struct.pack_into('<H', img, de + 22, i)
            o = prmb * B + size * i
            img[o:o + size] = bytes([0xFF]) * size; img[o:o + 16] = nm
            if kind == 'patch':
                for key, q in body.items(): struct.pack_into('<H', img, o + 0x100 + 2 * (key - 21), q)
            else:
                for s, slot in enumerate(body):
                    idx, pan, tune, vlo, vhi = slot[:5]
                    kf = slot[5] if len(slot) > 5 else 8
                    so = o + 16 + 16 * s
                    struct.pack_into('<H', img, so, idx)
                    img[so + 2] = kf & 0xFF; img[so + 4] = pan & 0xFF; img[so + 5] = tune & 0xFF; img[so + 6] = 0
                    img[so + 7] = vlo; img[so + 9] = vhi


def roland7_patch_zones(path):
    """Each patch's zones, read on their own: one per run of keys on one partial, times its used slots."""
    d, B = open(path, 'rb').read(), 512
    u16 = lambda o: struct.unpack_from('<H', d, o)[0]
    if d[15] in (ord('2'), ord('3')):
        # Floppy (roland_reader's docstring): 256-byte patches from block 71, the 88-key map one byte per
        # key at +0x20 (0xFF none); partials from block 135 as on CD. A zone needs its sample on a disk found.
        F, R = r7.FL, r7.FL_ROOM
        npatch, npart = min(u16(0x10A), R['patches']), min(u16(0x10C), R['partials'])
        present = {s.index for s in r7.RolandImage(path).samples}
        patch_at, part_at = lambda p: F['patch'] * B + 256 * p, F['partial'] * B
        key_of = lambda o, k: d[o + 0x20 + k] if d[o + 0x20 + k] != 0xFF else 0xFFFF
    else:
        npatch, npart = min(u16(0x118), 1024), min(u16(0x11A), 4096)
        present = set(range(u16(0x11C)))
        patch_at, part_at = lambda p: S7_PATCH * B + 512 * p, S7_PARTIAL * B
        key_of = lambda o, k: u16(o + 0x100 + 2 * k)
    out = {}
    for p in range(npatch):
        o = patch_at(p)
        keys = [key_of(o, k) for k in range(88)]
        zones, k = [], 0
        while k < 88:
            q, e = keys[k], k
            while e + 1 < 88 and keys[e + 1] == q: e += 1
            if q < npart:
                for s in range(4):
                    so = part_at + 128 * q + 16 + 16 * s
                    idx = u16(so)
                    if idx not in present: continue
                    vlo = max(1, min(127, d[so + 7])); vhi = max(vlo, min(127, d[so + 9]))
                    s8 = lambda b: b - 256 if b > 127 else b
                    pan = s8(d[so + 4])
                    zones.append({'id': '%04d' % idx, 'lo': 21 + k, 'hi': 21 + e, 'up': False, 'vlo': vlo, 'vhi': vhi,
                                  'kt': max(-16, min(16, s8(d[so + 2]))) / 8,
                                  'pm': {33: 1, 34: 2, 35: 3, 38: 4}.get(pan, 0),
                                  'tune': s8(d[so + 5]) + max(-50, min(50, s8(d[so + 6]))) / 100})
            k = e + 1
        if zones: out['P:%d' % p] = zones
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


def ensoniq_patch0(b):
    """Patch 0's zones (EPS spec MKB2: instrument word 17 = patch 0's layers, 21 = key-down layers,
    26-27 = key range; layer words 19-106 = one wavesample per key, A0-C8 = MIDI 21-108): [{id, lo, hi}],
    one per run of keys, layer by layer. The C++ reader must build the same zones."""
    layers = er._hi(b, 0, 17) & er._hi(b, 0, 21)
    up_layers = er._hi(b, 0, 17) & er._hi(b, 0, 22)              # key-up layers: sound on release
    lo_key, hi_key = er._hi(b, 0, 26), er._hi(b, 0, 27)
    out = []
    for L16 in range(16):
        L, up = L16 % 8, L16 >= 8
        if not ((up_layers if up else layers) >> L) & 1: continue
        o = er._ptr(b, 45 + 2 * L)
        if not o or o + er.BLK_HDR + 2 * er.LAYER_WORDS > len(b): continue
        key = 0
        while key < 88:
            w = er._hi(b, o, 19 + key)
            end = key
            while end + 1 < 88 and er._hi(b, o, 19 + end + 1) == w: end += 1
            first, last, key = key + 21, end + 21, end + 1
            wo = er._ptr(b, 61 + 2 * w) if 0 < w <= 127 else 0
            if not wo or wo + er.BLK_HDR + 2 * er.WS_WORDS > len(b): continue
            lo, hi = max(first, lo_key), min(last, hi_key)
            if hi < lo: continue
            copy = er._hi(b, wo, 12)
            # the readers leave out a wavesample with no sample period (no rate) or whose audio runs past the
            # file, and so its zones: seen on Ensoniq's EPS-16 Plus factory disks (period 0 or 1, audio present)
            so = er._ptr(b, 61 + 2 * copy) if copy else wo
            if not so or so + er.BLK_HDR + 2 * er.WS_WORDS > len(b): continue
            s_end = er._hi32(b, so, 119) >> 9
            if er._hi(b, so, 131) < er.MIN_PERIOD or s_end <= 0 or so + er.BLK_HDR + 2 * er.WS_WORDS + 2 * s_end > len(b): continue
            out.append({'id': 'WS%03d' % (copy or w), 'lo': lo, 'hi': hi, 'up': up})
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


def emu_manifest(path):
    """Each side of each sample: a stereo sample's sides are ids ...L and ...R (the plugin also joins them)."""
    img, out = em.EmuImage(path), []
    for bk in img.banks:
        roots = em.sample_roots(bk)
        for s in bk.samples.values():
            for side in s.sides:
                out.append(entry(em.sample_id(bk, s, side[0]), s.rate, roots.get(s.number, 60), img.loop(s, side[0]),
                                 img.words(bk, s, side[0])))
    return out


def emu_zones(path):
    """Every preset's zones (emu_reader.preset_zones, links followed): sample id, keys, velocity range
    (switch) or fade (crossfade), root, tune, pan, nontranspose and loop off. A preset with no zone left is not listed (nor is it by the plugin)."""
    img, out = em.EmuImage(path), {}
    for bk in img.banks:
        for p in bk.presets:
            zones = [{'id': z['id'], 'lo': z['lo'], 'hi': z['hi'], 'up': False, 'vlo': z['vlo'], 'vhi': z['vhi'],
                      'em': {'root': z['key'], 'tune': z['tune'], 'pan': z['pan'], 'fix': z['fix'], 'pm': z['pm'],
                             'vf': z['vf'], 'mid': z['mid'], 'env': z['env'], 'lvl': z['lvl']}}
                     for z in em.preset_zones(bk, p)]
            if zones: out[f'P:{bk.folder_index}/{bk.id}/{p.number}'] = zones
    return out



def kurz_manifest(path):
    """Each channel: a stereo sample's sides are ids ...L and ...R (the plugin also joins them)."""
    img, out = kz.KrzImage(path), []
    for bk in img.banks:
        for sid, s, k in kz.side_entries(bk):
            h = s.heads[k]
            out.append(entry(sid, kz.sample_rate(h), h.root, kz.loop(bk, s, k), kz.words(bk, s, k)))
    return out


def kurz_zones(path):
    """Every program's zones (kurz_reader.program_zones): sample id, keys, velocities, root, tune, fixed pitch,
    level, amp envelope (null: none), velocity response in dB (null: the pad's). A program with no zone left is not listed (nor is it by the plugin); a repeated id keeps the first."""
    img, out = kz.KrzImage(path), {}
    for bk in img.banks:
        for p in bk.programs:
            key = f'P:{bk.index}/{p.id}'
            if key in out: continue
            zones = [{'id': z['id'], 'lo': z['lo'], 'hi': z['hi'], 'up': False, 'vlo': z['vlo'], 'vhi': z['vhi'],
                      'kz': {'root': z['key'], 'tune': z['tune'], 'fix': z['fix'], 'lvl': z['lvl'], 'env': z['env'], 'vel': z['vel'], 'pan': z['pan']}}
                     for z in kz.program_zones(bk, p)]
            out[key] = zones
    return {k: v for k, v in out.items() if v}


# ---------- images ----------
def ensoniq_instrument(name, wavesamples):
    """wavesamples: list of (audio words, root, loop mode, period, loop start, loop end). Layer 1 spreads them over
    the keys for velocities 0-63; layer 2 plays wavesample 1 over the whole keyboard for 64-127. Patch 0 plays
    both on key-down (words 17, 21); key range A0-C8 (26-27)."""
    def block(words):
        out = bytearray(10)
        for v in words: out += bytes([v & 0xFF, 0])
        return out
    inst = [0] * er.INST_WORDS; inst[:12] = list(name.ljust(12).encode())
    inst[17], inst[21], inst[26], inst[27] = 0b11, 0xFF, 21, 108
    layer = [0] * er.LAYER_WORDS; layer[:12] = list(b'LAYER 1     '); layer[15], layer[16] = 0, 63
    for k in range(88): layer[19 + k] = 1 + k * len(wavesamples) // 88
    layer2 = [0] * er.LAYER_WORDS; layer2[:12] = list(b'LAYER 2     '); layer2[15], layer2[16] = 64, 127
    for k in range(88): layer2[19 + k] = 1
    body = bytearray(); ws_off = 0x290 + 2 * 0xE0; parts = []
    for i, (audio, root, mode, period, ls, le) in enumerate(wavesamples):
        inst[61 + 2 * (i + 1)], inst[62 + 2 * (i + 1)] = (ws_off // 16) >> 8, (ws_off // 16) & 0xFF
        ws = [0] * er.WS_WORDS; ws[:12] = list(f'WS {i + 1}'.ljust(12).encode())
        ws[80], ws[114], ws[131], ws[132], ws[133] = root, mode, period, 0, 87
        for base, val in ((115, 0), (119, len(audio) << 9), (123, ls << 9), (127, le << 9)):
            for j in range(4): ws[base + j] = (val >> (24 - 8 * j)) & 0xFF
        blob = block(ws) + struct.pack('>%dh' % len(audio), *audio)
        blob += bytes(-len(blob) % 16)
        parts.append(blob); ws_off += len(blob)
    inst[45], inst[46] = 0x00, 0x29                       # layer 1 at 0x290
    inst[47], inst[48] = 0x00, 0x37                       # layer 2 at 0x370 (block(layer) is 0xE0 bytes)
    return bytes(block(inst) + block(layer) + block(layer2) + b''.join(parts))


def akai900_program(name, keygroups):
    """S900 program (akaiutil_file.h): 38-byte header, keygroup count at 23; 70-byte keygroups. keygroups:
    (lo, hi, velocity switch, flags, 50 % velocity, (soft name, tune 1/16 st, loudness), (loud ...))."""
    h = bytearray(38); h[0:10] = name.encode().ljust(10, bytes(1))[:10]; h[23] = len(keygroups)
    for lo, hi, vsw, flags, mid, soft, loud in keygroups:
        k = bytearray(70); k[0], k[1], k[2], k[18], k[38] = hi, lo, vsw, flags, mid
        for at, tu, ld, s in ((24, 42, 45, soft), (46, 64, 67, loud)):
            if s is None: continue
            k[at:at + 10] = s[0].encode().ljust(10, bytes(1))[:10]
            struct.pack_into('<h', k, tu, s[1]); k[ld] = s[2] & 0xFF
        h += k
    return bytes(h)


def akai_program(name, keygroups):
    """S1000 program (akaiutil_file.h): 150-byte header, keygroup count at 42; 150-byte keygroups with key
    range at 3-4, cents/semitones at 5-6, four 24-byte velocity zones from 34 (name, vel lo/hi, cents, semitones).
    keygroups: [(lo, hi, semis, [(sample, vel_lo, vel_hi, zone_semis[, pan, play_mode]), ...])]
    Zone pan (+/-50) at 18, playback mode at 19."""
    h = bytearray(150); h[0] = 1; h[3:15] = ta.an(name); h[42] = len(keygroups)
    for lo, hi, semis, zones in keygroups:
        k = bytearray(150); k[0] = 2; k[3], k[4] = lo, hi; k[6] = semis & 0xFF
        for z in range(4):
            o = 34 + 24 * z
            if z < len(zones):
                s, vlo, vhi, zs, pan, mode = (tuple(zones[z]) + (0, 0))[:6]
                k[o:o + 12] = ta.an(s); k[o + 12], k[o + 13] = vlo, vhi; k[o + 15] = zs & 0xFF
                k[o + 18] = pan & 0xFF; k[o + 19] = mode
            else:
                k[o:o + 12] = ta.an('')
        h += k
    return bytes(h)


def real_manifest(path):
    """Whichever Python reader accepts the image (same order of signature strength as the plugin)."""
    for read in (emu_manifest, kurz_manifest, roland7_manifest, ensoniq_manifest, akai_manifest, roland12_manifest):
        try:
            got = read(path)
            if got: return got
        except Exception:
            continue
    return None


def build(out, efe_dir=None, real_dir=None):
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
                                           (60, 60, 2, [('BELL', 1, 63, 0, -50), ('AMEN 1', 64, 127, -12, 0, 4), ('NOT HERE', 1, 127, 0)])]))]),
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
    # .gkh as Ensoniq's EPS-16 Plus factory disks have it: "TDDFI", tag count, geometry tag 0x0A (80 tracks,
    # 2 sides, 10 sectors of 512 bytes), data-offset tag 0x0B, then the image
    gkh = (b'TDDFI' + struct.pack('<H', 2) + bytes([0x0A, 0x05]) + struct.pack('<4H', 80, 2, 10, 512)
           + bytes([0x0B, 0x0B, 0x00, 0x80, 0x0C, 0x00]) + struct.pack('<I', 28) + img)
    for fn, data in (('ensoniq.img', img), ('ensoniq.ede', te.to_giebler(img, 1600)), ('ensoniq.gkh', gkh)):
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
            man['real/' + fn + '#zones'] = {'P:': ensoniq_patch0(open(src, 'rb').read()[512:])}

    # Roland S-7xx: CD image and HD floppy, including an L/R pair
    cd, _ = t7.build_hd([('STR:Vln Mt1 G_4', 30000, (20000, 29990), 0, 1, 67, 0, False),
                         ('PAD:Wide Pad\x7fL', 12000, (4000, 11990), 0, 3, 60, 0, True),
                         ('PAD:Wide Pad\x7fR', 12000, (4000, 11990), 0, 3, 60, 0, False),
                         ('KIK:TV Kik 2', 3000, (0, 2999), 2, 0, 60, 0, False)])
    # Patches: DRM:Kit plays KIK:TV Kik 2 soft (pitch key follow off: the same pitch on 35 and 36) and
    # STR:Vln (an octave down) hard on 35-36, the PAD pair panned hard left / right on 38; STR:Strings spans
    # A0-C8 with a tune of +2 and pan 33 (random per hit).
    cd = bytearray(cd)
    roland7_add_patches(cd, [('DRM:Kit', {35: 0, 36: 0, 38: 1}), ('STR:Strings', {k: 2 for k in range(21, 109)})],
                        [('DRM:Kick', [(3, 0, 0, 1, 100, 0), (0, 0, -12, 101, 127)]),
                         ('PAD:Wide', [(1, -32, 0, 0, 127), (2, 32, 0, 0, 127)]),
                         ('STR:Vln', [(0, 33, 2, 0, 127)])])
    # Performance CMB:Split: DRM:Kit on channel 1 (whole keyboard), STR:Strings on channel 2 from C4 (60) up,
    # and a part playing the kit on channel 3 that receives no MIDI (left out).
    roland7_add_performances(cd, [('CMB:Split', [(0, 1, True, 21, 108), (1, 2, True, 60, 108), (0, 3, False, 21, 108)])])
    open(os.path.join(out, 'roland_cd.iso'), 'wb').write(cd)
    man['roland_cd.iso'] = roland7_manifest(os.path.join(out, 'roland_cd.iso'))
    man['roland_cd.iso#zones'] = roland7_zones(os.path.join(out, 'roland_cd.iso'))
    (fl,), _ = t7.build_floppy_set('VOX:Hey Set', [('VOX:Hey', 5000, (1000, 4990), 4, 60, 3)])
    open(os.path.join(out, 'roland_floppy.img'), 'wb').write(fl)
    man['roland_floppy.img'] = roland7_manifest(os.path.join(out, 'roland_floppy.img'))
    # A set of two floppies, as Roland's library ships: BS:Low's audio starts on disk 1's last cluster and
    # runs on into disk 2. Patch BS:Bass plays BS:Low below C3 (48) and BS:High from C3; DRM:Kit plays
    # DRM:Kick on 36 (key follow off) and the snare pair panned hard left / right on 38. Performance
    # MLT:Band: the bass on channel 1 from C2 (36) up, the kit on channel 10, and a part on channel 3 that
    # receives no MIDI (left out).
    fset, _ = t7.build_floppy_set('MLT:Band Set',
        [('BS:Low', 30000, (20000, 29990), 0, 40, 145), ('BS:High', 12000, (6000, 11990), 1, 52, 160),
         ('DRM:Kick', 3000, (0, 2990), 0, 60, 0), ('DRM:Snare\x7fL', 5000, (0, 4990), 0, 60, 1),
         ('DRM:Snare\x7fR', 5000, (0, 4990), 0, 60, 3)],
        patches=[('BS:Bass', {**{k: 0 for k in range(21, 48)}, **{k: 1 for k in range(48, 109)}}),
                 ('DRM:Kit', {36: 2, 38: 3})],
        partials=[('BS:Low', [(0, 0, 0, 1, 127, 8)]), ('BS:High', [(1, 0, 0, 1, 127, 8)]),
                  ('DRM:Kick', [(2, 0, 0, 1, 127, 0)]), ('DRM:Snare', [(3, -32, 0, 1, 127, 8), (4, 32, 0, 1, 127, 8)])],
        perfs=[('MLT:Band', [(0, 1, True, 36, 108), (1, 10, True, 21, 108), (1, 3, False, 21, 108)])], disks=2)
    for i, d in enumerate(fset): open(os.path.join(out, 'roland_set_%d.out' % (i + 1)), 'wb').write(d)
    for i in range(len(fset)):
        fn = 'roland_set_%d.out' % (i + 1)
        man[fn] = roland7_manifest(os.path.join(out, fn))
        man[fn + '#zones'] = roland7_zones(os.path.join(out, fn))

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
    s50 = bytearray(img)
    # S-550 patches (rs12.h; S-550 manual): 256 bytes from 0xFC00, key mode +15, threshold +16, maps at
    # +17 and +126 over C0-C9 (MIDI 12-120). Patch 1, Normal: I11 below C4, I13 from C4.
    # Patch 2, V-Sw at 64: I11 everywhere soft, I13 everywhere hard. Output level (+237) 127.
    # Patch 3, X-Fade: I11 (soft) against I13 (hard). Patch 4, Unison: I11 twice, detune +20 (+239),
    # octave shift -1 (+236, signed: 255).
    for pi, name, mode in ((0, b'PIANO SPLIT ', 0), (1, b'VEL SWITCH  ', 1), (2, b'X-FADE      ', 2), (3, b'UNISON      ', 4)):
        pt = 0xFC00 + pi * 256
        img[pt:pt + 12] = name; img[pt + 15] = mode; img[pt + 16] = 64; img[pt + 237] = 127
        if mode == 4: img[pt + 236] = 255; img[pt + 239] = 20
        for i in range(109):
            img[pt + 17 + i] = (0 if i + 12 < 60 else 2) if mode == 0 else 0
            img[pt + 126 + i] = 2
    open(os.path.join(out, 'roland12.out'), 'wb').write(img)
    man['roland12.out'] = roland12_manifest(os.path.join(out, 'roland12.out'))
    # The same tones on an S-50 disk (s50dir.h): 512-byte patches, key mode +19, threshold +20, maps at
    # +40 and +168 with index = MIDI note, output level at +298. One patch: I13 up to B3, I11 from C4.
    pt = 0xFC00
    s50[pt:pt + 12] = b'S50 SPLIT   '; s50[pt + 298] = 127
    for i in range(128): s50[pt + 40 + i] = 2 if i < 60 else 0; s50[pt + 168 + i] = 0
    open(os.path.join(out, 'roland50.out'), 'wb').write(s50)
    man['roland50.out'] = roland12_manifest(os.path.join(out, 'roland50.out'))

    # S900 floppy: FLUTE C3 packed with a loop, ZAP compressed, alternate loop, reversed; two piano layers;
    # program PIANO: 36-59 velocity switch at 64 (soft +1 semitone, loud +3 dB); 60-96 velocity crossfade
    # with its 50 % point at 80; 97-108 transpose off (constant pitch) and one-shot, loud sample only.
    w1, w2, w3 = ta.s900_words(4001), ta.s900_words(6000, 23.0), ta.s900_words(5000, 11.0)
    p = os.path.join(out, 's900.img')
    ta.build_floppy900(p, [
        ('FLUTE C3', ord('S'), ta.sample900_file('FLUTE C3', 30000, w1, 'L', end=4000, llen=1500, pitch=62 * 16 + 3), 0),
        ('ZAP', ord('S'), ta.sample900_file('ZAP', 15000, w2, 'A', end=6000, llen=2000, reverse=True, compressed=True), 18),
        ('PIANO SOFT', ord('S'), ta.sample900_file('PIANO SOFT', 32000, w3), 0),
        ('PIANO LOUD', ord('S'), ta.sample900_file('PIANO LOUD', 32000, w3, compressed=True), 15),
        ('PIANO', ord('P'), akai900_program('PIANO', [
            (36, 59, 64, 0x00, 64, ('PIANO SOFT', 16, 0), ('PIANO LOUD', 0, 8)),
            (60, 96, 0, 0x22, 80, ('FLUTE C3', 0, 0), ('ZAP', -8, 0)),
            (97, 108, 0, 0x09, 64, None, ('ZAP', 0, 0))]), 0)])
    man['s900.img'] = akai_manifest(p)
    man['s900.img#zones'] = akai900_zones(p)

    # The Akai floppy again as an HFE capture (MFM, 80 tracks x 2 sides x 5 or 10 x 1024 bytes): the plugin
    # must read the same samples from it.
    import hfe_to_img
    fl = open(os.path.join(out, 'akai_floppy.img'), 'rb').read()
    nsec = 5 if len(fl) == 819200 else 10
    open(os.path.join(out, 'akai_floppy.hfe'), 'wb').write(hfe_to_img.encode(fl, len(fl) // (2 * nsec * 1024), 2, nsec, 1024))
    man['akai_floppy.hfe'] = man['akai_floppy.img']

    # E-mu: a synthetic EMU3 disc (test_emu_reader.build): a bank split over two clusters, mono / stereo /
    # right-only samples, two layers, a linked preset, a bank in a format not read.
    open(os.path.join(out, 'emu.iso'), 'wb').write(tm.build()[0])
    man['emu.iso'] = emu_manifest(os.path.join(out, 'emu.iso'))
    man['emu.iso#zones'] = emu_zones(os.path.join(out, 'emu.iso'))

    # Kurzweil: a FAT16 "KMSI" disc (a bank fragmented in a folder, a file that is no bank), a DOS FAT12
    # floppy, a bare bank and the disc as a raw CD .bin (test_kurz_reader.build).
    for fn, data in zip(('krz_disc.iso', 'krz_floppy.img', 'krz_demo.krz', 'krz_disc.bin'), tk.build()):
        open(os.path.join(out, fn), 'wb').write(data)
        man[fn] = kurz_manifest(os.path.join(out, fn))
        man[fn + '#zones'] = kurz_zones(os.path.join(out, fn))

    if real_dir:
        for fn in sorted(os.listdir(real_dir)):
            src = os.path.join(real_dir, fn)
            if not os.path.isfile(src) or fn.lower().endswith('.hfe'): continue
            got = real_manifest(src)
            if got is None: print('real: no reader accepts', fn); continue
            man['real/' + fn] = got
            man['real/' + fn + '#path'] = os.path.abspath(src)
            try:                                            # Kurzweil discs and banks: every program's zones
                kz.KrzImage(src)
                man['real/' + fn + '#zones'] = kurz_zones(src)
            except Exception:
                pass
            if open(src, 'rb').read(4) == b'EMU3':
                man['real/' + fn + '#zones'] = emu_zones(src)                 # E-mu presets
            if open(src, 'rb').read(16)[4:14] == b'S770 MR25A' and open(src, 'rb').read(16)[15] in (0, ord('2'), ord('3')):
                man['real/' + fn + '#zones'] = roland7_zones(src)             # S-7xx patches, performances
            try:                                            # S900 / S950 disks: every program's zones
                z9 = akai900_zones(src)
                if z9: man['real/' + fn + '#zones'] = z9
            except Exception:
                pass
            try:                                            # Ensoniq disks: every instrument's patch-0 zones
                img = er.EnsoniqImage(src)
                zones = {'P:' + e.path + '/': ensoniq_patch0(img.read(e)) for e in img.walk() if e.type == 0x03 and not e.multi}
                if zones: man['real/' + fn + '#zones'] = zones
            except Exception:
                pass

    json.dump(man, open(os.path.join(out, 'manifest.json'), 'w'), indent=1)
    print(f'{len([k for k in man if "#" not in k])} images, '
          f'{sum(len(v) for k, v in man.items() if "#" not in k)} samples -> {out}')


if __name__ == '__main__':
    args = sys.argv[1:]
    real = None
    if '--real' in args:
        i = args.index('--real')
        if i + 1 >= len(args): sys.exit(__doc__)
        real = args[i + 1]; del args[i:i + 2]
    if len(args) not in (1, 2): sys.exit(__doc__)
    build(args[0], args[1] if len(args) == 2 else None, real)
