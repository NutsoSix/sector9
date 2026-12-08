// Engine tests: drive Sector9Processor offline, the way a host would, and measure what comes out.
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/Chop.h"
#include "../Source/Stretch.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <atomic>
#include <functional>
#include <thread>

// Allocation watch: every heap allocation or free made while `inAudio` is set on this thread is
// counted. The audio thread must make none (an allocation can block on a lock and cause a dropout).
namespace { std::atomic<long> audioAllocs { 0 }, renderAllocs { 0 }; thread_local bool inAudio = false; }
void* operator new (std::size_t n)                  { if (inAudio) ++audioAllocs; if (void* p = std::malloc (n ? n : 1)) return p; throw std::bad_alloc(); }
void* operator new[] (std::size_t n)                { return operator new (n); }
void* operator new (std::size_t n, const std::nothrow_t&) noexcept   { if (inAudio) ++audioAllocs; return std::malloc (n ? n : 1); }
void* operator new[] (std::size_t n, const std::nothrow_t&) noexcept { if (inAudio) ++audioAllocs; return std::malloc (n ? n : 1); }
void operator delete (void* p) noexcept             { if (p != nullptr && inAudio) ++audioAllocs; std::free (p); }
void operator delete[] (void* p) noexcept           { operator delete (p); }
void operator delete (void* p, std::size_t) noexcept   { operator delete (p); }
void operator delete[] (void* p, std::size_t) noexcept { operator delete (p); }

namespace
{
int passed = 0, failed = 0;

void check (bool ok, const juce::String& what)
{
    std::printf ("%s  %s\n", ok ? "pass" : "FAIL", what.toRawUTF8());
    (ok ? passed : failed)++;
}

constexpr double pi2 = juce::MathConstants<double>::twoPi;

Sector9Processor::Source sine (double freq, double rate, double seconds, int loopStart = -1, int loopEnd = -1,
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

void setParam (Sector9Processor& p, const char* id, float plainValue)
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
Run render (Sector9Processor& p, double rate, int total, std::vector<std::pair<int, juce::MidiMessage>> events,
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
double frequency (const Run& r, int from, int to, double rate)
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

float maxStep (const Run& r, int from, int to, int bus = 0)
{
    float m = 0.0f;
    for (int i = from + 1; i < to; ++i) m = juce::jmax (m, std::abs (r.sample (bus, 0, i) - r.sample (bus, 0, i - 1)));
    return m;
}

float peak (const Run& r, int bus, int ch, int from, int to)
{
    float m = 0.0f;
    for (int i = from; i < to; ++i) m = juce::jmax (m, std::abs (r.sample (bus, ch, i)));
    return m;
}

auto on (int note) { return juce::MidiMessage::noteOn (1, note, 1.0f); }
auto off (int note) { return juce::MidiMessage::noteOff (1, note); }
// Interface driving. Controls are found by their text among the components visible on the page, and a
// control only counts as clickable if it is the topmost component at its centre (what a real click would
// hit). Buttons are pressed the way JUCE's click does it (toggle first, then onClick); drags go to the
// component under the point as mouse events, in its own coordinates.
bool shownIn (const juce::Component* c, const juce::Component* top)
{
    for (; c != nullptr && c != top; c = c->getParentComponent()) if (! c->isVisible()) return false;
    return c == top;
}
template <typename T>
void collect (juce::Component* top, juce::Component* c, std::vector<T*>& out)
{
    for (auto* k : c->getChildren())
    {
        if (auto* x = dynamic_cast<T*> (k); x != nullptr && shownIn (k, top)) out.push_back (x);
        collect (top, k, out);
    }
}
juce::TextButton* buttonNamed (juce::Component* top, const juce::String& text, int nth = 0)
{
    std::vector<juce::TextButton*> all;
    collect (top, top, all);
    for (auto* b : all) if (b->getButtonText() == text && nth-- == 0) return b;
    return nullptr;
}
bool hittable (juce::Component* top, juce::Component* c)
{
    if (c == nullptr) return false;
    const auto centre = top->getLocalArea (c, c->getLocalBounds()).getCentre();
    auto* hit = top->getComponentAt (centre);
    return hit == c || c->isParentOf (hit);
}
bool press (juce::Component* top, juce::Button* b)
{
    if (b == nullptr || ! hittable (top, b) || ! b->isEnabled()) return false;
    if (b->getClickingTogglesState()) b->setToggleState (! b->getToggleState(), juce::dontSendNotification);
    if (b->onClick) b->onClick();
    return true;
}
void drag (juce::Component* top, juce::Point<int> from, juce::Point<int> to)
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
    for (int s = 1; s <= 4; ++s) target->mouseDrag (event (from + (to - from) * s / 4, true));
    target->mouseUp (event (to, true));
}

int machineIndex (const char* name)
{
    for (size_t i = 0; i < machines().size(); ++i) if (juce::String (machines()[i].name) == name) return (int) i;
    return 0;
}
}

// A session using every kind of saved state: disk-sample pad with a loop edit, slices, parameters, a pad
// parameter, a program with zone edits (one zone added, one deleted), a MIDI map with modes, a MOD matrix.
// --write-session saves it (fixture paths as $FIXTURES) as a file the next versions must still load.
void buildSession (Sector9Processor& a, const juce::File& fixtures)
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
    }
    a.setMidiMap ("1:7=output/soft;1:20=machine/rel64;1:21=release");
    auto& m = a.padMod (0);
    m.slots[0].src = (int) Sector9Processor::srcLfo; m.slots[0].dst = (int) Sector9Processor::dstPitch; m.slots[0].amount = 0.25f;
    m.lfoShape = 1; m.lfoHz = 3.5f; m.steps = 0x0F0F;
}

