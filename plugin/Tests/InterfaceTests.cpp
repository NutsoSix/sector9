// Engine tests: the editor driven by mouse; page snapshots.
#include "TestHelpers.h"


// Renders ENGINE and LIBRARY with fixture disks mounted, so the interface can be looked at.
int snapshots (const juce::File& fixtures, const juce::File& outDir)
{
    Sector9Processor p;
    juce::String error;
    for (auto name : { "akai_hd.iso", "ensoniq.img", "roland_cd.iso", "roland12.out" })
        if (p.mount (fixtures.getChildFile (name), error) == nullptr) { std::printf ("mount %s: %s\n", name, error.toRawUTF8()); return 1; }
    const auto& akai = *p.mounted()[0].image;
    p.loadFolderFromDisk (akai, akai.samples[0].folder, 0);
    p.loadFolderFromDisk (*p.mounted()[2].image, p.mounted()[2].image->samples[0].folder, 4);
    std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
    auto* e = dynamic_cast<Sector9Editor*> (ed.get());
    e->setSize (Sector9Editor::designW, Sector9Editor::designH);
    auto& st = e->state();
    st.pad = 4;
    st.image = p.mounted()[2].image.get();
    st.sampleId = st.image->samples[0].id;
    st.notify();
    // a two-second drum loop on pad 9 for the CHOP page
    {
        Sector9Processor::Source br;
        br.audio.setSize (1, 88200); br.audio.clear();
        juce::Random rnd (5);
        for (int k = 0; k < 8; ++k)
            for (int i = 0; i < 9000 && k * 11025 + i < 88200; ++i)
                br.audio.addSample (0, k * 11025 + i, (float) ((k % 2 ? 0.35 : 0.8) * std::exp (-i / (k % 2 ? 900.0 : 2500.0))
                                                            * (k % 2 ? rnd.nextFloat() - 0.5f : std::sin (pi2 * 55.0 * i / 44100.0))));
        br.rate = 44100.0; br.name = "BREAK 92"; br.origin = "break.wav";
        p.setPad (8, std::move (br));
    }
    outDir.createDirectory();
    const char* names[] = { "engine.png", "library.png", "chop.png", "print.png", "outputs.png", "prefs.png", "layers_empty.png", "", "", "stretch.png" };
    for (int page : { 0, 1, 2, 3, 4, 5, 6, 9 })
    {
        if (page == 2) { st.pad = 8; st.notify(); }
        if (page == 9) { st.pad = 8; st.notify(); }
        e->showPage (page);
        auto img = e->createComponentSnapshot (e->getLocalBounds(), true, 1.0f);
        juce::FileOutputStream os (outDir.getChildFile (names[page]));
        os.setPosition (0); os.truncate();
        juce::PNGImageFormat().writeImageToStream (img, os);
    }
    // a program selected and loaded: the library lists it, ENGINE names it under KEYS
    if (const auto* kit = akai.findProgram ("P:A/LIVE/KIT"))
    {
        juce::String err;
        p.loadProgram (akai, *kit, err);
        st.image = &akai; st.sampleId = {}; st.programId = kit->id;
        st.pad = (int) p.params.getRawParameterValue ("keyspad")->load() - 1;
        st.notify();
        for (auto [page, file] : { std::pair { 1, "library_program.png" }, { 0, "engine_program.png" }, { 6, "layers.png" } })
        {
            e->showPage (page);
            auto img = e->createComponentSnapshot (e->getLocalBounds(), true, 1.0f);
            juce::FileOutputStream os (outDir.getChildFile (file));
            os.setPosition (0); os.truncate();
            juce::PNGImageFormat().writeImageToStream (img, os);
        }
        // LAYERS with zone 1 (selected) and a copy taking turns (RR1 on the grid), zone 1 fading in with velocity
        const int c2 = p.addZone (0);
        for (int c : { 0, c2 })
        {
            auto z = p.zoneList()[(size_t) c];
            z.loKey = c == 0 ? 40 : 46; z.hiKey = z.loKey + 4; z.rrGroup = 1; z.velFade = c == 0 ? 1 : 0; z.fadeMid = 40;
            p.editZone (c, z);
        }
        e->showPage (0);
        e->showPage (6);
        {
            auto img = e->createComponentSnapshot (e->getLocalBounds(), true, 1.0f);
            juce::FileOutputStream os (outDir.getChildFile ("layers_rr.png"));
            os.setPosition (0); os.truncate();
            juce::PNGImageFormat().writeImageToStream (img, os);
        }
        p.revertProgram();
    }
    // LAYERS with a Roland performance: zones on two MIDI channels, the channel button and the CHANNEL row
    if (const auto* perf = p.mounted()[2].image->findProgram ("F:0"); perf != nullptr && p.loadProgram (*p.mounted()[2].image, *perf, error))
    {
        st.image = p.mounted()[2].image.get(); st.sampleId = {}; st.programId = perf->id;
        st.notify();
        e->showPage (1);
        {
            auto shot = e->createComponentSnapshot (e->getLocalBounds(), true, 1.0f);
            juce::FileOutputStream ls (outDir.getChildFile ("library_performance.png"));
            ls.setPosition (0); ls.truncate();
            juce::PNGImageFormat().writeImageToStream (shot, ls);
        }
        e->showPage (0);
        e->showPage (6);                                        // shown afresh: the page refits to the new program
        auto img = e->createComponentSnapshot (e->getLocalBounds(), true, 1.0f);
        juce::FileOutputStream os (outDir.getChildFile ("layers_performance.png"));
        os.setPosition (0); os.truncate();
        juce::PNGImageFormat().writeImageToStream (img, os);
        if (const auto* kit = akai.findProgram ("P:A/LIVE/KIT"); kit != nullptr) p.loadProgram (akai, *kit, error);   // as the pages after expect
    }
    // MIDI learn: OUTPUT follows CC 7, KEYS PAD waits for a controller (label and status bar say so)
    p.setMidiMap ("1:7=output;1:20=machine/rel64;1:22=mode/soft;1:23=" + Sector9Processor::padParam (st.pad, "out") + "/rel2c;1:24="
                  + Sector9Processor::padParam (st.pad, "choke"));
    p.learn ("keyspad");
    e->showPage (0);
    {
        auto img = e->createComponentSnapshot (e->getLocalBounds(), true, 1.0f);
        juce::FileOutputStream os (outDir.getChildFile ("engine_midilearn.png"));
        os.setPosition (0); os.truncate();
        juce::PNGImageFormat().writeImageToStream (img, os);
    }
    p.learn ({});
    // MOD: pad 1 with an LFO on pitch, steps on level
    {
        auto& m = p.padMod (st.pad);
        m.slots[0].src = (int) Sector9Processor::srcLfo; m.slots[0].dst = (int) Sector9Processor::dstPitch; m.slots[0].amount = 0.1f;
        m.slots[1].src = (int) Sector9Processor::srcStep; m.slots[1].dst = (int) Sector9Processor::dstLevel; m.slots[1].amount = -0.5f;
        m.lfoShape = 1; m.lfoSync = 3; m.steps = 0xB5AD;
        e->showPage (10);
        auto img = e->createComponentSnapshot (e->getLocalBounds(), true, 1.0f);
        juce::FileOutputStream os (outDir.getChildFile ("mod.png"));
        os.setPosition (0); os.truncate();
        juce::PNGImageFormat().writeImageToStream (img, os);
        p.setModText ({});
    }
    // PREAMP: DIODE at +12 dB
    {
        auto set = [&] (const char* id, float v) { auto* q = p.params.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); };
        set ("drive", 12.0f); set ("clip", 2.0f);
        set ("ref_on", 1.0f); set ("ref_wall", 100.0f);
        for (auto [page, file] : { std::pair { 7, "preamp.png" }, { 8, "dac.png" }, { 11, "refsys.png" } })
        {
            e->showPage (page);
            auto img = e->createComponentSnapshot (e->getLocalBounds(), true, 1.0f);
            juce::FileOutputStream os (outDir.getChildFile (file));
            os.setPosition (0); os.truncate();
            juce::PNGImageFormat().writeImageToStream (img, os);
        }
        set ("drive", 0.0f); set ("clip", 0.0f); set ("ref_on", 0.0f); set ("ref_wall", 50.0f);
    }
    std::printf ("snapshots written to %s\n", outDir.getFullPathName().toRawUTF8());
    return 0;
}

