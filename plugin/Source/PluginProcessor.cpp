#include <set>
#include <numeric>
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>
#include "Prefs.h"
#include "Stretch.h"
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
        l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "clip", 1 }, "Clip shape",
                                                             juce::StringArray (clipNames, (int) std::size (clipNames)), 0));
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
            // Envelope and filter. The defaults (instant attack, full sustain, release from the global
            // knob, filter open, full velocity to level) are how a pad played before these existed.
            auto secs = [] (float lo, float hi) { return juce::NormalisableRange<float> (lo, hi, 0.0f, 0.3f); };
            auto sAttr = juce::AudioParameterFloatAttributes().withLabel ("s");
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { Sector9Processor::padParam (p, "attack"), 1 }, pre + "attack", secs (0.0f, 4.0f), 0.0f, sAttr));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { Sector9Processor::padParam (p, "decay"), 1 }, pre + "decay", secs (0.005f, 8.0f), 0.5f, sAttr));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { Sector9Processor::padParam (p, "sustain"), 1 }, pre + "sustain",
                                                                juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 1.0f));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { Sector9Processor::padParam (p, "release"), 1 }, pre + "release (0 = global)",
                                                                secs (0.0f, 8.0f), 0.0f, sAttr));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { Sector9Processor::padParam (p, "cutoff"), 1 }, pre + "filter cutoff",
                                                                juce::NormalisableRange<float> (20.0f, 20000.0f, 0.0f, 0.25f), 20000.0f,
                                                                juce::AudioParameterFloatAttributes().withLabel ("Hz")));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { Sector9Processor::padParam (p, "reso"), 1 }, pre + "filter resonance",
                                                                juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.0f));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { Sector9Processor::padParam (p, "velcut"), 1 }, pre + "velocity to cutoff",
                                                                juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.0f));
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { Sector9Processor::padParam (p, "vellevel"), 1 }, pre + "velocity to level",
                                                                juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 1.0f));
        }
        for (int m = 1; m <= Sector9Processor::numMacros; ++m)          // MOD sources; last, so earlier parameters keep their places
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "macro" + juce::String (m), 1 }, "Macro " + juce::String (m),
                                                                juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.0f));
        // Zones set to a MIDI channel (Roland performance parts): play only on it, or on any channel (one keyboard
        // plays every part, layered). Session version 6.
        l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "partchannels", 1 }, "Part channels",
                                                             juce::StringArray { "Own channel", "Any channel" }, 0));
        // REF SYS (0.4.0): Out 1 played on a reference hi-fi system in a listening room. Last, so every earlier
        // parameter keeps its place; off by default, so older sessions sound as they did.
        auto pct = juce::AudioParameterFloatAttributes().withLabel ("%");
        l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "ref_on", 1 }, "Ref sys on", false));
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "ref_room", 1 }, "Ref sys room",
                                                            juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 30.0f, pct));
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "ref_stage", 1 }, "Ref sys stage",
                                                            juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 50.0f, pct));
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "ref_wall", 1 }, "Ref sys wall bass",
                                                            juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 50.0f, pct));
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "ref_mix", 1 }, "Ref sys mix",
                                                            juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 100.0f, pct));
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
    params.addParameterListener ("clip", this);
    for (int m = 0; m < numMacros; ++m) macroRaw[(size_t) m] = params.getRawParameterValue ("macro" + juce::String (m + 1));
    refOn = params.getRawParameterValue ("ref_on");     refRoom = params.getRawParameterValue ("ref_room");
    refStage = params.getRawParameterValue ("ref_stage"); refWall = params.getRawParameterValue ("ref_wall");
    refMix = params.getRawParameterValue ("ref_mix");
    for (int p = 0; p < numPads; ++p)
        padParams[(size_t) p] = { params.getRawParameterValue (padParam (p, "tune")), params.getRawParameterValue (padParam (p, "level")),
                                  params.getRawParameterValue (padParam (p, "pan")), params.getRawParameterValue (padParam (p, "out")),
                                  params.getRawParameterValue (padParam (p, "choke")),
                                  params.getRawParameterValue (padParam (p, "attack")), params.getRawParameterValue (padParam (p, "decay")),
                                  params.getRawParameterValue (padParam (p, "sustain")), params.getRawParameterValue (padParam (p, "release")),
                                  params.getRawParameterValue (padParam (p, "cutoff")), params.getRawParameterValue (padParam (p, "reso")),
                                  params.getRawParameterValue (padParam (p, "velcut")), params.getRawParameterValue (padParam (p, "vellevel")) };
    if (const int m = Prefs::get().startMachine(); m >= 0 && m < (int) machines().size())   // PREFS: machine for new instances
        if (auto* prm = params.getParameter ("machine")) prm->setValueNotifyingHost (prm->convertTo0to1 ((float) m));
    for (auto* prm : getParameters())
        if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (prm))
        {
            learnables.push_back (r);
            const bool listened = r->paramID == "machine" || r->paramID == "drive" || r->paramID == "clip";   // re-renders samples
            learnRaw.push_back (listened ? nullptr : params.getRawParameterValue (r->paramID));
        }
    ccPending.reset (new std::atomic<float>[learnables.size()]);
    for (size_t i = 0; i < learnables.size(); ++i) ccPending[i] = -1.0f;
    for (int s = 0; s < ccSlots; ++s) { unmapSlot (s); ccLast[(size_t) s] = -1; }
    startTimer (30);
}

int Sector9Processor::learnableIndex (const juce::String& paramId) const
{
    for (size_t i = 0; i < learnables.size(); ++i) if (learnables[i]->paramID == paramId) return (int) i;
    return -1;
}

void Sector9Processor::learn (const juce::String& paramId) { learnIndex = learnableIndex (paramId); ++midiMapVersion; }

juce::String Sector9Processor::learning() const
{
    const int i = learnIndex.load();
    return i >= 0 ? learnables[(size_t) i]->paramID : juce::String();
}

void Sector9Processor::forget (const juce::String& paramId)
{
    const int idx = learnableIndex (paramId);
    for (auto it = midiMap.begin(); it != midiMap.end();)
        if (it->second == idx) { unmapSlot (it->first); it = midiMap.erase (it); } else ++it;
    ++midiMapVersion;
}

static const char* const ccModeTags[] = { "", "soft", "rel64", "rel2c" };

Sector9Processor::CcMode Sector9Processor::ccMode (const juce::String& paramId) const
{
    const int idx = learnableIndex (paramId);
    for (auto [slot, i] : midiMap) if (i == idx) return (CcMode) ccModeOf[slot].load();
    return CcMode::absolute;
}

void Sector9Processor::setCcMode (const juce::String& paramId, CcMode m)
{
    const int idx = learnableIndex (paramId);
    for (auto [slot, i] : midiMap) if (i == idx) ccModeOf[slot] = (int) m;
    ++midiMapVersion;
}

juce::String Sector9Processor::ccFor (const juce::String& paramId) const
{
    const int idx = learnableIndex (paramId);
    for (auto [slot, i] : midiMap)
        if (i == idx) return "CC " + juce::String (slot % ccPerChannel) + " CH " + juce::String (slot / ccPerChannel + 1);
    return {};
}

juce::String Sector9Processor::midiMapText() const
{
    juce::StringArray parts;
    for (auto [slot, i] : midiMap)
    {
        const int m = ccModeOf[slot].load();
        parts.add (juce::String (slot / ccPerChannel + 1) + ":" + juce::String (slot % ccPerChannel) + "=" + learnables[(size_t) i]->paramID
                   + (m > 0 && m < 4 ? "/" + juce::String (ccModeTags[m]) : juce::String()));
    }
    return parts.joinIntoString (";");
}

void Sector9Processor::setMidiMap (const juce::String& text)
{
    midiMap.clear();
    for (int s = 0; s < ccSlots; ++s) unmapSlot (s);
    for (auto& part : juce::StringArray::fromTokens (text, ";", {}))
    {
        const int ch = part.upToFirstOccurrenceOf (":", false, false).getIntValue();
        const int cc = part.fromFirstOccurrenceOf (":", false, false).upToFirstOccurrenceOf ("=", false, false).getIntValue();
        const auto target = part.fromFirstOccurrenceOf ("=", false, false);
        const int idx = learnableIndex (target.upToFirstOccurrenceOf ("/", false, false));
        int mode = 0;
        for (int m = 1; m < 4; ++m) if (target.fromFirstOccurrenceOf ("/", false, false) == ccModeTags[m]) mode = m;
        if (ch < 1 || ch > 16 || cc < 0 || cc >= ccPerChannel || idx < 0) continue;     // unknown or damaged: skipped
        const int slot = (ch - 1) * ccPerChannel + cc;
        for (auto it = midiMap.begin(); it != midiMap.end();)                            // one CC per parameter
            if (it->second == idx) { unmapSlot (it->first); it = midiMap.erase (it); } else ++it;
        midiMap[slot] = idx;
        ccModeOf[slot] = mode;
        ccTarget[slot] = idx;
    }
    ++midiMapVersion;
}

