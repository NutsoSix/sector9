// Engine tests: MIDI learn, CC modes, MOD matrix, macros.
#include "TestHelpers.h"

void testModMidi (int argc, char** argv)
{
    juce::ignoreUnused (argc, argv);
    // 28. CC modes. SOFT ignores the controller until it reaches or crosses the parameter's value; RELATIVE
    //     encoders step it (one choice per step on menu / button parameters: MACHINE, PLAY MODE, OUT, CHOKE);
    //     the modes are saved in the map.
    {
        auto cc = [] (int num, int v) { return juce::MidiMessage::controllerEvent (1, num, v); };
        Sector9Processor p;
        auto send = [&] (std::vector<std::pair<int, juce::MidiMessage>> m) { render (p, 48000.0, 256, m); p.flushMidiControl(); };
        auto norm = [&] (const juce::String& id) { return p.params.getParameter (id)->getValue(); };
        auto setNorm = [&] (const juce::String& id, float v) { p.params.getParameter (id)->setValueNotifyingHost (v); };
        auto snapped = [&] (const juce::String& id, float v)           // OUTPUT moves in 0.5 dB steps
        { auto* prm = p.params.getParameter (id); return prm->convertTo0to1 (prm->convertFrom0to1 (v)); };
        p.setMidiMap ("1:7=output/soft;1:20=machine/rel64;1:21=release/rel2c;1:22=mode;1:23=pad2out/rel64;1:24=pad2choke");
        setNorm ("output", 0.5f);
        send ({ { 0, cc (7, 120) } });
        const bool ignored = std::abs (norm ("output") - snapped ("output", 0.5f)) < 1e-6f;
        send ({ { 0, cc (7, 100) }, { 10, cc (7, 40) } });                          // 100 -> 40 passes 63.5: taken over
        const bool crossed = std::abs (norm ("output") - snapped ("output", 40.0f / 127.0f)) < 1e-6f;
        send ({ { 0, cc (7, 127) } });
        const bool follows = norm ("output") == 1.0f;
        setNorm ("output", 0.25f);                                                     // the screen moves it: let go again
        send ({ { 0, cc (7, 126) } });
        const bool letGo = std::abs (norm ("output") - 0.25f) < 1e-6f;
        send ({ { 0, cc (7, 32) }, { 10, cc (7, 50) } });                             // 32/127 is within one position of 0.25
        check (ignored && crossed && follows && letGo && std::abs (norm ("output") - snapped ("output", 50.0f / 127.0f)) < 1e-6f,
               "SOFT takeover: ignored until the controller crosses or reaches the value, then follows; lets go when the value moves");
        auto* machine = p.params.getParameter ("machine");
        setNorm ("machine", machine->convertTo0to1 (1.0f));
        send ({ { 0, cc (20, 65) }, { 50, cc (20, 65) } });                          // two steps in one block
        const int m2 = (int) p.params.getRawParameterValue ("machine")->load();
        send ({ { 0, cc (20, 62) } });
        check (m2 == 3 && (int) p.params.getRawParameterValue ("machine")->load() == 1,
               "RELATIVE (64 +/- n) on MACHINE: +1 +1 then -2 step one machine each");
        auto* rel = p.params.getParameter ("release");
        setNorm ("release", 0.5f);
        send ({ { 0, cc (21, 3) } });
        const float up = rel->getValue();
        send ({ { 0, cc (21, 127) } });
        check (std::abs (up - (0.5f + 3.0f / 127.0f)) < 1e-5f && std::abs (rel->getValue() - (0.5f + 2.0f / 127.0f)) < 1e-5f,
               "RELATIVE (two's complement) on RELEASE: 3 steps up, 127 one step down, 1/127 of the range each");
        send ({ { 0, cc (22, 127) }, { 1, cc (23, 66) }, { 2, cc (24, 127) } });
        check (p.params.getRawParameterValue ("mode")->load() == 1.0f && (int) p.params.getRawParameterValue ("pad2out")->load() == 2
                 && (int) p.params.getRawParameterValue ("pad2choke")->load() == Sector9Processor::chokeGroups,
               "PLAY MODE, a pad's OUT and CHOKE are learnable: KEYS, OUT AUTO + 2 steps, top choke group");
        juce::MemoryBlock st;
        p.getStateInformation (st);
        Sector9Processor q;
        q.setStateInformation (st.getData(), (int) st.getSize());
        check (q.ccMode ("output") == Sector9Processor::CcMode::soft && q.ccMode ("machine") == Sector9Processor::CcMode::rel64
                 && q.ccMode ("release") == Sector9Processor::CcMode::rel2c && q.ccMode ("mode") == Sector9Processor::CcMode::absolute,
               "CC modes are saved with the map: " + q.midiMapText());
        q.learn ("output");
        render (q, 48000.0, 256, { { 0, cc (30, 0) } });
        q.flushMidiControl();
        check (q.ccFor ("output") == "CC 30 CH 1" && q.ccMode ("output") == Sector9Processor::CcMode::absolute,
               "relearning starts the new CC as ABSOLUTE");
    }

    // 32. MOD: LFO -> PITCH swings +/-1 semitone at its rate; STEP SEQ -> LEVEL gates 1/16 steps at the host
    //     tempo (120 without one); MOD WHEEL -> CUTOFF closes the filter; VELOCITY -> START skips in;
    //     the matrix is saved with the session.
    {
        using P = Sector9Processor;
        auto make = [] (P& p, std::function<float (int)> wave, int len)
        {
            auto set = [&] (const juce::String& id, float v) { auto* q = p.params.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); };
            set ("machine", (float) machineIndex ("Clean 32F"));
            P::Source s;
            s.audio.setSize (1, len);
            for (int i = 0; i < len; ++i) s.audio.setSample (0, i, wave (i));
            s.rate = 48000.0; s.root = 60; s.name = "T";
            p.setPad (0, std::move (s));
            p.applyParameterChangesNow();
        };
        auto sine = [] (double hz) { return [hz] (int i) { return 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / 48000.0); }; };
        auto hit = [] (P& p, int total, std::vector<std::pair<int, juce::MidiMessage>> extra = {}, int vel = 127)
        {
            extra.push_back ({ 0, juce::MidiMessage::noteOn (1, P::firstNote, (juce::uint8) vel) });
            return render (p, 48000.0, total, extra);
        };
        auto zcHz = [] (const Run& r, int from, int to)
        { int up = 0, first = -1, last = -1; for (int i = from + 1; i < to; ++i) if (r.sample (0, 0, i - 1) < 0 && r.sample (0, 0, i) >= 0) { if (first < 0) first = i; last = i; ++up; } return up > 1 ? (up - 1) * 48000.0 / (last - first) : 0.0; };
        {
            P p;
            make (p, sine (1000.0), 96000);
            auto& m = p.padMod (0);
            m.slots[0].src = (int) P::srcLfo; m.slots[0].dst = (int) P::dstPitch; m.slots[0].amount = 1.0f / 12.0f;   // +/-1 st
            m.lfoHz = 1.0f;                                                       // sine LFO: peak at 0.25 s, trough at 0.75 s
            const auto r = hit (p, 48000);
            const double up = zcHz (r, 11000, 13000), down = zcHz (r, 35000, 37000);
            check (std::abs (up / (1000.0 * std::pow (2.0, 1.0 / 12.0)) - 1) < 0.01 && std::abs (down / (1000.0 * std::pow (2.0, -1.0 / 12.0)) - 1) < 0.01,
                   "MOD LFO -> PITCH +/-1 st at 1 Hz: " + juce::String (up, 1) + " Hz at the peak, " + juce::String (down, 1) + " Hz at the trough (1059.5 / 943.9)");
        }
        {
            P p;
            make (p, sine (500.0), 96000);
            auto& m = p.padMod (0);
            m.slots[0].src = (int) P::srcStep; m.slots[0].dst = (int) P::dstLevel; m.slots[0].amount = -1.0f;   // on steps: -24 dB
            m.steps = 0x5555;                                                      // steps 1, 3, 5... on
            const auto r = hit (p, 48000);
            const int stepLen = 6000;                                              // a 1/16 at 120 bpm, 48 kHz
            auto rms = [&] (int k) { float s = 0; for (int i = k * stepLen + 500; i < (k + 1) * stepLen - 500; ++i) s += r.sample (0, 0, i) * r.sample (0, 0, i); return std::sqrt (s / (stepLen - 1000)); };
            const float diff = juce::Decibels::gainToDecibels (rms (1) / rms (2));   // step 2 (index 1) off, step 3 (index 2) on
            check (std::abs (diff - 24.0f) < 1.0f, "MOD STEP SEQ -> LEVEL: off steps " + juce::String (diff, 1) + " dB above on steps (24) at 1/16 of 120 bpm");
        }
        {
            P p;
            make (p, sine (5000.0), 48000);
            auto& m = p.padMod (0);
            m.slots[0].src = (int) P::srcModWheel; m.slots[0].dst = (int) P::dstCutoff; m.slots[0].amount = -1.0f;   // wheel up: 4 octaves down
            const auto open = hit (p, 24000, { { 0, juce::MidiMessage::controllerEvent (1, 1, 0) } });
            const auto shut = hit (p, 24000, { { 0, juce::MidiMessage::controllerEvent (1, 1, 127) } });
            const float drop = juce::Decibels::gainToDecibels (open.buses[0].getRMSLevel (0, 4800, 12000) / shut.buses[0].getRMSLevel (0, 4800, 12000));
            check (drop > 15.0f, "MOD MOD WHEEL -> CUTOFF: a 5 kHz tone " + juce::String (drop, 1) + " dB quieter with the wheel up (cutoff 20 kHz -> 1.25 kHz)");
        }
        {
            P p;
            make (p, [] (int i) { return i < 24000 ? 0.0f : 0.5f; }, 48000);          // silent first half
            auto& m = p.padMod (0);
            m.slots[0].src = (int) P::srcVelocity; m.slots[0].dst = (int) P::dstStart; m.slots[0].amount = 0.5f;
            const auto hard = hit (p, 2400, {}, 127), soft = hit (p, 2400, {}, 1);
            check (peak (hard, 0, 0, 0, 2400) > 0.1f && peak (soft, 0, 0, 0, 2400) < 0.01f,
                   "MOD VELOCITY -> START: a hard hit starts halfway in, a soft one at the start");
            m.lfoShape = 3; m.lfoSync = 2; m.steps = 0x00FF;
            juce::MemoryBlock st;
            p.getStateInformation (st);
            P q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            const auto& n = q.padMod (0);
            check (n.slots[0].src.load() == (int) P::srcVelocity && n.slots[0].dst.load() == (int) P::dstStart && n.slots[0].amount.load() == 0.5f
                     && n.lfoShape.load() == 3 && n.lfoSync.load() == 2 && n.steps.load() == 0x00FF && q.padMod (1).slots[0].src.load() == (int) P::srcOff,
                   "the MOD matrix, LFO and steps are saved with the session: " + q.modText());
        }
    }

    // 25. MIDI learn: the next CC moved maps to the parameter and moves it at once, on its own channel only;
    //     the host hears of it; one CC per parameter and one parameter per CC; the map survives a save;
    //     forget lets go; parameters that re-render samples (machine) change through the host path only.
    {
        auto cc = [] (int ch, int num, int v) { return juce::MidiMessage::controllerEvent (ch, num, v); };
        Sector9Processor p;
        auto* out = p.params.getParameter ("output");
        auto raw = [&] (const char* id) { return p.params.getRawParameterValue (id)->load(); };
        const auto range = out->getNormalisableRange();
        p.learn ("output");
        const bool waiting = p.learning() == "output";
        render (p, 48000.0, 256, { { 10, cc (1, 7, 0) } });
        const bool atOnce = raw ("output") == range.start && p.learning().isEmpty();
        p.flushMidiControl();
        check (waiting && atOnce && p.ccFor ("output") == "CC 7 CH 1" && out->getValue() == 0.0f,
               "MIDI learn: CC 7 learned for OUTPUT, sets it in the same block, then tells the host: " + p.ccFor ("output"));
        render (p, 48000.0, 256, { { 0, cc (1, 7, 127) }, { 100, cc (2, 7, 0) }, { 200, cc (1, 8, 0) } });
        p.flushMidiControl();
        check (raw ("output") == range.end && out->getValue() == 1.0f, "a learned CC ignores the same number on another channel, and other CCs");
        p.learn ("output");
        render (p, 48000.0, 256, { { 0, cc (1, 10, 64) } });
        p.flushMidiControl();
        render (p, 48000.0, 256, { { 0, cc (1, 7, 0) } });
        p.flushMidiControl();
        const bool moved = p.ccFor ("output") == "CC 10 CH 1" && raw ("output") > range.start;
        p.learn ("release");
        render (p, 48000.0, 256, { { 0, cc (1, 10, 127) } });
        p.flushMidiControl();
        check (moved && p.ccFor ("output").isEmpty() && p.ccFor ("release") == "CC 10 CH 1",
               "relearning moves the parameter to the new CC; a CC learned for another parameter leaves the first");
        p.learn (Sector9Processor::padParam (4, "tune"));
        render (p, 48000.0, 256, { { 0, cc (16, 74, 127) } });
        p.flushMidiControl();
        juce::MemoryBlock st;
        p.getStateInformation (st);
        Sector9Processor q;
        q.setStateInformation (st.getData(), (int) st.getSize());
        render (q, 48000.0, 256, { { 0, cc (16, 74, 0) } });
        check (q.ccFor ("release") == "CC 10 CH 1" && q.ccFor ("pad5tune") == "CC 74 CH 16"
                 && q.params.getRawParameterValue ("pad5tune")->load() == q.params.getParameter ("pad5tune")->getNormalisableRange().start,
               "the MIDI map is saved with the session and works after reopening: " + q.midiMapText());
        q.forget ("release");
        q.setMidiMap ("1:200=output;0:5=release;3:5=nosuchparam;2:3=keyspad");
        check (q.ccFor ("release").isEmpty() && q.ccFor ("output").isEmpty() && q.ccFor ("keyspad") == "CC 3 CH 2",
               "forget lets go; a damaged map keeps only its valid entries: " + q.midiMapText());
        q.learn ("machine");
        const float before = q.params.getRawParameterValue ("machine")->load();
        render (q, 48000.0, 256, { { 0, cc (1, 20, 127) } });
        const float during = q.params.getRawParameterValue ("machine")->load();
        q.flushMidiControl();
        q.applyParameterChangesNow();
        check (during == before && q.params.getRawParameterValue ("machine")->load() != before,
               "MACHINE by CC waits for the message thread, where its samples are re-rendered");
    }

    // 36. MACROS, free LFO, bar-locked steps. MACRO 1 -> LEVEL follows the host parameter (and a learned CC).
    //     A square LFO -> LEVEL (+/-12 dB) at 1 Hz: restarted by each hit, two hits half a second apart start
    //     alike; running free, they start a half cycle apart. Synced and free, it follows the host's beat, the
    //     same at the same position on every pass. Steps on the bar: with only step 1 on, a hit on the second
    //     1/16 of the bar is off; restarted by the hit, it is on.
    {
        using P = Sector9Processor;
        struct Head : juce::AudioPlayHead
        {
            double ppq = 0.0, bpm = 120.0;
            juce::Optional<PositionInfo> getPosition() const override
            {
                PositionInfo i;
                i.setBpm (bpm); i.setPpqPosition (ppq); i.setPpqPositionOfLastBarStart (std::floor (ppq / 4.0) * 4.0); i.setIsPlaying (true);
                return i;
            }
        };
        auto make = [] (P& p)
        {
            setParam (p, "machine", (float) machineIndex ("Clean 32F"));
            p.setPad (0, sine (500.0, 48000.0, 3.0, 4800, 4800 + 96 * 100 - 1));     // looped: whole cycles of 500 Hz
        };
        auto db = [] (const Run& r, int from, int to) { return juce::Decibels::gainToDecibels (r.buses[0].getRMSLevel (0, from, to - from), -120.0f); };
        auto hitAt = [] (int at) { return std::pair<int, juce::MidiMessage> { at, juce::MidiMessage::noteOn (1, P::firstNote, (juce::uint8) 127) }; };
        {
            P p;
            make (p);
            auto& m = p.padMod (0);
            m.slots[0].src = (int) P::srcMacro1; m.slots[0].dst = (int) P::dstLevel; m.slots[0].amount = -1.0f;   // macro up: -24 dB
            setParam (p, "macro1", 0.0f);
            const auto low = render (p, 48000.0, 9600, { hitAt (0) });
            setParam (p, "macro1", 1.0f);
            const auto high = render (p, 48000.0, 9600, { hitAt (0) });
            const float drop = db (low, 2400, 9600) - db (high, 2400, 9600);
            setParam (p, "macro1", 0.0f);
            p.setMidiMap ("1:30=macro3");
            m.slots[0].src = (int) P::srcMacro3;
            const auto cc = render (p, 48000.0, 9600, { hitAt (0), { 1, juce::MidiMessage::controllerEvent (1, 30, 127) } });
            p.flushMidiControl();
            check (std::abs (drop - 24.0f) < 0.5f && db (low, 2400, 9600) - db (cc, 2400, 9600) > 23.5f
                       && p.params.getRawParameterValue ("macro3")->load() == 1.0f && p.params.getParameter ("macro1")->isAutomatable(),
                   "MACRO 1 -> LEVEL: automatable host parameter, " + juce::String (drop, 1) + " dB down at full (24); MACRO 3 follows a learned CC");
        }
        auto lfoHits = [&] (int free)
        {
            P p;
            make (p);
            auto& m = p.padMod (0);
            m.slots[0].src = (int) P::srcLfo; m.slots[0].dst = (int) P::dstLevel; m.slots[0].amount = 0.5f;
            m.lfoShape = 3; m.lfoHz = 1.0f; m.lfoFree = free;
            const auto r = render (p, 48000.0, 48000, { hitAt (0), hitAt (24000) });
            return db (r, 24000 + 2400, 24000 + 9600) - db (r, 2400, 9600);   // second hit against the first
        };
        const float again = lfoHits (0), freeRun = lfoHits (1);
        check (std::abs (again) < 0.5f && std::abs (std::abs (freeRun) - 24.0f) < 1.0f,
               "LFO restarted by each hit: hits alike (" + juce::String (again, 1) + " dB); running free: half a cycle apart ("
                   + juce::String (freeRun, 1) + " dB, square +/-12)");
        auto synced = [&] (double startPpq, int free, int stepBar, bool steps)
        {
            P p;
            make (p);
            Head head;
            head.ppq = startPpq;
            p.setPlayHead (&head);
            auto& m = p.padMod (0);
            if (steps) { m.slots[0].src = (int) P::srcStep; m.steps = 0x0001; m.stepBar = stepBar; m.slots[0].amount = 0.5f; }
            else { m.slots[0].src = (int) P::srcLfo; m.lfoShape = 3; m.lfoSync = 2; m.lfoFree = free; m.slots[0].amount = 0.5f; }
            m.slots[0].dst = (int) P::dstLevel;
            const auto r = render (p, 48000.0, 4800, { hitAt (0) }, 256, [&] (int start) { head.ppq = startPpq + start * 120.0 / 60.0 / 48000.0; });
            p.setPlayHead (nullptr);
            return db (r, 600, 4800);
        };
        // 1/4 sync at 120 bpm: a cycle per beat, the square high for the first half beat
        const float onBeat = synced (8.0, 1, 0, false), offBeat = synced (8.5, 1, 0, false), onBeatAgain = synced (8.0, 1, 0, false);
        const float hitRestart = synced (8.5, 0, 0, false);
        check (std::abs (onBeat - offBeat - 24.0f) < 1.0f && onBeat == onBeatAgain && std::abs (hitRestart - onBeat) < 0.5f,
               "free synced LFO follows the host's beat: on the beat " + juce::String (onBeat - offBeat, 1)
                   + " dB above half a beat later, the same on a second pass; restarted by the hit it ignores the position");
        const float barStep1 = synced (4.0, 0, 1, true), barStep2 = synced (4.25, 0, 1, true), hitStep = synced (4.25, 0, 0, true);
        check (std::abs (barStep1 - barStep2 - 12.0f) < 1.0f && std::abs (hitStep - barStep1) < 0.5f,
               "steps locked to the bar: a hit on the bar's 2nd 1/16 plays step 2 (" + juce::String (barStep1 - barStep2, 1)
                   + " dB below step 1); restarted by the hit it plays step 1");
        P q;
        auto& qm = q.padMod (3);
        qm.lfoFree = 1; qm.stepBar = 1; qm.steps = 5;
        q.setModText (q.modText());
        const bool kept = q.padMod (3).lfoFree.load() == 1 && q.padMod (3).stepBar.load() == 1;
        q.setModText ("2=1,0,0.5000;0,0,0;0,0,0;0,0,0;0,0,0;0,0,0|1,3.5000,0|3855");       // as version 2 wrote it
        check (kept && q.padMod (2).lfoFree.load() == 0 && q.padMod (2).stepBar.load() == 0 && q.padMod (2).steps.load() == 3855 && q.padMod (2).lfoShape.load() == 1,
               "FREE and BAR are saved in the MOD text; version 2's text reads as restarted by each hit");
    }
}