void testInterface (int argc, char** argv)
{
    juce::ignoreUnused (argc, argv);
    // 39. The interface, driven. LAYERS: dragging a zone's middle moves it by whole keys, dragging its right
    //     edge widens it, each drag is one undo step; DELETE, UNDO, the + step button and REVERT do what they
    //     say. MOD: a step button, FREE RUNNING, ON BAR, a source menu and a macro knob reach the engine.
    //     + ZONE: the menu the button opens is read and each kind of item picked (only drawing it on screen,
    //     which needs a real window, is skipped).
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        juce::String error;
        auto* img = p.mount (fixtures.getChildFile ("akai_hd.iso"), error);
        const auto* kit = img != nullptr ? img->findProgram ("P:A/LIVE/KIT") : nullptr;
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        auto* e = dynamic_cast<Sector9Editor*> (ed.get());
        if (kit == nullptr || e == nullptr || ! p.loadProgram (*img, *kit, error)) check (false, "interface test: setup failed " + error);
        else
        {
            e->setSize (Sector9Editor::designW, Sector9Editor::designH);
            e->setVisible (true);                                   // as a host window shows it
            e->showPage (6);
            const auto z0 = p.zoneList()[0];
            const auto box = e->layersZoneBox (0);
            const int keyW = box.getWidth() / (z0.hiKey - z0.loKey + 1);
            drag (e, box.getCentre(), box.getCentre() + juce::Point<int> (keyW * 3, 0));      // three keys right
            const auto moved = p.zoneList()[0];
            const bool move = keyW > 4 && moved.loKey == z0.loKey + 3 && moved.hiKey == z0.hiKey + 3 && moved.loVel == z0.loVel
                              && p.undoName() == "move zone 1";
            const auto b2 = e->layersZoneBox (0);
            drag (e, { b2.getRight() - 1, b2.getCentreY() }, { b2.getRight() - 1 + keyW * 2, b2.getCentreY() });   // right edge, two keys
            const auto wide = p.zoneList()[0];
            const bool edge = wide.loKey == moved.loKey && wide.hiKey == moved.hiKey + 2 && p.undoName() == "resize zone 1";
            const bool undone = p.undo() && p.zoneList()[0].hiKey == moved.hiKey && p.undo() && p.zoneList()[0].loKey == z0.loKey;
            check (move && edge && undone, "LAYERS by mouse: a drag moves zone 1 three keys (" + juce::String (moved.loKey) + "-" + juce::String (moved.hiKey)
                                               + "), its right edge widens it, each drag undoes in one step");
            const size_t n = p.zoneList().size();
            const bool del = press (e, buttonNamed (e, "DELETE")) && p.zoneList().size() == n - 1;
            const bool und = press (e, buttonNamed (e, "UNDO")) && p.zoneList().size() == n;
            const int lo = p.zoneList()[0].loKey;
            const bool plus = press (e, buttonNamed (e, "+")) && p.zoneList()[0].loKey == lo + 1;    // the first +: LO KEY
            const bool rev = press (e, buttonNamed (e, "REVERT TO DISK")) && ! p.programEdited();
            check (del && und && plus && rev, "LAYERS buttons by click: DELETE, UNDO, LO KEY +, REVERT TO DISK (each the topmost control at its centre)");

            {
                // + ZONE, through its menu: the items it offers, then each kind picked. The menu is the one the
                // button opens (built by the same function); only showing it on screen is skipped.
                drag (e, e->layersZoneBox (0).getCentre(), e->layersZoneBox (0).getCentre());          // select zone 1
                const auto menu = e->layersAddMenu();
                juce::StringArray top, samples;
                int copyId = 0;
                std::vector<int> sampleIds;
                for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                {
                    const auto& item = it.getItem();
                    top.add (item.text);
                    if (item.itemID == 1) copyId = 1;
                    if (item.subMenu != nullptr)
                        for (juce::PopupMenu::MenuItemIterator s (*item.subMenu); s.next();)
                        { samples.add (s.getItem().text); sampleIds.push_back (s.getItem().itemID); }
                }
                juce::StringArray distinct;
                for (int d = 0; d < p.diskZoneCount(); ++d) distinct.addIfNotAlreadyThere (p.diskZoneSource (d).name);
                const size_t zonesBefore = p.zoneList().size();
                const auto z1 = p.zoneList()[0];
                e->layersAddChosen (copyId);
                const auto copy = p.zoneList().back();
                const bool copied = copyId == 1 && p.zoneList().size() == zonesBefore + 1 && copy.loKey == z1.loKey && copy.hiKey == z1.hiKey
                                    && copy.loVel == z1.loVel && e->layersSelected() == (int) zonesBefore;
                bool each = ! sampleIds.empty();
                for (int id : sampleIds)
                {
                    const size_t before = p.zoneList().size();
                    e->layersAddChosen (id);
                    each = each && p.zoneList().size() == before + 1 && p.zoneSource ((int) before).name == p.diskZoneSource (id - 100).name;
                }
                const size_t after = p.zoneList().size();
                e->layersAddChosen (0);                                                              // dismissed
                check (top.size() == 3 && top[0].startsWith ("Copy of zone 1") && top[1] == "Zone for sample" && samples == distinct
                           && top[2].startsWith ("Sample from any disk")
                           && copied && each && p.zoneList().size() == after,
                       "+ ZONE menu: \"" + top[0] + "\" adds a copy of zone 1 and selects it; \"Zone for sample\" offers each of the program's "
                       + juce::String (samples.size()) + " samples once and adds a zone for the one picked; dismissing adds nothing");
                while (p.undoName() == "add zone") p.undo();
            }

            e->showPage (10);
            auto& m = p.padMod (e->state().pad);
            const bool step = press (e, buttonNamed (e, "3")) && ((m.steps.load() >> 2) & 1) == 1;
            const bool fr = press (e, buttonNamed (e, "FREE RUNNING")) && m.lfoFree.load() == 1;
            const bool bar = press (e, buttonNamed (e, "ON BAR")) && m.stepBar.load() == 1;
            std::vector<juce::ComboBox*> boxes;
            collect (e, e, boxes);
            bool src = false;
            if (! boxes.empty() && hittable (e, boxes[0]))
            {
                boxes[0]->setSelectedId (Sector9Processor::srcMacro1 + 1, juce::sendNotificationSync);
                src = m.slots[0].src.load() == Sector9Processor::srcMacro1;
            }
            std::vector<juce::Slider*> sliders;
            collect (e, e, sliders);
            juce::Slider* macro = nullptr;
            for (auto* s : sliders) if (s->getSliderStyle() == juce::Slider::RotaryVerticalDrag && macro == nullptr) macro = s;
            bool knob = false;
            if (macro != nullptr && hittable (e, macro))
            {
                macro->setValue (0.5, juce::sendNotificationSync);
                knob = std::abs (p.params.getRawParameterValue ("macro1")->load() - 0.5f) < 1e-3f;
            }
            check (step && fr && bar && src && knob, "MOD by click: step 3 on, FREE RUNNING, ON BAR, slot 1 source MACRO 1, the MACRO 1 knob at 50 %");
        }
    }

    // 39b. LAYERS and MIDI channels, by mouse, on the CMB:Split performance (kit on channel 1, strings on 2): the
    //      channel button steps ALL -> 1 -> 2 -> ALL; with channel 1 shown a drag on the strings zone does nothing;
    //      the CHANNEL row's + moves the strings zone to channel 3, which then plays there only and is saved.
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
        int strings = -1;
        if (perf != nullptr && e != nullptr && p.loadProgram (*img, *perf, error))
            for (size_t i = 0; i < p.zoneList().size(); ++i) if (p.zoneList()[i].channel == 2) strings = (int) i;
        if (strings < 0) check (false, "LAYERS channel test: setup failed " + error);
        else
        {
            e->setSize (Sector9Editor::designW, Sector9Editor::designH);
            e->setVisible (true);
            e->showPage (6);
            juce::String seen;
            for (int k = 0; k < 4; ++k)
            {
                auto* b = buttonNamed (e, k == 0 || k == 3 ? "ALL CHANNELS" : "CHANNEL " + juce::String (k));
                seen << (b != nullptr ? "y" : "n");
                if (k < 3) press (e, b);
            }
            press (e, buttonNamed (e, "ALL CHANNELS"));                           // channel 1 shown
            const auto before = p.zoneList()[(size_t) strings];
            const auto box = e->layersZoneBox (strings);
            drag (e, box.getCentre(), box.getCentre() + juce::Point<int> (60, 0));
            const bool ignored = p.zoneList()[(size_t) strings].loKey == before.loKey && p.undoName().isEmpty();
            press (e, buttonNamed (e, "CHANNEL 1"));                              // channel 2
            press (e, buttonNamed (e, "CHANNEL 2"));                              // all
            drag (e, box.getCentre(), box.getCentre());                           // select the strings zone
            const bool plus = press (e, buttonNamed (e, "+", 9)) && p.zoneList()[(size_t) strings].channel == 3;
            auto sounds = [&] (Sector9Processor& q, int ch, int note)
            {
                const auto r = render (q, 48000.0, 4800, { { 0, juce::MidiMessage::noteOn (ch, note, (juce::uint8) 100) },
                                                           { 4799, juce::MidiMessage::allNotesOff (ch) } });
                return peak (r, 0, 0, 0, 4800) > 1e-3f || peak (r, 0, 1, 0, 4800) > 1e-3f;
            };
            juce::MemoryBlock st;
            p.getStateInformation (st);
            Sector9Processor q;
            q.setStateInformation (st.getData(), (int) st.getSize());
            const bool saved = q.zoneList().size() > (size_t) strings && q.zoneList()[(size_t) strings].channel == 3
                               && sounds (q, 3, 72) && ! sounds (q, 2, 72);
            check (seen == "yyyy" && ignored && plus && saved,
                   "LAYERS by mouse: channel button ALL/1/2/ALL (" + seen + "), a zone of a hidden channel ignores drags, CHANNEL + moves "
                   "the strings to channel 3, which plays there after reopening the session");
        }
    }

    // 41. LIBRARY auto audition: with AUTO on, clicking a sample row plays it (heard from the processor), and so
    //     does selecting a row with the keys; with AUTO off a click only selects. The choice is a preference.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        juce::String error;
        p.mount (fixtures.getChildFile ("akai_hd.iso"), error);
        Prefs::get().setAutoAudition (false);
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        auto* e = dynamic_cast<Sector9Editor*> (ed.get());
        e->setSize (Sector9Editor::designW, Sector9Editor::designH);
        e->setVisible (true);
        e->showPage (1);
        e->state().notify();
        std::vector<juce::TableListBox*> tables;
        collect (e, e, tables);
        auto heard = [&]
        {
            const auto r = render (p, 48000.0, 9600, {});
            return peak (r, 0, 0, 0, 9600) > 1e-3f || peak (r, 0, 1, 0, 9600) > 1e-3f;
        };
        auto quiet = [&] { p.stopAudition(); render (p, 48000.0, 96000, {}); };
        auto click = [&] (int row)
        {
            auto* t = tables[0];
            const auto at = e->getLocalArea (t, t->getRowPosition (row, true)).getCentre();
            drag (e, at, at);
        };
        int sampleRow = -1;
        if (! tables.empty())
            for (int row = 0; row < tables[0]->getNumRows() && sampleRow < 0; ++row)
            { click (row); if (e->state().sampleId.isNotEmpty()) sampleRow = row; }
        quiet();
        bool off = false, onClick = false, onKeys = false, button = false;
        if (sampleRow >= 0)
        {
            click (sampleRow);
            off = ! heard();
            button = press (e, buttonNamed (e, "AUTO")) && Prefs::get().autoAudition();
            quiet();
            click (sampleRow);
            onClick = heard();
            quiet();
            tables[0]->deselectAllRows();
            tables[0]->selectRow (sampleRow);                                      // as the arrow keys do
            onKeys = heard();
            quiet();
        }
        Prefs::get().setAutoAudition (false);
        check (sampleRow >= 0 && off && button && onClick && onKeys,
               "LIBRARY auto audition: off, a click only selects; AUTO on (saved as a preference), a click on a sample plays it, "
               "and so does selecting it with the keys");
    }

    // 43. A zone from any disk, by mouse: + ZONE's "Sample from any disk" opens LIBRARY; clicking an Ensoniq
    //     sample row and + ZONE IN LAYERS adds it to the Akai KIT on the keys. With no program it adds nothing
    //     and says why.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        Sector9Processor p;
        juce::String error;
        auto* akai = p.mount (fixtures.getChildFile ("akai_hd.iso"), error);
        auto* ens = p.mount (fixtures.getChildFile ("ensoniq.img"), error);
        const auto* kit = akai != nullptr ? akai->findProgram ("P:A/LIVE/KIT") : nullptr;
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        auto* e = dynamic_cast<Sector9Editor*> (ed.get());
        juce::String said;
        if (kit == nullptr || ens == nullptr || e == nullptr || ! p.loadProgram (*akai, *kit, error)) check (false, "LIBRARY zone test: setup failed " + error);
        else
        {
            auto say = e->state().say;
            e->state().say = [&] (const juce::String& m) { said = m; if (say) say (m); };
            e->setSize (Sector9Editor::designW, Sector9Editor::designH);
            e->setVisible (true);
            e->showPage (6);
            const size_t n = p.zoneList().size();
            const bool layersFirst = buttonNamed (e, "+ ZONE IN LAYERS") == nullptr;
            e->layersAddChosen (2);                                                    // "Sample from any disk (LIBRARY)..."
            const bool opened = layersFirst && buttonNamed (e, "+ ZONE IN LAYERS") != nullptr && p.zoneList().size() == n;
            std::vector<juce::TableListBox*> tables;
            collect (e, e, tables);
            int row = -1;
            if (! tables.empty())
                for (int r = 0; r < tables[0]->getNumRows() && row < 0; ++r)
                {
                    auto* tb = tables[0];
                    const auto at = e->getLocalArea (tb, tb->getRowPosition (r, true)).getCentre();
                    drag (e, at, at);
                    if (e->state().image == ens && e->state().sampleId.isNotEmpty()) row = r;
                }
            const auto id = e->state().sampleId;
            const bool added = row >= 0 && press (e, buttonNamed (e, "+ ZONE IN LAYERS")) && p.zoneList().size() == n + 1
                               && p.zoneSource ((int) n).origin.endsWith ("ensoniq.img|" + id);
            const auto addedSaid = said;
            p.clearProgram();
            const bool none = press (e, buttonNamed (e, "+ ZONE IN LAYERS")) && p.zoneList().empty() && said.startsWith ("could not add");
            check (opened && added && none, "+ ZONE > Sample from any disk opens LIBRARY; an Ensoniq sample clicked there and + ZONE IN LAYERS "
                                            "joins the Akai KIT (\"" + addedSaid + "\"); with no program nothing is added");
            e->state().say = say;
        }
    }

    // 46. LIBRARY search speed with a real CD mounted (only when make_fixtures.py --real found the Drumscapes CD):
    //     every keystroke rebuilds the list from all mounted disks, so each must stay well under a frame of
    //     typing delay. Budget: 50 ms per keystroke, the slowest of each query typed one letter at a time.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        const auto manifest = juce::JSON::parse (fixtures.getChildFile ("manifest.json"));
        const auto real = manifest.getProperty ("real/northstar.iso#path", {}).toString();
        if (real.isNotEmpty() && juce::File (real).existsAsFile())
        {
            Sector9Processor p;
            juce::String error;
            for (auto name : { "akai_hd.iso", "ensoniq.img", "roland_cd.iso", "roland12.out" }) p.mount (fixtures.getChildFile (name), error);
            const auto* cd = p.mount (juce::File (real), error);
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            auto* e = dynamic_cast<Sector9Editor*> (ed.get());
            if (e != nullptr)
            {
                e->setSize (Sector9Editor::designW, Sector9Editor::designH);
                e->setVisible (true);
                e->showPage (1);
            }
            std::vector<juce::TextEditor*> boxes;
            collect (e, e, boxes);
            std::vector<juce::TableListBox*> tables;
            collect (e, e, tables);
            if (cd == nullptr || e == nullptr || boxes.empty() || tables.empty()) check (false, "search speed: setup failed " + error);
            else
            {
                auto* box = boxes[0];
                double worst = 0.0;
                juce::String report;
                for (auto query : { "kick", "snare loop", "zz" })
                {
                    box->setText ({}, false);
                    box->onTextChange();
                    double slowest = 0.0;
                    const juce::String q (query);
                    for (int n = 1; n <= q.length(); ++n)
                    {
                        const auto t0 = juce::Time::getMillisecondCounterHiRes();
                        box->setText (q.substring (0, n), false);
                        box->onTextChange();                                       // what a keystroke runs (JUCE posts it; run here, timed)
                        slowest = juce::jmax (slowest, juce::Time::getMillisecondCounterHiRes() - t0);
                    }
                    worst = juce::jmax (worst, slowest);
                    report << "'" << q << "' " << tables[0]->getNumRows() << " rows, slowest " << juce::String (slowest, 1) << " ms; ";
                }
                box->setText ({}, false);
                box->onTextChange();
                const auto t0 = juce::Time::getMillisecondCounterHiRes();
                box->setText ("k", false);
                box->onTextChange();
                const double first = juce::Time::getMillisecondCounterHiRes() - t0;
                check (worst < 50.0 && first < 50.0, "LIBRARY search with the Drumscapes CD mounted (" + juce::String ((int) cd->samples.size())
                                                         + " samples, " + juce::String ((int) cd->programs.size()) + " programs): " + report
                                                         + "first letter from the full list " + juce::String (first, 1) + " ms (budget 50)");
            }
        }
        else std::printf ("skip  LIBRARY search speed: no real Drumscapes CD in the fixtures manifest\n");
    }

    // 46b. The largest disc read so far, Kurzweil Arsenal (553 banks, about 8,300 programs): mounting it, and
    //      LIBRARY search with it mounted, within the same 50 ms per keystroke.
    if (argc > 1)
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
        const auto manifest = juce::JSON::parse (fixtures.getChildFile ("manifest.json"));
        const auto real = manifest.getProperty ("real/krz_arsenal.iso#path", {}).toString();
        if (real.isNotEmpty() && juce::File (real).existsAsFile())
        {
            Sector9Processor p;
            juce::String error;
            const auto m0 = juce::Time::getMillisecondCounterHiRes();
            const auto* cd = p.mount (juce::File (real), error);
            const double mountMs = juce::Time::getMillisecondCounterHiRes() - m0;
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            auto* e = dynamic_cast<Sector9Editor*> (ed.get());
            if (e != nullptr)
            {
                e->setSize (Sector9Editor::designW, Sector9Editor::designH);
                e->setVisible (true);
                e->showPage (1);
            }
            std::vector<juce::TextEditor*> boxes;
            collect (e, e, boxes);
            std::vector<juce::TableListBox*> tables;
            collect (e, e, tables);
            if (cd == nullptr || e == nullptr || boxes.empty() || tables.empty()) check (false, "Arsenal search speed: setup failed " + error);
            else
            {
                auto* box = boxes[0];
                double worst = 0.0;
                juce::String report;
                for (auto query : { "piano", "string pad", "zz" })
                {
                    box->setText ({}, false);
                    box->onTextChange();
                    double slowest = 0.0;
                    const juce::String q (query);
                    for (int n = 1; n <= q.length(); ++n)
                    {
                        const auto t0 = juce::Time::getMillisecondCounterHiRes();
                        box->setText (q.substring (0, n), false);
                        box->onTextChange();
                        slowest = juce::jmax (slowest, juce::Time::getMillisecondCounterHiRes() - t0);
                    }
                    worst = juce::jmax (worst, slowest);
                    report << "'" << q << "' " << tables[0]->getNumRows() << " rows, slowest " << juce::String (slowest, 1) << " ms; ";
                }
                box->setText ({}, false);
                const auto t0 = juce::Time::getMillisecondCounterHiRes();
                box->onTextChange();
                const double full = juce::Time::getMillisecondCounterHiRes() - t0;
                check (worst < 50.0 && full < 50.0 && mountMs < 10000.0,
                       "Kurzweil Arsenal (" + juce::String ((int) cd->samples.size()) + " samples, " + juce::String ((int) cd->programs.size())
                         + " programs) mounts in " + juce::String (mountMs / 1000.0, 2) + " s (budget 10); LIBRARY search: " + report
                         + "back to the full list " + juce::String (full, 1) + " ms (budget 50)");
            }
        }
        else std::printf ("skip  Arsenal mount and search speed: no real Kurzweil Arsenal disc in the fixtures manifest\n");
    }

    // 49. The build is stamped: PREFS > ABOUT and the footer name the version and the commit the build was made
    //     from. The stamp must match git now (the test program is built from the same files at the same time)
    //     and the version must be the plugin's (in the hosts' plugin info, set in CMakeLists.txt).
    {
        auto run = [] (const juce::String& cmd)
        {
            juce::ChildProcess c;
            const auto repo = juce::File (__FILE__).getParentDirectory().getParentDirectory().getParentDirectory();
            if (! c.start ("git -C \"" + repo.getFullPathName() + "\" " + cmd)) return juce::String();
            return c.readAllProcessOutput().trim();
        };
        const auto head = run ("rev-parse --short HEAD");
        const bool changed = run ("status --porcelain -- plugin/Source plugin/CMakeLists.txt plugin/Resources plugin/cmake").isNotEmpty();
        const auto text = Sector9Editor::buildText();
        const auto cmake = juce::File (__FILE__).getParentDirectory().getParentDirectory().getChildFile ("CMakeLists.txt").loadFileAsString();
        const auto version = cmake.fromFirstOccurrenceOf ("project(SECTOR9 VERSION ", false, false).upToFirstOccurrenceOf (")", false, false);
        check (head.isNotEmpty() && text == version + " " + head + (changed ? " + local changes" : ""),
               "build stamp: \"" + text + "\" (git: " + head + (changed ? ", local changes" : "") + "; CMakeLists.txt version " + version + ")");
    }
}
