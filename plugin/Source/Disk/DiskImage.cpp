#include "DiskImage.h"
#include <tuple>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <cstring>
#include <map>
#include <optional>
#include <set>

namespace disk
{
namespace
{
using u8 = juce::uint8;

inline unsigned le16 (const Bytes& b, size_t o) { return (unsigned) b[o] | (unsigned) b[o + 1] << 8; }
inline unsigned le24 (const Bytes& b, size_t o) { return le16 (b, o) | (unsigned) b[o + 2] << 16; }
inline unsigned le32 (const Bytes& b, size_t o) { return le24 (b, o) | (unsigned) b[o + 3] << 24; }
inline unsigned be (const Bytes& b, size_t o, int len) { unsigned v = 0; for (int i = 0; i < len; ++i) v = v << 8 | b[o + (size_t) i]; return v; }
inline unsigned le16 (const u8* p) { return (unsigned) p[0] | (unsigned) p[1] << 8; }
inline unsigned le32 (const u8* p) { return le16 (p) | (unsigned) p[2] << 16 | (unsigned) p[3] << 24; }

juce::String ascii (const Bytes& b, size_t o, int len)
{
    juce::String s;
    for (int i = 0; i < len; ++i) { const auto c = b[o + (size_t) i]; s += (c >= 32 && c < 127) ? (juce::juce_wchar) c : (juce::juce_wchar) (c == 0x7F ? '~' : ' '); }
    return s.trimEnd();
}

// CD .bin: 2352-byte Mode 1 sectors -> 2048-byte user data.
bool unwrapBin (Bytes& b)
{
    static const u8 sync[12] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    if (b.n < 2352 || b.n % 2352 != 0 || std::memcmp (b.p, sync, 12) != 0) return false;
    juce::MemoryBlock m (b.n / 2352 * 2048);
    for (size_t s = 0; s < b.n / 2352; ++s) std::memcpy ((u8*) m.getData() + s * 2048, b.p + s * 2352 + 16, 2048);
    b.own (std::move (m));
    return true;
}

// ================================================================ Akai S1000 / S3000
class Akai final : public Image
{
public:
    static constexpr size_t flBlock = 0x400, hdBlock = 0x2000;
    static constexpr int fllBlocks = 0x320, flhBlocks = 0x640, partMax = 18, headBlocks = 3, partMaxBlocks = 0x1E00;
    static constexpr unsigned fatFree = 0, fatSys = 0x4000, fatS3Dir = 0x8000, fatEnd = 0xC000;
    static constexpr size_t offVols = 2 + 98 * 2 + 4, offFat = offVols + 100 * 16, offTable = 0x4500;

    struct File { juce::String name; int type; unsigned size, start, osver = 0; };   // S900: osver != 0 = compressed
    struct Part { char letter; size_t start, block; std::vector<unsigned> fat; };
    struct Rec { int part; File file; };

    static bool isHeader (const Bytes& b, size_t o)
    {
        if (! b.has (o, 0xC8) || le16 (b, o) == 0) return false;
        for (unsigned i = 0; i < 98; ++i) if (le16 (b, o + 2 + 2 * i) != ((i * 3333) & 0xFFFF)) return false;
        return le16 (b, o + 0xC6) == ((le16 (b, o) + 47573) & 0xFFFF);
    }

    static juce::String name (const Bytes& b, size_t o)
    {
        juce::String s;
        for (size_t i = 0; i < 12; ++i)
        {
            const int c = b[o + i];
            s += c <= 9 ? (juce::juce_wchar) ('0' + c) : c == 10 ? (juce::juce_wchar) ' '
               : c <= 36 ? (juce::juce_wchar) ('A' + c - 11) : (juce::juce_wchar) (c == 37 ? '#' : c == 38 ? '+' : c == 39 ? '-' : '.');
        }
        return s.trimEnd();
    }

    // S900 names: plain ASCII, 10 characters, zero-padded (akaiutil: akai2ascii900).
    static juce::String name900 (const Bytes& b, size_t o)
    {
        juce::String s;
        for (size_t i = 0; i < 10; ++i)
        {
            const int c = b[o + i];
            if (c == 0) break;
            s += (juce::CharacterFunctions::isLetterOrDigit ((juce::juce_wchar) c) && c < 128) || c == ' ' || c == '#' || c == '+' || c == '-' || c == '.'
                     ? (juce::juce_wchar) c : (juce::juce_wchar) '.';
        }
        return s.trimEnd();
    }

    bool parse (juce::String& error)
    {
        const bool floppySize = bytes.n == (size_t) fllBlocks * flBlock || bytes.n == (size_t) flhBlocks * flBlock;
        if (floppySize && ! isHeader (bytes, 0)) { floppy(); finish(); return true; }
        if (! isHeader (bytes, 0)) { error = "no Akai S1000/S3000 partition header"; return false; }
        if (! harddisk()) { error = "no readable partitions"; return false; }
        finish();
        return true;
    }

    // Samples whose header was refused are listed in the notes, not offered for loading.
    void finish()
    {
        samples.erase (std::remove_if (samples.begin(), samples.end(), [this] (const SampleInfo& s)
                       { if (s.frames == 0) { notes.add (s.id + ": " + s.note); return true; } return false; }), samples.end());
        addStereoPairs();
        // Zones naming a sample that isn't on the disk (or was refused) can't play.
        for (auto& p : programs)
        {
            const auto before = p.zones.size();
            p.zones.erase (std::remove_if (p.zones.begin(), p.zones.end(), [this] (const Zone& z) { return find (z.sampleId) == nullptr; }), p.zones.end());
            if (p.zones.size() < before) p.note = juce::String ((int) (before - p.zones.size())) + " zone(s) name samples not on this disk";
        }
        programs.erase (std::remove_if (programs.begin(), programs.end(), [] (const Program& p) { return p.zones.empty(); }), programs.end());
    }

    // S1000 / S3000 program (akaiutil_file.h): a 150-byte header (S3000: 192) with the keygroup count
    // at byte 42, then that many keygroups of 150 bytes (S3000: 192): key range at 3-4, tune at 5-6,
    // four 24-byte velocity zones from byte 34: sample name 0-11, velocity 12-13, cents 14, semitones 15.
    void addProgram (int part, const juce::String& vol, const File& f)
    {
        std::vector<u8> raw;
        juce::String err;
        if (! readFile ({ part, f }, raw, err)) { notes.add (vol + "/" + f.name + ": " + err); return; }
        const bool s3000 = (f.type & 0x80) != 0;
        const size_t hdr = s3000 ? 192 : 150, kgSize = hdr;
        if (raw.size() < hdr || raw[0] != 1) { notes.add (vol + "/" + f.name + ": not a program header"); return; }
        const int kgnum = raw[42];
        if (raw.size() < hdr + (size_t) kgnum * kgSize) { notes.add (vol + "/" + f.name + ": shorter than its " + juce::String (kgnum) + " keygroups"); return; }
        Program p;
        const auto letter = juce::String::charToString (parts[(size_t) part].letter);
        p.id = "P:" + letter + "/" + vol + "/" + f.name;
        p.name = f.name;
        p.folder = letter + " / " + vol;
        Bytes view;                                   // name() reads through Bytes
        juce::MemoryBlock mb (raw.data(), raw.size());
        view.own (std::move (mb));
        for (int k = 0; k < kgnum; ++k)
        {
            const size_t kg = hdr + (size_t) k * kgSize;
            if (raw[kg] != 2) { p.note = "keygroup " + juce::String (k + 1) + " has the wrong block id; stopped there"; break; }
            const int lo = raw[kg + 3], hi = raw[kg + 4];
            const double kgTune = (signed char) raw[kg + 6] + (signed char) raw[kg + 5] / 100.0;
            for (int z = 0; z < 4; ++z)
            {
                const size_t vz = kg + 34 + (size_t) z * 24;
                const auto sname = name (view, vz);
                if (sname.isEmpty()) continue;
                Zone zone;
                zone.sampleId = letter + "/" + vol + "/" + sname;
                zone.loKey = lo; zone.hiKey = juce::jmax (lo, hi);
                zone.loVel = juce::jlimit (1, 127, (int) raw[vz + 12]);
                zone.hiVel = juce::jlimit (zone.loVel, 127, (int) raw[vz + 13]);
                zone.tune = kgTune + (signed char) raw[vz + 15] + (signed char) raw[vz + 14] / 100.0;
                // Pan +/-50 at 18 (the factory WORK STATION floppy pans every L/R pair -50/+50) and playback
                // mode at 19 (akaiutil: 0 as sample, 1 loop in release, 2 loop until release, 3 no loop, 4 to end;
                // the factory drum kit uses 4). Loudness (16) and filter (17) offsets are not read: no source
                // gives their scale.
                zone.pan = juce::jlimit (-1.0f, 1.0f, (signed char) raw[vz + 18] / 50.0f);
                zone.playMode = raw[vz + 19] <= 4 ? raw[vz + 19] : 0;
                p.zones.push_back (zone);
            }
        }
        programs.push_back (std::move (p));
    }

    // Directory entries from `src` (the image, or a joined two-block S3000 directory).
    static std::vector<File> entries (const Bytes& src, size_t o, int count, bool strict, bool s900 = false)
    {
        static const std::set<int> valid { 'p', 's', 'd', 'x', 'm', 'q', 't', 'h', 'S', 'P' };
        std::vector<File> out;
        for (int i = 0; i < count; ++i)
        {
            const size_t e = o + (size_t) i * 24;
            if (! src.has (e, 24)) break;
            const int t = src[e + 16];
            if (t == 0x00 || t == 0xFF) continue;
            if (strict && valid.count (t & 0x7F) == 0) break;
            if (strict && (le24 (src, e + 17) == 0 || le16 (src, e + 20) == 0)) continue;
            out.push_back ({ s900 ? name900 (src, e) : name (src, e), t, le24 (src, e + 17), le16 (src, e + 20), le16 (src, e + 22) });
        }
        return out;
    }

    void addVolume (int part, const juce::String& vol, const std::vector<File>& files)
    {
        for (auto& f : files)
            if (f.type == 'p' || f.type == ('p' | 0x80)) addProgram (part, vol, f);
            else if (f.type == 'P') addProgram900 (part, vol, f);
        for (auto& f : files)
        {
            if (f.type != 's' && f.type != ('s' | 0x80) && f.type != 'S') continue;
            SampleInfo s;
            s.id = juce::String::charToString (parts[(size_t) part].letter) + "/" + vol + "/" + f.name;
            s.folder = juce::String::charToString (parts[(size_t) part].letter) + " / " + vol;
            s.name = f.name;
            s.index = (int) recs.size();
            recs.push_back ({ part, f });
            juce::String err;
            if (! header (s, err)) s.note = err;
            samples.push_back (s);
        }
    }

    bool floppy()
    {
        const int nblk = (int) (bytes.n / flBlock);
        format = juce::String ("Akai floppy, ") + (nblk == flhBlocks ? "high" : "low") + " density";
        Part p { 'A', 0, flBlock, {} };
        for (int i = 0; i < nblk; ++i) p.fat.push_back (le16 (bytes, 0x600 + 2 * (size_t) i));
        const size_t lbl = 0x600 + 2 * (size_t) nblk;
        label = name (bytes, lbl);
        bool blank = true;                                  // S900 floppies have no label: all zero bytes
        for (size_t i = 0; i < 12; ++i) blank &= bytes[lbl + i] == 0;
        if (label.isEmpty() || blank) label = "VOLUME 001";
        parts.push_back (p);
        // OS version 0 in the label marks an S900 / S950 floppy (akaiutil: AKAI_OSVER_S900VOL).
        const bool s900 = bytes[16] != 0xFF && le16 (bytes, lbl + 14) == 0;
        if (s900) format = "Akai S900 / S950 floppy";
        if (bytes[16] == 0xFF) addVolume (0, label, entries (bytes, (nblk == flhBlocks ? 5 : 4) * flBlock, 510, false));
        else                   addVolume (0, label, entries (bytes, 0, 64, false, s900));
        return true;
    }

    bool harddisk()
    {
        const size_t total = bytes.n / hdBlock;
        format = "Akai hard disk / CD-ROM";
        std::vector<unsigned> sizes;
        const int n = bytes[offTable];
        if (n > 0 && n <= partMax)
        {
            unsigned sum = 0;
            for (int i = 0; i < n; ++i) { sizes.push_back (le16 (bytes, offTable + 2 + 2 * (size_t) i)); sum += sizes.back(); }
            if (sum != le16 (bytes, offTable + 2 + 2 * (size_t) n)) sizes.clear();
        }
        size_t start = 0;
        const int count = sizes.empty() ? partMax : (int) sizes.size();
        for (int pi = 0; pi < count; ++pi)
        {
            if (start + headBlocks > total) break;
            const size_t off = start * hdBlock;
            unsigned size = le16 (bytes, off);
            if (! isHeader (bytes, off) || (! sizes.empty() && size != sizes[(size_t) pi]))
            {
                if (sizes.empty()) break;
                notes.add ("partition " + juce::String::charToString ((juce::juce_wchar) ('A' + pi)) + " declared but not in this image");
                start += sizes[(size_t) pi];
                continue;
            }
            if (start + size > total) { notes.add ("image is truncated"); size = (unsigned) (total - start); }
            Part p { (char) ('A' + pi), start, hdBlock, {} };
            for (unsigned i = 0; i < juce::jmin (size, (unsigned) partMaxBlocks); ++i) p.fat.push_back (le16 (bytes, off + offFat + 2 * i));
            parts.push_back (p);
            const int partIndex = (int) parts.size() - 1;
            for (int vi = 0; vi < 100; ++vi)
            {
                const size_t e = off + offVols + 16 * (size_t) vi;
                const int vt = bytes[e + 12];
                const unsigned dblk = le16 (bytes, e + 14);
                if (! (dblk >= (unsigned) headBlocks && dblk < size)) continue;
                const auto& fat = parts.back().fat;
                std::vector<File> files;
                const unsigned next = dblk < fat.size() ? fat[dblk] : fatFree;
                if ((vt == 3 || vt == 7) && next != fatFree && next != fatSys && next != fatS3Dir && next != fatEnd && next < size)
                {
                    // S3000 / CD3000 directory: two chained blocks, read as one run of 510 entries
                    if (! bytes.has ((start + dblk) * hdBlock, hdBlock) || ! bytes.has ((start + next) * hdBlock, hdBlock)) continue;
                    juce::MemoryBlock two (2 * hdBlock);
                    std::memcpy (two.getData(), bytes.p + (start + dblk) * hdBlock, hdBlock);
                    std::memcpy ((u8*) two.getData() + hdBlock, bytes.p + (start + next) * hdBlock, hdBlock);
                    Bytes joined;
                    joined.own (std::move (two));
                    files = entries (joined, 0, 510, true);
                }
                else
                    files = entries (bytes, (start + dblk) * hdBlock, 126, true);
                if (vt == 0 && files.empty()) continue;       // never-used slot (type 0 can be a deleted volume)
                addVolume (partIndex, name (bytes, e), files);
            }
            start += sizes.empty() ? size : sizes[(size_t) pi];
        }
        return ! parts.empty();
    }

    // Follows the file's block chain; `limit` stops early (headers need only the first block).
    bool readFile (const Rec& r, std::vector<u8>& out, juce::String& error, size_t limit = SIZE_MAX) const
    {
        const auto& p = parts[(size_t) r.part];
        std::set<unsigned> seen;
        unsigned blk = r.file.start;
        const size_t want = juce::jmin ((size_t) r.file.size, limit);
        out.clear();
        while (out.size() < want)
        {
            if (blk >= p.fat.size() || ! seen.insert (blk).second) { error = "broken block chain"; return false; }
            const size_t o = (p.start + blk) * p.block;
            if (! bytes.has (o, p.block)) { error = "block past the end of the image"; return false; }
            out.insert (out.end(), bytes.p + o, bytes.p + o + p.block);
            const unsigned next = p.fat[blk];
            if (next == fatEnd || next == fatFree || next == fatSys || next == fatS3Dir) break;   // 0x8000 also ends S900 files
            blk = next;
        }
        if (out.size() < want) { error = "chain ends early"; return false; }
        out.resize (want);
        return true;
    }

    // Fills rate/root/loop/frames from the sample header; false = refused (the reason in error).
    bool header (SampleInfo& s, juce::String& error) const
    {
        std::vector<u8> raw;
        const auto& r = recs[(size_t) s.index];
        if (r.file.type == 'S') return header900 (s, r, error);
        if (! readFile (r, raw, error, 192)) return false;
        if (raw.size() < 150 || raw[0] != 3) { error = "not a sample header: data belongs to another file"; return false; }
        const size_t hdr = (r.file.type & 0x80) ? 192 : 150;
        const unsigned frames = le32 (&raw[26]);
        if (hdr + 2 * (size_t) frames != r.file.size) { error = "header length disagrees with the directory: data belongs to another file"; return false; }
        const unsigned rate = le16 (&raw[138]);
        if (rate < 4000 || rate > 50000) { error = "unusable sample rate " + juce::String (rate) + " Hz"; return false; }
        s.rate = rate; s.root = raw[2]; s.frames = (int) frames;
        // A hold loop (dwell 9999) if there is one; else the first timed loop (dwell in ms), which the
        // engine repeats for that long and then plays on.
        for (int pass = 0; pass < 2 && s.loopStart < 0; ++pass)
            for (int i = 0; i < juce::jmin ((int) raw[16], 8); ++i)
            {
                const u8* l = &raw[38 + 12 * (size_t) i];
                const unsigned at = le32 (l), len = le32 (l + 6), dwell = le16 (l + 10);
                if (! (len > 0 && len <= at && at - len + 1 < frames)) continue;
                if (pass == 0 ? dwell != 9999 : (dwell == 0 || dwell >= 9999)) continue;
                s.loopStart = (int) (at - len);
                s.loopEnd = (int) juce::jmin (at, frames - 1);
                if (pass == 1) { s.loopType = 3; s.dwellMs = (int) dwell; }
                break;
            }
        return true;
    }

    bool pcm (const SampleInfo& s, std::vector<juce::int16>& out, juce::String& error) const override
    {
        if (s.note.isNotEmpty() && s.frames == 0) { error = s.note; return false; }
        std::vector<u8> raw;
        const auto& r = recs[(size_t) s.index];
        if (! readFile (r, raw, error)) return false;
        if (r.file.type == 'S') return pcm900 (raw, r.file.osver != 0, s.frames, out, error);
        const size_t hdr = (r.file.type & 0x80) ? 192 : 150;
        if (raw.size() < hdr + 2 * (size_t) s.frames) { error = "file shorter than its header says"; return false; }
        out.resize ((size_t) s.frames);
        for (size_t i = 0; i < out.size(); ++i) out[i] = (juce::int16) le16 (&raw[hdr + 2 * i]);
        return true;
    }

