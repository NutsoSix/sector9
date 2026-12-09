#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <memory>
#include <vector>

// Sampler disk images, read in place: Akai S900/S1000/S3000, Ensoniq EPS/ASR, Roland S-7xx,
// Roland S-50/S-550/S-330/W-30, E-mu Emulator III / IV and Kurzweil K2000 / K2500 / K2600. A C++ port of tools/*_reader.py, tested against them sample for
// sample (Tests/DiskTests.cpp + tools/make_fixtures.py). Format notes and sources: those files.
namespace disk
{
struct SampleInfo
{
    juce::String id;          // stable within the image; also what a saved session stores
    juce::String folder;      // grouping shown in the library ("A / STRINGS")
    juce::String name;
    juce::String note;        // anything the reader wants the user to know
    double rate = 44100.0;
    int root = 60, loopStart = -1, loopEnd = -1;   // loop end inclusive; -1 = no loop
    int loopType = 0;         // 0 forward, 1 alternate (ping-pong), 2 loop until release, then on to the end
    // loopType 3 = timed: loop for dwellMs, then on to the end (Akai)
    int dwellMs = 0;
    bool reverse = false;     // one-shot played backwards
    int frames = 0;
    juce::String rightId;     // set on joined stereo entries: the right channel's id
    int index = -1;           // reader-private
};

// A program / instrument / patch: samples spread over the keyboard, optionally split by velocity.
// The loudest a zone may be: +18.75 dB, the most an S900 program asks for (loudness +50 in 0.375 dB steps;
// 96 zones on 268 of Akai's own library disks do). Damaged programs can carry any byte, so every zone is held to it.
inline const float maxZoneLevel = juce::Decibels::decibelsToGain (18.75f);

struct Zone
{
    juce::String sampleId;
    int loKey = 0, hiKey = 127, loVel = 1, hiVel = 127;   // MIDI, inclusive
    int root = -1;            // -1: the sample's own root key
    double tune = 0.0;        // semitones added (Akai keygroup + zone tune)
    float pan = 0.0f;         // -1 left .. 1 right (Akai zone pan)
    int playMode = 0;         // Akai: 0 as the sample, 1 loop in release, 2 loop until release, 3 no loop, 4 play to the end
    float level = 1.0f;       // gain (Roland Unison: two voices at -3 dB each), at most maxZoneLevel
    int velFade = 0;          // 0 none; 1 rises with velocity (v / 127); 2 falls (1 - v / 127): Roland X-Fade
    bool onRelease = false;   // sounds on key-up, with the key's note-on velocity (Ensoniq key-up layers)
    int fadeMid = 64;         // velFade: the velocity where the fade is at 50% (Akai S900 crossfade)
    bool fixedPitch = false;  // every key plays at the root pitch (Akai S900 "transpose disable")
    double keyTrack = 1.0;    // semitones per key away from the root (Roland S-7xx slot Pitch KF n/8: 0 = fixed)
    int panMode = 0;          // 0 the pan above; per hit: 1 random, 2 key+ (A0 left, C4 centre, C7 right), 3 key-,
                              // 4 alternate hard left / right (Roland S-7xx sample pan Rnd, Ky+, Ky-, Alt)
    int channel = 0;          // 0 any MIDI channel, else 1-16 only (Roland S-7xx performance parts)
    int rrGroup = 0;          // 0 none; 1-16: zones of the group that a hit would sound take turns (LAYERS; no disk sets it)
    // The zone's own amp envelope (E-mu), in place of the keys pad's ENV: seconds, sustain 0..1. envAttack < 0: none.
    float envAttack = -1.0f, envHold = 0.0f, envDecay = 0.0f, envSustain = 1.0f, envRelease = 0.0f;
    // The zone's own velocity response, in place of the keys pad's VEL LEVEL (Kurzweil F4 AMP VelTrk): the
    // level falls velTrackDb from velocity 127 to 1, a straight line in dB.
    bool ownVel = false;
    float velTrackDb = 0.0f;
};
struct Program
{
    juce::String id, name, folder, note;
    std::vector<Zone> zones;
    struct Part { juce::String patch; int channel = 0, loKey = 0, hiKey = 127; };
    std::vector<Part> parts;     // a multitimbral setup's parts that play (Roland S-7xx performances), in part order
};

// The image's bytes: memory-mapped when they can be read as they are, decoded into memory when
// the container has to be unwrapped (CD .bin sectors, Giebler block maps).
struct Bytes
{
    std::unique_ptr<juce::MemoryMappedFile> map;
    juce::MemoryBlock owned;
    const juce::uint8* p = nullptr;
    size_t n = 0;

    bool openFile (const juce::File&);
    void own (juce::MemoryBlock&& m) { owned = std::move (m); map.reset(); p = (const juce::uint8*) owned.getData(); n = owned.getSize(); }
    bool has (size_t offset, size_t len) const { return offset <= n && len <= n - offset; }
    juce::uint8 operator[] (size_t i) const { return i < n ? p[i] : 0; }
};

class Image
{
public:
    virtual ~Image() = default;

    juce::String format, label;
    std::vector<SampleInfo> samples;
    std::vector<Program> programs;
    juce::StringArray notes;

    // The sample as signed 16-bit words, exactly as the Python readers export it.
    virtual bool pcm (const SampleInfo&, std::vector<juce::int16>& out, juce::String& error) const = 0;

    // Mono or joined stereo, as floats in -1..1.
    bool load (const SampleInfo&, juce::AudioBuffer<float>& out, juce::String& error) const;
    const SampleInfo* find (const juce::String& id) const;
    const Program* findProgram (const juce::String& id) const;

    Bytes bytes;               // the image itself (readers only)
    juce::File source;         // the file it was opened from (none when opened from memory): a reader may
                               // look next to it, as the S-7xx floppy reader does for the other disks of a set
    juce::StringArray volumeFiles;  // every file this image reads from, when more than its own (the disks of an
                                    // S-7xx set found together), sorted: two images with the same list read
                                    // the same volume, so a library lists it once

protected:
    void addStereoPairs();     // "NAME-L"/"NAME-R" (Akai), "NAME~L"/"NAME~R" (Roland): one stereo entry more
};

// Detects the format. On failure returns null and says why.
std::unique_ptr<Image> open (const juce::File& file, juce::String& error);
std::unique_ptr<Image> open (const juce::MemoryBlock& data, const juce::String& name, juce::String& error);   // tests, fuzzing

juce::uint64 fnv1a (const std::vector<juce::int16>& pcm);   // checksum used by the tests
}