// A program plays through the keys pad's controls (tune, level, pan, out, ENV, FILTER). Each zone adds its
// root, tune, pan, play mode and level; an X-Fade zone's level follows velocity. Key-up zones play to
// their end, unlooped: the release layer's own envelope is not read.
// Round robin: of the zones in one group that this hit would sound, only one plays, the next in zone order
// each hit (counted per group; a new or edited keymap starts each group again at its first zone).
void Sector9Processor::startZones (const Keymap& km, int note, int vel, bool release, int voiceLimit, int keysPad, int channel)
{
    auto hits = [&] (const Keymap::Z& z)
    {
        return (z.channel == 0 || channel == 0 || z.channel == channel)        // a performance part's own channel
            && z.onRelease == release && note >= z.loKey && note <= z.hiKey && vel >= z.loVel && vel <= z.hiVel;
    };
    if (rrKeymap != &km) { rrKeymap = &km; rrNext.fill (0); }
    std::array<int, rrGroups + 1> inGroup {}, turn {};
    for (auto& z : km.zones) if (z.rr > 0 && hits (z)) ++inGroup[(size_t) z.rr];
    for (int g = 1; g <= rrGroups; ++g)
        if (inGroup[(size_t) g] > 0) turn[(size_t) g] = (int) (rrNext[(size_t) g]++ % (juce::uint32) inGroup[(size_t) g]);
    std::array<int, rrGroups + 1> seen {};
    for (size_t zi = 0; zi < km.zones.size(); ++zi)
    {
        const auto& z = km.zones[zi];
        if (! hits (z)) continue;
        if (z.rr > 0 && seen[(size_t) z.rr]++ != turn[(size_t) z.rr]) continue;   // not this group's turn
        {
            if (const auto* ps = pads[(size_t) z.slot].load())
            {
                const int root = z.root >= 0 ? z.root : ps->rootNote;
                const double keys = z.fixedPitch ? 0.0 : (note - root) * z.keyTrack;     // key follow: S-7xx Pitch KF n/8
                if (auto* v = startNote (z.slot, note, vel / 127.0f, std::pow (2.0, (keys + z.tune) / 12.0), voiceLimit, keysPad))
                {
                    // A velocity fade is two straight lines through 50 % at fadeMid (64: about v / 127).
                    const float rise = vel <= z.fadeMid ? 0.5f * (float) vel / (float) z.fadeMid
                                                        : 0.5f + 0.5f * (float) (vel - z.fadeMid) / (float) (127 - z.fadeMid);
                    // Pan per hit (S-7xx Rnd / Ky+ / Ky- / Alt; Owner's Manual Advanced 3-26: Ky+ puts A0 at L32,
                    // C4 at 0, C7 at R32; straight lines between those points are our reading of the diagram)
                    const float keyPan = note <= 60 ? (float) (note - 60) / 39.0f : (float) (note - 60) / 36.0f;
                    float pan = z.pan;
                    if (z.panMode == 1) pan = nextRandom();
                    else if (z.panMode == 2) pan = juce::jlimit (-1.0f, 1.0f, keyPan);
                    else if (z.panMode == 3) pan = juce::jlimit (-1.0f, 1.0f, -keyPan);
                    else if (z.panMode == 4) { auto& side = altPan[zi % altPan.size()]; pan = side != 0 ? 1.0f : -1.0f; side ^= 1; }
                    v->zonePan = pan;
                    v->playMode = release ? 4 : z.playMode;
                    v->zoneLevel = z.level * (z.velFade == 1 ? rise : z.velFade == 2 ? 1.0f - rise : 1.0f);
                    v->ownVel = z.ownVel; v->velDb = z.velDb;
                    if (z.envA >= 0.0f && ! release)       // the zone's own envelope (E-mu), in place of the pad's ENV
                    {
                        v->ownEnv = true;
                        v->envA = z.envA; v->envD = z.envD; v->envS = z.envS; v->envR = z.envR;
                        v->holdLeft = z.envH * hostRate;
                        v->attacking = z.envA > 0.0005f;
                        v->env = v->attacking ? 0.0f : 1.0f;
                    }
                }
            }
        }
    }
}

void Sector9Processor::handleController (const juce::MidiMessage& msg)
{
    const int cc = msg.getControllerNumber();
    if (cc >= ccPerChannel) return;
    const int slot = (msg.getChannel() - 1) * ccPerChannel + cc;
    const int v = msg.getControllerValue();
    if (cc == 1) modWheel = (float) v / 127.0f;            // also a MOD page source, learned or not
    const int last = std::exchange (ccLast[(size_t) slot], v);
    if (const int l = learnIndex.exchange (-1); l >= 0) { ccModeOf[slot] = 0; ccTarget[slot] = l; learnedSlot = slot; }
    const int i = ccTarget[slot].load();
    if (i < 0) return;
    auto* prm = learnables[(size_t) i];
    auto* raw = learnRaw[(size_t) i];
    // where the parameter is now: a value still on its way to the host, else what the engine reads
    float now = ccPending[(size_t) i].load();
    if (now < 0.0f) now = raw != nullptr ? prm->convertTo0to1 (raw->load()) : prm->getValue();
    const int steps = prm->isDiscrete() ? juce::jmax (2, prm->getNumSteps()) : 128;     // positions across the range
    float to;
    switch ((CcMode) ccModeOf[slot].load())
    {
        case CcMode::rel64:
        case CcMode::rel2c:
        {
            const int d = (CcMode) ccModeOf[slot].load() == CcMode::rel64 ? v - 64 : (v < 64 ? v : v - 128);
            if (d == 0) return;
            to = juce::jlimit (0.0f, 1.0f, now + (float) d / (float) (steps - 1));
            break;
        }
        case CcMode::soft:
        {
            // Takes over once the controller reaches the value (within one position) or passes it since
            // its last message; until then the CC is ignored.
            to = (float) v / 127.0f;
            const float near = 1.0f / (float) (juce::jmin (steps, 128) - 1);
            const float prev = last >= 0 ? (float) last / 127.0f : to;
            const bool crossed = (prev - now) * (to - now) <= 0.0f && last >= 0;
            if (std::abs (to - now) > near && ! crossed) return;
            break;
        }
        default: to = (float) v / 127.0f;
    }
    if (raw != nullptr) raw->store (prm->convertFrom0to1 (to));
    ccPending[(size_t) i] = to;
}

void Sector9Processor::flushMidiControl()
{
    if (const int s = learnedSlot.exchange (-1); s >= 0)
    {
        const int idx = ccTarget[s].load();
        for (auto it = midiMap.begin(); it != midiMap.end();)          // the parameter's old CC lets go
            if (it->second == idx && it->first != s) { unmapSlot (it->first); it = midiMap.erase (it); } else ++it;
        if (idx >= 0) midiMap[s] = idx;
        ++midiMapVersion;
    }
    for (size_t i = 0; i < learnables.size(); ++i)
        if (const float v = ccPending[i].exchange (-1.0f); v >= 0.0f)
            learnables[i]->setValueNotifyingHost (v);
}

Sector9Processor::~Sector9Processor()
{
    *alive = false;
    loader.removeAllJobs (true, 10000);
    stopTimer();
    params.removeParameterListener ("machine", this);
    params.removeParameterListener ("drive", this);
    params.removeParameterListener ("clip", this);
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
    refSys.prepare (sampleRate);
    refDryL.assign ((size_t) maxBlock, 0.0f);
    refDryR.assign ((size_t) maxBlock, 0.0f);
    refWasOn = false;
}

