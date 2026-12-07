#include "Machines.h"
#include <cmath>

const std::vector<MachineSpec>& machines()
{
    // Voice counts: S1000 16 and EPS 20 are from the manuals; the others are from spec sheets and reviews.
    static const std::vector<MachineSpec> list {
        { "Clean 32F",          0,  0.0,     Interp::cubic,  0.0,    32, "Reference, no reduction" },
        { "Akai S950",          12, 26000.0, Interp::hold,   8200.0, 8,  "12-bit linear, up to 48 kHz; playback method not documented" },
        { "Roland S-550",       12, 30000.0, Interp::linear, 0.0,    16, "12-bit at 30 / 15 kHz; interpolation not documented" },
        { "Ensoniq EPS",        13, 31250.0, Interp::linear, 0.0,    20, "13-bit; rate = 1 / (n x 1.6 us); interpolation not documented" },
        { "Ensoniq ASR-10",     16, 29762.0, Interp::linear, 0.0,    31, "16-bit at 29.76 / 44.1 kHz; OTTO interpolation method unknown" },
        { "Akai S1000",         16, 44100.0, Interp::cubic,  0.0,    16, "16-bit at 44.1 / 22.05 kHz; point count not in the manual" },
        { "Roland S-760",       16, 44100.0, Interp::linear, 0.0,    24, "16-bit, 16-48 kHz; interpolation partly measured, not modelled" },
    };
    return list;
}

namespace
{
    // RBJ biquad low-pass, run in place.
    void lowPass (float* x, int n, double sr, double fc, double q)
    {
        if (fc <= 0.0 || fc >= sr * 0.49) return;
        const double w = juce::MathConstants<double>::twoPi * fc / sr, c = std::cos (w), al = std::sin (w) / (2.0 * q), a0 = 1.0 + al;
        const double b0 = (1.0 - c) / 2.0 / a0, b1 = (1.0 - c) / a0, b2 = b0, a1 = -2.0 * c / a0, a2 = (1.0 - al) / a0;
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (int i = 0; i < n; ++i)
        {
            const double s = x[i], v = b0 * s + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = s; y2 = y1; y1 = v; x[i] = (float) v;
        }
    }
}

double foldAlternate (double phase, int loopStart, int loopEnd) noexcept
{
    if (phase <= loopEnd) return phase;
    const double len = loopEnd - loopStart, w = std::fmod (phase - loopEnd, 2.0 * len);
    return w <= len ? loopEnd - w : loopStart + (w - len);
}

float interpolate (const float* d, int n, double pos, Interp mode, int loopStart, int loopEnd, Seam seam)
{
    const int i = (int) pos;
    if (i < 0 || i >= n) return 0.0f;
    const float t = (float) (pos - i);
    const bool looped = loopStart >= 0 && loopEnd > loopStart && loopEnd < n;
    const int loopLen = loopEnd - loopStart + 1;
    auto at = [&] (int k)
    {
        if (looped && seam != Seam::forward)
        {
            if (k > loopEnd) k = 2 * loopEnd - k;
            if (seam == Seam::mirrorBoth && k < loopStart) k = 2 * loopStart - k;
        }
        else if (looped && k > loopEnd) k = loopStart + (k - loopEnd - 1) % loopLen;
        return d[juce::jlimit (0, n - 1, k)];
    };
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

float preamp (float x, float g, Clip clip) noexcept
{
    const float u = x * g;
    switch (clip)
    {
        case Clip::hard:  return juce::jlimit (-1.0f, 1.0f, u);
        case Clip::diode: return u > 0.0f ? std::tanh (u * 1.2f) : 0.8f * std::tanh (u * 0.6f);     // asymmetric: even harmonics
        case Clip::tape:  return std::tanh (u * 0.8f) * (1.0f - 0.05f * std::abs (u) / (1.0f + std::abs (u)));
        case Clip::fold:  return std::sin (juce::jlimit (-3.0f, 3.0f, u) * juce::MathConstants<float>::pi / 2.4f);
        default:          return std::tanh (u);
    }
}

Harmonics preampHarmonics (float driveDb, Clip clip)
{
    // 64 cycles of a full-scale sine, 256 points each: harmonic k sits exactly on DFT bin 64 k.
    constexpr int per = 256, cycles = 64, n = per * cycles;
    const float g = juce::Decibels::decibelsToGain (driveDb);
    std::vector<float> y ((size_t) n);
    double mean = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const float x = std::sin (juce::MathConstants<float>::twoPi * (float) (i % per) / (float) per);
        y[(size_t) i] = driveDb > 0.0f ? preamp (x, g, clip) : x;
        mean += y[(size_t) i];
    }
    mean /= n;
    Harmonics h;
    std::array<double, 8> amp {};
    for (int k = 1; k <= 8; ++k)
    {
        double re = 0.0, im = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double ph = juce::MathConstants<double>::twoPi * k * (i % per) / per;
            re += (y[(size_t) i] - mean) * std::cos (ph);
            im += (y[(size_t) i] - mean) * std::sin (ph);
        }
        amp[(size_t) k - 1] = 2.0 * std::sqrt (re * re + im * im) / n;
    }
    double rest = 0.0;
    for (int k = 0; k < 8; ++k)
    {
        h.db[(size_t) k] = (float) juce::Decibels::gainToDecibels (amp[(size_t) k] / juce::jmax (1e-12, amp[0]), -120.0);
        if (k > 0) rest += amp[(size_t) k] * amp[(size_t) k];
    }
    h.thd = (float) (100.0 * std::sqrt (rest) / juce::jmax (1e-12, amp[0]));
    return h;
}

