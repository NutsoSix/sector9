#pragma once
// What every engine test file shares: the pass / fail count, offline rendering and measuring, driving
// the editor, the reference session. Defined inline here; the counters and the allocation watch live in
// TestHelpers.cpp.
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/Prefs.h"
#include "../Source/Chop.h"
#include "../Source/Stretch.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <atomic>
#include <functional>
#include <thread>

// Allocation watch (TestHelpers.cpp): heap allocations and frees made while `inAudio` is set on this thread.
extern std::atomic<long> audioAllocs, renderAllocs;
extern thread_local bool inAudio;

extern int passed, failed;                          // defined in TestHelpers.cpp: one count for every test file

inline void check (bool ok, const juce::String& what)
{
    std::printf ("%s  %s\n", ok ? "pass" : "FAIL", what.toRawUTF8());
    (ok ? passed : failed)++;
}

inline constexpr double pi2 = juce::MathConstants<double>::twoPi;

inline Sector9Processor::Source sine (double freq, double rate, double seconds, int loopStart = -1, int loopEnd = -1,
                               int root = 60, bool silenceAfterLoop = false, int channels = 1)
{
    Sector9Processor::Source s;
    const int n = (int) (seconds * rate);
    s.audio.setSize (channels, n);
    s.audio.clear();
    for (int i = 0; i < n; ++i)
        s.audio.setSample (0, i, (silenceAfterLoop && loopEnd >= 0 && i > loopEnd) ? 0.0f : (float) (0.5 * std::sin (pi2 * freq * i / rate)));
    s.rate = rate; s.root = root; s.loopStart = loopStart; s.loopEnd = loopEnd;
    s.name = s.origin = "sine";
    return s;
}

inline void setParam (Sector9Processor& p, const char* id, float plainValue)
{
    auto* prm = p.params.getParameter (id);
    prm->setValueNotifyingHost (prm->convertTo0to1 (plainValue));
    p.applyParameterChangesNow();
}

struct Run
{
    std::vector<juce::AudioBuffer<float>> buses;      // whole render per output bus
    float sample (int bus, int ch, int i) const { return buses[(size_t) bus].getSample (ch, i); }
};

// events: (sample position, message). `during` runs before each block, with the block's start.
inline Run render (Sector9Processor& p, double rate, int total, std::vector<std::pair<int, juce::MidiMessage>> events,
            int block = 256, std::function<void (int)> during = {})
{
    p.prepareToPlay (rate, block);
    const int chans = p.getTotalNumOutputChannels();
    Run r;
    for (int b = 0; b < p.getBusCount (false); ++b) r.buses.emplace_back (2, total);
    juce::AudioBuffer<float> buf (chans, block);
    for (int start = 0; start < total; start += block)
    {
        const int n = juce::jmin (block, total - start);
        if (during) during (start);
        juce::AudioBuffer<float> view (buf.getArrayOfWritePointers(), chans, n);
        juce::MidiBuffer midi;
        for (auto& [pos, m] : events) if (pos >= start && pos < start + n) midi.addEvent (m, pos - start);
        const long before = audioAllocs.load();
        inAudio = true;
        p.processBlock (view, midi);
        inAudio = false;
        renderAllocs += audioAllocs.load() - before;      // over the whole run: checked at the end
        for (int b = 0; b < p.getBusCount (false); ++b)
        {
            const int off = p.getChannelIndexInProcessBlockBuffer (false, b, 0);
            if (! p.getBus (false, b)->isEnabled() && b > 0) continue;
            for (int c = 0; c < 2; ++c) r.buses[(size_t) b].copyFrom (c, start, view, off + c, 0, n);
        }
        p.collectGarbage();
    }
    return r;
}

// Frequency from rising zero crossings over [from, to).
inline double frequency (const Run& r, int from, int to, double rate)
{
    int first = -1, last = -1, count = 0;
    for (int i = from + 1; i < to; ++i)
        if (r.sample (0, 0, i - 1) < 0.0f && r.sample (0, 0, i) >= 0.0f)
        {
            if (first < 0) first = i; else ++count;
            last = i;
        }
    return count > 0 ? count * rate / (last - first) : 0.0;
}

