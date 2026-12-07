#include "PluginEditor.h"

namespace colours
{
    const juce::Colour chassis { 0xffc4c7cb }, lcd { 0xff0d221d }, cyan { 0xff7cf0c4 }, amber { 0xffffb25a }, ink { 0xff1d2024 };
}

Sector9Editor::Sector9Editor (Sector9Processor& p) : AudioProcessorEditor (p), proc (p)
{
    for (auto& m : machines()) machine.addItem (m.name, machine.getNumItems() + 1);
    machineAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.params, "machine", machine);
    for (auto* s : { &drive, &output })
    {
        s->setSliderStyle (juce::Slider::LinearHorizontal);
        s->setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 22);
        s->setTextValueSuffix (" dB");
        addAndMakeVisible (s);
    }
    driveAtt  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.params, "drive", drive);
    outputAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.params, "output", output);
    for (auto* l : { &machineLabel, &driveLabel, &outputLabel }) { l->setColour (juce::Label::textColourId, colours::ink); addAndMakeVisible (l); }
    addAndMakeVisible (machine);
    addAndMakeVisible (loadButton);
    loadButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Folder of exported WAVs (first 16 load onto the pads)");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [this] (const juce::FileChooser& fc)
                              {
                                  if (fc.getResult().isDirectory()) proc.loadFolder (fc.getResult());
                                  repaint();
                              });
    };
    setSize (760, 520);
    startTimerHz (4);
}

void Sector9Editor::paint (juce::Graphics& g)
{
    g.fillAll (colours::chassis);
    g.setColour (colours::ink);
    g.setFont (juce::FontOptions (22.0f, juce::Font::bold));
    g.drawText ("SECTOR-9", 16, 10, 300, 30, juce::Justification::left);
    g.setFont (juce::FontOptions (12.0f));
    g.drawText ("LEGACY DISK SAMPLER  -  ENGINE SKELETON 0.1", 150, 18, 400, 18, juce::Justification::left);

    auto lcd = juce::Rectangle<int> (16, 170, getWidth() - 32, getHeight() - 186);
    g.setColour (colours::lcd);
    g.fillRect (lcd);
    g.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain));
    const int idx = machine.getSelectedItemIndex();
    if (idx >= 0)
    {
        g.setColour (colours::amber);
        g.drawText (juce::String (machines()[(size_t) idx].status), lcd.reduced (10, 6).removeFromTop (18), juce::Justification::left);
    }
    for (int pad = 0; pad < Sector9Processor::numPads; ++pad)
    {
        const int col = pad / 8, row = pad % 8;
        const juce::String note = juce::MidiMessage::getMidiNoteName (Sector9Processor::firstNote + pad, true, true, 3);
        g.setColour (colours::cyan);
        g.drawText (juce::String (pad + 1).paddedLeft ('0', 2) + " " + note.paddedRight (' ', 4) + " " + proc.padDescription (pad),
                    lcd.getX() + 10 + col * (lcd.getWidth() / 2), lcd.getY() + 32 + row * 19, lcd.getWidth() / 2 - 16, 18,
                    juce::Justification::left, true);
    }
}

void Sector9Editor::resized()
{
    machineLabel.setBounds (16, 56, 80, 24);  machine.setBounds (100, 56, 220, 26);
    loadButton.setBounds (getWidth() - 176, 56, 160, 26);
    driveLabel.setBounds (16, 92, 80, 24);    drive.setBounds (100, 92, getWidth() - 116, 26);
    outputLabel.setBounds (16, 126, 80, 24);  output.setBounds (100, 126, getWidth() - 116, 26);
}