    // S900 / S950 sample (akaiutil_file.h; Akai's S900 SysEx spec gives the same fields): 60-byte header.
    // 16 sample count, 20 rate, 22 pitch in 1/16 semitones (C3 = 960 = MIDI 60), 26 replay mode 'O' one-shot,
    // 'L' loop, 'A' alternating, 28 end point, 32 start point, 36 loop length, 43 'R' reversed. The loop
    // runs back from the end point (akaiutil writes end = loop length = sample count for a whole-sample loop).
    static constexpr size_t hdr900 = 60;
    bool header900 (SampleInfo& s, const Rec& r, juce::String& error) const
    {
        std::vector<u8> raw;
        if (! readFile (r, raw, error, hdr900)) return false;
        if (raw.size() < hdr900) { error = "too short for an S900 sample header"; return false; }
        const unsigned frames = le32 (&raw[16]), rate = le16 (&raw[20]);
        if (rate < 4000 || rate > 50000) { error = "unusable sample rate " + juce::String (rate) + " Hz"; return false; }
        if (frames == 0 || frames > 0x800000) { error = "unusable sample count"; return false; }
        if (r.file.osver == 0 && (size_t) r.file.size < hdr900 + 3 * (size_t) ((frames + 1) / 2))
        { error = "header length disagrees with the directory: data belongs to another file"; return false; }
        s.rate = rate; s.frames = (int) frames;
        s.root = juce::jlimit (0, 127, (int) ((le16 (&raw[22]) + 8) / 16));
        const unsigned end = le32 (&raw[28]), len = le32 (&raw[36]);
        const int mode = raw[26];
        if ((mode == 'L' || mode == 'A') && len > 1 && len <= end && end <= frames)
        { s.loopStart = (int) (end - len); s.loopEnd = (int) end - 1; s.loopType = mode == 'A' ? 1 : 0; }
        s.reverse = raw[43] == 'R';
        return true;
    }

    // Packed: two halves of (n + 1) / 2 words; the first half's words are bytes 2i+1 (high) and the top
    // nibble of 2i; the second half's are bytes 2h+i (high) and the bottom nibble of 2i. Compressed: a 4-bit
    // code (MSB first); 0-3 repeat the increment 10 (code 0) or `code` times; 4-15 bring 10 sign bits and 10
    // changes of 16 - code bits to the increment. The value's low 12 bits are the sample. (akaiutil)
    static bool pcm900 (const std::vector<u8>& raw, bool compressed, int frames, std::vector<juce::int16>& out, juce::String& error)
    {
        if (raw.size() < hdr900) { error = "too short for an S900 sample"; return false; }
        const u8* d = raw.data() + hdr900;
        const size_t avail = raw.size() - hdr900, n = (size_t) frames;
        out.assign (n, 0);
        if (! compressed)
        {
            const size_t h = (n + 1) / 2;
            if (avail < 3 * h) { error = "file shorter than its header says"; return false; }
            for (size_t i = 0; i < h; ++i)
            {
                out[i] = (juce::int16) ((d[2 * i + 1] << 8) | (d[2 * i] & 0xF0));
                if (h + i < n) out[h + i] = (juce::int16) ((d[2 * h + i] << 8) | ((d[2 * i] << 4) & 0xF0));
            }
            return true;
        }
        const size_t total = avail * 8;
        auto get = [d] (size_t pos, int k)
        {
            unsigned v = 0;
            for (int i = 0; i < k; ++i, ++pos) v = (v << 1) | ((d[pos >> 3] >> (7 - (pos & 7))) & 1u);
            return v;
        };
        unsigned val = 0, inc = 0;
        size_t pos = 0, w = 0;
        while (w < n && total - pos >= 4)
        {
            const unsigned code = get (pos, 4);
            pos += 4;
            if (code < 4)
            {
                for (unsigned i = 0; i < (code == 0 ? 10u : code) && w < n; ++i) { val += inc; out[w++] = (juce::int16) ((val & 0xFFF) << 4); }
                continue;
            }
            const int k = 16 - (int) code;
            if (total - pos < (size_t) (10 * (1 + k))) break;
            for (int i = 0; i < 10 && w < n; ++i)
            {
                const unsigned dv = get (pos + 10 + (size_t) (i * k), k);
                inc = get (pos + (size_t) i, 1) ? inc - dv : inc + dv;
                val += inc;
                out[w++] = (juce::int16) ((val & 0xFFF) << 4);
            }
            pos += (size_t) (10 * (1 + k));
        }
        return true;
    }

    // S900 program (akaiutil_file.h; Akai's S900 SysEx spec names the same fields): 38-byte header, keygroup
    // count at 23, then 70-byte keygroups: high key 0, low key 1, velocity switch 2 (velocity >= it plays the
    // 2nd, "loud", sample; 0 = no soft sample, 128 = no loud one), flags 18 (bit 0 transpose disabled: every
    // key at the root pitch; bit 1 velocity crossfade; bit 3 one-shot trigger; bit 5 the crossfade's 50 %
    // point is set), soft sample name 24-33, crossfade 50 % velocity 38, tune 42-43 (signed, 1/16 semitone),
    // loudness 45 (signed, 0.375 dB steps); loud sample name 46-55, tune 64-65, loudness 67. Not read: filter
    // (no cutoff scale), envelopes, positional crossfade, output assignment.
    void addProgram900 (int part, const juce::String& vol, const File& f)
    {
        std::vector<u8> raw;
        juce::String err;
        if (! readFile ({ part, f }, raw, err)) { notes.add (vol + "/" + f.name + ": " + err); return; }
        constexpr size_t hdr = 38, kgSize = 70;
        if (raw.size() < hdr) { notes.add (vol + "/" + f.name + ": not an S900 program"); return; }
        const int kgnum = raw[23];
        if (raw.size() < hdr + (size_t) kgnum * kgSize) { notes.add (vol + "/" + f.name + ": shorter than its " + juce::String (kgnum) + " keygroups"); return; }
        Program p;
        const auto letter = juce::String::charToString (parts[(size_t) part].letter);
        p.id = "P:" + letter + "/" + vol + "/" + f.name;
        p.name = f.name;
        p.folder = letter + " / " + vol;
        Bytes view;
        juce::MemoryBlock mb (raw.data(), raw.size());
        view.own (std::move (mb));
        bool approxFade = false;
        for (int k = 0; k < kgnum; ++k)
        {
            const size_t kg = hdr + (size_t) k * kgSize;
            const int hi = raw[kg], lo = raw[kg + 1], vsw = juce::jlimit (0, 128, (int) raw[kg + 2]), flags = raw[kg + 18];
            const bool xfade = (flags & 0x02) != 0;
            const int mid = (flags & 0x20) != 0 ? juce::jlimit (1, 126, (int) raw[kg + 38]) : 64;
            approxFade |= xfade;
            for (int which = 0; which < 2; ++which)                 // 0 soft, 1 loud
            {
                const size_t at = kg + (which == 0 ? 24 : 46);
                const auto sname = name900 (view, at);
                if (sname.isEmpty()) continue;
                Zone zone;
                zone.sampleId = letter + "/" + vol + "/" + sname;
                zone.loKey = juce::jmin (lo, hi); zone.hiKey = juce::jmax (lo, hi);
                if (xfade) { zone.velFade = which == 0 ? 2 : 1; zone.fadeMid = mid; }
                else if (which == 0) { if (vsw == 0) continue; zone.hiVel = juce::jmin (127, vsw - 1); }
                else                 { if (vsw >= 128) continue; zone.loVel = juce::jmax (1, vsw); }
                const size_t tu = kg + (which == 0 ? 42 : 64);
                zone.tune = (juce::int16) le16 (&raw[tu]) / 16.0;
                zone.level = juce::Decibels::decibelsToGain ((signed char) raw[kg + (which == 0 ? 45 : 67)] * 0.375f);
                zone.fixedPitch = (flags & 0x01) != 0;
                zone.playMode = (flags & 0x08) != 0 ? 4 : 0;
                p.zones.push_back (zone);
            }
        }
        if (approxFade) p.note = "velocity crossfade: straight lines through its 50 % point (the curve is not documented)";
        programs.push_back (std::move (p));
    }

    std::vector<Part> parts;
    std::vector<Rec> recs;
};

// ================================================================ Ensoniq EPS / EPS-16+ / ASR
class Ensoniq final : public Image
{
public:
    static constexpr size_t block = 512, blkHdr = 10;
    static constexpr int instWords = 323, layerWords = 107, wsWords = 139;

    struct Ws { size_t file; size_t off; int number, end; };    // file: index into files
    struct FileRef { unsigned start = 0, blocks = 0; bool efe = false; };
    std::vector<FileRef> files;             // where each instrument lives; read again on demand
    std::vector<Ws> ws;
    static constexpr int maxDepth = 16;     // directories nest a few levels; a loop of links must not recurse forever

    std::vector<u8> read (const FileRef& f) const
    {
        if (f.efe) return { bytes.p + 512, bytes.p + bytes.n };
        std::vector<u8> data;
        std::set<unsigned> seen;
        for (unsigned blk = f.start; blk > 2 && data.size() < (size_t) f.blocks * block; blk = fat (blk))
        {
            if (! seen.insert (blk).second || ! bytes.has ((size_t) blk * block, block)) break;
            data.insert (data.end(), bytes.p + (size_t) blk * block, bytes.p + (size_t) (blk + 1) * block);
        }
        return data;
    }

    static bool isEfe (const Bytes& b)
    {
        return b.n > 0x200 && b[0] == '\r' && b[1] == '\n' && b[0x31] == 0x1A && ! (b[0x4E] == '\r' && b[0x4F] == '\n');
    }

    bool parse (juce::String& error)
    {
        if (isEfe (bytes))
        {
            if (bytes[0x32] != 0x03) { error = "that .efe is not an instrument"; return false; }
            format = "Ensoniq instrument file (.efe)";
            files.push_back ({ 0, 0, true });
            addInstrument (0, read (files[0]), {}, "");
            return true;
        }
        unwrapGiebler();
        unwrapGkh();
        if (format.isEmpty()) format = unwrapBin (bytes) ? "Ensoniq CD-ROM (.bin)" : "Ensoniq disk image";
        auto sig = [&] (size_t blk, size_t o, const char* s) { return bytes[blk * block + o] == (u8) s[0] && bytes[blk * block + o + 1] == (u8) s[1]; };
        if (! (sig (1, 38, "ID") && sig (2, 28, "OS") && sig (4, 510, "DR") && sig (5, 510, "FB")))
        { error = "no Ensoniq ID/OS/DR/FB signatures"; return false; }
        label = ascii (bytes, block + 31, 7);
        std::set<unsigned> seen;
        walk (3, "", seen, 0);
        return true;
    }

    // Giebler .gkh: "TDDFI", a u16 tag count at 6, 10-byte tags from 8; tag 0x0A the geometry (u16 tracks,
    // sides, sectors, sector size from +2), tag 0x0B the data offset (u32 at +6); the disk follows as a plain
    // image. Not published: what Ensoniq's 15 EPS-16 Plus factory disks in .gkh show (each one's data is the
    // same disk's .img byte for byte); tools/ensoniq_reader.py gkh_body() has the same rules.
    void unwrapGkh()
    {
        if (! (bytes.n >= 8 && std::memcmp (bytes.p, "TDDFI", 5) == 0)) return;
        auto u16le = [&] (size_t o) { return (size_t) (bytes[o] | bytes[o + 1] << 8); };
        size_t geo[4] = {}, off = 0;
        bool hasGeo = false, hasOff = false;
        const size_t tags = u16le (6);
        for (size_t t = 0; t < tags; ++t)
        {
            const size_t e = 8 + 10 * t;
            if (e + 10 > bytes.n) return;
            if (bytes[e] == 0x0A) { for (int k = 0; k < 4; ++k) geo[k] = u16le (e + 2 + 2 * (size_t) k); hasGeo = true; }
            if (bytes[e] == 0x0B) { off = (size_t) le32 (bytes, e + 6); hasOff = true; }
        }
        const size_t size = geo[0] * geo[1] * geo[2] * geo[3];
        if (! hasGeo || ! hasOff || geo[3] != block || size == 0 || off > bytes.n || size > bytes.n - off) return;
        juce::MemoryBlock m (bytes.p + off, size);
        bytes.own (std::move (m));
        format = "Ensoniq Giebler .gkh disk image";
    }

    void unwrapGiebler()
    {
        if (! (bytes.n > 0x200 && bytes[0] == '\r' && bytes[1] == '\n' && bytes[0x4E] == '\r' && bytes[0x4F] == '\n')) return;
        const int kind = bytes[0x1FF];
        size_t mo = 0; int n = 0;
        if (kind == 0x03 || kind == 0x07) { mo = 0xA0; n = 1600; }
        if (kind == 0xCB || kind == 0xCC) { mo = 0x60; n = 3200; }
        if (mo == 0 || ! (bytes[mo - 3] == '\r' && bytes[mo - 2] == '\n' && bytes[mo - 1] == 0x1A)) return;
        juce::MemoryBlock m ((size_t) n * block, true);
        size_t pos = 0x200;
        for (int i = 0; i < n; ++i)
            if (! ((bytes[mo + (size_t) (i >> 3)] >> (7 - (i & 7))) & 1))
            {
                const size_t len = juce::jmin (block, bytes.n > pos ? bytes.n - pos : 0);
                if (len > 0) std::memcpy ((u8*) m.getData() + (size_t) i * block, bytes.p + pos, len);
                pos += block;
            }
        bytes.own (std::move (m));
        format = "Ensoniq Giebler disk image";
    }

    unsigned fat (unsigned n) const { return be (bytes, (5 + n / 170) * block + (n % 170) * 3, 3); }

    void walk (unsigned first, const juce::String& path, std::set<unsigned>& seen, int depth)
    {
        if (depth > maxDepth) { notes.add (path + ": directories nested too deep, not read"); return; }
        if (! seen.insert (first).second || ! bytes.has ((size_t) (first + 1) * block, block)) return;
        for (int i = 0; i < 39; ++i)
        {
            const size_t e = first * block + (size_t) i * 26;
            const int type = bytes[e + 1];
            if (type == 0x00 || type == 0x08) continue;
            const auto name = ascii (bytes, e + 2, 12);
            const unsigned nblocks = be (bytes, e + 14, 2), start = be (bytes, e + 18, 4);
            const auto child = path + "/" + name;
            if (type == 0x02) { walk (start, child, seen, depth + 1); continue; }
            if (type != 0x03) continue;
            if (bytes[e + 22] != 0) { notes.add (child + ": part of a multi-disk instrument, skipped"); continue; }
            files.push_back ({ start, nblocks, false });
            addInstrument (files.size() - 1, read (files.back()), child + "/", child.substring (1).replace ("/", " / "));
        }
    }

    static int hi (const std::vector<u8>& b, size_t o, int w) { return o + blkHdr + 2 * (size_t) w < b.size() ? b[o + blkHdr + 2 * (size_t) w] : 0; }
    static unsigned hi32 (const std::vector<u8>& b, size_t o, int w) { unsigned v = 0; for (int i = 0; i < 4; ++i) v = v << 8 | (unsigned) hi (b, o, w + i); return v; }
    static size_t ptr (const std::vector<u8>& b, int w) { return ((size_t) hi (b, 0, w) << 8 | (size_t) hi (b, 0, w + 1)) * 16; }
    static juce::String nm (const std::vector<u8>& b, size_t o) { juce::String s; for (int i = 0; i < 12; ++i) { auto c = hi (b, o, i); s += (c >= 32 && c < 127) ? (juce::juce_wchar) c : ' '; } return s.trimEnd(); }

    // The instrument as programs, following its own patch settings (EPS External Command Specification,
    // MKB2, 7.1/7.2): instrument word 17 + n is patch n's layer bitmap (patch 0 = no patch button held),
    // word 21 the layers that sound on key-down, 26-27 the key range, 28 the transposition; layer offsets
    // at 45-60; a layer's words 15-16 are its velocity range and 19-106 its map: one wavesample per key,
    // A0-C8 (MIDI 21-108). Each run of keys on one wavesample is a zone, at the wavesample's root (word 80).
    // The map decides, not the wavesample's own key-range words (132-133): on the real ASR-10 "BLUES DRUMS"
    // they overlap by a key where the map gives it to the neighbour. Patch 0 is the program; patches 1-3,
    // when they differ, are offered as "NAME [Pn]". Layers in the patch that are also in word 22 sound on
    // key-up (release sounds), with the key's note-on velocity; their own envelopes are not read, so they
    // play to the end of the sample, unlooped.
    void addProgram (const std::vector<u8>& b, const juce::String& prefix, const juce::String& folder, const juce::String& inst)
    {
        if (b.size() < blkHdr + 2 * 64) return;
        const int keyDown = hi (b, 0, 21), keyUp = hi (b, 0, 22), lo = hi (b, 0, 26), top = hi (b, 0, 27);
        const int transpose = (signed char) hi (b, 0, 28);
        std::set<int> seen;
        for (int patch = 0; patch < 4; ++patch)
        {
            const int layers = hi (b, 0, 17 + patch) & keyDown, upLayers = hi (b, 0, 17 + patch) & keyUp;
            if ((layers | upLayers) == 0 || ! seen.insert (layers | (upLayers << 8)).second) continue;
            Program p;
            p.id = "P:" + prefix + (patch > 0 ? "#" + juce::String (patch) : juce::String());
            p.name = inst + (patch > 0 ? " [P" + juce::String (patch) + "]" : juce::String());
            p.folder = folder.isEmpty() ? inst : folder;
            for (int L16 = 0; L16 < 16; ++L16)
            {
                const int L = L16 % 8;
                const bool onRelease = L16 >= 8;
                if ((((onRelease ? upLayers : layers) >> L) & 1) == 0) continue;
                const size_t lo8 = ptr (b, 45 + 2 * L);
                if (lo8 == 0 || lo8 + blkHdr + 2 * (size_t) layerWords > b.size()) continue;
                const int vlo = juce::jlimit (1, 127, hi (b, lo8, 15)), vhi = juce::jlimit (vlo, 127, hi (b, lo8, 16));
                // (Factory layers all carry 0-127; a layer with an empty range would never sound.)
                for (int key = 0; key < 88;)
                {
                    const int k = hi (b, lo8, 19 + key);
                    int end = key;
                    while (end + 1 < 88 && hi (b, lo8, 19 + end + 1) == k) ++end;
                    const int first = key + 21, last = end + 21;
                    key = end + 1;
                    const size_t o = k > 0 && k <= 127 ? ptr (b, 61 + 2 * k) : 0;
                    if (o == 0 || o + blkHdr + 2 * (size_t) wsWords > b.size()) continue;
                    const int copyOf = hi (b, o, 12);             // a copy plays another wavesample's audio
                    Zone z;
                    z.sampleId = prefix + "WS" + juce::String (copyOf ? copyOf : k).paddedLeft ('0', 3);
                    z.loKey = juce::jmax (first, lo); z.hiKey = juce::jmin (last, top);
                    if (z.hiKey < z.loKey) continue;                  // outside the instrument's key range
                    z.loVel = vlo; z.hiVel = vhi;
                    z.root = hi (b, o, 80);
                    z.tune = transpose;
                    z.onRelease = onRelease;
                    if (find (z.sampleId) != nullptr) p.zones.push_back (z);
                }
            }
            if (! p.zones.empty()) programs.push_back (std::move (p));
        }
    }

