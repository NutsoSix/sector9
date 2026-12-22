// SECTOR-9 0.4.0 - REFERENCE SYSTEM on Out 1 (REF SYS page). The same house model as
// Aether NAM 0.15.0's Cab stage, SECTOR 3060 / MPC 3060's REF SYS and the StemDrive
// Reference System insert, kept in namespace s9 so SECTOR-9's source stays independent.
//
// Instead of a guitar cabinet, the signal plays on a reference hi-fi system in
// a listening room, the "two million dollar" kind: tall full-range towers near
// the front wall, high-power monoblocks behind a very linear preamp, low-loss
// cabling. A house model (no measured data of any one product):
//
//   Chain (amps + preamp)  ultra-linear, no compression: unity, no added
//                          distortion. Dynamics are left alone on purpose.
//   Towers                 deep extension (4th-order high-pass at 18 Hz),
//                          boundary bass from the front wall (WALL: low shelf
//                          at 90 Hz, 0 .. +5 dB), a touch of lower-mid weight
//                          (+0.6 dB at 180 Hz), a relaxed presence region so a
//                          loud midrange never shouts (-1 dB at 2.8 kHz), and
//                          ribbon-tweeter air (+1.5 dB shelf from 11 kHz).
//   Stage                  STAGE: the center stays locked (Mid untouched, the
//                          Side's lows below 120 Hz kept narrow) and the Side
//                          from 0.85x to 1.35x, so the speakers "disappear".
//   Room                   ROOM: early reflections from the side and back
//                          walls (8 taps, 7 .. 27 ms, crossed between the
//                          channels, each darker than the last), for depth.
//
// Zero latency (IIR filters and delayed taps added to the direct sound).
// Threads: prepare/reset off the audio thread; process() on it, no allocation.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace s9
{
class ReferenceSystem
{
public:
    struct Params
    {
        float room  = 0.30f;   // 0..1 early reflections
        float stage = 0.50f;   // 0..1 stereo stage (0.5 = Side x1.1)
        float wall  = 0.50f;   // 0..1 boundary bass, 0 .. +5 dB
    };

    void prepare (double sampleRate)
    {
        sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        for (auto& c : ring) c.assign ((size_t) kRing, 0.0f);
        for (int i = 0; i < kTaps; ++i)
        {
            tapL[(size_t) i] = juce_round (kTapMsL[i] * 0.001 * sr);
            tapR[(size_t) i] = juce_round (kTapMsR[i] * 0.001 * sr);
        }
        const double ny = 0.45 * sr;
        for (auto& c : ch)
        {
            c.hp1.highPass (sr, 18.0, 0.5412);   // 4th-order Butterworth = Q 0.5412 + 1.3066
            c.hp2.highPass (sr, 18.0, 1.3066);
            c.body.peak (sr, 180.0, 0.8, 0.6);
            c.pres.peak (sr, 2800.0, 0.9, -1.0);
            c.air.highShelf (sr, 11000.0, 0.7071, 1.5);
            c.top.lowPass (sr, std::min (30000.0, ny), 0.7071);
        }
        sideLow.lowPass (sr, 120.0, 0.7071);
        lastWall = -1.0f;
        reset();
    }

    void reset()
    {
        for (auto& c : ch) { c.hp1.reset(); c.hp2.reset(); c.wall.reset(); c.body.reset(); c.pres.reset(); c.air.reset(); c.top.reset(); }
        sideLow.reset();
        for (auto& c : ring) std::fill (c.begin(), c.end(), 0.0f);
        for (auto& d : dark) d.fill (0.0f);
        w = 0;
        roomS = -1.0f; stageS = -1.0f;
    }

    // l / r: the cab stage's working buffers, processed in place.
    void process (float* l, float* r, int n, const Params& p) noexcept
    {
        const float wallT = std::clamp (p.wall, 0.0f, 1.0f);
        if (std::abs (wallT - lastWall) > 1.0e-4f)
        {
            for (auto& c : ch) c.wall.lowShelf (sr, 90.0, 0.7071, 5.0 * wallT);
            lastWall = wallT;
        }
        const float roomT = std::clamp (p.room, 0.0f, 1.0f);
        const float stageT = std::clamp (p.stage, 0.0f, 1.0f);
        if (roomS < 0.0f) { roomS = roomT; stageS = stageT; }
        const float k = 1.0f - std::exp (-1.0f / (0.03f * (float) sr));   // 30 ms glide
        const float darkCoef = (float) std::exp (-2.0 * 3.14159265358979 * 6000.0 / sr);

        for (int i = 0; i < n; ++i)
        {
            roomS += k * (roomT - roomS);
            stageS += k * (stageT - stageS);

            // towers (per channel)
            float x[2] = { l[i], r[i] };
            for (int c = 0; c < 2; ++c)
            {
                auto& s = ch[(size_t) c];
                float v = s.hp2.tick (s.hp1.tick (x[c]));
                v = s.wall.tick (v);
                v = s.body.tick (v);
                v = s.pres.tick (v);
                v = s.air.tick (v);
                x[c] = s.top.tick (v);
            }

            // stage: Mid locked, Side widened above 120 Hz
            const float mid = 0.5f * (x[0] + x[1]);
            const float side = 0.5f * (x[0] - x[1]);
            const float sideLo = sideLow.tick (side);
            const float width = 0.85f + 0.5f * stageS;
            const float sideOut = sideLo + width * (side - sideLo);
            float outL = mid + sideOut, outR = mid - sideOut;

            // room: the direct sound into the rings, crossed reflections out
            ring[0][(size_t) w] = outL;
            ring[1][(size_t) w] = outR;
            if (roomS > 1.0e-4f)
            {
                float accL = 0.0f, accR = 0.0f;
                for (int t = 0; t < kTaps; ++t)
                {
                    const int srcL = (t & 1) ? 1 : 0;   // odd taps come from the other speaker
                    const float a = ring[(size_t) srcL][(size_t) ((w - tapL[(size_t) t]) & (kRing - 1))];
                    const float b = ring[(size_t) (1 - srcL)][(size_t) ((w - tapR[(size_t) t]) & (kRing - 1))];
                    // each later reflection a little darker (one-pole low-pass per tap)
                    dark[0][(size_t) t] = a + darkCoef * (dark[0][(size_t) t] - a);
                    dark[1][(size_t) t] = b + darkCoef * (dark[1][(size_t) t] - b);
                    accL += kTapGain[t] * dark[0][(size_t) t];
                    accR += kTapGain[t] * dark[1][(size_t) t];
                }
                outL += roomS * accL;
                outR += roomS * accR;
            }
            w = (w + 1) & (kRing - 1);
            l[i] = outL;
            r[i] = outR;
        }
    }

private:
    static constexpr int kTaps = 8;
    static constexpr int kRing = 1 << 14;   // 27 ms at 384 kHz fits
    static constexpr double kTapMsL[kTaps] = { 7.3, 9.1, 11.9, 14.6, 17.3, 20.2, 23.1, 26.7 };
    static constexpr double kTapMsR[kTaps] = { 8.2, 10.3, 13.1, 15.8, 19.4, 21.7, 24.9, 27.4 };
    static constexpr float kTapGain[kTaps] = { 0.32f, 0.26f, 0.21f, 0.17f, 0.14f, 0.11f, 0.09f, 0.07f };

    static int juce_round (double v) noexcept { return (int) std::lround (v); }

    // RBJ biquad, transposed direct form II
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        double z1 = 0, z2 = 0;
        void reset() noexcept { z1 = z2 = 0; }
        float tick (float x) noexcept
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return (float) y;
        }
        void set (double B0, double B1, double B2, double A0, double A1, double A2) noexcept
        { b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0; }
        static double w0 (double sr, double f) { return 2.0 * 3.14159265358979 * std::min (f, 0.49 * sr) / sr; }
        void highPass (double sr, double f, double q)
        {
            const double wr = w0 (sr, f), c = std::cos (wr), al = std::sin (wr) / (2 * q);
            set ((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
        }
        void lowPass (double sr, double f, double q)
        {
            const double wr = w0 (sr, f), c = std::cos (wr), al = std::sin (wr) / (2 * q);
            set ((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
        }
        void peak (double sr, double f, double q, double db)
        {
            const double A = std::pow (10.0, db / 40.0), wr = w0 (sr, f), c = std::cos (wr), al = std::sin (wr) / (2 * q);
            set (1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
        }
        void lowShelf (double sr, double f, double q, double db)
        {
            const double A = std::pow (10.0, db / 40.0), wr = w0 (sr, f), c = std::cos (wr), s = std::sin (wr);
            const double al = s / (2 * q), sa = 2 * std::sqrt (A) * al;
            set (A * ((A + 1) - (A - 1) * c + sa), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - sa),
                 (A + 1) + (A - 1) * c + sa, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - sa);
        }
        void highShelf (double sr, double f, double q, double db)
        {
            const double A = std::pow (10.0, db / 40.0), wr = w0 (sr, f), c = std::cos (wr), s = std::sin (wr);
            const double al = s / (2 * q), sa = 2 * std::sqrt (A) * al;
            set (A * ((A + 1) + (A - 1) * c + sa), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - sa),
                 (A + 1) - (A - 1) * c + sa, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sa);
        }
    };

    struct Chan { Biquad hp1, hp2, wall, body, pres, air, top; };
    std::array<Chan, 2> ch;
    Biquad sideLow;
    std::array<std::vector<float>, 2> ring;
    std::array<std::array<float, kTaps>, 2> dark {};
    std::array<int, kTaps> tapL {}, tapR {};
    int w = 0;
    double sr = 48000.0;
    float lastWall = -1.0f, roomS = -1.0f, stageS = -1.0f;
};
} // namespace s9
