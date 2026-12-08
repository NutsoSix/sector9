// Sector9HostTest: loads the built SECTOR-9.vst3 the way a DAW does (JUCE's VST3 hosting, the plugin's own
// DLL, not the engine compiled into a test program) and checks what a host relies on:
//   loading and its plugin info, sound at several sample rates and block sizes (also uneven blocks), the
//   saved state read back into a second copy (same state, same sound), the editor opened and closed while
//   audio runs, every parameter automated from another thread, bypass, and unloading.
// Run from plugin/ (the defaults are relative to it):
//   build/Sector9HostTest_artefacts/Release/Sector9HostTest.exe [PLUGIN.vst3] [FIXTURES] [SESSION.xml]
// The plugin reads a temporary preferences file (SECTOR9_PREFS_FILE), never the user's own.
// The editor shows in a window for a moment each time it opens.
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace
{
int passed = 0, failed = 0;

void check (bool ok, const juce::String& what)
{
    (ok ? passed : failed)++;
    std::cout << (ok ? "PASS  " : "FAIL  ") << what << std::endl;
}

void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

struct Played
{
    float peak = 0.0f;           // main output, both channels
    float others = 0.0f;         // every other output channel
    bool finite = true;
    double seconds = 0.0;        // time spent in processBlock
    std::vector<float> left;     // main left channel, when asked for
};

// Plays notes from the start, lets them go at 60 % of the length. uneven: each block a different size
// up to `block`, as some hosts do around loop points and automation.
Played play (juce::AudioPluginInstance& p, double rate, int block, double length, std::vector<int> notes,
             bool uneven = false, bool keep = false)
{
    p.releaseResources();
    p.prepareToPlay (rate, block);
    Played r;
    const int channels = juce::jmax (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels());
    juce::AudioBuffer<float> buf (channels, block);
    juce::MidiBuffer midi;
    juce::Random rnd (7);
    const int total = (int) (rate * length), off = (int) (total * 0.6);
    bool on = false, released = false;
    for (int pos = 0; pos < total;)
    {
        const int n = juce::jmin (total - pos, uneven ? 1 + rnd.nextInt (block) : block);
        buf.setSize (channels, n, false, false, true);
        buf.clear();
        midi.clear();
        if (! on)             { for (int k : notes) midi.addEvent (juce::MidiMessage::noteOn (1, k, (juce::uint8) 100), 0); on = true; }
        if (! released && pos + n > off)
        {
            for (int k : notes) midi.addEvent (juce::MidiMessage::noteOff (1, k), off - pos);
            released = true;
        }
        const auto t0 = juce::Time::getHighResolutionTicks();
        p.processBlock (buf, midi);
        r.seconds += juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
        for (int c = 0; c < buf.getNumChannels(); ++c)
            for (int i = 0; i < n; ++i)
            {
                const float v = buf.getSample (c, i);
                if (! std::isfinite (v)) r.finite = false;
                else if (c < 2) r.peak = juce::jmax (r.peak, std::abs (v));
                else            r.others = juce::jmax (r.others, std::abs (v));
            }
        if (keep) r.left.insert (r.left.end(), buf.getReadPointer (0), buf.getReadPointer (0) + n);
        pos += n;
    }
    return r;
}

// Audio on its own thread, at about real time, as long as `running` is set: what a host does while the
// user opens the editor or automation plays.
struct AudioThread
{
    AudioThread (juce::AudioPluginInstance& pi, double rate, int block) : p (pi)
    {
        p.releaseResources();
        p.prepareToPlay (rate, block);
        t = std::thread ([this, rate, block]
        {
            const int channels = juce::jmax (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels());
            juce::AudioBuffer<float> buf (channels, block);
            juce::MidiBuffer midi;
            for (int b = 0; running; ++b)
            {
                buf.clear();
                midi.clear();
                if (b % 40 == 0)  { midi.addEvent (juce::MidiMessage::noteOn (1, 36, (juce::uint8) 100), 0);
                                    midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0); }
                if (b % 40 == 30) { midi.addEvent (juce::MidiMessage::noteOff (1, 36), 0);
                                    midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0); }
                p.processBlock (buf, midi);
                for (int c = 0; c < channels; ++c)
                    for (int i = 0; i < block; ++i)
                        if (! std::isfinite (buf.getSample (c, i))) finite = false;
                ++blocks;
                std::this_thread::sleep_for (std::chrono::microseconds ((int) (block * 1.0e6 / rate / 2)));
            }
        });
    }
    ~AudioThread() { running = false; t.join(); }

    juce::AudioPluginInstance& p;
    std::atomic<bool> running { true }, finite { true };
    std::atomic<int> blocks { 0 };
    std::thread t;
};

