"""Round-trip tests: build synthetic Ensoniq images byte by byte, then read them with ensoniq_reader.
They check the reader against the documented layout; they are not a substitute for real disks."""
import os, sys, tempfile
sys.path.insert(0, os.path.dirname(__file__))
import ensoniq_reader as er

B = er.BLOCK

class Disk:
    def __init__(self, nblocks=1600, label='SECTOR9'):
        self.n, self.img = nblocks, bytearray(nblocks * B)
        self.fat = [0] * nblocks
        fat_blocks = -(-nblocks // er.FAT_PER_BLOCK)
        self.next = er.FAT_START + fat_blocks
        for i in range(self.next): self.fat[i] = 1
        idb = bytearray(B); idb[14:18] = nblocks.to_bytes(4, 'big'); idb[31:38] = label.ljust(7).encode(); idb[38:40] = b'ID'
        self.put(1, idb)
        osb = bytearray(B); osb[28:30] = b'OS'; self.put(2, osb)
        self.dirs = {er.ROOT_DIR: []}

    def put(self, n, data): self.img[n * B:(n + 1) * B] = bytes(data).ljust(B, b'\0')

    def alloc(self, count, scatter=False):
        blks = []
        for i in range(count):
            blks.append(self.next); self.next += 2 if scatter else 1
        for a, b in zip(blks, blks[1:] + [1]): self.fat[a] = b
        return blks

    def add_file(self, d, name, ftype, data, scatter=False):
        nb = -(-len(data) // B); blks = self.alloc(nb, scatter)
        for i, b in enumerate(blks): self.put(b, data[i * B:(i + 1) * B])
        contig = 1
        while contig < nb and blks[contig] == blks[0] + contig: contig += 1
        self.dirs[d].append((name, ftype, nb, contig, blks[0]))

    def add_dir(self, d, name):
        first = self.next; self.next += 2
        self.fat[first], self.fat[first + 1] = first + 1, 1
        self.dirs[first] = []
        self.dirs[d].append((name, 0x02, 2, 2, first))
        return first

    def finish(self):
        for d, ents in self.dirs.items():
            raw = bytearray(2 * B)
            for i, (name, t, nb, contig, start) in enumerate(ents):
                e = bytearray(er.ENTRY); e[1] = t; e[2:14] = name.ljust(12).encode()
                e[14:16] = nb.to_bytes(2, 'big'); e[16:18] = contig.to_bytes(2, 'big'); e[18:22] = start.to_bytes(4, 'big')
                raw[i * er.ENTRY:(i + 1) * er.ENTRY] = e
            if d == er.ROOT_DIR: raw[B + 510:B + 512] = b'DR'
            self.put(d, raw[:B]); self.put(d + 1, raw[B:])
        for i, v in enumerate(self.fat):
            o = (er.FAT_START + i // er.FAT_PER_BLOCK) * B + (i % er.FAT_PER_BLOCK) * 3
            self.img[o:o + 3] = v.to_bytes(3, 'big')
        for f in range(-(-self.n // er.FAT_PER_BLOCK)):
            o = (er.FAT_START + f) * B; self.img[o + 510:o + 512] = b'FB'
        return bytes(self.img)

def payload(seed, nb): return bytes((seed * 31 + i * 7) & 0xFF for i in range(nb * B - 37))

def to_giebler(img, n):
    """Pack a raw image into a Giebler .eda/.ede: header, bitmap (1 = block omitted), used blocks only."""
    h = bytearray(B); h[0:2] = b'\r\n'; h[0x4E:0x50] = b'\r\n'
    mo = 0x60 if n == 3200 else 0xA0; h[0x1FF] = 0xCB if n == 3200 else 0x03; h[mo - 3:mo] = b'\r\n\x1a'
    body = bytearray()
    for i in range(n):
        blk = img[i * B:(i + 1) * B]
        if any(blk) or i < 8: body += blk
        else: h[mo + (i >> 3)] |= 0x80 >> (i & 7)
    return bytes(h) + bytes(body)

def to_bin(img):
    out = bytearray()
    for s in range(len(img) // 2048):
        out += b'\x00' + b'\xff' * 10 + b'\x00' + bytes(4) + img[s * 2048:(s + 1) * 2048] + bytes(288)
    return bytes(out)

def run():
    tmp = tempfile.mkdtemp(); ok = 0
    def check(c, msg):
        nonlocal ok
        if not c: raise AssertionError(msg)
        ok += 1

    d = Disk(3200, 'ASR BNK')
    piano, strings, song = payload(1, 40), payload(2, 25), payload(3, 3)
    d.add_file(er.ROOT_DIR, 'GRAND PIANO', 0x03, piano)
    sub = d.add_dir(er.ROOT_DIR, 'STRINGS')
    d.add_file(sub, 'CELLO LEGATO', 0x03, strings, scatter=True)
    d.add_file(er.ROOT_DIR, 'DEMO SONG', 0x1D, song)
    raw = d.finish()

    for label, data in [('raw', raw), ('giebler', to_giebler(raw, 3200)), ('bin', to_bin(raw))]:
        p = os.path.join(tmp, f'disk.{label}'); open(p, 'wb').write(data)
        img = er.EnsoniqImage(p)
        check(img.label == 'ASR BNK' and img.total == 3200, f'{label}: label/size {img.label} {img.total}')
        check([e.path for e in img.walk()] == ['/GRAND PIANO', '/STRINGS', '/STRINGS/CELLO LEGATO', '/DEMO SONG'], f'{label}: tree')
        ents = {e.path: e for e in img.walk()}
        check(img.read(ents['/GRAND PIANO'])[:len(piano)] == piano, f'{label}: contiguous file')
        cello = ents['/STRINGS/CELLO LEGATO']
        check(cello.contiguous == 1 and img.read(cello)[:len(strings)] == strings, f'{label}: scattered file')
        check(ents['/DEMO SONG'].kind == 'Song/Seq', f'{label}: type name')

    out = os.path.join(tmp, 'out'); er.cmd_extract(img, out)
    f = os.path.join(out, 'STRINGS', 'CELLO LEGATO.efe'); efe = open(f, 'rb').read()
    check(efe[:2] == b'\r\n' and efe[0x31] == 0x1A and efe[0x32] == 0x03, 'efe signature and type')
    check(int.from_bytes(efe[0x34:0x36], 'big') == 25 and efe[B:B + len(strings)] == strings, 'efe size and body')
    check(len(efe) == B + 25 * B, 'efe length')

    # instrument decoding: build one per the EPS External Command Specification layout
    import struct, wave
    def block(words):
        out = bytearray(10)
        for v in words: out += bytes([v & 0xFF, 0])
        return out
    audio = [((i * 37) % 200 - 100) * 8 for i in range(3000)]          # 13-bit style: low 3 bits zero
    inst = [0] * er.INST_WORDS; inst[:12] = list(b'TEST VOICE  ')
    inst[45], inst[46] = 0x00, 0x29                                    # layer 1 at 0x290
    inst[61 + 2], inst[62 + 2] = 0x00, 0x37                            # wavesample 1 at 0x370
    layer = [0] * er.LAYER_WORDS; layer[:12] = list(b'UNNAMEDLAYER')
    for k in range(88): layer[19 + k] = 1
    ws = [0] * er.WS_WORDS; ws[:12] = list(b'UNNAMED WS  ')
    ws[80], ws[114], ws[131], ws[132], ws[133] = 60, 3, 16, 21, 108  # root C4, bidirectional, 39062 Hz
    for base, val in ((115, 0), (119, 3000 << 9), (123, 1000 << 9), (127, 2500 << 9)):
        for i in range(4): ws[base + i] = (val >> (24 - 8 * i)) & 0xFF
    efe_data = block(inst) + block(layer) + block(ws) + struct.pack('>%dh' % len(audio), *audio)
    check(len(block(inst)) == 0x290 and len(block(inst) + block(layer)) == 0x370, 'block sizes match the spec')
    name, wss = er.parse_instrument(bytes(efe_data))
    w1 = wss[0]
    check(name == 'TEST VOICE' and len(wss) == 1 and (w1.rate, w1.root, w1.loop_mode, w1.layer) == (39062, 60, 3, 1),
          f'instrument params {name} {w1}')
    check((w1.end, w1.loop_start, w1.loop_end) == (3000, 1000, 2500), 'offsets')
    er.export_instrument(bytes(efe_data), out, 'x')
    wp = os.path.join(out, 'TEST VOICE', 'WS001 A0-C8 root C4.wav')
    with wave.open(wp) as wf:
        got = struct.unpack('<3000h', wf.readframes(3000))
        check(wf.getframerate() == 39062 and list(got) == audio, 'wav audio from big-endian source')
    d = open(wp, 'rb').read(); i = d.index(b'smpl')
    check(struct.unpack_from('<III', d, i + 44 + 4) == (1, 1000, 2499), 'bidirectional loop, inclusive end')

    # .gkh: geometry and offset tags read; a missing tag, another sector size or a short file is not a .gkh
    body = bytes(range(256)) * (1600 * B // 256)
    def gkh(tracks=80, size=512, off=28, tags=(0x0A, 0x0B), cut=0):
        g = {0x0A: bytes([0x0A, 5]) + struct.pack('<4H', tracks, 2, 10, size),
             0x0B: bytes([0x0B, 0x0B, 0, 0x80, 0x0C, 0]) + struct.pack('<I', off)}
        raw = b'TDDFI' + struct.pack('<H', len(tags)) + b''.join(g[t] for t in tags) + body
        return raw[:len(raw) - cut]
    check(er.gkh_body(gkh()) == body and er.gkh_body(gkh(tags=(0x0B, 0x0A))) == body, 'gkh: tags in either order')
    check(all(er.gkh_body(x) is None for x in (gkh(tags=(0x0A,)), gkh(size=1024), gkh(cut=1), gkh(off=40), b'TDDF')),
          'gkh: no offset tag, 1024-byte sectors, a short file, an offset past the data: not read')
    junk = os.path.join(tmp, 'junk.img'); open(junk, 'wb').write(bytes(1600 * B))
    try: er.EnsoniqImage(junk); check(False, 'junk rejected')
    except ValueError: check(True, '')
    print(f'{ok} checks passed')

if __name__ == '__main__':
    run()
