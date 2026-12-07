#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <algorithm>
#include <cmath>

namespace
{
    juce::AudioProcessorValueTreeState::ParameterLayout makeParams()
    {
        juce::StringArray names;
        for (auto& m : machines()) names.add (m.name);
        juce::AudioProcessorValueTreeState::ParameterLayout l;
        l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "machine", 1 }, "Machine", names, 1));
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "drive", 1 }, "Input drive",
                                                            juce::NormalisableRange<float> (0.0f, 24.0f, 0.5f), 0.0f));
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "output", 1 }, "Output",
                                                            juce::NormalisableRange<float> (-30.0f, 6.0f, 0.5f), -6.0f));
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "release", 1 }, "Release",
                                                            juce::NormalisableRange<float> (0.01f, 4.0f, 0.0f, 0.4f), 0.15f));
        l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "mode", 1 }, "Play mode",
                                                             juce::StringArray { "Pads", "Keys" }, 0));
        l.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "keyspad", 1 }, "Keys pad", 1, Sector9Processor::numPads, 1));

        // Per pad: tune, level, pan and output act live (automatable mid-note); choke at note-on.
        juce::StringArray outs { "Auto" }, chokes { "None" };
        for (int o = 1; o <= Sector9Processor::numPads; ++o) outs.add ("Out " + juce::String (o));
        for (int c = 1; c <= Sector9Processor::chokeGroups; ++c) chokes.add ("Group " + juce::String (c));
        for (int p = 0; p < Sector9Processor::numPads; ++p)
        {
            const auto n = juce::String (p + 1), pre = "Pad " + n + " ";
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { Sector9Processor::padParam (p, "tune"), 1 }, pre + "tune",
                                                                juce::NormalisableRange<float> (-24.0f, 24.0f, 0.01f), 0.0f,
                                                                juce::AudioParameterFloatAttributes().withLabel ("st")));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { Sector9Processor::padParam (p, "level"), 1 }, pre + "level",
                                                                juce::NormalisableRange<float> (-48.0f, 6.0f, 0.1f, 2.0f), 0.0f,
                                                                juce::AudioParameterFloatAttributes().withLabel ("dB")));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { Sector9Processor::padParam (p, "pan"), 1 }, pre + "pan",
                                                                juce::NormalisableRange<float> (-1.0f, 1.0f, 0.01f), 0.0f));
            l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { Sector9Processor::padParam (p, "out"), 1 }, pre + "output", outs, 0));
            l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { Sector9Processor::padParam (p, "choke"), 1 }, pre + "choke group", chokes, 0));
        }
        return l;
    }

    float smplValue (const juce::StringPairArray& md, const char* key, float fallback)
    {
        return md.containsKey (key) ? md[key].getFloatValue() : fallback;
    }
}

juce::AudioProcessor::BusesProperties Sector9Processor::makeBuses()
{
    auto b = BusesProperties().withOutput ("Out 1", juce::AudioChannelSet::stereo(), true);
    for (int i = 2; i <= numPads; ++i)
        b = b.withOutput ("Out " + juce::String (i), juce::AudioChannelSet::stereo(), false);
    return b;
}

Sector9Processor::Sector9Processor()
    : AudioProcessor (makeBuses()), params (*this, nullptr, "SECTOR9", makeParams())
{
    formats.registerBasicFormats();
    params.addParameterListener ("machine", this);
    params.addParameterListener ("drive", this);
    for (int p = 0; p < numPads; ++p)
        padParams[(size_t) p] = { params.getRawParameterValue (padParam (p, "tune")), params.getRawParameterValue (padParam (p, "level")),
                                  params.getRawParameterValue (padParam (p, "pan")), params.getRawParameterValue (padParam (p, "out")),
                                  params.getRawParameterValue (padParam (p, "choke")) };
    startTimer (250);
}

Sector9Processor::~Sector9Processor()
{
    *alive = false;
    loader.removeAllJobs (true, 10000);
    stopTimer();
    params.removeParameterListener ("machine", this);
    params.removeParameterListener ("drive", this);
    cancelPendingUpdate();
}

bool Sector9Processor::isBusesLayoutSupported (const BusesLayout& layout) const
{
    if (layout.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) return false;
    for (auto& set : layout.outputBuses)
        if (! set.isDisabled() && set != juce::AudioChannelSet::stereo()) return false;
    return layout.inputBuses.isEmpty();
}