// Opens the editor in a window, lets it draw, closes it. Returns its size.
juce::Rectangle<int> openEditor (juce::AudioPluginInstance& p, int ms)
{
    juce::Rectangle<int> size;
    std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditorAndMakeActive());     // freed below: the processor is told
    if (ed == nullptr) return size;
    {
        juce::DocumentWindow w ("SECTOR-9 host test", juce::Colours::black, 0);
        w.setUsingNativeTitleBar (true);
        w.setContentNonOwned (ed.get(), true);
        w.setTopLeftPosition (60, 60);
        w.setVisible (true);
        pump (ms);
        size = ed->getLocalBounds();
        w.clearContentComponent();
    }
    ed.reset();
    pump (50);
    return size;
}

// A host keeps a VST3 plugin's state as the plugin component's stream (here inside the <VST3PluginState>
// XML that JUCE's host uses). This puts SECTOR-9's own saved state (what getStateInformation gives inside
// the plugin) into that wrapper, as a DAW project hands it back; `like` is a state the host saved.
juce::MemoryBlock asHostState (const juce::MemoryBlock& like, const juce::MemoryBlock& own)
{
    auto xml = juce::AudioProcessor::getXmlFromBinary (like.getData(), (int) like.getSize());
    juce::MemoryBlock out;
    if (xml == nullptr) return out;
    if (auto* c = xml->getChildByName ("IComponent"))
    {
        c->deleteAllTextElements();
        c->addTextElement (own.toBase64Encoding());
        juce::AudioProcessor::copyXmlToBinary (*xml, out);
    }
    return out;
}

// SECTOR-9's own state inside a host state: <SECTOR9 version=...>.
std::unique_ptr<juce::XmlElement> ownState (const juce::MemoryBlock& host)
{
    auto xml = juce::AudioProcessor::getXmlFromBinary (host.getData(), (int) host.getSize());
    auto* c = xml != nullptr ? xml->getChildByName ("IComponent") : nullptr;
    if (c == nullptr) return {};
    juce::MemoryBlock m;
    if (! m.fromBase64Encoding (c->getAllSubText().trim())) return {};
    return juce::AudioProcessor::getXmlFromBinary (m.getData(), (int) m.getSize());
}

juce::String stateText (const juce::MemoryBlock& m) { return juce::String::toHexString (m.getData(), (int) juce::jmin ((size_t) 16, m.getSize()), 0); }
// SECTOR-9's own parameters as the host lists them. JUCE's VST3 wrapper adds 16 x 128 "MIDI CC ch|cc"
// parameters as well, which a host such as Cubase uses to send controller messages: those are MIDI, so
// automating them would also move whatever MIDI learn has mapped (step 6 keeps them out).
std::vector<juce::AudioProcessorParameter*> ownParameters (juce::AudioPluginInstance& p)
{
    std::vector<juce::AudioProcessorParameter*> v;
    for (auto* prm : p.getParameters())
        if (prm != p.getBypassParameter() && ! prm->getName (64).startsWith ("MIDI CC ")) v.push_back (prm);
    return v;
}

