// Engine tests: saved state, moved files and relink, sessions from earlier versions.
#include "TestHelpers.h"

void testSession (int argc, char** argv)
{
    juce::ignoreUnused (argc, argv);
    // 9. Session state: parameters and WAV pads come back.
    {
        auto wavFile = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector9_test_pad.wav");
        {
            auto src = sine (441.0, 44100.0, 0.25);
            juce::WavAudioFormat wav;
            wavFile.deleteFile();
            auto* os = wavFile.createOutputStream().release();
            JUCE_BEGIN_IGNORE_DEPRECATION_WARNINGS
            std::unique_ptr<juce::AudioFormatWriter> w (os != nullptr ? wav.createWriterFor (os, 44100.0, 1, 16, {}, 0) : nullptr);
            JUCE_END_IGNORE_DEPRECATION_WARNINGS
            if (w == nullptr) { check (false, "could not write the test WAV"); return; }      // ends this area; the failure is counted
            w->writeFromAudioSampleBuffer (src.audio, 0, src.audio.getNumSamples());
        }
        juce::MemoryBlock state;
        {
            Sector9Processor a;
            setParam (a, "machine", (float) machineIndex ("Ensoniq EPS"));
            a.loadPad (5, wavFile);
            a.getStateInformation (state);
        }
        Sector9Processor b;
        b.setStateInformation (state.getData(), (int) state.getSize());
        check ((int) b.params.getRawParameterValue ("machine")->load() == machineIndex ("Ensoniq EPS")
                 && b.padSource (5).audio.getNumSamples() == 11025, "session restores machine and pad 6");
        wavFile.deleteFile();
    }

    // 23. Moved files: pads come back MISSING, keep their references through a save, and relink.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector9_relink");
        tmp.deleteRecursively();
        auto oldDir = tmp.getChildFile ("old").getChildFile ("kit"), newDir = tmp.getChildFile ("moved").getChildFile ("library").getChildFile ("kit");
        oldDir.createDirectory();
        fixtures.getChildFile ("akai_hd.iso").copyFileTo (oldDir.getChildFile ("akai_hd.iso"));
        auto wavFile = oldDir.getChildFile ("break.wav");
        {
            auto src = sine (441.0, 44100.0, 1.0);
            juce::WavAudioFormat wav;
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
            a.chopToPads (a.padSource (0), chop::grid (44100, 4), 1);                 // pads 2-5: slices
            juce::String error;
            auto* img = a.mount (oldDir.getChildFile ("akai_hd.iso"), error);
            a.loadFromDisk (6, *img, img->samples[0], error);                          // pad 7: disk sample
            a.setLoop (2, 100, 4000, 1);
            a.getStateInformation (state);
        }
        tmp.getChildFile ("moved").createDirectory();
        check (tmp.getChildFile ("old").moveFileTo (tmp.getChildFile ("moved").getChildFile ("library")) && ! oldDir.exists(), "test setup: kit folder moved");
        juce::MemoryBlock again;
        {
            Sector9Processor b;
            b.setStateInformation (state.getData(), (int) state.getSize());
            check (b.missingCount() == 6 && b.padSource (2).empty() && b.missingOrigin (2).endsWith ("#11025-22050"),
                   "after moving the folder, 6 pads come back missing with their references: " + juce::String (b.missingCount()));
            b.getStateInformation (again);                                             // saving now must not lose them
        }
        Sector9Processor c;
        c.setStateInformation (again.getData(), (int) again.getSize());
        const int back = c.relink (tmp.getChildFile ("moved"));
        check (back == 6 && c.missingCount() == 0 && c.padSource (2).audio.getNumSamples() == 11025 && c.padSource (2).loopType == 1
                 && c.padSource (2).loopStart == 100 && ! c.padSource (6).empty() && c.padSource (6).origin.startsWith (newDir.getFullPathName()),
               "a save keeps missing pads; relink finds all 6 (WAV, slices with their loop edit, disk sample): " + juce::String (back));
        tmp.deleteRecursively();
    }

    // 33. Sessions from the previous version. Tests/sessions/session_v1.xml was saved by the version before
    //     sessions had a number (commit 4335193, fixture paths as $FIXTURES). It must load to the same state
    //     the same steps build now; a session from a newer version loads what this one knows.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        const auto sessions = juce::File (__FILE__).getSiblingFile ("sessions");
        auto withFixtures = [&] (juce::String text)
        {
            const auto dir = fixtures.getFullPathName() + juce::File::getSeparatorString();
            return text.replace ("$FIXTURES\\", dir).replace ("$FIXTURES/", dir);
        };
        auto load = [] (Sector9Processor& x, const juce::String& xmlText)
        {
            auto xml = juce::parseXML (xmlText);
            if (xml == nullptr) return false;
            juce::MemoryBlock st;
            juce::AudioProcessor::copyXmlToBinary (*xml, st);
            x.setStateInformation (st.getData(), (int) st.getSize());
            return true;
        };
        Sector9Processor now;
        buildSession (now, fixtures);
        auto tree = [&] (Sector9Processor& x)                     // the saved state, without its version number
        {
            auto v = juce::ValueTree::fromXml (sessionXml (x, fixtures));
            v.removeProperty ("version", nullptr);
            return v;
        };
        const auto b = tree (now);
        for (int version = 1; version < Sector9Processor::sessionVersion; ++version)
        {
            const auto file = sessions.getChildFile ("session_v" + juce::String (version) + ".xml");
            Sector9Processor earlier;
            const bool read = file.existsAsFile() && load (earlier, withFixtures (file.loadFileAsString()));
            // Before version 4 pad names weren't saved: compare without them.
            auto withoutNames = [] (const juce::ValueTree& from) { auto v = from.createCopy();      // a ValueTree copy shares its data: copy deep
                for (int k = 0; k < Sector9Processor::numPads; ++k) v.removeProperty ("name" + juce::String (k), nullptr); return v; };
            check (read && earlier.loadedSessionVersion() == version && earlier.missingCount() == 0
                       && (version >= 4 ? tree (earlier) : withoutNames (tree (earlier))).isEquivalentTo (version >= 4 ? b : withoutNames (b)),
                   "a session saved by version " + juce::String (version) + " (" + file.getFileName() + ") loads to the state the same steps build now");
        }
        Sector9Processor old;
        setParam (old, "macro2", 0.7f);                            // newer than the v1 session: must go back to 0
        load (old, withFixtures (sessions.getChildFile ("session_v1.xml").loadFileAsString()));
        check (old.params.getRawParameterValue ("macro2")->load() == 0.0f,
               "a parameter newer than the session goes to its default, not the value the instance had");
        check (old.padSource (0).loopStart == 100 && old.padSource (2).origin.endsWith ("#1250-2500") && old.programEdited()
                   && old.zoneList().size() == now.zoneList().size() && old.ccFor ("machine").isNotEmpty()
                   && old.padMod (0).steps.load() == 0x0F0F && (int) old.params.getRawParameterValue ("machine")->load() == machineIndex ("Akai S950"),
               "v1 session: loop edit, slices, program zone edits, MIDI map, MOD and machine all came back");
        const auto saved = sessionXml (old, fixtures);
        check (saved.contains ("version=\"" + juce::String (Sector9Processor::sessionVersion) + "\""), "sessions are now saved with their version");
        {
            // Pad names: a slice keeps its number after reopening ("STR LONG S02", not "STR LONG 1250-2500"), also when
            // its disk was missing on reopen and found again by relink, and is saved again while it is missing.
            juce::MemoryBlock st;
            now.getStateInformation (st);
            Sector9Processor again;
            again.setStateInformation (st.getData(), (int) st.getSize());
            const auto tmp = juce::File::createTempFile ("names");
            tmp.createDirectory();
            fixtures.getChildFile ("akai_hd.iso").copyFileTo (tmp.getChildFile ("akai_hd.iso"));
            auto xml = juce::AudioProcessor::getXmlFromBinary (st.getData(), (int) st.getSize());
            auto v = juce::ValueTree::fromXml (*xml);
            for (int k = 0; k < Sector9Processor::numPads; ++k)                     // the disk is somewhere else now
            {
                const auto o = v.getProperty ("pad" + juce::String (k)).toString();
                if (o.isNotEmpty()) v.setProperty ("pad" + juce::String (k), o.replace (fixtures.getFullPathName(), tmp.getChildFile ("gone").getFullPathName()), nullptr);
            }
            v.setProperty ("program", "", nullptr);
            juce::MemoryBlock st2;
            juce::AudioProcessor::copyXmlToBinary (*v.createXml(), st2);
            Sector9Processor lost;
            lost.setStateInformation (st2.getData(), (int) st2.getSize());
            juce::MemoryBlock st3;
            lost.getStateInformation (st3);                                       // saved while missing
            Sector9Processor lost2;
            lost2.setStateInformation (st3.getData(), (int) st3.getSize());
            const int back = lost2.relink (tmp);
            check (again.padSource (2).name == now.padSource (2).name && now.padSource (2).name.endsWith ("S02")
                       && lost.missingCount() == 5 && back == 5 && lost2.padSource (2).name == now.padSource (2).name,
                   "pad names are saved: a slice reopens as " + again.padSource (2).name + ", also after relinking a missing disk ("
                       + lost2.padSource (2).name + ")");
            tmp.deleteRecursively();
        }
        auto future = sessionXml (now, fixtures).replace ("version=\"" + juce::String (Sector9Processor::sessionVersion) + "\"",
                                                          "version=\"99\" somethingnew=\"x\"");
        Sector9Processor next;
        const bool loaded = load (next, withFixtures (future));
        auto nextTree = tree (next);
        const bool kept = nextTree.getProperty ("somethingnew").toString() == "x";      // saving again doesn't lose it
        nextTree.removeProperty ("somethingnew", nullptr);
        check (loaded && next.loadedSessionVersion() == 99 && next.missingCount() == 0 && kept && nextTree.isEquivalentTo (b),
               "a session from a newer version loads what this version knows and keeps what it doesn't");
    }
}