void Sector9Processor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    hostRate = sampleRate;
    maxBlock = juce::jmax (1, samplesPerBlock);
    filterMachine = -1;
    for (auto& v : voices) v = {};
}

void Sector9Processor::updateFilter (int machine)
{
    filterMachine = machine;
    const double fc = machines()[(size_t) machine].outCutoffHz;
    filterOn = fc > 0.0 && fc < hostRate * 0.49;
    if (! filterOn) return;
    const double w = juce::MathConstants<double>::twoPi * fc / hostRate, c = std::cos (w), al = std::sin (w) / (2.0 * 0.707), a0 = 1.0 + al;
    fb0 = (1.0 - c) / 2.0 / a0; fb1 = (1.0 - c) / a0; fb2 = fb0; fa1 = -2.0 * c / a0; fa2 = (1.0 - al) / a0;
}

void Sector9Processor::startNote (int pad, int note, float velocity, double pitchRatio, int machineVoices)
{
    const auto* ps = pads[(size_t) pad].load();
    if (ps == nullptr || ps->length() < 2) return;

    // Count voices that will keep sounding; past the machine's limit, the oldest one fades out.
    int sounding = 0;
    Voice* oldest = nullptr;
    for (auto& v : voices)
        if (v.sample != nullptr && ! v.fading)
        {
            ++sounding;
            if (oldest == nullptr || v.age < oldest->age) oldest = &v;
        }
    if (sounding >= machineVoices && oldest != nullptr) oldest->fading = true;

    Voice* slot = nullptr;
    for (auto& v : voices) if (v.sample == nullptr) { slot = &v; break; }
    if (slot == nullptr)                                 // every slot is busy (fading): take the quietest
    {
        slot = &voices[0];
        for (auto& v : voices) if (v.fade * v.env < slot->fade * slot->env) slot = &v;
    }
    *slot = {};
    slot->sample = ps;
    slot->pad = pad;
    slot->note = note;
    slot->gain = velocity;
    slot->step = ps->rate / hostRate * pitchRatio;
    slot->age = ++voiceAge;
    slot->filtered = filterOn;
    if (pad < numPads) { lastTriggeredPad = pad; ++padHits[(size_t) pad]; }
}

int Sector9Processor::padBus (int pad) const
{
    if (pad >= numPads) return 0;                    // library audition
    const int choice = (int) padParams[(size_t) pad].out->load();
    const int bus = choice == 0 ? pad : choice - 1;  // Auto: the pad's own output
    return bus > 0 && bus < getBusCount (false) && getBus (false, bus)->isEnabled() ? bus : 0;
}

void Sector9Processor::renderVoices (juce::AudioBuffer<float>& buffer, int from, int to, Interp interp, float outGain)
{
    const float fadeStep = (float) (1.0 / (fadeSeconds * hostRate));
    for (auto& v : voices)
    {
        if (v.sample == nullptr) continue;
        const auto& ps = *v.sample;
        auto out = getBusBuffer (buffer, false, padBus (v.pad));
        float gl = 1.0f, gr = 1.0f;
        double step = v.step;
        if (v.pad < numPads)
        {
            const auto& pp = padParams[(size_t) v.pad];
            const float level = juce::Decibels::decibelsToGain (pp.level->load(), -48.0f), pan = pp.pan->load();
            gl = level * juce::jmin (1.0f, 1.0f - pan);     // balance law: centre leaves both sides at full level
            gr = level * juce::jmin (1.0f, 1.0f + pan);
            step *= std::exp2 (pp.tune->load() / 12.0);
        }
        const int n = ps.length(), chans = ps.data.getNumChannels();
        // "Loop until release" stops looping at note-off and plays on to the end.
        const bool looped = ps.looped() && ! (ps.loopType == 2 && v.releasing);
        const bool alternate = looped && ps.loopType == 1;
        const int ls = looped ? ps.loopStart : -1, le = looped ? ps.loopEnd : -1;
        for (int i = from; i < to; ++i)
        {
            if (alternate)
            {
                // v.pos is the unfolded phase; keep it bounded (one ping-pong period = 2 x length).
                const double period = 2.0 * (le - ls);
                if (v.pos > le + period) v.pos -= period;
            }
            else if (looped && v.pos > le + 1.0)
                v.pos -= (double) (le + 1 - ls);
            if (! looped && v.pos >= n - 1.0) { v.sample = nullptr; break; }
            if (v.releasing && (v.env *= v.envMul) < 0.0001f) { v.sample = nullptr; break; }
            if (v.fading && (v.fade -= fadeStep) <= 0.0f) { v.sample = nullptr; break; }
            const float g = v.gain * v.env * v.fade * outGain;
            for (int c = 0; c < 2; ++c)
            {
                const auto* d = ps.data.getReadPointer (juce::jmin (c, chans - 1));
                double s = alternate ? interpolate (d, n, foldAlternate (v.pos, ls, le), interp, ls, le,
                                                    v.pos > le ? Seam::mirrorBoth : Seam::mirrorEnd)
                                     : interpolate (d, n, v.pos, interp, ls, le);
                if (v.filtered && filterOn)
                {
                    auto* z = v.z[c];
                    const double y = fb0 * s + fb1 * z[0] + fb2 * z[1] - fa1 * z[2] - fa2 * z[3];
                    z[1] = z[0]; z[0] = s; z[3] = z[2]; z[2] = y; s = y;
                }
                out.addSample (c, i, (float) s * g * (c == 0 ? gl : gr));
            }
            v.pos += step;
        }
    }
}

