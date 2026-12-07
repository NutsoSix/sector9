#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>

namespace
{
    juce::AudioProcessor::BusesProperties makeBuses()
    {
        auto b = juce::AudioProcessor::BusesProperties()
                     .withOutput ("Out 1", juce::AudioChannelSet::stereo(), true);
        for (int i = 2; i <= Sector9Processor::numPads; ++i)
            b = b.withOutput ("Out " + juce::String (i), juce::AudioChannelSet::stereo(), false);
        return b;
    }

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
        return l;
    }

    float smplValue (const juce::StringPairArray& md, const char* key, float fallback)
    {
        return md.containsKey (key) ? md[key].getFloatValue() : fallback;
    }
}

Sector9Processor::Sector9Processor()
    : AudioProcessor (makeBuses()), params (*this, nullptr, "SECTOR9", makeParams())
{
    formats.registerBasicFormats();
    params.addParameterListener ("machine", this);
    params.addParameterListener ("drive", this);
}

Sector9Processor::~Sector9Processor()
{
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

void Sector9Processor::prepareToPlay (double sampleRate, int)
{
    hostRate = sampleRate;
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

void Sector9Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    const int machine = (int) params.getRawParameterValue ("machine")->load();
    if (machine != filterMachine) updateFilter (machine);
    const Interp interp = machines()[(size_t) machine].interp;
    const float outGain = juce::Decibels::decibelsToGain (params.getRawParameterValue ("output")->load());

    const juce::SpinLock::ScopedTryLockType lock (padLock);
    if (! lock.isLocked()) return;                       // pads are being swapped; skip one block

    const int n = buffer.getNumSamples();
    int done = 0;
    auto render = [&] (int from, int to)
    {
        for (int p = 0; p < numPads; ++p)
        {
            auto& v = voices[(size_t) p];
            const auto* ps = pads[(size_t) p].get();
            if (! v.active || ps == nullptr) continue;
            const int bus = p < getBusCount (false) && getBus (false, p)->isEnabled() ? p : 0;
            auto out = getBusBuffer (buffer, false, bus);
            const bool looped = ps->loopEnd > ps->loopStart && ps->loopStart >= 0;
            const double len = (double) ps->data.size();
            for (int i = from; i < to; ++i)
            {
                if (looped && ! v.releasing && v.pos > ps->loopEnd + 1.0)
                    v.pos -= (double) (ps->loopEnd + 1 - ps->loopStart);
                if (v.pos >= len - 1.0) { v.active = false; break; }
                double s = interpolate (ps->data, v.pos, interp);
                if (filterOn)
                {
                    const double y = fb0 * s + fb1 * v.z1 + fb2 * v.z2 - fa1 * v.w1 - fa2 * v.w2;
                    v.z2 = v.z1; v.z1 = s; v.w2 = v.w1; v.w1 = y; s = y;
                }
                if (v.releasing && (v.env *= 0.9985f) < 0.0005f) { v.active = false; break; }
                const float o = (float) s * v.gain * v.env * outGain;
                out.addSample (0, i, o);
                out.addSample (1, i, o);
                v.pos += v.step;
            }
        }
    };

    for (const auto meta : midi)
    {
        const auto msg = meta.getMessage();
        render (done, meta.samplePosition);
        done = meta.samplePosition;
        const int p = msg.getNoteNumber() - firstNote;
        if (p < 0 || p >= numPads || pads[(size_t) p] == nullptr) continue;
        auto& v = voices[(size_t) p];
        if (msg.isNoteOn())
        {
            const auto& ps = *pads[(size_t) p];
            v = {};
            v.active = true;
            v.gain = msg.getFloatVelocity();
            // Pads play at their recorded pitch; the step is the machine rate against the host rate.
            v.step = ps.rate / hostRate;
        }
        else if (msg.isNoteOff() && v.active)
            v.releasing = true;
    }
    render (done, n);
}

bool Sector9Processor::loadPad (int pad, const juce::File& file)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr || reader->lengthInSamples <= 0) return false;
    auto& s = sources[(size_t) pad];
    const int len = (int) juce::jmin<juce::int64> (reader->lengthInSamples, (juce::int64) reader->sampleRate * 60);
    s.audio.setSize ((int) juce::jmin (2u, reader->numChannels), len);
    reader->read (&s.audio, 0, len, 0, true, s.audio.getNumChannels() > 1);
    s.file = file;
    s.rate = reader->sampleRate;
    const auto& md = reader->metadataValues;             // WAV smpl chunk, as written by tools/*_reader.py
    s.root = (int) smplValue (md, "MidiUnityNote", 60.0f);
    const bool hasLoop = smplValue (md, "NumSampleLoops", 0.0f) > 0.0f;
    s.loopStart = hasLoop ? (int) smplValue (md, "Loop0Start", -1.0f) : -1;
    s.loopEnd   = hasLoop ? (int) smplValue (md, "Loop0End", -1.0f) : -1;
    rerender (pad);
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

void Sector9Processor::rerender (int pad)
{
    auto& s = sources[(size_t) pad];
    std::unique_ptr<PadSample> fresh;
    if (s.audio.getNumSamples() > 0)
    {
        const int machine = (int) params.getRawParameterValue ("machine")->load();
        fresh = std::make_unique<PadSample> (renderForMachine (s.audio, s.rate, s.root, s.loopStart, s.loopEnd,
                                                               machines()[(size_t) machine],
                                                               params.getRawParameterValue ("drive")->load()));
    }
    {
        const juce::SpinLock::ScopedLockType lock (padLock);
        std::swap (pads[(size_t) pad], fresh);
        voices[(size_t) pad].active = false;
    }
    // the previous sample is freed here, on the message thread, not on the audio thread
}

void Sector9Processor::rerenderAll()
{
    for (int p = 0; p < numPads; ++p) rerender (p);
}

juce::String Sector9Processor::padDescription (int pad) const
{
    const auto& s = sources[(size_t) pad];
    if (s.audio.getNumSamples() == 0) return "--";
    return s.file.getFileNameWithoutExtension() + "  " + juce::String (s.rate / 1000.0, 2) + " kHz"
         + (s.loopEnd > s.loopStart && s.loopStart >= 0 ? "  loop" : "");
}

juce::AudioProcessorEditor* Sector9Processor::createEditor() { return new Sector9Editor (*this); }

void Sector9Processor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = params.copyState();
    for (int p = 0; p < numPads; ++p)
        state.setProperty ("pad" + juce::String (p), sources[(size_t) p].file.getFullPathName(), nullptr);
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
        const juce::File f (state.getProperty ("pad" + juce::String (p)).toString());
        if (f.existsAsFile()) loadPad (p, f);
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Sector9Processor(); }
