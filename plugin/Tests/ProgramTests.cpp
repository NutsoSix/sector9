// Engine tests: disk programs on the keys, LAYERS edits, Roland S-7xx key follow and performances.
#include "TestHelpers.h"

void testProgram (int argc, char** argv)
{
    juce::ignoreUnused (argc, argv);
    // 24. Programs: the fixture's Akai KIT in Keys mode. C4 is split by velocity: BELL (1002.7 Hz sine,
    //     tune +2) below 64, AMEN 1 (727.6 Hz, tune -10) above; C3-B3 is STR LONG (1002.7 Hz). C#4 is unmapped.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        juce::String error;
        auto* img = p.mount (fixtures.getChildFile ("akai_hd.iso"), error);
        const auto* kit = img != nullptr ? img->findProgram ("P:A/LIVE/KIT") : nullptr;
        error.clear();
        const bool loaded = kit != nullptr && p.loadProgram (*img, *kit, error);
        check (loaded && p.programZones() == 4 && p.programName() == "KIT", "program KIT loads with 4 zones " + error);
        auto vel = [] (int note, int v) { return juce::MidiMessage::noteOn (1, note, (juce::uint8) v); };
        auto hz = [&] (juce::MidiMessage m) { auto r = render (p, 48000.0, 9000, { { 0, juce::MidiMessage::allSoundOff (1) }, { 0, m } }); return frequency (r, 300, 3300, 48000.0); };
        auto near = [] (double f, double want) { return std::abs (f / want - 1.0) < 0.004; };
        audioAllocs = 0;
        const double soft = hz (vel (60, 40)), hard = hz (vel (60, 100)), low = hz (vel (48, 100));
        check (audioAllocs.load() == 0, "program notes allocate nothing on the audio thread: " + juce::String (audioAllocs.load()));
        check (near (soft, 1002.7 * std::pow (2.0, 2.0 / 12)), "C4 soft plays BELL up 2 semitones: " + juce::String (soft, 1) + " Hz");
        check (near (hard, 727.6 * std::pow (2.0, -10.0 / 12)), "C4 hard plays AMEN 1 down 10 semitones: " + juce::String (hard, 1) + " Hz");
        check (near (low, 1002.7 / 2), "C3 plays STR LONG an octave below its root: " + juce::String (low, 1) + " Hz");
        auto none = render (p, 48000.0, 9000, { { 0, juce::MidiMessage::allSoundOff (1) }, { 0, vel (61, 100) } });
        check (peak (none, 0, 0, 2000, 9000) == 0.0f, "C#4 is outside every keygroup: silent");

        // The zone's own settings: BELL is panned hard left; the hard AMEN zone plays to the end through note-off.
        {
            auto bell = render (p, 48000.0, 9000, { { 0, juce::MidiMessage::allSoundOff (1) }, { 0, vel (60, 40) } });
            const float left = peak (bell, 0, 0, 500, 3000), right = peak (bell, 0, 1, 500, 3000);
            check (left > 0.02f && right < 1e-6f, "an Akai zone panned -50 plays only on the left: L " + juce::String (left, 3) + ", R " + juce::String (right, 6));
            auto held = render (p, 48000.0, 9000, { { 0, juce::MidiMessage::allSoundOff (1) }, { 0, vel (60, 100) }, { 1000, off (60) } });
            auto cut  = render (p, 48000.0, 9000, { { 0, juce::MidiMessage::allSoundOff (1) }, { 0, vel (48, 100) }, { 1000, off (48) } });
            check (peak (held, 0, 0, 6000, 7000) > 0.1f && peak (cut, 0, 0, 6000, 7000) < 0.01f,
                   "play mode 'to end' ignores note-off (AMEN 1 rings on); a normal zone releases (STR LONG fades)");
        }
        // The program follows the keys pad's controls: its tune and its output.
        {
            setParam (p, "keyspad", 3.0f);
            setParam (p, "pad3tune", 12.0f);
            const double up = hz (vel (48, 100));
            check (near (up, 1002.7), "keys pad tune +12 raises the whole program an octave: " + juce::String (up, 1) + " Hz");
            setParam (p, "pad3tune", 0.0f);
            auto layout = p.getBusesLayout();
            layout.outputBuses.getReference (2) = juce::AudioChannelSet::stereo();
            p.setBusesLayout (layout);
            setParam (p, "pad3out", 3.0f);                 // choice 3 = Out 3
            auto routed = render (p, 48000.0, 9000, { { 0, juce::MidiMessage::allSoundOff (1) }, { 0, vel (48, 100) } });
            check (peak (routed, 2, 0, 500, 5000) > 0.1f && peak (routed, 0, 0, 500, 5000) == 0.0f,
                   "routing the keys pad to Out 3 moves the program there");
            setParam (p, "pad3out", 0.0f);
        }

        juce::MemoryBlock state;
        p.getStateInformation (state);
        Sector9Processor q;
        q.setStateInformation (state.getData(), (int) state.getSize());
        check (q.programName() == "KIT" && q.programZones() == 4, "a session reopens with the program loaded");

        // the disk moves: the program comes back missing, survives a save, and LOCATE FOLDER finds it
        {
            auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector9_prog");
            tmp.deleteRecursively();
            tmp.getChildFile ("a").createDirectory();
            tmp.getChildFile ("b").createDirectory();
            const auto copy = tmp.getChildFile ("a").getChildFile ("kit.iso");
            fixtures.getChildFile ("akai_hd.iso").copyFileTo (copy);
            juce::MemoryBlock st1, st2;
            {
                Sector9Processor a;
                juce::String err;
                auto* im = a.mount (copy, err);
                const auto* pr = im != nullptr ? im->findProgram ("P:A/LIVE/KIT") : nullptr;
                if (pr != nullptr) a.loadProgram (*im, *pr, err);
                a.getStateInformation (st1);
            }
            const bool moved = copy.moveFileTo (tmp.getChildFile ("b").getChildFile ("kit.iso"));
            Sector9Processor b;
            b.setStateInformation (st1.getData(), (int) st1.getSize());
            const bool lost = b.programZones() == 0 && b.programMissing().isNotEmpty() && b.missingCount() == 1;
            b.getStateInformation (st2);
            Sector9Processor c;
            c.setStateInformation (st2.getData(), (int) st2.getSize());
            const int back = c.relink (tmp);
            check (moved && lost && back == 1 && c.programZones() == 4 && c.programMissing().isEmpty(),
                   "a moved disk leaves the program missing through a save; relink brings it back: " + juce::String (back));
            tmp.deleteRecursively();
        }
        p.clearProgram();
        p.setPad (0, sine (1000.0, 48000.0, 1.0));
        setParam (p, "keyspad", 1.0f);
        const double back = hz (vel (60, 100));
        check (p.programZones() == 0 && near (back, 1000.0), "clearing the program gives Keys mode back to the keys pad: " + juce::String (back, 1) + " Hz");
    }

    // 26. Zone level and velocity fades (Roland X-Fade), Unison's detuned double, key-up zones (Ensoniq
    //     key-up layers): STR LONG (a 1002.7 Hz sine) in hand-made programs. Velocity-to-level is off, so
    //     only the zone's own level moves the output.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        setParam (p, "pad1vellevel", 0.0f);
        juce::String error;
        auto* img = p.mount (fixtures.getChildFile ("akai_hd.iso"), error);
        const auto* kit = img != nullptr ? img->findProgram ("P:A/LIVE/KIT") : nullptr;
        if (kit == nullptr) check (false, "zone test: fixture KIT missing");
        else
        {
            const disk::Zone base = kit->zones[1];          // STR LONG, keys 48-59
            auto play = [&] (std::vector<disk::Zone> zs, std::vector<std::pair<int, juce::MidiMessage>> ev, int total)
            {
                disk::Program prog;
                prog.id = "P:T"; prog.name = "T"; prog.zones = std::move (zs);
                juce::String err;
                p.loadProgram (*img, prog, err);
                return render (p, 48000.0, total, ev);
            };
            auto peak = [] (const Run& r, int from, int to)
            {
                float m = 0.0f;
                for (int i = from; i < to; ++i) m = juce::jmax (m, std::abs (r.sample (0, 0, i)));
                return m;
            };
            auto vel = [] (int v) { return juce::MidiMessage::noteOn (1, 48, (juce::uint8) v); };
            disk::Zone up = base; up.velFade = 1;
            const float hard = peak (play ({ up }, { { 0, vel (127) } }, 4800), 1000, 4800);
            const float soft = peak (play ({ up }, { { 0, vel (32) } }, 4800), 1000, 4800);
            disk::Zone down = base; down.velFade = 2;
            const float dHard = peak (play ({ down }, { { 0, vel (127) } }, 4800), 1000, 4800);
            const float dSoft = peak (play ({ down }, { { 0, vel (1) } }, 4800), 1000, 4800);
            check (hard > 0.05f && std::abs (soft / hard - 32.0f / 127.0f) < 0.02f && dHard < 1e-6f && std::abs (dSoft / hard - 126.0f / 127.0f) < 0.02f,
                   "X-Fade: the 2nd tone's level rises with velocity (32/127 -> " + juce::String (soft / hard, 3)
                     + "), the 1st falls to silence at 127");
            const float single = peak (play ({ base }, { { 0, vel (127) } }, 4800), 1000, 4800);
            disk::Zone a = base, b = base;
            a.level = b.level = 0.7071f; b.tune += 0.20;
            const auto uni = play ({ a, b }, { { 0, vel (127) } }, 14400);
            float hi = 0.0f, lo = 10.0f;
            for (int w = 1000; w + 240 <= 14400; w += 240) { const float pk = peak (uni, w, w + 240); hi = juce::jmax (hi, pk); lo = juce::jmin (lo, pk); }
            check (hi > 1.3f * single && lo < 0.5f * single,
                   "Unison: two voices at -3 dB, one 20 cents sharp, beat (window peaks " + juce::String (lo / single, 2) + ".." + juce::String (hi / single, 2) + " of one voice)");
            disk::Zone rel = base; rel.onRelease = true;
            const auto r = play ({ rel }, { { 0, vel (100) }, { 4800, juce::MidiMessage::noteOff (1, 48) } }, 9600);
            check (peak (r, 0, 4800) < 1e-6f && peak (r, 5800, 9600) > 0.3f * single,
                   "a key-up zone is silent while the key is held and sounds when it is let go");
            disk::Zone mid = base; mid.velFade = 1; mid.fadeMid = 80;
            const float at80 = peak (play ({ mid }, { { 0, vel (80) } }, 4800), 1000, 4800);
            check (std::abs (at80 / hard - 0.5f) < 0.02f, "S900 crossfade: 50 % at its set velocity (80): " + juce::String (at80 / hard, 3));
            disk::Zone fixed = base; fixed.fixedPitch = true;
            const auto lowKey = play ({ fixed }, { { 0, juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100) } }, 9600);
            const auto highKey = play ({ fixed }, { { 0, juce::MidiMessage::noteOn (1, 59, (juce::uint8) 100) } }, 9600);
            const double f1 = frequency (lowKey, 1000, 4800, 48000.0), f2 = frequency (highKey, 1000, 4800, 48000.0);
            check (std::abs (f1 - f2) < 0.5 && f1 > 900.0, "S900 transpose off: C3 and B3 play the same pitch: "
                     + juce::String (f1, 1) + " / " + juce::String (f2, 1) + " Hz");
            // A zone's own envelope (E-mu): attack 50 ms, hold 20 ms, decay to 25 %, release 50 ms after note-off
            // at 400 ms. Each stage is measured against the zone without one.
            disk::Zone env = base;
            env.envAttack = 0.05f; env.envHold = 0.02f; env.envDecay = 0.1f; env.envSustain = 0.25f; env.envRelease = 0.05f;
            const auto e = play ({ env }, { { 0, vel (127) }, { 19200, juce::MidiMessage::noteOff (1, 48) } }, 33600);
            const float early = peak (e, 0, 240), top = peak (e, 2400, 3360), held = peak (e, 14400, 19200), gone = peak (e, 24000, 33600);
            check (early < 0.15f * single && top > 0.9f * single && std::abs (held / single - 0.25f) < 0.03f && gone < 1e-4f,
                   "a zone's own envelope: attack (first 5 ms " + juce::String (early / single, 2) + "), hold at full ("
                     + juce::String (top / single, 2) + "), sustain 25 % (" + juce::String (held / single, 3) + "), released to silence");
            // A zone's own velocity response (Kurzweil F4 AMP VelTrk 35 dB): -35 dB at velocity 1, -17.5 at 64.
            disk::Zone vt = base;
            vt.ownVel = true; vt.velTrackDb = 35.0f;
            auto at = [&] (int v) { return peak (play ({ vt }, { { 0, vel (v) } }, 4800), 1000, 4800); };
            const float v127 = at (127), v64 = at (64), v1 = at (1);
            const float d64 = juce::Decibels::gainToDecibels (v64 / v127), d1 = juce::Decibels::gainToDecibels (v1 / v127);
            check (std::abs (v127 / single - 1.0f) < 0.01f && std::abs (d64 + 17.5f) < 0.1f && std::abs (d1 + 35.0f) < 0.1f,
                   "a zone's own velocity response: VelTrk 35 dB gives " + juce::String (d64, 2) + " dB at 64, " + juce::String (d1, 2)
                     + " dB at 1, full level at 127");
        }
    }

    // 27. LAYERS: editing a program's zones. STR LONG (1002.7 Hz at keys 48-59) widened to 48-70 and tuned
    //     -12 plays on key 65 an octave down (measured before the loop starts); the edit survives a save and reopen; REVERT gives the disk's zones.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        juce::String error;
        auto* img = p.mount (fixtures.getChildFile ("akai_hd.iso"), error);
        const auto* kit = img != nullptr ? img->findProgram ("P:A/LIVE/KIT") : nullptr;
        if (kit == nullptr || ! p.loadProgram (*img, *kit, error)) check (false, "layers test: KIT did not load " + error);
        else
        {
            auto key = [] (int note) { return std::vector<std::pair<int, juce::MidiMessage>> { { 0, juce::MidiMessage::noteOn (1, note, (juce::uint8) 100) } }; };
            const bool silentBefore = peak (render (p, 48000.0, 4800, key (65)), 0, 0, 0, 4800) < 1e-6f;
            int str = -1;
            for (int i = 0; i < (int) p.zoneList().size(); ++i) if (p.zoneList()[(size_t) i].sampleId.endsWith ("STR LONG")) str = i;
            auto z = p.zoneList()[(size_t) str];
            z.hiKey = 70; z.tune -= 12.0;
            p.editZone (str, z);
            const auto r = render (p, 48000.0, 9600, key (65));
            const double hz = frequency (r, 500, 4000, 48000.0);
            // key 65 is 5 semitones above the zone's top (59) relative to the root: STR LONG's root plays 1002.7 Hz
            // at its own root; the zone's root is the sample's, so the pitch is 1002.7 * 2^((65 - root + 12) / 12).
            const int root = p.zoneSource (str).root;
            const double want = 1002.7 * std::pow (2.0, (65 - root - 12) / 12.0);
            check (silentBefore && p.programEdited() && std::abs (hz / want - 1.0) < 0.01,
                   "LAYERS: a widened, retuned zone plays key 65 at " + juce::String (hz, 1) + " Hz (want " + juce::String (want, 1) + ")");
            juce::MemoryBlock st;
            p.getStateInformation (st);
            Sector9Processor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            const auto& qz = q.zoneList();
            check (q.programEdited() && qz.size() == p.zoneList().size() && qz[(size_t) str].hiKey == 70 && std::abs (qz[(size_t) str].tune - z.tune) < 1e-6,
                   "zone edits are saved with the session and applied when the program comes back");
            q.revertProgram();
            check (! q.programEdited() && q.zoneList()[(size_t) str].hiKey == 59, "REVERT gives back the zones as read from the disk");

            // 27b. Adding and deleting zones, and undo. A copy of STR LONG moved to key 100 (where the kit is
            //      silent) plays there; deleting the widened zone silences key 65; both survive a save and reopen
            //      (in the "from|" rows) and undo walks back through them. A drag is one step.
            auto sounds = [&] (Sector9Processor& x, int note) { return peak (render (x, 48000.0, 4800, key (note)), 0, 0, 0, 4800) > 1e-4f; };
            const size_t n = p.zoneList().size();
            const bool quiet100 = ! sounds (p, 100);
            const int added = p.addZone (str);
            auto y = p.zoneList()[(size_t) added];
            p.beginZoneGesture ("move zone");                              // a drag: many edits, one step
            for (int k : { 80, 90, 100 }) { y.loKey = y.hiKey = k; p.editZone (added, y); }
            p.endZoneGesture();
            const bool plays100 = sounds (p, 100) && p.zoneList().size() == n + 1;
            p.beginZoneGesture ("click");                                  // a click that moves nothing leaves no step
            p.endZoneGesture();
            const bool clickNoStep = p.undoName() == "move zone";
            const bool deleted = p.deleteZone (str);
            const bool silent65 = ! sounds (p, 65) && sounds (p, 100) && p.zoneList().size() == n;
            check (quiet100 && added == (int) n && plays100 && clickNoStep && deleted && silent65,
                   "LAYERS: an added zone plays where it is dragged; a deleted zone no longer plays");
            juce::MemoryBlock st2;
            p.getStateInformation (st2);
            Sector9Processor r2;
            r2.setStateInformation (st2.getData(), (int) st2.getSize());
            check (r2.zoneList().size() == n && r2.programEdited() && sounds (r2, 100) && ! sounds (r2, 65)
                       && r2.zoneSource ((int) n - 1).name == p.zoneSource ((int) n - 1).name,
                   "added and deleted zones are saved with the session, each with its own sample");
            const bool u1 = p.undo() && p.zoneList().size() == n + 1 && sounds (p, 65);            // delete undone
            const bool u2 = p.undo() && p.zoneList()[(size_t) added].loKey == p.zoneList()[(size_t) str].loKey;   // the whole drag
            const bool u3 = p.undo() && p.zoneList().size() == n && ! sounds (p, 100);              // add undone
            const bool u4 = p.undo() && p.zoneList()[(size_t) str].hiKey == 59 && ! p.programEdited(); // the first edit
            check (u1 && u2 && u3 && u4, "UNDO walks back: delete, the drag (one step), add, the first edit");
            while (p.zoneList().size() > 1) p.deleteZone (0);
            check (! p.deleteZone (0) && p.zoneList().size() == 1, "the last zone cannot be deleted");
            // Old rows (no "from|", one per disk zone) still apply; rows that fit no version of the program change nothing.
            juce::StringArray oldRows;
            for (int i = 0; i < r2.diskZoneCount(); ++i) oldRows.add ("0,127,1,127,-1,0,0,1");
            const bool oldOk = r2.applyZoneEdits (oldRows.joinIntoString (";")) && r2.zoneList().size() == (size_t) r2.diskZoneCount()
                               && r2.zoneList()[0].hiKey == 127;
            oldRows.remove (0);
            const bool shortRefused = ! r2.applyZoneEdits (oldRows.joinIntoString (";")) && r2.zoneList()[0].hiKey == 127;
            const bool badFrom = ! r2.applyZoneEdits ("9999|0,127,1,127,-1,0,0,1") && r2.zoneList().size() == (size_t) r2.diskZoneCount();
            check (oldOk && shortRefused && badFrom, "old saved rows still load; rows for another program change nothing");
            // Loading a program again: the zone steps of the old one are dropped, so undo can't put zones back that no longer fit.
            p.loadProgram (*img, *kit, error);
            check (! p.undo() && p.zoneList().size() == n && ! p.programEdited(), "a newly loaded program starts with no zone undo");
        }
    }

    // 37. Roland S-7xx key follow and pan per hit (S-760 MIDI Implementation Table 4-1). DRM:Kit's soft
    //     kick slot has Pitch KF 0/8: keys 35 and 36 play it at the same pitch; its hard slot (8/8) a semitone
    //     apart. STR:Strings has pan 33 (Rnd): hits on one key land in different places.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        juce::String error;
        auto* img = p.mount (fixtures.getChildFile ("roland_cd.iso"), error);
        const auto* kit = img != nullptr ? img->findProgram ("P:0") : nullptr;
        const auto* str = img != nullptr ? img->findProgram ("P:1") : nullptr;
        if (kit == nullptr || str == nullptr || ! p.loadProgram (*img, *kit, error)) check (false, "S-7xx key follow test: programs did not load " + error);
        else
        {
            auto hz = [&] (int note, int vel)
            {
                const auto r = render (p, 48000.0, 9600, { { 0, juce::MidiMessage::noteOn (1, note, (juce::uint8) vel) },
                                                           { 9599, juce::MidiMessage::allNotesOff (1) } });
                return frequency (r, 200, 2600, 48000.0);
            };
            const double soft35 = hz (35, 50), soft36 = hz (36, 50), hard35 = hz (35, 120), hard36 = hz (36, 120);
            check (soft35 > 0 && std::abs (soft36 / soft35 - 1.0) < 0.003 && std::abs (hard36 / hard35 - std::pow (2.0, 1.0 / 12.0)) < 0.003,
                   "S-7xx Pitch KF: the 0/8 kick plays " + juce::String (soft35, 1) + " / " + juce::String (soft36, 1)
                       + " Hz on keys 35 / 36 (fixed); the 8/8 slot moves a semitone (" + juce::String (hard36 / hard35, 4) + ")");
            p.loadProgram (*img, *str, error);
            juce::Array<float> places;
            for (int k = 0; k < 6; ++k)
            {
                const auto r = render (p, 48000.0, 4800, { { 0, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100) },
                                                           { 4799, juce::MidiMessage::allNotesOff (1) } });
                const float l = r.buses[0].getRMSLevel (0, 1000, 3000), rr = r.buses[0].getRMSLevel (1, 1000, 3000);
                places.add ((rr - l) / juce::jmax (1e-6f, rr + l));
            }
            float lo = 1.0f, hi = -1.0f;
            for (auto x : places) { lo = juce::jmin (lo, x); hi = juce::jmax (hi, x); }
            check (hi - lo > 0.3f, "S-7xx pan 33 (Rnd): six hits on one key spread from " + juce::String (lo, 2) + " to " + juce::String (hi, 2) + " (L-R balance)");
        }
    }

    // 38. Roland S-7xx performance: CMB:Split has DRM:Kit on channel 1, STR:Strings on channel 2 from C4 up,
    //     and a part on channel 3 that receives no MIDI. Each channel plays only its own part, in its range.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        juce::String error;
        auto* img = p.mount (fixtures.getChildFile ("roland_cd.iso"), error);
        const auto* perf = img != nullptr ? img->findProgram ("F:0") : nullptr;
        if (perf == nullptr || ! p.loadProgram (*img, *perf, error)) check (false, "S-7xx performance test: CMB:Split did not load " + error);
        else
        {
            auto sounds = [&] (int ch, int note)
            {
                const auto r = render (p, 48000.0, 4800, { { 0, juce::MidiMessage::noteOn (ch, note, (juce::uint8) 100) },
                                                           { 4799, juce::MidiMessage::allNotesOff (ch) } });
                return peak (r, 0, 0, 0, 4800) > 1e-3f || peak (r, 0, 1, 0, 4800) > 1e-3f;
            };
            const bool kit1 = sounds (1, 36), str2 = sounds (2, 72), str1 = sounds (1, 72), low2 = sounds (2, 50), kit3 = sounds (3, 36), kit2 = sounds (2, 36);
            check (perf->name == "CMB:Split" && kit1 && str2 && ! str1 && ! low2 && ! kit3 && ! kit2,
                   "S-7xx performance: channel 1 plays the kit, channel 2 the strings from C4 up only, channel 3 (no MIDI) nothing");
        }
    }

    // 38b. A session with an edited performance reopens with every zone on its part's channel: an edited zone
    //      (strings from E4 instead of C4) and an added one (a copy of the strings zone moved to 50-55) stay on
    //      channel 2, the kit on channel 1. Checked on the zone list and by playing.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        juce::String error;
        auto* img = p.mount (fixtures.getChildFile ("roland_cd.iso"), error);
        const auto* perf = img != nullptr ? img->findProgram ("F:0") : nullptr;
        int strings = -1;
        if (perf != nullptr && p.loadProgram (*img, *perf, error))
            for (size_t i = 0; i < p.zoneList().size(); ++i) if (p.zoneList()[i].channel == 2) strings = (int) i;
        if (strings < 0) check (false, "performance session test: setup failed " + error);
        else
        {
            auto z = p.zoneList()[(size_t) strings];
            z.loKey = 64;
            p.editZone (strings, z);
            const int added = p.addZone (strings);
            auto y = p.zoneList()[(size_t) added];
            y.loKey = 50; y.hiKey = 55;
            p.editZone (added, y);
            juce::MemoryBlock st;
            p.getStateInformation (st);
            Sector9Processor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            juce::String chans;
            bool same = q.zoneList().size() == p.zoneList().size();
            for (size_t i = 0; same && i < q.zoneList().size(); ++i)
            {
                const auto &a1 = p.zoneList()[i], &b1 = q.zoneList()[i];
                same = a1.channel == b1.channel && a1.loKey == b1.loKey && a1.hiKey == b1.hiKey;
                chans << b1.channel;
            }
            auto sounds = [&] (int ch, int note)
            {
                const auto r = render (q, 48000.0, 4800, { { 0, juce::MidiMessage::noteOn (ch, note, (juce::uint8) 100) },
                                                           { 4799, juce::MidiMessage::allNotesOff (ch) } });
                return peak (r, 0, 0, 0, 4800) > 1e-3f || peak (r, 0, 1, 0, 4800) > 1e-3f;
            };
            const bool play = sounds (1, 36) && sounds (2, 52) && ! sounds (1, 52) && ! sounds (2, 62) && sounds (2, 72) && ! sounds (1, 72);
            check (same && play && q.programEdited(), "a session with an edited performance reopens with each zone on its channel (" + chans
                                                          + "): added strings zone plays on channel 2 only, edited range kept");
        }
    }

    // 38c. "Part channels: any channel": every part of CMB:Split plays from one channel (strings on channel 1,
    //      the kit on channel 5), set by the LAYERS button; back to own channel by clicking again; saved.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        juce::String error;
        auto* img = p.mount (fixtures.getChildFile ("roland_cd.iso"), error);
        const auto* perf = img != nullptr ? img->findProgram ("F:0") : nullptr;
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        auto* e = dynamic_cast<Sector9Editor*> (ed.get());
        if (perf == nullptr || e == nullptr || ! p.loadProgram (*img, *perf, error)) check (false, "part channels test: setup failed " + error);
        else
        {
            e->setSize (Sector9Editor::designW, Sector9Editor::designH);
            e->setVisible (true);
            e->showPage (6);
            auto sounds = [&] (Sector9Processor& q, int ch, int note)
            {
                const auto r = render (q, 48000.0, 4800, { { 0, juce::MidiMessage::noteOn (ch, note, (juce::uint8) 100) },
                                                           { 4799, juce::MidiMessage::allNotesOff (ch) } });
                return peak (r, 0, 0, 0, 4800) > 1e-3f || peak (r, 0, 1, 0, 4800) > 1e-3f;
            };
            const bool own = ! sounds (p, 1, 72) && ! sounds (p, 5, 36);
            const bool click = press (e, buttonNamed (e, "PARTS: OWN CHANNEL"));
            const bool any = click && sounds (p, 1, 72) && sounds (p, 5, 36) && buttonNamed (e, "PARTS: ANY CHANNEL") != nullptr;
            juce::MemoryBlock st;
            p.getStateInformation (st);
            Sector9Processor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            const bool saved = sounds (q, 1, 72);
            const bool back = press (e, buttonNamed (e, "PARTS: ANY CHANNEL")) && ! sounds (p, 1, 72) && sounds (p, 2, 72);
            check (own && any && saved && back, "part channels: by default parts keep their channels; PARTS: ANY CHANNEL plays the strings from "
                                                "channel 1 and the kit from channel 5, is saved, and clicking again goes back");
        }
    }

    // 42. Zones from outside the program: an Ensoniq wavesample added to the Akai KIT. It goes on its own root key,
    //     plays where it is moved (key 100, silent in KIT), shares one slot when added twice, undoes, is saved with
    //     the session as an "x0|" row plus its disk in "programsamples", and reopens playing. Its disk missing on
    //     reopen: the zone stays (silent, MISSING), counts as missing, is saved again unchanged and comes back by
    //     relink. A sample of KIT itself is added as its disk zone; with no program nothing is added.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        juce::String error;
        auto* akai = p.mount (fixtures.getChildFile ("akai_hd.iso"), error);
        auto* ens = p.mount (fixtures.getChildFile ("ensoniq.img"), error);
        const auto* kit = akai != nullptr ? akai->findProgram ("P:A/LIVE/KIT") : nullptr;
        const disk::SampleInfo* ws = nullptr;
        if (ens != nullptr) for (auto& s : ens->samples) if (s.rightId.isEmpty()) { ws = &s; break; }
        juce::String noProg;
        const bool refused = ws != nullptr && p.addZoneFromDisk (*ens, *ws, noProg) < 0 && noProg.isNotEmpty();
        if (kit == nullptr || ws == nullptr || ! p.loadProgram (*akai, *kit, error)) check (false, "outside zone test: setup failed " + error);
        else
        {
            auto sounds = [&] (Sector9Processor& x, int note)
            {
                const auto r = render (x, 48000.0, 4800, { { 0, juce::MidiMessage::allSoundOff (1) }, { 0, on (note) }, { 4799, off (note) } });
                return peak (r, 0, 0, 0, 4800) > 1e-4f || peak (r, 0, 1, 0, 4800) > 1e-4f;
            };
            const size_t n = p.zoneList().size();
            const bool quiet = ! sounds (p, 100);
            juce::String e1;
            const int a = p.addZoneFromDisk (*ens, *ws, e1);
            const bool onRoot = a == (int) n && p.zoneList()[(size_t) a].loKey == juce::jlimit (0, 127, ws->root)
                                && p.zoneList()[(size_t) a].hiKey == p.zoneList()[(size_t) a].loKey
                                && p.zoneSource (a).origin.endsWith ("ensoniq.img|" + ws->id) && p.programEdited();
            auto z = p.zoneList()[(size_t) a];
            z.loKey = z.hiKey = 100;
            p.editZone (a, z);
            const bool plays = sounds (p, 100);
            const int b = p.addZoneFromDisk (*ens, *ws, e1);
            const bool shared = b == a + 1 && &p.zoneSource (b) == &p.zoneSource (a);
            const bool undone = p.undo() && p.zoneList().size() == n + 1;
            check (refused && a >= 0 && onRoot && plays && quiet && shared && undone,
                   "a sample from another disk joins the program as a zone on its root key, plays where it is moved, "
                   "shares its sample when added twice and undoes (" + e1 + ")");
            juce::String e2;
            const auto& own = *akai->find (p.diskZoneSource (0).origin.fromFirstOccurrenceOf ("|", false, false));
            const int c = p.addZoneFromDisk (*akai, own, e2);
            bool asDisk = false;
            for (int d = 0; d < p.diskZoneCount(); ++d)
                asDisk |= c >= 0 && &p.zoneSource (c) == &p.diskZoneSource (d);
            if (c >= 0) p.undo();
            check (asDisk, "a sample of the program itself is added as its own disk zone (" + own.name + ")");

            juce::MemoryBlock st;
            p.getStateInformation (st);
            auto xml = juce::AudioProcessor::getXmlFromBinary (st.getData(), (int) st.getSize());
            auto v = juce::ValueTree::fromXml (*xml);
            const auto rows = v.getProperty ("programzones").toString(), samples = v.getProperty ("programsamples").toString();
            Sector9Processor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            check (rows.contains (";x0|100,100,") && samples == p.zoneSource (a).origin && q.zoneList().size() == n + 1
                       && q.zoneSource (a).name == ws->name && sounds (q, 100) && q.missingCount() == 0,
                   "an outside zone is saved as an x0 row with its disk and reopens playing: " + samples);

            const auto tmp = juce::File::createTempFile ("outside");
            tmp.createDirectory();
            fixtures.getChildFile ("ensoniq.img").copyFileTo (tmp.getChildFile ("ensoniq.img"));
            v.setProperty ("programsamples", tmp.getChildFile ("gone").getChildFile ("ensoniq.img").getFullPathName() + "|" + ws->id, nullptr);
            v.setProperty ("mounts", "", nullptr);
            juce::MemoryBlock st2;
            juce::AudioProcessor::copyXmlToBinary (*v.createXml(), st2);
            Sector9Processor lost;
            lost.setStateInformation (st2.getData(), (int) st2.getSize());
            const bool kept = lost.zoneList().size() == n + 1 && lost.missingZoneSamples() == 1 && lost.missingCount() == 1
                              && lost.zoneSource (a).name.startsWith ("MISSING") && ! sounds (lost, 100) && sounds (lost, 48);
            juce::MemoryBlock st3;
            lost.getStateInformation (st3);
            auto again = juce::ValueTree::fromXml (*juce::AudioProcessor::getXmlFromBinary (st3.getData(), (int) st3.getSize()));
            const bool savedAgain = again.getProperty ("programsamples") == v.getProperty ("programsamples")
                                    && again.getProperty ("programzones") == v.getProperty ("programzones");
            const int back = lost.relink (tmp);
            const bool relinked = back == 1 && lost.missingCount() == 0 && sounds (lost, 100) && lost.zoneSource (a).name == ws->name;
            check (kept && savedAgain && relinked, "an outside zone whose disk is missing stays (silent, counted missing), is saved again "
                                                   "and comes back by relink: " + juce::String (back));
            tmp.deleteRecursively();

            p.loadProgram (*akai, *kit, error);
            check (p.zoneList().size() == n && p.missingZoneSamples() == 0 && p.zoneSamplesText().isEmpty(),
                   "loading a program again drops the outside samples");
        }
    }

    // 44. Round robin. Three copies of STR LONG on key 100, tuned to sound 1002.7, 1125.5 and 1263.7 Hz, in
    //     round-robin group 1: each hit plays one of them, in zone order, and starts again. Editing the zones
    //     starts the group at its first zone again. Only the zones a hit would sound take turns: with the first
    //     two soft (1-63) and the third hard (64-127), soft hits alternate the first two and a hard hit plays the third. Saved
    //     with the session (tenth field of the zone text). On LAYERS the RR GROUP + button sets it.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        juce::String error;
        auto* akai = p.mount (fixtures.getChildFile ("akai_hd.iso"), error);
        const auto* kit = akai != nullptr ? akai->findProgram ("P:A/LIVE/KIT") : nullptr;
        int str = -1;
        if (kit != nullptr && p.loadProgram (*akai, *kit, error))
            for (int i = 0; i < (int) p.zoneList().size(); ++i) if (p.zoneSource (i).name == "STR LONG") str = i;
        if (str < 0) check (false, "round robin test: setup failed " + error);
        else
        {
            const double want[] = { 1002.7, 1002.7 * std::pow (2.0, 2.0 / 12), 1002.7 * std::pow (2.0, 4.0 / 12) };
            int rr[3];
            for (int k = 0; k < 3; ++k)
            {
                rr[k] = p.addZone (str);
                auto z = p.zoneList()[(size_t) rr[k]];
                z.loKey = z.hiKey = 100;
                z.tune = -40.0 + 2.0 * k;
                z.rrGroup = 1;
                p.editZone (rr[k], z);
            }
            auto hz = [&] (Sector9Processor& x, int vel)
            {
                auto r = render (x, 48000.0, 9000, { { 0, juce::MidiMessage::allSoundOff (1) },
                                                     { 0, juce::MidiMessage::noteOn (1, 100, (juce::uint8) vel) } });
                return frequency (r, 300, 3300, 48000.0);
            };
            auto which = [&] (double f) { for (int k = 0; k < 3; ++k) if (std::abs (f / want[k] - 1.0) < 0.004) return k; return -1; };
            juce::String order;
            for (int h = 0; h < 5; ++h) order << which (hz (p, 100));
            check (order == "01201", "round robin: five hits on key 100 play zones " + order + " (want 01201)");

            for (int k = 0; k < 3; ++k)                                     // the first two soft (1-63), the third hard (64-127)
            {
                auto y = p.zoneList()[(size_t) rr[k]];
                if (k < 2) y.hiVel = 63; else y.loVel = 64;
                p.editZone (rr[k], y);
            }
            juce::String mixed;
            for (int vel : { 40, 40, 40, 100, 40 }) mixed << which (hz (p, vel));
            check (mixed == "01020", "round robin counts only the zones a hit would sound: soft, soft, soft, hard, soft play " + mixed
                                         + " (want 01020: an edit starts the group again; the hard hit has only the third)");

            juce::MemoryBlock st;
            p.getStateInformation (st);
            Sector9Processor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            juce::String reopened;
            for (int h = 0; h < 3; ++h) reopened << which (hz (q, 40));
            check (q.zoneList().size() == p.zoneList().size() && q.zoneList()[(size_t) rr[1]].rrGroup == 1 && reopened == "010"
                       && p.zoneEditsText().contains ("100,100,1,63,-1,-38.0000,0.0000,1.00000,0,1"),
                   "round-robin groups are saved with the session and reopen playing in turn: " + reopened);

            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            auto* e = dynamic_cast<Sector9Editor*> (ed.get());
            bool clicked = false;
            if (e != nullptr)
            {
                e->setSize (Sector9Editor::designW, Sector9Editor::designH);
                e->setVisible (true);
                e->showPage (6);
                e->layersAddChosen (1);                                    // a copy of zone 1, selected
                const int sel = e->layersSelected();
                const int before = p.zoneList()[(size_t) sel].rrGroup;
                clicked = press (e, buttonNamed (e, "+", 10)) && p.zoneList()[(size_t) sel].rrGroup == before + 1;
            }
            check (clicked, "LAYERS: the RR GROUP + button puts the selected zone in the next group");
        }
    }

    // 45. Velocity fades set on LAYERS. A copy of STR LONG on key 100 is measured at velocities 20, 40, 80 and
    //     127 with no fade, rising and falling, midpoint 40. The level against no fade must follow the two
    //     straight lines through 50 % at the midpoint: 0.25, 0.5, 0.730, 1 rising and 1 minus that falling.
    //     Saved with the session (eleventh and twelfth fields); the VEL FADE + button sets it.
    //     And the zone slots: outside samples beyond the free slots are refused before any is loaded.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        juce::String error;
        auto* akai = p.mount (fixtures.getChildFile ("akai_hd.iso"), error);
        auto* ens = p.mount (fixtures.getChildFile ("ensoniq.img"), error);
        const auto* kit = akai != nullptr ? akai->findProgram ("P:A/LIVE/KIT") : nullptr;
        int str = -1;
        if (kit != nullptr && p.loadProgram (*akai, *kit, error))
            for (int i = 0; i < (int) p.zoneList().size(); ++i) if (p.zoneSource (i).name == "STR LONG") str = i;
        if (str < 0 || ens == nullptr) check (false, "velocity fade test: setup failed " + error);
        else
        {
            const int a = p.addZone (str);
            auto set = [&] (int fade)
            {
                auto z = p.zoneList()[(size_t) a];
                z.loKey = z.hiKey = 100; z.velFade = fade; z.fadeMid = 40;
                p.editZone (a, z);
            };
            auto level = [&] (Sector9Processor& x, int vel)
            {
                const auto r = render (x, 48000.0, 9000, { { 0, juce::MidiMessage::allSoundOff (1) },
                                                           { 0, juce::MidiMessage::noteOn (1, 100, (juce::uint8) vel) } });
                return peak (r, 0, 0, 2000, 9000) + peak (r, 0, 1, 2000, 9000);
            };
            const int vels[] = { 20, 40, 80, 127 };
            const double rise[] = { 0.25, 0.5, 0.5 + 0.5 * 40.0 / 87.0, 1.0 };
            double flat[4], up[4], down[4];
            set (0); for (int k = 0; k < 4; ++k) flat[k] = level (p, vels[k]);
            set (1); for (int k = 0; k < 4; ++k) up[k] = level (p, vels[k]) / flat[k];
            set (2); for (int k = 0; k < 4; ++k) down[k] = level (p, vels[k]) / flat[k];
            bool ok = flat[0] > 1e-3;
            juce::String got;
            for (int k = 0; k < 4; ++k)
            {
                ok = ok && std::abs (up[k] - rise[k]) < 0.01 && (k == 3 ? down[k] < 0.01 : std::abs (down[k] - (1.0 - rise[k])) < 0.01);
                got << vels[k] << ": " << juce::String (up[k], 3) << "/" << juce::String (down[k], 3) << "  ";
            }
            check (ok, "velocity fade from LAYERS, midpoint 40, rising/falling level against none: " + got);

            set (1);
            juce::MemoryBlock st;
            p.getStateInformation (st);
            Sector9Processor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            const double reopened = level (q, 20) / flat[0];
            check (q.zoneList()[(size_t) a].velFade == 1 && q.zoneList()[(size_t) a].fadeMid == 40 && std::abs (reopened - 0.25) < 0.01
                       && p.zoneEditsText().contains (",0,0,1,40"),
                   "a velocity fade is saved with the session and plays the same after reopening: " + juce::String (reopened, 3));

            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            auto* e = dynamic_cast<Sector9Editor*> (ed.get());
            bool clicked = false;
            if (e != nullptr)
            {
                e->setSize (Sector9Editor::designW, Sector9Editor::designH);
                e->setVisible (true);
                e->showPage (6);
                e->layersAddChosen (1);                                    // a copy of zone 1, selected
                const int sel = e->layersSelected();
                const int mid = p.zoneList()[(size_t) sel].fadeMid;
                clicked = p.zoneList()[(size_t) sel].velFade == 0
                          && press (e, buttonNamed (e, "+", 11)) && p.zoneList()[(size_t) sel].velFade == 1
                          && press (e, buttonNamed (e, "+", 12)) && p.zoneList()[(size_t) sel].fadeMid == juce::jmin (126, mid + 4)
                          && press (e, buttonNamed (e, "-", 11)) && p.zoneList()[(size_t) sel].velFade == 0;
            }
            check (clicked, "LAYERS: VEL FADE + makes the zone rise with velocity, FADE MID + moves its midpoint 4 up, VEL FADE - turns it off");

            // Zone slots: KIT and the outside zones so far use some; fill every free one with outside samples (ids
            // that don't exist: they stay MISSING but take a slot), one more is refused before anything is loaded.
            p.loadProgram (*akai, *kit, error);
            const int used = p.diskZoneCount() > 0 ? 3 : 0;               // KIT's three samples
            const int free = Sector9Processor::maxZones - used;
            auto many = [&] (int count, const juce::String& tag)
            {
                juce::StringArray rows, lines;
                for (int k = 0; k < count; ++k)
                {
                    rows.add ("x" + juce::String (k) + "|100,100,1,127,-1,0,0,1,0,0,0,64");
                    lines.add (fixtures.getChildFile ("ensoniq.img").getFullPathName() + "|/" + tag + "/" + juce::String (k));
                }
                return std::pair { rows.joinIntoString (";"), lines.joinIntoString ("\n") };
            };
            const auto [tooRows, tooLines] = many (free + 1, "TOO");
            const bool refused = ! p.applyZoneEdits (tooRows, tooLines) && p.zoneList().size() == (size_t) p.diskZoneCount()
                                 && p.missingZoneSamples() == 0;
            const auto [fitRows, fitLines] = many (free, "FIT");     // other samples: a refused load must have left every slot free
            const bool fits = p.applyZoneEdits (fitRows, fitLines) && p.zoneList().size() == (size_t) free && p.missingZoneSamples() == free;
            juce::String full;
            const auto* real = ens->samples.empty() ? nullptr : &ens->samples[0];
            const bool noRoom = real != nullptr && p.addZoneFromDisk (*ens, *real, full) < 0 && full.contains ("every zone slot");
            check (refused && fits && noRoom, "zone slots: " + juce::String (free + 1) + " outside samples are refused with nothing loaded, "
                                              + juce::String (free) + " fit, and then + ZONE IN LAYERS says: " + full);
        }
    }

    // 47. Outside samples are freed when nothing uses them. 200 rounds of: a sample that can't be read (it takes
    //     a slot while it is tried), a real one added and its add undone. Without freeing, the slots would run
    //     out after 125 rounds; with it, only KIT's 3 samples stay. A deleted outside zone keeps its sample while
    //     its delete can still be undone, and undoing it plays again.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        juce::String error;
        auto* akai = p.mount (fixtures.getChildFile ("akai_hd.iso"), error);
        auto* ens = p.mount (fixtures.getChildFile ("ensoniq.img"), error);
        const auto* kit = akai != nullptr ? akai->findProgram ("P:A/LIVE/KIT") : nullptr;
        if (kit == nullptr || ens == nullptr || ens->samples.empty() || ! p.loadProgram (*akai, *kit, error))
            check (false, "freeing outside samples: setup failed " + error);
        else
        {
            const int base = p.zoneSamplesLoaded();
            const size_t n = p.zoneList().size();
            int addedAll = 0, most = 0;
            for (int round = 0; round < 200; ++round)
            {
                disk::SampleInfo fake = ens->samples[0];
                fake.id = "/NOWHERE/" + juce::String (round);
                juce::String e1, e2;
                p.addZoneFromDisk (*ens, fake, e1);                             // refused: could not read it
                const auto& real = ens->samples[(size_t) round % ens->samples.size()];
                if (p.addZoneFromDisk (*ens, real, e2) >= 0) ++addedAll;
                most = juce::jmax (most, p.zoneSamplesLoaded());
                p.undo();
            }
            check (base == 3 && addedAll == 200 && p.zoneSamplesLoaded() == base && p.zoneList().size() == n && most <= base + 2,
                   "200 rounds of unreadable + added + undone outside samples: all 200 added, at most " + juce::String (most)
                       + " zone samples loaded at once, " + juce::String (p.zoneSamplesLoaded()) + " after (KIT's " + juce::String (base) + ")");

            juce::String e3;
            const int z = p.addZoneFromDisk (*ens, ens->samples[0], e3);
            auto y = p.zoneList()[(size_t) z];
            y.loKey = y.hiKey = 100;
            p.editZone (z, y);
            auto sounds = [&] (int note)
            {
                const auto r = render (p, 48000.0, 4800, { { 0, juce::MidiMessage::allSoundOff (1) }, { 0, on (note) }, { 4799, off (note) } });
                return peak (r, 0, 0, 0, 4800) > 1e-4f || peak (r, 0, 1, 0, 4800) > 1e-4f;
            };
            const bool plays = sounds (100);
            p.deleteZone (z);
            const bool kept = ! sounds (100) && p.zoneSamplesLoaded() == base + 1;           // its delete can be undone
            const bool back = p.undo() && sounds (100);
            for (int k = 0; k < 20; ++k) { auto w = p.zoneList()[0]; w.tune = k % 2; p.editZone (0, w); }   // 20 steps push the add out
            p.deleteZone (z);
            for (int k = 0; k < 20; ++k) { auto w = p.zoneList()[0]; w.tune = k % 2; p.editZone (0, w); }   // and the delete
            check (plays && kept && back && p.zoneSamplesLoaded() == base,
                   "a deleted outside zone keeps its sample while undo can bring it back (and plays again when it does); "
                   "once no undo step names it, it is freed: " + juce::String (p.zoneSamplesLoaded()) + " zone samples");
        }
    }

    // 50. Play mode, key follow and pan mode set on LAYERS, on a copy of STR LONG (a looped sample, 1002.7 Hz at
    //     key 100 with tune -40). Held: as the sample it loops on, NO LOOP stops at the sample's end. Released (a
    //     4 s release): as the sample it loops through the release, LOOP UNTIL RELEASE runs off its end. Released
    //     with a 10 ms release: PLAY TO THE END rings on, as the sample is cut. Key follow 50 %: four keys up is
    //     two semitones; 0 (and fixed pitch) is the same pitch on every key. ALTERNATE L / R: left, right, left.
    //     Saved with the session (fields 13-16); the + / - buttons set them.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));
        setParam (p, "mode", 1.0f);
        juce::String error;
        auto* akai = p.mount (fixtures.getChildFile ("akai_hd.iso"), error);
        const auto* kit = akai != nullptr ? akai->findProgram ("P:A/LIVE/KIT") : nullptr;
        int str = -1;
        if (kit != nullptr && p.loadProgram (*akai, *kit, error))
            for (int i = 0; i < (int) p.zoneList().size(); ++i) if (p.zoneSource (i).name == "STR LONG") str = i;
        if (str < 0) check (false, "zone settings test: setup failed " + error);
        else
        {
            const int a = p.addZone (str);
            auto set = [&] (std::function<void (disk::Zone&)> f)
            {
                auto z = p.zoneList()[(size_t) a];
                z.loKey = 96; z.hiKey = 104; z.tune = -40.0; z.playMode = 0; z.keyTrack = 1.0; z.fixedPitch = false; z.panMode = 0;
                f (z);
                p.editZone (a, z);
            };
            auto play = [&] (int note, int offAt, int total)
            {
                std::vector<std::pair<int, juce::MidiMessage>> ev { { 0, juce::MidiMessage::allSoundOff (1) }, { 0, on (note) } };
                if (offAt >= 0) ev.push_back ({ offAt, off (note) });
                return render (p, 48000.0, total, ev);
            };
            auto level = [&] (const Run& r, int from, int to) { return peak (r, 0, 0, from, to) + peak (r, 0, 1, from, to); };
            const int len = (int) std::ceil (p.zoneSource (a).audio.getNumSamples() * 48000.0 / p.zoneSource (a).rate);

            set ([] (disk::Zone&) {});
            const float heldLoop = level (play (100, -1, len * 3), len * 2, len * 3);
            set ([] (disk::Zone& z) { z.playMode = 3; });
            const float heldNoLoop = level (play (100, -1, len * 3), len * 2, len * 3);
            setParam (p, "release", 4.0f);
            set ([] (disk::Zone&) {});
            const float relLoop = level (play (100, 500, len * 3), len * 2, len * 3);
            set ([] (disk::Zone& z) { z.playMode = 2; });
            const float relRunOff = level (play (100, 500, len * 3), len * 2, len * 3);
            setParam (p, "release", 0.01f);
            set ([] (disk::Zone&) {});
            const float cut = level (play (100, 500, len), 2000, 3000);
            set ([] (disk::Zone& z) { z.playMode = 4; z.keyTrack = 1.0; });
            const float toEnd = level (play (100, 500, len), 2000, 3000);
            setParam (p, "release", 0.15f);
            check (heldLoop > 0.01f && heldNoLoop < 1e-4f && relLoop > 0.01f && relRunOff < 1e-4f && cut < 1e-3f && toEnd > 0.01f,
                   "play modes from LAYERS: held, as the sample " + juce::String (heldLoop, 3) + " / no loop " + juce::String (heldNoLoop, 5)
                       + "; long release, as the sample " + juce::String (relLoop, 3) + " / loop until release " + juce::String (relRunOff, 5)
                       + "; short release, as the sample " + juce::String (cut, 5) + " / play to the end " + juce::String (toEnd, 3));

            auto hz = [&] (int note) { return frequency (play (note, -1, 12000), 300, 11000, 48000.0); };
            set ([] (disk::Zone& z) { z.keyTrack = 0.5; });
            const double half = hz (104) / hz (100);
            set ([] (disk::Zone& z) { z.keyTrack = 0.0; });
            const double none = hz (104) / hz (100);
            set ([] (disk::Zone& z) { z.fixedPitch = true; });
            const double fixed = hz (104) / hz (100);
            set ([] (disk::Zone&) {});
            const double full = hz (104) / hz (100);
            check (std::abs (half / std::pow (2.0, 2.0 / 12) - 1.0) < 0.004 && std::abs (none - 1.0) < 0.004 && std::abs (fixed - 1.0) < 0.004
                       && std::abs (full / std::pow (2.0, 4.0 / 12) - 1.0) < 0.004,
                   "key follow from LAYERS, four keys up: 50 % " + juce::String (half, 4) + " (2 semitones), 0 " + juce::String (none, 4)
                       + ", fixed pitch " + juce::String (fixed, 4) + ", 100 % " + juce::String (full, 4) + " (4 semitones)");

            set ([] (disk::Zone& z) { z.panMode = 4; });
            juce::String sides;
            for (int h = 0; h < 3; ++h)
            {
                const auto r = play (100, -1, 4800);
                const float l = peak (r, 0, 0, 500, 4800), rr = peak (r, 0, 1, 500, 4800);
                sides << (l > 4.0f * rr ? "L" : rr > 4.0f * l ? "R" : "C");
            }
            check (sides == "LRL", "pan mode ALTERNATE L / R from LAYERS: three hits " + sides);

            set ([] (disk::Zone& z) { z.playMode = 3; z.keyTrack = 0.5; z.panMode = 1; z.fixedPitch = true; });
            juce::MemoryBlock st;
            p.getStateInformation (st);
            Sector9Processor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            const auto& qz = q.zoneList()[(size_t) a];
            check (qz.playMode == 3 && std::abs (qz.keyTrack - 0.5) < 1e-9 && qz.panMode == 1 && qz.fixedPitch
                       && p.zoneEditsText().contains (",3,0.5000,1,1"),
                   "play mode, key follow, pan mode and fixed pitch are saved with the session");

            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            auto* e = dynamic_cast<Sector9Editor*> (ed.get());
            bool clicked = false;
            if (e != nullptr)
            {
                e->setSize (Sector9Editor::designW, Sector9Editor::designH);
                e->setVisible (true);
                e->showPage (6);
                e->layersAddChosen (1);                                     // a copy of zone 1, selected
                const int sel = e->layersSelected();
                auto z = p.zoneList()[(size_t) sel];
                z.playMode = 0; z.keyTrack = 1.0; z.fixedPitch = false; z.panMode = 0;
                p.editZone (sel, z);
                clicked = press (e, buttonNamed (e, "+", 13)) && p.zoneList()[(size_t) sel].playMode == 1
                          && press (e, buttonNamed (e, "-", 14)) && std::abs (p.zoneList()[(size_t) sel].keyTrack - 0.875) < 1e-9
                          && press (e, buttonNamed (e, "+", 15)) && p.zoneList()[(size_t) sel].panMode == 1;
                z = p.zoneList()[(size_t) sel];
                z.fixedPitch = true;
                p.editZone (sel, z);
                clicked = clicked && press (e, buttonNamed (e, "+", 14)) && ! p.zoneList()[(size_t) sel].fixedPitch
                          && std::abs (p.zoneList()[(size_t) sel].keyTrack - 0.125) < 1e-9;
            }
            check (clicked, "LAYERS: PLAY MODE +, KEY FOLLOW - (100 % to 87.5 %), PAN MODE +; KEY FOLLOW + on a fixed-pitch zone starts from 0");
        }
    }

    // 53. A zone's level goes up to +18.75 dB, the most an S900 program asks for, and no further; a saved
    //     session keeps it, and the zone plays louder than the old +12 dB limit let it (at a quiet level, so the
    //     output stays clean). STR LONG on KIT, widened to key 70 and played at 65 (as test 44 does).
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        setParam (p, "machine", (float) machineIndex ("Clean 32F"));             // no machine colour on the measure
        setParam (p, "mode", 1.0f);                                                // keys play the program
        juce::String error;
        auto* img = p.mount (fixtures.getChildFile ("akai_hd.iso"), error);
        const auto* kit = img != nullptr ? img->findProgram ("P:A/LIVE/KIT") : nullptr;
        if (kit == nullptr || ! p.loadProgram (*img, *kit, error)) check (false, "level test: KIT did not load " + error);
        else
        {
            int str = -1;
            for (int i = 0; i < (int) p.zoneList().size(); ++i) if (p.zoneList()[(size_t) i].sampleId.endsWith ("STR LONG")) str = i;
            auto key = [] (int note) { return std::vector<std::pair<int, juce::MidiMessage>> { { 0, juce::MidiMessage::noteOn (1, note, (juce::uint8) 100) } }; };
            auto z = p.zoneList()[(size_t) str];
            const int note = 65;
            auto peakAt = [&] (float level)
            {
                auto y = p.zoneList()[(size_t) str];
                y.level = level;
                y.hiKey = 70;
                p.editZone (str, y);
                return peak (render (p, 48000.0, 9600, key (note)), 0, 0, 2000, 9600);
            };
            const float quiet = peakAt (0.5f), loud = peakAt (0.5f * disk::maxZoneLevel);   // 4.33: past the old limit of 4
            z.level = 100.0f;
            z.hiKey = 70;
            p.editZone (str, z);
            const bool held = std::abs (p.zoneList()[(size_t) str].level - disk::maxZoneLevel) < 1e-5f;
            juce::MemoryBlock st;
            p.getStateInformation (st);
            Sector9Processor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            const bool kept = (int) q.zoneList().size() > str && std::abs (q.zoneList()[(size_t) str].level - disk::maxZoneLevel) < 1e-5f;
            const float ratioDb = juce::Decibels::gainToDecibels (loud / juce::jmax (1e-9f, quiet));
            check (held && kept && std::abs (ratioDb - 18.75f) < 0.5f,
                   "zone level: up to +18.75 dB and no further (asked +40 dB, got " + juce::String (juce::Decibels::gainToDecibels (p.zoneList()[(size_t) str].level), 2)
                       + "), kept by a saved session; 18.75 dB louder plays " + juce::String (ratioDb, 2) + " dB louder (peaks "
                       + juce::String (quiet, 6) + " / " + juce::String (loud, 6) + ", key " + juce::String (note) + " in "
                       + juce::String (z.loKey) + "-" + juce::String (z.hiKey) + " vel " + juce::String (z.loVel) + "-" + juce::String (z.hiVel) + ")");
        }
    }
}