void Sector9Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    const int machine = (int) params.getRawParameterValue ("machine")->load();
    if (machine != filterMachine) updateFilter (machine);
    const auto& spec = machines()[(size_t) machine];
    const float outGain = juce::Decibels::decibelsToGain (params.getRawParameterValue ("output")->load());
    const float release = params.getRawParameterValue ("release")->load();
    const bool keysMode = params.getRawParameterValue ("mode")->load() > 0.5f;
    const int keysPad = juce::jlimit (0, numPads - 1, (int) params.getRawParameterValue ("keyspad")->load() - 1);

    keyboard.processNextMidiBuffer (midi, 0, buffer.getNumSamples(), true);   // pads clicked on screen
    if (previewStop.exchange (false))
        for (auto& v : voices) if (v.sample != nullptr && v.pad == previewSlot) v.fading = true;
    if (previewStart.exchange (false))
    {
        for (auto& v : voices) if (v.sample != nullptr && v.pad == previewSlot) v.fading = true;
        startNote (previewSlot, -1, 0.8f, 1.0, maxVoices);
    }

    // A pad whose sample was replaced (load, machine or drive change) fades its old voices out.
    for (auto& v : voices)
        if (v.sample != nullptr && v.sample != pads[(size_t) v.pad].load()) v.fading = true;

    const int n = buffer.getNumSamples();
    int done = 0;
    for (const auto meta : midi)
    {
        const auto msg = meta.getMessage();
        const int at = juce::jlimit (done, n, meta.samplePosition);
        renderVoices (buffer, done, at, spec.interp, outGain);
        done = at;

        if (msg.isNoteOn())
        {
            ++midiActivity;
            const int note = msg.getNoteNumber();
            if (keysMode)
            {
                if (const auto* ps = pads[(size_t) keysPad].load())
                    startNote (keysPad, note, msg.getFloatVelocity(), std::pow (2.0, (note - ps->rootNote) / 12.0), spec.voices);
            }
            else if (note >= firstNote && note < firstNote + numPads)
            {
                const int p = note - firstNote;
                const int group = (int) padParams[(size_t) p].choke->load();
                for (auto& v : voices)              // retrigger chokes the pad's previous hit, and its choke group
                    if (v.sample != nullptr && (v.pad == p || (group > 0 && v.pad < numPads
                                                                && (int) padParams[(size_t) v.pad].choke->load() == group)))
                        v.fading = true;
                startNote (p, note, msg.getFloatVelocity(), 1.0, spec.voices);
            }
        }
        else if (msg.isNoteOff())
        {
            // In Pads mode one-shots play to the end, like drum pads on the hardware, and looped
            // samples release. In Keys mode every note releases, like a keyboard sampler's envelope.
            const float mul = (float) std::exp (std::log (0.0001) / (release * hostRate));
            for (auto& v : voices)
                if (v.sample != nullptr && v.note == msg.getNoteNumber() && ! v.releasing && (keysMode || v.sample->looped()))
                {
                    v.releasing = true;
                    v.envMul = mul;
                }
        }
        else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            for (auto& v : voices) if (v.sample != nullptr) v.fading = true;
    }
    renderVoices (buffer, done, n, spec.interp, outGain);

    int active = 0;
    for (auto& v : voices) active += v.sample != nullptr ? 1 : 0;
    activeVoiceCount = active;
    samplesDone += n;
    ++blocksDone;
}

// ---------------------------------------------------------------- samples (message thread)