// REF SYS on Out 1 only (pads routed to their own outputs stay dry, for the host to treat). Zero latency;
// Mix blends the dry Out 1 back in. No allocation: the dry copy goes through buffers sized in prepareToPlay.
void Sector9Processor::processReferenceSystem (juce::AudioBuffer<float>& buffer) noexcept
{
    const bool on = refOn != nullptr && refOn->load() > 0.5f;
    if (! on || refDryL.empty() || buffer.getNumChannels() < 2) { refWasOn = false; return; }
    if (! refWasOn) { refSys.reset(); refWasOn = true; }
    const s9::ReferenceSystem::Params rp { refRoom->load() * 0.01f, refStage->load() * 0.01f, refWall->load() * 0.01f };
    const float wet = juce::jlimit (0.0f, 1.0f, refMix->load() * 0.01f);
    float* l = buffer.getWritePointer (0);
    float* r = buffer.getWritePointer (1);
    const int n = buffer.getNumSamples(), cap = (int) refDryL.size();
    for (int done = 0; done < n;)
    {
        const int m = juce::jmin (cap, n - done);
        float* L = l + done; float* R = r + done;
        if (wet < 1.0f) { std::copy (L, L + m, refDryL.data()); std::copy (R, R + m, refDryR.data()); }
        refSys.process (L, R, m, rp);
        if (wet < 1.0f)
            for (int i = 0; i < m; ++i)
            {
                L[i] = refDryL[(size_t) i] + wet * (L[i] - refDryL[(size_t) i]);
                R[i] = refDryR[(size_t) i] + wet * (R[i] - refDryR[(size_t) i]);
            }
        done += m;
    }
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

Sector9Processor::Voice* Sector9Processor::startNote (int pad, int note, float velocity, double pitchRatio, int machineVoices, int ctl)
{
    const auto* ps = pads[(size_t) pad].load();
    if (ps == nullptr || ps->length() < 2) return nullptr;
    if (ctl == -2) ctl = pad < numPads ? pad : -1;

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
    slot->ctl = ctl;
    slot->note = note;
    slot->gain = velocity;
    slot->step = ps->rate / hostRate * pitchRatio;
    if (ctl >= 0 && padParams[(size_t) ctl].attack->load() > 0.0005f) { slot->env = 0.0f; slot->attacking = true; }
    slot->age = ++voiceAge;
    slot->filtered = filterOn;
    slot->rnd = nextRandom();
    slot->held = nextRandom();
    if (pad < numPads) { lastTriggeredPad = pad; ++padHits[(size_t) pad]; }
    return slot;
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
        auto out = getBusBuffer (buffer, false, padBus (v.ctl >= 0 ? v.ctl : numPads));
        float gl = 1.0f, gr = 1.0f, velGain = v.gain, sustain = 1.0f, attackInc = 1.0f, decayMul = 0.0f;
        double step = v.step;
        bool padFilter = false;
        double sa1 = 0, sa2 = 0, sa3 = 0, sk = 0;
        // Modulation for the next chunk: offsets in semitones, octaves, pan and dB
        const PadMod* pm = v.ctl >= 0 ? &mods[(size_t) v.ctl] : nullptr;
        double mPitch = 0.0, mCut = 0.0;
        float mPan = 0.0f, mLevel = 0.0f;
        bool cutMod = false;
        const double bpm = hostBpm.load() > 0.0 ? hostBpm.load() : 120.0;
        auto modulate = [&] (int at, int len)                  // at: the chunk's first sample in this block
        {
            mPitch = mCut = 0.0; mPan = mLevel = 0.0f; cutMod = false;
            if (pm == nullptr) return;
            const int shape = pm->lfoShape.load(), sync = pm->lfoSync.load();
            static constexpr double perBeat[] = { 0.0, 0.5, 1.0, 2.0, 4.0 };
            const double hz = lfoHz (*pm, bpm);
            const double ppqAt = blockPpq + at * bpm / 60.0 / hostRate;    // the clock at this chunk
            // LFO: the voice's own (restarted by the hit), or the pad's running one
            double phase = v.lfoPhase;
            float held = v.held;
            if (pm->lfoFree.load() != 0)
            {
                if (sync > 0 && sync < 5)
                {
                    const double cycles = ppqAt * perBeat[sync];
                    phase = cycles - std::floor (cycles);
                    // S+H on the beat: the same value for the same cycle on every pass
                    auto h = (juce::uint32) (juce::int64) std::floor (cycles) * 2654435761u ^ (juce::uint32) v.ctl * 40503u;
                    h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
                    held = (float) (h & 0xFFFFFF) / (float) 0x7FFFFF - 1.0f;
                }
                else
                {
                    const double ph = padLfoPhase[(size_t) v.ctl] + hz * at / hostRate;
                    phase = ph - std::floor (ph);
                    held = padHeld[(size_t) v.ctl];
                }
            }
            const int stepIndex = pm->stepBar.load() != 0
                                    ? ((int) std::floor ((ppqAt - blockBarPpq) * 4.0) % 16 + 16) % 16
                                    : (int) (v.elapsed / (hostRate * 15.0 / bpm)) % 16;
            for (auto& s : pm->slots)
            {
                const int src = s.src.load(), dst = s.dst.load();
                const float amt = s.amount.load();
                if (src == srcOff || amt == 0.0f) continue;
                const float x = src == srcLfo ? lfoValue (shape, phase, held)
                              : src == srcStep ? (float) ((pm->steps.load() >> stepIndex) & 1)
                              : src == srcVelocity ? v.gain
                              : src == srcModWheel ? modWheel.load()
                              : src == srcRandom ? v.rnd
                              : src == srcEnvelope ? v.env
                              : src >= srcMacro1 && src <= srcMacro4 ? macroRaw[(size_t) (src - srcMacro1)]->load() : 0.0f;
                const float a = amt * x;
                switch (dst)
                {
                    case dstPitch:  mPitch += 12.0 * a; break;
                    case dstCutoff: mCut += 4.0 * a; cutMod = true; break;
                    case dstPan:    mPan += a; break;
                    case dstLevel:  mLevel += 24.0f * a; break;
                    case dstStart:  if (v.elapsed == 0.0) v.pos += juce::jlimit (0.0, 1.0, (double) a) * (v.sample->length() - 2); break;
                    default: break;
                }
            }
            const double next = v.lfoPhase + hz * len / hostRate;
            if (next >= 1.0) v.held = nextRandom();      // S+H: a new value each cycle
            v.lfoPhase = next - std::floor (next);
            v.elapsed += len;
        };
        auto setup = [&]
        {
        gl = gr = 1.0f; step = v.step * std::exp2 (mPitch / 12.0); padFilter = false;
        if (v.ctl >= 0)
        {
            const auto& pp = padParams[(size_t) v.ctl];
            const float level = juce::Decibels::decibelsToGain (pp.level->load() + mLevel, -48.0f), pan = juce::jlimit (-1.0f, 1.0f, pp.pan->load() + v.zonePan + mPan);
            gl = level * juce::jmin (1.0f, 1.0f - pan);     // balance law: centre leaves both sides at full level
            gr = level * juce::jmin (1.0f, 1.0f + pan);
            step *= std::exp2 (pp.tune->load() / 12.0);
            velGain = v.ownVel ? juce::Decibels::decibelsToGain (-v.velDb * (127.0f - 127.0f * v.gain) / 126.0f, -200.0f)
                               : 1.0f - pp.velLevel->load() * (1.0f - v.gain);
            // Envelope: linear attack, then exponential decay to the sustain level (-80 dB in `decay`).
            sustain = v.ownEnv ? v.envS : pp.sustain->load();
            attackInc = (float) (1.0 / (juce::jmax (0.0005f, v.ownEnv ? v.envA : pp.attack->load()) * hostRate));
            decayMul = (float) std::exp (std::log (0.0001) / (juce::jmax (0.005f, v.ownEnv ? v.envD : pp.decay->load()) * hostRate));
            // 12 dB/oct resonant low-pass (TPT state variable). Velocity can close it by up to 4 octaves.
            const double cutoff = juce::jlimit (20.0, 20000.0, pp.cutoff->load() * std::exp2 (pp.velCut->load() * (v.gain - 1.0) * 4.0 + mCut));
            if (cutoff < 19900.0 || pp.reso->load() > 0.0f || cutMod)     // modulated: stays on, so no state jumps
            {
                padFilter = true;
                const double g = std::tan (juce::MathConstants<double>::pi * juce::jmin (cutoff, 0.45 * hostRate) / hostRate);
                sk = 1.0 / (0.7071 * std::pow (14.0, (double) pp.reso->load()));      // Q 0.71 .. 10
                sa1 = 1.0 / (1.0 + g * (g + sk)); sa2 = g * sa1; sa3 = g * sa2;
            }
        }
        };
        const int n = ps.length(), chans = ps.data.getNumChannels();
        // "Loop until release" stops looping at note-off and plays on to the end.
        bool looped = ps.looped() && ! ((ps.loopType == 2 || v.playMode == 2) && v.releasing) && ! v.loopDone
                      && v.playMode != 3 && v.playMode != 4;
        const bool timed = looped && ps.loopType == 3;
        const double dwell = ps.dwellMs * 0.001 * hostRate;
        const bool alternate = looped && ps.loopType == 1;
        const int ls = looped ? ps.loopStart : -1, le = looped ? ps.loopEnd : -1;
        for (int c0 = from; c0 < to && v.sample != nullptr; c0 += 32)
        {
        const int c1 = juce::jmin (to, c0 + 32);
        modulate (c0, c1 - c0);
        setup();
        for (int i = c0; i < c1; ++i)
        {
            if (alternate)
            {
                // v.pos is the unfolded phase; keep it bounded (one ping-pong period = 2 x length).
                const double period = 2.0 * (le - ls);
                if (v.pos > le + period) v.pos -= period;
            }
            else if (looped && v.pos > le + 1.0)
            {
                if (timed && v.loopedFor >= dwell) { v.loopDone = true; looped = false; }   // time is up: play on
                else v.pos -= (double) (le + 1 - ls);
            }
            if (timed && looped && v.pos >= ls) v.loopedFor += 1.0;
            if (! looped && v.pos >= n - 1.0) { v.sample = nullptr; break; }
            if (v.releasing) { if ((v.env *= v.envMul) < 0.0001f) { v.sample = nullptr; break; } }
            else if (v.attacking) { if ((v.env += attackInc) >= 1.0f) { v.env = 1.0f; v.attacking = false; } }
            else if (v.holdLeft > 0.0) v.holdLeft -= 1.0;
            else if (v.env != sustain)
            {
                v.env = sustain + (v.env - sustain) * decayMul;
                if (v.ownEnv && sustain <= 0.0f && v.env < 0.0001f) { v.sample = nullptr; break; }   // decayed to silence
            }
            if (v.fading && (v.fade -= fadeStep) <= 0.0f) { v.sample = nullptr; break; }
            const float g = velGain * v.zoneLevel * v.env * v.fade * outGain;
            // A mono sample is computed once and sent to both sides (the two results would be identical).
            for (int c = 0; c < juce::jmin (chans, 2); ++c)
            {
                const auto* d = ps.data.getReadPointer (c);
                double s = alternate ? interpolate (d, n, foldAlternate (v.pos, ls, le), interp, ls, le,
                                                    v.pos > le ? Seam::mirrorBoth : Seam::mirrorEnd)
                                     : interpolate (d, n, v.pos, interp, looped ? ls : -1, looped ? le : -1);
                if (v.filtered && filterOn)
                {
                    auto* z = v.z[c];
                    const double y = fb0 * s + fb1 * z[0] + fb2 * z[1] - fa1 * z[2] - fa2 * z[3];
                    z[1] = z[0]; z[0] = s; z[3] = z[2]; z[2] = y; s = y;
                }
                if (padFilter)
                {
                    auto* f = v.svf[c];
                    const double v3 = s - f[1], v1 = sa1 * f[0] + sa2 * v3, v2 = f[1] + sa2 * f[0] + sa3 * v3;
                    f[0] = 2.0 * v1 - f[0]; f[1] = 2.0 * v2 - f[1];
                    s = v2;
                }
                if (chans > 1) out.addSample (c, i, (float) s * g * (c == 0 ? gl : gr));
                else { out.addSample (0, i, (float) s * g * gl); out.addSample (1, i, (float) s * g * gr); }
            }
            v.pos += step;
        }
        }
    }
}

double Sector9Processor::lfoHz (const PadMod& m, double bpm)
{
    static constexpr double perBeat[] = { 0.0, 0.5, 1.0, 2.0, 4.0 };
    const int sync = m.lfoSync.load();
    return sync > 0 && sync < 5 ? bpm / 60.0 * perBeat[sync] : (double) juce::jlimit (0.01f, 50.0f, m.lfoHz.load());
}

float Sector9Processor::lfoValue (int shape, double phase, float held)
{
    const float p = (float) phase;
    switch (shape)
    {
        case 1:  return p < 0.25f ? 4.0f * p : p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f;   // triangle from 0, rising
        case 2:  return 1.0f - 2.0f * p;                                                       // saw down
        case 3:  return p < 0.5f ? 1.0f : -1.0f;
        case 4:  return held;
        default: return std::sin (juce::MathConstants<float>::twoPi * p);
    }
}

juce::String Sector9Processor::modText() const
{
    // "pad=src,dst,amt;src,dst,amt;...|shape,hz,sync,free|steps,bar" for pads that differ from the default, joined
    // by "/". Session version 2 wrote "|shape,hz,sync|steps": read as restarted by each hit.
    juce::StringArray padTexts;
    for (int p = 0; p < numPads; ++p)
    {
        const auto& m = mods[(size_t) p];
        bool used = m.steps.load() != 0 || m.lfoShape.load() != 0 || m.lfoSync.load() != 0 || m.lfoHz.load() != 2.0f
                    || m.lfoFree.load() != 0 || m.stepBar.load() != 0;
        juce::StringArray slots;
        for (auto& s : m.slots)
        {
            used |= s.src.load() != srcOff;
            slots.add (juce::String (s.src.load()) + "," + juce::String (s.dst.load()) + "," + juce::String (s.amount.load(), 4));
        }
        if (used)
            padTexts.add (juce::String (p) + "=" + slots.joinIntoString (";") + "|" + juce::String (m.lfoShape.load()) + "," + juce::String (m.lfoHz.load(), 4)
                      + "," + juce::String (m.lfoSync.load()) + "," + juce::String (m.lfoFree.load()) + "|" + juce::String (m.steps.load())
                      + "," + juce::String (m.stepBar.load()));
    }
    return padTexts.joinIntoString ("/");
}

void Sector9Processor::setModText (const juce::String& text)
{
    for (auto& m : mods)
    {
        for (auto& s : m.slots) { s.src = (int) srcOff; s.dst = (int) dstPitch; s.amount = 0.0f; }
        m.lfoShape = 0; m.lfoHz = 2.0f; m.lfoSync = 0; m.steps = 0; m.lfoFree = 0; m.stepBar = 0;
    }
    for (auto& entry : juce::StringArray::fromTokens (text, "/", {}))
    {
        const int p = entry.upToFirstOccurrenceOf ("=", false, false).getIntValue();
        if (p < 0 || p >= numPads || ! entry.containsChar ('=')) continue;
        auto& m = mods[(size_t) p];
        const auto parts = juce::StringArray::fromTokens (entry.fromFirstOccurrenceOf ("=", false, false), "|", {});
        const auto slots = juce::StringArray::fromTokens (parts[0], ";", {});
        for (int k = 0; k < juce::jmin (modSlots, slots.size()); ++k)
        {
            const auto f = juce::StringArray::fromTokens (slots[k], ",", {});
            if (f.size() != 3) continue;
            m.slots[(size_t) k].src = juce::jlimit (0, numModSources - 1, f[0].getIntValue());
            m.slots[(size_t) k].dst = juce::jlimit (0, numModDests - 1, f[1].getIntValue());
            m.slots[(size_t) k].amount = juce::jlimit (-1.0f, 1.0f, f[2].getFloatValue());
        }
        const auto lfo = juce::StringArray::fromTokens (parts[1], ",", {});
        if (lfo.size() >= 3)
        {
            m.lfoShape = juce::jlimit (0, 4, lfo[0].getIntValue());
            m.lfoHz = juce::jlimit (0.01f, 50.0f, lfo[1].getFloatValue());
            m.lfoSync = juce::jlimit (0, 4, lfo[2].getIntValue());
            m.lfoFree = lfo.size() >= 4 && lfo[3].getIntValue() != 0 ? 1 : 0;
        }
        const auto st = juce::StringArray::fromTokens (parts[2], ",", {});
        m.steps = st[0].getIntValue() & 0xFFFF;
        m.stepBar = st.size() >= 2 && st[1].getIntValue() != 0 ? 1 : 0;
    }
}