juce::String sessionXml (Sector9Processor& a, const juce::File& fixtures)
{
    juce::MemoryBlock st;
    a.getStateInformation (st);
    auto xml = juce::AudioProcessor::getXmlFromBinary (st.getData(), (int) st.getSize());
    return xml == nullptr ? juce::String() : xml->toString().replace (fixtures.getFullPathName(), "$FIXTURES");
}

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
    }
    // LAYERS with a Roland performance: zones on two MIDI channels, the channel button and the CHANNEL row
    if (const auto* perf = p.mounted()[2].image->findProgram ("F:0"); perf != nullptr && p.loadProgram (*p.mounted()[2].image, *perf, error))
    {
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
        for (auto [page, file] : { std::pair { 7, "preamp.png" }, { 8, "dac.png" } })
        {
            e->showPage (page);
            auto img = e->createComponentSnapshot (e->getLocalBounds(), true, 1.0f);
            juce::FileOutputStream os (outDir.getChildFile (file));
            os.setPosition (0); os.truncate();
            juce::PNGImageFormat().writeImageToStream (img, os);
        }
        set ("drive", 0.0f); set ("clip", 0.0f);
    }
    std::printf ("snapshots written to %s\n", outDir.getFullPathName().toRawUTF8());
    return 0;
}

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);       // a crash keeps every line printed before it
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    juce::ScopedJuceInitialiser_GUI juceInit;
    if (argc == 4 && juce::String (argv[1]) == "--write-session")
    {
        const auto fixtures = juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]);
        Sector9Processor a;
        buildSession (a, fixtures);
        return juce::File::getCurrentWorkingDirectory().getChildFile (argv[3]).replaceWithText (sessionXml (a, fixtures)) ? 0 : 1;
    }
    if (argc == 4 && juce::String (argv[1]) == "--snapshot")
        return snapshots (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]), juce::File::getCurrentWorkingDirectory().getChildFile (argv[3]));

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
            if (w == nullptr) { check (false, "could not write the test WAV"); return 1; }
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

    // 39. The interface, driven. LAYERS: dragging a zone's middle moves it by whole keys, dragging its right
    //     edge widens it, each drag is one undo step; DELETE, UNDO, the + step button and REVERT do what they
    //     say. MOD: a step button, FREE RUNNING, ON BAR, a source menu and a macro knob reach the engine.
    //     Not driven: the + ZONE menu (a popup menu needs a real window); its two actions are tested in 27b.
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

    check (renderAllocs.load() == 0, "no heap allocation or free on the audio thread in any test render: " + juce::String (renderAllocs.load()));

    std::printf ("\n%d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
