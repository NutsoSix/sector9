#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include "UI/Theme.h"

// The interface from the design canvas: ENGINE (design/Main.dc.html) and LIBRARY
// (design/Library.dc.html), laid out on the canvas's 1280 x 860 grid and scaled to the window.
// Only pages with an engine behind them are built; the canvas's other tabs come later.
class Sector9Editor final : public juce::AudioProcessorEditor,
                            public juce::DragAndDropContainer,
                            public juce::FileDragAndDropTarget,
                            private juce::Timer
{
public:
    explicit Sector9Editor (Sector9Processor&);
    ~Sector9Editor() override;
    void paint (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray&) override { return true; }
    void filesDropped (const juce::StringArray& files, int, int) override;

    // What both pages share: the selected pad and the selected disk sample.
    struct Shared
    {
        Sector9Processor& proc;
        int pad = 0;
        const disk::Image* image = nullptr;
        juce::String sampleId;
        juce::String programId;                   // a program selected in the library instead of a sample
        std::function<void()> changed;            // selection or library changed: refresh views
        std::function<void (const juce::String&)> say;   // status-line message
        std::function<void (int)> showPage;              // as Sector9Editor::showPage
        std::shared_ptr<bool> alive = std::make_shared<bool> (true);   // false once the editor closes
        const disk::SampleInfo* sample() const { return image != nullptr ? image->find (sampleId) : nullptr; }
        const disk::Program* program() const { return image != nullptr && programId.isNotEmpty() ? image->findProgram (programId) : nullptr; }
        void notify() { if (changed) changed(); }
        juce::File imageFile (const disk::Image*) const;
        const disk::Image* imageFor (const juce::String& path) const;
    };

    static constexpr int designW = 1280, designH = 860;
    // "0.2.0 c61450a", with " + LOCAL CHANGES" when the plugin's files differed from that commit at build time.
    static juce::String buildText();
    void showPage (int page);                    // 0 = ENGINE, 1 = LIBRARY
    Shared& state() { return shared; }           // for tests and screenshots
    juce::Rectangle<int> layersZoneBox (int zone);   // for tests: where LAYERS draws a zone, in editor coordinates
    juce::PopupMenu layersAddMenu();                 // for tests: the + ZONE menu as it would open now
    void layersAddChosen (int itemId);               // for tests: what picking one of its items does
    int layersSelected() const;

private:
    void timerCallback() override;

    Sector9Processor& proc;
    ui::Theme theme;
    Shared shared { proc };
    struct Root;
    std::unique_ptr<Root> root;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Sector9Editor)
};