PadSample renderForMachine (const juce::AudioBuffer<float>& source, double sourceRate,
                            int rootNote, int loopStart, int loopEnd,
                            const MachineSpec& m, float driveDb, Clip clip)
{
    const int n = source.getNumSamples(), chans = juce::jlimit (1, 2, source.getNumChannels());
    juce::AudioBuffer<float> x (chans, n);
    const float g = juce::Decibels::decibelsToGain (driveDb);
    for (int c = 0; c < chans; ++c)
    {
        float dcIn = 0.0f, dcOut = 0.0f;                       // DIODE is lopsided: a 5 Hz DC blocker after it
        const float r = 1.0f - juce::MathConstants<float>::twoPi * 5.0f / (float) sourceRate;
        for (int i = 0; i < n; ++i)
        {
            const float s = source.getSample (c, i);
            float y = driveDb > 0.0f ? preamp (s, g, clip) : s;
            if (driveDb > 0.0f && clip == Clip::diode) { const float o = y - dcIn + r * dcOut; dcIn = y; dcOut = o; y = o; }
            x.setSample (c, i, y);
        }
    }

    PadSample out;
    out.rootNote = rootNote;
    const double mr = m.rate > 0.0 ? m.rate : sourceRate;
    double ratio = 1.0;
    if (mr < sourceRate * 0.999 || mr > sourceRate * 1.001)
    {
        ratio = sourceRate / mr;
        const int outN = juce::jmax (1, (int) ((n - 1) / ratio));
        out.data.setSize (chans, outN);
        for (int c = 0; c < chans; ++c)
        {
            auto* p = x.getWritePointer (c);
            if (mr < sourceRate) { lowPass (p, n, sourceRate, mr * 0.45, 0.54); lowPass (p, n, sourceRate, mr * 0.45, 1.31); }
            for (int k = 0; k < outN; ++k) out.data.setSample (c, k, interpolate (p, n, k * ratio, Interp::linear));
        }
    }
    else
        out.data = std::move (x);
    out.rate = mr;

    if (m.bits > 0)
    {
        const float q = (float) (1 << (m.bits - 1));
        for (int c = 0; c < chans; ++c)
        {
            auto* p = out.data.getWritePointer (c);
            for (int i = 0; i < out.length(); ++i) p[i] = juce::jlimit (-q, q - 1.0f, std::round (p[i] * q)) / q;
        }
    }
    if (loopStart >= 0 && loopEnd > loopStart && out.length() > 2)
    {
        out.loopStart = juce::jlimit (0, out.length() - 2, (int) std::round (loopStart / ratio));
        out.loopEnd   = juce::jlimit (out.loopStart + 1, out.length() - 1, (int) std::round (loopEnd / ratio));
    }
    return out;
}
