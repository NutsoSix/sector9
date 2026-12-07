#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>

// Machine models: the same behavioural chain as the browser sound demo.
// A sample is stored the way the hardware stored it (machine rate, machine bits),
// then pitched at playback with the machine's interpolation and output filter.
// Figures and their sources: README.md and the spec's research findings table.

enum class Interp { hold, linear, cubic };

struct MachineSpec
{
    const char* name;
    int bits;            // 0 = no reduction (32-bit float)
    double rate;         // Hz; 0 = keep the file's own rate
    Interp interp;
    double outCutoffHz;  // 0 = output filter open
    int voices;          // polyphony limit
    const char* status;  // what is confirmed
};

const std::vector<MachineSpec>& machines();

struct PadSample
{
    juce::AudioBuffer<float> data;      // 1 or 2 channels, at `rate`, quantised to the machine's bits
    double rate = 44100.0;
    int rootNote = 60;
    int loopStart = -1, loopEnd = -1;   // inclusive end; -1 = one-shot
    int loopType = 0;                   // 0 forward, 1 alternate (ping-pong), 2 loop until release, then play out,
                                        // 3 timed: loop for dwellMs after first reaching the loop, then play out
    int dwellMs = 0;

    bool looped() const noexcept { return loopStart >= 0 && loopEnd > loopStart; }
    int length() const noexcept { return data.getNumSamples(); }
};

// The input preamp: drive gain into a clip shape (design/Preamp.dc.html). The shapes are voiced by ear,
// not measured from any hardware input. 0 dB drive bypasses the preamp whatever the shape.
enum class Clip { soft, hard, diode, tape, fold };
inline const char* const clipNames[] = { "SOFT", "HARD", "DIODE", "TAPE", "FOLD" };
float preamp (float x, float gain, Clip clip) noexcept;
// A full-scale sine through the preamp: levels of harmonics 1-8 in dB against the fundamental
// ([0] is 0 dB) and THD in percent, measured by DFT.
struct Harmonics { std::array<float, 8> db {}; float thd = 0.0f; };
Harmonics preampHarmonics (float driveDb, Clip clip);

// Input drive (preamp) -> anti-alias low-pass -> resample to machine rate -> quantise, no dither.
PadSample renderForMachine (const juce::AudioBuffer<float>& source, double sourceRate,
                            int rootNote, int loopStart, int loopEnd,
                            const MachineSpec& m, float driveDb, Clip clip = Clip::soft);

// Read one channel at a fractional position. Inside a loop, points past the loop end wrap to
// the loop start, so the interpolator never reads across the seam into audio that isn't played.
// Alternate loops mirror instead: reads past the end come back down (mirrorEnd), and once the voice
// has turned at the end, reads before the start mirror up too (mirrorBoth).
enum class Seam { forward, mirrorEnd, mirrorBoth };
float interpolate (const float* d, int n, double pos, Interp mode, int loopStart = -1, int loopEnd = -1, Seam seam = Seam::forward);

// Where an alternate-loop voice reads, from its unfolded phase (which only ever increases).
double foldAlternate (double phase, int loopStart, int loopEnd) noexcept;