    void addInstrument (size_t fi, const std::vector<u8>& b, const juce::String& prefix, const juce::String& folder)
    {
        if (b.size() < blkHdr + 2 * (size_t) instWords) { notes.add (prefix + ": too short for an instrument"); return; }
        const auto inst = nm (b, 0);
        static const char* noteNames[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        for (int k = 1; k < 128; ++k)
        {
            const size_t o = ptr (b, 61 + 2 * k);
            if (o == 0 || o + blkHdr + 2 * (size_t) wsWords > b.size()) continue;
            if (hi (b, o, 12) != 0) continue;                         // copy: shares another wavesample's audio
            const int period = hi (b, o, 131), end = (int) (hi32 (b, o, 119) >> 9);
            const size_t audio = o + blkHdr + 2 * (size_t) wsWords;
            // A period under 12 (1.6 us units; 12 = 52.1 kHz, the EPS family's highest rate) is no rate:
            // Ensoniq's own EPS-16 Plus factory disks store 0 or 1 on 50 of their 295 wavesamples, audio
            // present. Where their rate is kept is not documented, so they are left out rather than played
            // at a wrong speed.
            if (period < 12) { notes.add (prefix + "WS" + juce::String (k) + ": no usable sample rate stored (sample period " + juce::String (period) + "), left out"); continue; }
            if (end <= 0 || audio + 2 * (size_t) end > b.size()) { notes.add (prefix + "WS" + juce::String (k) + ": audio missing"); continue; }
            SampleInfo s;
            s.id = prefix + "WS" + juce::String (k).paddedLeft ('0', 3);
            s.folder = folder.isEmpty() ? inst : folder;
            const int lo = hi (b, o, 132), hiKey = hi (b, o, 133);
            s.name = "WS" + juce::String (k).paddedLeft ('0', 3) + " " + noteNames[lo % 12] + juce::String (lo / 12 - 1)
                   + "-" + noteNames[hiKey % 12] + juce::String (hiKey / 12 - 1);
            s.rate = (double) juce::roundToInt (1.0 / (period * 1.6e-6));
            s.root = hi (b, o, 80);
            s.frames = end;
            const int mode = hi (b, o, 114), ls = (int) (hi32 (b, o, 123) >> 9), le = (int) (hi32 (b, o, 127) >> 9);
            if ((mode == 2 || mode == 3 || mode == 4) && ls >= 0 && ls < le && le <= end) { s.loopStart = ls; s.loopEnd = le - 1; }
            s.loopType = mode == 3 ? 1 : mode == 4 ? 2 : 0;      // 3 bidirectional, 4 loop and release
            s.reverse = mode == 1;                                // backward, no loop
            s.index = (int) ws.size();
            ws.push_back ({ fi, audio, k, end });
            samples.push_back (s);
        }
        addProgram (b, prefix, folder, inst);
    }

    bool pcm (const SampleInfo& s, std::vector<juce::int16>& out, juce::String&) const override
    {
        const auto& w = ws[(size_t) s.index];
        const auto b = read (files[w.file]);
        if (b.size() < w.off + 2 * (size_t) w.end) return false;
        out.resize ((size_t) w.end);
        for (size_t i = 0; i < out.size(); ++i) out[i] = (juce::int16) (b[w.off + 2 * i] << 8 | b[w.off + 2 * i + 1]);
        return true;
    }
};

// ================================================================ Roland S-750 / S-760 / S-770 / DJ-70
class RolandS7 final : public Image
{
public:
    static constexpr size_t block = 512, cluster = 9216, fatBlk = 1028, sdirBlk = 1644, sparmBlk = 4780, dataBlk = 5548;
    struct Rec { unsigned first, count, loopMode; unsigned a[5]; };
    std::vector<Rec> recs;
    bool floppy = false;
    unsigned fsBlocks = 0;

    // Floppies, measured on 54 real high-density floppies (Roland's S-770 library RSB-L701..L711, sound disk
    // versions 2.0Q and 2.14; tools/roland_reader.py has the same rules). Header +0x100 the disk's number in
    // its set, +0x101 1 when the volume spans several disks, +0x106 u16 counts (volumes, performances,
    // patches, partials, samples), +0x180 the label. Name directories of 16 bytes: performances block 9,
    // patches 11, partials 15, samples 23. Records: performances 39 (256 bytes), patches 71 (256), partials
    // 135 (128), samples 199 (48, ten a block). Audio from block 252 in 18-block clusters, 146 to a high-density
    // disk; a sample's first cluster is disk << 8 | cluster and runs on into the next disk at cluster 0
    // (2.14 starts numbering at 5). On those disks every set's cluster total matched its header, and a sample
    // crossing to the next disk joins it without a jump. Every disk of a set repeats the records, so any one
    // lists the whole set; the others are found next to it (same size and records), else the samples on
    // them are left out with a note.
    static constexpr size_t flPerfDir = 9, flPatchDir = 11, flPartialDir = 15, flSampleDir = 23,
                            flPerf = 39, flPatch = 71, flPartial = 135, flSample = 199, flData = 252;
    static constexpr unsigned flRoomPerf = 64, flRoomPatch = 128, flRoomPartial = 256, flRoomSample = 530;
    std::map<int, Bytes> others;                 // the other disks of this floppy's set, by number
    size_t perDisk = 146;

    // What the disks of one set share: the header but the disk number, the names, the records, and the
    // sample records (the last 32 bytes of each sample block differ from disk to disk).
    static bool sameSet (const Bytes& a, const Bytes& b)
    {
        if (a.n != b.n || std::memcmp (a.p + 0x101, b.p + 0x101, 0x11) != 0 || std::memcmp (a.p + 0x180, b.p + 0x180, 16) != 0) return false;
        if (std::memcmp (a.p + flPerfDir * block, b.p + flPerfDir * block, (flSample - flPerfDir) * block) != 0) return false;
        for (size_t blk = flSample; blk < flData; ++blk)
            if (std::memcmp (a.p + blk * block, b.p + blk * block, 480) != 0) return false;
        return true;
    }

    void findSet()
    {
        if (source == juce::File() || ! source.existsAsFile()) return;
        for (auto& f : source.getParentDirectory().findChildFiles (juce::File::findFiles, false))
        {
            if (f == source || f.getSize() != (juce::int64) bytes.n) continue;
            Bytes b;
            if (! b.openFile (f) || b.n != bytes.n || std::memcmp (b.p + 4, "S770 MR25A", 10) != 0 || b[15] != bytes[15]) continue;
            const int no = b[0x100];
            if (no != bytes[0x100] && others.count (no) == 0 && sameSet (bytes, b))
            {
                others.emplace (no, std::move (b));
                volumeFiles.add (f.getFullPathName());
            }
        }
        if (! volumeFiles.isEmpty())
        {
            volumeFiles.add (source.getFullPathName());
            volumeFiles.sort (true);
        }
    }

    // The disk (0 = this one's set's first) and byte offset of a floppy sample's k-th cluster.
    std::pair<int, size_t> floppyCluster (const Rec& r, unsigned k) const
    {
        const size_t c = (r.first >> 8) * perDisk + (r.first & 0xFF) + k;
        return { (int) (c / perDisk), (flData + (c % perDisk) * 18) * block };
    }
    const Bytes* disk (int no) const
    {
        if (no == bytes[0x100]) return &bytes;
        const auto it = others.find (no);
        return it != others.end() ? &it->second : nullptr;
    }

    bool parse (juce::String& error)
    {
        unwrapBin (bytes);
        if (! bytes.has (4, 10) || std::memcmp (bytes.p + 4, "S770 MR25A", 10) != 0) { error = "no S770 MR25A signature"; return false; }
        const int tag = bytes[15];
        if (tag == 'P') { error = "this is an S-7xx system (OS) disk, not a sound disk"; return false; }
        unsigned count = 0;
        if (tag == '2' || tag == '3')
        {
            if (bytes.n < (flData + 18) * block) { error = "too small for an S-7xx floppy"; return false; }
            floppy = true;
            perDisk = (bytes.n / block - flData) / 18;
            format = juce::String ("Roland S-7xx floppy, ") + (tag == '2' ? "high" : "low") + " density";
            count = juce::jmin (flRoomSample, le16 (bytes, 0x106 + 8));
            label = ascii (bytes, 0x180, 16);
            if (bytes[0x101] != 0)
            {
                findSet();
                format << ", disk " << (bytes[0x100] + 1) << " of a set";
                if (! others.empty())
                {
                    juce::StringArray found;
                    for (auto& o : others) found.add (juce::String (o.first + 1));
                    format << " (disk " << found.joinIntoString (", ") << " found next to it)";
                }
            }
        }
        else if (tag == 0)
        {
            format = "Roland S-7xx CD-ROM / hard disk";
            count = le16 (bytes, 0x114 + 8);
            label = ascii (bytes, 0x100, 16);
            fsBlocks = le32 (bytes, 0x110);
        }
        else { error = "unknown S-7xx media tag"; return false; }

        // The directory areas hold at most this many entries (floppy: blocks 199-251, 10 per block;
        // hard disk: sample directory blocks 1644-4779, 32 bytes each). More means a damaged header.
        const unsigned room = floppy ? (252 - 199) * 10 : (unsigned) ((sparmBlk - sdirBlk) * block / 32);
        if (count > room) { notes.add ("header claims " + juce::String (count) + " samples; read the first " + juce::String (room)); count = room; }
        static const int rates[] = { 48000, 44100, 24000, 22050, 30000, 15000, 32000, 16000 };
        for (unsigned i = 0; i < count; ++i)
        {
            size_t o, nameAt;
            Rec r {};
            if (floppy)
            {
                o = (flSample + i / 10) * block + (i % 10) * 48;
                nameAt = flSampleDir * block + i * 16;                       // the directory name, as on CD
                r.first = le16 (bytes, o + 0x28); r.count = le16 (bytes, o + 0x2A);
            }
            else
            {
                const size_t de = sdirBlk * block + i * 32;
                if (bytes[de + 16] != 0x44) { error = "sample directory entry " + juce::String (i) + " has the wrong class"; return false; }
                nameAt = de;
                r.first = le16 (bytes, de + 28); r.count = le16 (bytes, de + 30);
                o = sparmBlk * block + i * 48;
            }
            for (int k = 0; k < 5; ++k) r.a[k] = le32 (bytes, o + 0x10 + 4 * (size_t) k) >> 8;
            r.loopMode = bytes[o + 0x24];
            SampleInfo s;
            s.id = juce::String (i).paddedLeft ('0', 4);
            s.name = ascii (bytes, nameAt, 16);
            s.folder = label.isNotEmpty() ? label : juce::String ("Samples");
            const int code = bytes[o + 0x2C];
            if (code >= 0 && code < 8) s.rate = rates[code];
            // Code 16 is undocumented; 221 samples of the real L7xx floppies use it. Measured: their pitched
            // percussion (kalimba, marimba, gamelan, vibes, xylophone, glockenspiel, tubular bells; 4 sets)
            // sounds on its patch keys within 6 cents at 48 kHz, 1.47 semitones flat at 44.1 kHz.
            else if (code == 16) s.rate = 48000;
            else { s.rate = 44100; s.note = "unknown rate code " + juce::String (code) + ", played at 44.1 kHz"; }
            s.root = bytes[o + 0x2D];
            if (! floppy && (size_t) r.count * cluster > bytes.n)
            {
                r.count = (unsigned) (bytes.n / cluster);
                notes.add (juce::String (i) + ": claims more clusters than the image holds");
            }
            if (floppy)
            {
                // A sample's clusters run on from disk to disk: the disks it needs are a range, checked once each.
                // A set numbers its disks in one byte (0x100), so a range past disk 256 is a damaged count: up to
                // 65535 clusters, 2 to a disk on a truncated image, listed one by one took seconds (fuzzing).
                std::set<int> missing;
                bool beyond = false;
                if (r.count > 0)
                {
                    const int last = floppyCluster (r, r.count - 1).first;
                    beyond = last > 255;
                    for (int no = floppyCluster (r, 0).first; no <= juce::jmin (last, 255); ++no)
                        if (disk (no) == nullptr) missing.insert (no + 1);
                }
                if (beyond)
                {
                    notes.add (s.name + ": its audio would run past the 256th disk of a set (a damaged cluster count)");
                    continue;
                }
                if (! missing.empty())
                {
                    juce::StringArray m;
                    for (int no : missing) m.add (juce::String (no));
                    notes.add (s.name + ": its audio is on disk " + m.joinIntoString (", ") + " of the set, not found next to this file");
                    continue;
                }
            }
            const unsigned end = juce::jmax (r.a[2], r.a[3], r.a[4]) + 1;
            const unsigned have = r.count * (unsigned) (cluster / 2);
            s.frames = (int) juce::jmin (end, have);
            if (end > have) s.note = "declares more audio than its clusters hold; clamped";
            if (r.loopMode != 2 && r.a[1] < r.a[2] && (int) r.a[2] < s.frames) { s.loopStart = (int) r.a[1]; s.loopEnd = (int) r.a[2]; }
            if (r.loopMode != 0 && r.loopMode != 2) s.note = "loop mode " + juce::String (r.loopMode) + " not yet identified; played as a forward loop";
            s.index = (int) recs.size();
            recs.push_back (r);
            samples.push_back (s);
        }
        addStereoPairs();
        addPatches();
        addPerformances();
        return true;
    }

    // Patches on CD-ROM / hard disk. Block map from samplerdisc (fixed on four real discs); record shapes
    // measured on a real disc (Northstar "Drumscapes", 598 patches, 1139 partials): patch records of 512 bytes
    // from block 2732, after 128 volume records of 256 bytes (2156) and 512 performance records of 512 (2220),
    // which fills the parameter area exactly to the partials at 3756; on that disc 453 patch and 887 partial
    // names match their directory entries by position (the rest are renamed). A patch's partial for each of
    // the 88 keys A0-C8 is a u16 at +0x100 (0xFFFF none): 1176 of 1178 partials it names share the patch's
    // name prefix, and drum patches land on the General MIDI keys (kick 35/36, snare 38/40, hats 42/44/46).
    // A partial is 128 bytes. Its layout is Roland's S-760 MIDI Implementation (v1.00, 1993) Table 4 / 4-1:
    // the SysEx map sends each byte as two nibbles, so a SysEx offset / 2 is the byte here (the 32-nibble
    // name = 16 bytes; total 00 02 00H = 256 nibbles = 128 bytes). Four 16-byte sample slots from +0x10:
    // u16 sample (0xFFFF none), +2 Pitch KF (-16..+16 = n/8 octave per octave: 8 normal, 0 fixed, Owner's
    // Manual Advanced 3-24/25), +3 level, +4 pan (-32..+32 = L32..R32; 33 Rnd, 34 Ky+, 35 Ky-, 36 LFO+,
    // 37 LFO-, 38 Alt), +5 coarse tune (semitones), +6 fine tune (cents), +7 / +9 velocity low / high, +8 / +A
    // fade widths. Then partial level +0x1E, TVF (mode +0x4B, cutoff +0x4C, resonance +0x4D, envelope
    // levels +0x52-55, times +0x56-59), TVA envelope (levels +0x63-66, times +0x67-6A), LFO +0x70-78; every
    // value on the Northstar CD lies in its documented range. Played: sample, key follow, pan (LFO pan plays
    // centred: the LFO's rate units are not documented), coarse + fine tune, velocity range. Read but not
    // played, because neither manual gives their units (seconds, Hz, dB): levels, fade widths, filter,
    // envelopes, LFO; a patch that uses them says so in its note.
    // Floppies keep the MIDI Implementation's own Table 3 shape: 256-byte patch records from block 71 whose
    // key map is one byte per key at +0x20 (the partial's number on the disk, 0xFF none), names in the
    // directory at block 11 (on 2.14 disks the record's own name has 0x80 for ':'). On the 54 real floppies
    // every key map names partials that exist, and all 982 sample slots they use name a sample of the set
    // whose name starts as the partial's does.
    std::map<unsigned, size_t> patchAt;          // patch number on the disk -> its program

