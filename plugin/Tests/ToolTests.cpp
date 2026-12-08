// Engine tests: CHOP slicing, PRINT, PREAMP, DAC measurement, STRETCH.
#include "TestHelpers.h"

void testTool (int argc, char** argv)
{
    juce::ignoreUnused (argc, argv);
    // 16. Transient slicing finds drum hits within 3 ms; beat grid slices evenly.
    {
        const double rate = 44100.0;
        juce::AudioBuffer<float> b (1, (int) (2.0 * rate));
        juce::Random rnd (3);
        const std::vector<int> truth { 0, 11025, 22050, 30870, 44100, 55125, 66150, 77175 };
        for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, 0.0005f * (rnd.nextFloat() - 0.5f));   // noise floor
        for (size_t k = 0; k < truth.size(); ++k)
            for (int i = 0; i < 6000 && truth[k] + i < b.getNumSamples(); ++i)
                b.addSample (0, truth[k] + i, (float) ((k % 2 ? 0.3 : 0.8) * std::exp (-i / 1500.0) * std::sin (pi2 * (60 + 40 * (k % 3)) * i / rate)
                                                        + (k % 2 ? 0.2 : 0.0) * std::exp (-i / 300.0) * (rnd.nextFloat() - 0.5f)));
        const auto m = chop::transients (b, rate, 0.5f);
        double worst = 0; bool all = m.size() == truth.size();
        for (size_t k = 0; all && k < truth.size(); ++k) worst = std::max (worst, std::abs (m[k] - truth[k]) / rate * 1000.0);
        check (all && worst < 3.0, "transient slicing: " + juce::String ((int) m.size()) + " of 8 hits, worst " + juce::String (worst, 2) + " ms off");
        const auto g = chop::grid (88200, 4);
        check (g == std::vector<int> { 0, 22050, 44100, 66150 }, "beat grid: 4 equal slices");
    }

    // 17. Chop to pads, session restores the slices from the original file, undo puts pads back.
    {
        auto wavFile = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector9_test_break.wav");
        {
            auto src = sine (441.0, 44100.0, 1.0);
            juce::WavAudioFormat wav;
            wavFile.deleteFile();
            auto* os = wavFile.createOutputStream().release();
            JUCE_BEGIN_IGNORE_DEPRECATION_WARNINGS
            std::unique_ptr<juce::AudioFormatWriter> w (os != nullptr ? wav.createWriterFor (os, 44100.0, 1, 24, {}, 0) : nullptr);
            JUCE_END_IGNORE_DEPRECATION_WARNINGS
            if (w != nullptr) w->writeFromAudioSampleBuffer (src.audio, 0, src.audio.getNumSamples());
        }
        juce::MemoryBlock state;
        {
            Sector9Processor a;
            a.loadPad (0, wavFile);
            a.setPad (5, sine (441.0, 44100.0, 0.1));
            const int filled = a.chopToPads (a.padSource (0), chop::grid (44100, 4), 3);
            check (filled == 4 && a.padSource (4).audio.getNumSamples() == 11025 && a.padSource (4).origin.endsWith ("#11025-22050")
                     && a.padSource (4).name.endsWith (" S02"),
                   "4 slices on pads 4-7, each a quarter, origin records the range: " + a.padSource (4).origin.fromLastOccurrenceOf ("#", true, false));
            a.setLoop (4, 100, 5000, 1);
            a.getStateInformation (state);
            check (a.undo() && a.padSource (4).loopStart < 0, "undo removes the loop edit");
            check (a.undo() && a.padSource (5).audio.getNumSamples() == 4410 && a.padSource (3).empty(),
                   "undo of the chop puts the pads back as one step");
        }
        Sector9Processor b;
        b.setStateInformation (state.getData(), (int) state.getSize());
        const auto& s = b.padSource (4);
        check (s.audio.getNumSamples() == 11025 && std::abs (s.audio.getSample (0, 5000) - b.padSource (0).audio.getSample (0, 16025)) < 1.0e-4f
                 && s.loopStart == 100 && s.loopEnd == 5000 && s.loopType == 1,
               "session restores a slice from the original file, with its edited ping-pong loop");
        wavFile.deleteFile();
    }

    // 20. PRINT: the pad played once through the machine, written to a WAV, loaded on another pad.
    {
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Akai S950"));
        p.setPad (0, sine (441.0, 44100.0, 0.5, 2025, 3024));
        auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector9_prints");
        folder.deleteRecursively();
        const auto pr = p.printPad (0, 3, folder, 48000.0);
        const auto& s = p.padSource (3);
        std::unique_ptr<juce::AudioFormatReader> rd (juce::WavAudioFormat().createReaderFor (pr.file.createInputStream().release(), true));
        check (pr.ok && rd != nullptr && rd->sampleRate == 48000.0 && rd->bitsPerSample == 24 && std::abs ((int) rd->lengthInSamples - 24000) <= 3,
               "print writes a 24-bit 48 kHz WAV of the 0.5 s pad: " + pr.file.getFileName());
        check (s.loopStart == 2204 && std::abs (s.loopEnd - 3292) <= 1 && s.name == "sine P1" && ! p.padSource (0).empty(),
               "print keeps the loop (scaled to 48 kHz: " + juce::String (s.loopStart) + "-" + juce::String (s.loopEnd) + "), source pad untouched");
        // The print is what the S950 plays: compare with a live hit at 48 kHz, Out 1 at 0 dB.
        setParam (p, "output", 0.0f);
        auto r = render (p, 48000.0, 20000, { { 0, on (36) } });
        double worst = 0;
        for (int i = 0; i < 3200; ++i) worst = std::max (worst, (double) std::abs (r.sample (0, 0, i) - s.audio.getSample (0, i)));
        check (worst < 1.0e-5, "printed audio equals a live S950 hit up to the loop end, sample for sample (max diff " + juce::String (worst, 8) + ")");
        const auto pr2 = p.printPad (3, 4, folder, 48000.0);
        check (pr2.ok && p.padSource (4).name == "sine P2", "printing a print is generation 2");
        check (p.undo() && p.padSource (4).empty(), "a print is one undo step");
        folder.deleteRecursively();
    }

    // 29. PREAMP: the clip shapes' harmonics (odd only for the symmetric shapes, 2nd for DIODE), 0 dB
    //     bypasses, and a pad plays what the shape makes: a hard-clipped sine is flat-topped, DIODE has no DC.
    {
        const auto soft = preampHarmonics (12.0f, Clip::soft), hard = preampHarmonics (12.0f, Clip::hard),
                   diode = preampHarmonics (12.0f, Clip::diode), off = preampHarmonics (0.0f, Clip::fold);
        check (soft.db[1] < -80.0f && soft.db[2] > -30.0f && hard.db[1] < -80.0f && hard.thd > soft.thd && diode.db[1] > -40.0f && off.thd < 0.01f,
               "PREAMP harmonics at +12 dB: SOFT H2 " + juce::String (soft.db[1], 0) + " H3 " + juce::String (soft.db[2], 1) + " dB, THD "
                 + juce::String (soft.thd, 1) + "%; HARD THD " + juce::String (hard.thd, 1) + "%; DIODE H2 " + juce::String (diode.db[1], 1)
                 + " dB; 0 dB bypasses");
        auto hit = [] (int clip)
        {
            Sector9Processor p;
            auto set = [&] (const char* id, float v) { auto* q = p.params.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); };
            set ("machine", (float) machineIndex ("Clean 32F"));
            set ("drive", 18.0f);
            set ("clip", (float) clip);
            Sector9Processor::Source s;
            s.audio.setSize (1, 48000);
            for (int i = 0; i < 48000; ++i) s.audio.setSample (0, i, 0.5f * std::sin (juce::MathConstants<float>::twoPi * 200.0f * (float) i / 48000.0f));
            s.rate = 48000.0; s.root = 60; s.name = "SINE";
            p.setPad (0, std::move (s));
            p.applyParameterChangesNow();
            return render (p, 48000.0, 24000, { { 0, juce::MidiMessage::noteOn (1, Sector9Processor::firstNote, (juce::uint8) 127) } });
        };
        auto flatTop = [] (const Run& r)      // share of samples within 1 % of the peak, in the steady part
        {
            float pk = 0.0f; int near = 0;
            for (int i = 4800; i < 20000; ++i) pk = juce::jmax (pk, std::abs (r.sample (0, 0, i)));
            for (int i = 4800; i < 20000; ++i) near += std::abs (r.sample (0, 0, i)) > 0.99f * pk ? 1 : 0;
            return (float) near / 15200.0f;
        };
        auto dc = [] (const Run& r) { double m = 0, a = 0; for (int i = 4800; i < 20000; ++i) { m += r.sample (0, 0, i); a += std::abs (r.sample (0, 0, i)); } return std::abs (m) / a; };
        const auto rs = hit (0), rh = hit (1), rd = hit (2);
        check (flatTop (rh) > 0.3f && flatTop (rs) < flatTop (rh) && dc (rd) < 0.01,
               "a pad plays its shape: HARD flat-tops " + juce::String (juce::roundToInt (100.0f * flatTop (rh))) + "% of a driven sine (SOFT "
                 + juce::String (juce::roundToInt (100.0f * flatTop (rs))) + "%); DIODE's DC is blocked (" + juce::String (100.0 * dc (rd), 2) + "%)");
    }

    // 30. DAC page measurement: the tone lands at 1498 Hz on every machine; the clean model adds almost
    //     nothing else, a 12-bit hold machine adds far more (aliasing and images of its 26 kHz storage).
    {
        const auto clean = Sector9Processor::toneSpectrum (machineIndex ("Clean 32F"));
        const auto s950 = Sector9Processor::toneSpectrum (machineIndex ("Akai S950"));
        auto peakHz = [] (const Sector9Processor::ToneSpectrum& t)
        { return (double) std::distance (t.db.begin(), std::max_element (t.db.begin(), t.db.end())) * t.binHz; };
        juce::String all;
        bool ordered = true;
        for (int m = 0; m < (int) machines().size(); ++m)
        {
            const auto t = Sector9Processor::toneSpectrum (m);
            all << machines()[(size_t) m].name << " " << juce::String (t.otherDb, 1) << "  ";
            ordered &= std::abs (peakHz (t) - t.toneHz) < 3 * t.binHz;
        }
        check (ordered && clean.otherDb < -70.0f && s950.otherDb > clean.otherDb + 20.0f,
               "DAC spectrum: the tone peaks at " + juce::String (peakHz (clean), 0) + " Hz on every machine; everything else, dB: " + all);
    }

    // 31. STRETCH: WSOLA keeps a sine's pitch at 1.5x and 0.6x the length, with a steady level; a click
    //     train's hits move to the stretched times; REPITCH halves the pitch at twice the length.
    {
        constexpr double rate = 44100.0;
        auto sine = [] (double hz, int n) { juce::AudioBuffer<float> b (2, n); for (int i = 0; i < n; ++i) { const float v = 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / rate); b.setSample (0, i, v); b.setSample (1, i, v); } return b; };
        auto hz = [] (const juce::AudioBuffer<float>& b, int from, int to)     // zero crossings, upward
        { int up = 0, first = -1, last = -1; for (int i = from + 1; i < to; ++i) if (b.getSample (0, i - 1) < 0 && b.getSample (0, i) >= 0) { if (first < 0) first = i; last = i; ++up; } return up > 1 ? (up - 1) * rate / (last - first) : 0.0; };
        auto levelSpread = [] (const juce::AudioBuffer<float>& b, int from, int to)   // dB between the loudest and quietest 20 ms
        {
            float lo = 1e9f, hi = 0.0f;
            for (int s = from; s + 882 <= to; s += 882) { const float r = b.getRMSLevel (0, s, 882); lo = juce::jmin (lo, r); hi = juce::jmax (hi, r); }
            return juce::Decibels::gainToDecibels (hi / juce::jmax (1e-9f, lo));
        };
        const auto in = sine (440.0, 44100);
        const auto longer = stretch::timeStretch (in, rate, 1.5), shorter = stretch::timeStretch (in, rate, 0.6);
        const double f1 = hz (longer, 4410, 60000), f2 = hz (shorter, 4410, 22000);
        check (longer.getNumSamples() == 66150 && shorter.getNumSamples() == 26460 && std::abs (f1 / 440.0 - 1) < 0.005 && std::abs (f2 / 440.0 - 1) < 0.005
                 && levelSpread (longer, 4410, 60000) < 1.0f,
               "STRETCH (WSOLA): 1.5x and 0.6x lengths exact, pitch " + juce::String (f1, 1) + " / " + juce::String (f2, 1) + " Hz (440), level within "
                 + juce::String (levelSpread (longer, 4410, 60000), 2) + " dB");
        juce::AudioBuffer<float> clicks (1, 44100);
        clicks.clear();
        for (int k = 0; k < 4; ++k) for (int i = 0; i < 200; ++i) clicks.setSample (0, k * 11025 + i, (float) std::exp (-i / 40.0) * (float) std::sin (i * 0.9));
        const auto slow = stretch::timeStretch (clicks, rate, 2.0);
        auto onsets = [] (const juce::AudioBuffer<float>& b)
        {
            std::vector<int> at;
            for (int i = 0; i < b.getNumSamples(); ++i)
                if (std::abs (b.getSample (0, i)) > 0.2f && (at.empty() || i - at.back() > 4000)) at.push_back (i);
            return at;
        };
        const auto on = onsets (slow);
        bool placed = on.size() == 4;
        juce::String where;
        for (size_t k = 0; k < on.size(); ++k) { where << juce::String (on[k] / rate * 1000.0, 0) << " "; placed &= std::abs (on[k] - (int) k * 22050) < 441 * 2; }
        check (placed, "STRETCH (WSOLA) 2x on hits every 250 ms: hits at " + where + "ms (want 0 500 1000 1500, within 20 ms)");
        {   // on a pad: written to a WAV, loaded back, undoable, and found again by a reopened session
            Sector9Processor p;
            Sector9Processor::Source s;
            s.audio = in; s.rate = rate; s.root = 60; s.name = "SINE"; s.loopStart = 22050; s.loopEnd = 44099;
            p.setPad (3, std::move (s));
            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector9_stretch_test");
            dir.deleteRecursively();
            const auto r = p.stretchPad (3, 1.25, false, true, "TEST", dir);
            const auto got = p.padSource (3);                // a copy: undo below replaces the pad
            juce::MemoryBlock st;
            p.getStateInformation (st);
            Sector9Processor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            const bool reopened = q.padSource (3).audio.getNumSamples() == got.audio.getNumSamples() && q.padSource (3).name.startsWith ("SINE TEST");
            const bool undone = p.undo() && p.padSource (3).audio.getNumSamples() == 44100;
            check (r.ok && r.file.existsAsFile() && got.audio.getNumSamples() == 55125 && got.loopStart == 27563 && got.loopEnd == 55124 && reopened && undone,
                   "STRETCH -> PAD: written to " + r.file.getFileName() + ", 1.25x with the loop scaled, back after reopening, undoable");
            dir.deleteRecursively();
        }
        const auto down = stretch::repitch (in, 2.0);
        check (down.getNumSamples() == 88200 && std::abs (hz (down, 4410, 80000) / 220.0 - 1) < 0.002,
               "REPITCH 2x: twice as long, an octave down (" + juce::String (hz (down, 4410, 80000), 1) + " Hz)");
    }
}
