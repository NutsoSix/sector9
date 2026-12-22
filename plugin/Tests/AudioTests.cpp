// Engine tests: pitch, loops, release, outputs, voices, envelope, filter, allocation, CPU, tails.
#include "TestHelpers.h"

void testAudio (int argc, char** argv)
{
    juce::ignoreUnused (argc, argv);
    // 1. Pitch: a 22.05 kHz pad plays at its recorded pitch at 48 kHz; Keys mode follows the keyboard.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        p.setPad (0, sine (1000.0, 22050.0, 1.0));
        auto r = render (p, 48000.0, 24000, { { 0, on (36) } });
        const double f = frequency (r, 1000, 20000, 48000.0);
        check (std::abs (f - 1000.0) < 2.0, "pad plays a 22.05 kHz sample at its own pitch at 48 kHz: " + juce::String (f, 1) + " Hz");

        setParam (p, "mode", 1.0f);
        r = render (p, 48000.0, 24000, { { 0, on (72) } });
        const double f12 = frequency (r, 1000, 20000, 48000.0);
        check (std::abs (f12 - 2000.0) < 4.0, "Keys mode, root + 12 -> octave up: " + juce::String (f12, 1) + " Hz");
        r = render (p, 48000.0, 24000, { { 0, on (67) } });
        const double f7 = frequency (r, 1000, 20000, 48000.0);
        check (std::abs (f7 - 1498.3) < 3.0, "Keys mode, root + 7 -> fifth: " + juce::String (f7, 1) + " Hz");

        setParam (p, "mode", 0.0f);
        setParam (p, "machine", (float) machineIndex ("Akai S1000"));
        r = render (p, 48000.0, 24000, { { 0, on (36) } });
        const double fs = frequency (r, 1000, 20000, 48000.0);
        check (std::abs (fs - 1000.0) < 2.0, "pitch survives resampling to the S1000's 44.1 kHz: " + juce::String (fs, 1) + " Hz");
    }

    // 2. Loop seam: the audio after the loop end is silence, so reading across the seam would click.
    for (auto* name : { "Clean 32F", "Akai S1000", "Akai S950", "Roland S-760" })
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex (name));
        p.setPad (0, sine (441.0, 44100.0, 0.5, 2025, 3024, 60, true));       // 10 whole cycles, seam at the peak
        auto r = render (p, 44100.0, 44100, { { 0, on (36) } });
        // Compare against the same machine before the loop is reached (the S950's hold playback is a
        // staircase everywhere, which is its sound, not a seam click).
        const float before = maxStep (r, 100, 1900), worst = maxStep (r, 100, 44100);
        check (worst < before * 1.15f && peak (r, 0, 0, 40000, 44100) > 0.2f,
               juce::String ("loop holds and its seam doesn't click (") + name + "): worst step " + juce::String (worst, 4)
                 + " vs " + juce::String (before, 4) + " before the loop");
    }

    // 3. Release time is in seconds, whatever the host rate.
    {
        double t[2] {};
        int k = 0;
        for (double rate : { 44100.0, 96000.0 })
        {
            Sector9Processor p;
            setParam (p, "machine", (float) machineIndex ("Clean 32F"));
            setParam (p, "release", 0.5f);
            p.setPad (0, sine (441.0, 44100.0, 0.5, 2000, 2999));
            const int offAt = (int) (0.2 * rate);
            auto r = render (p, rate, (int) (1.2 * rate), { { 0, on (36) }, { offAt, off (36) } });
            int quiet = offAt;
            for (int i = offAt; i < r.buses[0].getNumSamples(); ++i) if (std::abs (r.sample (0, 0, i)) > 0.0005f) quiet = i;
            t[k++] = (quiet - offAt) / rate;
        }
        check (std::abs (t[0] - t[1]) < 0.01 && t[0] > 0.3 && t[0] < 0.5,
               "release lasts the same time at 44.1 and 96 kHz: " + juce::String (t[0], 3) + " s / " + juce::String (t[1], 3) + " s");
    }

    // 4. One-shot pads ignore note-off; looped pads release.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        p.setPad (0, sine (441.0, 44100.0, 0.5));
        auto r = render (p, 44100.0, 30000, { { 0, on (36) }, { 100, off (36) } });
        check (peak (r, 0, 0, 15000, 20000) > 0.2f && peak (r, 0, 0, 23000, 30000) == 0.0f, "one-shot plays to its end after note-off");
    }

    // 5. Each pad goes to its own output when that output is enabled, else to Out 1.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        auto layout = p.getBusesLayout();
        layout.outputBuses.getReference (1) = juce::AudioChannelSet::stereo();
        check (p.setBusesLayout (layout), "host can enable Out 2");
        p.setPad (0, sine (441.0, 44100.0, 0.5));
        p.setPad (1, sine (441.0, 44100.0, 0.5));
        p.setPad (2, sine (441.0, 44100.0, 0.5));
        auto r = render (p, 44100.0, 8000, { { 0, on (37) } });
        check (peak (r, 1, 0, 0, 8000) > 0.2f && peak (r, 0, 0, 0, 8000) == 0.0f, "pad 2 plays on Out 2 only");
        r = render (p, 44100.0, 8000, { { 0, on (38) } });
        check (peak (r, 0, 0, 0, 8000) > 0.2f && peak (r, 1, 0, 0, 8000) == 0.0f, "pad 3 (Out 3 disabled) falls back to Out 1");
    }

    // 6. Switching machine mid-note fades the old voice instead of cutting it; old audio is then freed.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Akai S1000"));
        p.setPad (0, sine (441.0, 44100.0, 0.5, 2000, 2999));
        size_t retiredAfterSwitch = 0;
        auto r = render (p, 44100.0, 22050, { { 0, on (36) } }, 256, [&] (int start)
        {
            if (start == 256 * 40) { setParam (p, "machine", (float) machineIndex ("Akai S950")); retiredAfterSwitch = p.retiredCount(); }
        });
        const float smooth = (float) (0.5 * 0.501 * pi2 * 441.0 / 44100.0);
        const float worst = maxStep (r, 100, 22050);
        check (worst < smooth * 1.3f, "machine switch mid-note: no click (worst step " + juce::String (worst, 4) + ")");
        check (retiredAfterSwitch == 1 && p.retiredCount() == 0, "replaced sample kept while fading, freed afterwards");
    }

    // 7. Voice limit follows the machine (S950: 8).
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Akai S950"));
        setParam (p, "mode", 1.0f);
        p.setPad (0, sine (441.0, 44100.0, 0.5, 2000, 2999));
        std::vector<std::pair<int, juce::MidiMessage>> ev;
        for (int k = 0; k < 12; ++k) ev.push_back ({ 10 * k, on (48 + k) });
        render (p, 44100.0, 4410, ev);
        check (p.activeVoices() == 8, "S950 keeps 8 of 12 held notes: " + juce::String (p.activeVoices()));
    }

    // 8. Stereo pads stay stereo.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        p.setPad (0, sine (441.0, 44100.0, 0.5, -1, -1, 60, false, 2));     // right channel silent
        auto r = render (p, 44100.0, 8000, { { 0, on (36) } });
        check (peak (r, 0, 0, 0, 8000) > 0.2f && peak (r, 0, 1, 0, 8000) == 0.0f, "stereo pad: left plays, silent right stays silent");
    }

    // 10. Alternate (ping-pong) loop: a ramp plays up to the loop end, back down to the start, up again.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        Sector9Processor::Source s;
        const int n = 4000, ls = 1000, le = 1999;
        const float slope = 0.1f / n;
        s.audio.setSize (1, n);
        for (int i = 0; i < n; ++i) s.audio.setSample (0, i, slope * (float) i);
        s.rate = 44100.0; s.loopStart = ls; s.loopEnd = le; s.loopType = 1; s.name = "ramp";
        p.setPad (0, std::move (s));
        auto r = render (p, 44100.0, 9000, { { 0, on (36) } });
        const double g = r.sample (0, 0, 500) / (slope * 500.0);
        double worst = 0.0;
        for (int i = 10; i < 9000; ++i)
            worst = std::max (worst, std::abs (r.sample (0, 0, i) / g - slope * foldAlternate (i, ls, le)) / slope);
        const bool turns = r.sample (0, 0, 2500) < r.sample (0, 0, 1990) && r.sample (0, 0, 3500) > r.sample (0, 0, 3100);
        check (turns && worst < 1.5, "alternate loop plays forward, back, forward (largest error " + juce::String (worst, 2) + " sample steps)");
    }

    // 10b. Same loop played a semitone up (Keys mode): the voice reads between samples, also at the turns.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        Sector9Processor::Source s;
        const int n = 4000, ls = 1000, le = 1999;
        const float slope = 0.1f / n;
        s.audio.setSize (1, n);
        for (int i = 0; i < n; ++i) s.audio.setSample (0, i, slope * (float) i);
        s.rate = 44100.0; s.root = 60; s.loopStart = ls; s.loopEnd = le; s.loopType = 1; s.name = "ramp";
        p.setPad (0, std::move (s));
        auto r = render (p, 44100.0, 9000, { { 0, on (61) } });
        const double ratio = std::pow (2.0, 1.0 / 12.0), g = r.sample (0, 0, 500) / (slope * 500.0 * ratio);
        double worst = 0.0;
        for (int i = 10; i < 8000; ++i)
            worst = std::max (worst, std::abs (r.sample (0, 0, i) / g - slope * foldAlternate (i * ratio, ls, le)) / slope);
        check (worst < 1.5, "alternate loop a semitone up stays on the folded ramp (largest error " + juce::String (worst, 2) + " sample steps)");
    }

    // 11. Loop until release: holds the loop while the key is down, then plays on past the loop end.
    for (int type : { 0, 2 })
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "release", 4.0f);
        auto s = sine (441.0, 44100.0, 0.5, 2025, 3024, 60, true);        // silence after the loop
        s.loopType = type;
        p.setPad (0, std::move (s));
        auto r = render (p, 44100.0, 20000, { { 0, on (36) }, { 10000, off (36) } });
        const float held = peak (r, 0, 0, 8000, 10000), after = peak (r, 0, 0, 12000, 20000);
        check (type == 2 ? (held > 0.1f && after < 1.0e-4f) : (held > 0.1f && after > 0.1f),
               type == 2 ? "loop-until-release plays out past the loop end at note-off" : "forward loop keeps looping through the release");
    }

    // 12. Per-pad tune, level and pan.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        p.setPad (0, sine (441.0, 44100.0, 1.0));
        auto r = render (p, 44100.0, 20000, { { 0, on (36) } });
        const float ref = peak (r, 0, 0, 1000, 20000);
        setParam (p, Sector9Processor::padParam (0, "tune").toRawUTF8(), 12.0f);
        r = render (p, 44100.0, 20000, { { 0, on (36) } });
        const double f = frequency (r, 1000, 20000, 44100.0);
        check (std::abs (f - 882.0) < 2.0, "pad tune +12 st plays an octave up: " + juce::String (f, 1) + " Hz");
        setParam (p, Sector9Processor::padParam (0, "tune").toRawUTF8(), 0.0f);
        setParam (p, Sector9Processor::padParam (0, "level").toRawUTF8(), -6.0f);
        r = render (p, 44100.0, 20000, { { 0, on (36) } });
        const float lv = peak (r, 0, 0, 1000, 20000) / ref;
        check (std::abs (lv - 0.501f) < 0.01f, "pad level -6 dB halves the output: x" + juce::String (lv, 3));
        setParam (p, Sector9Processor::padParam (0, "level").toRawUTF8(), 0.0f);
        setParam (p, Sector9Processor::padParam (0, "pan").toRawUTF8(), -1.0f);
        r = render (p, 44100.0, 20000, { { 0, on (36) } });
        check (std::abs (peak (r, 0, 0, 1000, 20000) - ref) < 0.001f && peak (r, 0, 1, 0, 20000) == 0.0f,
               "pad pan hard left: left at full level, right silent");
        setParam (p, Sector9Processor::padParam (0, "pan").toRawUTF8(), 0.0f);
        // live: tune changed while the note sounds
        r = render (p, 44100.0, 30000, { { 0, on (36) } }, 256, [&] (int start)
        {
            if (start == 256 * 60)              // as host automation: the parameter only, no re-render
            {
                auto* prm = p.params.getParameter (Sector9Processor::padParam (0, "tune"));
                prm->setValueNotifyingHost (prm->convertTo0to1 (12.0f));
            }
        });
        const double before = frequency (r, 1000, 15000, 44100.0), after = frequency (r, 16000, 30000, 44100.0);
        check (std::abs (before - 441.0) < 2.0 && std::abs (after - 882.0) < 3.0,
               "tune moves a sounding note (automation): " + juce::String (before, 1) + " -> " + juce::String (after, 1) + " Hz");
    }

    // 13. Output choice: pad 1 sent to Out 3; falls back to Out 1 when Out 3 is off.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        p.setPad (0, sine (441.0, 44100.0, 0.5));
        setParam (p, Sector9Processor::padParam (0, "out").toRawUTF8(), 3.0f);       // choice 3 = "Out 3"
        auto r = render (p, 44100.0, 8000, { { 0, on (36) } });
        check (peak (r, 0, 0, 0, 8000) > 0.2f, "pad set to a disabled Out 3 falls back to Out 1");
        auto layout = p.getBusesLayout();
        layout.outputBuses.getReference (2) = juce::AudioChannelSet::stereo();
        p.setBusesLayout (layout);
        r = render (p, 44100.0, 8000, { { 0, on (36) } });
        check (peak (r, 2, 0, 0, 8000) > 0.2f && peak (r, 0, 0, 0, 8000) == 0.0f, "pad 1 set to Out 3 plays on Out 3 only");
    }

    // 14. Choke groups: an open hat (pad 1) is cut by a closed hat (pad 2) in the same group, not by pad 3.
    for (bool sameGroup : { true, false })
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        auto layout = p.getBusesLayout();
        layout.outputBuses.getReference (1) = juce::AudioChannelSet::stereo();
        p.setBusesLayout (layout);
        p.setPad (0, sine (441.0, 44100.0, 1.0));                              // Out 1
        p.setPad (1, sine (441.0, 44100.0, 1.0));                              // Out 2 (Auto)
        setParam (p, Sector9Processor::padParam (0, "choke").toRawUTF8(), 1.0f);
        setParam (p, Sector9Processor::padParam (1, "choke").toRawUTF8(), sameGroup ? 1.0f : 2.0f);
        auto r = render (p, 44100.0, 20000, { { 0, on (36) }, { 5000, on (37) } });
        const float left = peak (r, 0, 0, 6000, 20000);
        check (sameGroup ? (left == 0.0f && peak (r, 1, 0, 6000, 20000) > 0.2f) : left > 0.2f,
               sameGroup ? "same choke group: pad 2 cuts pad 1 (within the 5 ms fade)" : "different choke groups: pad 1 keeps playing");
    }

    // 15. Akai timed loop: repeats for its time, then plays on to the end.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        auto s = sine (441.0, 44100.0, 0.5, 2025, 3024, 60, true);      // silence after the loop
        s.loopType = 3; s.dwellMs = 200;
        p.setPad (0, std::move (s));
        auto r = render (p, 44100.0, 30000, { { 0, on (36) } });
        // enters the loop at ~2025, loops ~200 ms (8820 samples), finishes the pass, then silence
        check (peak (r, 0, 0, 9000, 10500) > 0.1f && peak (r, 0, 0, 13000, 30000) < 1.0e-4f,
               "timed loop repeats for its 200 ms, then plays on past the loop end");
    }

    // 18. Envelope: linear attack, decay to sustain, per-pad release.
    {
        auto pp = [] (Sector9Processor& p, const char* what, float v) { setParam (p, Sector9Processor::padParam (0, what).toRawUTF8(), v); };
        auto level = [] (const Run& r, double at) { return peak (r, 0, 0, (int) (at * 44100) - 100, (int) (at * 44100) + 100); };
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        p.setPad (0, sine (441.0, 44100.0, 2.0, 2000, 2999));
        auto r = render (p, 44100.0, 44100, { { 0, on (36) } });
        const float full = level (r, 0.5);
        pp (p, "attack", 0.1f);
        r = render (p, 44100.0, 44100, { { 0, on (36) } });
        const float half = level (r, 0.05) / full, after = level (r, 0.3) / full;
        check (std::abs (half - 0.5f) < 0.04f && std::abs (after - 1.0f) < 0.01f,
               "attack 100 ms: half level at 50 ms (" + juce::String (half, 3) + "), full after (" + juce::String (after, 3) + ")");
        pp (p, "attack", 0.0f); pp (p, "decay", 0.2f); pp (p, "sustain", 0.25f);
        r = render (p, 44100.0, 66150, { { 0, on (36) } });
        const float sus = level (r, 1.0) / full, early = level (r, 0.05) / full;
        // -80 dB over the decay time: a quarter of the way in, 0.25 + 0.75 x 10^-1 = 0.325
        check (std::abs (sus - 0.25f) < 0.01f && std::abs (early - 0.325f) < 0.02f,
               "decay 200 ms to sustain 25 %: " + juce::String (early, 3) + " at 50 ms, " + juce::String (sus, 3) + " at 1 s");
        pp (p, "decay", 0.5f); pp (p, "sustain", 1.0f);
        double t[2] {};
        for (int k = 0; k < 2; ++k)
        {
            pp (p, "release", k == 0 ? 0.0f : 1.0f);                    // 0 = the global knob (0.15 s)
            r = render (p, 44100.0, 2 * 44100, { { 0, on (36) }, { 8820, off (36) } });
            int quiet = 8820;
            for (int i = 8820; i < 2 * 44100; ++i) if (std::abs (r.sample (0, 0, i)) > 0.0005f) quiet = i;
            t[k] = (quiet - 8820) / 44100.0;
        }
        check (std::abs (t[1] / t[0] - 1.0 / 0.15) < 0.3, "pad release 1 s overrides the global 0.15 s: " + juce::String (t[0], 3) + " s -> " + juce::String (t[1], 3) + " s");
    }

    // 19. Filter: 12 dB/oct low-pass, resonance peak, velocity to cutoff and to level.
    {
        auto gainAt = [] (double freq, float cutoff, float reso, float velCut, float velLevel, float velocity)
        {
            Sector9Processor p;
            setParam (p, "machine", (float) machineIndex ("Clean 32F"));
            p.setPad (0, sine (freq, 44100.0, 1.0));
            auto ref = render (p, 44100.0, 30000, { { 0, juce::MidiMessage::noteOn (1, 36, 1.0f) } });
            setParam (p, Sector9Processor::padParam (0, "cutoff").toRawUTF8(), cutoff);
            setParam (p, Sector9Processor::padParam (0, "reso").toRawUTF8(), reso);
            setParam (p, Sector9Processor::padParam (0, "velcut").toRawUTF8(), velCut);
            setParam (p, Sector9Processor::padParam (0, "vellevel").toRawUTF8(), velLevel);
            auto r = render (p, 44100.0, 30000, { { 0, juce::MidiMessage::noteOn (1, 36, velocity) } });
            return peak (r, 0, 0, 10000, 30000) / peak (ref, 0, 0, 10000, 30000);
        };
        const float pass = gainAt (250.0, 1000.0f, 0.0f, 0.0f, 1.0f, 1.0f), stop = gainAt (4000.0, 1000.0f, 0.0f, 0.0f, 1.0f, 1.0f);
        check (pass > 0.97f && stop < 0.075f && stop > 0.05f, "low-pass at 1 kHz: 250 Hz x" + juce::String (pass, 3) + ", 4 kHz x" + juce::String (stop, 3) + " (~ -24 dB)");
        const float peakGain = gainAt (1000.0, 1000.0f, 1.0f, 0.0f, 1.0f, 1.0f);
        check (peakGain > 8.0f, "full resonance peaks at the cutoff: x" + juce::String (peakGain, 2));
        const float hard = gainAt (1000.0, 2000.0f, 0.0f, 1.0f, 0.0f, 1.0f), soft = gainAt (1000.0, 2000.0f, 0.0f, 1.0f, 0.0f, 0.5f);
        check (hard > 0.9f && soft < 0.35f, "velocity closes the filter: x" + juce::String (hard, 3) + " hard, x" + juce::String (soft, 3) + " at half velocity");
        const float flat = gainAt (441.0, 20000.0f, 0.0f, 0.0f, 0.0f, 0.5f);
        check (std::abs (flat - 1.0f) < 0.01f, "velocity to level 0: half velocity plays at full level (x" + juce::String (flat, 3) + ")");
    }

    // 21. The audio thread never allocates: a busy session with every feature in use.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Akai S950"));
        auto layout = p.getBusesLayout();
        for (int b = 1; b < 4; ++b) layout.outputBuses.getReference (b) = juce::AudioChannelSet::stereo();
        p.setBusesLayout (layout);
        for (int k = 0; k < Sector9Processor::numPads; ++k)
        {
            auto s = sine (200.0 + 50 * k, 44100.0, 0.5, k % 2 ? 2000 : -1, k % 2 ? 2999 : -1, 60, false, k % 3 == 0 ? 2 : 1);
            s.loopType = k % 4 == 1 ? 1 : 0;
            p.setPad (k, std::move (s));
            setParam (p, Sector9Processor::padParam (k, "cutoff").toRawUTF8(), 2000.0f);
            setParam (p, Sector9Processor::padParam (k, "reso").toRawUTF8(), 0.5f);
            setParam (p, Sector9Processor::padParam (k, "attack").toRawUTF8(), 0.01f);
            setParam (p, Sector9Processor::padParam (k, "choke").toRawUTF8(), (float) (k % 3));
            setParam (p, Sector9Processor::padParam (k, "out").toRawUTF8(), (float) (k % 4));
        }
        std::vector<std::pair<int, juce::MidiMessage>> ev;
        for (int k = 0; k < 64; ++k) ev.push_back ({ 300 * k, on (36 + k % 16) });
        for (int k = 0; k < 64; ++k) ev.push_back ({ 300 * k + 150, off (36 + (k + 5) % 16) });
        p.learn (Sector9Processor::padParam (2, "level"));        // MIDI learn and learned CCs on the audio thread
        for (int k = 0; k < 64; ++k) ev.push_back ({ 300 * k + 70, juce::MidiMessage::controllerEvent (1, 21, (k * 9) % 128) });
        std::sort (ev.begin(), ev.end(), [] (auto& a, auto& b) { return a.first < b.first; });
        audioAllocs = 0;
        render (p, 48000.0, 48000, ev, 64, [&] (int start)
        {
            if (start % 4096 == 0)                  // automation while it plays
            {
                auto* prm = p.params.getParameter (Sector9Processor::padParam (3, "tune"));
                prm->setValueNotifyingHost (prm->convertTo0to1 ((float) ((start / 4096) % 7)));
            }
        });
        const long seen = audioAllocs.load();
        inAudio = true; auto* probe = new int (7); delete probe; inAudio = false;      // the watch itself must see these two
        check (audioAllocs.load() - seen == 2, "allocation watch works (counted a deliberate new + delete)");
        check (seen == 0, "no heap allocation or free on the audio thread in a busy session: " + juce::String ((int) seen));
    }

    // 22. CPU: 32 held voices, filter and resonance on, envelope, 96 kHz, 64-sample blocks.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));      // 32 voices, cubic: the heaviest path
        setParam (p, "mode", 1.0f);
        p.setPad (0, sine (441.0, 44100.0, 1.0, 2000, 40000, 60, false, 2));
        setParam (p, Sector9Processor::padParam (0, "cutoff").toRawUTF8(), 3000.0f);
        setParam (p, Sector9Processor::padParam (0, "reso").toRawUTF8(), 0.6f);
        setParam (p, Sector9Processor::padParam (0, "velcut").toRawUTF8(), 0.5f);
        setParam (p, Sector9Processor::padParam (0, "attack").toRawUTF8(), 0.05f);
        std::vector<std::pair<int, juce::MidiMessage>> ev;
        for (int k = 0; k < 32; ++k) ev.push_back ({ k, on (36 + k) });
        const double seconds = 10.0;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        render (p, 96000.0, (int) (seconds * 96000), ev, 64);
        const double load = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0 / seconds;
        std::printf ("      cpu: %d voices at 96 kHz use %.1f %% of one core (render-copy overhead included)\n", p.activeVoices(), load * 100.0);
        check (p.activeVoices() == 32 && load < 0.5, "32 filtered voices at 96 kHz run well inside real time: " + juce::String (load * 100.0, 1) + " % of a core");
    }

    // 34. CPU: every voice busy (looped stereo samples, resonant filter, all six MOD slots, LFO and steps),
    //     10 s at 48 kHz in 64-sample blocks. Reports the average and the 99th-percentile block against the
    //     block's real time; checks them against loose budgets (this build, this machine: numbers, not a spec).
    for (const char* machine : { "Clean 32F", "Akai S950", "Roland S-760" })
    {
        using P = Sector9Processor;
        P p;
        setParam (p, "machine", (float) machineIndex (machine));
        for (int pad = 0; pad < P::numPads; ++pad)
        {
            auto s = sine (110.0 * (1 + pad % 5), 44100.0, 1.0, 4410, 44100 - 4410, 60, false, 2);
            p.setPad (pad, std::move (s));
            setParam (p, P::padParam (pad, "cutoff").toRawUTF8(), 1500.0f + 300.0f * (float) pad);
            setParam (p, P::padParam (pad, "reso").toRawUTF8(), 0.6f);
            auto& m = p.padMod (pad);
            const int srcs[] = { P::srcLfo, P::srcStep, P::srcVelocity, P::srcModWheel, P::srcRandom, P::srcEnvelope };
            const int dsts[] = { P::dstPitch, P::dstLevel, P::dstCutoff, P::dstStart, P::dstPan, P::dstCutoff };
            for (int k = 0; k < P::modSlots; ++k) { m.slots[(size_t) k].src = srcs[k]; m.slots[(size_t) k].dst = dsts[k]; m.slots[(size_t) k].amount = 0.3f; }
            m.lfoShape = 4; m.lfoSync = 4; m.steps = 0xAAAA;
        }
        setParam (p, "mode", 1.0f);                                 // KEYS on pad 1: held notes stack up
        const double rate = 48000.0;
        const int block = 64, blocks = (int) (10.0 * rate) / block;
        p.prepareToPlay (rate, block);
        juce::AudioBuffer<float> buf (p.getTotalNumOutputChannels(), block);
        std::vector<double> ms;
        ms.reserve ((size_t) blocks);
        int most = 0;
        const long allocsBefore = audioAllocs.load();
        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;
            if (b % 8 == 0)                                         // two new notes every 10.7 ms, never released: voices are stolen
                for (int k = 0; k < 2; ++k) midi.addEvent (juce::MidiMessage::noteOn (1, 36 + (b / 8 * 2 + k) % 48, (juce::uint8) (40 + (b * 7) % 87)), k);
            const auto t0 = juce::Time::getHighResolutionTicks();
            inAudio = true;
            p.processBlock (buf, midi);
            inAudio = false;
            ms.push_back (juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) * 1000.0);
            most = juce::jmax (most, p.activeVoices());
            if (b % 64 == 0) p.collectGarbage();
        }
        const double blockMs = 1000.0 * block / rate;
        double sum = 0.0;
        for (double v : ms) sum += v;
        std::sort (ms.begin(), ms.end());
        const double avg = 100.0 * sum / (double) ms.size() / blockMs, p99 = 100.0 * ms[ms.size() * 99 / 100] / blockMs;
        const int poly = machines()[(size_t) machineIndex (machine)].voices;
        check (most >= poly && avg < 25.0 && p99 < 75.0 && audioAllocs.load() == allocsBefore,
               juce::String ("CPU, ") + machine + ": " + juce::String (most) + " voices (" + juce::String (poly) + " + fading) with filter and 6 MOD slots: average "
                   + juce::String (avg, 1) + "% of real time, 99th-percentile block " + juce::String (p99, 1) + "% (budget 25 / 75), no allocation");
    }

    // 35. Tails end. After a note-off a voice must finish (not ring on, inaudibly, using CPU) and nothing
    //     subnormal reaches the output, also from a resonant filter ringing down. Run on a thread whose own
    //     floating-point mode keeps denormals, so processBlock has to turn them off itself.
    {
        using P = Sector9Processor;
        P p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        p.setPad (0, sine (440.0, 44100.0, 2.0, 0, 88199));
        setParam (p, P::padParam (0, "release").toRawUTF8(), 1.0f);
        setParam (p, P::padParam (0, "cutoff").toRawUTF8(), 300.0f);
        setParam (p, P::padParam (0, "reso").toRawUTF8(), 1.0f);
        bool ended = false, subnormal = false;
        std::thread worker ([&]
        {
            // default floating-point mode: denormals on (MSVC x64 keeps FTZ/DAZ off unless asked)
            const auto r = render (p, 48000.0, 48000 * 4, { { 0, on (36) }, { 4800, off (36) } });
            ended = p.activeVoices() == 0;
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 48000 * 4; ++i)
                    subnormal |= std::fpclassify (r.sample (0, c, i)) == FP_SUBNORMAL;
        });
        worker.join();
        check (ended && ! subnormal, "a resonant tail ends within its release (voices back to 0) and leaves no subnormal samples");
    }

    // 48. The standalone's audio settings offer ASIO (JUCE_ASIO=1, as the standalone is built), next to the
    //     Windows device types. The drivers found on this machine are listed, not required.
    {
        juce::AudioDeviceManager dm;
        juce::OwnedArray<juce::AudioIODeviceType> types;
        dm.createAudioDeviceTypes (types);
        juce::StringArray names, drivers;
        for (auto* t : types)
        {
            names.add (t->getTypeName());
            if (t->getTypeName() == "ASIO") { t->scanForDevices(); drivers = t->getDeviceNames(); }
        }
        check (names.contains ("ASIO") && names.contains ("Windows Audio"),
               "audio device types: " + names.joinIntoString (", ") + "; ASIO drivers on this machine: "
                   + (drivers.isEmpty() ? juce::String ("none installed") : drivers.joinIntoString (", ")));
    }

    // 49. REF SYS (0.4.0): Out 1 on the reference system. Off by default (bit-identical), on: a close level,
    //     a changed sound, no latency, Mix 0 = dry, pad outputs untouched, the five parameters last and saved.
    {
        auto hit = [] (Sector9Processor& p, std::function<void (Sector9Processor&)> set)
        {
            setParam (p, "machine", (float) machineIndex ("Clean 32F"));
            p.setPad (0, sine (220.0, 44100.0, 0.5));
            p.setPad (1, sine (220.0, 44100.0, 0.5));
            if (set) set (p);
            return render (p, 44100.0, 22050, { { 0, on (36) } });
        };
        auto rms = [] (const Run& r, int bus, int from, int to)
        {
            double s = 0.0;
            for (int c = 0; c < 2; ++c) for (int i = from; i < to; ++i) s += (double) r.sample (bus, c, i) * r.sample (bus, c, i);
            return std::sqrt (s / (2.0 * (to - from)));
        };
        Sector9Processor a, b, c, d;
        const auto dry = hit (a, {});
        const auto wet = hit (b, [] (Sector9Processor& p) { setParam (p, "ref_on", 1.0f); });
        const auto mix0 = hit (c, [] (Sector9Processor& p) { setParam (p, "ref_on", 1.0f); setParam (p, "ref_mix", 0.0f); });
        double diff = 0.0, mixDiff = 0.0;
        int firstDry = -1, firstWet = -1;
        for (int i = 0; i < 22050; ++i)
            for (int ch = 0; ch < 2; ++ch)
            {
                diff = juce::jmax (diff, (double) std::abs (wet.sample (0, ch, i) - dry.sample (0, ch, i)));
                mixDiff = juce::jmax (mixDiff, (double) std::abs (mix0.sample (0, ch, i) - dry.sample (0, ch, i)));
                if (firstDry < 0 && std::abs (dry.sample (0, ch, i)) > 1.0e-4f) firstDry = i;
                if (firstWet < 0 && std::abs (wet.sample (0, ch, i)) > 1.0e-4f) firstWet = i;
            }
        const double levelDb = juce::Decibels::gainToDecibels (rms (wet, 0, 2000, 20000) / juce::jmax (1.0e-9, rms (dry, 0, 2000, 20000)));
        check (std::abs (levelDb) < 3.0 && diff > 1.0e-3, "REF SYS on: level within 3 dB of dry (" + juce::String (levelDb, 2)
                                                             + " dB) and the sound changes (max diff " + juce::String (diff, 4) + ")");
        check (firstDry >= 0 && firstWet == firstDry, "REF SYS adds no latency (first sound at sample " + juce::String (firstWet) + ")");
        check (mixDiff < 1.0e-6, "REF SYS Mix 0 % gives the dry Out 1 (max diff " + juce::String (mixDiff, 8) + ")");

        // a pad on its own output stays dry while Out 1 goes through the reference system
        auto layout = d.getBusesLayout();
        layout.outputBuses.getReference (1) = juce::AudioChannelSet::stereo();
        d.setBusesLayout (layout);
        setParam (d, "machine", (float) machineIndex ("Clean 32F"));
        d.setPad (1, sine (220.0, 44100.0, 0.5));
        const auto out2Dry = render (d, 44100.0, 8000, { { 0, on (37) } });
        setParam (d, "ref_on", 1.0f);
        const auto out2Wet = render (d, 44100.0, 8000, { { 0, on (37) } });
        float out2Diff = 0.0f;
        for (int i = 0; i < 8000; ++i) out2Diff = juce::jmax (out2Diff, std::abs (out2Wet.sample (1, 0, i) - out2Dry.sample (1, 0, i)));
        check (peak (out2Wet, 1, 0, 0, 8000) > 0.2f && out2Diff < 1.0e-6f, "REF SYS leaves a pad on its own output (Out 2) dry");

        // parameters: the five come last, in order, and a session keeps them
        const auto& ps = a.getParameters();
        juce::StringArray last;
        for (int i = ps.size() - 5; i < ps.size(); ++i)
            if (auto* wp = dynamic_cast<juce::AudioProcessorParameterWithID*> (ps[i])) last.add (wp->paramID);
        check (last.joinIntoString (",") == "ref_on,ref_room,ref_stage,ref_wall,ref_mix", "REF SYS parameters come last: " + last.joinIntoString (","));
        setParam (b, "ref_room", 80.0f);
        juce::MemoryBlock state;
        b.getStateInformation (state);
        Sector9Processor e;
        e.setStateInformation (state.getData(), (int) state.getSize());
        check (e.params.getRawParameterValue ("ref_on")->load() > 0.5f && std::abs (e.params.getRawParameterValue ("ref_room")->load() - 80.0f) < 0.01f,
               "REF SYS settings are saved with the session (on, room 80 %)");
    }
}