    void addPatches()
    {
        constexpr size_t patchDir = 1324, patchBlk = 2732, partialBlk = 3756;
        const unsigned npatch = floppy ? juce::jmin (flRoomPatch, le16 (bytes, 0x10A)) : juce::jmin (1024u, (unsigned) le16 (bytes, 0x118));
        const unsigned npart = floppy ? juce::jmin (flRoomPartial, le16 (bytes, 0x10C)) : juce::jmin (4096u, (unsigned) le16 (bytes, 0x11A));
        const size_t partials = (floppy ? flPartial : partialBlk) * block;
        if (! floppy && (! bytes.has (partials, (size_t) npart * 128) || ! bytes.has (patchBlk * block, (size_t) npatch * 512))) return;
        for (unsigned pi = 0; pi < npatch; ++pi)
        {
            const size_t de = floppy ? flPatchDir * block + pi * 16 : patchDir * block + pi * 32;
            const size_t o = floppy ? flPatch * block + pi * 256 : patchBlk * block + pi * 512;
            if (! floppy && bytes[de + 16] != 0x42) continue;
            auto keyPartial = [&] (int k) -> unsigned
            {
                if (! floppy) return le16 (bytes, o + 0x100 + 2 * (size_t) k);
                const unsigned b = bytes[o + 0x20 + (size_t) k];
                return b == 0xFF ? 0xFFFFu : b;
            };
            Program p;
            p.id = "P:" + juce::String (pi);
            p.name = ascii (bytes, de, 16);
            p.folder = "Patches" + (p.name.containsChar (':') ? " / " + p.name.upToFirstOccurrenceOf (":", false, false) : juce::String());
            std::set<juce::String> unplayed;
            for (int k = 0; k < 88;)
            {
                const unsigned q = keyPartial (k);
                int e = k;
                while (e + 1 < 88 && keyPartial (e + 1) == q) ++e;
                if (q < npart)
                {
                    const size_t po = partials + q * 128;
                    auto s8 = [&] (size_t at) { return (int) (signed char) bytes[po + at]; };
                    if (s8 (0x4B) >= 0) unplayed.insert ("filter");
                    if (bytes[po + 0x66] < 127 || bytes[po + 0x6A] != 10 || bytes[po + 0x67] != 0) unplayed.insert ("amp envelope");
                    if (bytes[po + 0x1E] < 127) unplayed.insert ("partial level");
                    if (s8 (0x78) != 0 || s8 (0x76) != 0 || s8 (0x77) != 0) unplayed.insert ("LFO");
                    for (int s = 0; s < 4; ++s)
                    {
                        const size_t so = po + 16 + 16 * (size_t) s;
                        const unsigned idx = le16 (bytes, so);
                        if (idx >= 0xFFFF) continue;
                        Zone z;
                        z.sampleId = juce::String (idx).paddedLeft ('0', 4);
                        z.loKey = 21 + k; z.hiKey = 21 + e;
                        z.loVel = juce::jlimit (1, 127, (int) bytes[so + 7]);
                        z.hiVel = juce::jlimit (z.loVel, 127, (int) bytes[so + 9]);
                        const int pan = (signed char) bytes[so + 4];
                        z.pan = std::abs (pan) <= 32 ? pan / 32.0f : 0.0f;
                        z.panMode = pan == 33 ? 1 : pan == 34 ? 2 : pan == 35 ? 3 : pan == 38 ? 4 : 0;
                        if (pan == 36 || pan == 37) unplayed.insert ("LFO pan");
                        z.keyTrack = juce::jlimit (-16, 16, (int) (signed char) bytes[so + 2]) / 8.0;
                        z.tune = (signed char) bytes[so + 5] + juce::jlimit (-50, 50, (int) (signed char) bytes[so + 6]) / 100.0;
                        if (bytes[so + 3] < 127) unplayed.insert ("sample level");
                        if (bytes[so + 8] != 0 || bytes[so + 10] != 0) unplayed.insert ("velocity fade");
                        if (find (z.sampleId) != nullptr) p.zones.push_back (z);
                    }
                }
                k = e + 1;
            }
            if (! unplayed.empty())
            {
                juce::StringArray u;
                for (auto& s : unplayed) u.add (s);
                p.note = "not played (units not documented): " + u.joinIntoString (", ");
            }
            if (! p.zones.empty()) { patchAt[pi] = programs.size(); programs.push_back (std::move (p)); }
        }
    }

    // Performances (multitimbral setups of patches). Directory at block 1292 (32-byte entries, class 0x41;
    // found on the Drumscapes CD, between the volume directory at 1284 and the patch directory), 512-byte
    // records from block 2220, count at 0x116. The first 256 bytes are the S-760 MIDI Implementation's
    // Table 2 (SysEx nibble offset / 2): name, part patch select (one byte, the patch's slot in memory, not on
    // the disk), MIDI channels (two parts a byte, part 2k+1 in the low nibble), part level (bit 7: the part
    // receives MIDI), key range lower / upper (21-108), fade widths. On the disk, +0x100 holds a u16 per part:
    // the patch's number on the disk (0xFFFF none). On the Drumscapes CD every one of the 1081 links is a
    // valid patch, empty exactly where the byte is -1, and names what the performance is made of
    // ("CYM:F/S Cymbals" -> "CYM:F/S Cr1", "CYM:F/S Cr2", ...); the byte differs from it in 1060 parts.
    // The rest of the record is 0xFF: the extended parameters (EQ, part output, part pan) are not stored.
    // A part plays its patch's zones on its own channel, clipped to its key range. Not played: part level
    // (the level curve is not documented), fade widths.
    // Floppies: 256-byte records (Table 2 only) from block 39, names at block 9; the part's patch byte at
    // +0x10 is the patch's number on the disk (a floppy loads whole, so slot and disk agree). On the 54 real
    // floppies all 162 parts name a patch that exists with a key range in 21-108, and the parts read as
    // the set was meant to play: "MLT:Rock MLT Set" puts its six patches on channels 1-6 and its drum kit
    // on channel 10.
    void addPerformances()
    {
        constexpr size_t perfDir = 1292, perfBlk = 2220;
        const unsigned nperf = floppy ? juce::jmin (flRoomPerf, le16 (bytes, 0x108)) : juce::jmin (512u, (unsigned) le16 (bytes, 0x116));
        if (! floppy && (! bytes.has (perfBlk * block, (size_t) nperf * 512) || ! bytes.has (perfDir * block, (size_t) nperf * 32))) return;
        for (unsigned fi = 0; fi < nperf; ++fi)
        {
            const size_t de = floppy ? flPerfDir * block + fi * 16 : perfDir * block + fi * 32;
            const size_t o = floppy ? flPerf * block + fi * 256 : perfBlk * block + fi * 512;
            if (! floppy && bytes[de + 16] != 0x41) continue;
            Program p;
            p.id = "F:" + juce::String (fi);
            p.name = ascii (bytes, de, 16);
            p.folder = "Performances" + (p.name.containsChar (':') ? " / " + p.name.upToFirstOccurrenceOf (":", false, false) : juce::String());
            std::set<juce::String> unplayed;
            int parts = 0;
            for (int part = 0; part < 32; ++part)
            {
                const unsigned ref = floppy ? (bytes[o + 0x10 + (size_t) part] == 0xFF ? 0xFFFFu : bytes[o + 0x10 + (size_t) part])
                                            : le16 (bytes, o + 0x100 + 2 * (size_t) part);
                const auto it = patchAt.find (ref);
                if (ref == 0xFFFF || it == patchAt.end()) continue;
                if ((bytes[o + 0x40 + (size_t) part] & 0x80) == 0) continue;                 // the part receives no MIDI
                const int channel = ((bytes[o + 0x30 + (size_t) part / 2] >> (part % 2 ? 4 : 0)) & 15) + 1;
                const int lo = juce::jlimit (21, 108, (int) bytes[o + 0x60 + (size_t) part]);
                const int hi = juce::jlimit (lo, 108, (int) bytes[o + 0x80 + (size_t) part]);
                if ((bytes[o + 0x40 + (size_t) part] & 0x7F) < 127) unplayed.insert ("part level");
                if (bytes[o + 0xA0 + (size_t) part] != 0 || bytes[o + 0xC0 + (size_t) part] != 0) unplayed.insert ("part fades");
                const auto& patch = programs[it->second];
                if (patch.note.isNotEmpty())
                    for (auto& s : juce::StringArray::fromTokens (patch.note.fromFirstOccurrenceOf (": ", false, false), ",", ""))
                        unplayed.insert (s.trim());
                bool any = false;
                for (auto z : patch.zones)
                {
                    z.loKey = juce::jmax (z.loKey, lo);
                    z.hiKey = juce::jmin (z.hiKey, hi);
                    if (z.loKey > z.hiKey) continue;
                    z.channel = channel;
                    p.zones.push_back (z);
                    any = true;
                }
                parts += any ? 1 : 0;
                if (any) p.parts.push_back ({ patch.name, channel, lo, hi });
            }
            if (! unplayed.empty())
            {
                juce::StringArray u;
                for (auto& s : unplayed) u.add (s);
                p.note = "not played (units not documented): " + u.joinIntoString (", ");
            }
            if (! p.zones.empty()) programs.push_back (std::move (p));
        }
    }

    bool pcm (const SampleInfo& s, std::vector<juce::int16>& out, juce::String& error) const override
    {
        const auto& r = recs[(size_t) s.index];
        std::vector<std::pair<const Bytes*, size_t>> addrs;           // each cluster: its disk, its offset
        if (floppy)
            for (unsigned k = 0; k < r.count; ++k)
            {
                const auto [no, at] = floppyCluster (r, k);
                const auto* d = disk (no);
                if (d == nullptr) { error = "its audio is on disk " + juce::String (no + 1) + " of the set, not found"; return false; }
                addrs.push_back ({ d, at });
            }
        else
        {
            const unsigned top = (unsigned) ((fsBlocks - dataBlk) / 18 + 2);
            std::set<unsigned> seen;
            for (unsigned c = r.first; addrs.size() < r.count; c = le16 (bytes, fatBlk * block + 2 * (size_t) c))
            {
                if (c < 2 || c >= 0xFFF6 || c >= top || ! seen.insert (c).second) { error = "broken cluster chain"; return false; }
                addrs.push_back ({ &bytes, dataBlk * block + (c - 2) * cluster });
            }
        }
        out.resize ((size_t) s.frames);
        for (size_t i = 0; i < out.size(); ++i)
        {
            const auto& [d, at] = addrs[i * 2 / cluster];
            out[i] = (juce::int16) le16 (*d, at + (i * 2) % cluster);
        }
        return true;
    }
};

// ================================================================ Roland S-50 / S-550 / S-330 / W-30 (12-bit)
class Roland12 final : public Image
{
public:
    static constexpr size_t diskSize = 737280, offTones = 0x10E00, offWaveA = 0x12000, segBytes = 18432, segWords = 12288;
    struct Rec { size_t offset; int start; };
    std::vector<Rec> recs;

    bool parse (juce::String& error)
    {
        if (bytes.n != diskSize) { error = "not a 720 KB Roland 12-bit sound disk"; return false; }
        format = "Roland S-550 / S-330 / W-30 sound disk";
        label = "Sound disk";
        int found = 0;
        for (int i = 0; i < 32; ++i)
        {
            const size_t t = offTones + (size_t) i * 128;
            const int segs = bytes[t + 15], top = bytes[t + 14], root = bytes[t + 12], mode = bytes[t + 25];
            if (segs == 0) continue;
            if (top + segs > 18 || root > 127 || mode > 3) { error = "tone fields out of range: not a Roland 12-bit sound disk"; return false; }
            ++found;
            if (bytes[t + 10] != 0) continue;                       // sub-tone: reuses its source's wave data
            const int start = (int) be (bytes, t + 16, 3), end = (int) be (bytes, t + 19, 3), loop = (int) be (bytes, t + 22, 3);
            const int cap = segs * (int) segWords, base = top * (int) segWords;
            auto fits = [cap] (int s, int e, int l) { return 0 <= s && s < e && e <= cap && s <= l && l <= e; };
            int s0 = start, e0 = end, l0 = loop;
            SampleInfo s;
            if (! fits (s0, e0, l0))
            {
                s0 -= base; e0 -= base; l0 -= base;
                if (! fits (s0, e0, l0)) { notes.add (ascii (bytes, t, 8) + ": points fit neither reading, skipped"); continue; }
                s.note = "points read bank-relative";
            }
            s.id = "I" + juce::String (i / 8 + 1) + juce::String (i % 8 + 1);
            s.name = s.id + " " + ascii (bytes, t, 8);
            s.folder = juce::String ("Bank ") + (bytes[t + 13] ? "B" : "A");
            s.rate = bytes[t + 11] ? 15000 : 30000;
            s.root = root;
            s.frames = e0 - s0;
            if ((mode == 0 || mode == 1) && l0 < e0 - 1) { s.loopStart = l0 - s0; s.loopEnd = e0 - s0 - 1; }
            s.loopType = mode == 1 ? 1 : 0;        // 1 = alternate
            s.reverse = mode == 3;
            const size_t bank = bytes[t + 13] ? offWaveA + 18 * segBytes : offWaveA;
            s.index = (int) recs.size();
            recs.push_back ({ bank + (size_t) top * segBytes, s0 });
            samples.push_back (s);
        }
        if (found == 0) { error = "no tones with wave data"; return false; }
        // Patches. S-550 / S-330 / W-30 (rs12.h, field order confirmed by the S-550 owner's manual's MIDI
        // chart): 16 x 256 bytes at 0xFC00; name 0-11, key mode 15, V-Sw threshold 16, tone-to-key map 1
        // at 17 and map 2 at 126, 109 keys each, C0-C9 (the manual's key range), so index + 12 = MIDI note.
        // On a factory drum kit (RSB-5503 "Rok Drums 1") that puts the kick on 35/36, snare 38, toms and
        // hi-hats alternating from 41: the General MIDI layout. S-50 (s50dir.h): 8 x 512 bytes; key mode
        // 19, threshold 20, maps at 40 and 168, 128 keys, index = MIDI note (factory splits span A0-C8).
        // Key modes (manual): 0 Normal, 1 V-Sw, 2 X-Fade, 3 V-Mix, 4 Unison. X-Fade sounds both tones, the
        // 1st with its level curve inverted: here 1st = 1 - v/127, 2nd = v/127 (the tones' own level curves
        // are not read). Unison sounds the 1st tone on two voices, one detuned by the patch's detune (rs12.h
        // +239, s50dir.h +300; -64..63, "50 is roughly half of a semi-tone": 1 cent per step), here each at
        // -3 dB. Octave shift (+236 / +297, -2..2) shifts the pitch of the whole keyboard. Signed bytes: the
        // factory bass patches store 255 for -1. Not read: V-Mix ratio (given only as a picture), patch level.
        const size_t pa = 0xFC00;
        bool s50 = bytes[pa + 298] > 31 && bytes[pa + 237] <= 31;            // where the output level sits
        for (int k = 1; k < 16 && ! s50; k += 2)                              // or: map bytes where S-550 names are
            for (size_t i = 0; i < 12; ++i)
                if (const int c = bytes[pa + (size_t) k * 256 + i]; c > 0 && c < 32) { s50 = true; break; }
        const int count = s50 ? 8 : 16, keys = s50 ? 128 : 109, base = s50 ? 0 : 12;
        const size_t size = s50 ? 512 : 256, modeAt = s50 ? 19 : 15, map1 = s50 ? 40 : 17;
        if (s50) format = "Roland S-50 sound disk";
        for (int pi = 0; pi < count; ++pi)
        {
            const size_t pt = pa + (size_t) pi * size;
            const auto pname = ascii (bytes, pt, 12).trim();
            if (pname.isEmpty()) continue;
            Program p;
            p.id = "P:" + juce::String (pi + 1);
            p.name = (s50 ? "P" + juce::String (pi + 1) : "P" + juce::String (pi / 8 + 1) + juce::String (pi % 8 + 1)) + " " + pname;
            p.folder = "Patches";
            const int mode = bytes[pt + modeAt], threshold = juce::jlimit (1, 128, (int) bytes[pt + modeAt + 1]);
            const size_t tail = pt + map1 + 2 * (size_t) keys;                // copySource, octaveShift, level, ...
            const int octave = juce::jlimit (-2, 2, (int) (signed char) bytes[tail + 1]);
            const int detune = juce::jlimit (-64, 63, (int) (signed char) bytes[tail + 4]);
            if (mode == 3) p.note = "V-Mix ratio not applied: both tones at their own level";
            auto addMap = [&] (size_t mapAt, int loVel, int hiVel, int velFade = 0, double cents = 0.0, float level = 1.0f)
            {
                int runStart = -1, runTone = -1;
                auto close = [&] (int endKey)
                {
                    if (runStart < 0) return;
                    // A sub-tone plays its source tone's wave at its own root.
                    const size_t t = offTones + (size_t) runTone * 128;
                    const int src = bytes[t + 10] != 0 ? bytes[t + 9] : runTone;
                    Zone z;
                    z.sampleId = "I" + juce::String (src / 8 + 1) + juce::String (src % 8 + 1);
                    z.loKey = runStart + base; z.hiKey = endKey + base;
                    z.loVel = loVel; z.hiVel = hiVel;
                    z.velFade = velFade; z.level = level;
                    z.tune = 12.0 * octave + cents / 100.0;
                    if (bytes[t + 10] != 0) z.root = bytes[t + 12];
                    if (src < 32 && find (z.sampleId) != nullptr) p.zones.push_back (z);
                };
                for (int key = 0; key < keys; ++key)
                {
                    const int tone = bytes[pt + mapAt + (size_t) key];
                    if (tone > 31) { close (key - 1); runStart = -1; continue; }
                    if (tone != runTone || runStart < 0) { close (key - 1); runStart = key; runTone = tone; }
                }
                close (keys - 1);
            };
            const size_t map2 = map1 + (size_t) keys;
            if (mode == 1)                                 // V-Sw: harder than the threshold plays the 2nd tone
            {
                if (threshold > 1) addMap (map1, 1, threshold - 1);
                if (threshold <= 127) addMap (map2, threshold, 127);
            }
            else if (mode == 2)                            // X-Fade: soft plays the 1st tone, hard the 2nd
            {
                addMap (map1, 1, 127, 2);
                addMap (map2, 1, 127, 1);
            }
            else if (mode == 4)                            // Unison: the 1st tone twice, one detuned
            {
                addMap (map1, 1, 127, 0, 0.0, 0.7071f);
                addMap (map1, 1, 127, 0, (double) detune, 0.7071f);
            }
            else
            {
                addMap (map1, 1, 127);
                if (mode == 3) addMap (map2, 1, 127);
            }
            if (! p.zones.empty()) programs.push_back (std::move (p));
        }
        return true;
    }

