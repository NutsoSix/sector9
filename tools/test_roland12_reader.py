"""Round-trip tests for roland12_reader on synthetic S-550 images. Not a substitute for real disks."""
import os, struct, sys, tempfile, wave
sys.path.insert(0, os.path.dirname(__file__))
import roland12_reader as rr

def pack12(words):
    out = bytearray()
    for k in range(0, len(words), 2):
        a = words[k] & 0xFFF; b = words[k + 1] & 0xFFF if k + 1 < len(words) else 0
        out += bytes([a >> 4, (a & 0xF) << 4 | (b & 0xF), b >> 4])
    return bytes(out)

def tone(name, rate15, root, bank, top, segs, start, end, loop, mode, sub=0, src=0, loop_len=0):
    t = bytearray(128); t[:8] = name.ljust(8).encode()
    t[9], t[10], t[11], t[12], t[13], t[14], t[15] = src, sub, rate15, root, bank, top, segs
    for o, v in ((16, start), (19, end), (22, loop), (102, loop_len)): t[o:o + 3] = v.to_bytes(3, 'big')
    t[25] = mode
    return t

def run():
    tmp = tempfile.mkdtemp(); ok = 0
    def check(c, msg):
        nonlocal ok
        if not c: raise AssertionError(msg)
        ok += 1

    check(rr.unpack12(pack12([0x7FF, -0x800, -1, 0x123]), 4) == [2047, -2048, -1, 0x123], '12-bit unpack and sign')
    img = bytearray(rr.DISK_SIZE)
    wa = [((i * 37) % 3000) - 1500 for i in range(2 * rr.SEG_WORDS)]
    wb = [((i * 11) % 1000) - 500 for i in range(rr.SEG_WORDS)]
    img[rr.OFF_WAVE_A:rr.OFF_WAVE_A + len(pack12(wa))] = pack12(wa)
    ob = rr.OFF_WAVE_B + 3 * rr.SEG_BYTES; img[ob:ob + rr.SEG_BYTES] = pack12(wb)
    tones = [tone('STRINGS', 0, 60, 0, 0, 2, 100, 20000, 15000, 0, loop_len=5000),      # 30 kHz, looped
             tone('KICK', 1, 36, 1, 3, 1, 3 * 12288 + 10, 3 * 12288 + 9000, 3 * 12288 + 9000, 2),  # bank-relative points
             tone('STR SUB', 0, 72, 0, 0, 2, 100, 20000, 15000, 0, sub=1, src=0),
             tone('BROKEN', 0, 60, 0, 5, 1, 50000, 60000, 55000, 0)]
    for i, t in enumerate(tones): img[rr.OFF_TONES + i * 128:rr.OFF_TONES + (i + 1) * 128] = t
    p = os.path.join(tmp, 'disk.out'); open(p, 'wb').write(img)
    r = rr.Roland12Image(p)
    check([t.name for t in r.tones] == ['STRINGS', 'KICK', 'STR SUB', 'BROKEN'] and r.tones[1].rate == 15000, 'tone list')
    check(r.points(r.tones[1])[3] == 'bank-relative' and r.points(r.tones[0])[3] == 'segment-relative', 'point reading chosen by fit')
    out = os.path.join(tmp, 'out'); rr.cmd_wav(r, out)
    check(sorted(os.listdir(out)) == ['I11 STRINGS.wav', 'I12 KICK.wav'], 'sub-tone and unreadable tone not written')
    with wave.open(os.path.join(out, 'I11 STRINGS.wav')) as w:
        got = struct.unpack('<%dh' % (20000 - 100), w.readframes(19900))
        check(w.getframerate() == 30000 and [g >> 4 for g in got] == wa[100:20000], 'audio and rate')
    d = open(os.path.join(out, 'I11 STRINGS.wav'), 'rb').read(); i = d.index(b'smpl')
    check(struct.unpack_from('<II', d, i + 52) == (14900, 19899), 'loop in WAV frames')
    with wave.open(os.path.join(out, 'I12 KICK.wav')) as w:
        check([g >> 4 for g in struct.unpack('<8990h', w.readframes(8990))] == wb[10:9000], 'bank B, bank-relative points')
    try: rr.Roland12Image(os.path.join(os.path.dirname(__file__), 'roland12_reader.py')); check(False, 'wrong size refused')
    except ValueError: check(True, '')
    print(f'{ok} checks passed')

if __name__ == '__main__':
    run()