inline float maxStep (const Run& r, int from, int to, int bus = 0)
{
    float m = 0.0f;
    for (int i = from + 1; i < to; ++i) m = juce::jmax (m, std::abs (r.sample (bus, 0, i) - r.sample (bus, 0, i - 1)));
    return m;
}

inline float peak (const Run& r, int bus, int ch, int from, int to)
{
    float m = 0.0f;
    for (int i = from; i < to; ++i) m = juce::jmax (m, std::abs (r.sample (bus, ch, i)));
    return m;
}

inline auto on (int note) { return juce::MidiMessage::noteOn (1, note, 1.0f); }
inline auto off (int note) { return juce::MidiMessage::noteOff (1, note); }
// Interface driving. Controls are found by their text among the components visible on the page, and a
// control only counts as clickable if it is the topmost component at its centre (what a real click would
// hit). Buttons are pressed the way JUCE's click does it (toggle first, then onClick); drags go to the
// component under the point as mouse events, in its own coordinates.
inline bool shownIn (const juce::Component* c, const juce::Component* top)
{
    for (; c != nullptr && c != top; c = c->getParentComponent()) if (! c->isVisible()) return false;
    return c == top;
}
template <typename T>
inline void collect (juce::Component* top, juce::Component* c, std::vector<T*>& out)
{
    for (auto* k : c->getChildren())
    {
        if (auto* x = dynamic_cast<T*> (k); x != nullptr && shownIn (k, top)) out.push_back (x);
        collect (top, k, out);
    }
}
inline juce::TextButton* buttonNamed (juce::Component* top, const juce::String& text, int nth = 0)
{
    std::vector<juce::TextButton*> all;
    collect (top, top, all);
    for (auto* b : all) if (b->getButtonText() == text && nth-- == 0) return b;
    return nullptr;
}
inline bool hittable (juce::Component* top, juce::Component* c)
{
    if (c == nullptr) return false;
    const auto centre = top->getLocalArea (c, c->getLocalBounds()).getCentre();
    auto* hit = top->getComponentAt (centre);
    return hit == c || c->isParentOf (hit);
}
inline bool press (juce::Component* top, juce::Button* b)
{
    if (b == nullptr || ! hittable (top, b) || ! b->isEnabled()) return false;
    if (b->getClickingTogglesState()) b->setToggleState (! b->getToggleState(), juce::dontSendNotification);
    if (b->onClick) b->onClick();
    return true;
}
inline void drag (juce::Component* top, juce::Point<int> from, juce::Point<int> to)
{
    auto* target = top->getComponentAt (from);
    if (target == nullptr) return;
    auto src = juce::Desktop::getInstance().getMainMouseSource();
    const auto now = juce::Time::getCurrentTime();
    const auto down = target->getLocalPoint (top, from).toFloat();
    auto event = [&] (juce::Point<int> at, bool dragged)
    {
        return juce::MouseEvent (src, target->getLocalPoint (top, at).toFloat(), juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier),
                                 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, target, target, now, down, now, 1, dragged);
    };
    target->mouseDown (event (from, false));
    const bool moves = from != to;                     // from == to: a plain click (no drag events, not "dragged")
    if (moves) for (int s = 1; s <= 4; ++s) target->mouseDrag (event (from + (to - from) * s / 4, true));
    target->mouseUp (event (to, moves));
}

// Runs the message loop until `done` or the time is up (background mounting reports on the message thread).
inline bool waitFor (std::function<bool()> done, int ms = 5000)
{
    for (int waited = 0; waited < ms && ! done(); waited += 20)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    return done();
}

