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
    const char* status;  // what is confirmed
};

const std::vector<MachineSpec>& machines();

struct PadSample
{
    std::vector<float> data;   // mono, at `rate`, already quantised to the machine's bits
    double rate = 44100.0;
    int rootNote = 60;
    int loopStart = -1, loopEnd = -1;   // inclusive end; -1 = one-shot
};

// Input drive (tanh) -> anti-alias low-pass -> resample to machine rate -> quantise, no dither.
PadSample renderForMachine (const juce::AudioBuffer<float>& source, double sourceRate,
                            int rootNote, int loopStart, int loopEnd,
                            const MachineSpec& m, float driveDb);

float interpolate (const std::vector<float>& d, double pos, Interp mode);
