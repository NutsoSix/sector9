"""Round-trip tests for emu_reader on a synthetic EMU3 disc. Not a substitute for real discs (the reader is
also checked against E-mu's own CD-ROMs: README)."""
import os, struct, sys, tempfile
sys.path.insert(0, os.path.dirname(__file__))
import emu_reader as er

CS = 32768                                      # cluster size: shift byte 0


def words(n, seed):
    return [((i * seed) % 20000) - 10000 for i in range(n)]


def sample(name, rate, opt, left=None, right=None, loop=None):
    """One sample: 92-byte header, then the left words, then the right ones. loop = (start, end) frames."""
    sides = [w for w in (left, right) if w is not None]
    pts, at = [], 92
    for w in (left, right):
        if w is None: pts.append((0, 0, 0, 0)); continue
        first, last = at, at + 2 * (len(w) - 1)
        ls, le = (first + 2 * loop[0], first + 2 * loop[1]) if loop else (first, last)
        pts.append((first, last, ls, le)); at = last + 2
    h = bytearray(92); h[:16] = name.ljust(16).encode()
    (l, r) = pts
    struct.pack_into('<9I', h, 16, 0x12345678, l[0], r[0], l[1], r[1], l[2], r[2], l[3], r[3])
    struct.pack_into('<IHH', h, 52, rate, 0xF800, opt | 0x7700)   # upper option byte: unknown, varies on real discs
    return bytes(h) + b''.join(struct.pack(f'<{len(w)}h', *w) for w in sides)


def zone(sample_no, key, tune=0, pan=64, flags=1, level=100, env=(0, 0, 0, 127, 0)):
    """env: the VCA envelope bytes attack, hold, decay, sustain, release (+4..+8)."""
    z = bytearray(48)
    z[4:9] = bytes(env)
    z[0], z[1], z[2] = key - 21, sample_no & 0xFF, sample_no >> 8 | 0x40   # upper bits: flags of unknown meaning
    z[40], z[41], z[44], z[47] = level & 0xFF, tune & 0xFF, pan, flags
    return bytes(z)


def preset(name, keymap, note_zones, zones, link=0, xswitch=0):
    """keymap: 88 note-zone numbers (0xFF none); note_zones: (primary, secondary[, crossfade type]) zone numbers."""
    h = bytearray(142); h[:16] = name.ljust(16).encode()
    h[16:28] = bytes([1, 0, 0, 2, 0, 0, 0, 0, 0, 1, 8, 0])
    h[44], h[47], h[48], h[49], h[50], h[53] = 6, 0, 255, link, xswitch, len(note_zones)
    h[54:142] = bytes(keymap)
    nzs = [tuple(n) + (0,) if len(n) == 2 else tuple(n) for n in note_zones]
    # first byte: the type in the low 3 bits; the rest varies on real discs (here 0xC8 / 0xF9, as there)
    return bytes(h) + b''.join(bytes([0xC8 | t, 0xF9, p, s]) for p, s, t in nzs) + b''.join(zones)


def bank(name, presets, samples, fmt=b'EMULATOR 3X    '):
    ptab, pbase, npre, stab, nsam = er.LAYOUTS.get(fmt, er.LAYOUTS[b'EMULATOR 3X    '])
    head = 0x2B72 if pbase > 0 else 0x74A           # where the presets start
    b = bytearray(head)
    b[:16] = fmt + b'\0'; b[16:32] = name.ljust(16).encode()
    P = b''.join(presets)
    offs, at = [], 0
    for p in presets: offs.append(at); at += len(p)
    pt = [(offs[i] if i < len(presets) else at) + head - pbase for i in range(npre + 1)]
    for i, v in enumerate(pt): struct.pack_into('<I', b, ptab + 4 * i, v)
    S, st = b'', [0] * (nsam + 1)
    for slot, s in samples:
        st[slot - 1] = len(S) + er.SAMPLE_BIAS; S += s
    st[nsam] = len(S) + er.SAMPLE_BIAS
    for i, v in enumerate(st): struct.pack_into('<I', b, stab + 4 * i, v)
    return bytes(b) + P + b'\xee' + S


