#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"

// Placeholder editor: working controls only. The 1999-style interface from the design
// canvas (design/*.dc.html) replaces this once the engine is settled.
class Sector9Editor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit Sector9Editor (Sector9Processor&);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override { repaint(); }

    Sector9Processor& proc;
    juce::TextButton loadButton { "LOAD FOLDER" };
    juce::ComboBox machine;
    juce::Slider drive, output;
    juce::Label machineLabel { {}, "MACHINE" }, driveLabel { {}, "DRIVE" }, outputLabel { {}, "OUTPUT" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> machineAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> driveAtt, outputAtt;
    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Sector9Editor)
};