void Sector9Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();
    bool playing = false;
    if (auto* ph = getPlayHead())
        if (const auto pos = ph->getPosition())
        {
            if (const auto bpm = pos->getBpm()) hostBpm = *bpm;
            if (const auto ppq = pos->getPpqPosition(); ppq.hasValue() && pos->getIsPlaying())
            {
                playing = true;
                blockPpq = *ppq;
                const auto bar = pos->getPpqPositionOfLastBarStart();
                blockBarPpq = bar.hasValue() ? *bar : std::floor (*ppq / 4.0) * 4.0;
            }
        }
    if (! playing)                                               // our own clock, carrying on from the host's
    {
        blockPpq = ownPpq;
        blockBarPpq = std::floor (ownPpq / 4.0) * 4.0;
    }
    hostPlaying = playing;

    const int machine = (int) params.getRawParameterValue ("machine")->load();
    if (machine != filterMachine) updateFilter (machine);
    const auto& spec = machines()[(size_t) machine];
    const float outGain = juce::Decibels::decibelsToGain (params.getRawParameterValue ("output")->load());
    const float release = params.getRawParameterValue ("release")->load();
    const bool keysMode = params.getRawParameterValue ("mode")->load() > 0.5f;
    const bool anyChannel = params.getRawParameterValue ("partchannels")->load() > 0.5f;     // every part from one channel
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
                if (const auto* km = keymap.load())          // a program: every zone the key and velocity fall in
                {
                    noteVelocity[(size_t) note] = (juce::uint8) msg.getVelocity();
                    startZones (*km, note, msg.getVelocity(), false, spec.voices, keysPad, anyChannel ? 0 : msg.getChannel());
                }
                else if (const auto* ps = pads[(size_t) keysPad].load())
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
        else if (msg.isController())
        {
            ++midiActivity;
            handleController (msg);
        }
        else if (msg.isNoteOff())
        {
            // In Pads mode one-shots play to the end, like drum pads on the hardware, and looped
            // samples release. In Keys mode every note releases, like a keyboard sampler's envelope.
            for (auto& v : voices)
                if (v.sample != nullptr && v.note == msg.getNoteNumber() && ! v.releasing && (keysMode || v.sample->looped())
                    && v.playMode != 4)                       // a program zone set to play to the end ignores note-off
                {
                    const float own = v.ownEnv ? juce::jmax (0.01f, v.envR)
                                    : v.ctl >= 0 ? padParams[(size_t) v.ctl].release->load() : 0.0f;
                    v.releasing = true;
                    v.attacking = false;
                    v.holdLeft = 0.0;
                    v.envMul = (float) std::exp (std::log (0.0001) / ((own > 0.0f ? own : release) * hostRate));
                }
            if (const auto* km = keymap.load(); km != nullptr && keysMode && km->hasRelease)   // key-up zones sound now
                startZones (*km, msg.getNoteNumber(), juce::jmax (1, (int) noteVelocity[(size_t) msg.getNoteNumber()]), true, spec.voices, keysPad,
                            anyChannel ? 0 : msg.getChannel());
        }
        else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            for (auto& v : voices) if (v.sample != nullptr) v.fading = true;
    }
    renderVoices (buffer, done, n, spec.interp, outGain);
    processReferenceSystem (buffer);            // Out 1 = channels 0 and 1 of the main bus

    int active = 0;
    for (auto& v : voices) active += v.sample != nullptr ? 1 : 0;
    activeVoiceCount = active;
    const double tempo = hostBpm.load() > 0.0 ? hostBpm.load() : 120.0;
    ownPpq = blockPpq + n * tempo / 60.0 / hostRate;
    for (int p = 0; p < numPads; ++p)                           // free unsynced LFOs run on, voices or not
    {
        const double next = padLfoPhase[(size_t) p] + lfoHz (mods[(size_t) p], tempo) * n / hostRate;
        if (next >= 1.0) padHeld[(size_t) p] = nextRandom();
        padLfoPhase[(size_t) p] = next - std::floor (next);
    }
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
    UndoGroup group (*this, "load folder " + folder.getFileName());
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
    if (pad < numPads) missing[(size_t) pad].clear();         // anything put on the pad replaces a missing file
    if (recording && pad < numPads)
    {
        if (undoDepth == 0) openStep ("pad " + juce::String (pad + 1));
        auto& step = undoSteps.back().pads;
        if (std::none_of (step.begin(), step.end(), [&] (const auto& e) { return e.first == pad; }))
            step.push_back ({ pad, sources[(size_t) pad] });       // what the pad held before this action
    }
    sources[(size_t) pad] = std::move (source);
    rerender (pad);
}

void Sector9Processor::openStep (juce::String what)
{
    undoSteps.push_back ({ std::move (what), {} });
    if (undoSteps.size() > maxUndo) undoSteps.erase (undoSteps.begin());
}

bool Sector9Processor::undo()
{
    while (! undoSteps.empty() && undoSteps.back().pads.empty() && ! undoSteps.back().zones.has_value()) undoSteps.pop_back();
    if (undoSteps.empty()) return false;
    auto step = std::move (undoSteps.back());
    undoSteps.pop_back();
    const juce::ScopedValueSetter<bool> quiet (recording, false);
    for (auto& [pad, src] : step.pads) setPad (pad, std::move (src));
    if (step.zones.has_value())
    {
        liveZones = std::move (step.zones->zones);
        zoneFrom = std::move (step.zones->from);
        zoneSlots.clear();
        for (int f : zoneFrom) zoneSlots.push_back (slotOf (f));
        zoneGesture = false;
        zonesChanged();
    }
    return true;
}

Sector9Processor::Source Sector9Processor::slice (const Source& from, int start, int end, int number)
{
    Source s;
    start = juce::jlimit (0, from.audio.getNumSamples(), start);
    end = juce::jlimit (start, from.audio.getNumSamples(), end);
    const int len = end - start;
    s.audio.setSize (juce::jmax (1, from.audio.getNumChannels()), len);
    for (int c = 0; c < s.audio.getNumChannels() && len > 0; ++c)
        s.audio.copyFrom (c, 0, from.audio, juce::jmin (c, from.audio.getNumChannels() - 1), start, len);
    // Short fades so a cut that lands mid-waveform can't click: 0.5 ms in, 3 ms out.
    const int fin = juce::jmin (len / 4, (int) (0.0005 * from.rate)), fout = juce::jmin (len / 4, (int) (0.003 * from.rate));
    if (fin > 0) s.audio.applyGainRamp (0, fin, 0.0f, 1.0f);
    if (fout > 0) s.audio.applyGainRamp (len - fout, fout, 1.0f, 0.0f);
    s.rate = from.rate;
    s.root = from.root;
    auto stem = from.name;                       // "BREAK S03" -> "BREAK": slicing a slice doesn't stack numbers
    if (stem.length() > 4 && stem.substring (stem.length() - 4).matchesWildcard (" S??", false)
        && stem.getLastCharacters (2).containsOnly ("0123456789"))
        stem = stem.dropLastCharacters (4);
    s.name = stem + " S" + juce::String (number).paddedLeft ('0', 2);
    // Ranges are kept relative to the original, so slicing a slice still restores.
    const auto base = from.origin.upToFirstOccurrenceOf ("#", false, false);
    const int offset = from.origin.contains ("#") ? from.origin.fromFirstOccurrenceOf ("#", false, false).getIntValue() : 0;
    s.origin = base.isEmpty() ? juce::String() : base + "#" + juce::String (offset + start) + "-" + juce::String (offset + end);
    return s;
}

int Sector9Processor::chopToPads (const Source& from, const std::vector<int>& marks, int firstPad)
{
    const Source src = from;                     // the source may be one of the pads about to be replaced
    UndoGroup group (*this, "chop " + src.name);
    int pad = firstPad;
    for (size_t k = 0; k < marks.size() && pad < numPads; ++k)
    {
        const int end = k + 1 < marks.size() ? marks[k + 1] : src.audio.getNumSamples();
        if (end - marks[k] < 16) continue;
        setPad (pad++, slice (src, marks[k], end, (int) k + 1));
    }
    return pad - firstPad;
}

void Sector9Processor::setLoop (int pad, int start, int end, int type)
{
    auto s = sources[(size_t) pad];
    if (s.empty()) return;
    const int n = s.audio.getNumSamples();
    if (start < 0 || end <= start) { s.loopStart = s.loopEnd = -1; s.loopType = 0; }
    else
    {
        s.loopStart = juce::jlimit (0, n - 2, start);
        s.loopEnd = juce::jlimit (s.loopStart + 1, n - 1, end);
        s.loopType = type;
    }
    s.loopEdit = s.loopStart >= 0 ? juce::String (s.loopStart) + "," + juce::String (s.loopEnd) + "," + juce::String (s.loopType)
                                  : juce::String ("none");
    UndoGroup group (*this, "loop on pad " + juce::String (pad + 1));
    setPad (pad, std::move (s));
}

juce::File Sector9Processor::defaultPrintFolder()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("SECTOR-9").getChildFile ("Prints");
}

juce::AudioBuffer<float> Sector9Processor::renderThrough (const Source& src, int machine, float driveDb, double rate, int clip)
{
    // A private engine, so the print uses exactly the playback path a pad hit uses.
    auto engine = std::make_unique<Sector9Processor>();     // on the heap: it is large, and the FFT uses the stack
    auto& tmp = *engine;
    tmp.recording = false;
    auto setRaw = [&] (const char* id, float v) { auto* p = tmp.params.getParameter (id); p->setValueNotifyingHost (p->convertTo0to1 (v)); };
    setRaw ("machine", (float) machine);
    setRaw ("drive", driveDb);
    setRaw ("clip", (float) clip);
    setRaw ("output", 0.0f);
    Source once = src;                         // straight through: the loop is put back on the print
    once.loopStart = once.loopEnd = -1;
    once.loopType = 0;
    tmp.setPad (0, std::move (once));
    tmp.applyParameterChangesNow();
    const int block = 512;
    tmp.setPlayConfigDetails (0, tmp.getTotalNumOutputChannels(), rate, block);
    tmp.prepareToPlay (rate, block);
    const int total = (int) std::ceil (src.audio.getNumSamples() / src.rate * rate) + 2;
    const int chans = src.audio.getNumChannels() > 1 ? 2 : 1;
    juce::AudioBuffer<float> out (chans, total), buf (tmp.getTotalNumOutputChannels(), block);
    out.clear();
    for (int start = 0; start < total; start += block)
    {
        const int n = juce::jmin (block, total - start);
        juce::AudioBuffer<float> view (buf.getArrayOfWritePointers(), buf.getNumChannels(), n);
        juce::MidiBuffer midi;
        if (start == 0) midi.addEvent (juce::MidiMessage::noteOn (1, firstNote, 1.0f), 0);
        tmp.processBlock (view, midi);
        for (int c = 0; c < chans; ++c) out.copyFrom (c, start, view, c, 0, n);
    }
    return out;
}