    bool pcm (const SampleInfo& s, std::vector<juce::int16>& out, juce::String&) const override
    {
        const auto& r = recs[(size_t) s.index];
        out.resize ((size_t) s.frames);
        for (size_t j = 0; j < out.size(); ++j)
        {
            // Two 12-bit words in three bytes: [s0 high 8][s0 low 4 | s1 low 4][s1 high 8]
            const size_t k = (size_t) r.start + j, i = r.offset + k + k / 2;
            int w = (k % 2 == 0) ? (bytes[i] << 4 | bytes[i + 1] >> 4) : (bytes[i + 1] << 4 | (bytes[i] & 0xF));
            if (w & 0x800) w -= 0x1000;
            out[j] = (juce::int16) (w * 16);
        }
        return true;
    }
};

// ================================================================ E-mu Emulator IIIx / ESI-32
// Layout from David García Goñi's emu3fs (filesystem) and emu3bm (banks), GPL, used as documentation; the
// envelope time and pan tables below are emu3bm's (GPLv3, combinable with SECTOR-9's AGPLv3).
// Block 0: "EMU3", then u32s: blocks - 1, root directory block and count, directory content blocks and
// count, cluster list block and count, first data block; byte 0x28 sets clusters of 32 KB << n. Root
// entries (32 bytes) are folders: id 0x40 / 0x80 at +17, then seven s16 blocks of file entries; a file
// entry has its start cluster (+18), size as clusters / blocks / bytes (+20 / +22 / +24) and type (+26:
// 0x81 a bank). Clusters chain through the u16 cluster list (0x7FFF ends); cluster c starts at the data
// block + (c - 1) clusters. A bank ("EMULATOR 3X" / "EMU SI-32 v3") lists 256 + 1 preset offsets at
// 0x17CA (from 0x2B72) and 999 + 1 sample offsets at 0x1BD2 (less 0x400000, from after the presets); an
// Emulator Three bank 100 + 1 at 0x6C (from 0x74A - 0x1A6FE) and 99 + 1 at 0x204.
// Sample: 16-byte name, then byte offsets from its own start of each side's first word, last word, loop
// start and loop end (L, R pairs from +20), rate in Hz (+52), options (+58: 1 loop, 8 loop in release,
// 0x20 left side, 0x40 right side), words left side first. Preset (142 bytes + 4 per note zone + 48 per
// zone): name, linked preset + 1 at +49, velocity switch point at +50, note-zone count +53, a note zone
// per key A0-C8 from +54; a note zone: crossfade / switch type (low 3 bits of +0), primary and secondary
// zone (+2, +3; 0xFF none). Zone: original key (+0, 0 = A0), sample (+1, 14 bits, 1-based), level +40,
// tune +41 (1.5625 cents a step), pan +44 (emu3bm's table, 64 centre), flags +47 (2 nontranspose, 0x20
// loop off, 0x40 / 0x80 left / right off). The crossfade types, switch point and preset chains are the
// ESI-32 Operation Manual's (Preset Definition 5, 6); which byte holds them is measured: type 2 is on
// every note zone of the presets named "XS" / "VelX" / "X-Switch", type 4 on the "Wheel" organs, and
// presets with a switch point are the ones switching.
// Checked on four E-mu CD-ROMs (EIIIx Sampler, ESI-32 General MIDI, Emulator Standards in Emulator Three
// banks, Studio Drum Kits; 117 banks, 5753 samples): every preset's size (3312) is what its zone counts give, and
// 481 of 497 pitched Emulator Three samples (52 of 58 General MIDI) sound within half a semitone of the
// key their zones give (median +0.01 / +0.02 semitone).
// Emulator IV banks (FORM / E4B0) on the same filesystem: addBank4.
// Zone VCA envelope (+4..+8: attack, hold, decay, sustain 0-127, release; times from emu3bm's table) is
// played in place of the keys pad's ENV, in the engine's shape (linear attack, exponential decay / release).
// Not played: levels, velocity amounts (velocity crossfades between layers are played; other velocity
// shaping is per-zone velocity-to-level amounts), filter, LFO, filter / aux envelopes, positional /
// realtime crossfades.
class Emu3 final : public Image
{
public:
    struct Bank { juce::String folder, name; int folderIndex = 0, id = 0; std::vector<unsigned> clusters; size_t size = 0; };
    struct Rec { size_t bank, offset; };
    std::vector<Bank> banks;
    std::vector<Rec> recs;
    size_t clusterBytes = 0, dataAt = 0;
    static constexpr size_t sampleBias = 0x400000;
    // Bank layouts (emu3bm): preset offset table, where preset offset 0 sits, preset slots, sample offset
    // table, sample slots. Emulator Three stores its preset offsets biased by 0x1A6FE.
    struct Layout { size_t presetTable; long long presetBase; int presets; size_t sampleTable; int samples; };
    static Layout layoutOf (const juce::String& fmt)
    {
        if (fmt == "EMULATOR THREE ") return { 0x6C, 0x74A - 0x1A6FE, 100, 0x204, 99 };
        return { 0x17CA, 0x2B72, 256, 0x1BD2, 999 };
    }

    size_t at (const Bank& b, size_t off) const { return dataAt + (size_t) (b.clusters[off / clusterBytes] - 1) * clusterBytes + off % clusterBytes; }
    unsigned b8 (const Bank& b, size_t off) const { return off < b.size ? bytes[at (b, off)] : 0u; }
    unsigned b16 (const Bank& b, size_t off) const { return b8 (b, off) | b8 (b, off + 1) << 8; }
    unsigned b32 (const Bank& b, size_t off) const { return b16 (b, off) | b16 (b, off + 2) << 16; }
    juce::String name16 (const Bank& b, size_t off) const
    {
        juce::String s;
        for (size_t i = 0; i < 16; ++i)
        {
            const auto c = b8 (b, off + i);
            if (c == 0) break;
            s += (juce::juce_wchar) c;                   // latin-1, as the Python reader decodes it
        }
        return s.trimEnd();
    }

    bool parse (juce::String& error)
    {
        if (bytes.n < 512 || std::memcmp (bytes.p, "EMU3", 4) != 0) { error = "no EMU3 signature"; return false; }
        const size_t root = le32 (bytes, 8), nroot = le32 (bytes, 12), dirs = le32 (bytes, 16), ndirs = le32 (bytes, 20);
        const size_t clistAt = le32 (bytes, 24), nclist = le32 (bytes, 28);
        if (bytes[0x28] > 8 || nroot == 0 || nroot > 64 || nclist == 0 || nclist > 1024
            || ! bytes.has (root * 512, nroot * 512) || ! bytes.has (clistAt * 512, nclist * 512))
        { error = "EMU3 header out of range"; return false; }
        format = "E-mu Emulator III / IIIx / ESI-32 / IV disc";
        dataAt = (size_t) le32 (bytes, 32) * 512;
        clusterBytes = (size_t) 32768 << bytes[0x28];
        std::vector<unsigned> clist (nclist * 256);
        for (size_t i = 0; i < clist.size(); ++i) clist[i] = le16 (bytes, clistAt * 512 + 2 * i);
        int folderIndex = 0;
        bool eiii = false, eiv = false;
        for (size_t e = 0; e < nroot * 16; ++e)
        {
            const size_t o = root * 512 + e * 32;
            const int first = (int) (juce::int16) le16 (bytes, o + 18);
            if ((bytes[o + 17] != 0x40 && bytes[o + 17] != 0x80) || first <= 0) continue;
            const auto folder = ascii (bytes, o, 16);
            ++folderIndex;
            for (size_t k = 0; k < 7; ++k)
            {
                const int blk = (int) (juce::int16) le16 (bytes, o + 18 + 2 * k);
                if (blk == -1) continue;
                if (blk < (int) dirs || blk >= (int) (dirs + ndirs) || ! bytes.has ((size_t) blk * 512, 512))
                { notes.add (folder + ": directory block " + juce::String (blk) + " out of range"); continue; }
                for (size_t f = 0; f < 16; ++f)
                {
                    const size_t q = (size_t) blk * 512 + f * 32;
                    const unsigned start = le16 (bytes, q + 18), nc = le16 (bytes, q + 20), nb = le16 (bytes, q + 22), nby = le16 (bytes, q + 24);
                    if ((bytes[q + 26] != 0x81 && bytes[q + 26] != 0x83) || nc == 0) continue;
                    Bank b;
                    b.folder = folder; b.folderIndex = folderIndex; b.id = bytes[q + 17];
                    for (size_t i = q; i < q + 16 && bytes[i] != 0; ++i) b.name += (juce::juce_wchar) bytes[i];
                    b.name = b.name.trimEnd();
                    // emu3fs's encoding: the last cluster's blocks (counting a partial one) and the bytes of a
                    // partial last block; 0 blocks and 0 bytes means the clusters are full.
                    // A size past the clusters (more blocks than a cluster holds, or a partial block with 0
                    // blocks) is a damaged entry: refused, as emu_reader.file_bytes refuses it (found by fuzzing).
                    const long long sz = nb == 0 && nby == 0 ? (long long) nc * (long long) clusterBytes
                                       : (long long) (nc - 1) * (long long) clusterBytes
                                           + (nby != 0 ? ((long long) nb - 1) * 512 + nby : (long long) nb * 512);
                    if (sz <= 0 || sz > (long long) nc * (long long) clusterBytes)
                    { notes.add (folder + "/" + b.name + ": clusters missing"); continue; }
                    b.size = (size_t) sz;
                    // The chain: ends at 0x7FFF; a broken or looping one, or one leaving the image, is missing.
                    bool ok = true;
                    for (unsigned c = start; b.clusters.size() < nc;)
                    {
                        if (c == 0 || c >= clist.size()) { ok = false; break; }
                        const size_t need = juce::jmin (clusterBytes, b.size - b.clusters.size() * clusterBytes);
                        if (! bytes.has (dataAt + (size_t) (c - 1) * clusterBytes, need)) { ok = false; break; }
                        b.clusters.push_back (c);
                        if (clist[c] == 0x7FFF) break;
                        c = clist[c];
                        if (b.clusters.size() > clist.size()) { ok = false; break; }
                    }
                    if (! ok || b.clusters.size() < nc) { notes.add (folder + "/" + b.name + ": clusters missing"); continue; }
                    juce::String fmt;
                    for (size_t i = 0; i < 15; ++i) fmt += (juce::juce_wchar) b8 (b, i);
                    if (b8 (b, 0) == 'F' && b8 (b, 1) == 'O' && b8 (b, 2) == 'R' && b8 (b, 3) == 'M'
                        && b8 (b, 8) == 'E' && b8 (b, 9) == '4' && b8 (b, 10) == 'B' && b8 (b, 11) == '0')
                    {
                        banks.push_back (std::move (b));
                        addBank4 (banks.size() - 1);
                        eiv = true;
                        continue;
                    }
                    if (fmt != "EMULATOR 3X    " && fmt != "EMU SI-32 v3   " && fmt != "EMULATOR THREE ")
                    { notes.add (folder + "/" + b.name + ": bank format '" + fmt.trimEnd() + "' not read"); continue; }
                    banks.push_back (std::move (b));
                    addBank (banks.size() - 1);
                    eiii = true;
                }
            }
        }
        if (banks.empty()) { error = "EMU3 disc with no readable banks"; return false; }
        if (eiii) notes.add ("E-mu presets: levels, velocity amounts, filter, LFO and the filter / aux envelopes are not played");
        if (eiv) notes.add ("E-mu Emulator IV presets: velocity amounts, filter, LFOs, modulation cords, the filter / aux envelopes "
                            "and velocity / key crossfade widths are not played");
        return true;
    }

    // The sample record at o (Emulator III; also inside an Emulator IV "E3S1" chunk): 16-byte name, each
    // side's first / last word and loop as byte offsets from the record (L, R pairs from +20), rate (+52),
    // options (+58). Adds it (and a stereo pair); returns its side count, 0 if none was read.
    int addSample (size_t bi, int number, size_t o, const juce::String& base, const juce::String& where, int root)
    {
        const auto& b = banks[bi];
        const unsigned rate = b32 (b, o + 52), opt = b16 (b, o + 58) & 0xFF;
        struct Side { char tag; unsigned first, last, ls, le; };
        std::vector<Side> sides;
        for (int k = 0; k < 2; ++k)
        {
            if (! (opt & (k == 0 ? 0x20u : 0x40u))) continue;
            const Side sd { k == 0 ? 'L' : 'R', b32 (b, o + 20 + 4 * (size_t) k), b32 (b, o + 28 + 4 * (size_t) k),
                            b32 (b, o + 36 + 4 * (size_t) k), b32 (b, o + 44 + 4 * (size_t) k) };
            if (sd.first < 92 || sd.last < sd.first || o + sd.last + 2 > b.size || (sd.last - sd.first) % 2 != 0)
            { notes.add (where + ": sample " + juce::String (number) + " side " + juce::String::charToString (sd.tag) + ": points outside its data"); continue; }
            sides.push_back (sd);
        }
        if (sides.empty()) return 0;
        if (rate < 4000 || rate > 96000) { notes.add (where + ": sample " + juce::String (number) + ": rate " + juce::String (rate) + " out of range"); return 0; }
        const auto num = juce::String (number).paddedLeft ('0', 3);
        const auto nm = name16 (b, o);
        for (auto& sd : sides)
        {
            SampleInfo s;
            s.id = base + num + (sides.size() == 2 ? juce::String::charToString (sd.tag) : juce::String());
            s.name = nm + (sides.size() == 2 ? juce::String (" ") + sd.tag : juce::String());
            s.folder = where;
            s.rate = rate;
            s.root = root;
            s.frames = (int) ((sd.last - sd.first) / 2 + 1);
            if ((opt & 1) && sd.first <= sd.ls && sd.ls <= sd.le && sd.le <= sd.last)
            {
                s.loopStart = (int) ((sd.ls - sd.first) / 2); s.loopEnd = (int) ((sd.le - sd.first) / 2);
                s.loopType = (opt & 8) ? 0 : 2;     // loop in release, or play on to the end at key-up
            }
            s.index = (int) recs.size();
            recs.push_back ({ bi, o + sd.first });
            samples.push_back (s);
        }
        if (sides.size() == 2)
        {
            SampleInfo st2 = samples[samples.size() - 2];
            st2.id = base + num + "L|";
            st2.rightId = base + num + "R";
            st2.name = nm + " (stereo)";
            st2.frames = juce::jmax (samples[samples.size() - 2].frames, samples.back().frames);
            samples.push_back (st2);
        }
        return (int) sides.size();
    }

    unsigned be16 (const Bank& b, size_t off) const { return b8 (b, off) << 8 | b8 (b, off + 1); }
    unsigned be32 (const Bank& b, size_t off) const { return be16 (b, off) << 16 | be16 (b, off + 2); }

    // An Emulator IV envelope rate byte in seconds: mpc2emu's fit to hardware decays, 0.031 * e^(0.0581 r);
    // 0 is immediate.
    static float e4Time (unsigned r) { return r == 0 ? 0.0f : (float) (0.0310 * std::exp (0.0581 * (double) juce::jmin (127u, r))); }
    // An amp envelope level byte as gain: dB-law over the voice's envelope depth (0-16: 96 dB down to 48 in 3 dB
    // steps, EOS manual), measured on hardware by mpc2emu (byte 50 % = -46.5 dB); 0 and below is silence.
    static float e4Level (unsigned b, unsigned depth)
    {
        const int v = (int) (signed char) (juce::uint8) b;
        if (v <= 0) return 0.0f;
        const double range = 96.0 - 3.0 * (double) juce::jmin (16u, depth);
        return (float) std::pow (10.0, range * ((double) v / 127.0 - 1.0) / 20.0);
    }

    // Emulator IV bank (FORM / E4B0; mpc2emu's E4B_FORMAT.md, samplerdisc's emu3.md): big-endian chunks from 12,
    // each starting inside the FORM's declared size (its body may run past it), until one does not fit or its
    // tag is not four letters / digits. "E3S1": a 2-byte sample number, then a sample record. "E4P1": a preset,
    // 82-byte header (name +2, voice count +20), then voices: 284 bytes (own size +2, key window +14 / +17,
    // velocity window +18 / +21, transpose +34, cents +36, nontranspose +38, volume dB +54, pan +55, amp
    // envelope depth +57, amp envelope +110: rate / level pairs for attack 1, 2, decay 1, 2, release 1, 2) and
    // 22 bytes a zone (keys +2 / +5, velocities +6 / +9, sample +10, 1/64 semitones +12, root +14, dB +15, pan +16).
    void addBank4 (size_t bi)
    {
        const auto& b = banks[bi];
        const auto where = b.folder + " / " + b.name;
        const auto base = juce::String (b.folderIndex) + "/" + juce::String (b.id) + "/";
        const size_t end = juce::jmin (b.size, (size_t) 8 + be32 (b, 4));
        struct V { size_t at; unsigned zones; };
        struct P { int number; juce::String name; std::vector<V> voices; };
        std::vector<P> presets;
        std::vector<std::pair<int, size_t>> recsAt;      // sample number, record offset
        for (size_t o = 12; o + 8 <= end;)
        {
            juce::String tag;
            bool word = true;
            for (size_t i = 0; i < 4; ++i)
            {
                const auto c = b8 (b, o + i);
                word = word && ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'));
                tag += (juce::juce_wchar) c;
            }
            if (! word) break;
            const size_t sz = be32 (b, o + 4);
            if (o + 8 + sz > b.size)               // past the bank: leftovers after the last chunk, unless one we read
            {
                if (tag == "E3S1" || tag == "E4P1") notes.add (where + ": chunk " + tag + " runs past the bank");
                break;
            }
            if (tag == "E3S1" && sz >= 2 + 92) recsAt.push_back ({ (int) be16 (b, o + 8), o + 10 });
            else if (tag == "E4P1" && sz >= 82)
            {
                const size_t p = o + 8, pe = p + sz;
                P pr { (int) be16 (b, p), name16 (b, p + 2), {} };
                size_t q = p + 82;
                for (unsigned v = 0, nv = be16 (b, p + 20); v < nv; ++v)
                {
                    const size_t size = q + 4 <= pe ? be16 (b, q + 2) : 0;
                    if (size < 284 || (size - 284) % 22 != 0 || q + size > pe)
                    { notes.add (where + ": preset " + juce::String (pr.number) + ": voice " + juce::String (v + 1) + " does not fit"); break; }
                    pr.voices.push_back ({ q, (unsigned) ((size - 284) / 22) });
                    q += size;
                }
                presets.push_back (std::move (pr));
            }
            o += 8 + sz + (sz & 1);
        }
        std::map<int, size_t> recOf;
        for (auto& [n, o] : recsAt)
            if (! recOf.emplace (n, o).second) notes.add (where + ": sample " + juce::String (n) + " written twice: the first kept");
        std::map<int, int> roots;                          // a sample's root: the first zone that plays it
        for (auto& pr : presets)
            for (auto& v : pr.voices)
                for (unsigned z = 0; z < v.zones; ++z)
                {
                    const size_t e = v.at + 284 + 22 * (size_t) z;
                    if (recOf.count ((int) be16 (b, e + 10))) roots.emplace ((int) be16 (b, e + 10), (int) b8 (b, e + 14));
                }
        std::map<int, bool> stereo;
        for (auto& [n, o] : recOf)
        {
            const int got = addSample (bi, n, o, base, where, roots.count (n) ? roots[n] : 60);
            if (got > 0) stereo[n] = got == 2;
        }
        auto s8 = [&] (size_t off) { return (int) (signed char) (juce::uint8) b8 (b, off); };
        for (auto& pr : presets)
        {
            Program p;
            p.id = "P:" + base + juce::String (pr.number);
            p.name = pr.name;
            p.folder = where;
            bool muted = false;
            for (auto& v : pr.voices)
            {
                const size_t r = v.at;
                const int vdb = s8 (r + 54);
                // A voice at -96 dB is silent until a controller cord brings it in: left out, noted.
                if (vdb <= -96) { muted = true; continue; }
                // The 6-stage amp envelope as attack (both attack stages), decay (to decay 2's level, through
                // both stages when the levels differ), sustain and release (release 1).
                const size_t e0 = r + 110;
                const unsigned depth = b8 (b, r + 57);
                const bool twoStep = b8 (b, e0 + 7) != b8 (b, e0 + 5);
                const float att = e4Time (b8 (b, e0)) + e4Time (b8 (b, e0 + 2));
                const float dec = twoStep ? e4Time (b8 (b, e0 + 4)) + e4Time (b8 (b, e0 + 6)) : e4Time (b8 (b, e0 + 4));
                const float sus = e4Level (b8 (b, e0 + (twoStep ? 7 : 5)), depth), rel = e4Time (b8 (b, e0 + 8));
                for (unsigned z = 0; z < v.zones; ++z)
                {
                    const size_t e = r + 284 + 22 * (size_t) z;
                    const int number = (int) be16 (b, e + 10);
                    const int lo = (int) juce::jmax (b8 (b, e + 2), b8 (b, r + 14)), hi = (int) juce::jmin (b8 (b, e + 5), b8 (b, r + 17));
                    const int vlo = (int) juce::jmax (juce::jmax (b8 (b, e + 6), b8 (b, r + 18)), 1u), vhi = (int) juce::jmin (b8 (b, e + 9), b8 (b, r + 21));
                    if (! stereo.count (number) || lo > hi || vlo > vhi) continue;
                    const int db = vdb + s8 (e + 15);
                    if (db <= -96) continue;
                    const int pan = juce::jlimit (-64, 63, s8 (r + 55) + s8 (e + 16));
                    Zone zz;
                    const auto num = base + juce::String (number).paddedLeft ('0', 3);
                    zz.sampleId = stereo[number] ? num + "L|" : num;
                    zz.loKey = lo; zz.hiKey = hi; zz.loVel = vlo; zz.hiVel = vhi;
                    zz.root = (int) b8 (b, e + 14);
                    zz.tune = s8 (r + 34) + s8 (r + 36) / 100.0 + (double) (juce::int16) be16 (b, e + 12) / 64.0;
                    zz.pan = pan < 0 ? (float) pan / 64.0f : (float) pan / 63.0f;
                    zz.level = db > 18 ? maxZoneLevel : (float) std::pow (10.0, db / 20.0);
                    zz.fixedPitch = b8 (b, r + 38) == 1;
                    zz.envAttack = att; zz.envHold = 0.0f; zz.envDecay = dec; zz.envSustain = sus; zz.envRelease = rel;
                    p.zones.push_back (zz);
                }
            }
            if (muted) p.note = "voices at -96 dB (brought in by a controller) not played";
            if (! p.zones.empty()) programs.push_back (std::move (p));
        }
    }

