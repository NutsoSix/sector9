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
            // What a version didn't save is compared without: pad names before 4, mounted disks before 7, zones
            // from outside the program (the "x" rows and their samples) before 8, round-robin groups before 9,
            // velocity fades before 10, play mode, key follow, pan mode and fixed pitch before 11.
            auto older = [version] (const juce::ValueTree& from) { auto v = from.createCopy();      // a ValueTree copy shares its data: copy deep
                if (version < 4) for (int k = 0; k < Sector9Processor::numPads; ++k) v.removeProperty ("name" + juce::String (k), nullptr);
                if (version < 7) v.removeProperty ("mounts", nullptr);
                if (version < 8)
                {
                    v.removeProperty ("programsamples", nullptr);
                    juce::StringArray rows;
                    for (auto& r : juce::StringArray::fromTokens (v.getProperty ("programzones").toString(), ";", {}))
                        if (! r.startsWith ("x")) rows.add (r);
                    v.setProperty ("programzones", rows.joinIntoString (";"), nullptr);
                }
                if (version < 11)                                   // play mode, key follow, pan mode, fixed pitch: fields 13-16
                {
                    juce::StringArray rows;
                    for (auto r : juce::StringArray::fromTokens (v.getProperty ("programzones").toString(), ";", {}))
                    {
                        auto f = juce::StringArray::fromTokens (r, ",", {});
                        while (f.size() > 12) f.remove (f.size() - 1);
                        rows.add (f.joinIntoString (","));
                    }
                    v.setProperty ("programzones", rows.joinIntoString (";"), nullptr);
                }
                if (version < 10)                                   // velocity fades: the eleventh and twelfth fields
                {
                    juce::StringArray rows;
                    for (auto r : juce::StringArray::fromTokens (v.getProperty ("programzones").toString(), ";", {}))
                    {
                        auto f = juce::StringArray::fromTokens (r, ",", {});
                        while (f.size() > 10) f.remove (f.size() - 1);
                        rows.add (f.joinIntoString (","));
                    }
                    v.setProperty ("programzones", rows.joinIntoString (";"), nullptr);
                }
                if (version < 9)                                    // round-robin groups: the tenth field of each zone
                {
                    juce::StringArray rows;
                    for (auto r : juce::StringArray::fromTokens (v.getProperty ("programzones").toString(), ";", {}))
                    {
                        auto f = juce::StringArray::fromTokens (r, ",", {});
                        if (f.size() == 10) f.set (9, "0");
                        rows.add (f.joinIntoString (","));
                    }
                    v.setProperty ("programzones", rows.joinIntoString (";"), nullptr);
                }
                return v; };
            check (read && earlier.loadedSessionVersion() == version && earlier.missingCount() == 0
                       && older (tree (earlier)).isEquivalentTo (older (b)),
                   "a session saved by version " + juce::String (version) + " (" + file.getFileName() + ") loads to the state the same steps build now");
        }
        Sector9Processor old;
        setParam (old, "macro2", 0.7f);                            // newer than the v1 session: must go back to 0
        load (old, withFixtures (sessions.getChildFile ("session_v1.xml").loadFileAsString()));
        check (old.params.getRawParameterValue ("macro2")->load() == 0.0f,
               "a parameter newer than the session goes to its default, not the value the instance had");
        check (old.padSource (0).loopStart == 100 && old.padSource (2).origin.endsWith ("#1250-2500") && old.programEdited()
                   && old.zoneList().size() + 1 == now.zoneList().size() && old.ccFor ("machine").isNotEmpty()   // + the outside zone (v8)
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

    // 40. Mounted disks. A disk mounted by hand is saved with the session and mounted again on load; a disk from
    //     a PREFS crate folder is not saved (the preferences bring it). A saved disk not found on load is kept,
    //     saved again, and mounted by relink. Crate folders mount when the window first opens even when the
    //     session has already mounted disks for its pads (the bug seen in a host), and only once per instance.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        const auto tmp = juce::File::createTempFile ("mounts");
        tmp.createDirectory();
        auto has = [] (const Sector9Processor& x, const juce::String& name, int crate = -1)
        {
            for (auto& m : x.mounted())
                if (m.file.getFileName() == name && (crate < 0 || m.fromCrate == (crate == 1))) return true;
            return false;
        };
        auto state = [] (Sector9Processor& x) { juce::MemoryBlock st; x.getStateInformation (st); return st; };
        auto reopen = [] (Sector9Processor& x, const juce::MemoryBlock& st) { x.setStateInformation (st.getData(), (int) st.getSize()); };
        juce::String error;
        Sector9Processor a;
        a.mount (fixtures.getChildFile ("ensoniq.img"), error);
        a.mountAsync ({ fixtures.getChildFile ("roland_cd.iso").getFullPathName() }, nullptr, true);
        const bool crateIn = waitFor ([&] { return a.mounted().size() == 2; });
        Sector9Processor b;
        reopen (b, state (a));
        const bool saved = crateIn && b.mounted().size() == 1 && has (b, "ensoniq.img", 0) && b.missingDisks().isEmpty();

        auto xml = juce::AudioProcessor::getXmlFromBinary (state (a).getData(), (int) state (a).getSize());
        auto v = juce::ValueTree::fromXml (*xml);
        v.setProperty ("mounts", tmp.getChildFile ("gone").getChildFile ("ensoniq.img").getFullPathName(), nullptr);
        juce::MemoryBlock lostState;
        juce::AudioProcessor::copyXmlToBinary (*v.createXml(), lostState);
        Sector9Processor c;
        reopen (c, lostState);
        Sector9Processor d;
        reopen (d, state (c));                                                     // saved again while missing
        tmp.getChildFile ("found").createDirectory();
        fixtures.getChildFile ("ensoniq.img").copyFileTo (tmp.getChildFile ("found").getChildFile ("ensoniq.img"));
        d.relink (tmp.getChildFile ("found"));
        const bool missing = c.mounted().empty() && c.missingDisks().size() == 1 && d.missingDisks().isEmpty() && has (d, "ensoniq.img", 0);

        const auto crate = tmp.getChildFile ("crate");
        crate.createDirectory();
        fixtures.getChildFile ("roland_cd.iso").copyFileTo (crate.getChildFile ("roland_cd.iso"));
        Prefs::get().setCrateFolders ({ crate.getFullPathName() });
        Prefs::get().setMountCratesOnOpen (true);
        Sector9Processor e;
        e.mount (fixtures.getChildFile ("akai_hd.iso"), error);                    // as a session's pad would
        bool crates = false, once = false;
        {
            std::unique_ptr<juce::AudioProcessorEditor> ed (e.createEditor());
            crates = waitFor ([&] { return has (e, "roland_cd.iso", 1); }) && e.mounted().size() == 2;
        }
        e.unmount (crate.getChildFile ("roland_cd.iso"));
        {
            std::unique_ptr<juce::AudioProcessorEditor> ed (e.createEditor());
            waitFor ([] { return false; }, 300);
            once = ! has (e, "roland_cd.iso");
        }
        Prefs::get().setCrateFolders ({});
        {
            // The crate scan: images in the folder and one level of subfolders (not deeper, not other files).
            const auto c2 = tmp.getChildFile ("crate2");
            c2.getChildFile ("sub").getChildFile ("deeper").createDirectory();
            fixtures.getChildFile ("ensoniq.img").copyFileTo (c2.getChildFile ("top.img"));
            fixtures.getChildFile ("ensoniq.img").copyFileTo (c2.getChildFile ("sub").getChildFile ("one.img"));
            fixtures.getChildFile ("ensoniq.img").copyFileTo (c2.getChildFile ("sub").getChildFile ("deeper").getChildFile ("two.img"));
            c2.getChildFile ("notes.txt").replaceWithText ("x");
            auto found = Sector9Processor::imagesIn ({ c2.getFullPathName() }, { ".img" });
            juce::StringArray names;
            for (auto& f : found) names.add (juce::File (f).getFileName());
            names.sort (true);
            Sector9Processor f;
            int mountedN = -1;
            f.mountFoldersAsync ({ c2.getFullPathName() }, { ".img" }, [&] (int m, juce::StringArray) { mountedN = m; }, true);
            const bool waited = waitFor ([&] { return mountedN >= 0; });
            int again = -1;                                                     // a rescan reads nothing already mounted
            f.mountFoldersAsync ({ c2.getFullPathName() }, { ".img" }, [&] (int m, juce::StringArray) { again = m; }, true);
            waitFor ([&] { return again >= 0; });
            check (names.joinIntoString (",") == "one.img,top.img" && waited && mountedN == 2 && again == 0 && f.mounted().size() == 2
                       && f.mounted()[0].fromCrate,
                   "crate scan on the disk thread: images in the folder and one level down (" + names.joinIntoString (",")
                       + "), mounted as crate disks; a rescan reads nothing already mounted");
        }
        check (saved && missing && crates && once,
               "mounted disks: one mounted by hand comes back with the session, a crate disk is not saved; a missing one is kept "
               "and relinked; crates mount on opening although the session mounted disks, once per instance");
        tmp.deleteRecursively();
    }

    // 51. Preferences share their file with the standalone app (its audio and MIDI setup, window position):
    //     what SECTOR-9 saves or resets leaves those as they are, also the nested <DEVICESETUP>, and keeps
    //     what the app wrote after SECTOR-9 read the file. Then the test's own preferences file again.
    {
        const auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector9-tests-shared.settings");
        f.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<PROPERTIES>\n"
                           "  <VALUE name=\"startMachine\" val=\"4\"/>\n  <VALUE name=\"windowX\" val=\"640\"/>\n"
                           "  <VALUE name=\"audioSetup\">\n    <DEVICESETUP deviceType=\"ASIO\" audioDeviceRate=\"48000.0\">\n"
                           "      <MIDIINPUT name=\"Keys\" identifier=\"a&amp;b\"/>\n    </DEVICESETUP>\n  </VALUE>\n</PROPERTIES>\n");
        Prefs::useFile (f);
        const bool read = Prefs::get().startMachine() == 4;
        // The app saves its window position after SECTOR-9 read the file.
        f.replaceWithText (f.loadFileAsString().replace ("val=\"640\"", "val=\"700\""));
        Prefs::get().setAutoAudition (true);
        auto xml = juce::parseXML (f);
        auto value = [&] (const char* name) -> juce::XmlElement* { if (xml != nullptr) for (auto* e : xml->getChildWithTagNameIterator ("VALUE"))
                                                                       if (e->getStringAttribute ("name") == name) return e; return nullptr; };
        auto* setup = value ("audioSetup") != nullptr ? value ("audioSetup")->getChildByName ("DEVICESETUP") : nullptr;
        const bool kept = setup != nullptr && setup->getStringAttribute ("deviceType") == "ASIO"
                          && setup->getChildByName ("MIDIINPUT") != nullptr && setup->getChildByName ("MIDIINPUT")->getStringAttribute ("identifier") == "a&b"
                          && value ("windowX") != nullptr && value ("windowX")->getStringAttribute ("val") == "700"
                          && value ("autoAudition") != nullptr && value ("autoAudition")->getStringAttribute ("val") == "1";
        Prefs::get().reset();
        xml = juce::parseXML (f);
        const bool reset = value ("startMachine") == nullptr && value ("autoAudition") == nullptr && value ("windowX") != nullptr
                           && value ("audioSetup") != nullptr && value ("audioSetup")->getChildByName ("DEVICESETUP") != nullptr
                           && Prefs::get().startMachine() == -1 && ! Prefs::get().autoAudition();
        check (read && kept && reset, "preferences share the standalone app's file: a save keeps its audio setup (nested XML) and what it "
                                      "wrote since; RESET clears only SECTOR-9's own");
        f.deleteFile();
        useTestPrefs();
    }

    // 52. The disks of an S-7xx floppy set list the whole set each, so the library lists it once: a folder with
    //     both, or both mounted by hand, gives one entry; asking for the other disk (a session saved from it)
    //     gives that entry's image, whose sample ids are the same. Disk 2 alone elsewhere is its own entry.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        const auto tmp = juce::File::createTempFile ("set");
        tmp.getChildFile ("both").createDirectory();
        tmp.getChildFile ("alone").createDirectory();
        for (auto* n : { "roland_set_1.out", "roland_set_2.out" }) fixtures.getChildFile (n).copyFileTo (tmp.getChildFile ("both").getChildFile (n));
        fixtures.getChildFile ("roland_set_2.out").copyFileTo (tmp.getChildFile ("alone").getChildFile ("roland_set_2.out"));
        Sector9Processor a;
        int n = -1;
        a.mountFoldersAsync ({ tmp.getChildFile ("both").getFullPathName() }, { ".out" }, [&] (int m, juce::StringArray) { n = m; }, true);
        bool scanned = waitFor ([&] { return n >= 0; }) && n == 2 && a.mounted().size() == 1;
        int again = -1;                                                         // a rescan reads neither disk again
        a.mountFoldersAsync ({ tmp.getChildFile ("both").getFullPathName() }, { ".out" }, [&] (int m, juce::StringArray) { again = m; }, true);
        scanned = scanned && waitFor ([&] { return again >= 0; }) && again == 0;
        juce::String error;
        Sector9Processor b;
        auto* one = b.mount (tmp.getChildFile ("both").getChildFile ("roland_set_1.out"), error);
        auto* two = b.mount (tmp.getChildFile ("both").getChildFile ("roland_set_2.out"), error);
        const bool byHand = one != nullptr && one == two && b.mounted().size() == 1 && two->find ("0000") != nullptr;
        auto* lone = b.mount (tmp.getChildFile ("alone").getChildFile ("roland_set_2.out"), error);
        const bool alone = lone != nullptr && lone != one && b.mounted().size() == 2 && lone->find ("0000") == nullptr;
        check (scanned && byHand && alone, "an S-7xx floppy set is listed once whichever of its disks are mounted; the other disk "
                                           "resolves to it; disk 2 alone in another folder is listed by itself");
        tmp.deleteRecursively();
    }
}
