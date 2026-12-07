#include "Stretch.h"
#include "Chop.h"
#include <cmath>
#include <vector>

namespace stretch
{
static juce::AudioBuffer<float> wsola (const juce::AudioBuffer<float>& in, double rate, double ratio)
{
    const int n = in.getNumSamples(), chans = in.getNumChannels();
    const int outLen = (int) std::llround (n * ratio);
    const int win = juce::jmax (64, 2 * (int) std::lround (0.02 * rate)), hop = win / 2, tol = win / 4;
    juce::AudioBuffer<float> out (chans, juce::jmax (1, outLen));
    out.clear();
    if (n < win || outLen < win)                       // too short to frame: plain resampling
        return repitch (in, ratio);

    std::vector<float> w ((size_t) win), mono ((size_t) n), norm ((size_t) outLen, 0.0f);
    for (int i = 0; i < win; ++i) w[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) win);   // periodic: sums to 1
    for (int c = 0; c < chans; ++c)
        for (int i = 0; i < n; ++i) mono[(size_t) i] += in.getSample (c, i);

    auto add = [&] (int from, int at)
    {
        for (int c = 0; c < chans; ++c)
        {
            const float* s = in.getReadPointer (c);
            float* d = out.getWritePointer (c);
            for (int i = 0; i < win && at + i < outLen; ++i) d[at + i] += s[from + i] * w[(size_t) i];
        }
        for (int i = 0; i < win && at + i < outLen; ++i) norm[(size_t) (at + i)] += w[(size_t) i];
    };
    add (0, 0);
    int prev = 0;
    for (int at = hop; at < outLen; at += hop)
    {
        const int nominal = juce::jlimit (0, n - win, (int) std::lround (at / ratio));
        const int natural = prev + hop;                // where the previous frame's audio carries on
        int best = nominal;
        if (natural + win <= n)
        {
            double bestScore = -1e300;
            for (int d = -tol; d <= tol; ++d)
            {
                const int cand = nominal + d;
                if (cand < 0 || cand + win > n) continue;
                double score = 0.0;
                for (int i = 0; i < win; i += 2) score += (double) mono[(size_t) (natural + i)] * mono[(size_t) (cand + i)];
                if (score > bestScore) { bestScore = score; best = cand; }
            }
        }
        add (best, at);
        prev = best;
    }
    for (int c = 0; c < chans; ++c)
    {
        float* d = out.getWritePointer (c);
        for (int i = 0; i < outLen; ++i) if (norm[(size_t) i] > 1e-3f) d[i] /= norm[(size_t) i];
    }
    return out;
}

juce::AudioBuffer<float> timeStretch (const juce::AudioBuffer<float>& in, double rate, double ratio, bool splitTransients)
{
    ratio = juce::jlimit (minRatio, maxRatio, ratio);
    if (! splitTransients) return wsola (in, rate, ratio);
    // Each stretch of audio between two hits is stretched on its own and starts exactly at its hit's new
    // time. Its first frame is kept whole (the overlap-add normalisation undoes the window's fade-in), so
    // attacks stay sharp and nothing leaks ahead of them.
    auto marks = chop::transients (in, rate, 0.5f, 256);
    if (marks.empty() || marks.front() != 0) marks.insert (marks.begin(), 0);
    const int n = in.getNumSamples(), chans = in.getNumChannels();
    juce::AudioBuffer<float> out (chans, juce::jmax (1, (int) std::llround (n * ratio)));
    out.clear();
    for (size_t k = 0; k < marks.size(); ++k)
    {
        const int from = marks[k], to = chop::sliceEnd (marks, k, n);
        if (to <= from) continue;
        const int at = (int) std::llround (from * ratio), len = (int) std::llround (to * ratio) - at;
        juce::AudioBuffer<float> seg (chans, to - from);
        for (int c = 0; c < chans; ++c) seg.copyFrom (c, 0, in, c, from, to - from);
        const auto st = wsola (seg, rate, (double) len / (to - from));
        for (int c = 0; c < chans; ++c)
            out.copyFrom (c, at, st, c, 0, juce::jmin (st.getNumSamples(), out.getNumSamples() - at, len));
    }
    return out;
}

juce::AudioBuffer<float> repitch (const juce::AudioBuffer<float>& in, double ratio)
{
    ratio = juce::jlimit (minRatio * 0.9, maxRatio * 1.1, ratio);
    const int n = in.getNumSamples(), chans = in.getNumChannels();
    const int outLen = juce::jmax (1, (int) std::llround (n * ratio));
    juce::AudioBuffer<float> out (chans, outLen);
    for (int c = 0; c < chans; ++c)
    {
        const float* s = in.getReadPointer (c);
        float* d = out.getWritePointer (c);
        auto at = [&] (int i) { return s[juce::jlimit (0, n - 1, i)]; };
        for (int i = 0; i < outLen; ++i)
        {
            const double pos = i / ratio;
            const int k = (int) std::floor (pos);
            const float f = (float) (pos - k);
            const float y0 = at (k - 1), y1 = at (k), y2 = at (k + 1), y3 = at (k + 2);       // Catmull-Rom
            d[i] = y1 + 0.5f * f * (y2 - y0 + f * (2.0f * y0 - 5.0f * y1 + 4.0f * y2 - y3 + f * (3.0f * (y1 - y2) + y3 - y0)));
        }
    }
    return out;
}
}
