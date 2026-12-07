#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

// Changing a sample's length (design/Stretch.dc.html), offline: the result is printed to a pad.
namespace stretch
{
// ratio = output length / input length.
// timeStretch keeps the pitch: WSOLA (waveform-similarity overlap-add). Hann frames of about 40 ms are
// laid every half frame on the output; each is read from the input near where the ratio puts it, moved
// by up to a quarter frame to where it best continues the frame before (cross-correlation on the mono
// sum, so both channels move together). Alone, a frame reaching over a hit plays it early (pre-echo,
// about half a frame at 2x). splitTransients (the page's SPLIT TRANSIENT / TONAL, on by default) cuts
// the sample at its hits (the CHOP page's detector) and stretches each piece on its own, so every hit
// starts at its stretched time with its attack intact; pieces shorter than a frame are resampled.
juce::AudioBuffer<float> timeStretch (const juce::AudioBuffer<float>& in, double rate, double ratio, bool splitTransients = true);

// repitch changes speed and pitch together, as playing the sample slower or faster (tape, or an old
// sampler's own repitching): cubic resampling, pitch moves by -12 log2(ratio) semitones.
juce::AudioBuffer<float> repitch (const juce::AudioBuffer<float>& in, double ratio);

// The hardware's own limits, for the page (manuals): S1000 OS 2.0 25-2000 %, S950 1-999 %, S-760 25-400 %.
constexpr double minRatio = 0.25, maxRatio = 4.0;
}