    void addBank (size_t bi)
    {
        const auto& b = banks[bi];
        juce::String fmt;
        for (size_t i = 0; i < 15; ++i) fmt += (juce::juce_wchar) b8 (b, i);
        const auto L = layoutOf (fmt);
        const int maxPresets = L.presets, maxSamples = L.samples;
        if (b.size < L.sampleTable + 4 * (size_t) (maxSamples + 1) || b.size < L.presetTable + 4 * (size_t) (maxPresets + 1))
        { notes.add (b.folder + "/" + b.name + ": bank too short"); return; }
        const auto where = b.folder + " / " + b.name;
        const auto base = juce::String (b.folderIndex) + "/" + juce::String (b.id) + "/";
        std::vector<unsigned> pt ((size_t) maxPresets + 1), st ((size_t) maxSamples + 1);
        for (size_t i = 0; i < pt.size(); ++i) pt[i] = b32 (b, L.presetTable + 4 * i);
        for (size_t i = 0; i < st.size(); ++i) st[i] = b32 (b, L.sampleTable + 4 * i);
        const long long sbase = L.presetBase + 1 + (long long) pt[(size_t) maxPresets];

        // Presets first: a sample takes its root from the first zone that plays it.
        struct Z { int sample, key; double tune; float pan; unsigned flags; float env[5]; };
        struct Run { int lo, hi; unsigned type; std::optional<Z> pri, sec; };
        struct P { int number; juce::String name; unsigned link, xswitch; std::vector<Run> runs; };
        std::vector<P> presets;
        for (int p = 0; p < maxPresets; ++p)
        {
            if (pt[(size_t) p] == pt[(size_t) p + 1]) continue;
            const long long oo = L.presetBase + (long long) pt[(size_t) p];
            if (oo < 0 || (size_t) oo + 142 > b.size) { notes.add (where + ": preset " + juce::String (p) + " outside the bank"); continue; }
            const size_t o = (size_t) oo;
            P pr { p, name16 (b, o), b8 (b, o + 49), b8 (b, o + 50), {} };
            const unsigned nz = b8 (b, o + 53);
            const size_t zo = o + 142 + 4 * (size_t) nz;
            auto zone = [&] (unsigned z) -> std::optional<Z>
            {
                const size_t q = zo + 48 * (size_t) z;
                if (z == 0xFF || q + 48 > b.size) return std::nullopt;
                // VCA envelope +4..+8: attack, hold, decay (emu3bm's time table), sustain (0-127), release
                return Z { (int) ((b8 (b, q + 1) | b8 (b, q + 2) << 8) & 0x3FFF), (int) b8 (b, q) + 21,
                           (int) (signed char) b8 (b, q + 41) * 1.5625 / 100.0,
                           panPercent (b8 (b, q + 44)) / 100.0f, b8 (b, q + 47),
                           { envTime (b8 (b, q + 4)), envTime (b8 (b, q + 5)), envTime (b8 (b, q + 6)),
                             juce::jmin (127u, b8 (b, q + 7)) / 127.0f, envTime (b8 (b, q + 8)) } };
            };
            for (int k = 0; k < 88;)
            {
                const unsigned m = b8 (b, o + 54 + (size_t) k);
                int e = k;
                while (e + 1 < 88 && b8 (b, o + 54 + (size_t) e + 1) == m) ++e;
                if (m < nz)
                {
                    const size_t n = o + 142 + 4 * (size_t) m;
                    pr.runs.push_back ({ k + 21, e + 21, b8 (b, n) & 7, zone (b8 (b, n + 2)), zone (b8 (b, n + 3)) });
                }
                k = e + 1;
            }
            presets.push_back (std::move (pr));
        }
        std::map<int, int> roots;
        for (auto& pr : presets)
            for (auto& r : pr.runs)
                for (auto* z : { &r.pri, &r.sec })
                    if (z->has_value()) roots.emplace ((*z)->sample, (*z)->key);

        std::map<int, bool> stereo;                    // the samples read, by number
        for (int i = 0; i < maxSamples; ++i)
        {
            if (st[(size_t) i] == 0) continue;
            const long long so = sbase + (long long) st[(size_t) i] - (long long) sampleBias;
            if (so < 0 || (size_t) so + 92 > b.size) { notes.add (where + ": sample " + juce::String (i + 1) + " outside the bank"); continue; }
            const int got = addSample (bi, i + 1, (size_t) so, base, where, roots.count (i + 1) ? roots[i + 1] : 60);
            if (got > 0) stereo[i + 1] = got == 2;
        }

        // A run with both layers: its note zone's crossfade / switch type (low 3 bits of its first byte, in the
        // order of the ESI-32 manual's list) decides. The secondary is the layer hard playing brings in, as the
        // manual describes (its pri / sec Hard choice is not read). Velocity switch: primary below the preset's
        // switch point (+50; 64 when none is stored), secondary from it. Velocity crossfade: primary fading
        // out, secondary in, half way at 64. Positional, realtime and unknown types: both sound, noted.
        static const char* typeNames[] = { "off", "velocity crossfade", "velocity switch", "positional crossfade",
                                           "realtime crossfade", "realtime switch" };
        auto zonesOf = [&] (const P& pr, std::vector<Zone>& out, std::set<juce::String>& why)
        {
            for (auto& r : pr.runs)
            {
                std::vector<Zone> got;
                for (auto* zp : { &r.pri, &r.sec })
                {
                    if (! zp->has_value() || ! stereo.count ((*zp)->sample)) { got.push_back ({}); got.back().sampleId.clear(); continue; }
                    const auto& z = **zp;
                    Zone zz;
                    const auto num = base + juce::String (z.sample).paddedLeft ('0', 3);
                    zz.sampleId = ! stereo[z.sample] ? num : (z.flags & 0x40) ? num + "R" : (z.flags & 0x80) ? num + "L" : num + "L|";
                    zz.loKey = r.lo; zz.hiKey = r.hi;
                    zz.root = z.key; zz.tune = z.tune; zz.pan = z.pan;
                    zz.fixedPitch = (z.flags & 2) != 0;
                    zz.playMode = (z.flags & 0x20) ? 3 : 0;
                    zz.envAttack = z.env[0]; zz.envHold = z.env[1]; zz.envDecay = z.env[2];
                    zz.envSustain = z.env[3]; zz.envRelease = z.env[4];
                    got.push_back (zz);
                }
                auto& a = got[0];
                auto& c = got[1];
                if (a.sampleId.isNotEmpty() && c.sampleId.isNotEmpty())
                {
                    if (r.type == 2)
                    {
                        const int sp = pr.xswitch > 1 && pr.xswitch <= 127 ? (int) pr.xswitch : 64;
                        a.hiVel = sp - 1; c.loVel = sp;
                    }
                    else if (r.type == 1) { a.velFade = 2; c.velFade = 1; a.fadeMid = c.fadeMid = 64; }
                    else if (r.type != 0)
                        why.insert ((r.type < 6 ? juce::String (typeNames[r.type]) : "crossfade type " + juce::String (r.type)) + " not played: both layers sound");
                }
                for (auto& zz : got) if (zz.sampleId.isNotEmpty()) out.push_back (zz);
            }
        };
        std::map<int, const P*> byNumber;
        for (auto& pr : presets) byNumber[pr.number] = &pr;
        for (auto& pr : presets)
        {
            Program p;
            p.id = "P:" + base + juce::String (pr.number);
            p.name = pr.name;
            p.folder = where;
            // The preset, then the one it links, and on down the chain (ESI-32 manual: 01 linked to 02, 02 to
            // 08, plays all three); a preset already in the chain ends it.
            std::set<int> seen;
            std::set<juce::String> why;
            for (const P* cur = &pr; cur != nullptr && seen.insert (cur->number).second;)
            {
                zonesOf (*cur, p.zones, why);
                auto it = cur->link != 0 ? byNumber.find ((int) cur->link - 1) : byNumber.end();
                cur = it != byNumber.end() ? it->second : nullptr;
            }
            p.note = juce::StringArray (std::vector<juce::String> (why.begin(), why.end()).data(), (int) why.size()).joinIntoString ("; ");
            if (! p.zones.empty()) programs.push_back (std::move (p));
        }
    }

    // Envelope times in seconds for 0-127 (emu3bm's table, 0 to 163.69 s; above 127 reads as 127).
    static float envTime (unsigned v)
    {
        static const float t[128] = {
            0.00f, 0.01f, 0.02f, 0.03f, 0.04f, 0.05f, 0.06f, 0.07f, 0.08f, 0.09f, 0.10f, 0.11f, 0.12f, 0.13f, 0.14f, 0.15f,
            0.16f, 0.17f, 0.18f, 0.19f, 0.20f, 0.21f, 0.22f, 0.23f, 0.25f, 0.26f, 0.28f, 0.29f, 0.32f, 0.34f, 0.36f, 0.38f,
            0.41f, 0.43f, 0.46f, 0.49f, 0.52f, 0.55f, 0.58f, 0.62f, 0.65f, 0.70f, 0.74f, 0.79f, 0.83f, 0.88f, 0.93f, 0.98f,
            1.04f, 1.10f, 1.17f, 1.24f, 1.31f, 1.39f, 1.47f, 1.56f, 1.65f, 1.74f, 1.84f, 1.95f, 2.06f, 2.18f, 2.31f, 2.44f,
            2.59f, 2.73f, 2.89f, 3.06f, 3.23f, 3.42f, 3.62f, 3.82f, 4.04f, 4.28f, 4.52f, 4.78f, 5.05f, 5.34f, 5.64f, 5.97f,
            6.32f, 6.67f, 7.06f, 7.46f, 7.90f, 8.35f, 8.83f, 9.34f, 9.87f, 10.45f, 11.06f, 11.70f, 12.38f, 13.11f, 13.88f, 14.70f,
            15.56f, 16.49f, 17.48f, 18.53f, 19.65f, 20.85f, 22.13f, 23.50f, 24.97f, 26.54f, 28.24f, 30.06f, 32.02f, 34.15f, 36.44f, 38.93f,
            41.64f, 44.60f, 47.84f, 51.41f, 55.34f, 59.70f, 64.56f, 70.03f, 76.22f, 83.28f, 91.40f, 100.87f, 112.09f, 125.65f, 142.36f, 163.69f };
        return t[juce::jmin (127u, v)];
    }

    static int panPercent (unsigned v)
    {
        static const int table[128] = {
            -100, -99, -97, -96, -94, -93, -91, -90, -88, -86, -85, -83, -82, -80, -79, -77, -75, -74, -72, -71, -69, -68,
            -66, -65, -63, -61, -60, -58, -57, -55, -54, -52, -50, -49, -47, -46, -44, -43, -41, -40, -38, -36, -35, -33,
            -32, -30, -29, -27, -25, -24, -22, -21, -19, -18, -16, -15, -13, -11, -10, -8, -7, -5, -4, -2, 0, 1, 3, 4, 6,
            7, 9, 11, 12, 14, 15, 17, 19, 20, 22, 23, 25, 26, 28, 30, 31, 33, 34, 36, 38, 39, 41, 42, 44, 46, 47, 49, 50,
            52, 53, 55, 57, 58, 60, 61, 63, 65, 66, 68, 69, 71, 73, 74, 76, 77, 79, 80, 82, 84, 85, 87, 88, 90, 92, 93,
            95, 96, 98, 100 };
        return table[juce::jmin (127u, v)];
    }

    bool pcm (const SampleInfo& s, std::vector<juce::int16>& out, juce::String& error) const override
    {
        if (s.index < 0 || (size_t) s.index >= recs.size()) { error = "no audio for this entry"; return false; }
        const auto& r = recs[(size_t) s.index];
        const auto& b = banks[r.bank];
        out.resize ((size_t) s.frames);
        for (size_t j = 0; j < out.size(); ++j) out[j] = (juce::int16) b16 (b, r.offset + 2 * j);
        return true;
    }
};

// ================================================================ Kurzweil K2000 / K2500 / K2600
// Layout from mpc2emu's docs/KRZ_FORMAT.md (GPL; checked there on a K2000R) and samplerdisc's
// docs/formats/kurzweil.md / kurzweil-krz.md (MIT), used as documentation only. A port of tools/kurz_reader.py.
// Disc: FAT12 / FAT16 (OEM "KMSI", "KCDM..." or a DOS one), banks (.KRZ / .K25 / .K26) in any folder, files
// through the FAT chain; or a bare bank. Bank, all big-endian: "PRAM", PCM pool offset (+4); from 32,
// objects: negative length, hash (bit 15: type << 10 | id; 36 program, 37 keymap, 38 sample), size, name
// offset, name, body at +8 + offset; a non-negative length ends them.
// Sample: header count - 1 (+2), header offset (+4, from +4), flags (+6, bit 0 stereo); 32-byte headers: root,
// flags (0x40 loaded, 0x80 one-shot), volume adjust (s8, 0.5 dB), start / loop start / loop end as pool words
// (+8 / +16 / +20; the loop inclusive), period ns (+28). Audio runs to the next loaded start.
// Keymap: default sample, method (0x10 tuning i16 | 0x08 tuning i8, 0x04 volume i8, 0x02 sample u16, 0x01
// subsample u8), base pitch, cents per entry, last entry, entry size, then 8 self-relative table offsets (one
// per velocity level); entry i is key 12 + (base + i * cents) / 100 (hardware-confirmed by mpc2emu).
// Program: tagged segments to a 0 tag; LYR (0x09) keys +3 / +4, velocity marks +5, stereo 0x20 at +8; CAL
// (0x40) keymap +11.
// Amp envelope: the layer's ENV segment (kurz_reader.amp_env), unless ENC says Natural (then the keys pad's ENV).
// F4 AMP (0x53): Adjust (+1, dB) added to the level; VelTrk (+4, dB) the zone's own velocity response (Zone::ownVel);
// pan (+14 high nibble, -7..+7) on mono samples (on stereo ones it routes the channels).
// Checked on two Kurzweil CD-ROMs (README). Not played: ROM samples / keymaps, the DSP algorithms (filters),
// natural envelopes, envelope loops, LFOs; velocity: the keymap's 8 levels and the layer's dynamic marks as 16
// velocities each (the manual's Linear map: 1-15 the quietest, 63 the top of mp).
class Kurzweil final : public Image
{
public:
    struct Head { int root = 60, flags = 0, vol = 0; long long start = 0, loopStart = 0, loopEnd = 0, end = 0; unsigned period = 0; bool ok = false; };
    struct Smp { int id = 0; juce::String name; bool stereo = false; std::vector<Head> heads; };
    struct Km { int def = 0, method = 0, base = 0, cents = 0, last = 0, size = 0; size_t tables[8] {}; };
    struct Layer { int lo = 0, hi = 127, vlo = 1, vhi = 127; bool stereo = false, natural = false, hasEnv = false, hasAmp = false;
                   int keymap = -1, adjust = 0, velTrk = 0, pan = 0; u8 env[15] {}; };
    struct Prog { int id = 0; juce::String name; std::vector<Layer> layers; };
    struct Bank
    {
        juce::String path; int index = 0;
        std::vector<unsigned> clusters; size_t size = 0, pool = 0;
        std::map<int, Smp> samples; std::map<int, Km> keymaps; std::vector<Prog> progs;
    };
    struct Rec { size_t bank; long long start; };
    std::vector<Bank> banks;
    std::vector<Rec> recs;
    bool bare = false, fat12 = false;
    size_t cb = 0, dataAt = 0, fatAt = 0, fatBytes = 0;
    unsigned nclusters = 0;

    size_t at (const Bank& b, size_t off) const { return bare ? off : dataAt + (size_t) (b.clusters[off / cb] - 2) * cb + off % cb; }
    unsigned b8 (const Bank& b, size_t off) const { return off < b.size ? bytes[at (b, off)] : 0u; }
    unsigned be16 (const Bank& b, size_t off) const { return b8 (b, off) << 8 | b8 (b, off + 1); }
    unsigned be32 (const Bank& b, size_t off) const { return be16 (b, off) << 16 | be16 (b, off + 2); }
    static int s8 (unsigned v) { return v > 127 ? (int) v - 256 : (int) v; }

    static int segLen (unsigned tag)
    {
        if (tag == 0x0F) return 7;
        struct R { unsigned lo, hi; int n; };
        static const R r[] { { 0x08, 0x0F, 15 }, { 0x10, 0x17, 7 }, { 0x18, 0x1F, 3 }, { 0x20, 0x3F, 15 }, { 0x40, 0x4F, 31 },
                             { 0x50, 0x5F, 15 }, { 0x68, 0x6F, 7 }, { 0x78, 0x7F, 31 } };
        for (auto& x : r) if (tag >= x.lo && tag <= x.hi) return x.n;
        return -1;
    }