Sector9Processor::Print Sector9Processor::stretchPad (int pad, double ratio, bool tape, bool splitTransients, const juce::String& tag, const juce::File& folder)
{
    Print result;
    const auto src = sources[(size_t) pad];
    if (src.empty()) { result.error = "pad " + juce::String (pad + 1) + " is empty"; return result; }
    ratio = juce::jlimit (stretch::minRatio, stretch::maxRatio, ratio);
    const auto audio = tape ? stretch::repitch (src.audio, ratio) : stretch::timeStretch (src.audio, src.rate, ratio, splitTransients);
    const auto name = src.name + " " + tag;
    if (! folder.createDirectory()) { result.error = "cannot create " + folder.getFullPathName(); return result; }
    result.file = folder.getNonexistentChildFile (juce::File::createLegalFileName (name), ".wav", false);
    juce::StringPairArray md;
    md.set ("MidiUnityNote", juce::String (src.root));
    const bool looped = src.loopStart >= 0 && src.loopEnd > src.loopStart;
    const int ls = looped ? (int) std::lround (src.loopStart * ratio) : -1;
    const int le = looped ? juce::jmin (audio.getNumSamples() - 1, (int) std::lround ((src.loopEnd + 1) * ratio) - 1) : -1;
    if (looped)
    {
        md.set ("NumSampleLoops", "1");
        md.set ("Loop0Start", juce::String (ls));
        md.set ("Loop0End", juce::String (le));
        md.set ("Loop0Type", src.loopType == 1 ? "1" : "0");
    }
    {
        juce::WavAudioFormat wav;
        auto os = std::unique_ptr<juce::OutputStream> (result.file.createOutputStream().release());
        JUCE_BEGIN_IGNORE_DEPRECATION_WARNINGS
        std::unique_ptr<juce::AudioFormatWriter> w (os != nullptr ? wav.createWriterFor (os.get(), src.rate, (unsigned) audio.getNumChannels(), 24, md, 0) : nullptr);
        JUCE_END_IGNORE_DEPRECATION_WARNINGS
        if (w == nullptr) { result.error = "cannot write " + result.file.getFullPathName(); return result; }
        os.release();
        w->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
    }
    UndoGroup group (*this, "stretch " + src.name);
    if (! loadPad (pad, result.file)) { result.error = "the stretched sample could not be read back"; return result; }
    auto s = sources[(size_t) pad];
    s.name = name;
    s.loopType = src.loopType; s.dwellMs = src.dwellMs;
    if (looped) { s.loopStart = ls; s.loopEnd = le; }
    setPad (pad, std::move (s));
    result.ok = true;
    result.pad = pad;
    return result;
}

Sector9Processor::ToneSpectrum Sector9Processor::toneSpectrum (int machine)
{
    constexpr double rate = 48000.0;
    constexpr int order = 14, size = 1 << order, skip = 8192, block = 512;
    auto engine = std::make_unique<Sector9Processor>();     // on the heap: it is large, and the FFT uses the stack
    auto& tmp = *engine;
    tmp.recording = false;
    auto setRaw = [&] (const juce::String& id, float v) { auto* p = tmp.params.getParameter (id); p->setValueNotifyingHost (p->convertTo0to1 (v)); };
    setRaw ("machine", (float) machine);
    setRaw (padParam (0, "tune"), 7.0f);
    Source s;
    s.audio.setSize (1, 88200);
    for (int i = 0; i < 88200; ++i) s.audio.setSample (0, i, 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 1000.0 * i / 44100.0));
    s.rate = 44100.0; s.root = 60; s.name = "TONE";
    tmp.setPad (0, std::move (s));
    tmp.applyParameterChangesNow();
    tmp.setPlayConfigDetails (0, tmp.getTotalNumOutputChannels(), rate, block);
    tmp.prepareToPlay (rate, block);
    std::vector<float> mono ((size_t) (skip + size));
    juce::AudioBuffer<float> buf (tmp.getTotalNumOutputChannels(), block);
    for (int start = 0; start < (int) mono.size(); start += block)
    {
        juce::MidiBuffer midi;
        if (start == 0) midi.addEvent (juce::MidiMessage::noteOn (1, firstNote, (juce::uint8) 127), 0);
        buf.clear();
        tmp.processBlock (buf, midi);
        for (int i = 0; i < block && start + i < (int) mono.size(); ++i) mono[(size_t) (start + i)] = buf.getSample (0, i);
    }
    std::vector<float> fft ((size_t) size * 2, 0.0f);
    for (int i = 0; i < size; ++i)
    {
        // 4-term Blackman-Harris: sidelobes near -92 dB, so the window does not pose as aliasing
        const double x = juce::MathConstants<double>::twoPi * i / (size - 1);
        fft[(size_t) i] = mono[(size_t) (skip + i)] * (float) (0.35875 - 0.48829 * std::cos (x) + 0.14128 * std::cos (2 * x) - 0.01168 * std::cos (3 * x));
    }
    juce::dsp::FFT (order).performFrequencyOnlyForwardTransform (fft.data());
    ToneSpectrum r;
    r.binHz = rate / size;
    r.toneHz = 1000.0 * std::pow (2.0, 7.0 / 12.0);
    const int tb = juce::roundToInt (r.toneHz / r.binHz);
    double tone = 0.0, other = 0.0;
    float peak = 1e-12f;
    for (int k = 1; k < size / 2; ++k)
    {
        const double p = (double) fft[(size_t) k] * fft[(size_t) k];
        (std::abs (k - tb) <= 6 ? tone : other) += p;
        peak = juce::jmax (peak, fft[(size_t) k]);
    }
    r.otherDb = (float) (10.0 * std::log10 (juce::jmax (other, 1e-30) / juce::jmax (tone, 1e-30)));
    r.db.resize ((size_t) size / 2);
    for (int k = 0; k < size / 2; ++k) r.db[(size_t) k] = juce::Decibels::gainToDecibels (fft[(size_t) k] / peak, -140.0f);
    return r;
}

Sector9Processor::Print Sector9Processor::printPad (int pad, int targetPad, const juce::File& folder, double rate)
{
    Print result;
    const auto src = sources[(size_t) pad];
    if (src.empty()) { result.error = "pad " + juce::String (pad + 1) + " is empty"; return result; }
    const int machine = (int) params.getRawParameterValue ("machine")->load();
    const auto audio = renderThrough (src, machine, params.getRawParameterValue ("drive")->load(), rate,
                                      (int) params.getRawParameterValue ("clip")->load());

    // "STR LONG" -> "STR LONG P1" -> "STR LONG P2": the generation count rides on the name.
    auto stem = src.name;
    int generation = 1;
    const auto last = stem.fromLastOccurrenceOf (" P", false, false);
    if (stem.contains (" P") && last.isNotEmpty() && last.containsOnly ("0123456789"))
    {
        generation = last.getIntValue() + 1;
        stem = stem.upToLastOccurrenceOf (" P", false, false);
    }
    const auto name = stem + " P" + juce::String (generation);
    const auto machineName = juce::String (machines()[(size_t) machine].name).removeCharacters (" ").toUpperCase();
    if (! folder.createDirectory()) { result.error = "cannot create " + folder.getFullPathName(); return result; }
    result.file = folder.getNonexistentChildFile (juce::File::createLegalFileName (name + " " + machineName), ".wav", false);

    const double ratio = rate / src.rate;
    juce::StringPairArray md;
    md.set ("MidiUnityNote", juce::String (src.root));
    if (src.loopStart >= 0)
    {
        md.set ("NumSampleLoops", "1");
        md.set ("Loop0Start", juce::String (juce::roundToInt (src.loopStart * ratio)));
        md.set ("Loop0End", juce::String (juce::jmin (audio.getNumSamples() - 1, juce::roundToInt ((src.loopEnd + 1) * ratio) - 1)));
        md.set ("Loop0Type", src.loopType == 1 ? "1" : "0");
    }
    {
        juce::WavAudioFormat wav;
        auto os = std::unique_ptr<juce::OutputStream> (result.file.createOutputStream().release());
        JUCE_BEGIN_IGNORE_DEPRECATION_WARNINGS
        std::unique_ptr<juce::AudioFormatWriter> w (os != nullptr ? wav.createWriterFor (os.get(), rate, (unsigned) audio.getNumChannels(), 24, md, 0) : nullptr);
        JUCE_END_IGNORE_DEPRECATION_WARNINGS
        if (w == nullptr) { result.error = "cannot write " + result.file.getFullPathName(); return result; }
        os.release();                          // the writer owns the stream now
        w->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
    }
    UndoGroup group (*this, "print " + name);
    if (! loadPad (targetPad, result.file)) { result.error = "the print could not be read back"; return result; }
    auto& s = sources[(size_t) targetPad];
    s.name = name;
    if (src.loopStart >= 0 && (src.loopType == 2 || src.loopType == 3))   // types a WAV loop can't carry
    {
        auto copy = s;
        copy.loopType = src.loopType;
        copy.dwellMs = src.dwellMs;
        copy.loopEdit = juce::String (copy.loopStart) + "," + juce::String (copy.loopEnd) + "," + juce::String (copy.loopType);
        setPad (targetPad, std::move (copy));
    }
    else rerender (targetPad);
    result.ok = true;
    result.pad = targetPad;
    return result;
}

void Sector9Processor::auditionSource (Source src)
{
    setPad (previewSlot, std::move (src));
    previewStart = true;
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
                                                               params.getRawParameterValue ("drive")->load(),
                                                               (Clip) (int) params.getRawParameterValue ("clip")->load()));
    }
    if (fresh != nullptr) { fresh->loopType = s.loopType; fresh->dwellMs = s.dwellMs; }
    pads[(size_t) pad].store (fresh.get());
    std::swap (owned[(size_t) pad], fresh);
    // The old sample may still be under a fading voice: keep it until the audio thread has moved on.
    if (fresh != nullptr) retired.push_back ({ std::move (fresh), blocksDone.load(), samplesDone.load(), {} });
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
    for (int p = 0; p < slotCount; ++p) if (! sources[(size_t) p].empty() || owned[(size_t) p] != nullptr) rerender (p);
}

// ---------------------------------------------------------------- disk library (message thread)