def e4voice(zones, keys=(0, 127), vels=(0, 127), transpose=0, cents=0, fixed=0, vol=0, pan=0, env=(0,) * 12, depth=0):
    """An Emulator IV voice: 284 bytes (its size at +2), then 22 bytes per zone. zones: (lo key, hi key,
    lo vel, hi vel, sample, fine 1/64 semitones, root, vol dB, pan)."""
    v = bytearray(284)
    struct.pack_into('>H', v, 2, 284 + 22 * len(zones)); v[4] = len(zones)
    v[14], v[17], v[18], v[21] = keys[0], keys[1], vels[0], vels[1]
    v[34], v[36], v[38], v[54], v[55], v[57] = transpose & 0xFF, cents & 0xFF, fixed, vol & 0xFF, pan & 0xFF, depth
    v[110:122] = bytes(env); v[122:124] = b'\x03\0'
    out = bytes(v)
    for lo, hi, vlo, vhi, smp, fine, root, zvol, zpan in zones:
        e = bytearray(22)
        e[2], e[5], e[6], e[9] = lo, hi, vlo, vhi
        struct.pack_into('>Hh', e, 10, smp, fine)
        e[14], e[15], e[16] = root, zvol & 0xFF, zpan & 0xFF
        out += bytes(e)
    return out


def e4bank(presets, samples):
    """FORM / E4B0: an E4Ma chunk, E4P1 presets (index, name, voices + 2 zero bytes), E3S1 samples (number,
    then the record); a FORM size a few bytes short of the last chunk (as on real discs), then leftovers."""
    def chunk(tag, body): return tag + struct.pack('>I', len(body)) + body + (b'\0' if len(body) & 1 else b'')
    body = chunk(b'E4Ma', bytes(256))
    for i, (name, voices) in enumerate(presets):
        h = bytearray(82); struct.pack_into('>H', h, 0, i); h[2:18] = name.ljust(16).encode(); struct.pack_into('>H', h, 20, len(voices))
        body += chunk(b'E4P1', bytes(h) + b''.join(voices) + b'\0\0')
    for num, rec in samples: body += chunk(b'E3S1', struct.pack('>H', num) + rec)
    return b'FORM' + struct.pack('>I', len(body) + 4 - 6) + b'E4B0' + body + b'3c3c\xff\xff\xff\xff' + b'\0' * 40


def fattrs(size):
    """emu3fs's size encoding: clusters, then the last cluster's blocks and the last block's bytes."""
    c = size // CS; rem = size - c * CS
    if rem: c += 1
    blocks = rem // 512; nbytes = rem % 512
    if nbytes: blocks += 1
    return c, blocks, nbytes