    static double snapRate (unsigned period)
    {
        const double r = 1e9 / period;
        static const int rates[] { 8000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 96000 };
        int near = rates[0];
        for (int x : rates) if (std::abs (x - r) < std::abs (near - r)) near = x;
        return std::abs (near - r) <= 2 ? near : std::nearbyint (r);   // halves to even, as Python rounds
    }

    std::optional<unsigned> nextCluster (unsigned c) const
    {
        if (fat12)
        {
            const size_t o = (size_t) c * 3 / 2;
            if (o + 2 > fatBytes) return std::nullopt;
            unsigned v = le16 (bytes, fatAt + o);
            v = (c & 1) ? v >> 4 : v & 0xFFF;
            return v < 0xFF0 ? std::optional<unsigned> (v) : std::nullopt;
        }
        if (2 * (size_t) c + 2 > fatBytes) return std::nullopt;
        const unsigned v = le16 (bytes, fatAt + 2 * (size_t) c);
        return v < 0xFFF0 ? std::optional<unsigned> (v) : std::nullopt;
    }

    std::vector<unsigned> chain (unsigned c, size_t limit) const
    {
        std::vector<unsigned> out;
        std::set<unsigned> seen;
        std::optional<unsigned> cur = c;
        while (cur && *cur >= 2 && *cur < nclusters && seen.insert (*cur).second && out.size() < limit)
        {
            out.push_back (*cur);
            cur = nextCluster (*cur);
        }
        return out;
    }

    void walk (const std::vector<u8>& entries, const juce::String& path, std::vector<Bank>& found, std::set<unsigned>& seen, int depth)
    {
        for (size_t k = 0; k + 32 <= entries.size(); k += 32)
        {
            const u8* e = entries.data() + k;
            if (e[0] == 0) break;
            if (e[0] == 0xE5 || e[11] == 0x0F || (e[11] & 8)) continue;
            juce::String base, ext;
            for (int i = 0; i < 8; ++i) base += (juce::juce_wchar) (i == 0 && e[0] == 0x05 ? 0xE5 : e[i]);
            for (int i = 8; i < 11; ++i) ext += (juce::juce_wchar) e[i];
            base = base.trimEnd(); ext = ext.trimEnd();
            const auto name = base + (ext.isNotEmpty() ? "." + ext : juce::String());
            if (name == "." || name == "..") continue;
            const unsigned c = le16 (e + 26);
            const size_t size = le32 (e + 28);
            if (e[11] & 0x10)
            {
                if (depth > 16 || ! seen.insert (c).second) continue;
                std::vector<u8> sub;
                for (auto x : chain (c, 4096))
                {
                    const size_t o = dataAt + (size_t) (x - 2) * cb;
                    if (! bytes.has (o, cb)) break;
                    sub.insert (sub.end(), bytes.p + o, bytes.p + o + cb);
                }
                walk (sub, path + name + "/", found, seen, depth + 1);
            }
            else
            {
                const auto up = ext.toUpperCase();
                if ((up == "KRZ" || up == "K25" || up == "K26") && size >= 36)
                {
                    Bank b; b.path = path + name; b.size = size; b.clusters = { c };
                    found.push_back (std::move (b));
                }
            }
        }
    }

    bool parse (juce::String& error)
    {
        if (bytes.n >= 36 && std::memcmp (bytes.p, "PRAM", 4) == 0)
        {
            bare = true;
            format = "Kurzweil K2000 bank";
            Bank b; b.path = source.getFileName(); b.size = bytes.n; b.index = 1;
            banks.push_back (std::move (b));
            readBank (0);
            return finish();
        }
        if (bytes.n < 512) { error = "too small for a Kurzweil disc"; return false; }
        // A raw CD .bin: unwrapped only when its first sector holds a Kurzweil / FAT boot sector, so other
        // formats' .bin images are not copied here on the way to their own reader.
        bool raw = false;
        if (bytes.n >= 2352 && bytes.n % 2352 == 0 && bytes[0] == 0 && bytes[1] == 0xFF && bytes[11] == 0
            && (std::memcmp (bytes.p + 19, "KMSI", 4) == 0 || std::memcmp (bytes.p + 19, "KCDM", 4) == 0
                || (bytes[16 + 510] == 0x55 && bytes[16 + 511] == 0xAA)))
            raw = unwrapBin (bytes);
        const bool kmsi = std::memcmp (bytes.p + 3, "KMSI", 4) == 0;
        if (! (bytes[510] == 0x55 && bytes[511] == 0xAA) && ! kmsi && std::memcmp (bytes.p + 3, "KCDM", 4) != 0)
        { error = "no FAT boot sector"; return false; }
        const unsigned bps = le16 (bytes, 11), spc = bytes[13], rsvd = le16 (bytes, 14), nfat = bytes[16], nroot = le16 (bytes, 17);
        const unsigned spf = le16 (bytes, 22), total = le16 (bytes, 19) != 0 ? le16 (bytes, 19) : le32 (bytes, 32);
        if ((bps != 512 && bps != 1024 && bps != 2048) || spc == 0 || (spc & (spc - 1)) != 0 || nfat < 1 || nfat > 2 || nroot == 0 || spf == 0 || total == 0)
        { error = "FAT boot sector out of range"; return false; }
        cb = (size_t) spc * bps;
        const size_t rootAt = ((size_t) rsvd + (size_t) nfat * spf) * bps;
        dataAt = rootAt + (((size_t) nroot * 32 + bps - 1) / bps) * bps;
        if ((size_t) total * bps <= dataAt) { error = "FAT boot sector out of range"; return false; }
        const size_t clusters = ((size_t) total * bps - dataAt) / cb;
        if (clusters >= 65525) { error = "FAT32 is not a Kurzweil format"; return false; }
        fat12 = clusters < 4085;
        nclusters = (unsigned) clusters + 2;
        fatAt = (size_t) rsvd * bps;
        fatBytes = (size_t) spf * bps;
        if (! bytes.has (fatAt, fatBytes) || ! bytes.has (rootAt, (size_t) nroot * 32)) { error = "FAT volume cut short"; return false; }
        format = juce::String ("Kurzweil K2000 / K2500 / K2600 disc") + (kmsi ? " (KMSI)" : "") + (raw ? " (CD .bin)" : "");
        std::vector<Bank> found;
        std::set<unsigned> seen;
        walk (std::vector<u8> (bytes.p + rootAt, bytes.p + rootAt + (size_t) nroot * 32), {}, found, seen, 0);
        for (auto& b : found)
        {
            const auto need = (b.size + cb - 1) / cb;
            b.clusters = chain (b.clusters[0], need);
            bool ok = b.clusters.size() == need;
            for (auto c : b.clusters) ok = ok && bytes.has (dataAt + (size_t) (c - 2) * cb, cb);
            if (! ok) { notes.add (b.path + ": clusters missing"); continue; }
            if (b8 (b, 0) != 'P' || b8 (b, 1) != 'R' || b8 (b, 2) != 'A' || b8 (b, 3) != 'M') { notes.add (b.path + ": not a PRAM bank"); continue; }
            b.index = (int) banks.size() + 1;
            banks.push_back (std::move (b));
            readBank (banks.size() - 1);
        }
        if (banks.empty()) { error = "FAT volume with no Kurzweil banks"; return false; }
        return finish();
    }

    bool finish()
    {
        for (size_t bi = 0; bi < banks.size(); ++bi) addSamples (bi);
        for (size_t bi = 0; bi < banks.size(); ++bi) addPrograms (bi);
        notes.add ("Kurzweil programs: ROM samples and keymaps, the DSP algorithms (filters), natural envelopes and LFOs are not played; "
                   "velocity levels are taken as 16 velocities each");
        return true;
    }

    void readBank (size_t bi)
    {
        auto& b = banks[bi];
        const size_t n = b.size;
        b.pool = be32 (b, 4);
        if (b.pool < 32 || b.pool > n) { notes.add (b.path + ": PCM pool outside the bank"); return; }
        size_t o = 32;
        while (o + 10 <= b.pool)
        {
            const auto len = (juce::int32) be32 (b, o);
            if (len >= 0) break;
            const size_t end = o + (size_t) (-(juce::int64) len);
            if (end > n || -(juce::int64) len < 12) { notes.add (b.path + ": object list runs past the bank"); break; }
            const unsigned h = be16 (b, o + 4), ofs = be16 (b, o + 8);
            juce::String name;
            for (size_t i = 0; i < 16; ++i) { const auto c = b8 (b, o + 10 + i); if (c == 0) break; name += (juce::juce_wchar) c; }
            name = name.trimEnd();
            const int typ = (int) ((h & 0x8000) ? h >> 10 : h >> 8), oid = (int) ((h & 0x8000) ? h & 0x3FF : h & 0xFF);
            const size_t body = o + 8 + ofs;
            if (body > end) { o = end; continue; }
            if (typ == 38 && body + 12 <= end)
            {
                Smp s; s.id = oid; s.name = name;
                const unsigned nh = be16 (b, body + 2) + 1;
                const bool st = (b8 (b, body + 6) & 1) != 0;
                for (unsigned k = 0; k < nh; ++k)
                {
                    const size_t q = body + 4 + be16 (b, body + 4) + 32 * (size_t) k;
                    if (q + 32 > end) break;
                    Head hd;
                    hd.root = (int) b8 (b, q); hd.flags = (int) b8 (b, q + 1); hd.vol = s8 (b8 (b, q + 2));
                    hd.start = (juce::int32) be32 (b, q + 8); hd.loopStart = (juce::int32) be32 (b, q + 16);
                    hd.loopEnd = (juce::int32) be32 (b, q + 20); hd.period = be32 (b, q + 28);
                    hd.ok = (hd.flags & 0x40) != 0 && hd.period != 0 && hd.start >= 0;
                    s.heads.push_back (hd);
                }
                s.stereo = st && s.heads.size() == 2 && s.heads[0].ok && s.heads[1].ok;
                b.samples[oid] = std::move (s);
            }
            else if (typ == 37 && body + 28 <= end)
            {
                Km km;
                km.def = (int) be16 (b, body); km.method = (int) be16 (b, body + 2); km.base = (int) (juce::int16) be16 (b, body + 4);
                km.cents = (int) be16 (b, body + 6); km.last = (int) be16 (b, body + 8); km.size = (int) be16 (b, body + 10);
                for (size_t j = 0; j < 8; ++j) km.tables[j] = body + 12 + 2 * j + be16 (b, body + 12 + 2 * j);
                b.keymaps[oid] = km;
            }
            else if (typ == 36)
            {
                Prog p; p.id = oid; p.name = name;
                Layer* ly = nullptr;
                for (size_t q = body; q < end;)
                {
                    const unsigned tag = b8 (b, q);
                    if (tag == 0) break;
                    const int sl = segLen (tag);
                    if (sl < 0 || q + 1 + (size_t) sl > end) break;
                    if (tag == 0x09)
                    {
                        const unsigned v = b8 (b, q + 6);
                        Layer l;
                        l.lo = (int) b8 (b, q + 4); l.hi = (int) b8 (b, q + 5);
                        l.vlo = juce::jmax (1, 16 * (int) ((v >> 3) & 7)); l.vhi = 16 * (7 - (int) (v & 7)) + 15;
                        l.stereo = (b8 (b, q + 9) & 0x20) != 0;
                        p.layers.push_back (l);
                        ly = &p.layers.back();
                    }
                    else if (tag == 0x20 && ly != nullptr)
                        ly->natural = b8 (b, q + 2) == 1;
                    else if (tag == 0x21 && ly != nullptr && ! ly->hasEnv)
                    {
                        ly->hasEnv = true;
                        for (size_t i = 0; i < 15; ++i) ly->env[i] = (u8) b8 (b, q + 1 + i);
                    }
                    else if (tag == 0x53 && ly != nullptr && ! ly->hasAmp)
                    {
                        ly->hasAmp = true;
                        ly->adjust = s8 (b8 (b, q + 2)); ly->velTrk = s8 (b8 (b, q + 5));
                        const int nib = (int) (b8 (b, q + 15) >> 4);
                        ly->pan = nib > 7 ? nib - 16 : nib;
                    }
                    else if (tag == 0x40 && ly != nullptr && ly->keymap < 0)
                        ly->keymap = (int) be16 (b, q + 12);
                    q += 1 + (size_t) sl;
                }
                b.progs.push_back (std::move (p));
            }
            o = end;
        }
        // Each loaded header's audio runs to the next loaded start above it, or the pool's end.
        const long long poolWords = (long long) (n - b.pool) / 2;
        std::vector<long long> starts;
        for (auto& [id, s] : b.samples) for (auto& h : s.heads) if (h.ok) starts.push_back (h.start);
        std::sort (starts.begin(), starts.end());
        for (auto& [id, s] : b.samples)
            for (auto& h : s.heads)
            {
                if (! h.ok) continue;
                const auto it = std::upper_bound (starts.begin(), starts.end(), h.start);
                h.end = juce::jmin (it != starts.end() ? *it : poolWords, poolWords);
            }
    }

    static juce::String sampleId (const Bank& b, const Smp& s, size_t k, char side)
    {
        auto id = juce::String (b.index) + "/" + juce::String (s.id);
        if (s.stereo) return id + (side != 0 ? juce::String::charToString (side) : juce::String());
        return id + (s.heads.size() > 1 ? "." + juce::String ((int) k + 1) : juce::String());
    }

    static bool playable (const Head& h) { return h.ok && h.end > h.start; }

    void addSamples (size_t bi)
    {
        const auto& b = banks[bi];
        for (auto& [id, s] : b.samples)
        {
            std::vector<size_t> made;
            for (size_t k = 0; k < s.heads.size(); ++k)
            {
                const auto& h = s.heads[k];
                if (! playable (h)) continue;
                SampleInfo si;
                si.id = sampleId (b, s, k, s.stereo ? "LR"[k] : 0);
                si.name = s.name + (s.stereo ? juce::String (" ") + "LR"[k] : s.heads.size() > 1 ? " " + juce::String ((int) k + 1) : juce::String());
                si.folder = b.path;
                si.rate = snapRate (h.period);
                si.root = h.root;
                si.frames = (int) (h.end - h.start);
                // [loop start, sample end], inclusive; held to this sample's last word (kurz_reader.loop).
                if (! (h.flags & 0x80) && h.start <= h.loopStart && h.loopStart < h.end && h.loopEnd >= h.loopStart)
                {
                    si.loopStart = (int) (h.loopStart - h.start);
                    si.loopEnd = (int) (juce::jmin (h.loopEnd, h.end - 1) - h.start);
                }
                si.index = (int) recs.size();
                recs.push_back ({ bi, h.start });
                made.push_back (samples.size());
                samples.push_back (si);
            }
            if (s.stereo && made.size() == 2)
            {
                SampleInfo st = samples[made[0]];
                st.id = sampleId (b, s, 0, 'L') + "|";
                st.rightId = samples[made[1]].id;
                st.name = s.name + " (stereo)";
                st.frames = juce::jmax (samples[made[0]].frames, samples[made[1]].frames);
                samples.push_back (st);
            }
        }
    }

    // kurz_reader.amp_env: the ENV segment (0x21): loop flag, then (level %, time byte) for Att1-3, Dec1, Rel1-3;
    // levels through the K2000's measured curve, times on its grid; an unused stage (0, 0) holds the level before.
    static double envTime (unsigned b)
    {
        static const double grid[][2] { { 2.0, 0.02 }, { 5.0, 0.04 }, { 10.0, 0.10 }, { 15.0, 0.5 }, { 25.0, 1.0 }, { 60.0, 5.0 } };
        int steps = (int) b - 3;
        double t = 0.0, start = 0.0;
        for (auto& g : grid)
        {
            if (steps <= 0) break;
            const int n = juce::jmin (steps, (int) std::nearbyint ((g[0] - start) / g[1]));
            t += n * g[1]; steps -= n; start = g[0];
        }
        return t;
    }
    static double levelGain (int pct)
    {
        static const double tab[][2] { { 3, -69.01 }, { 4, -59.92 }, { 6, -47.99 }, { 9, -41.98 }, { 12, -37.96 }, { 18, -31.95 }, { 22, -29.13 },
                                       { 25, -28.03 }, { 30, -25.92 }, { 35, -24.07 }, { 40, -22.08 }, { 45, -20.07 }, { 50, -18.07 }, { 71, -9.71 },
                                       { 75, -8.37 }, { 80, -6.70 }, { 85, -5.03 }, { 90, -3.34 }, { 95, -1.68 }, { 100, 0.0 } };
        const int p = juce::jmin (pct, 100);
        if (p <= 0) return 0.0;
        if (p < 3) return std::pow (10.0, (-69.01 - 9.09 * (3 - p)) / 20.0);
        for (size_t i = 0; i + 1 < std::size (tab); ++i)
            if (tab[i][0] <= p && p <= tab[i + 1][0])
                return std::pow (10.0, (tab[i][1] + (tab[i + 1][1] - tab[i][1]) * (p - tab[i][0]) / (tab[i + 1][0] - tab[i][0])) / 20.0);
        return 1.0;
    }
    static double engineDecay (double t, double sus)
    {
        if (t <= 0 || sus <= 0 || sus >= 1) return t;
        return t / 2 * std::log (1e-4) / std::log ((std::sqrt (sus) - sus) / (1 - sus));
    }
    struct Env { double a, d, s, r, peak; };
    static std::optional<Env> ampEnv (const u8* seg)
    {
        int level = 0;
        double lv[4], tm[4];
        for (int k = 0; k < 4; ++k)
        {
            const int l = s8 (seg[1 + 2 * k]); const unsigned tb = seg[2 + 2 * k];
            if (l == 0 && tb == 0) { lv[k] = levelGain (level); tm[k] = 0; continue; }
            level = juce::jmax (l, 0); lv[k] = levelGain (level); tm[k] = envTime (tb);
        }
        int i = 0;
        for (int k = 1; k < 4; ++k) if (lv[k] > lv[i]) i = k;
        if (lv[i] <= 0) return std::nullopt;
        Env e { 0, 0, lv[3] / lv[i], 0, lv[i] };
        double dsum = 0;
        for (int k = 0; k < 4; ++k) (k <= i ? e.a : dsum) += tm[k];
        e.d = engineDecay (dsum, e.s);
        for (int k = 4; k < 7; ++k)
        {
            const int l = s8 (seg[1 + 2 * k]); const unsigned tb = seg[2 + 2 * k];
            if (l == 0 && tb == 0) continue;
            e.r += envTime (tb);
            if (l <= 0) break;
        }
        return e;
    }