disk::Image* Sector9Processor::mount (const juce::File& image, juce::String& error)
{
    for (auto& m : disks) if (m.file == image) return m.image.get();
    auto img = disk::open (image, error);
    if (img == nullptr) return nullptr;
    if (auto* same = sameVolume (*img)) return same->image.get();       // another disk of a set already listed
    disks.push_back ({ image, std::move (img) });
    if (onLibraryChanged) onLibraryChanged();
    return disks.back().image.get();
}

void Sector9Processor::mountAsync (const juce::StringArray& wanted, std::function<void (int, juce::StringArray)> done, bool fromCrate)
{
    startMount ([wanted] { return wanted; }, std::move (done), fromCrate);
}

void Sector9Processor::mountFoldersAsync (const juce::StringArray& folders, const juce::StringArray& extensions,
                                          std::function<void (int, juce::StringArray)> done, bool fromCrate)
{
    startMount ([folders, extensions] { return imagesIn (folders, extensions); }, std::move (done), fromCrate);
}

juce::StringArray Sector9Processor::imagesIn (const juce::StringArray& folders, const juce::StringArray& extensions)
{
    juce::StringArray out;
    auto scan = [&] (const juce::File& dir)
    {
        for (auto& f : dir.findChildFiles (juce::File::findFiles, false))
            if (extensions.contains (f.getFileExtension().toLowerCase())) out.add (f.getFullPathName());
    };
    for (auto& folder : folders)
    {
        const juce::File dir (folder);
        scan (dir);
        for (auto& sub : dir.findChildFiles (juce::File::findDirectories, false)) scan (sub);
    }
    return out;
}

// `paths` runs on the disk thread (it may scan folders); images already mounted are not read again.
void Sector9Processor::startMount (std::function<juce::StringArray()> listPaths, std::function<void (int, juce::StringArray)> done, bool fromCrate)
{
    std::set<juce::String> already;
    for (auto& m : disks)
    {
        already.insert (m.file.getFullPathName());
        for (auto& f : m.image->volumeFiles) already.insert (f);      // the other disks of a set it lists
    }
    ++pendingMounts;
    loader.addJob ([this, listPaths = std::move (listPaths), already = std::move (already), done = std::move (done), token = alive, fromCrate]
    {
        struct Result { juce::File file; std::unique_ptr<disk::Image> image; juce::String error; };
        auto results = std::make_shared<std::vector<Result>>();
        for (auto& p : listPaths())
        {
            if (! *token) return;
            if (already.count (juce::File (p).getFullPathName()) > 0) continue;
            const juce::File f (p);
            juce::String error;
            auto img = disk::open (f, error);
            results->push_back ({ f, std::move (img), error });
        }
        juce::MessageManager::callAsync ([this, results, done, token, fromCrate]
        {
            if (! *token) return;
            --pendingMounts;
            int mounted = 0;
            juce::StringArray failed;
            for (auto& r : *results)
            {
                if (r.image == nullptr) { failed.add (r.file.getFileName() + ": " + r.error); continue; }
                ++mounted;
                const bool already = std::any_of (disks.begin(), disks.end(), [&] (const Mounted& m) { return m.file == r.file; })
                                     || sameVolume (*r.image) != nullptr;
                if (! already) disks.push_back ({ r.file, std::move (r.image), fromCrate });
            }
            if (onLibraryChanged) onLibraryChanged();
            if (done) done (mounted, failed);
        });
    });
}

// A mounted image that reads the same volume: the disks of an S-7xx floppy set found together each list the
// whole set, so the set is listed once, under the disk mounted first.
Sector9Processor::Mounted* Sector9Processor::sameVolume (const disk::Image& img)
{
    if (img.volumeFiles.isEmpty()) return nullptr;
    for (auto& m : disks) if (m.image->volumeFiles == img.volumeFiles) return &m;
    return nullptr;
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
        out.dwellMs = s.dwellMs;
        if (s.reverse) out.audio.reverse (0, out.audio.getNumSamples());   // reverse one-shot
        return true;
    }
}

bool Sector9Processor::loadProgram (const disk::Image& img, const disk::Program& prog, juce::String& error)
{
    auto km = std::make_unique<Keymap>();
    std::vector<disk::Zone> zones;
    std::vector<int> slots;
    int slot = zoneBase;
    for (auto& z : prog.zones)
    {
        if (slot >= slotCount) { error = "more than " + juce::String (maxZones) + " zones; the rest were left out"; break; }
        const auto* s = img.find (z.sampleId);
        if (s == nullptr) continue;
        // Zones sharing a sample share its slot, so a sample is rendered once.
        int at = -1;
        for (auto& k : km->zones) if (sources[(size_t) k.slot].origin.endsWith ("|" + z.sampleId)) { at = k.slot; break; }
        if (at < 0)
        {
            Source src;
            juce::String why;
            if (! sourceFromDisk (img, *s, src, why)) continue;
            for (auto& m : disks) if (m.image.get() == &img) src.origin = m.file.getFullPathName() + "|" + s->id;
            at = slot++;
            setPad (at, std::move (src));
        }
        km->zones.push_back ({ at, z.loKey, z.hiKey, z.loVel, z.hiVel, z.root, z.tune, z.pan, z.playMode, z.level, z.velFade, z.onRelease,
                               juce::jlimit (1, 126, z.fadeMid), z.fixedPitch,
                               z.keyTrack, z.panMode, z.channel, z.rrGroup,
                               z.envAttack, z.envHold, z.envDecay, z.envSustain, z.envRelease, z.ownVel, z.velTrackDb });
        km->hasRelease |= z.onRelease;
        zones.push_back (z);
        slots.push_back (at);
    }
    for (int p = slot; p < slotCount; ++p) if (! sources[(size_t) p].empty() || sources[(size_t) p].origin.isNotEmpty()) setPad (p, {});
    extraOrigins.clear(); extraSlots.clear();                  // the last program's outside samples were in those slots
    if (km->zones.empty()) { if (error.isEmpty()) error = "none of its samples could be read"; return false; }
    for (auto& m : disks) if (m.image.get() == &img) programOrigin = m.file.getFullPathName() + "|" + prog.id;
    programTitle = prog.name;
    missingProgram.clear();
    diskZones = liveZones = zones;
    zoneSlots = diskSlots = slots;
    zoneFrom.resize (zones.size());
    std::iota (zoneFrom.begin(), zoneFrom.end(), 0);
    zonesEdited = zoneGesture = false;
    forgetZoneUndo();
    keymap.store (km.get());
    if (ownedKeymap != nullptr) retired.push_back ({ nullptr, blocksDone.load(), samplesDone.load(), std::move (ownedKeymap) });
    ownedKeymap = std::move (km);
    if (pendingZoneEdits.isNotEmpty() && pendingZoneProgram == prog.id)      // edits saved with the session
        applyZoneEdits (pendingZoneEdits, pendingZoneSamples);
    pendingZoneEdits.clear();
    pendingZoneProgram.clear();
    pendingZoneSamples.clear();
    return true;
}

void Sector9Processor::rebuildKeymap()
{
    auto km = std::make_unique<Keymap>();
    for (size_t i = 0; i < liveZones.size(); ++i)
    {
        const auto& z = liveZones[i];
        km->zones.push_back ({ zoneSlots[i], z.loKey, z.hiKey, z.loVel, z.hiVel, z.root, z.tune, z.pan, z.playMode, z.level, z.velFade,
                               z.onRelease, juce::jlimit (1, 126, z.fadeMid), z.fixedPitch,
                               z.keyTrack, z.panMode, z.channel, z.rrGroup,
                               z.envAttack, z.envHold, z.envDecay, z.envSustain, z.envRelease, z.ownVel, z.velTrackDb });
        km->hasRelease |= z.onRelease;
    }
    keymap.store (km.get());
    if (ownedKeymap != nullptr) retired.push_back ({ nullptr, blocksDone.load(), samplesDone.load(), std::move (ownedKeymap) });
    ownedKeymap = std::move (km);
}

static bool sameZone (const disk::Zone& a, const disk::Zone& b)
{
    return a.loKey == b.loKey && a.hiKey == b.hiKey && a.loVel == b.loVel && a.hiVel == b.hiVel && a.root == b.root
        && std::abs (a.tune - b.tune) < 1e-9 && a.pan == b.pan && a.level == b.level && a.channel == b.channel
        && a.rrGroup == b.rrGroup && a.velFade == b.velFade && a.fadeMid == b.fadeMid
        && a.playMode == b.playMode && std::abs (a.keyTrack - b.keyTrack) < 1e-9 && a.panMode == b.panMode && a.fixedPitch == b.fixedPitch;
}

static disk::Zone clampZone (disk::Zone z)
{
    z.loKey = juce::jlimit (0, 127, z.loKey);   z.hiKey = juce::jlimit (z.loKey, 127, z.hiKey);
    z.loVel = juce::jlimit (1, 127, z.loVel);   z.hiVel = juce::jlimit (z.loVel, 127, z.hiVel);
    z.root = juce::jlimit (-1, 127, z.root);    z.tune = juce::jlimit (-96.0, 96.0, z.tune);
    z.pan = juce::jlimit (-1.0f, 1.0f, z.pan);  z.level = juce::jlimit (0.0f, disk::maxZoneLevel, z.level);
    z.channel = juce::jlimit (0, 16, z.channel);
    z.rrGroup = juce::jlimit (0, 16, z.rrGroup);
    z.velFade = juce::jlimit (0, 2, z.velFade);  z.fadeMid = juce::jlimit (1, 126, z.fadeMid);
    z.playMode = juce::jlimit (0, 4, z.playMode); z.keyTrack = juce::jlimit (-4.0, 4.0, z.keyTrack);
    z.panMode = juce::jlimit (0, 4, z.panMode);
    return z;
}

void Sector9Processor::recordZones (const juce::String& what)
{
    if (! recording || zoneGesture) return;
    if (undoDepth == 0) openStep (what);
    auto& step = undoSteps.back();
    if (! step.zones.has_value()) step.zones = ZoneState { liveZones, zoneFrom };
}

void Sector9Processor::beginZoneGesture (const juce::String& what)
{
    zoneGesture = false;
    recordZones (what);
    zoneGesture = true;
}

void Sector9Processor::endZoneGesture()
{
    if (! zoneGesture) return;
    zoneGesture = false;
    if (undoSteps.empty() || ! undoSteps.back().zones.has_value() || ! undoSteps.back().pads.empty()) return;
    const auto& before = *undoSteps.back().zones;
    bool same = before.from == zoneFrom && before.zones.size() == liveZones.size();
    for (size_t k = 0; k < liveZones.size() && same; ++k) same = sameZone (before.zones[k], liveZones[k]);
    if (same && undoDepth == 0) undoSteps.pop_back();
}

void Sector9Processor::forgetZoneUndo()
{
    for (auto& s : undoSteps) s.zones.reset();
}

void Sector9Processor::zonesChanged()
{
    zonesEdited = liveZones.size() != diskZones.size();
    for (size_t k = 0; k < liveZones.size() && ! zonesEdited; ++k)
        zonesEdited = zoneFrom[k] != (int) k || ! sameZone (liveZones[k], diskZones[k]);
    ++zoneVersion;
    rebuildKeymap();
    releaseExtras();
}