bool Sector9Processor::loadPad (int pad, const juce::File& file)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr || reader->lengthInSamples <= 0) return false;
    Source s;
    const int len = (int) juce::jmin<juce::int64> (reader->lengthInSamples, (juce::int64) (reader->sampleRate * 120));
    s.audio.setSize ((int) juce::jmin (2u, reader->numChannels), len);
    reader->read (&s.audio, 0, len, 0, true, s.audio.getNumChannels() > 1);
    s.name = file.getFileNameWithoutExtension();
    s.origin = file.getFullPathName();
    s.rate = reader->sampleRate;
    const auto& md = reader->metadataValues;             // WAV smpl chunk, as written by tools/*_reader.py
    s.root = (int) smplValue (md, "MidiUnityNote", 60.0f);
    if (smplValue (md, "NumSampleLoops", 0.0f) > 0.0f)
    {
        s.loopStart = (int) smplValue (md, "Loop0Start", -1.0f);
        s.loopEnd   = (int) smplValue (md, "Loop0End", -1.0f);
        s.loopType  = (int) smplValue (md, "Loop0Type", 0.0f) == 1 ? 1 : 0;    // smpl: 0 forward, 1 alternating
    }
    setPad (pad, std::move (s));
    return true;
}

int Sector9Processor::loadFolder (const juce::File& folder)
{
    auto files = folder.findChildFiles (juce::File::findFiles, false, "*.wav;*.aif;*.aiff;*.flac");
    files.sort();
    int loaded = 0;
    for (auto& f : files)
    {
        if (loaded >= numPads) break;
        if (loadPad (loaded, f)) ++loaded;
    }
    return loaded;
}

void Sector9Processor::setPad (int pad, Source source)
{
    sources[(size_t) pad] = std::move (source);
    rerender (pad);
}

void Sector9Processor::clearPad (int pad) { setPad (pad, {}); }

void Sector9Processor::rerender (int pad)
{
    auto& s = sources[(size_t) pad];
    std::unique_ptr<PadSample> fresh;
    if (! s.empty())
    {
        const int machine = (int) params.getRawParameterValue ("machine")->load();
        fresh = std::make_unique<PadSample> (renderForMachine (s.audio, s.rate, s.root, s.loopStart, s.loopEnd,
                                                               machines()[(size_t) machine],
                                                               params.getRawParameterValue ("drive")->load()));
    }
    if (fresh != nullptr) fresh->loopType = s.loopType;
    pads[(size_t) pad].store (fresh.get());
    std::swap (owned[(size_t) pad], fresh);
    // The old sample may still be under a fading voice: keep it until the audio thread has moved on.
    if (fresh != nullptr) retired.push_back ({ std::move (fresh), blocksDone.load(), samplesDone.load() });
}

void Sector9Processor::collectGarbage()
{
    // A voice notices a replaced sample at the start of the next block and is silent within the fade.
    // So once two more blocks and the fade (plus a block of slack) have run, nothing reads it.
    const auto blocks = blocksDone.load(), samples = samplesDone.load();
    const auto margin = (juce::int64) (fadeSeconds * hostRate) + 2 * (juce::int64) maxBlock;
    retired.erase (std::remove_if (retired.begin(), retired.end(), [&] (const Retired& r)
                   { return blocks >= r.blocks + 2 && samples >= r.samples + margin; }), retired.end());
}

void Sector9Processor::rerenderAll()
{
    for (int p = 0; p <= numPads; ++p) rerender (p);
}

// ---------------------------------------------------------------- disk library (message thread)

disk::Image* Sector9Processor::mount (const juce::File& image, juce::String& error)
{
    for (auto& m : disks) if (m.file == image) return m.image.get();
    auto img = disk::open (image, error);
    if (img == nullptr) return nullptr;
    disks.push_back ({ image, std::move (img) });
    if (onLibraryChanged) onLibraryChanged();
    return disks.back().image.get();
}

