#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <memory>
#include "Machines.h"

class Sector9Processor final : public juce::AudioProcessor,
                               private juce::AudioProcessorValueTreeState::Listener,
                               private juce::AsyncUpdater
{
public:
    static constexpr int numPads = 16;
    static constexpr int firstNote = 36;          // C1: pads on MIDI notes 36-51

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

    // Message thread only.
    int loadFolder (const juce::File& folder);
    bool loadPad (int pad, const juce::File& file);
    juce::String padDescription (int pad) const;

    juce::AudioProcessorValueTreeState params;

private:
    static BusesProperties makeBuses();   // BusesProperties is protected in AudioProcessor

    struct Source
    {
        juce::File file;
        juce::AudioBuffer<float> audio;
        double rate = 44100.0;
        int root = 60, loopStart = -1, loopEnd = -1;
    };
    struct Voice
    {
        bool active = false, releasing = false;
        double pos = 0.0, step = 1.0;
        float gain = 0.0f, env = 1.0f;
        double z1 = 0, z2 = 0, w1 = 0, w2 = 0;    // output filter state
    };

    void parameterChanged (const juce::String&, float) override { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override { rerenderAll(); }
    void rerenderAll();
    void rerender (int pad);
    void updateFilter (int machine);

    juce::AudioFormatManager formats;
    std::array<Source, numPads> sources;
    std::array<std::unique_ptr<PadSample>, numPads> pads;   // swapped under padLock
    juce::SpinLock padLock;
    std::array<Voice, numPads> voices;

    double hostRate = 44100.0;
    int filterMachine = -1;
    double fb0 = 1, fb1 = 0, fb2 = 0, fa1 = 0, fa2 = 0;      // output filter coefficients
    bool filterOn = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Sector9Processor)
};
