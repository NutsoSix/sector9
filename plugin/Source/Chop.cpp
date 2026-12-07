#include "Chop.h"
#include <algorithm>
#include <cmath>

namespace chop
{
std::vector<int> grid (int length, int count)
{
    std::vector<int> m;
    for (int k = 0; k < juce::jmax (1, count); ++k) m.push_back ((int) ((juce::int64) length * k / juce::jmax (1, count)));
    return m;
}

std::vector<int> transients (const juce::AudioBuffer<float>& audio, double rate, float sensitivity, int maxSlices)
{
    const int n = audio.getNumSamples(), chans = audio.getNumChannels();
    if (n == 0 || chans == 0) return { 0 };
    auto mono = [&] (int i) { float s = 0; for (int c = 0; c < chans; ++c) s += audio.getSample (c, i); return s / (float) chans; };

    const int hop = juce::jmax (1, (int) std::round (rate * 0.005)), win = 2 * hop;
    const int frames = juce::jmax (1, (n - win) / hop + 1);
    std::vector<double> db ((size_t) frames);
    double loudest = -200.0;
    for (int k = 0; k < frames; ++k)
    {
        double e = 0;
        for (int i = k * hop; i < juce::jmin (n, k * hop + win); ++i) { const double s = mono (i); e += s * s; }
        db[(size_t) k] = 10.0 * std::log10 (e / win + 1e-12);
        loudest = std::max (loudest, db[(size_t) k]);
    }

    // Rise over the average of the previous 30 ms; must clear a sensitivity-set threshold and a gate.
    const double threshold = juce::jmap ((double) juce::jlimit (0.0f, 1.0f, sensitivity), 14.0, 3.0);
    const double gate = loudest - juce::jmap ((double) sensitivity, 30.0, 50.0);
    std::vector<double> rise ((size_t) frames, 0.0);
    for (int k = 1; k < frames; ++k)
    {
        double avg = 0; int c = 0;
        for (int j = std::max (0, k - 6); j < k; ++j) { avg += db[(size_t) j]; ++c; }
        rise[(size_t) k] = db[(size_t) k] - avg / c;
    }
    struct Hit { int frame; double strength; };
    std::vector<Hit> hits;
    for (int k = 1; k < frames; ++k)
    {
        if (rise[(size_t) k] < threshold || db[(size_t) k] < gate) continue;
        bool peak = true;
        for (int j = std::max (1, k - 3); j <= std::min (frames - 1, k + 3); ++j)
            if (rise[(size_t) j] > rise[(size_t) k] || (rise[(size_t) j] == rise[(size_t) k] && j < k)) { peak = false; break; }
        if (peak) hits.push_back ({ k, rise[(size_t) k] });
    }
    // Strongest first, keeping 60 ms apart and clear of the start.
    std::sort (hits.begin(), hits.end(), [] (const Hit& a, const Hit& b) { return a.strength > b.strength; });
    const int minGap = (int) (0.06 * rate);
    std::vector<int> marks { 0 };
    for (auto& h : hits)
    {
        if ((int) marks.size() >= maxSlices) break;
        // The frame where the rise peaks holds the attack; find where it actually starts: the first
        // sample above a quarter of the frame's peak, then back to the zero crossing before it.
        const int a = std::max (0, (h.frame - 1) * hop), b = std::min (n, h.frame * hop + win);
        float pk = 0; for (int i = a; i < b; ++i) pk = std::max (pk, std::abs (mono (i)));
        int at = a;
        while (at < b && std::abs (mono (at)) < 0.25f * pk) ++at;
        const int limit = std::max (0, at - (int) (0.002 * rate));
        while (at > limit && mono (at - 1) * mono (at) > 0.0f) --at;
        if (std::all_of (marks.begin(), marks.end(), [&] (int m) { return std::abs (m - at) >= minGap; }))
            marks.push_back (at);
    }
    std::sort (marks.begin(), marks.end());
    return marks;
}
}
