#include "Machines.h"
#include <cmath>

const std::vector<MachineSpec>& machines()
{
    static const std::vector<MachineSpec> list {
        { "Clean 32F",          0,  0.0,     Interp::cubic,  0.0,    "Reference, no reduction" },
        { "Akai S950",          12, 26000.0, Interp::hold,   8200.0, "12-bit linear, up to 48 kHz; playback method not documented" },
        { "Roland S-550",       12, 30000.0, Interp::linear, 0.0,    "12-bit at 30 / 15 kHz; interpolation not documented" },
        { "Ensoniq EPS",        13, 31250.0, Interp::linear, 0.0,    "13-bit; rate = 1 / (n x 1.6 us); interpolation not documented" },
        { "Ensoniq ASR-10",     16, 29762.0, Interp::linear, 0.0,    "16-bit at 29.76 / 44.1 kHz; OTTO interpolation method unknown" },
        { "Akai S1000",         16, 44100.0, Interp::cubic,  0.0,    "16-bit at 44.1 / 22.05 kHz; point count not in the manual" },
        { "Roland S-760",       16, 44100.0, Interp::linear, 0.0,    "16-bit, 16-48 kHz; interpolation partly measured, not modelled" },
    };
    return list;
}

namespace
{
    // RBJ biquad low-pass, run in place.
    void lowPass (std::vector<float>& x, double sr, double fc, double q)
    {
        if (fc <= 0.0 || fc >= sr * 0.49) return;
        const double w = juce::MathConstants<double>::twoPi * fc / sr, c = std::cos (w), al = std::sin (w) / (2.0 * q), a0 = 1.0 + al;
        const double b0 = (1.0 - c) / 2.0 / a0, b1 = (1.0 - c) / a0, b2 = b0, a1 = -2.0 * c / a0, a2 = (1.0 - al) / a0;
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (auto& s : x)
        {
            const double v = b0 * s + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = s; y2 = y1; y1 = v; s = (float) v;
        }
    }
}

float interpolate (const std::vector<float>& d, double pos, Interp mode)
{
    const auto n = (int) d.size();
    const int i = (int) pos;
    if (i < 0 || i >= n) return 0.0f;
    const float t = (float) (pos - i);
    auto at = [&] (int k) { return d[(size_t) juce::jlimit (0, n - 1, k)]; };
    switch (mode)
    {
        case Interp::hold:   return at (i);
        case Interp::linear: return at (i) + (at (i + 1) - at (i)) * t;
        case Interp::cubic:
        default:
        {
            const float x0 = at (i - 1), x1 = at (i), x2 = at (i + 1), x3 = at (i + 2);
            const float c1 = 0.5f * (x2 - x0), c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3, c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
            return ((c3 * t + c2) * t + c1) * t + x1;
        }
    }
}

PadSample renderForMachine (const juce::AudioBuffer<float>& source, double sourceRate,
                            int rootNote, int loopStart, int loopEnd,
                            const MachineSpec& m, float driveDb)
{
    const int n = source.getNumSamples();
    std::vector<float> x ((size_t) n);
    const float g = juce::Decibels::decibelsToGain (driveDb);
    for (int i = 0; i < n; ++i)
    {
        float s = 0.0f;
        for (int c = 0; c < source.getNumChannels(); ++c) s += source.getSample (c, i);
        s /= (float) juce::jmax (1, source.getNumChannels());
        x[(size_t) i] = driveDb > 0.0f ? std::tanh (s * g) : s;
    }

    PadSample out;
    out.rootNote = rootNote;
    const double mr = m.rate > 0.0 ? m.rate : sourceRate;
    double ratio = 1.0;
    if (mr < sourceRate * 0.999 || mr > sourceRate * 1.001)
    {
        if (mr < sourceRate) { lowPass (x, sourceRate, mr * 0.45, 0.54); lowPass (x, sourceRate, mr * 0.45, 1.31); }
        ratio = sourceRate / mr;
        const int outN = juce::jmax (1, (int) ((n - 1) / ratio));
        out.data.resize ((size_t) outN);
        for (int k = 0; k < outN; ++k) out.data[(size_t) k] = interpolate (x, k * ratio, Interp::linear);
    }
    else
        out.data = std::move (x);
    out.rate = mr;

    if (m.bits > 0)
    {
        const float q = (float) (1 << (m.bits - 1));
        for (auto& s : out.data) s = juce::jlimit (-q, q - 1.0f, std::round (s * q)) / q;
    }
    if (loopStart >= 0 && loopEnd > loopStart)
    {
        out.loopStart = juce::jlimit (0, (int) out.data.size() - 1, (int) std::round (loopStart / ratio));
        out.loopEnd   = juce::jlimit (out.loopStart + 1, (int) out.data.size() - 1, (int) std::round (loopEnd / ratio));
    }
    return out;
}