void Sector9Processor::editZone (int i, disk::Zone z)
{
    if (i < 0 || i >= (int) liveZones.size()) return;
    z = clampZone (z);
    if (sameZone (z, liveZones[(size_t) i])) return;
    recordZones ("zone " + juce::String (i + 1));
    liveZones[(size_t) i] = z;
    zonesChanged();
}

int Sector9Processor::addZone (int like)
{
    if (like < 0 || like >= (int) liveZones.size()) return -1;
    recordZones ("add zone");
    liveZones.push_back (liveZones[(size_t) like]);
    zoneFrom.push_back (zoneFrom[(size_t) like]);
    zoneSlots.push_back (zoneSlots[(size_t) like]);
    zonesChanged();
    return (int) liveZones.size() - 1;
}

int Sector9Processor::addZoneForSample (int d)
{
    if (d < 0 || d >= (int) diskZones.size()) return -1;
    recordZones ("add zone");
    liveZones.push_back (diskZones[(size_t) d]);
    zoneFrom.push_back (d);
    zoneSlots.push_back (diskSlots[(size_t) d]);
    zonesChanged();
    return (int) liveZones.size() - 1;
}

int Sector9Processor::extraFor (const juce::String& origin)
{
    for (size_t n = 0; n < extraOrigins.size(); ++n) if (extraOrigins[n] == origin) return (int) n;
    const int slot = freeZoneSlot();
    if (slot < 0) return -1;
    Source src;
    juce::String error;
    const auto id = origin.fromFirstOccurrenceOf ("|", false, false);
    auto* img = mount (originFile (origin), error);
    const auto* s = img != nullptr ? img->find (id) : nullptr;
    if (s == nullptr || ! sourceFromDisk (*img, *s, src, error)) src = {};
    if (src.empty()) src.name = "MISSING " + id;                  // silent until relink finds its disk
    src.origin = origin;
    setPad (slot, std::move (src));
    for (size_t n = 0; n < extraOrigins.size(); ++n)             // a freed entry is used again
        if (extraOrigins[n].isEmpty()) { extraOrigins[n] = origin; extraSlots[n] = slot; return (int) n; }
    extraOrigins.push_back (origin);
    extraSlots.push_back (slot);
    return (int) extraOrigins.size() - 1;
}

int Sector9Processor::freeZoneSlot() const
{
    for (int s = zoneBase; s < slotCount; ++s)
        if (std::find (diskSlots.begin(), diskSlots.end(), s) == diskSlots.end()
            && std::find (extraSlots.begin(), extraSlots.end(), s) == extraSlots.end())
            return s;
    return -1;
}

int Sector9Processor::freeZoneSlots() const
{
    int n = 0;
    for (int s = zoneBase; s < slotCount; ++s)
        n += std::find (diskSlots.begin(), diskSlots.end(), s) == diskSlots.end()
             && std::find (extraSlots.begin(), extraSlots.end(), s) == extraSlots.end() ? 1 : 0;
    return n;
}

int Sector9Processor::zoneSamplesLoaded() const
{
    int n = 0;
    for (int s = zoneBase; s < slotCount; ++s) n += ! sources[(size_t) s].empty() || sources[(size_t) s].origin.isNotEmpty() ? 1 : 0;
    return n;
}

void Sector9Processor::releaseExtras()
{
    // The keymap was rebuilt before this: nothing plays a freed slot (a voice still sounding keeps its sample
    // until the audio thread has moved on, as for any replaced sample).
    const int first = (int) diskZones.size();
    std::vector<bool> used (extraOrigins.size(), false);
    auto mark = [&] (const std::vector<int>& from) { for (int f : from) if (f >= first && f - first < (int) used.size()) used[(size_t) (f - first)] = true; };
    mark (zoneFrom);
    for (auto& s : undoSteps) if (s.zones.has_value()) mark (s.zones->from);
    for (size_t n = 0; n < extraOrigins.size(); ++n)
        if (! used[n] && extraOrigins[n].isNotEmpty())
        {
            setPad (extraSlots[n], {});
            extraOrigins[n].clear();
            extraSlots[n] = -1;
        }
}

std::vector<int> Sector9Processor::usedExtras() const
{
    std::vector<int> used;
    for (int f : zoneFrom)
        if (const int n = f - (int) diskZones.size(); n >= 0 && std::find (used.begin(), used.end(), n) == used.end()) used.push_back (n);
    return used;
}

int Sector9Processor::missingZoneSamples() const
{
    int n = 0;
    for (int e : usedExtras()) n += sources[(size_t) extraSlots[(size_t) e]].empty() ? 1 : 0;
    return n;
}

int Sector9Processor::addZoneFromDisk (const disk::Image& img, const disk::SampleInfo& s, juce::String& error)
{
    if (liveZones.empty()) { error = "load a program first: LAYERS edits the program on the keys"; return -1; }
    juce::String origin;
    for (auto& m : disks) if (m.image.get() == &img) origin = m.file.getFullPathName() + "|" + s.id;
    if (origin.isEmpty()) { error = "that disk is no longer mounted"; return -1; }
    for (size_t d = 0; d < diskSlots.size(); ++d)                // the program's own sample: as on its disk
        if (sources[(size_t) diskSlots[d]].origin == origin) return addZoneForSample ((int) d);
    const int n = extraFor (origin);
    if (n < 0) { error = "every zone slot is in use (" + juce::String (maxZones) + " samples)"; return -1; }
    if (sources[(size_t) extraSlots[(size_t) n]].empty()) { error = "could not read " + s.name; return -1; }
    disk::Zone z;
    z.sampleId = s.id;
    z.loKey = z.hiKey = juce::jlimit (0, 127, s.root);
    recordZones ("add zone");
    liveZones.push_back (z);
    zoneFrom.push_back ((int) diskZones.size() + n);
    zoneSlots.push_back (extraSlots[(size_t) n]);
    zonesChanged();
    return (int) liveZones.size() - 1;
}

bool Sector9Processor::deleteZone (int i)
{
    if (i < 0 || i >= (int) liveZones.size() || liveZones.size() < 2) return false;
    recordZones ("delete zone " + juce::String (i + 1));
    liveZones.erase (liveZones.begin() + i);
    zoneFrom.erase (zoneFrom.begin() + i);
    zoneSlots.erase (zoneSlots.begin() + i);
    zonesChanged();
    return true;
}

void Sector9Processor::revertProgram()
{
    if (! zonesEdited) return;
    recordZones ("revert zones");
    liveZones = diskZones;
    zoneSlots = diskSlots;
    zoneFrom.resize (diskZones.size());
    std::iota (zoneFrom.begin(), zoneFrom.end(), 0);
    zonesChanged();
}

juce::String Sector9Processor::zoneEditsText() const
{
    juce::StringArray rows;
    const auto used = usedExtras();
    for (size_t i = 0; i < liveZones.size(); ++i)
    {
        const auto& z = liveZones[i];
        const int n = zoneFrom[i] - (int) diskZones.size();
        const auto from = n < 0 ? juce::String (zoneFrom[i]) : "x" + juce::String ((int) (std::find (used.begin(), used.end(), n) - used.begin()));
        rows.add (from + "|" + juce::String (z.loKey) + "," + juce::String (z.hiKey) + "," + juce::String (z.loVel) + ","
                  + juce::String (z.hiVel) + "," + juce::String (z.root) + "," + juce::String (z.tune, 4) + "," + juce::String (z.pan, 4) + ","
                  + juce::String (z.level, 5) + "," + juce::String (z.channel) + "," + juce::String (z.rrGroup)
                  + "," + juce::String (z.velFade) + "," + juce::String (z.fadeMid)
                  + "," + juce::String (z.playMode) + "," + juce::String (z.keyTrack, 4) + "," + juce::String (z.panMode)
                  + "," + juce::String (z.fixedPitch ? 1 : 0));
    }
    return rows.joinIntoString (";");
}

juce::String Sector9Processor::zoneSamplesText() const
{
    juce::StringArray lines;
    for (int n : usedExtras()) lines.add (extraOrigins[(size_t) n]);
    return lines.joinIntoString ("\n");
}

bool Sector9Processor::applyZoneEdits (const juce::String& text, const juce::String& samples)
{
    // Parse everything first: a text that doesn't fit changes nothing.
    const auto rows = juce::StringArray::fromTokens (text, ";", {});
    if (rows.isEmpty()) return false;
    juce::StringArray outside;
    for (auto& l : juce::StringArray::fromLines (samples)) if (l.isNotEmpty()) outside.add (l);
    std::vector<disk::Zone> zones;
    std::vector<int> from, line;                                         // line: the outside sample, or -1
    for (int i = 0; i < rows.size(); ++i)
    {
        int d = i, x = -1;
        auto body = rows[i];
        if (body.contains ("|"))
        {
            const auto head = body.upToFirstOccurrenceOf ("|", false, false);
            if (head.startsWith ("x")) x = head.substring (1).getIntValue();
            else d = head.getIntValue();
            body = body.fromFirstOccurrenceOf ("|", false, false);
        }
        else if (rows.size() != (int) diskZones.size()) return false;    // old rows: one per disk zone
        if (x >= outside.size()) return false;                           // names an outside sample the session doesn't list
        if (x < 0 && (d < 0 || d >= (int) diskZones.size())) return false;   // made for another version of the program
        const auto f = juce::StringArray::fromTokens (body, ",", {});
        if (f.size() != 8 && f.size() != 9 && f.size() != 10 && f.size() != 12 && f.size() != 16)
            return false;        // 8: before version 5, no channel; 9: before 9, no round robin; 10: before 10, the disk's
                                 // velocity fade; 12: before 11, the disk's play mode, key follow, pan mode, fixed pitch
        disk::Zone z;
        if (x < 0) z = diskZones[(size_t) d];
        else z.sampleId = outside[x].fromFirstOccurrenceOf ("|", false, false);
        z.loKey = f[0].getIntValue(); z.hiKey = f[1].getIntValue(); z.loVel = f[2].getIntValue(); z.hiVel = f[3].getIntValue();
        z.root = f[4].getIntValue(); z.tune = f[5].getDoubleValue(); z.pan = f[6].getFloatValue(); z.level = f[7].getFloatValue();
        if (f.size() >= 9) z.channel = f[8].getIntValue();
        if (f.size() >= 10) z.rrGroup = f[9].getIntValue();
        if (f.size() >= 12) { z.velFade = f[10].getIntValue(); z.fadeMid = f[11].getIntValue(); }
        if (f.size() >= 16)
        {
            z.playMode = f[12].getIntValue(); z.keyTrack = f[13].getDoubleValue();
            z.panMode = f[14].getIntValue(); z.fixedPitch = f[15].getIntValue() != 0;
        }
        zones.push_back (clampZone (z));
        from.push_back (d);
        line.push_back (x);
    }
    {
        int fresh = 0;                                                   // room for the outside samples not loaded yet?
        for (auto& o : outside) fresh += std::find (extraOrigins.begin(), extraOrigins.end(), o) == extraOrigins.end() ? 1 : 0;
        if (fresh > freeZoneSlots()) return false;                       // too many: nothing is loaded, the zones stay
    }
    std::vector<int> extra;                                              // each outside sample's extras index
    for (auto& o : outside)
    {
        const int n = extraFor (o);
        if (n < 0) return false;                                         // no free slot: the zones stay as they are
        extra.push_back (n);
    }
    for (size_t k = 0; k < from.size(); ++k)
        if (line[k] >= 0) from[k] = (int) diskZones.size() + extra[(size_t) line[k]];
    liveZones = std::move (zones);
    zoneFrom = std::move (from);
    zoneSlots.clear();
    for (int d : zoneFrom) zoneSlots.push_back (slotOf (d));
    zonesChanged();
    return true;
}

