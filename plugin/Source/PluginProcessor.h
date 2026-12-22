#pragma once
#include <optional>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "ReferenceSystem.h"
#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <vector>
#include <juce_audio_basics/juce_audio_basics.h>
#include "Machines.h"
#include "Disk/DiskImage.h"

class Sector9Processor final : public juce::AudioProcessor,
                               private juce::AudioProcessorValueTreeState::Listener,
                               private juce::AsyncUpdater,
                               private juce::Timer
{
public:
    static constexpr int numPads = 16;
    static constexpr int chokeGroups = 8;
    static juce::String padParam (int pad, const char* what) { return "pad" + juce::String (pad + 1) + what; }   // "pad3tune"
    int padBus (int pad) const;                     // the output bus a pad plays on now (0 = Out 1)
    static constexpr int firstNote = 36;          // C1: pads on MIDI notes 36-51 in Pads mode
    static constexpr int maxVoices = 32;
    static constexpr double fadeSeconds = 0.005;  // choke, steal and machine-switch fade
    static constexpr int previewSlot = numPads;   // hidden 17th slot: library audition
    static constexpr int maxZones = 128;           // a loaded program's samples live in slots after that
    static constexpr int zoneBase = numPads + 1, slotCount = zoneBase + maxZones;

    // What a pad was loaded from, before any machine model is applied.
    struct Source
    {
        juce::String name, origin;      // origin: file path, or "image path|sample id" for disk samples
        juce::AudioBuffer<float> audio;
        double rate = 44100.0;
        int root = 60, loopStart = -1, loopEnd = -1;
        int loopType = 0, dwellMs = 0;  // as PadSample
        juce::String loopEdit;          // user loop points "start,end,type" or "none"; saved with the session
        bool empty() const { return audio.getNumSamples() == 0; }
    };

    Sector9Processor();
    ~Sector9Processor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "SECTOR-9"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;
    // Sessions carry a version: 1 = saved before versions (no "version" property), 2 = numbered,
    // 3 = MACRO 1-4 parameters, free LFO and bar-locked steps in the MOD text, 4 = pad names ("name0".."name15";
    // before, a reopened slice was named by its range, "STR LONG 1250-2500" for "STR LONG S02"), 5 = a zone's MIDI
    // channel as a ninth field of the zone text (before, a zone always kept its disk zone's channel), 6 = the
    // "partchannels" parameter (play channel-set zones on any channel; older sessions get its default, own channel),
    // 7 = "mounts": the disks mounted by hand (not from PREFS crate folders), mounted again on load, 8 = zones playing
    // a sample from outside the program: "programsamples" lists their "image path|sample id" (one per line) and their
    // rows in "programzones" start "x<n>|" (n: the line). A session from a newer version loads what this one knows and
    // ignores the rest; loadedSessionVersion() says which it was. 9 = a zone's round-robin group, as a tenth field
    // of the zone text (older zones: none), 10 = a zone's velocity fade and its midpoint as the eleventh and twelfth
    // fields (older zones: as their disk has them), 11 = a zone's play mode, key follow, pan mode and fixed pitch
    // as fields 13-16 (older zones: as their disk has them).
    static constexpr int sessionVersion = 11;
    int loadedSessionVersion() const { return loadedVersion; }

    // Message thread only.
    int loadFolder (const juce::File& folder);
    bool loadPad (int pad, const juce::File& file);
    void setPad (int pad, Source source);
    void clearPad (int pad);

    // Slicing: copies [start, end) of a source as a one-shot. Its origin records the range on the
    // original ("...#start-end"), so a saved session cuts the same slice again; the source is untouched.
    static Source slice (const Source& from, int start, int end, int number);
    int chopToPads (const Source& from, const std::vector<int>& marks, int firstPad = 0);   // returns pads filled
    void setLoop (int pad, int start, int end, int type);      // start < 0 removes the loop
    void auditionSource (Source);                              // plays anything through the audition slot

    // Programs (Akai keygroups, Ensoniq instruments, Roland patches): a whole instrument across the
    // keyboard, played in Keys mode in place of the keys pad. Out 1, the global release; pads unchanged.
    bool loadProgram (const disk::Image&, const disk::Program&, juce::String& error);
    void clearProgram();
    const juce::String& programName() const { return programTitle; }
    const juce::String& programMissing() const { return missingProgram; }   // its disk could not be found on reopen
    int programZones() const { const auto* k = keymap.load(); return k != nullptr ? (int) k->zones.size() : 0; }

    // LAYERS page: the loaded program's zones, editable. Edits rebuild the keymap at once, are saved with
    // the session (applied again when the program is reloaded, also after a relink) and never touch the disk.
    // Every change is an undo step; a drag is one step when wrapped in begin/endZoneGesture.
    const std::vector<disk::Zone>& zoneList() const { return liveZones; }
    const Source& zoneSource (int i) const { return sources[(size_t) zoneSlots[(size_t) i]]; }
    void editZone (int i, disk::Zone z);
    int addZone (int like);                                    // a copy of zone `like` (same sample); its index, or -1
    int addZoneForSample (int diskZone);                       // a copy of the disk's zone `diskZone`, for its sample
    // A zone for any sample of any mounted disk (another program, another disk, another make): one key at the
    // sample's root, every velocity, any channel. A sample of the program itself gets its disk zone's copy.
    // Its index, or -1 with `error` saying why (no program loaded, the sample unreadable, every zone slot used).
    int addZoneFromDisk (const disk::Image&, const disk::SampleInfo&, juce::String& error);
    int missingZoneSamples() const;                            // outside samples whose disk was not found on reopen
    int zoneSamplesLoaded() const;                             // zone slots holding a sample (or a MISSING one) now
    bool deleteZone (int i);                                   // false for the last zone: a program keeps one
    void revertProgram();
    void beginZoneGesture (const juce::String& what);
    void endZoneGesture();                                     // a gesture that changed nothing leaves no step
    int zonesVersion() const { return zoneVersion; }            // changes with every zone change, undo included
    bool programEdited() const { return zonesEdited; }
    int diskZoneCount() const { return (int) diskZones.size(); }
    const Source& diskZoneSource (int d) const { return sources[(size_t) diskSlots[(size_t) d]]; }
    // "from|lo,hi,vlo,vhi,root,tune,pan,level;..." per zone; `from` is the disk zone whose sample it plays.
    // Rows without "from|" (sessions before zones could be added) must match the disk's zones one to one.
    // Rows "x<n>|..." play the outside sample on line n of zoneSamplesText() (only the samples zones use, in order).
    juce::String zoneEditsText() const;
    juce::String zoneSamplesText() const;
    bool applyZoneEdits (const juce::String& text, const juce::String& samples = {});   // false if it does not fit the loaded program

    // PRINT: plays a pad's sample once through the selected machine (drive, rate, bits, interpolation,
    // output filter), writes it as a 24-bit WAV (root and loop in its smpl chunk) into `folder` and loads
    // it on `targetPad`. The source pad is untouched; printing a print is the next generation. Tune,
    // level, pan, envelope and filter are not printed: they still apply when the print is played.
    struct Print { bool ok = false; juce::String error; juce::File file; int pad = -1; };
    Print printPad (int pad, int targetPad, const juce::File& folder, double rate = 44100.0);
    static juce::AudioBuffer<float> renderThrough (const Source&, int machine, float driveDb, double rate, int clip = 0);
    // STRETCH: the pad's sample made `ratio` times as long (time-stretch keeping pitch, or tape repitch),
    // written as a 24-bit WAV to `folder` (so the session can find it again) and loaded back onto the
    // pad as one undo step. Loop points scale with it. `tag` goes on the name ("BREAK 92 120S").
    Print stretchPad (int pad, double ratio, bool tape, bool splitTransients, const juce::String& tag, const juce::File& folder);
    // DAC page: a 1 kHz sine (44.1 kHz source, root C4) played 7 semitones up on a machine, through a
    // private engine at 48 kHz; Blackman-Harris 16384-point spectrum of the steady part (tone = +/-6 bins). `otherDb` is the
    // power of everything outside the tone's own bins (aliasing, images, quantisation) against the tone.
    struct ToneSpectrum { std::vector<float> db; double binHz = 0.0, toneHz = 0.0; float otherDb = 0.0f; };
    static ToneSpectrum toneSpectrum (int machine);
    static juce::File defaultPrintFolder();

    // Undo for pad changes (loads, clears, chops, loop edits). Several pads changed by one action
    // are one step: wrap them in an UndoGroup.
    struct UndoGroup
    {
        UndoGroup (Sector9Processor& p, juce::String what) : proc (p) { if (proc.undoDepth++ == 0) proc.openStep (std::move (what)); }
        ~UndoGroup() { --proc.undoDepth; }
        Sector9Processor& proc;
    };
    bool undo();                                               // false when there is nothing to undo

    // Pads whose file or disk image was not found when a session loaded. They keep their origin, so
    // saving again doesn't lose it; relink() searches a folder (and its subfolders) for the files by
    // name and reloads every pad it can. Returns how many came back.
    const juce::String& missingOrigin (int pad) const { return missing[(size_t) pad]; }
    int missingCount() const { return (int) std::count_if (missing.begin(), missing.end(), [] (const juce::String& m) { return m.isNotEmpty(); })
                                    + (missingProgram.isNotEmpty() ? 1 : 0) + missingZoneSamples(); }
    int relink (const juce::File& folder);
    static juce::File originFile (const juce::String& origin)     // the file part of "path", "path|id", "path#a-b"
    {
        return juce::File (origin.upToFirstOccurrenceOf ("|", false, false).upToFirstOccurrenceOf ("#", false, false));
    }
    juce::String undoName() const { return undoSteps.empty() ? juce::String() : undoSteps.back().what; }
    const Source& padSource (int pad) const { return sources[(size_t) pad]; }
    juce::String padDescription (int pad) const;
    void applyParameterChangesNow();              // re-render now instead of on the next message loop
    void collectGarbage();                        // free retired samples no voice can still be reading
    size_t retiredCount() const { return retired.size(); }

    // Mounted disk images. Pads loaded from one remember "image path|sample id", so a saved
    // session reloads them straight from the disk image.
    struct Mounted { juce::File file; std::unique_ptr<disk::Image> image; bool fromCrate = false; };   // fromCrate: not saved
    const std::vector<Mounted>& mounted() const { return disks; }
    disk::Image* mount (const juce::File& image, juce::String& error);
    // Reads the images on a background thread so the interface never freezes on a large disk;
    // `done` runs on the message thread with the failures ("name: reason"), unless the plugin has gone.
    void mountAsync (const juce::StringArray& paths, std::function<void (int mounted, juce::StringArray failed)> done, bool fromCrate = false);
    // The disk images in `folders` and one level of their subfolders, found and read on the disk thread (a crate
    // folder of CD collections on a slow drive never stalls the interface).
    void mountFoldersAsync (const juce::StringArray& folders, const juce::StringArray& extensions,
                            std::function<void (int mounted, juce::StringArray failed)> done, bool fromCrate = false);
    static juce::StringArray imagesIn (const juce::StringArray& folders, const juce::StringArray& extensions);
    bool cratesMounted = false;                  // PREFS crate folders mount once per instance, when its window first opens
    const juce::StringArray& missingDisks() const { return missingMounts; }   // saved mounts not found on load (kept, saved again)
    bool mounting() const { return pendingMounts > 0; }
    void unmount (const juce::File& image);
    Mounted* sameVolume (const disk::Image& img);
    bool loadFromDisk (int pad, const disk::Image&, const disk::SampleInfo&, juce::String& error);
    int loadFolderFromDisk (const disk::Image&, const juce::String& folder, int firstPad);
    std::function<void()> onLibraryChanged;          // editor refresh hook (message thread)

    // Play from the screen: pads through the keyboard state, samples through the audition slot.
    juce::MidiKeyboardState keyboard;
    void audition (const disk::Image&, const disk::SampleInfo&);
    void stopAudition() { previewStop = true; }
    std::atomic<int> midiActivity { 0 };
    std::array<std::atomic<int>, numPads> padHits {};   // per-pad trigger count, for the pad flash

    int activeVoices() const { return activeVoiceCount.load(); }
    std::atomic<int> lastTriggeredPad { -1 };
    std::atomic<double> hostBpm { 0.0 };                      // the host's tempo, 0 when it gives none
    std::atomic<bool> hostPlaying { false };                  // the host's transport runs and gives a position

    // MOD page: per pad, a modulation matrix of six slots, one LFO and a 16-step sequencer
    // (design/ModMatrix.dc.html). Evaluated every 32 samples per voice. Program zones follow the keys
    // pad's matrix, as they follow its other controls. Written by the message thread, read by the audio
    // thread: every field is atomic. Saved with the session.
    // MACRO 1-4 are host parameters ("macro1".."macro4", 0..1): automatable, and MIDI-learnable like any other.
    enum ModSource { srcOff, srcLfo, srcStep, srcVelocity, srcModWheel, srcRandom, srcEnvelope,
                     srcMacro1, srcMacro2, srcMacro3, srcMacro4, numModSources };
    static constexpr int numMacros = 4;
    enum ModDest { dstPitch, dstCutoff, dstPan, dstLevel, dstStart, numModDests };
    static constexpr int modSlots = 6;
    // amount -1..1 of: PITCH +/-12 semitones, CUTOFF +/-4 octaves, PAN full left / right, LEVEL +/-24 dB,
    // START up to the whole sample (read at note-on only)
    struct ModSlot { std::atomic<int> src { srcOff }, dst { dstPitch }; std::atomic<float> amount { 0.0f }; };
    struct PadMod
    {
        std::array<ModSlot, modSlots> slots;
        std::atomic<int> lfoShape { 0 };          // SINE, TRI, SAW, SQR, S+H
        std::atomic<float> lfoHz { 2.0f };        // when free running
        std::atomic<int> lfoSync { 0 };           // 0 free, 1 1/2, 2 1/4, 3 1/8, 4 1/16 of the host tempo (120 without one)
        std::atomic<int> lfoFree { 0 };           // 0: restarted by each hit; 1: one running LFO for the pad (synced: on the host's beat)
        std::atomic<int> steps { 0 };             // bit k = step k on; steps are 1/16 notes
        std::atomic<int> stepBar { 0 };           // 0: restarted by each hit; 1: step 1 on the host's bar line (own clock without a host)
    };
    PadMod& padMod (int pad) { return mods[(size_t) pad]; }
    juce::String modText() const;                             // saved in the state
    void setModText (const juce::String&);
    static float lfoValue (int shape, double phase, float held);   // -1..1
    std::atomic<float> modWheel { 0.0f };                     // CC 1 on any channel, 0..1

    juce::AudioProcessorValueTreeState params;

    // MIDI learn: a controller (CC 0-119, on its own channel) moves one parameter. The audio thread
    // sets the value the engine reads at once; the message thread then tells the host and the screen.
    // One CC per parameter and one parameter per CC; the map is saved with the session.
    void learn (const juce::String& paramId);                 // the next CC moved maps to it; empty cancels
    juce::String learning() const;                            // the parameter waiting for a CC, or empty
    void forget (const juce::String& paramId);
    juce::String ccFor (const juce::String& paramId) const;   // "CC 74 CH 1", or empty
    // How a mapped CC moves its parameter. ABSOLUTE: the CC value is the position. SOFT: the same, but
    // only once the controller has reached or crossed the parameter's current value (no jumps after the
    // screen or automation moved it). RELATIVE: an encoder sending steps, 64 +/- n (REL64) or 1..63 up /
    // 127..65 down (REL2C); a step is 1/127 of the range, or one choice on a menu or button parameter.
    enum class CcMode { absolute, soft, rel64, rel2c };
    CcMode ccMode (const juce::String& paramId) const;
    void setCcMode (const juce::String& paramId, CcMode);
    juce::String midiMapText() const;                         // "1:74=pad3tune;1:20=machine/rel64" (saved)
    void setMidiMap (const juce::String& text);
    std::atomic<int> midiMapVersion { 0 };                    // bumps when the map changes
    void flushMidiControl();                                  // message thread (the processor's timer)

private:
    static BusesProperties makeBuses();   // BusesProperties is protected in AudioProcessor

    struct Voice
    {
        const PadSample* sample = nullptr;   // null = free
        int pad = 0, note = 0;
        int ctl = -1;                        // whose PAD parameters it follows: the pad, the keys pad for a program zone, -1 none
        float zonePan = 0.0f;                // a program zone's own pan, -1..1, added to the pad's
        float zoneLevel = 1.0f;              // a program zone's own gain (Unison, X-Fade), times the rest
        int playMode = 0;                    // program zone: 0 as the sample, 1 loop in release, 2 loop until release, 3 no loop, 4 to the end
        double pos = 0.0, step = 1.0;        // step before the pad's tune
        float gain = 0.0f, env = 1.0f, envMul = 1.0f, fade = 1.0f;   // gain = note velocity
        bool attacking = false;              // envelope rising (attack); then decays to sustain
        bool ownEnv = false;                 // a program zone's own envelope, in place of the pad's ENV
        bool ownVel = false;                 // a program zone's own velocity response (velDb from 127 to 1), in place of VEL LEVEL
        float velDb = 0.0f;
        float envH = 0.0f, envD = 0.0f, envS = 1.0f, envR = 0.0f, envA = 0.0f;
        double holdLeft = 0.0;               // own envelope: samples of hold left after the attack
        double svf[2][2] {};                 // pad filter state per channel
        double loopedFor = 0.0;              // samples spent inside a timed loop
        bool releasing = false, fading = false, filtered = false, loopDone = false;   // filter on/off is fixed at note start
        juce::uint64 age = 0;
        double z[2][4] {};                   // output filter state per channel
        double elapsed = 0.0, lfoPhase = 0.0;    // modulation: samples since the note started, LFO phase 0..1
        float held = 0.0f, rnd = 0.0f;           // S+H value, the note's random value (-1..1)
    };
    std::array<PadMod, numPads> mods;
    juce::uint32 modSeed = 1234567u;                          // audio thread: per-note random values
    std::array<juce::uint8, 1024> altPan {};                // per keymap zone: the side its next alternating hit takes
    static constexpr int rrGroups = 16;
    std::array<juce::uint32, rrGroups + 1> rrNext {};          // audio thread: per round-robin group, hits so far (from 0 on each new keymap)
    const void* rrKeymap = nullptr;                            // the keymap rrNext counts for
    float nextRandom() { modSeed = modSeed * 1664525u + 1013904223u; return (float) (modSeed >> 8) / 8388608.0f - 1.0f; }
    // Which zones a key and velocity play. Built on the message thread, swapped in whole.
    struct Keymap
    {
        struct Z { int slot, loKey, hiKey, loVel, hiVel, root; double tune; float pan; int playMode; float level; int velFade; bool onRelease; int fadeMid; bool fixedPitch;
                   double keyTrack; int panMode; int channel; int rr;
                   float envA = -1.0f, envH = 0.0f, envD = 0.0f, envS = 1.0f, envR = 0.0f;   // own envelope (envA >= 0)
                   bool ownVel = false; float velDb = 0.0f; };                                  // own velocity response
        std::vector<Z> zones;
        bool hasRelease = false;
    };
    struct Retired { std::unique_ptr<PadSample> sample; juce::int64 blocks, samples; std::unique_ptr<Keymap> keymap {}; };

    void parameterChanged (const juce::String&, float) override { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override { rerenderAll(); }
    int gcTicks = 0;
    void timerCallback() override { flushMidiControl(); if (++gcTicks % 8 == 0) collectGarbage(); }
    void rerenderAll();
    void rerender (int pad);
    void updateFilter (int machine);
    Voice* startNote (int pad, int note, float velocity, double pitchRatio, int machineVoices, int ctl = -2);   // ctl -2: the pad itself
    void renderVoices (juce::AudioBuffer<float>&, int from, int to, Interp interp, float outGain);

    bool restoreFromDisk (int pad, const juce::String& origin);
    bool restorePad (int pad, const juce::String& origin);     // file, disk sample, or a slice of either

    struct ZoneState { std::vector<disk::Zone> zones; std::vector<int> from; };
    struct UndoStep { juce::String what; std::vector<std::pair<int, Source>> pads; std::optional<ZoneState> zones; };
    std::vector<UndoStep> undoSteps;
    std::array<juce::String, numPads> missing, missingLoop, missingName;   // origin, loop edit and name of pads not found
    juce::StringArray missingMounts;
    void applyLoopEdit (int pad, const juce::String& loop);
    int undoDepth = 0;
    int loadedVersion = 0;                                     // of the last session restored; 0 = none
    bool recording = true;                                     // off while restoring a session or undoing
    static constexpr size_t maxUndo = 16;
    void openStep (juce::String what);

    juce::AudioFormatManager formats;
    std::vector<Mounted> disks;
    // Per slot, on the heap (a processor is often built on the stack: printing, tests).
    std::vector<Source> sources = std::vector<Source> (slotCount);
    std::vector<std::unique_ptr<PadSample>> owned = std::vector<std::unique_ptr<PadSample>> (slotCount);   // message thread
    std::unique_ptr<std::atomic<PadSample*>[]> pads { new std::atomic<PadSample*>[slotCount] {} };          // what the audio thread reads
    std::unique_ptr<Keymap> ownedKeymap;                        // message thread
    std::atomic<const Keymap*> keymap { nullptr };              // audio thread: the loaded program, if any
    juce::String programOrigin, programTitle, missingProgram;
    std::vector<disk::Zone> diskZones, liveZones;               // as read from the disk / as played now
    std::vector<int> zoneSlots;                                 // each zone's sample slot
    std::vector<int> diskSlots, zoneFrom;                       // each disk zone's slot; each live zone's disk zone
    // Samples from outside the program: zoneFrom diskZones.size() + n plays extraOrigins[n] from extraSlots[n].
    // One no zone and no undo step uses any more is freed after the next zone change (origin "", slot -1) and
    // its entry and slot are used again; a new program drops them all. One whose disk is missing keeps its
    // slot empty (its zones are silent, shown as MISSING) and its origin.
    std::vector<juce::String> extraOrigins;
    std::vector<int> extraSlots;
    int slotOf (int from) const { return from < (int) diskSlots.size() ? diskSlots[(size_t) from] : extraSlots[(size_t) from - diskSlots.size()]; }
    int extraFor (const juce::String& origin);                  // its extras index (loaded now if new); -1 when no slot is free
    std::vector<int> usedExtras() const;                        // extras the live zones play, in first-use order
    void releaseExtras();                                       // free the extras nothing refers to
    int freeZoneSlot() const;                                   // a zone slot no sample uses, or -1
    int freeZoneSlots() const;
    bool zonesEdited = false, zoneGesture = false;
    int zoneVersion = 0;
    void recordZones (const juce::String& what);                // keep the zones as they are now for undo
    void zonesChanged();                                        // after any change: edited flag, keymap
    void forgetZoneUndo();                                      // a new program: older zone steps no longer apply
    juce::String pendingZoneEdits, pendingZoneProgram, pendingZoneSamples;   // saved edits waiting for their program (by id)
    void rebuildKeymap();
    std::atomic<bool> previewStart { false }, previewStop { false };
    std::vector<Retired> retired;
    std::atomic<juce::int64> blocksDone { 0 }, samplesDone { 0 };
    std::atomic<int> activeVoiceCount { 0 };

    struct PadParams
    {
        std::atomic<float>* tune; std::atomic<float>* level; std::atomic<float>* pan; std::atomic<float>* out; std::atomic<float>* choke;
        std::atomic<float>* attack; std::atomic<float>* decay; std::atomic<float>* sustain; std::atomic<float>* release;
        std::atomic<float>* cutoff; std::atomic<float>* reso; std::atomic<float>* velCut; std::atomic<float>* velLevel;
    };
    std::array<PadParams, numPads> padParams {};

    // MIDI learn tables. ccTarget and ccPending are read and written by both threads, lock-free.
    static constexpr int ccPerChannel = 120, ccSlots = 16 * ccPerChannel;   // CC 120-127 are channel-mode messages
    std::vector<juce::RangedAudioParameter*> learnables;      // every parameter, in a fixed order
    std::vector<std::atomic<float>*> learnRaw;                // what the engine reads; null where a change
                                                              // must go through the listener (machine, drive)
    std::unique_ptr<std::atomic<int>[]> ccTarget { new std::atomic<int>[ccSlots] };   // learnable index, or -1
    std::unique_ptr<std::atomic<float>[]> ccPending;          // per learnable: latest 0..1 value for the host, or -1
    std::unique_ptr<std::atomic<int>[]> ccModeOf { new std::atomic<int>[ccSlots] };   // CcMode per slot
    std::array<int, ccSlots> ccLast {};                       // audio thread: each slot's last CC value, -1 none (SOFT)
    void unmapSlot (int slot) { ccTarget[slot] = -1; ccModeOf[slot] = 0; }
    std::atomic<int> learnIndex { -1 }, learnedSlot { -1 };
    std::map<int, int> midiMap;                               // message thread: slot -> learnable index
    int learnableIndex (const juce::String& paramId) const;
    void handleController (const juce::MidiMessage&);        // audio thread

    std::array<Voice, maxVoices> voices;
    std::array<juce::uint8, 128> noteVelocity {};             // audio thread: each key's note-on velocity, for key-up zones
    void startZones (const Keymap&, int note, int velocity, bool release, int voiceLimit, int keysPad, int channel = 0);
    juce::uint64 voiceAge = 0;
    double hostRate = 44100.0;
    // REF SYS (0.4.0): Out 1 on a reference hi-fi system in a room (ReferenceSystem.h)
    s9::ReferenceSystem refSys;
    std::vector<float> refDryL, refDryR;
    bool refWasOn = false;
    std::atomic<float>* refOn = nullptr, * refRoom = nullptr, * refStage = nullptr, * refWall = nullptr, * refMix = nullptr;
    void processReferenceSystem (juce::AudioBuffer<float>&) noexcept;
    // Clock for free LFOs and bar-locked steps (audio thread): the host's position in quarter notes while it
    // plays, else our own count that carries on from it. Per pad, the phase of the free unsynced LFO.
    double blockPpq = 0.0, blockBarPpq = 0.0, ownPpq = 0.0;
    std::array<double, numPads> padLfoPhase {};
    std::array<float, numPads> padHeld {};
    std::array<std::atomic<float>*, numMacros> macroRaw {};
    static double lfoHz (const PadMod&, double bpm);
    int maxBlock = 512, filterMachine = -1;
    double fb0 = 1, fb1 = 0, fb2 = 0, fa1 = 0, fa2 = 0;
    bool filterOn = false;

    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    int pendingMounts = 0;
    void startMount (std::function<juce::StringArray()> paths, std::function<void (int, juce::StringArray)> done, bool fromCrate);
    juce::ThreadPool loader { juce::ThreadPoolOptions{}.withThreadName ("SECTOR-9 disk").withNumberOfThreads (1) };   // destroyed first

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Sector9Processor)
};