float largestDifference (const Played& x, const Played& y)
{
    float d = x.left.size() == y.left.size() ? 0.0f : 1.0f;
    for (size_t i = 0; i < juce::jmin (x.left.size(), y.left.size()); ++i) d = juce::jmax (d, std::abs (x.left[i] - y.left[i]));
    return d;
}
}

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI gui;
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    const auto pluginFile = cwd.getChildFile (argc > 1 ? argv[1] : "build/Sector9_artefacts/Release/VST3/SECTOR-9.vst3");
    const auto fixtures   = cwd.getChildFile (argc > 2 ? argv[2] : "../out/fixtures");
    const auto session    = cwd.getChildFile (argc > 3 ? argv[3] : "Tests/sessions/session_v10.xml");
    if (! pluginFile.exists() || ! fixtures.isDirectory() || ! session.existsAsFile())
    {
        std::cout << "usage: Sector9HostTest [PLUGIN.vst3] [FIXTURES] [SESSION.xml]   (missing: "
                  << (! pluginFile.exists() ? pluginFile : ! fixtures.isDirectory() ? fixtures : session).getFullPathName() << ")" << std::endl;
        return 2;
    }

    // The plugin's preferences: a fresh temporary file, set before its DLL is loaded.
    const auto prefs = juce::File::createTempFile (".settings");
   #if JUCE_WINDOWS
    _putenv_s ("SECTOR9_PREFS_FILE", prefs.getFullPathName().toRawUTF8());
   #else
    setenv ("SECTOR9_PREFS_FILE", prefs.getFullPathName().toRawUTF8(), 1);
   #endif

    // The session file with the fixture paths filled in: SECTOR-9's own state, put into the host's
    // format once the plugin is loaded.
    juce::MemoryBlock sessionState;
    {
        const auto dir = fixtures.getFullPathName() + juce::File::getSeparatorString();
        auto xml = juce::parseXML (session.loadFileAsString().replace ("$FIXTURES\\", dir).replace ("$FIXTURES/", dir));
        if (xml == nullptr) { std::cout << "can't read " << session.getFullPathName() << std::endl; return 2; }
        juce::AudioProcessor::copyXmlToBinary (*xml, sessionState);
    }

    // 1. Loading: the plugin as a host scans it.
    juce::VST3PluginFormat vst3;
    juce::OwnedArray<juce::PluginDescription> types;
    vst3.findAllTypesForFile (types, pluginFile.getFullPathName());
    check (types.size() == 1, "scan finds one plugin in " + pluginFile.getFileName() + " (" + juce::String (types.size()) + ")");
    if (types.isEmpty()) return 1;
    const auto desc = *types[0];
    check (desc.name == "SECTOR-9" && desc.manufacturerName == "Sector9" && desc.isInstrument,
           "plugin info: " + desc.name + " by " + desc.manufacturerName + ", version " + desc.version
               + (desc.isInstrument ? ", instrument" : ", NOT an instrument") + ", category " + desc.category);

    auto load = [&] (double rate = 48000.0, int block = 512)
    {
        juce::String error;
        auto p = vst3.createInstanceFromDescription (desc, rate, block, error);
        if (p == nullptr) std::cout << "      load failed: " << error << std::endl;
        return p;
    };
    auto setState = [] (juce::AudioPluginInstance& p, const juce::MemoryBlock& m)
    {
        p.setStateInformation (m.getData(), (int) m.getSize());
        pump (300);                                         // the disks mount, as the host's message loop runs
    };

    auto a = load();
    check (a != nullptr, "the plugin loads");
    if (a == nullptr) return 1;
    check (a->acceptsMidi() && a->getMainBusNumOutputChannels() == 2 && a->getTotalNumInputChannels() == 0,
           "MIDI in, stereo main out, no audio in (" + juce::String (a->getBusCount (false)) + " output buses, "
               + juce::String ((int) ownParameters (*a).size()) + " parameters of its own, " + juce::String (a->getParameters().size()) + " in all)");
    {
        juce::MemoryBlock fresh;
        a->getStateInformation (fresh);
        sessionState = asHostState (fresh, sessionState);
        check (sessionState.getSize() > 0, "the session put into the host's state format (" + juce::String ((int) sessionState.getSize()) + " bytes)");
    }

    // 2. With nothing loaded, a note makes no sound and nothing goes wrong.
    {
        const auto r = play (*a, 48000.0, 512, 1.0, { 36, 60 });
        check (r.finite && r.peak == 0.0f, "nothing loaded: silent (" + juce::String (r.peak) + ")");
    }

    // 3. The session, then sound at each sample rate and block size, with whole and uneven blocks.
    setState (*a, sessionState);
    {
        juce::MemoryBlock m;
        a->getStateInformation (m);
        auto own = ownState (m);
        check (own != nullptr && own->getStringAttribute ("program").contains ("akai_hd.iso") && own->getIntAttribute ("version") >= 10,
               "the plugin took the session: program " + (own != nullptr ? own->getStringAttribute ("program").fromLastOccurrenceOf ("|", false, false) : juce::String ("(none)"))
                   + ", saved again as version " + (own != nullptr ? own->getStringAttribute ("version") : juce::String ("?")));
    }
    {
        juce::String bad;
        float lowest = 1.0f, highest = 0.0f, others = 0.0f;
        bool finite = true;
        int runs = 0;
        for (double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
            for (int block : { 16, 64, 128, 441, 512, 1024, 4096 })
                for (bool uneven : { false, true })
                {
                    const auto r = play (*a, rate, block, 0.5, { 36, 60 }, uneven);
                    ++runs;
                    finite = finite && r.finite;
                    lowest = juce::jmin (lowest, r.peak);
                    highest = juce::jmax (highest, r.peak);
                    others = juce::jmax (others, r.others);
                    if (! r.finite || r.peak < 0.01f || r.peak > 2.0f)
                        bad << juce::String (rate) << "/" << block << (uneven ? " uneven" : "") << " peak " << r.peak << "; ";
                }
        check (bad.isEmpty() && finite, "sound at 44.1-192 kHz, blocks 16-4096 whole and uneven (" + juce::String (runs) + " runs): peaks "
                                            + juce::String (lowest, 3) + "-" + juce::String (highest, 3) + (bad.isEmpty() ? "" : "  BAD: " + bad));
        check (others == 0.0f, "the extra outputs stay silent when no pad is routed to them (" + juce::String (others) + ")");
    }

    // 4. Saved state: read back into a second copy, it saves the same and sounds the same.
    {
        juce::MemoryBlock sa;
        a->getStateInformation (sa);
        auto b = load();
        check (b != nullptr, "a second copy loads");
        if (b != nullptr)
        {
            setState (*b, sa);
            juce::MemoryBlock sb;
            b->getStateInformation (sb);
            check (sa == sb, "the second copy saves the same state (" + juce::String ((int) sa.getSize()) + " bytes"
                                 + (sa == sb ? ")" : " vs " + juce::String ((int) sb.getSize()) + ": " + stateText (sa) + " / " + stateText (sb) + ")"));
            const auto ra = play (*a, 48000.0, 256, 1.5, { 36, 60 }, false, true);
            const auto rb = play (*b, 48000.0, 256, 1.5, { 36, 60 }, false, true);
            const auto diff = largestDifference (ra, rb);
            check (ra.peak > 0.01f && diff < 1.0e-6f, "and sounds the same: largest difference " + juce::String (diff) + " (peak " + juce::String (ra.peak, 3) + ")");
        }
    }

    // 5. The editor, opened and closed five times while audio plays on its own thread.
    {
        AudioThread audio (*a, 48000.0, 256);
        juce::Rectangle<int> size;
        bool allOpened = true;
        for (int i = 0; i < 5; ++i)
        {
            const auto s = openEditor (*a, 400);
            allOpened = allOpened && ! s.isEmpty();
            if (i == 0) size = s;
        }
        audio.running = false;
        check (allOpened && size.getWidth() > 200 && size.getHeight() > 200,
               "the editor opens and closes five times during playback (" + juce::String (size.getWidth()) + " x " + juce::String (size.getHeight()) + ")");
        check (audio.finite && audio.blocks > 50, "audio kept going meanwhile: " + juce::String (audio.blocks.load()) + " blocks, all finite");
    }

    // 6. Automation: every parameter of SECTOR-9's own changed from another thread while audio plays and
    //    the editor is open, then each at its ends, then the session loaded again: it must save and sound
    //    as a fresh copy given the same session.
    {
        const auto prms = ownParameters (*a);
        std::atomic<int> changes { 0 };
        std::atomic<bool> automating { true };
        {
            AudioThread audio (*a, 48000.0, 256);
            std::thread automation ([&]
            {
                juce::Random rnd (11);
                while (automating)
                {
                    for (auto* prm : prms) { prm->setValue (rnd.nextFloat()); ++changes; }
                    std::this_thread::sleep_for (std::chrono::milliseconds (5));
                }
            });
            const auto s = openEditor (*a, 1500);
            automating = false;
            automation.join();
            audio.running = false;
            check (! s.isEmpty() && audio.finite && changes > (int) prms.size() * 20,
                   "automation: " + juce::String (changes.load()) + " changes over " + juce::String ((int) prms.size())
                       + " parameters during playback with the editor open, " + juce::String (audio.blocks.load()) + " blocks, all finite");
        }
        for (float v : { 0.0f, 1.0f })
        {
            for (auto* prm : prms) prm->setValue (v);
            const auto r = play (*a, 48000.0, 512, 0.5, { 36, 60 });
            check (r.finite && r.peak < 8.0f, "every parameter at " + juce::String (v, 0) + ": finite, peak " + juce::String (r.peak, 3));
        }
        setState (*a, sessionState);
        auto c = load();
        if (c != nullptr)
        {
            setState (*c, sessionState);
            juce::MemoryBlock ma, mc;
            a->getStateInformation (ma);
            c->getStateInformation (mc);
            auto xa = ownState (ma), xc = ownState (mc);
            const bool same = xa != nullptr && xc != nullptr && xa->isEquivalentTo (xc.get(), false);
            const auto ra = play (*a, 48000.0, 512, 1.0, { 36, 60 }, false, true);
            const auto rc = play (*c, 48000.0, 512, 1.0, { 36, 60 }, false, true);
            const auto diff = largestDifference (ra, rc);
            check (same && diff < 1.0e-6f && ra.peak > 0.01f,
                   "the session loaded again after automation: same state as a fresh copy" + juce::String (same ? "" : " NOT")
                       + ", largest difference " + juce::String (diff) + " (peak " + juce::String (ra.peak, 3) + ")");
        }
        else check (false, "a third copy loads");
    }

    // 7. Bypass: silent while on, sound again when off.
    if (auto* bypass = a->getBypassParameter())
    {
        bypass->setValue (1.0f);
        const auto on = play (*a, 48000.0, 512, 0.5, { 36, 60 });
        bypass->setValue (0.0f);
        play (*a, 48000.0, 512, 0.05, {});                              // a block for the change to arrive
        const auto off = play (*a, 48000.0, 512, 0.5, { 36, 60 });
        check (on.finite && off.finite && on.peak == 0.0f && off.peak > 0.01f,
               "bypass (" + bypass->getName (40) + "): on gives " + juce::String (on.peak) + ", off gives " + juce::String (off.peak, 3));
    }
    else check (false, "bypass: the host finds no bypass parameter");

    // 8. Speed: 10 s at 48 kHz in 256-sample blocks, three notes held. Only a rough figure: the engine
    //    tests' CPU benchmark is the measured one.
    {
        const auto r = play (*a, 48000.0, 256, 10.0, { 36, 38, 60 });
        check (r.finite, "speed: 10 s of audio in " + juce::String (r.seconds * 1000.0, 1) + " ms (" + juce::String (r.seconds * 10.0, 2) + " % of real time)");
    }

    // 9. Unloading: two copies at a time loaded, played, given an editor and freed, three times.
    {
        a.reset();
        bool ok = true;
        for (int i = 0; i < 3 && ok; ++i)
        {
            auto x = load(), y = load();
            if (x == nullptr || y == nullptr) { ok = false; break; }
            setState (*x, sessionState);
            ok = play (*x, 44100.0, 512, 0.2, { 36 }).finite && play (*y, 44100.0, 512, 0.2, { 36 }).finite
                 && ! openEditor (*x, 150).isEmpty();
        }
        check (ok, "three rounds of two copies loaded, played, given an editor and unloaded");
    }

    // As a DAW does, let the message loop finish what the plugin left queued before quitting.
    // Known, not understood (2026-12-08): after all checks this program sometimes doesn't finish exiting.
    // Windows can't end it (the kill is refused, it holds SECTOR-9.vst3 open for many minutes, so the
    // plugin can't be relinked meanwhile), which points to a thread waiting in a driver rather than in
    // SECTOR-9's code. Seen after step 5 (editor during playback); not when the plugin's DLL was unloaded
    // before exit. See docs/HOST_CHECK.md.
    pump (500);
    prefs.deleteFile();
    std::cout << passed << " passed, " << failed << " failed" << std::endl;
    return failed == 0 ? 0 : 1;
}