// The test program's own preferences file: no crate folders, so an editor opened by a test never mounts the
// user's crates; the user's own preferences are never read or written.
inline juce::File testPrefsFile() { return juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector9-tests.settings"); }
inline void useTestPrefs()
{
    testPrefsFile().deleteFile();
    Prefs::useFile (testPrefsFile());
}

inline int machineIndex (const char* name)
{
    for (size_t i = 0; i < machines().size(); ++i) if (juce::String (machines()[i].name) == name) return (int) i;
    return 0;
}

// A session using every kind of saved state: disk-sample pad with a loop edit, slices, parameters, a pad
// parameter, a program with zone edits (one zone added, one deleted, one from another disk), a MIDI map with modes,
// a MOD matrix, a disk mounted by hand.
// --write-session saves it (fixture paths as $FIXTURES) as a file the next versions must still load.
inline void buildSession (Sector9Processor& a, const juce::File& fixtures)
{
    juce::String error;
    auto* img = a.mount (fixtures.getChildFile ("akai_hd.iso"), error);
    if (img == nullptr) return;
    a.loadFromDisk (0, *img, img->samples[0], error);
    a.chopToPads (a.padSource (0), chop::grid (a.padSource (0).audio.getNumSamples(), 4), 1);    // pads 2-5
    a.setLoop (0, 100, 2000, 1);
    setParam (a, "machine", (float) machineIndex ("Akai S950"));
    setParam (a, "output", -3.0f);
    setParam (a, Sector9Processor::padParam (1, "tune").toRawUTF8(), 2.0f);
    if (const auto* kit = img->findProgram ("P:A/LIVE/KIT"); kit != nullptr && a.loadProgram (*img, *kit, error))
    {
        auto z = a.zoneList()[0];
        z.hiKey += 2;
        a.editZone (0, z);
        a.addZone (0);
        a.deleteZone (1);
        for (int k : { 0, a.programZones() - 1 })                   // the zone and its copy take turns (version 9)
        { auto y = a.zoneList()[(size_t) k]; y.rrGroup = 1; a.editZone (k, y); }
        auto f = a.zoneList()[1];                                      // fades in with velocity, half at 40 (version 10)
        f.velFade = 1; f.fadeMid = 40;
        f.playMode = 3; f.keyTrack = 0.5; f.panMode = 4;               // no loop, half key follow, alternating pan (version 11)
        a.editZone (1, f);
    }
    a.setMidiMap ("1:7=output/soft;1:20=machine/rel64;1:21=release");
    auto* ens = a.mount (fixtures.getChildFile ("ensoniq.img"), error);   // mounted by hand (saved since version 7)
    if (ens != nullptr && ! ens->samples.empty() && a.programZones() > 0)    // a KIT zone playing an Ensoniq sample (version 8)
        if (const int z = a.addZoneFromDisk (*ens, ens->samples[0], error); z >= 0)
        {
            auto y = a.zoneList()[(size_t) z];
            y.loKey = 96; y.hiKey = 100;
            a.editZone (z, y);
        }
    auto& m = a.padMod (0);
    m.slots[0].src = (int) Sector9Processor::srcLfo; m.slots[0].dst = (int) Sector9Processor::dstPitch; m.slots[0].amount = 0.25f;
    m.lfoShape = 1; m.lfoHz = 3.5f; m.steps = 0x0F0F;
}

inline juce::String sessionXml (Sector9Processor& a, const juce::File& fixtures)
{
    juce::MemoryBlock st;
    a.getStateInformation (st);
    auto xml = juce::AudioProcessor::getXmlFromBinary (st.getData(), (int) st.getSize());
    return xml == nullptr ? juce::String() : xml->toString().replace (fixtures.getFullPathName(), "$FIXTURES");
}

int snapshots (const juce::File& fixtures, const juce::File& outDir);     // InterfaceTests.cpp

// One function per test file, run in this order by main (EngineTests.cpp).
void testAudio (int argc, char** argv);         // pitch, loops, release, outputs, voices, envelope, filter, allocation, CPU, tails
void testTool (int argc, char** argv);         // CHOP slicing, PRINT, PREAMP, DAC measurement, STRETCH
void testProgram (int argc, char** argv);         // disk programs on the keys, LAYERS edits, Roland S-7xx key follow and performances
void testModMidi (int argc, char** argv);         // MIDI learn, CC modes, MOD matrix, macros
void testSession (int argc, char** argv);         // saved state, moved files and relink, sessions from earlier versions
void testInterface (int argc, char** argv);         // the editor driven by mouse; page snapshots
