"""HxC HFE (v1) floppy capture -> plain sector image, for Gotek / HxC dumps of sampler floppies.

  python hfe_to_img.py DISK.HFE DISK.img

HFE v1 (HxC2001 "HFE file format" notes): a 512-byte header ("HXCPICFE", revision, track count,
side count, encoding, bit rate, ..., track-list offset in 512-byte blocks); the track list gives each
track's data offset (blocks) and length (bytes); track data comes in 512-byte blocks holding 256 bytes
of side 0 then 256 bytes of side 1. Each byte is MFM cells, least significant bit first.

MFM sectors (IBM System 34): sync A1* A1* A1* (cells 0x4489), then FE C H R N CRC (ID) and, after a
second sync, FB + 128 << N bytes + CRC (data). Sectors are written out track by track, side 0 then 1,
in sector-number order. CRC-16/CCITT over sync + mark + payload must check; a sector that fails
everywhere is left zero-filled and reported.
"""
import struct, sys

SYNC = 0x4489


def crc16(data, crc=0xFFFF):
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def bits_of(raw):
    out = bytearray(len(raw) * 8)
    for i, b in enumerate(raw):
        for k in range(8):
            out[i * 8 + k] = (b >> k) & 1          # LSB first
    return out


def sectors(bits):
    """Yield (cyl, head, sec, size_code, data) for every sector whose ID and data CRCs check."""
    n = len(bits)
    word = 0
    marks = []
    for i in range(n):
        word = ((word << 1) | bits[i]) & 0xFFFF
        if word == SYNC: marks.append(i + 1)        # position just after a sync word

    def byte_at(p):                                 # decode one byte from MFM cells at p (clock, data, ...)
        v = 0
        for k in range(8):
            if p + 2 * k + 1 >= n: return None
            v = (v << 1) | bits[p + 2 * k + 1]
        return v

    def read(p, count):
        out = bytearray()
        for _ in range(count):
            b = byte_at(p)
            if b is None: return None
            out.append(b); p += 16
        return bytes(out)

    pending = None
    for j, p in enumerate(marks):
        if j + 2 < len(marks) and marks[j + 1] == p + 16 and marks[j + 2] == p + 32:
            q = p + 32                              # after the third A1
            mark = byte_at(q)
            if mark == 0xFE:
                idf = read(q + 16, 6)
                if idf and crc16(b'\xA1\xA1\xA1\xFE' + idf[:4]) == (idf[4] << 8 | idf[5]):
                    pending = idf[:4]
            elif mark in (0xFB, 0xF8) and pending is not None:
                c, h, r, sz = pending
                size = 128 << (sz & 3)
                data = read(q + 16, size + 2)
                if data and crc16(bytes([0xA1, 0xA1, 0xA1, mark]) + data[:size]) == (data[size] << 8 | data[size + 1]):
                    yield c, h, r, sz, data[:size]
                pending = None


def encode(img, tracks, sides, nsec, size):
    """Sector image -> HFE v1 bytes (MFM, IBM System 34 layout). For test fixtures: real captures come
    from a drive or a Gotek; this only has to be something a correct decoder reads back exactly."""
    n = {128: 0, 256: 1, 512: 2, 1024: 3}[size]

    def mfm(data, prev=0):
        cells = []
        for byte in data:
            for k in range(7, -1, -1):
                d = (byte >> k) & 1
                cells += [1 if (prev == 0 and d == 0) else 0, d]; prev = d
        return cells, prev

    def track_cells(t, s):
        cells, prev = [], 0
        def put(data):
            nonlocal prev
            c, prev = mfm(data, prev); cells.extend(c)
        def sync():
            nonlocal prev
            for _ in range(3): cells.extend(int(x) for x in format(0x4489, '016b'))
            prev = 1
        put(bytes([0x4E]) * 80)
        for r in range(1, nsec + 1):
            put(bytes(12)); sync()
            idf = bytes([0xFE, t, s, r, n]); c = crc16(bytes([0xA1] * 3) + idf)
            put(idf + bytes([c >> 8, c & 0xFF])); put(bytes([0x4E]) * 22); put(bytes(12)); sync()
            o = ((t * sides + s) * nsec + r - 1) * size
            d = bytes([0xFB]) + img[o:o + size]; c = crc16(bytes([0xA1] * 3) + d)
            put(d + bytes([c >> 8, c & 0xFF])); put(bytes([0x4E]) * 54)
        while len(cells) % 16: cells.append(0)
        return cells

    def pack(cells):                                    # LSB first
        out = bytearray(len(cells) // 8)
        for i, c in enumerate(cells):
            if c: out[i // 8] |= 1 << (i % 8)
        return out

    data = [[pack(track_cells(t, s)) for s in range(sides)] for t in range(tracks)]
    tlen = max(len(d) for tr in data for d in tr)
    tlen += -tlen % 256
    blocks = 2 * tlen // 512
    head = bytearray(b'HXCPICFE') + bytes([0, tracks, sides, 0]) + struct.pack('<HHBBH', 500, 0, 7, 1, 1)
    head += bytes([0xFF]) * (512 - len(head))
    tl = bytearray(bytes([0xFF]) * 512)
    body = bytearray()
    for t in range(tracks):
        struct.pack_into('<HH', tl, 4 * t, 2 + t * blocks, 2 * tlen)
        sd = [d + bytes(tlen - len(d)) for d in data[t]] + [bytes(tlen)] * (2 - sides)
        for blk in range(0, tlen, 256): body += sd[0][blk:blk + 256] + sd[1][blk:blk + 256]
    return bytes(head + tl + body)


def convert(src, dst):
    b = open(src, 'rb').read()
    if b[:8] != b'HXCPICFE': raise ValueError('not an HFE v1 file')
    tracks, sides, enc = b[9], b[10], b[11]
    tl = struct.unpack_from('<H', b, 18)[0] * 512
    got = {}
    for t in range(tracks):
        off, length = struct.unpack_from('<HH', b, tl + 4 * t)
        off *= 512
        side = [bytearray(), bytearray()]
        for blk in range(0, length, 512):
            chunk = b[off + blk: off + blk + 512]
            take = min(256, (length - blk) // 2)
            side[0] += chunk[:take]; side[1] += chunk[256:256 + take]
        for s in range(sides):
            bits = bits_of(side[s])
            bits = bits + bits[:4096]                       # a sector can straddle the index
            for c, h, r, sz, data in sectors(bits):
                got.setdefault((t, s, r), (sz, data))
    if not got: raise ValueError('no readable sectors')
    rs = sorted({r for (_, _, r) in got})
    size = 128 << (max(sz for sz, _ in got.values()) & 3)
    out = bytearray()
    missing = 0
    for t in range(tracks):
        for s in range(sides):
            for r in rs:
                if (t, s, r) in got: out += got[(t, s, r)][1]
                else: out += bytes(size); missing += 1
    open(dst, 'wb').write(out)
    return tracks, sides, len(rs), size, missing, enc


if __name__ == '__main__':
    t, s, n, size, missing, enc = convert(sys.argv[1], sys.argv[2])
    print(f'{t} tracks x {s} sides x {n} sectors x {size} bytes = {t * s * n * size} bytes; '
          f'{missing} sector(s) unreadable; encoding {enc}')
