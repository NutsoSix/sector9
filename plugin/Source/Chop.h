#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>

// Slicing a sample into pads. Slices are markers on the source: the file or disk image is never changed.
namespace chop
{
// Attack points, as sample positions starting with 0. sensitivity 0..1 (higher finds softer hits).
// Energy-rise onset detection on 5 ms frames, peaks at least 60 ms apart, at most maxSlices kept
// (the strongest), each moved back to the zero crossing just before its attack.
std::vector<int> transients (const juce::AudioBuffer<float>& audio, double rate, float sensitivity, int maxSlices = 16);

// Equal slices: 0, n/count, 2n/count, ...
std::vector<int> grid (int length, int count);

// Slice k runs from marks[k] to marks[k+1] (or the end).
inline int sliceEnd (const std::vector<int>& marks, size_t k, int length)
{
    return k + 1 < marks.size() ? marks[k + 1] : length;
}
}
