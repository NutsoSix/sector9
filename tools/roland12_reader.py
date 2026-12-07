#!/usr/bin/env python3
"""SECTOR-9 Roland 12-bit reader: S-50 / S-550 / S-330 / W-30 sound disks (720 KB floppy images).

Read-only. Layout from Gary J. Murakami's rs12.h (1992) and Peter Heitzer's s550util, used as
format documentation only; this file shares no code with either. NOT yet checked on a real disk:

  - Start / end / loop points: s550util reads them from the tone's first segment. Each tone is
    checked against both readings and the one that fits inside its own segments is used; a tone
    that fits neither is reported, not guessed.
  - 12-bit words are taken as two's complement (as s550util does). A tone whose average sits
    far from zero is flagged, since that is what offset binary would look like.
  - No de-emphasis is applied (whether the S-550 pre-emphasised its samples is not documented).

  python roland12_reader.py ls  IMAGE          list tones
  python roland12_reader.py wav IMAGE OUTDIR   export every original tone as 16-bit WAV
"""
import argparse, os, struct, sys
from dataclasses import dataclass

DISK_SIZE = 737280                       # 720 KB DS/DD
OFF_TONES, TONE_SIZE, NUM_TONES = 0x10E00, 128, 32
OFF_WAVE_A, SEG_BYTES, SEG_WORDS, BANK_SEGS = 0x12000, 18432, 12288, 18
OFF_WAVE_B = OFF_WAVE_A + BANK_SEGS * SEG_BYTES
LOOP_MODES = {0: 'forward', 1: 'alternate', 2: 'one-shot', 3: 'reverse'}


def u24(b, o): return b[o] << 16 | b[o + 1] << 8 | b[o + 2]


@dataclass
class Tone:
    index: int
    name: str
    rate: int
    root: int
    bank: str
    top: int
    segs: int
    start: int
    end: int
    loop: int
    loop_len: int
    mode: int
    sub: bool
    source: int

    @property
    def label(self): return f'I{self.index // 8 + 1}{self.index % 8 + 1}'


def unpack12(raw, n):
    """Two 12-bit words in three bytes: [s0 high 8][s0 low 4 | s1 low 4][s1 high 8]."""
    out = []
    for k in range(n):
        i = k + k // 2
        w = (raw[i] << 4 | raw[i + 1] >> 4) if k % 2 == 0 else (raw[i + 1] << 4 | raw[i] & 0xF)
        out.append(w - 0x1000 if w & 0x800 else w)
    return out


class Roland12Image:
    def __init__(self, path):
        d = open(path, 'rb').read()
        if len(d) != DISK_SIZE:
            raise ValueError(f'{len(d)} bytes: a Roland 12-bit sound disk image is {DISK_SIZE} '
                             '(hard-disk areas and other S-50 variants are not handled yet)')
        self.data, self.tones = d, []
        for i in range(NUM_TONES):
            t = d[OFF_TONES + i * TONE_SIZE:OFF_TONES + (i + 1) * TONE_SIZE]
            if t[15] == 0: continue                                   # no wave segments
            self.tones.append(Tone(i, t[:8].decode('latin-1').rstrip(' \0'), 15000 if t[11] else 30000, t[12],
                                   'B' if t[13] else 'A', t[14], t[15], u24(t, 16), u24(t, 19), u24(t, 22),
                                   u24(t, 102), t[25], bool(t[10]), t[9]))
        if not self.tones:
            raise ValueError('no tones with wave data (system disk, blank disk, or not a Roland 12-bit image)')
        for t in self.tones:
            if t.top + t.segs > BANK_SEGS or t.root > 127 or t.mode > 3:
                raise ValueError(f'tone {t.label} has impossible fields: not a Roland 12-bit sound disk?')

    def points(self, t):
        """(start, end, loop) relative to the tone's first word, and which reading fitted."""
        cap, base = t.segs * SEG_WORDS, t.top * SEG_WORDS
        ok = lambda s, e, l: 0 <= s < e <= cap and s <= l <= e
        if ok(t.start, t.end, t.loop): return t.start, t.end, t.loop, 'segment-relative'
        if ok(t.start - base, t.end - base, t.loop - base):
            return t.start - base, t.end - base, t.loop - base, 'bank-relative'
        raise ValueError(f'{t.label} {t.name}: points {t.start}/{t.end}/{t.loop} fit neither reading')

    def audio(self, t):
        bank = OFF_WAVE_B if t.bank == 'B' else OFF_WAVE_A
        o = bank + t.top * SEG_BYTES
        return unpack12(self.data[o:o + t.segs * SEG_BYTES], t.segs * SEG_WORDS)


def write_wav(path, words, rate, root, loop=None, alternate=False):
    pcm = struct.pack('<%dh' % len(words), *(w << 4 for w in words))
    smpl = struct.pack('<9I', 0, 0, round(1e9 / rate), root, 0, 0, 0, 1 if loop else 0, 0)
    if loop: smpl += struct.pack('<6I', 0, 1 if alternate else 0, loop[0], loop[1], 0, 0)
    body = (b'WAVE' + b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 1, rate, rate * 2, 2, 16)
            + b'data' + struct.pack('<I', len(pcm)) + pcm + b'smpl' + struct.pack('<I', len(smpl)) + smpl)
    with open(path, 'wb') as f:
        f.write(b'RIFF' + struct.pack('<I', len(body)) + body)


def cmd_ls(img):
    for t in img.tones:
        kind = f'sub-tone of I{t.source // 8 + 1}{t.source % 8 + 1}' if t.sub else \
               f'{t.segs} seg(s) in bank {t.bank} from {t.top}'
        print(f'{t.label}  {t.name:<8}  {t.rate // 1000} kHz  root {t.root:>3}  '
              f'{LOOP_MODES.get(t.mode, t.mode):<9}  {kind}')


def cmd_wav(img, outdir):
    os.makedirs(outdir, exist_ok=True); n = 0
    for t in img.tones:
        if t.sub: continue                       # sub-tones reuse their source tone's wave data
        try:
            s, e, l, how = img.points(t)
        except ValueError as err:
            print('skip', err); continue
        words = img.audio(t)[s:e]
        mean = sum(words) / max(1, len(words))
        notes = [] if how == 'segment-relative' else ['points read bank-relative']
        if abs(mean) > 1024: notes.append(f'average {mean:+.0f} of 2048: offset-binary data?')
        if t.loop_len and abs(t.loop_len - (e - l)) > 1: notes.append(f'loop length field {t.loop_len} != end - loop {e - l}')
        loop = (l - s, e - s - 1) if t.mode in (0, 1) and l < e - 1 else None
        if t.mode == 3: notes.append('reverse tone: written forwards')
        out = os.path.join(outdir, f'{t.label} {t.name.replace("/", "_") or "TONE"}.wav')
        write_wav(out, words, t.rate, t.root, loop, t.mode == 1); n += 1
        print(out + (f'  ({"; ".join(notes)})' if notes else ''))
    print(f'{n} tone(s) exported')


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('ls'); a.add_argument('image')
    a = sp.add_parser('wav'); a.add_argument('image'); a.add_argument('outdir')
    args = ap.parse_args(argv)
    try:
        img = Roland12Image(args.image)
        cmd_ls(img) if args.cmd == 'ls' else cmd_wav(img, args.outdir)
    except (ValueError, OSError) as e:
        sys.exit(f'error: {e}')


if __name__ == '__main__':
    main()