def disc(files, clusters_total=8):
    """files: (name, type, file id, bytes, [clusters]). Block 0 header, root at 2, file entries at 3-4,
    cluster list at 5, data from 6."""
    data_at = 6
    img = bytearray((data_at + clusters_total * CS // 512) * 512)
    struct.pack_into('<10I', img, 0, 0x33554D45, len(img) // 512 - 1, 2, 1, 3, 2, 5, 1, data_at, clusters_total)
    img[:4] = b'EMU3'; img[0x28] = 0
    root = bytearray(32); root[:16] = b'TEST FOLDER'.ljust(16); root[17] = 0x40
    struct.pack_into('<7h', root, 18, 3, -1, -1, -1, -1, -1, -1)
    img[2 * 512:2 * 512 + 32] = root
    clist = [0] * 256
    for i, (name, typ, fid, data, cl) in enumerate(files):
        c, nb, nby = fattrs(len(data))
        assert c == len(cl)
        e = bytearray(32); e[:16] = name.ljust(16).encode(); e[17] = fid
        struct.pack_into('<4HB', e, 18, cl[0], c, nb, nby, typ)
        img[3 * 512 + 32 * i:3 * 512 + 32 * i + 32] = e
        for k, cc in enumerate(cl):
            clist[cc] = cl[k + 1] if k + 1 < len(cl) else 0x7FFF
            chunk = data[k * CS:(k + 1) * CS]
            at = (data_at + (cc - 1) * CS // 512) * 512
            img[at:at + len(chunk)] = chunk
    struct.pack_into('<256H', img, 5 * 512, *clist)
    return bytes(img)


def build():
    """The fixture disc and what its bank holds."""
    mono, st_l, st_r, right = words(3000, 7), words(4000, 13), words(4000, 17), words(2000, 23)
    samples = [(1, sample('Mono Saw', 22050, 0x20 | 1 | 8, left=mono, loop=(1000, 2999))),
               (2, sample('Stereo Pad', 32000, 0x60 | 1, left=st_l, right=st_r, loop=(500, 3500))),
               (3, sample('Right Only', 11025, 0x40, right=right)),
               (5, sample('Too Slow', 3000, 0x20, left=words(100, 3)))]
    keymap0 = [0] * (60 - 21) + [1] * (109 - 60)
    keymap1 = [0xFF] * (60 - 21) + [0] * 13 + [0xFF] * (109 - 73)
    keymap2 = [0] * 88
    presets = [preset('Two Layers', keymap0, [(0, 1), (2, 0xFF)],
                      [zone(1, 60, tune=8, pan=96), zone(2, 48, tune=-4, pan=32, flags=0x41), zone(2, 72, flags=0x23)]),
               preset('Linked', keymap1, [(0, 0xFF)], [zone(3, 66)], link=7),          # -> 6 -> 0
               preset('Missing', keymap2, [(0, 0xFF)], [zone(9, 60)]),
               preset('Vel Switch', keymap2, [(0, 1, 2)], [zone(1, 60), zone(3, 60)], xswitch=40),
               preset('Vel Fade', keymap2, [(0, 1, 1)], [zone(1, 60, env=(40, 9, 70, 64, 127)), zone(3, 60)]),
               preset('Wheel', keymap2, [(0, 1, 4)], [zone(1, 60), zone(3, 60)], link=9),  # -> 8 -> 7 -> 8: a loop
               preset('Chain Mid', keymap1, [(0, 0xFF)], [zone(1, 72)], link=1),
               preset('Loop A', keymap1, [(0, 0xFF)], [zone(1, 50)], link=9),
               preset('Loop B', keymap1, [(0, 0xFF)], [zone(3, 50)], link=8)]
    b = bank('Bank One', presets, samples)
    os_file = b'\0' * 1000
    odd = bank('Odd Bank', [], [], fmt=b'SOMETHING ELSE ')
    three = bank('Three Bank', [preset('Three', keymap2, [(0, 0xFF)], [zone(1, 57, tune=-8)])],
                 [(1, sample('E3 Sine', 31250, 0x20 | 1 | 8, left=words(500, 5), loop=(100, 499)))], fmt=b'EMULATOR THREE ')
    env = (0, 0, 10, 127, 20, 127, 40, 64, 30, 0, 0, 0)
    four = e4bank([('E4 Keys', [e4voice([(36, 59, 0, 127, 2, 32, 48, 3, 10), (60, 96, 0, 127, 7, 0, 60, 0, 0)],
                                        transpose=12, cents=-20, vol=-6, pan=-32, env=env),
                                e4voice([(0, 127, 0, 127, 1, 0, 60, 0, 0)], vol=-96),
                                e4voice([(0, 127, 0, 127, 1, 0, 60, 0, 0)], keys=(50, 55), vels=(100, 127), fixed=1)])],
                  [(1, sample('E4 Mono', 44100, 0x20 | 1, left=words(600, 9), loop=(100, 599))),
                   (2, sample('E4 Stereo', 48000, 0x60, left=words(300, 11), right=words(300, 19)))])
    img = disc([('E3X Main Code', 0x80, 107, os_file, [2]),
                ('Bank One', 0x81, 1, b, [1, 3]),          # split around the OS file's cluster
                ('Odd Bank', 0x81, 2, odd, [4]),
                ('Three Bank', 0x81, 3, three, [5]),
                ('E4 Bank', 0x81, 4, four, [6])])
    return img, dict(mono=mono, st_l=st_l, st_r=st_r, right=right)


def run():
    tmp = tempfile.mkdtemp(); ok = 0
    def check(c, msg):
        nonlocal ok
        if not c: raise AssertionError(msg)
        ok += 1

    img, w = build()
    p = os.path.join(tmp, 'emu.iso'); open(p, 'wb').write(img)
    e = er.EmuImage(p)
    check([b.name for b in e.banks] == ['Bank One', 'Three Bank', 'E4 Bank'] and e.banks[0].folder == 'TEST FOLDER', 'three banks read, the OS file skipped')
    b4 = e.banks[2]
    check(b4.format == 'E4B0' and sorted(b4.samples) == [1, 2] and b4.samples[2].stereo and b4.samples[2].rate == 48000
          and e.words(b4, b4.samples[1], 'L') == struct.pack('<600h', *words(600, 9)) and e.loop(b4.samples[1], 'L') == (100, 599)
          and b4.notes == [], 'an Emulator IV bank: its sample chunks, past the short FORM size, leftovers ignored')
    n4 = set(); z4 = er.preset_zones(b4, b4.presets[0], n4)
    t = er.e4_time
    check([(x['id'], x['lo'], x['hi'], x['vlo'], x['vhi'], x['key'], x['fix']) for x in z4] == [('1/4/002L|', 36, 59, 1, 127, 48, False), ('1/4/001', 50, 55, 100, 127, 60, True)]
          and n4 == {'voices at -96 dB (brought in by a controller) not played'},
          'EIV zones inside their voice windows; a missing sample and a -96 dB voice left out')
    a = z4[0]
    check(abs(a['tune'] - 12.3) < 1e-9 and a['pan'] == round(-22 / 64, 6) and a['lvl'] == round(10 ** (-3 / 20), 6),
          'EIV tune (transpose + cents + 1/64 semitones), pan and level (voice + zone)')
    check(a['env'] == dict(a=round(t(10), 6), h=0.0, d=round(t(20) + t(40), 6), s=round(10 ** (96 * (64 / 127 - 1) / 20), 6), r=round(t(30), 6))
          and z4[1]['env'] == dict(a=0.0, h=0.0, d=0.0, s=0.0, r=0.0), 'EIV amp envelope: rates in seconds, dB-law sustain')
    check(er.sample_roots(b4) == {2: 48, 1: 60}, 'EIV roots from the zones')
    check(any("SOMETHING ELSE" in n for n in e.notes), 'a bank in another format is noted')
    t3 = e.banks[1]
    check(list(t3.samples) == [1] and t3.samples[1].rate == 31250 and e.words(t3, t3.samples[1], 'L') == struct.pack('<500h', *words(500, 5))
          and [p.name for p in t3.presets] == ['Three'] and er.preset_zones(t3, t3.presets[0])[0]['tune'] == -0.125,
          'an Emulator Three bank: its own table offsets, the same records')
    bk = e.banks[0]
    check(len(bk.data) == len(bank('Bank One', [], [])) or len(bk.data) > er.PRESET_BASE, 'bank bytes through its cluster chain')
    check(sorted(bk.samples) == [1, 2, 3], 'samples 1-3 read, the slow one left out')
    check(any('rate 3000' in n for n in bk.notes), 'the out-of-range rate is noted')
    s1, s2, s3 = bk.samples[1], bk.samples[2], bk.samples[3]
    check(e.words(bk, s1, 'L') == struct.pack('<3000h', *w['mono']), 'mono words across the cluster break')
    check(e.words(bk, s2, 'L') == struct.pack('<4000h', *w['st_l']) and e.words(bk, s2, 'R') == struct.pack('<4000h', *w['st_r']), 'stereo sides')
    check(e.words(bk, s3, 'R') == struct.pack('<2000h', *w['right']) and not s3.stereo, 'a right-only sample is mono')
    check(e.loop(s1, 'L') == (1000, 2999) and s1.release_loop and e.loop(s2, 'R') == (500, 3500) and not s2.release_loop, 'loops')
    check(e.loop(s3, 'R') is None, 'no loop without the loop option')
    check([p.name for p in bk.presets] == ['Two Layers', 'Linked', 'Missing', 'Vel Switch', 'Vel Fade', 'Wheel', 'Chain Mid', 'Loop A', 'Loop B'], 'presets')
    pr = bk.presets[0]
    check([(r[0], r[1]) for r in pr.runs] == [(21, 59), (60, 108)], 'key runs per note zone')
    z = er.preset_zones(bk, pr)
    check([(x['id'], x['lo'], x['hi'], x['key']) for x in z] == [('1/1/001', 21, 59, 60), ('1/1/002R', 21, 59, 48), ('1/1/002L|', 60, 108, 72)],
          'primary then secondary; a left-off layer plays the right side; both sides joined')
    check(z[0]['tune'] == 0.125 and z[1]['tune'] == -0.0625 and z[0]['pan'] == 0.5 and z[1]['pan'] == -0.5, 'tune (1.5625 cents a step) and pan')
    check(z[2]['fix'] and z[2]['pm'] == 3 and not z[0]['fix'] and z[0]['pm'] == 0, 'nontranspose and loop off')
    z1 = er.preset_zones(bk, bk.presets[1])
    check([(x['id'], x['key']) for x in z1] == [('1/1/003', 66), ('1/1/001', 72), ('1/1/001', 60), ('1/1/002R', 48), ('1/1/002L|', 72)],
          'links chain: Linked -> Chain Mid -> Two Layers')
    vs = er.preset_zones(bk, bk.presets[3])
    check([(x['id'], x['vlo'], x['vhi']) for x in vs] == [('1/1/001', 1, 39), ('1/1/003', 40, 127)], 'velocity switch at the preset\'s point: primary below, secondary from it')
    vf = er.preset_zones(bk, bk.presets[4])
    check([(x['vf'], x['vlo'], x['vhi']) for x in vf] == [(2, 1, 127), (1, 1, 127)], 'velocity crossfade: primary fades out, secondary in')
    check(vf[0]['env'] == dict(a=0.65, h=0.09, d=3.62, s=64 / 127, r=163.69) and vf[1]['env'] == dict(a=0.0, h=0.0, d=0.0, s=1.0, r=0.0),
          "a zone's VCA envelope: times from the table, sustain as a fraction")
    notes = set(); wz = er.preset_zones(bk, bk.presets[5], notes)
    check([x['key'] for x in wz] == [60, 60, 50, 50] and notes == {'realtime crossfade not played: both layers sound'},
          'realtime crossfade: both layers sound, noted; a link loop ends where it repeats')
    check(er.preset_zones(bk, bk.presets[2]) == [], 'a zone naming a missing sample is left out')
    check(er.sample_roots(bk) == {1: 60, 2: 48, 3: 66}, 'a sample takes its root from the first zone that plays it')
    check(all(x['vf'] == 0 and (x['vlo'], x['vhi']) == (1, 127) for x in z), 'layers with no crossfade type both sound at every velocity')
    check(fattrs(CS) == (1, 0, 0) and fattrs(CS + 513) == (2, 2, 1), 'size encoding')
    full = disc([('Full', 0x81, 1, bank('Full', [], [], ) + b'\0' * (CS - len(bank('Full', [], []))), [1])])
    pf = os.path.join(tmp, 'full.iso'); open(pf, 'wb').write(full)
    check(len(er.EmuImage(pf).banks[0].data) == CS, 'a file of whole clusters (0 blocks, 0 bytes) keeps them all')
    out = os.path.join(tmp, 'wav'); er.cmd_wav(e, out)
    check(len(os.listdir(out)) == 6, 'WAV export')
    check([er.pan_percent(b) for b in (0, 1, 2, 63, 64, 65, 126, 127, 200)] == [-100, -99, -97, -2, 0, 1, 98, 100, 100],
          'pan: 64 steps left, 63 right, floored (the hardware pan law as a formula)')
    try: er.EmuImage(os.path.join(os.path.dirname(__file__), 'emu_reader.py')); check(False, 'non-EMU3 file refused')
    except ValueError: check(True, '')
    print(f'{ok} checks passed')


if __name__ == '__main__':
    run()