    struct Entry { int tune, vol, sid, ss; };
    std::optional<Entry> entry (const Bank& b, const Km& km, size_t table, int i) const
    {
        size_t q = table + (size_t) i * (size_t) km.size;
        if (q + (size_t) km.size > b.size) return std::nullopt;
        Entry e { 0, 0, km.def, 1 };
        if (km.method & 0x10) { e.tune = (int) (juce::int16) be16 (b, q); q += 2; }
        else if (km.method & 0x08) { e.tune = s8 (b8 (b, q)); q += 1; }
        if (km.method & 0x04) { e.vol = s8 (b8 (b, q)); q += 1; }
        if (km.method & 0x02) { e.sid = (int) be16 (b, q); q += 2; }
        if (km.method & 0x01) e.ss = (int) b8 (b, q);
        return e;
    }

    // kurz_reader.program_zones: per layer, the keymap's entries in the layer's key and velocity windows; one zone
    // per run of keys playing the same sample at the same level, tracking (same tuning) or fixed (the tuning
    // cancelling the key).
    void addPrograms (size_t bi)
    {
        const auto& b = banks[bi];
        for (auto& pr : b.progs)
        {
            Program prog;
            prog.id = "P:" + juce::String (b.index) + "/" + juce::String (pr.id);
            if (findProgram (prog.id) != nullptr) continue;
            prog.name = pr.name;
            prog.folder = b.path;
            std::set<juce::String> why;
            for (auto& ly : pr.layers)
            {
                const auto kmIt = b.keymaps.find (ly.keymap);
                if (kmIt == b.keymaps.end()) { why.insert ("layers using keymaps not on the disc (ROM) left out"); continue; }
                const auto& km = kmIt->second;
                if (km.cents == 0) continue;
                std::optional<Env> env;
                if (ly.hasEnv && ! ly.natural)
                {
                    env = ampEnv (ly.env);
                    if (! env) continue;                 // an envelope that never opens: the layer is silent
                    if (ly.env[0] != 0) why.insert ("amp envelope loops not played");
                }
                struct G { int v0, v1; size_t tab; };
                std::vector<G> groups;
                for (int j = 0; j < 8; ++j)
                {
                    const int v0 = juce::jmax (1, 16 * j), v1 = 16 * j + 15;
                    if (! groups.empty() && groups.back().tab == km.tables[j]) groups.back().v1 = v1;
                    else groups.push_back ({ v0, v1, km.tables[j] });
                }
                for (auto& g : groups)
                {
                    const int vlo = juce::jmax (g.v0, ly.vlo), vhi = juce::jmin (g.v1, ly.vhi);
                    if (vlo > vhi) continue;
                    struct Run { juce::String id; int root, tune; double db; int c, hi, mode; size_t zone; };   // mode 0 none, 1 track, 2 fix
                    std::optional<Run> run;
                    for (int key = juce::jmax (0, ly.lo); key <= juce::jmin (127, ly.hi); ++key)
                    {
                        const double x = ((key - 12) * 100.0 - km.base) / km.cents;
                        const int i = (int) std::floor (x + 0.5);
                        std::optional<Entry> e;
                        if (i >= 0 && i <= km.last) e = entry (b, km, g.tab, i);
                        struct Z { juce::String id; int root, tune; double db; float pan; };
                        std::optional<Z> z;
                        if (e && e->sid != 0)
                        {
                            const auto sIt = b.samples.find (e->sid);
                            if (sIt == b.samples.end()) why.insert ("samples not on the disc (ROM or another bank) left out");
                            else
                            {
                                const auto& s = sIt->second;
                                const size_t k = s.stereo ? 0 : (e->ss >= 1 && e->ss <= (int) s.heads.size() ? (size_t) e->ss - 1 : 0);
                                if (k < s.heads.size() && playable (s.heads[k]))
                                {
                                    const auto& h = s.heads[k];
                                    // the pair only when both channels play (addSamples makes it then); else the left alone
                                    const bool pair = s.stereo && ly.stereo && s.heads.size() > 1 && playable (s.heads[1]);
                                    z = Z { sampleId (b, s, k, 'L') + (pair ? "|" : ""), h.root, e->tune, (h.vol + e->vol) * 0.5,
                                            s.stereo ? 0.0f : (float) ly.pan / 7.0f };
                                }
                            }
                        }
                        if (! z) { run.reset(); continue; }
                        const int c = (key - z->root) * 100 + z->tune;
                        if (run && run->id == z->id && run->root == z->root && run->db == z->db && run->hi == key - 1)
                        {
                            if ((run->mode == 0 || run->mode == 1) && z->tune == run->tune) run->mode = 1;
                            else if ((run->mode == 0 || run->mode == 2) && c == run->c) run->mode = 2;
                            else run.reset();
                            if (run)
                            {
                                run->hi = key;
                                auto& zz = prog.zones[run->zone];
                                zz.hiKey = key;
                                if (run->mode == 2) { zz.fixedPitch = true; zz.tune = run->c / 100.0; }
                                continue;
                            }
                        }
                        Zone zn;
                        zn.sampleId = z->id; zn.loKey = zn.hiKey = key; zn.loVel = vlo; zn.hiVel = vhi;
                        zn.root = z->root; zn.tune = z->tune / 100.0;
                        zn.level = (float) (std::pow (10.0, juce::jmin (z->db + ly.adjust, 18.75) / 20.0) * (env ? env->peak : 1.0));
                        zn.ownVel = ly.hasAmp; zn.velTrackDb = (float) ly.velTrk; zn.pan = z->pan;
                        if (env)
                        {
                            zn.envAttack = (float) env->a; zn.envHold = 0.0f; zn.envDecay = (float) env->d;
                            zn.envSustain = (float) env->s; zn.envRelease = (float) env->r;
                        }
                        run = Run { z->id, z->root, z->tune, z->db, c, key, 0, prog.zones.size() };
                        prog.zones.push_back (zn);
                    }
                }
            }
            if (prog.zones.empty()) continue;
            for (auto& w : why) prog.note += (prog.note.isEmpty() ? "" : "; ") + w;
            programs.push_back (std::move (prog));
        }
    }

    bool pcm (const SampleInfo& s, std::vector<juce::int16>& out, juce::String& error) const override
    {
        if (s.index < 0 || (size_t) s.index >= recs.size()) { error = "no audio for this entry"; return false; }
        const auto& r = recs[(size_t) s.index];
        const auto& b = banks[r.bank];
        out.resize ((size_t) s.frames);
        const size_t base = b.pool + 2 * (size_t) r.start;
        for (size_t j = 0; j < out.size(); ++j) out[j] = (juce::int16) be16 (b, base + 2 * j);
        return true;
    }
};

} // namespace

// ================================================================ shared

bool Bytes::openFile (const juce::File& f)
{
    map = std::make_unique<juce::MemoryMappedFile> (f, juce::MemoryMappedFile::readOnly);
    if (map->getData() == nullptr && f.getSize() > 0) return false;
    p = (const juce::uint8*) map->getData();
    n = map->getSize();
    return true;
}

const Program* Image::findProgram (const juce::String& id) const
{
    for (auto& p : programs) if (p.id == id) return &p;
    return nullptr;
}

const SampleInfo* Image::find (const juce::String& id) const
{
    for (auto& s : samples) if (s.id == id) return &s;
    return nullptr;
}

bool Image::load (const SampleInfo& s, juce::AudioBuffer<float>& out, juce::String& error) const
{
    std::vector<juce::int16> l, r;
    const SampleInfo* right = s.rightId.isNotEmpty() ? find (s.rightId) : nullptr;
    const SampleInfo* left = right != nullptr ? find (s.id.upToLastOccurrenceOf ("|", false, false)) : &s;
    if (left == nullptr || ! pcm (*left, l, error)) return false;
    if (right != nullptr && ! pcm (*right, r, error)) return false;
    const int n = (int) juce::jmax (l.size(), r.size());
    out.setSize (right != nullptr ? 2 : 1, n);
    out.clear();
    for (int i = 0; i < (int) l.size(); ++i) out.setSample (0, i, l[(size_t) i] / 32768.0f);
    for (int i = 0; i < (int) r.size(); ++i) out.setSample (1, i, r[(size_t) i] / 32768.0f);
    return true;
}

void Image::addStereoPairs()
{
    // Nothing on the disk records a pair: it is a naming rule, so the mono entries stay too.
    std::map<juce::String, std::pair<const SampleInfo*, const SampleInfo*>> sides;
    for (auto& s : samples)
    {
        const auto n = s.name;
        if (n.length() < 3) continue;
        const auto sep = n[n.length() - 2], side = juce::CharacterFunctions::toUpperCase (n.getLastCharacter());
        if ((sep != '-' && sep != '~') || (side != 'L' && side != 'R')) continue;
        auto& slot = sides[s.folder + "\n" + n.dropLastCharacters (2)];
        (side == 'L' ? slot.first : slot.second) = &s;
    }
    std::vector<SampleInfo> extra;
    for (auto& [key, lr] : sides)
    {
        if (lr.first == nullptr || lr.second == nullptr || lr.first->rate != lr.second->rate) continue;
        SampleInfo st = *lr.first;
        st.id = lr.first->id + "|";
        st.rightId = lr.second->id;
        st.name = lr.first->name.dropLastCharacters (2) + " (stereo)";
        st.frames = juce::jmax (lr.first->frames, lr.second->frames);
        extra.push_back (st);
    }
    samples.insert (samples.end(), extra.begin(), extra.end());
}

namespace
{
    // Tries each format on a fresh copy of the bytes (readers may unwrap them in place).
    std::unique_ptr<Image> detect (std::function<bool (Bytes&)> load, const juce::String& name, juce::String& error,
                                   const juce::File& source = {})
    {
        auto attempt = [&] (auto img) -> std::unique_ptr<Image>
        {
            if (! load (img->bytes)) { error = "could not read the file"; return nullptr; }
            img->source = source;
            juce::String why;
            if (img->parse (why))
            {
                if (img->label.isEmpty()) img->label = name;
                // Damaged programs can carry any byte: keep every zone inside MIDI's ranges.
                for (auto& p : img->programs)
                    for (auto& z : p.zones)
                    {
                        z.loKey = juce::jlimit (0, 127, z.loKey); z.hiKey = juce::jlimit (z.loKey, 127, z.hiKey);
                        z.loVel = juce::jlimit (1, 127, z.loVel); z.hiVel = juce::jlimit (z.loVel, 127, z.hiVel);
                        z.root = juce::jlimit (-1, 127, z.root);
                        z.tune = juce::jlimit (-96.0, 96.0, z.tune);              // damaged tune words reach +/-2048
                        z.level = juce::jlimit (0.0f, maxZoneLevel, z.level);
                        z.fadeMid = juce::jlimit (1, 126, z.fadeMid);
                    }
                return std::move (img);
            }
            error += (error.isEmpty() ? "" : "; ") + why;
            return nullptr;
        };
        error.clear();
        // Strongest signatures first: an Ensoniq floppy is the same size as an Akai one.
        if (auto i = attempt (std::make_unique<Emu3>())) return i;
        if (auto i = attempt (std::make_unique<Kurzweil>())) return i;
        if (auto i = attempt (std::make_unique<RolandS7>())) return i;
        if (auto i = attempt (std::make_unique<Ensoniq>())) return i;
        if (auto i = attempt (std::make_unique<Akai>())) return i;
        if (auto i = attempt (std::make_unique<Roland12>())) return i;
        error = "not a recognised sampler disk (" + error + ")";
        return nullptr;
    }
}

// HxC HFE v1 floppy capture -> sector image (tools/hfe_to_img.py; HxC2001's HFE notes). Header:
// "HXCPICFE", revision, tracks (9), sides (10), encoding (11), track list at block (18-19). Each track
// entry: data offset in 512-byte blocks, length in bytes; data blocks hold 256 bytes of side 0 then 256
// of side 1, MFM cells least significant bit first. Sectors: sync A1* x3 (cells 0x4489), FE C H R N CRC,
// then sync + FB/F8 + 128 << N bytes + CRC; both CRCs (CCITT) must check. Written track by track, side 0
// then 1, in sector-number order; an unreadable sector is left zero.
bool decodeHfe (const u8* p, size_t n, juce::MemoryBlock& out, juce::String& error)
{
    if (n < 512 || std::memcmp (p, "HXCPICFE", 8) != 0) return false;
    const int tracks = p[9], sides = p[10];
    const size_t list = (size_t) (p[18] | p[19] << 8) * 512;
    if (tracks == 0 || tracks > 100 || sides < 1 || sides > 2 || list + 4 * (size_t) tracks > n)
    { error = "HFE header out of range"; return true; }
    auto crc16 = [] (const u8* d, size_t len, juce::uint16 crc)
    {
        for (size_t i = 0; i < len; ++i)
        {
            crc ^= (juce::uint16) (d[i] << 8);
            for (int k = 0; k < 8; ++k) crc = (juce::uint16) ((crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1);
        }
        return crc;
    };
    struct Sector { int size; std::vector<u8> data; };
    std::map<std::tuple<int, int, int>, Sector> got;
    std::vector<u8> side[2], bits;
    for (int t = 0; t < tracks; ++t)
    {
        const size_t off = (size_t) (p[list + 4 * (size_t) t] | p[list + 4 * (size_t) t + 1] << 8) * 512;
        const size_t len = (size_t) (p[list + 4 * (size_t) t + 2] | p[list + 4 * (size_t) t + 3] << 8);
        side[0].clear(); side[1].clear();
        for (size_t blk = 0; blk < len && off + blk < n; blk += 512)
        {
            const size_t take = juce::jmin ((size_t) 256, (len - blk) / 2);
            for (int s = 0; s < 2; ++s)
                for (size_t i = 0; i < take && off + blk + (size_t) s * 256 + i < n; ++i) side[s].push_back (p[off + blk + (size_t) s * 256 + i]);
        }
        for (int s = 0; s < sides; ++s)
        {
            bits.clear();
            for (auto b : side[s]) for (int k = 0; k < 8; ++k) bits.push_back ((u8) ((b >> k) & 1));
            const size_t wrap = juce::jmin ((size_t) 4096, bits.size());
            for (size_t i = 0; i < wrap; ++i) bits.push_back (bits[i]);   // a sector can straddle the index
            const size_t nb = bits.size();
            auto byteAt = [&] (size_t q) -> int
            {
                if (q + 16 > nb) return -1;
                int v = 0;
                for (int k = 0; k < 8; ++k) v = (v << 1) | bits[q + 2 * (size_t) k + 1];
                return v;
            };
            std::vector<size_t> marks;
            juce::uint16 word = 0;
            for (size_t i = 0; i < nb; ++i) { word = (juce::uint16) ((word << 1) | bits[i]); if (word == 0x4489) marks.push_back (i + 1); }
            int idC = -1, idR = -1, idN = -1;
            for (size_t j = 0; j + 2 < marks.size(); ++j)
            {
                const size_t q0 = marks[j];
                if (marks[j + 1] != q0 + 16 || marks[j + 2] != q0 + 32) continue;
                const size_t q = q0 + 32;
                const int mark = byteAt (q);
                u8 buf[4 + 6];
                buf[0] = buf[1] = buf[2] = 0xA1;
                if (mark == 0xFE)
                {
                    buf[3] = 0xFE;
                    bool ok = true;
                    for (int k = 0; k < 6 && ok; ++k) { const int v = byteAt (q + 16 + 16 * (size_t) k); ok = v >= 0; buf[4 + k] = (u8) v; }
                    if (ok && crc16 (buf, 8, 0xFFFF) == (juce::uint16) (buf[8] << 8 | buf[9])) { idC = buf[4]; idR = buf[6]; idN = buf[7] & 3; }
                    else idC = -1;
                }
                else if ((mark == 0xFB || mark == 0xF8) && idC >= 0)
                {
                    const size_t size = (size_t) 128 << idN;
                    std::vector<u8> d (4 + size + 2);
                    d[0] = d[1] = d[2] = 0xA1; d[3] = (u8) mark;
                    bool ok = true;
                    for (size_t k = 0; k < size + 2 && ok; ++k) { const int v = byteAt (q + 16 + 16 * k); ok = v >= 0; d[4 + k] = (u8) v; }
                    if (ok && crc16 (d.data(), 4 + size, 0xFFFF) == (juce::uint16) (d[4 + size] << 8 | d[5 + size]))
                        got.emplace (std::make_tuple (t, s, idR), Sector { idN, std::vector<u8> (d.begin() + 4, d.begin() + 4 + (long) size) });
                    idC = -1;
                }
            }
        }
    }
    if (got.empty()) { error = "HFE capture holds no readable sectors"; return true; }
    std::set<int> numbers;
    int sizeCode = 0;
    for (auto& [k, s] : got) { numbers.insert (std::get<2> (k)); sizeCode = juce::jmax (sizeCode, s.size); }
    const size_t size = (size_t) 128 << sizeCode;
    if (numbers.size() > 64) { error = "HFE capture has implausible sector numbering"; return true; }
    out.setSize ((size_t) tracks * (size_t) sides * numbers.size() * size, true);
    size_t at = 0;
    for (int t = 0; t < tracks; ++t)
        for (int s = 0; s < sides; ++s)
            for (int r : numbers)
            {
                if (auto it = got.find (std::make_tuple (t, s, r)); it != got.end())
                    std::memcpy ((u8*) out.getData() + at, it->second.data.data(), juce::jmin (size, it->second.data.size()));
                at += size;
            }
    return true;
}

std::unique_ptr<Image> open (const juce::MemoryBlock& data, const juce::String& name, juce::String& error)
{
    juce::MemoryBlock sectors;
    error.clear();
    if (decodeHfe ((const u8*) data.getData(), data.getSize(), sectors, error))
    {
        if (sectors.getSize() == 0) return nullptr;
        auto img = detect ([&] (Bytes& b) { b.own (juce::MemoryBlock (sectors)); return true; }, name, error);
        if (img != nullptr) img->format += " (HFE capture)";
        return img;
    }
    return detect ([&] (Bytes& b) { b.own (juce::MemoryBlock (data)); return true; }, name, error);
}

std::unique_ptr<Image> open (const juce::File& file, juce::String& error)
{
    if (! file.existsAsFile()) { error = "file not found"; return nullptr; }
    if (file.getFileExtension().equalsIgnoreCase (".hfe"))
    {
        juce::MemoryBlock m;
        if (! file.loadFileAsData (m)) { error = "could not read the file"; return nullptr; }
        return open (m, file.getFileNameWithoutExtension(), error);
    }
    return detect ([&] (Bytes& b) { return b.openFile (file); }, file.getFileNameWithoutExtension(), error, file);
}

juce::uint64 fnv1a (const std::vector<juce::int16>& pcm)
{
    juce::uint64 h = 0xcbf29ce484222325ull;
    for (auto v : pcm)
        for (int k = 0; k < 2; ++k) { h ^= (juce::uint8) ((juce::uint16) v >> (8 * k)); h *= 0x100000001b3ull; }
    return h;
}
}