void Sector9Processor::mountAsync (const juce::StringArray& paths, std::function<void (int, juce::StringArray)> done)
{
    ++pendingMounts;
    loader.addJob ([this, paths, done = std::move (done), token = alive]
    {
        struct Result { juce::File file; std::unique_ptr<disk::Image> image; juce::String error; };
        auto results = std::make_shared<std::vector<Result>>();
        for (auto& p : paths)
        {
            if (! *token) return;
            const juce::File f (p);
            juce::String error;
            auto img = disk::open (f, error);
            results->push_back ({ f, std::move (img), error });
        }
        juce::MessageManager::callAsync ([this, results, done, token]
        {
            if (! *token) return;
            --pendingMounts;
            int mounted = 0;
            juce::StringArray failed;
            for (auto& r : *results)
            {
                if (r.image == nullptr) { failed.add (r.file.getFileName() + ": " + r.error); continue; }
                ++mounted;
                const bool already = std::any_of (disks.begin(), disks.end(), [&] (const Mounted& m) { return m.file == r.file; });
                if (! already) disks.push_back ({ r.file, std::move (r.image) });
            }
            if (onLibraryChanged) onLibraryChanged();
            if (done) done (mounted, failed);
        });
    });
}

void Sector9Processor::unmount (const juce::File& image)
{
    // Pads keep their audio (it was copied when loaded); only the listing goes.
    disks.erase (std::remove_if (disks.begin(), disks.end(), [&] (const Mounted& m) { return m.file == image; }), disks.end());
    if (onLibraryChanged) onLibraryChanged();
}

namespace
{
    bool sourceFromDisk (const disk::Image& img, const disk::SampleInfo& s, Sector9Processor::Source& out, juce::String& error)
    {
        if (! img.load (s, out.audio, error)) return false;
        out.name = s.name;
        out.rate = s.rate;
        out.root = s.root;
        out.loopStart = s.loopStart;
        out.loopEnd = s.loopEnd;
        out.loopType = s.loopType;
        if (s.reverse) out.audio.reverse (0, out.audio.getNumSamples());   // reverse one-shot
        return true;
    }
}

bool Sector9Processor::loadFromDisk (int pad, const disk::Image& img, const disk::SampleInfo& s, juce::String& error)
{
    Source src;
    if (! sourceFromDisk (img, s, src, error)) return false;
    for (auto& m : disks)
        if (m.image.get() == &img) src.origin = m.file.getFullPathName() + "|" + s.id;
    setPad (pad, std::move (src));
    return true;
}

int Sector9Processor::loadFolderFromDisk (const disk::Image& img, const juce::String& folder, int firstPad)
{
    int pad = firstPad;
    juce::String error;
    for (auto& s : img.samples)
    {
        if (pad >= numPads) break;
        if (s.folder != folder || s.rightId.isNotEmpty()) continue;
        if (loadFromDisk (pad, img, s, error)) ++pad;
    }
    return pad - firstPad;
}

void Sector9Processor::audition (const disk::Image& img, const disk::SampleInfo& s)
{
    Source src;
    juce::String error;
    if (! sourceFromDisk (img, s, src, error)) return;
    setPad (previewSlot, std::move (src));
    previewStart = true;
}

bool Sector9Processor::restoreFromDisk (int pad, const juce::String& origin)
{
    const juce::File file (origin.upToFirstOccurrenceOf ("|", false, false));
    const auto id = origin.fromFirstOccurrenceOf ("|", false, false);
    juce::String error;
    auto* img = mount (file, error);
    const auto* s = img != nullptr ? img->find (id) : nullptr;
    return s != nullptr && loadFromDisk (pad, *img, *s, error);
}

void Sector9Processor::applyParameterChangesNow()
{
    cancelPendingUpdate();
    rerenderAll();
}

juce::String Sector9Processor::padDescription (int pad) const
{
    const auto& s = sources[(size_t) pad];
    if (s.empty()) return "--";
    return s.name + "  " + juce::String (s.rate / 1000.0, 2) + " kHz"
         + (s.loopEnd > s.loopStart && s.loopStart >= 0 ? "  loop" : "");
}

juce::AudioProcessorEditor* Sector9Processor::createEditor() { return new Sector9Editor (*this); }

void Sector9Processor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = params.copyState();
    for (int p = 0; p < numPads; ++p)
        state.setProperty ("pad" + juce::String (p), sources[(size_t) p].origin, nullptr);
    if (auto xml = state.createXml()) copyXmlToBinary (*xml, dest);
}

void Sector9Processor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr) return;
    auto state = juce::ValueTree::fromXml (*xml);
    if (! state.isValid()) return;
    params.replaceState (state);
    for (int p = 0; p < numPads; ++p)
    {
        const auto origin = state.getProperty ("pad" + juce::String (p)).toString();
        if (origin.contains ("|")) restoreFromDisk (p, origin);
        else if (juce::File (origin).existsAsFile()) loadPad (p, juce::File (origin));
        else if (origin.isEmpty()) clearPad (p);
    }
    applyParameterChangesNow();
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Sector9Processor(); }
