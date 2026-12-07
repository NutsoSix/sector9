#!/usr/bin/env python3
"""SECTOR-9 stereo join: pair the mono L/R halves the readers export into one stereo WAV.

Samplers stored stereo as two mono samples whose names end in a side letter after a separator:
Akai writes "PAD-L" / "PAD-R", Roland S-7xx puts 0x7F before the letter (exported as "~").
Nothing on the disk records the pairing, so this is a name rule, and the mono files are kept:
the joined file goes in a "stereo" folder beside them. The separator is required ("KICKL" and
"KICKR" are not a pair). Convention as documented by samplerdisc (ADR-0007, ADR-0017).

  python stereo_join.py FOLDER        join every pair under FOLDER (recursively)
"""
import os, re, struct, sys, wave

SIDE = re.compile(r'^(?:\d{4} )?(?P<base>.+?)[-~\x7f](?P<side>[LR])$', re.I)   # "0012 " = Roland index prefix


def read_wav(path):
    with wave.open(path) as w:
        p = w.getparams()
        frames = w.readframes(p.nframes)
    d = open(path, 'rb').read()
    i = d.find(b'smpl')
    smpl = d[i:i + 8 + struct.unpack_from('<I', d, i + 4)[0]] if i >= 0 else b''
    return p, frames, smpl


def join(left, right, out):
    """Interleave two 16-bit mono WAVs. Loops and root key come from the left side."""
    pl, fl, smpl = read_wav(left)
    pr, fr, _ = read_wav(right)
    if (pl.nchannels, pl.sampwidth, pr.nchannels, pr.sampwidth) != (1, 2, 1, 2):
        return 'not 16-bit mono'
    if pl.framerate != pr.framerate:
        return f'rates differ ({pl.framerate} / {pr.framerate} Hz)'
    n = max(len(fl), len(fr)) // 2
    l = struct.unpack('<%dh' % (len(fl) // 2), fl) + (0,) * (n - len(fl) // 2)
    r = struct.unpack('<%dh' % (len(fr) // 2), fr) + (0,) * (n - len(fr) // 2)
    pcm = struct.pack('<%dh' % (2 * n), *(s for pair in zip(l, r) for s in pair))
    body = (b'WAVE' + b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 2, pl.framerate, pl.framerate * 4, 4, 16)
            + b'data' + struct.pack('<I', len(pcm)) + pcm + smpl)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, 'wb') as f:
        f.write(b'RIFF' + struct.pack('<I', len(body)) + body)
    return '' if len(fl) == len(fr) else f'lengths differ ({len(fl) // 2} / {len(fr) // 2} frames), shorter side padded'


def join_folder(root, quiet=False):
    made = 0
    for d, dirs, files in os.walk(root):
        if os.path.basename(d) == 'stereo': continue
        sides = {}
        for f in sorted(files):
            stem, ext = os.path.splitext(f)
            m = SIDE.match(stem) if ext.lower() == '.wav' else None
            if m: sides.setdefault(m['base'], {})[m['side'].upper()] = os.path.join(d, f)
        for base, s in sorted(sides.items()):
            if set(s) != {'L', 'R'}: continue
            out = os.path.join(d, 'stereo', base + '.wav')
            note = join(s['L'], s['R'], out)
            if note.startswith(('not', 'rates')):
                if not quiet: print(f'skip {base}: {note}')
                continue
            made += 1
            if not quiet: print(out + (f'  ({note})' if note else ''))
    if not quiet: print(f'{made} stereo pair(s) joined')
    return made


if __name__ == '__main__':
    if len(sys.argv) != 2: sys.exit(__doc__)
    join_folder(sys.argv[1])