void Sector9Processor::clearProgram()
{
    keymap.store (nullptr);
    if (ownedKeymap != nullptr) retired.push_back ({ nullptr, blocksDone.load(), samplesDone.load(), std::move (ownedKeymap) });
    for (int p = zoneBase; p < slotCount; ++p) if (! sources[(size_t) p].empty() || sources[(size_t) p].origin.isNotEmpty()) setPad (p, {});
    extraOrigins.clear(); extraSlots.clear();
    programOrigin.clear();
    programTitle.clear();
    missingProgram.clear();
    diskZones.clear(); liveZones.clear(); zoneSlots.clear(); diskSlots.clear(); zoneFrom.clear();
    zonesEdited = zoneGesture = false;
    forgetZoneUndo();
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
    UndoGroup group (*this, "load " + folder);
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
    auditionSource (std::move (src));
}

void Sector9Processor::applyLoopEdit (int pad, const juce::String& loop)
{
    if (loop == "none") setLoop (pad, -1, -1, 0);
    else if (loop.isNotEmpty())
    {
        juce::StringArray f; f.addTokens (loop, ",", {});
        setLoop (pad, f[0].getIntValue(), f[1].getIntValue(), f[2].getIntValue());
    }
}

int Sector9Processor::relink (const juce::File& folder)
{
    UndoGroup group (*this, "relink " + folder.getFileName());
    int found = 0;
    // The origin with its file found under `folder`: the candidate whose parent folder names match the
    // old path's the furthest up. Empty if there is none.
    auto moved = [&] (const juce::String& origin) -> juce::String
    {
        const auto oldFile = originFile (origin);
        auto candidates = folder.findChildFiles (juce::File::findFiles, true, oldFile.getFileName());
        if (candidates.isEmpty()) return {};
        std::sort (candidates.begin(), candidates.end(), [&] (const juce::File& a, const juce::File& b)
        {
            auto score = [&] (juce::File f) { int s = 0; for (auto o = oldFile; o.getParentDirectory() != o && f.getFileName().equalsIgnoreCase (o.getFileName()); o = o.getParentDirectory(), f = f.getParentDirectory()) ++s; return s; };
            return score (a) > score (b);
        });
        return candidates.getFirst().getFullPathName() + origin.substring (oldFile.getFullPathName().length());
    };
    if (missingProgram.isNotEmpty())
        if (const auto fresh = moved (missingProgram); fresh.isNotEmpty())
        {
            juce::String error;
            auto* img = mount (originFile (fresh), error);
            const auto* prog = img != nullptr ? img->findProgram (fresh.fromFirstOccurrenceOf ("|", false, false)) : nullptr;
            if (prog != nullptr && loadProgram (*img, *prog, error)) ++found;
        }
    for (int n : usedExtras())                   // outside samples of zones whose disk was missing
    {
        const auto slot = extraSlots[(size_t) n];
        if (! sources[(size_t) slot].empty()) continue;
        const auto fresh = moved (extraOrigins[(size_t) n]);
        juce::String error;
        auto* img = fresh.isNotEmpty() ? mount (originFile (fresh), error) : nullptr;
        const auto* s = img != nullptr ? img->find (fresh.fromFirstOccurrenceOf ("|", false, false)) : nullptr;
        Source src;
        if (s == nullptr || ! sourceFromDisk (*img, *s, src, error)) continue;
        src.origin = extraOrigins[(size_t) n] = fresh;
        setPad (slot, std::move (src));
        ++found;
    }
    for (int p = 0; p < numPads; ++p)
    {
        const auto origin = missing[(size_t) p];
        if (origin.isEmpty()) continue;
        const auto fresh = moved (origin);
        if (fresh.isEmpty()) continue;
        const auto loop = missingLoop[(size_t) p];
        const auto name = missingName[(size_t) p];
        if (restorePad (p, fresh))
        {
            ++found;
            applyLoopEdit (p, loop);
            if (name.isNotEmpty()) sources[(size_t) p].name = name;
            missingLoop[(size_t) p].clear();
            missingName[(size_t) p].clear();
        }
    }
    juce::StringArray still;                     // saved mounts not found on load: mounted from the folder if there
    for (auto& path : missingMounts)
    {
        juce::String error;
        const auto fresh = moved (path);
        if (fresh.isEmpty() || mount (juce::File (fresh), error) == nullptr) still.add (path);
    }
    missingMounts = still;
    return found;
}

bool Sector9Processor::restorePad (int pad, const juce::String& origin)
{
    const auto base = origin.upToFirstOccurrenceOf ("#", false, false);
    const bool ok = base.contains ("|") ? restoreFromDisk (pad, base)
                                        : (juce::File (base).existsAsFile() && loadPad (pad, juce::File (base)));
    if (! ok || ! origin.contains ("#")) return ok;
    const auto range = origin.fromFirstOccurrenceOf ("#", false, false);
    auto whole = sources[(size_t) pad];
    auto s = slice (whole, range.getIntValue(), range.fromFirstOccurrenceOf ("-", false, false).getIntValue(), 0);
    s.name = origin.isNotEmpty() ? whole.name + " " + range : s.name;
    s.origin = origin;
    setPad (pad, std::move (s));
    return true;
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
    state.setProperty ("version", sessionVersion, nullptr);
    for (int p = 0; p < numPads; ++p)
    {
        state.setProperty ("pad" + juce::String (p), sources[(size_t) p].empty() && missing[(size_t) p].isNotEmpty()
                                                         ? missing[(size_t) p] : sources[(size_t) p].origin, nullptr);
        state.setProperty ("loop" + juce::String (p), sources[(size_t) p].empty() && missing[(size_t) p].isNotEmpty()
                                                          ? missingLoop[(size_t) p] : sources[(size_t) p].loopEdit, nullptr);
        state.setProperty ("name" + juce::String (p), sources[(size_t) p].empty() && missing[(size_t) p].isNotEmpty()
                                                          ? missingName[(size_t) p] : sources[(size_t) p].name, nullptr);
    }
    state.setProperty ("program", programOrigin.isNotEmpty() ? programOrigin : missingProgram, nullptr);
    state.setProperty ("midimap", midiMapText(), nullptr);
    state.setProperty ("modmatrix", modText(), nullptr);
    // Zone edits: the live program's, or those still waiting for a missing program
    state.setProperty ("programzones", zonesEdited ? zoneEditsText() : pendingZoneEdits, nullptr);
    state.setProperty ("programsamples", zonesEdited ? zoneSamplesText() : pendingZoneSamples, nullptr);
    juce::StringArray mounts;                    // mounted by hand, in mount order; ones not found on load are kept
    for (auto& m : disks) if (! m.fromCrate) mounts.add (m.file.getFullPathName());
    for (auto& m : missingMounts) mounts.addIfNotAlreadyThere (m);
    state.setProperty ("mounts", mounts.joinIntoString ("\n"), nullptr);
    if (auto xml = state.createXml()) copyXmlToBinary (*xml, dest);
}

void Sector9Processor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr) return;
    auto state = juce::ValueTree::fromXml (*xml);
    if (! state.isValid()) return;
    loadedVersion = (int) state.getProperty ("version", 1);        // nothing to convert from 1 yet: 2 only adds the number
    // A parameter the session doesn't mention (it is newer than the session) is written in with its default
    // value. JUCE already plays the default, but would save it back as a bare <PARAM id=.../> at the end;
    // this way an old session saved again matches a new one, in id order as a fresh state lists them.
    for (auto* prm : getParameters())
        if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (prm))
            if (! state.getChildWithProperty ("id", r->getParameterID()).isValid())
                state.appendChild (juce::ValueTree ("PARAM", { { "id", r->getParameterID() },
                                                               { "value", r->convertFrom0to1 (r->getDefaultValue()) } }), nullptr);
    struct ById { static int compareElements (const juce::ValueTree& a, const juce::ValueTree& b)
                  { return a["id"].toString().compare (b["id"].toString()); } };
    ById order;
    state.sort (order, nullptr, true);
    params.replaceState (state);
    const juce::ScopedValueSetter<bool> quiet (recording, false);
    missingMounts.clear();
    for (auto& path : juce::StringArray::fromLines (state.getProperty ("mounts").toString()))
    {
        if (path.isEmpty()) continue;
        juce::String error;
        if (! juce::File (path).existsAsFile() || mount (juce::File (path), error) == nullptr) missingMounts.add (path);
    }
    for (int p = 0; p < numPads; ++p)
    {
        const auto origin = state.getProperty ("pad" + juce::String (p)).toString();
        if (origin.isEmpty()) clearPad (p);
        const auto loop = state.getProperty ("loop" + juce::String (p)).toString();
        const auto name = state.getProperty ("name" + juce::String (p)).toString();
        missingName[(size_t) p].clear();
        if (origin.isNotEmpty() && ! restorePad (p, origin))
        {
            clearPad (p);
            missing[(size_t) p] = origin; missingLoop[(size_t) p] = loop; missingName[(size_t) p] = name;
        }
        else
        {
            applyLoopEdit (p, loop);
            if (origin.isNotEmpty() && name.isNotEmpty()) sources[(size_t) p].name = name;
        }
    }
    clearProgram();
    pendingZoneEdits = state.getProperty ("programzones").toString();
    pendingZoneSamples = state.getProperty ("programsamples").toString();
    pendingZoneProgram = state.getProperty ("program").toString().fromFirstOccurrenceOf ("|", false, false);
    if (const auto prog = state.getProperty ("program").toString(); prog.isNotEmpty())
    {
        juce::String error;
        auto* img = mount (originFile (prog), error);
        const auto* p = img != nullptr ? img->findProgram (prog.fromFirstOccurrenceOf ("|", false, false)) : nullptr;
        if (p == nullptr || ! loadProgram (*img, *p, error)) missingProgram = prog;
    }
    setMidiMap (state.getProperty ("midimap").toString());
    setModText (state.getProperty ("modmatrix").toString());
    undoSteps.clear();
    applyParameterChangesNow();
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Sector9Processor(); }
